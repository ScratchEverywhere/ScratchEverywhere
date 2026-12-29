#include <cerrno>
#include <cstdio>
#include <filesystem.hpp>
#include <log.hpp>
#include <new>
#include <os.hpp>
#include <platforms/xbox360/diagnostics.hpp>
#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/net.h>
#include <xsdk/thread.h>
#include <xsdk/xam.h>

namespace {
/// Records where the title's memory went before operator new gives up. Must not allocate.
void reportOutOfMemory() {
    std::set_new_handler(nullptr);
    MM_QUERY_STATISTICS_RESULT stats = {};
    stats.size = sizeof(stats);
    if (!NT_SUCCESS(MmQueryStatistics(&stats))) return;
    const auto kib = [](uint32_t pages) { return static_cast<unsigned>(pages) * 4; };
    xsdk_log_write("SE FATAL: out of memory: available=%u KB heap=%u KB gpu/physical=%u KB image=%u KB stack=%u KB",
                   kib(stats.title.available_pages), kib(stats.title.heap_pages), kib(stats.title.physical_pages),
                   kib(stats.title.image_pages), kib(stats.title.stack_pages));
}
} // namespace

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;

bool init() {
    toExit = false;
    std::set_new_handler(reportOutOfMemory);
    Xbox360Diagnostics::open();
    const auto directory = FileSystem::createDirectory(getConfigFolderLocation());
    if (!directory) Log::logWarning("Configuration directory unavailable: " + directory.error());
#ifdef SE_TRACE_LOG_HOST
    // Bounded non-blocking readiness check: skip sleeping if Ethernet link is absent.
    uint32_t link = 0;
    if (xsdk_net_link(&link) == 0 && (link & XSDK_NET_LINK_ACTIVE) != 0) {
        struct in_addr addr {};
        int addrErr = EAGAIN;
        for (int attempt = 0; attempt < 10; ++attempt) {
            addrErr = xsdk_net_address(&addr);
            if (addrErr != EAGAIN) break;
            xsdk_thread_sleep(50);
        }
        if (addrErr == 0) {
            Log::initNetworkTrace();
        }
    }
#endif
    return true;
}
void deinit() {
    delete customProjectsPath;
    customProjectsPath = nullptr;
    loadedSettings = false;
    Log::log("Xbox 360 platform shutdown complete");
    Log::closeNetworkTrace();
    Xbox360Diagnostics::close();
}
std::string getFilesystemRootPrefix() { return "game:"; }
std::string getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#endif
    return "game:/romfs/";
}
std::string getConfigFolderLocation() { return "game:/scratch-everywhere-xbox360/"; }
std::string getScratchFolderLocation() { return getConfigFolderLocation(); }
std::string getPlatform() { return "Xbox 360"; }
bool isEnhancedPlatform() { return false; }
bool isOnline() {
    // XSDK/XAM owns the network for the title's lifetime. Socket references and
    // optional telemetry must not determine the availability reported to menus.
    uint32_t link = 0;
    struct in_addr addr {};
    return xsdk_net_link(&link) == 0 && (link & XSDK_NET_LINK_ACTIVE) != 0 &&
           xsdk_net_address(&addr) == 0;
}
bool initWifi() {
    if (isOnline()) return true;
    uint32_t link = 0;
    const int linkErr = xsdk_net_link(&link);
    if (linkErr != 0 || (link & XSDK_NET_LINK_ACTIVE) == 0) {
        char message[96];
        snprintf(message, sizeof message, "Xbox 360 network link unavailable (err=%d, link=0x%08X)", linkErr, static_cast<unsigned>(link));
        Log::logWarning(message);
        return false;
    }
    struct in_addr addr {};
    int addrErr = EAGAIN;
    for (int attempt = 0; attempt < 30; ++attempt) {
        addrErr = xsdk_net_address(&addr);
        if (addrErr != EAGAIN) break;
        xsdk_thread_sleep(100);
    }
    if (addrErr != 0) {
        Log::logWarning("Xbox 360 network address unavailable (err=" + std::to_string(addrErr) + ")");
        return false;
    }
    Log::log("Xbox 360 network initialized");
#ifdef SE_TRACE_LOG_HOST
    Log::initNetworkTrace();
#endif
    return true;
}
void deInitWifi() {
    // Releasing the final socket user does not stop XAM's title-wide network.
}
std::string getUsername() {
    uint32_t userIndex = 0;
    char gamertag[XSDK_XAM_GAMERTAG_BYTES]{};
    if (xsdk_xam_signed_in_user(&userIndex, gamertag) == ERROR_SUCCESS && gamertag[0] != '\0') {
        return std::string(gamertag);
    }
    return "Player";
}

float getDeviceBatteryLevel() {
    return -1.0f;
}
} // namespace OS

extern "C" int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
    (void)data;
    if (output && len > 0) {
        XeCryptRandom(output, static_cast<uint32_t>(len));
    }
    if (olen) *olen = len;
    return 0;
}

bool OS::getMemoryStats(MemoryStats &out) {
    MM_QUERY_STATISTICS_RESULT stats = {};
    stats.size = sizeof(stats);
    if (!NT_SUCCESS(MmQueryStatistics(&stats))) return false;

    constexpr size_t pageSize = 4096;
    const MM_QUERY_STATISTICS_SECTION &title = stats.title;
    const size_t usedPages = static_cast<size_t>(title.heap_pages) + title.physical_pages + title.image_pages + title.stack_pages;
    MemoryStats s;
    s.availableBytes = static_cast<size_t>(title.available_pages) * pageSize;
    s.processBytes = usedPages * pageSize;
    s.totalBytes = s.availableBytes + s.processBytes;
    if (s.totalBytes == 0) return false;
    out = s;
    return true;
}
