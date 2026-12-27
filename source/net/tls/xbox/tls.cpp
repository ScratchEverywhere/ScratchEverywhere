#include <ctime>
#include <net/tls.hpp>
#include <net/ca_bundle.hpp>
#include <xodk/debug/output.hpp>
#include <xodk/network/tls.hpp>
namespace tls = xodk::network::tls;
struct TlsStream::Impl {
    SE_Socket &socket;
    tls::Connection connection;
    tls::CertificateAuthorities authorities;
    bool timeout = false;
    explicit Impl(SE_Socket &s) : socket(s) {}
};
TlsStream::TlsStream(SE_Socket &s) : impl(new Impl(s)) {}
TlsStream::~TlsStream() { delete impl; }
bool TlsStream::handshake(const std::string &host, int ms) {
    const auto fail = [&](tls::Result result) {
        if (result == tls::Result::NO_RANDOMNESS) {
            const auto random = tls::GetRandomInfo();
            xodk::debug::output::Print(
                "<ERR> TLS randomness unavailable (seeded=%u, seedRead=%u, seedWritten=%u, elapsedMs=%u)\n",
                unsigned(random.seeded), unsigned(random.seedFileRead), unsigned(random.seedFileWritten),
                unsigned(random.seedingMilliseconds));
        }
        lastError = tls::DescribeResult(result);
        return false;
    };

    const std::vector<unsigned char> caBundle = loadCaBundle();
    if (caBundle.empty()) {
        lastError = "CA bundle unavailable";
        return false;
    }

    auto result = tls::AddCertificateAuthorities(
        impl->authorities,
        std::as_bytes(std::span(caBundle.data(), caBundle.size())));
    if (result != tls::Result::SUCCESS) return fail(result);

    tls::ClientSettings settings;
    settings.authorities = &impl->authorities;
    settings.timeout = std::chrono::milliseconds(ms);
    settings.validityDates = tls::ValidityDates::ALWAYS_CHECK;

    result = tls::Secure(impl->connection, impl->socket.releaseNativeHandle(), host.c_str(), settings);
    if (result != tls::Result::SUCCESS) {
        if (result == tls::Result::CERTIFICATE_EXPIRED) {
            // Read the same C clock used by the SDK verifier. Dashboard time is
            // not sufficient to diagnose a bad runtime epoch or UTC conversion.
            const std::time_t now = std::time(nullptr);
            std::tm utc{};
            if (gmtime_r(&now, &utc)) {
                xodk::debug::output::Print(
                    "<WARN> TLS date rejection for %s; runtime UTC %04d-%02d-%02dT%02d:%02d:%02dZ (epoch %lld)\n",
                    host.c_str(), utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                    utc.tm_hour, utc.tm_min, utc.tm_sec, static_cast<long long>(now));
            } else {
                xodk::debug::output::Print("<WARN> TLS date rejection; runtime UTC conversion failed (epoch %lld)\n",
                                           static_cast<long long>(now));
            }
        }
        return fail(result);
    }
    return true;
}
int TlsStream::read(void *p, size_t n, int ms) {
    impl->timeout = false;
    size_t count = 0;
    auto r = tls::SetTimeout(impl->connection, std::chrono::milliseconds(ms));
    if (r == tls::Result::SUCCESS) r = tls::Receive(impl->connection, std::span(static_cast<std::byte *>(p), n), &count);
    impl->timeout = r == tls::Result::TIMED_OUT;
    if (r == tls::Result::SUCCESS) return static_cast<int>(count);
    if (r == tls::Result::CLOSED) return 0;
    lastError = tls::DescribeResult(r);
    return -1;
}
int TlsStream::write(const void *p, size_t n, int ms) {
    impl->timeout = false;
    size_t count = 0;
    auto r = tls::SetTimeout(impl->connection, std::chrono::milliseconds(ms));
    if (r == tls::Result::SUCCESS) r = tls::Send(impl->connection, std::span(static_cast<const std::byte *>(p), n), &count);
    impl->timeout = r == tls::Result::TIMED_OUT;
    if (r == tls::Result::SUCCESS) return static_cast<int>(count);
    lastError = tls::DescribeResult(r);
    return -1;
}
bool TlsStream::timedOut() const { return impl->timeout; }
void TlsStream::close() {
    if (impl->connection.IsOpen()) (void)tls::SetTimeout(impl->connection, std::chrono::milliseconds(1000));
    tls::Close(impl->connection);
}
