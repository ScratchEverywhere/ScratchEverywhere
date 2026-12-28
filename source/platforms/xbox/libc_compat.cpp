#include <atomic>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <platforms/xbox/libc_compat.h>
extern "C" char *_mktemp(char *name) {
    size_t n = std::strlen(name);
    if (n < 6 || std::strcmp(name + n - 6, "XXXXXX")) {
        errno = EINVAL;
        if (n) name[0] = 0;
        return name;
    }
    static std::atomic<unsigned> next{1};
    for (unsigned attempt = 0; attempt < 128; ++attempt) {
        unsigned value = next.fetch_add(1);
        for (unsigned j = 0; j < 6; ++j) {
            name[n - 1 - j] = "0123456789abcdefghijklmnopqrstuvwxyz"[value % 36];
            value /= 36;
        }
        std::error_code error;
        if (!std::filesystem::exists(name, error) && !error) return name;
    }
    name[0] = 0;
    errno = EEXIST;
    return name;
}
