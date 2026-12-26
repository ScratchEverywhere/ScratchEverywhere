#pragma once
// Narrow adapters for the existing NV2A platform calls; XODK owns the devices.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <xodk.hpp>
using ULONG = uint32_t;
using DWORD = uint32_t;
inline DWORD GetTickCount() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
constexpr unsigned PAGE_READWRITE = 0, PAGE_WRITECOMBINE = 1;
inline void *MmAllocateContiguousMemoryEx(size_t n, uintptr_t, uintptr_t hi, size_t alignment, unsigned flags) {
    return xodk::runtime::memory::AllocateContiguous(n, flags & PAGE_WRITECOMBINE ? xodk::runtime::memory::CacheMode::WRITE_COMBINED : xodk::runtime::memory::CacheMode::CACHED, alignment ? alignment : 4096, hi < 0x03ffafff ? hi : 0x03ffafff);
}
inline void MmFreeContiguousMemory(void *p) { xodk::runtime::memory::FreeContiguous(p); }
inline uintptr_t MmGetPhysicalAddress(const void *p) { return xodk::runtime::memory::GetPhysicalAddress(p); }
struct MM_STATISTICS {
    uint32_t Length, TotalPhysicalPages, AvailablePages;
};
inline int MmQueryStatistics(MM_STATISTICS *p) {
    p->TotalPhysicalPages = xodk::runtime::memory::GetTotalMemoryBytes() / 4096;
    p->AvailablePages = xodk::runtime::memory::GetAvailableMemoryBytes() / 4096;
    return 0;
}
#define NT_SUCCESS(s) ((s) >= 0)
struct VIDEO_MODE {
    int width, height, bpp, refresh;
};
constexpr int REFRESH_DEFAULT = 0;
inline VIDEO_MODE XVideoGetMode() {
    auto m = xodk::graphics::video::GetMode();
    return {m.width, m.height, m.bitsPerPixel, m.refreshHz};
}
inline bool XVideoSetMode(int w, int h, int b, int r) { return xodk::graphics::video::SetMode(w, h, b, r); }
inline unsigned XVideoGetEncoderSettings() { return xodk::graphics::video::GetEncoderSettings(); }
constexpr unsigned VENC_MODE_WIDESCREEN = 0x10000, VENC_MODE_720P = 0x20000, VENC_MODE_1080I = 0x40000, VENC_MODE_480P = 0x80000, VIDEO_ADAPTER_MASK = 0xff;
inline bool XVideoListModes(VIDEO_MODE *m, int b, int r, void **p) {
    xodk::graphics::video::ModeListPosition pos{reinterpret_cast<uintptr_t>(*p)};
    xodk::graphics::video::VideoMode v;
    bool ok = xodk::graphics::video::NextMode(pos, b, r, &v);
    *p = reinterpret_cast<void *>(pos.next);
    if (ok) *m = {v.width, v.height, v.bitsPerPixel, v.refreshHz};
    return ok;
}
inline void XVideoSetVideoEnable(bool enabled) { xodk::graphics::video::SetOutputEnabled(enabled); }
inline void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
using CRITICAL_SECTION = std::recursive_mutex;
inline void InitializeCriticalSection(CRITICAL_SECTION *) {}
inline void EnterCriticalSection(CRITICAL_SECTION *p) { p->lock(); }
inline void LeaveCriticalSection(CRITICAL_SECTION *p) { p->unlock(); }
#define debugPrint xodk::debug::output::Print
#define DbgPrint xodk::debug::output::Print
