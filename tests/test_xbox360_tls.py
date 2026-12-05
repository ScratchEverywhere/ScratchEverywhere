#!/usr/bin/env python3
"""Exercise the production Xbox 360 TLS backend against local TLS servers.

Requires cryptography and a native mbedTLS build. Pass its source/include and
library directories using --include and --lib. No console or public endpoint.
"""
import argparse
import datetime
import pathlib
import socket
import ssl
import subprocess
import tempfile
import threading
import time
import zipfile

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import NameOID

ROOT = pathlib.Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--include", required=True)
parser.add_argument("--lib", required=True)
parser.add_argument("--bundle-source", help="Also test embedded ROMFS using this bundle.cmake source directory")
args = parser.parse_args()

DRIVER = r'''
#include <net/tls.hpp>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <timer.hpp>
#ifdef USE_BUNDLE
#include <bundle_runtime.h>
#include <vector>
static std::vector<unsigned char> romfs;
static bundle_archive assets;
extern "C" bundle_archive bundle_se_assets_archive() { return assets; }
#endif
static std::string root;
static bool blockSend = false;
namespace OS { std::string getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#else
    return root + "/";
#endif
} }
extern "C" int mbedtls_hardware_poll(void *, unsigned char *out, size_t len, size_t *olen) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return -1;
    *olen = fread(out, 1, len, f);
    fclose(f);
    return *olen == len ? 0 : -1;
}
static uint64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
Timer::Timer(bool) { start(); }
void Timer::start() { startTime = now(); }
uint64_t Timer::getTimeMs() { return now() - startTime; }
struct SE_Socket::Impl { int fd = -1; bool timeout = false; };
SE_Socket::SE_Socket() : impl(new Impl) {}
SE_Socket::~SE_Socket() { close(); delete impl; }
void SE_Socket::close() { if (impl->fd >= 0) ::close(impl->fd); impl->fd = -1; }
bool SE_Socket::connect(const std::string &, uint16_t port, int) {
    impl->fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return ::connect(impl->fd, (sockaddr *)&sa, sizeof(sa)) == 0;
}
bool SE_Socket::timedOut() const { return impl->timeout; }
int SE_Socket::send(const void *data, size_t len, int ms) {
    impl->timeout = false;
    if (blockSend) { impl->timeout = true; return -1; }
    pollfd p{impl->fd, POLLOUT, 0};
    if (::poll(&p, 1, ms) <= 0) { impl->timeout = true; return -1; }
    return ::send(impl->fd, data, len, MSG_NOSIGNAL);
}
int SE_Socket::recv(void *data, size_t len, int ms) {
    impl->timeout = false;
    pollfd p{impl->fd, POLLIN, 0};
    if (::poll(&p, 1, ms) <= 0) { impl->timeout = true; return -1; }
    return ::recv(impl->fd, data, len, 0);
}
int main(int argc, char **argv) {
    assert(argc == 6);
    root = argv[1];
#ifdef USE_BUNDLE
    FILE *f = fopen((root + "/assets.zip").c_str(), "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    romfs.resize(ftell(f));
    rewind(f);
    assert(fread(romfs.data(), 1, romfs.size(), f) == romfs.size());
    fclose(f);
    assets = {romfs.data(), romfs.size()};
    root.clear();
#endif
    SE_Socket socket;
    assert(socket.connect("127.0.0.1", atoi(argv[2]), 1000));
    TlsStream tls(socket);
    const std::string mode = argv[5];
    blockSend = mode == "send-timeout";
    const auto started = now();
    const bool ok = tls.handshake(argv[3], mode == "send-timeout" || mode == "recv-timeout" ? 250 : 2000);
    fprintf(stderr, "%s: handshake=%d error=%s\n", mode.c_str(), ok, tls.error().c_str());
    assert(ok == (std::string(argv[4]) == "yes"));
    if (mode == "send-timeout" || mode == "recv-timeout") {
        assert(tls.timedOut());
        assert(now() - started < 1500);
    }
    if (ok) {
        char data[5]{};
        assert(tls.read(data, 4, 1000) == 4);
        assert(std::string(data) == "pong");
    }
    printf("%s: %s\n", mode.c_str(), ok ? "verified" : tls.error().c_str());
}
'''

