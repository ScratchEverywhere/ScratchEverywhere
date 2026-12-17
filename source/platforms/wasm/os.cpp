#include <emscripten/heap.h>
#include <emscripten/html5.h>
#include <malloc.h>
#include <os.hpp>

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
    return "WASM";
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
    return "/scratch-everywhere/";
}

std::string OS::getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#endif
    return "/romfs/";
}

bool OS::isOnline() {
    // TODO: Add an actual way to check if online
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
    return true;
#endif
    return false;
}

bool OS::initWifi() {
    return true;
}

void OS::deInitWifi() {
}

std::string OS::getUsername() {
    return "Player";
}

float OS::getDeviceBatteryLevel() {
    EmscriptenBatteryEvent batteryState;
    if (emscripten_get_battery_status(&batteryState) != EMSCRIPTEN_RESULT_SUCCESS) {
        return -1.0f;
    }
    
    return static_cast<float>(batteryState.level);
}

bool OS::getMemoryStats(MemoryStats &out) {
    const size_t heapMax = emscripten_get_heap_max();
    if (heapMax == 0) return false;
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.totalBytes = heapMax;
    s.processBytes = emscripten_get_heap_size();
    const size_t used = static_cast<size_t>(mi.uordblks);
    s.availableBytes = heapMax > used ? heapMax - used : 0;
    out = s;
    return true;
}
