#include <cstdio>
#include <log.hpp>
#include <malloc.h>
#include <os.hpp>
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_apctl.h>
#include <pspnet_inet.h>
#include <pspnet_resolver.h>
#include <psppower.h>
#include <pspsysmem.h>
#include <psputility.h>
#include <string>
#include <unistd.h>

#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
PSP_HEAP_THRESHOLD_SIZE_KB(1024);
PSP_HEAP_SIZE_KB(-2048);
#endif

extern "C" SceUID __psp_heap_blockid;
static size_t heapCapacity = 0;

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
static bool netModulesLoaded = false;
#endif

static size_t measureHeapCapacity() {
    if (__psp_heap_blockid <= 0) return 0;
    char *bottom = static_cast<char *>(sceKernelGetBlockHeadAddr(__psp_heap_blockid));
    char *current = static_cast<char *>(sbrk(0));
    if (!bottom || current == reinterpret_cast<char *>(-1)) return 0;

    size_t fits = 0, fails = 64u * 1024 * 1024;
    while (fails - fits > 4096) {
        const size_t step = fits + (fails - fits) / 2;
        if (sbrk(static_cast<ptrdiff_t>(step)) != reinterpret_cast<void *>(-1)) {
            sbrk(-static_cast<ptrdiff_t>(step));
            fits = step;
        } else {
            fails = step;
        }
    }
    return static_cast<size_t>(current - bottom) + fits;
}

bool OS::init() {
    heapCapacity = measureHeapCapacity();
    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
    return "PSP";
}

bool OS::isEnhancedPlatform() {
    return false;
}

std::string OS::getFilesystemRootPrefix() {
    return "ms0:";
}

std::string OS::getConfigFolderLocation() {
    return getScratchFolderLocation();
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;
    return getFilesystemRootPrefix() + "/scratch-psp/";
}

std::string OS::getRomFSLocation() {
#ifndef USE_BUNDLE
    return "assets/";
#else
    return "";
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

static void deInitNetStack() {
    sceNetResolverTerm();
    sceNetApctlTerm();
    sceNetInetTerm();
    sceNetTerm();
}

#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
static bool netFail(const char *step, int code) {
    char hex[16];
    snprintf(hex, sizeof(hex), "0x%08X", (unsigned)code);
    Log::logError(std::string("initWifi: ") + step + " failed: " + hex);
    return false;
}
#endif

bool OS::initWifi() {
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
    if (networkUp) return true;

    if (sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON) >= 0) {
        if (sceUtilityLoadNetModule(PSP_NET_MODULE_INET) >= 0) netModulesLoaded = true;
        else sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
    }

    int ret;
    if (!netModulesLoaded) return netFail("load net modules in OS::init", 0);

    if ((ret = sceNetInit(0x20000, 0x20, 0x1000, 0x20, 0x1000)) < 0) {
        deInitNetStack();
        return netFail("sceNetInit", ret);
    }
    if ((ret = sceNetInetInit()) < 0) {
        deInitNetStack();
        return netFail("sceNetInetInit", ret);
    }
    if ((ret = sceNetResolverInit()) < 0) {
        deInitNetStack();
        return netFail("sceNetResolverInit", ret);
    }
    if ((ret = sceNetApctlInit(0x1600, 0x42)) < 0) {
        deInitNetStack();
        return netFail("sceNetApctlInit", ret);
    }

    int config = 1;
    for (int i = 1; i <= 32; i++) {
        if (sceUtilityCheckNetParam(i) == 0) {
            config = i;
            break;
        }
    }
    if ((ret = sceNetApctlConnect(config)) != 0) {
        deInitNetStack();
        return netFail("sceNetApctlConnect", ret);
    }

    int state = 0;
    for (int waited = 0; waited < 30000 && state != PSP_NET_APCTL_STATE_GOT_IP; waited += 50) {
        sceNetApctlGetState(&state);
        if (state != PSP_NET_APCTL_STATE_GOT_IP) sceKernelDelayThread(50 * 1000);
    }

    if (state != PSP_NET_APCTL_STATE_GOT_IP) {
        sceNetApctlDisconnect();
        deInitNetStack();
        return netFail("get an IP address (apctl state)", state);
    }

    networkUp = true;
    return true;
#else
    return false;
#endif
}

void OS::deInitWifi() {
    if (!networkUp) return;
    sceNetApctlDisconnect();
    deInitNetStack();
    networkUp = false;
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
    if (netModulesLoaded) {
        sceUtilityUnloadNetModule(PSP_NET_MODULE_INET);
        sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
        netModulesLoaded = false;
    }
#endif
}

std::string OS::getUsername() {
    // TODO: implement
    return "Player";
}

float OS::getDeviceBatteryLevel() {
    int battery_level = scePowerGetBatteryLifePercent();
    if (battery_level < 0 || scePowerIsBatteryExist() != 1) {
        return -1.0f;
    }

    return static_cast<float>(battery_level) / 100.0f;
}

bool OS::getMemoryStats(MemoryStats &out) {
    if (heapCapacity == 0) return false;
    const struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.totalBytes = heapCapacity;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = heapCapacity > s.processBytes ? heapCapacity - s.processBytes : 0;
    s.heapInUse = static_cast<size_t>(mi.uordblks);
    s.heapReserved = static_cast<size_t>(mi.arena);
    out = s;
    return true;
}