with tempfile.TemporaryDirectory(prefix="xbox360-tls-") as tmp:
    temp = pathlib.Path(tmp)
    (temp / "se_export.hpp").write_text("#define SE_EXPORT\n")
    (temp / "os.hpp").write_text("#include <string>\nnamespace OS { std::string getRomFSLocation(); }\n")
    (temp / "driver.cpp").write_text(DRIVER)
    binary = temp / "tls-test"
    subprocess.run(["g++", "-std=c++17", "-D__XBOX360__", "-I" + str(temp),
                    "-I" + str(ROOT / "include"), "-I" + str(ROOT / "include/platforms"),
                    "-I" + args.include, str(temp / "driver.cpp"),
                    str(ROOT / "source/net/tls/mbedtls/tls.cpp"), "-L" + args.lib,
                    "-lmbedtls", "-lmbedx509", "-lmbedcrypto", "-o", str(binary)], check=True)
    binaries = [binary]
    if args.bundle_source:
        bundle_source = pathlib.Path(args.bundle_source)
        for name in ["assets", "project"]:
            (temp / ("bundle_se_" + name + ".h")).write_text(
                '#include <bundle_runtime.h>\nextern "C" bundle_archive bundle_se_' + name + '_archive();\n')
        runtime = temp / "bundle_runtime.o"
        subprocess.run(["gcc", "-DBUNDLE_USE_ZLIB=1", "-I" + str(bundle_source / "src"),
                        "-c", str(bundle_source / "src/bundle_runtime.c"), "-o", str(runtime)], check=True)
        bundled = temp / "tls-bundle-test"
        subprocess.run(["g++", "-std=c++17", "-D__XBOX360__", "-DUSE_BUNDLE", "-I" + str(temp),
                        "-I" + str(bundle_source / "src"), "-I" + str(ROOT / "include"),
                        "-I" + str(ROOT / "include/platforms"), "-I" + args.include,
                        str(temp / "driver.cpp"), str(ROOT / "source/net/tls/mbedtls/tls.cpp"), str(runtime),
                        "-L" + args.lib, "-lmbedtls", "-lmbedx509", "-lmbedcrypto", "-lz", "-o", str(bundled)], check=True)
        binaries.append(bundled)
    now = datetime.datetime.now(datetime.timezone.utc)
    ca_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Local regression CA")])
    ca = (x509.CertificateBuilder().subject_name(ca_name).issuer_name(ca_name)
          .public_key(ca_key.public_key()).serial_number(1)
          .not_valid_before(now - datetime.timedelta(days=2))
          .not_valid_after(now + datetime.timedelta(days=2))
          .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
          .sign(ca_key, hashes.SHA256()))
    (temp / "certificates").mkdir()
    ca_path = temp / "certificates/mozilla_ca_bundle.pem"
    ca_path.write_bytes(ca.public_bytes(serialization.Encoding.PEM))
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    (temp / "key.pem").write_bytes(key.private_bytes(serialization.Encoding.PEM,
                                  serialization.PrivateFormat.TraditionalOpenSSL, serialization.NoEncryption()))

    def certificate(expired=False, untrusted=False):
        signer = key if untrusted else ca_key
        return (x509.CertificateBuilder().subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "localhost")]))
                .issuer_name(ca_name).public_key(key.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - datetime.timedelta(days=2))
                .not_valid_after(now + datetime.timedelta(days=-1 if expired else 1))
                .add_extension(x509.SubjectAlternativeName([x509.DNSName("localhost")]), critical=False)
                .sign(signer, hashes.SHA256()).public_bytes(serialization.Encoding.PEM))

    for binary in binaries:
        for mode, hostname, success in [
            ("trusted", "localhost", True), ("wrong-host", "other.local", False),
            ("untrusted", "localhost", False), ("expired", "localhost", False),
            ("missing-ca", "localhost", False), ("recv-timeout", "localhost", False),
            ("send-timeout", "localhost", False),
        ]:
            (temp / "server.pem").write_bytes(certificate(mode == "expired", mode == "untrusted"))
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(temp / "server.pem", temp / "key.pem")
            listener = socket.socket()
            listener.bind(("127.0.0.1", 0))
            listener.listen()
            port = listener.getsockname()[1]

            def server():
                conn, _ = listener.accept()
                try:
                    conn.settimeout(2)
                    if mode in ("recv-timeout", "send-timeout", "missing-ca"):
                        time.sleep(0.5)
                    else:
                        with ctx.wrap_socket(conn, server_side=True) as tls:
                            tls.sendall(b"pong")
                except (ssl.SSLError, OSError):
                    pass  # Verification rejection is expected for negative cases.
                finally:
                    conn.close()
                    listener.close()

            if mode == "missing-ca":
                ca_path.rename(temp / "ca-hidden.pem")
            with zipfile.ZipFile(temp / "assets.zip", "w", compression=zipfile.ZIP_DEFLATED) as archive:
                if ca_path.exists():
                    archive.write(ca_path, "certificates/mozilla_ca_bundle.pem")
            thread = threading.Thread(target=server)
            thread.start()
            try:
                subprocess.run([str(binary), str(temp), str(port), hostname,
                                "yes" if success else "no", mode], check=True, timeout=4)
            finally:
                thread.join(timeout=3)
            if mode == "missing-ca":
                (temp / "ca-hidden.pem").rename(ca_path)

print("PASS: trusted TLS; hostname, chain, expiry and missing-CA rejection; bounded send/receive failures")
