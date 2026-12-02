#include <net/tls.hpp>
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
    auto result = tls::LoadCertificateAuthorities(impl->authorities, tls::DISC_CA_BUNDLE_PATH);
    if (result != tls::Result::SUCCESS) {
        lastError = tls::DescribeResult(result);
        return false;
    }
    tls::ClientSettings settings;
    settings.authorities = &impl->authorities;
    settings.timeout = std::chrono::milliseconds(ms);
    settings.validityDates = tls::ValidityDates::ALWAYS_CHECK;
    result = tls::Secure(impl->connection, impl->socket.releaseNativeHandle(), host.c_str(), settings);
    if (result != tls::Result::SUCCESS) {
        lastError = tls::DescribeResult(result);
        return false;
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
    if(impl->connection.IsOpen()) (void)tls::SetTimeout(impl->connection,std::chrono::milliseconds(1000));
    tls::Close(impl->connection);
}
