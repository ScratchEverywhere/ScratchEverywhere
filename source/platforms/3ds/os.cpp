#include <3ds.h>
#include <array>
#include <iomanip>
#include <iostream>
#include <log.hpp>
#include <malloc.h>
#include <os.hpp>
#include <sstream>

extern "C" u32 __stacksize__ = 128 * 1024;
extern "C" u32 __ctru_linear_heap_size = 20 * 1024 * 1024;

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    romfsInit();
    return true;
}

void OS::deinit() {
    romfsExit();
}

std::string OS::getPlatform() {
    return "3DS";
}

bool OS::isEnhancedPlatform() {
    bool out = false;
    APT_CheckNew3DS(&out);
    return out;
}

std::string OS::getFilesystemRootPrefix() {
    return "sdmc:";
}

std::string OS::getConfigFolderLocation() {
    return getScratchFolderLocation();
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;
    return getFilesystemRootPrefix() + "/3ds/scratch-everywhere/";
}

std::string OS::getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#endif
    return "romfs:/";
}

bool OS::isOnline() {
    if (R_FAILED(acInit())) return true;
    u32 wifiStatus = 0;
    Result res = ACU_GetWifiStatus(&wifiStatus);
    acExit();
    if (R_FAILED(res)) return true;
    return wifiStatus != AC_AP_TYPE_NONE;
}

static uint32_t *socBuffer = nullptr;
static bool socketsUp = false;

bool OS::initWifi() {
    if (socketsUp) return true;

    if (!OS::isOnline()) return false;

    const uint32_t SOC_ALIGN = 0x1000;
    const uint32_t SOC_BUFFERSIZE = 0x100000;

    socBuffer = (uint32_t *)memalign(SOC_ALIGN, SOC_BUFFERSIZE);
    if (socBuffer == NULL) {
        Log::logError("memalign: failed to allocate");
        return false;
    }

    int ret = socInit(socBuffer, SOC_BUFFERSIZE);
    if (ret != 0) {
        std::ostringstream err;
        err << "socInit: 0x" << std::hex << std::setw(8) << std::setfill('0') << ret;
        Log::logError(err.str());
        free(socBuffer);
        socBuffer = nullptr;
        return false;
    }

    socketsUp = true;
    return true;
}

void OS::deInitWifi() {
    if (!socketsUp) return;
    socExit();
    free(socBuffer);
    socBuffer = nullptr;
    socketsUp = false;
}

std::string OS::getUsername() {
    std::array<u16, 0x1C / sizeof(u16)> block{};
    cfguInit();
    CFGU_GetConfigInfoBlk2(0x1C, 0xA0000, reinterpret_cast<u8 *>(block.data()));
    cfguExit();

    std::string username(0x14, '\0');
    const ssize_t length = utf16_to_utf8(reinterpret_cast<u8 *>(username.data()), block.data(), username.size());

    if (length > 0) {
        username.resize(static_cast<size_t>(length));
        return username;
    }
}

extern "C" u32 __ctru_heap_size;
extern "C" u32 __ctru_linear_heap_size;
bool OS::getMemoryStats(MemoryStats &out) {
    const u32 heapSize = envGetHeapSize();
    if (heapSize == 0) return false;

    static bool firstCall = true;
    if (firstCall) {
        firstCall = false;
        if (void *probe = linearAlloc(0x80)) linearFree(probe); // the probe doesn't work until linear mem is allocated
    }
    struct mallinfo mi = mallinfo();
    MemoryStats s;
    s.totalBytes = heapSize;
    s.processBytes = static_cast<size_t>(mi.uordblks);
    s.availableBytes = s.totalBytes > s.processBytes ? s.totalBytes - s.processBytes : 0;
    const u32 linearSize = envGetLinearHeapSize();
    if (linearSize != 0) {
        s.secondaryTotal = linearSize;
        s.secondaryName = "linear";
        s.secondaryAvailable = linearSpaceFree();
    }
    out = s;
    return true;
}
