#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <platforms/xodk/libc_compat.h>
extern "C" int utime(const char *path, const struct utimbuf *times) {
    std::error_code error;
    auto stamp = times ? std::chrono::system_clock::from_time_t(times->modtime) : std::chrono::system_clock::now();
    std::filesystem::last_write_time(path, std::chrono::file_clock::from_sys(stamp), error);
    if (error) {
        errno = error.value();
        return -1;
    }
    return 0;
}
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
