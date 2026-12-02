#include <arpa/inet.h>
#include <chrono>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <xodk.hpp>
namespace tls = xodk::network::tls;
static int connectHost() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(18743);
    inet_pton(AF_INET, "10.0.2.2", &addr.sin_addr);
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}
int main() {
    if (!xodk::graphics::video::SetMode(640, 480, 32, 0)) return 1;
    const auto check = [](const char *n, bool ok) {xodk::debug::screen::Print("%s: %s\n",n,ok?"PASS":"FAIL");return ok; };
    tls::CertificateAuthorities ca;
    auto loaded = tls::LoadCertificateAuthorities(ca, "D:\\ca.pem");
    xodk::debug::screen::Print("CA: %s\n", tls::DescribeResult(loaded));
    bool ok = check("CA load", loaded == tls::Result::SUCCESS);
    tls::ClientSettings settings;
    settings.authorities = &ca;
    settings.validityDates = tls::ValidityDates::ALWAYS_CHECK;
    settings.timeout = std::chrono::seconds(5);
    tls::Connection connection;
    int fd = connectHost();
    if (fd < 0) {
        check("TCP", false);
        for (;;)
            std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    auto result = tls::Secure(connection, fd, "localhost", settings);
    xodk::debug::screen::Print("TLS: %s\n", tls::DescribeResult(result));
    ok &= check("verified handshake", result == tls::Result::SUCCESS);
    if (result == tls::Result::SUCCESS) {
        size_t n = 0;
        std::byte data[16];
        result = tls::Send(connection, "ping", &n);
        ok &= check("send", result == tls::Result::SUCCESS && n == 4);
        result = tls::Receive(connection, data, &n);
        ok &= check("first read", result == tls::Result::SUCCESS && n == 5);
        auto start = std::chrono::steady_clock::now();
        (void)tls::SetTimeout(connection, std::chrono::milliseconds(10));
        result = tls::Receive(connection, data, &n);
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        ok &= check("10ms read timeout", result == tls::Result::TIMED_OUT && elapsed < 200);
        (void)tls::SetTimeout(connection, std::chrono::milliseconds(1500));
        result = tls::Receive(connection, data, &n);
        ok &= check("long read after timeout", result == tls::Result::SUCCESS && n == 5);
    }
    tls::Close(connection);
    ok &= check("socket ownership cleanup", fcntl(fd, F_GETFL) == -1);
    fd = connectHost();
    result = tls::Secure(connection, fd, "wrong.local", settings);
    ok &= check("hostname rejection", result == tls::Result::CERTIFICATE_NAME_MISMATCH);
    tls::Close(connection);
    ok &= check("failed-handshake cleanup", fcntl(fd, F_GETFL) == -1);
    xodk::debug::screen::Print("TLS overall: %s\n", ok ? "PASS" : "FAIL");
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
