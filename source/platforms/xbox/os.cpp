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
    // Provide the SDK's text screen before networking and the renderer start.
    if (xodk::graphics::video::SetMode(640, 480, 32, 0)) {
        xodk::debug::screen::Clear();
    } else {
        Log::logWarning("Could not initialize the Xbox startup text screen.");
    }
    Log::log("Initializing Xbox platform...");
    xodk::console::storage::MountHardDiskDrives();

    std::error_code error;
    std::filesystem::create_directories(getConfigFolderLocation(), error);
    if (error) {
        Log::logError("Failed to create Xbox configuration directory: " + error.message());
        return false;
    }

    MemoryStats memory;
    if (getMemoryStats(memory)) {
        constexpr size_t mib = 1024 * 1024;
        Log::log("Detected RAM: " + std::to_string(memory.totalBytes / mib) +
                 " MiB; available: " + std::to_string(memory.availableBytes / mib) +
                 " MiB; configuration: " + (isEnhancedPlatform() ? "expanded" : "standard 64 MiB"));
    } else {
        Log::logWarning("Xbox memory statistics are unavailable.");
    }

#ifdef USE_BUNDLE
    Log::log("Assets: embedded ROMFS.");
#else
    Log::log("Assets: disk-backed, rooted at " + getRomFSLocation());
#endif

    // Networking failure must not prevent local projects from running.
    initWifi();
    Log::log("Xbox platform initialized.");
    return true;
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
    Log::log("Initializing Xbox network...");
    const auto result = xodk::network::Initialize(nullptr);
    if (result != xodk::network::InitializeResult::SUCCESS) {
        Log::logWarning(std::string("Xbox network initialization failed: ") +
                        xodk::network::DescribeInitializeResult(result));
        return false;
    }

    Log::initNetworkTrace();
    const auto addresses = xodk::network::GetAddresses();
    Log::log("IP address.. " + xodk::network::FormatAddress(addresses.address));
    Log::log("Netmask..... " + xodk::network::FormatAddress(addresses.subnetMask));
    Log::log("Gateway..... " + xodk::network::FormatAddress(addresses.gateway));
    Log::log("Xbox network initialized successfully.");
    return true;
}

void deInitWifi() {
    // The title owns the shared network; individual requests do not.
}

std::string getUsername() {
    return "Player";
}

} // namespace OS
