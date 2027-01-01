#include <cstddef>
#include <xsdk/kernel.h>

static bool se_xbox360Random(void *buf, size_t len) {
    if (!buf || len == 0) return false;
    XeCryptRandom(buf, static_cast<uint32_t>(len));
    return true;
}
#define SE_NET_RANDOM(buf, len) se_xbox360Random(buf, len)

#include <socket_bsd.hpp>
