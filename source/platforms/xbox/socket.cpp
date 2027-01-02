#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
#include <xodk/network/tls.hpp>
static bool se_xodk_random(void *p, size_t n) { return xodk::network::tls::GenerateRandom(std::span(static_cast<std::byte *>(p), n)) == xodk::network::tls::Result::SUCCESS; }
#define SE_NET_RANDOM(p, n) se_xodk_random(p, n)
#include <socket_bsd.hpp>

int SE_Socket::releaseNativeHandle() {
    int fd = impl->fd;
    impl->fd = SE_SOCK_INVALID;
    return fd;
}
#endif