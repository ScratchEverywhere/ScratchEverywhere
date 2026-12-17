#include <algorithm>
#include <log.hpp>
#include <malloc.h>
#include <os.hpp>
#include <psp2/apputil.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/net/http.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/system_param.h>
#include <psp2/touch.h>
#include <psp2/power.h> 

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
    return "Vita";
}

bool OS::isEnhancedPlatform() {
    return false;
}

std::string OS::getFilesystemRootPrefix() {
    return "ux0:";
}

std::string OS::getConfigFolderLocation() {
    return getScratchFolderLocation();
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;
    return getFilesystemRootPrefix() + "data/scratch-vita/";
}

std::string OS::getRomFSLocation() {
    return "";
}

bool OS::isOnline() {
    // TODO: Add an actual way to check if online
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
    return true;
#endif
    return false;
}

static void *netMemory = nullptr;
static bool networkUp = false;

bool OS::initWifi() {
    if (networkUp) return true;

    Log::log("[Vita] Loading module SCE_SYSMODULE_NET");
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);

    Log::log("[Vita] Running sceNetInit");
    SceNetInitParam netInitParam;
    int size = 1 * 1024 * 1024;
    netMemory = malloc(size);
    if (netMemory == nullptr) return false;
    netInitParam.memory = netMemory;
    netInitParam.size = size;
    netInitParam.flags = 0;
    if (sceNetInit(&netInitParam) < 0) {
        free(netMemory);
        netMemory = nullptr;
        return false;
    }

    Log::log("[Vita] Running sceNetCtlInit");
    sceNetCtlInit();
    networkUp = true;
    return true;
}

void OS::deInitWifi() {
    if (!networkUp) return;
    sceNetCtlTerm();
    sceNetTerm();
    free(netMemory);
    netMemory = nullptr;
    networkUp = false;
}

std::string OS::getUsername() {
    static SceChar8 usernameBuffer[SCE_SYSTEM_PARAM_USERNAME_MAXSIZE];

    int result = sceAppUtilSystemParamGetString(
        SCE_SYSTEM_PARAM_ID_USERNAME,
        usernameBuffer,
        sizeof(usernameBuffer));

    if (result >= 0) {
        return std::string(reinterpret_cast<char *>(usernameBuffer));
    }

    return "Player";
}

float OS::getDeviceBatteryLevel() {
    int battery_level = scePowerGetBatteryLifePercent();
    if (battery_level < 0) {
        return -1.0f;
    }

    return static_cast<float>(battery_level) / 100.0f;
}

namespace {
size_t texturePoolCapacity = 0;
size_t (*texturePoolUsed)() = nullptr;
} // namespace

void OS::captureTexturePool() {
    SceKernelFreeMemorySizeInfo info;
    info.size = sizeof(info);
    if (sceKernelGetFreeMemorySize(&info) < 0 || info.size_cdram <= 0) return;
    const size_t align = 256 * 1024;
    size_t pool = (static_cast<size_t>(info.size_cdram) + align - 1) & ~(align - 1);
    if (pool > static_cast<size_t>(info.size_cdram)) pool = ((static_cast<size_t>(info.size_cdram) - align) + align - 1) & ~(align - 1);
    texturePoolCapacity = pool;
}

void OS::setTexturePoolUsage(size_t (*usedBytes)()) {
    texturePoolUsed = usedBytes;
}

extern unsigned int _newlib_heap_size_user __attribute__((weak));
bool OS::getMemoryStats(MemoryStats &out) {
    const size_t heapSize = (&_newlib_heap_size_user != nullptr) ? _newlib_heap_size_user : 128 * 1024 * 1024;
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.totalBytes = heapSize;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = heapSize > s.processBytes ? heapSize - s.processBytes : 0;

    SceKernelFreeMemorySizeInfo info;
    info.size = sizeof(info);
    if (texturePoolCapacity && texturePoolUsed) {
        const size_t used = std::min(texturePoolUsed(), texturePoolCapacity);
        s.secondaryTotal = texturePoolCapacity;
        s.secondaryName = "texture pool";
        s.secondaryAvailable = texturePoolCapacity - used;
    } else if (sceKernelGetFreeMemorySize(&info) >= 0 && info.size_cdram >= 0) {
        static size_t cdramBaseline = 0;
        cdramBaseline = std::max(cdramBaseline, static_cast<size_t>(info.size_cdram));
        s.secondaryTotal = cdramBaseline;
        s.secondaryName = "cdram";
        s.secondaryAvailable = static_cast<size_t>(info.size_cdram);
    }
    out = s;
    return true;
}
