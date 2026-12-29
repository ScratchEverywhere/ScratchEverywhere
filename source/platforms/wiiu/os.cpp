#include <coreinit/debug.h>
#include <coreinit/memheap.h>
#include <malloc.h>
#include <nn/act.h>
#include <os.hpp>
#include <unistd.h>
#include <whb/log_udp.h>
#include <whb/sdcard.h>

#include <vpad/input.h>

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    WHBLogUdpInit();

    if (!WHBMountSdCard()) {
        OSFatal("Failed to mount sd card.");
        return false;
    }
    nn::act::Initialize();
    return true;
}

void OS::deinit() {
    WHBUnmountSdCard();
    nn::act::Finalize();
}

std::string OS::getPlatform() {
    return "Wii U";
}

bool OS::isEnhancedPlatform() {
    return false;
}

std::string OS::getFilesystemRootPrefix() {
    return std::string(WHBGetSdCardMountPath());
}

std::string OS::getConfigFolderLocation() {
    return getScratchFolderLocation();
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;
    return getFilesystemRootPrefix() + "/wiiu/scratch-wiiu/";
}

std::string OS::getRomFSLocation() {
    return "";
}

bool OS::isOnline() {
    return false;
}

bool OS::initWifi() {
    return true;
}

void OS::deInitWifi() {
}

std::string OS::getUsername() {
    int16_t miiName[256];

    nn::act::GetMiiName(miiName);
    return std::string(miiName, miiName + sizeof(miiName) / sizeof(miiName[0]));
}

float OS::getDeviceBatteryLevel() {
    VPADStatus status;
    VPADReadError error = VPAD_READ_SUCCESS;
    if (VPADRead(VPAD_CHAN_0, &status, 1, &error) < 1 || error != VPAD_READ_SUCCESS) return -1.0f;

    return static_cast<float>(status.battery) / 6.0f;
}

bool OS::getMemoryStats(MemoryStats &out) {
    MEMHeapHandle mem2 = MEMGetBaseHeapHandle(MEM_BASE_HEAP_MEM2);
    if (!mem2) return false;
    void *brk = sbrk(0);
    if (brk == reinterpret_cast<void *>(-1)) return false;
    const size_t cur = reinterpret_cast<size_t>(brk);
    const size_t end = reinterpret_cast<size_t>(mem2->dataEnd);
    const size_t remaining = end > cur ? end - cur : 0;
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = remaining + static_cast<size_t>(mi.fordblks);
    s.totalBytes = s.processBytes + s.availableBytes;
    s.largestFreeBlock = remaining;
    out = s;
    return true;
}
