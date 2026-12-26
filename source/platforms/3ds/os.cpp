#include <3ds.h>
#include <array>
#include <iomanip>
#include <iostream>
#include <log.hpp>
#include <malloc.h>
#include <os.hpp>
#include <sstream>

extern "C" u32 __stacksize__ = 128 * 1024;

extern "C" {
extern char *fake_heap_start;
extern char *fake_heap_end;
extern u32 __ctru_heap, __ctru_heap_size;
extern u32 __ctru_linear_heap, __ctru_linear_heap_size;

void __system_allocateHeaps(void) {
    Handle reslimit = 0;
    if (R_FAILED(svcGetResourceLimit(&reslimit, CUR_PROCESS_HANDLE)))
        svcBreak(USERBREAK_PANIC);

    s64 maxCommit = 0, currentCommit = 0;
    ResourceLimitType type = RESLIMIT_COMMIT;
    svcGetResourceLimitLimitValues(&maxCommit, reslimit, &type, 1);
    svcGetResourceLimitCurrentValues(&currentCommit, reslimit, &type, 1);
    svcCloseHandle(reslimit);

    const u32 remaining = (u32)(maxCommit - currentCommit) & ~0xFFF;

    constexpr u32 MIN_LINEAR = 20 * 1024 * 1024;
    constexpr u32 MAX_HEAP = OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN;

    u32 linear = MIN_LINEAR;
    if (remaining - linear > MAX_HEAP) linear = remaining - MAX_HEAP;
    __ctru_linear_heap_size = linear;
    __ctru_heap_size = remaining - linear;

    if (R_FAILED(svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, __ctru_heap_size,
                                  MEMOP_ALLOC, (MemPerm)(MEMPERM_READ | MEMPERM_WRITE))))
        svcBreak(USERBREAK_PANIC);

    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, __ctru_linear_heap_size,
                                  MEMOP_ALLOC_LINEAR, (MemPerm)(MEMPERM_READ | MEMPERM_WRITE))))
        svcBreak(USERBREAK_PANIC);

    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);

    fake_heap_start = (char *)__ctru_heap;
    fake_heap_end = fake_heap_start + __ctru_heap_size;
}
}

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
} // namespace OS

bool OS::init() {
    romfsInit();
    mcuHwcInit();
    return true;
}

void OS::deinit() {
    romfsExit();
    mcuHwcExit();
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

float OS::getDeviceBatteryLevel() {
    u8 batteryLevel;
    if (R_FAILED(MCUHWC_GetBatteryLevel(&batteryLevel))) {
        return -1.0f;
    }

    return static_cast<float>(batteryLevel) / 100.0f;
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
