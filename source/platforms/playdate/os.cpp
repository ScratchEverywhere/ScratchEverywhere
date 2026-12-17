#include <os.hpp>
#include <playdate.hpp>

extern "C" {
PlaydateAPI *se_pd = nullptr;
}

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    std::string folder = getScratchFolderLocation();
    while (!folder.empty() && folder.back() == '/')
        folder.pop_back();
    if (!folder.empty()) se_pd->file->mkdir(folder.c_str());
    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
    return "Playdate";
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
    return "scratch-everywhere/";
}

std::string OS::getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#endif
    return "romfs/";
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

float OS::getBatteryLevel() {
    return se_pd->system->getBatteryPercentage() / 100.0f;
}

#if TARGET_PLAYDATE
#include <malloc.h>

extern "C" void se_heap_stats(size_t *arena, size_t *taken, size_t *smallInUse, size_t *largestFree);

bool OS::getMemoryStats(MemoryStats &out) {
    size_t arena, taken, smallInUse, largestFree;
    se_heap_stats(&arena, &taken, &smallInUse, &largestFree);
    if (arena == 0) return false;
    const struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.totalBytes = arena;
    s.heapInUse = smallInUse + static_cast<size_t>(mi.uordblks);
    s.processBytes = s.heapInUse;
    s.heapReserved = taken;
    s.availableBytes = arena - s.heapInUse;
    s.largestFreeBlock = largestFree + static_cast<size_t>(mi.keepcost);
    out = s;
    return true;
}
#else // simulator
bool OS::getMemoryStats(MemoryStats &out) {
    (void)out;
    return false;
}
#endif
