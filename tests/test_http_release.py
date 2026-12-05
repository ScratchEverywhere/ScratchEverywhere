#!/usr/bin/env python3
"""Run production HTTP parsing and URL logic with scripted transport failures."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
stream = (ROOT / "source/net/stream.cpp").read_text()
url_logic = stream[stream.index("static std::string lower("):stream.index("NetStream::NetStream()")]
DRIVER = r'''
#include <net/http.hpp>
#include <net/stream.hpp>
#include <algorithm>
#include <cctype>
#include <cassert>
#include <cstring>
static std::vector<std::string> replies;
static size_t nextReply = 0;
static int refs = 0, streams = 0;
static bool canInit = true;
bool SE_Socket::init() { if (!canInit) return false; ++refs; return true; }
void SE_Socket::deinit() { assert(--refs == 0); assert(streams == 0); }
NetStream::NetStream() { ++streams; }
NetStream::~NetStream() { --streams; }
bool NetStream::open(const NetUrl &, int) {
    if (nextReply >= replies.size()) return false;
    data = replies[nextReply++]; pos = 0; return true;
}
int NetStream::write(const void *, size_t n, int) { return (int)n; }
int NetStream::read(void *out, size_t n, int) {
    n = std::min(n, data.size() - pos); memcpy(out, data.data() + pos, n); pos += n; return (int)n;
}
bool NetStream::timedOut() const { return false; }
static bool get(std::vector<std::string> responses, std::string url = "https://host/") {
    replies = std::move(responses); nextReply = 0;
    std::string body; HttpResponse response;
    bool ok = Http::get(url, body, response);
    assert(refs == 0 && streams == 0);
    return ok;
}
'''
MAIN = r'''
int main() {
    assert(get({"HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\ntest"}));
    assert(get({"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\ntest\r\n0\r\n\r\n"}));
    assert(!get({"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\ntest"}));
    for (const char *length : {"-1", "+4", "4junk", "4, 4", "18446744073709551616"}) {
        assert(!get({std::string("HTTP/1.1 200 OK\r\nContent-Length: ") + length + "\r\n\r\ntest"}));
    }
    assert(!get({"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10000000000000000\r\n"}));
    assert(!get({"HTTP/1.1 302 Found\r\nLocation: http://plain/\r\n\r\n",
                 "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"}));
    assert(nextReply == 1);
    assert(get({"HTTP/1.1 302 Found\r\nLocation: /next\r\n\r\n",
                "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"}));
    assert(!get({}, "https://host/\r\nInjected: yes"));
    assert(!get({"HTTP/1.1 302 Found\r\nLocation: /bad path\r\n\r\n"}));
    assert(!get({"HTTP/1.1 500 Error\r\n\r\n"}));
    canInit = false;
    assert(!get({}));
    canInit = true;
    replies = {"HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\ntest"}; nextReply = 0;
    HttpResponse response;
    assert(!Http::get("http://host/", [](const uint8_t *, size_t) { return false; }, response));
    assert(response.error == "Aborted");
    assert(refs == 0 && streams == 0);
}
'''
with tempfile.TemporaryDirectory(prefix="http-release-") as tmp:
    temp = pathlib.Path(tmp)
    (temp / "net").mkdir()
    (temp / "se_export.hpp").write_text("#define SE_EXPORT\n")
    (temp / "version_config.h").write_text('#define SE_VERSION_STRING "test"\n')
    header = (ROOT / "include/net/stream.hpp").read_text()
    header = header[:header.index("class SE_EXPORT NetStream {")] + r'''
class NetStream {
public:
    NetStream(); ~NetStream();
    bool open(const NetUrl &, int);
    int read(void *, size_t, int);
    int write(const void *, size_t, int);
    bool timedOut() const;
    std::string error() const { return "scripted connect failure"; }
    std::string data; size_t pos = 0;
};
'''
    (temp / "net/stream.hpp").write_text(header)
    (temp / "driver.cpp").write_text(DRIVER + url_logic + MAIN)
    binary = temp / "http-test"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-I" + str(temp), "-I" + str(ROOT / "include"),
                    "-I" + str(ROOT / "include/platforms"), str(temp / "driver.cpp"),
                    str(ROOT / "source/net/http.cpp"), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: HTTP lengths, chunk framing, TLS downgrade refusal, URL injection, redirects, abort and cleanup")
