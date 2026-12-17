#include <fat.h>
#include <filesystem.h>
#include <log.hpp>
#include <malloc.h>
#include <nds.h>
#include <nds/arm9/dldi.h>
#include <os.hpp>
#include <timer.hpp>

/*
    Borrowed Directly From Calico.
    https://github.com/devkitPro/calico/blob/81b75e314d57ed1784545e28554e567f26f572f1/include/calico/nds/pm.h  
*/

#define PM_BATT_CHARGING  (1U<<7)

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    cpuStartTiming(0);

    if (!isEnhancedPlatform()) {
        dldiSetMode(DLDI_MODE_AUTODETECT);
        if (!fatInitDefault()) {
            consoleDemoInit();
            Log::logError("FAT init failed!\nUsing an emulator? Be sure to\nenable SD card emulation in your emulator settings!");
            Timer t(true);
            while (!t.hasElapsed(10000))
                swiWaitForVBlank();
            return false;
        }
    }

    if (!nitroFSInit(NULL)) {
        consoleDemoInit();
        Log::logError("NitroFS init failed!");
        Timer t(true);
        while (!t.hasElapsed(10000))
            swiWaitForVBlank();
        return false;
    }

    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
    return "DS";
}

bool OS::isEnhancedPlatform() {
    return isDSiMode();
}

static std::string filesystemRoot = "";
std::string OS::getFilesystemRootPrefix() {
    if (filesystemRoot == "") filesystemRoot = std::string(fatGetDefaultDrive());
    return filesystemRoot;
}

std::string OS::getConfigFolderLocation() {
    return getScratchFolderLocation();
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;
    return getFilesystemRootPrefix() + "scratch-ds/";
}

std::string OS::getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#endif
    return "nitro:/";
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
    // TODO: Implement
    return "Player";
}

float OS::getDeviceBatteryLevel() {
    u32 battery_level = getBatteryLevel() & ~PM_BATT_CHARGING;
    return  static_cast<float>(battery_level) / 15.0f;
}

bool OS::getMemoryStats(MemoryStats &out) {
    const size_t heapStart = reinterpret_cast<size_t>(getHeapStart());
    const size_t heapLimit = reinterpret_cast<size_t>(getHeapLimit());
    if (heapLimit <= heapStart) return false;
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.totalBytes = heapLimit - heapStart;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = s.totalBytes > s.processBytes ? s.totalBytes - s.processBytes : 0;
    out = s;
    return true;
}
