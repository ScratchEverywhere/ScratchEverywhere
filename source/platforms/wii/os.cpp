#include <fat.h>
#include <gccore.h>
#include <log.hpp>
#include <malloc.h>
#include <network.h>
#include <ogc/conf.h>
#include <os.hpp>

extern "C" int socInit(void);
extern "C" int socExit(void);

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    SYS_STDIO_Report(true);
    if (!fatInitDefault()) return false;
    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
    return "Wii";
}

bool OS::isEnhancedPlatform() {
    return false;
}

std::string OS::getFilesystemRootPrefix() {
    return "";
}

std::string OS::getConfigFolderLocation() {
    return getScratchFolderLocation();
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;
    return "/apps/scratch-wii/";
}

std::string OS::getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#else
    return "assets/";
#endif
}

bool OS::isOnline() {
    // TODO: Add an actual way to check if online
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
    return true;
#endif
    return false;
}

static bool networkUp = false;

bool OS::initWifi() {
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
    if (networkUp) return true;
    s32 ret = net_init();
    if (ret < 0) {
        Log::logError("initWifi: net_init failed: " + std::to_string(ret));
        return false;
    }
    socInit();
    networkUp = true;
    return true;
#else
    return false;
#endif
}

void OS::deInitWifi() {
    if (!networkUp) return;
    socExit();
    net_deinit();
    networkUp = false;
}

std::string OS::getUsername() {
    CONF_Init();
    u8 wiiNickname[24];

    if (CONF_GetNickName(wiiNickname) != 0) {
        return std::string(reinterpret_cast<char *>(wiiNickname));
    }
    return "Player";
}

float OS::getDeviceBatteryLevel() {
    return -1.0f;
}

bool OS::getMemoryStats(MemoryStats &out) {
    const size_t arenaLo = reinterpret_cast<size_t>(SYS_GetArena1Lo());
    const size_t arenaHi = reinterpret_cast<size_t>(SYS_GetArena1Hi());
    if (arenaHi < arenaLo) return false;
    size_t remaining = arenaHi - arenaLo;
#ifdef WII
    const size_t arena2Lo = reinterpret_cast<size_t>(SYS_GetArena2Lo());
    const size_t arena2Hi = reinterpret_cast<size_t>(SYS_GetArena2Hi());
    if (arena2Hi > arena2Lo) remaining += arena2Hi - arena2Lo;
#endif
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = remaining + static_cast<size_t>(mi.fordblks);
    s.totalBytes = s.processBytes + s.availableBytes;
    s.largestFreeBlock = remaining;
    out = s;
    return true;
}
