#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <malloc.h>

#include <log.hpp>
#include <os.hpp>
#include <xodk.hpp>

extern "C" const unsigned long xodk_main_thread_stack_size = 512 * 1024;

namespace OS {

bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;

bool init() {
    xodk::console::storage::MountHardDiskDrives();
    std::error_code error;
    std::filesystem::create_directories(getConfigFolderLocation(), error);
    return !error;
}

void deinit() {
    delete customProjectsPath;
    customProjectsPath = nullptr;
    Log::closeNetworkTrace();
    xodk::network::Shutdown();
}

std::string getFilesystemRootPrefix() {
    return "D:\\";
}

std::string getRomFSLocation() {
#ifdef USE_BUNDLE
    return "";
#else
    return "D:\\";
#endif
}

std::string getConfigFolderLocation() {
    return "E:\\ScratchEverywhere\\";
}

std::string getScratchFolderLocation() {
    return getConfigFolderLocation();
}

std::string getPlatform() {
    return "Xbox";
}

bool getMemoryStats(MemoryStats &out) {
    out = {};
    out.totalBytes = xodk::runtime::memory::GetTotalMemoryBytes();
    out.availableBytes = xodk::runtime::memory::GetAvailableMemoryBytes();

    // Xbox titles share the console RAM with the kernel and device allocations.
    out.processBytes = out.totalBytes - std::min(out.availableBytes, out.totalBytes);
    const struct mallinfo heap = mallinfo();
    out.heapInUse = heap.uordblks;
    out.heapReserved = heap.arena + heap.hblkhd;
    return out.totalBytes != 0;
}

bool isEnhancedPlatform() {
    return xodk::runtime::memory::GetTotalMemoryBytes() > 64u * 1024u * 1024u;
}

bool isOnline() {
    return xodk::network::IsStarted() &&
           xodk::network::GetAddresses().address != xodk::network::ANY_ADDRESS;
}

bool initWifi() {
    if (xodk::network::Initialize(nullptr) != xodk::network::InitializeResult::SUCCESS) return false;
    Log::initNetworkTrace();
    return true;
}

void deInitWifi() {
    // The title owns the shared network; individual requests do not.
}

std::string getUsername() {
    return "Player";
}

} // namespace OS
