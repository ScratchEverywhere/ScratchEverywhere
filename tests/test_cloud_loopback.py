#!/usr/bin/env python3
"""Production cloud/WebSocket/socket loopback, without a public cloud account.

Pass native wslay include/library paths and nlohmann-json's include path.
Xbox TLS verification is tested separately by test_xbox360_tls.py.
"""
import argparse
import base64
import hashlib
import json
import pathlib
import socket
import struct
import subprocess
import tempfile
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--wslay-include", required=True)
parser.add_argument("--wslay-lib", required=True)
parser.add_argument("--json-include", required=True)
args = parser.parse_args()
DRIVER = r'''
#include <net/cloud.hpp>
#include <net/websocket.hpp>
#include <net/tls.hpp>
#include <timer.hpp>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
static std::atomic<int> initialized{0}, released{0};
namespace OS {
bool initWifi() { ++initialized; return true; }
void deInitWifi() { ++released; }
}
static uint64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
Timer::Timer(bool) { start(); }
void Timer::start() { startTime = now(); }
uint64_t Timer::getTimeMs() { return now() - startTime; }
TlsStream::TlsStream(SE_Socket &) : impl(nullptr) {}
TlsStream::~TlsStream() {}
bool TlsStream::handshake(const std::string &, int) { return false; }
int TlsStream::read(void *, size_t, int) { return -1; }
int TlsStream::write(const void *, size_t, int) { return -1; }
bool TlsStream::timedOut() const { return false; }
void TlsStream::close() {}
int main(int argc, char **argv) {
    assert(argc == 2);
    for (int cycle = 0; cycle < 2; ++cycle) {
        CloudProvider cloud(std::string("ws://127.0.0.1:") + argv[1] + "/cloud", "123", "test-user", "regression");
        bool received = false;
        cloud.onVariableUpdate([&](const std::string &name, const std::string &value) { received = name == "score" && value == "42"; });
        cloud.start();
        Timer timer;
        while (!cloud.isConnected() && timer.getTimeMs() < 3000) SE_Thread::sleep(10);
        assert(cloud.isConnected());
        cloud.updateVariable("score", "7");
        while (!received && timer.getTimeMs() < 3000) { cloud.drainUpdates(); SE_Thread::sleep(10); }
        assert(received);
        cloud.stop();
        assert(!cloud.isConnected());
        assert(initialized == cycle + 1 && released == cycle + 1);
    }
    WebSocket slow;
    Timer elapsed;
    assert(!slow.connect(std::string("ws://127.0.0.1:") + argv[1] + "/slow", {}, {}, 150));
    assert(elapsed.getTimeMs() < 600);
    assert(initialized == 3 && released == 3);
}
'''

def exact(conn, n):
    result = b""
    while len(result) < n:
        data = conn.recv(n - len(result))
        if not data:
            raise EOFError("early WebSocket close")
        result += data
    return result

def frame(conn):
    a, b = exact(conn, 2)
    n = b & 127
    if n == 126:
        n = struct.unpack("!H", exact(conn, 2))[0]
    elif n == 127:
        n = struct.unpack("!Q", exact(conn, 8))[0]
    assert b & 128, "client frames must be masked"
    mask = exact(conn, 4)
    data = exact(conn, n)
    return a & 15, bytes(c ^ mask[i % 4] for i, c in enumerate(data))

errors = []
listener = socket.socket()
listener.bind(("127.0.0.1", 0))
listener.listen()
listener.settimeout(10)
port = listener.getsockname()[1]

def serve():
    try:
        for _ in range(2):
            with listener.accept()[0] as conn:
                conn.settimeout(5)
                request = b""
                while not request.endswith(b"\r\n\r\n"):
                    request += exact(conn, 1)
                headers = dict(line.split(": ", 1) for line in request.decode().split("\r\n")[1:] if ": " in line)
                accept = base64.b64encode(hashlib.sha1((headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
                conn.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n").encode())
                opcode, data = frame(conn)
                hello = json.loads(data)
                assert opcode == 1 and hello["method"] == "handshake" and hello["project_id"] == "123"
                opcode, data = frame(conn)
                update = json.loads(data)
                assert opcode == 1 and update["method"] == "set" and update["name"] == "score" and update["value"] == "7"
                payload = b'{"method":"set","name":"score","value":"42"}\n'
                conn.sendall(bytes([0x81, len(payload)]) + payload)
                assert frame(conn)[0] == 8
        with listener.accept()[0] as conn:
            conn.settimeout(3)
            request = b""
            while not request.endswith(b"\r\n\r\n"):
                request += exact(conn, 1)
            try:
                for byte in b"HTTP/1.1 101 Switching Protocols\r\n":
                    conn.sendall(bytes([byte]))
                    time.sleep(0.04)
            except OSError:
                pass  # The client's overall handshake deadline closes the socket.
    except Exception as exc:
        errors.append(exc)
    finally:
        listener.close()

with tempfile.TemporaryDirectory(prefix="cloud-loopback-") as tmp:
    temp = pathlib.Path(tmp)
    (temp / "se_export.hpp").write_text("#define SE_EXPORT\n")
    (temp / "os.hpp").write_text("namespace OS { bool initWifi(); void deInitWifi(); }\n")
    (temp / "log.hpp").write_text("#include <string>\nnamespace Log { inline void log(const std::string &) {} inline void logWarning(const std::string &) {} }\n")
    (temp / "driver.cpp").write_text(DRIVER)
    binary = temp / "cloud"
    sources = ["source/net/cloud.cpp", "source/net/websocket.cpp", "source/net/stream.cpp",
               "source/net/encoding.cpp", "source/platforms/pc/socket.cpp", "source/platforms/pc/thread.cpp"]
    subprocess.run(["g++", "-std=c++17", "-DENABLE_CLOUDVARS", "-pthread",
                    "-I" + str(temp), "-I" + str(ROOT / "include"), "-I" + str(ROOT / "include/platforms"),
                    "-I" + args.wslay_include, "-I" + args.json_include, str(temp / "driver.cpp"),
                    *(str(ROOT / s) for s in sources), "-L" + args.wslay_lib, "-lwslay", "-o", str(binary)], check=True)
    thread = threading.Thread(target=serve)
    thread.start()
    try:
        subprocess.run([str(binary), str(port)], check=True, timeout=10)
    finally:
        thread.join(timeout=6)
    if errors:
        raise errors[0]
print("PASS: two cloud connections, masked frames, send/receive, stop, balanced socket lifecycle and slow handshake deadline")
