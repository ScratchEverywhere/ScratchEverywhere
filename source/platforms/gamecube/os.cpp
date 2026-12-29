#include <fat.h>
#include <malloc.h>
#include <ogc/consol.h>
#include <ogc/exi.h>
#include <ogc/system.h>
#include <os.hpp>

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    if ((SYS_GetConsoleType() & SYS_CONSOLE_MASK) == SYS_CONSOLE_DEVELOPMENT) {
        CON_EnableBarnacle(EXI_CHANNEL_0, EXI_DEVICE_1);
    }
    CON_EnableGecko(EXI_CHANNEL_1, true);
    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
    return "GameCube";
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
    return "/scratch-gamecube/";
}

std::string OS::getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#else
    return "assets/";
#endif
}

bool OS::isOnline() {
    return false;
}

bool OS::initWifi() {
    return false;
}

void OS::deInitWifi() {
}

std::string OS::getUsername() {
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
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = remaining + static_cast<size_t>(mi.fordblks);
    s.totalBytes = s.processBytes + s.availableBytes;
    s.largestFreeBlock = remaining;
    out = s;
    return true;
}
