#pragma once
#include <cstddef>
#include <se_export.hpp>
#include <settings.hpp>
#include <string>

namespace OS {

extern bool toExit;
extern bool loadedSettings;
extern std::string *customProjectsPath;

#if defined(__PC__) && !defined(__EMSCRIPTEN__)
#define SE_FILE_DROP
#endif

#ifdef SE_FILE_DROP
extern std::string pendingOpenFile;
#endif

/**
 * Initialize platform specific stuffs
 */
SE_EXPORT bool init();

/**
 * Deinit platform specific stuffs
 */
SE_EXPORT void deinit();

/**
 * @return `true` if the platform is a "pro" version of the platform, e.g: New 3DS, DSi
 */
SE_EXPORT bool isEnhancedPlatform();

/**
 * @return "sdmc:", etc
 */
SE_EXPORT std::string getFilesystemRootPrefix();

/**
 * If a custom Scratch folder path is defined, this returns that path. Otherwise returns an empty string.
 */
inline std::string getCustomScratchFolderLocation() {
    if (!loadedSettings) {
        loadedSettings = true;

        sejson::Mut json = SettingsManager::getConfigSettings();

        if (json.contains("ProjectsPath") && json["ProjectsPath"].is_string() && json.contains("UseProjectsPath") && json["UseProjectsPath"].is_boolean() && json["UseProjectsPath"].get<bool>()) customProjectsPath = new std::string(json["ProjectsPath"].get<std::string>());
    }

    if (customProjectsPath != nullptr) return customProjectsPath->back() == '/' ? *customProjectsPath : *customProjectsPath + "/";
    else return "";
}

/**
 * Gets the location of the current OS's config folder.
 * This is where all settings (both global, and project settings) are stored.
 * @return The string of the current OS's config folder.
 */
SE_EXPORT std::string getConfigFolderLocation();

/**
 * Gets the location of the current device's Scratch data folder.
 * This is where the user should put their .sb3 Scratch projects.
 * @return The string of the current device's Scratch data folder.
 */
SE_EXPORT std::string getScratchFolderLocation();

/**
 * Gets the location of the `RomFS`, the embedded filesystem within the executable.
 * This function should be used whenever you need to load an asset from say, the `gfx` folder.
 * @return The location of the RomFS. e.g: Switch and 3DS will be `romfs:/`.
 */
SE_EXPORT std::string getRomFSLocation();

#if defined(__XBOX__)
/**
 * Normalizes disk paths for Xbox filesystem by converting forward slashes to backslashes.
 */
inline std::string normalizePath(const std::string &path) {
    std::string p = path;
    for (char &c : p) {
        if (c == '/') c = '\\';
    }
    return p;
}
#else
inline std::string normalizePath(const std::string &path) {
    return path;
}
#endif

/**
 * Get the current platform that's running the app.
 * @return The string of the current platform. `3DS`, `Wii`, etc.
 */
SE_EXPORT std::string getPlatform();

/**
 * Checks if the device is connected to the internet.
 */
SE_EXPORT bool isOnline();

/**
 * Initializes the internet.
 */
SE_EXPORT bool initWifi();

/**
 * De-Initializes the internet.
 */
SE_EXPORT void deInitWifi();

/**
 * Gets the device's nickname, or the user's custom username if set.
 */
SE_EXPORT std::string getUsername();

/**
 * Gets the device's battery level between 0 and 1.
 */
SE_EXPORT float getBatteryLevel();
SE_EXPORT float getDeviceBatteryLevel();

struct MemoryStats {
    size_t totalBytes = 0;       // total bytes we can use (system RAM, heap size, etc.)
    size_t availableBytes = 0;   // available memory
    size_t processBytes = 0;     // used bytes by the entire app (all threads)
    size_t largestFreeBlock = 0; // largest single allocation that would succeed (fragmentation)
    size_t secondaryTotal = 0;   // separate pool such as 3DS linear memory (0 if none)
    size_t secondaryAvailable = 0;
    const char *secondaryName = nullptr; // what the separate pool is called: "linear" (3DS), "cdram" (Vita)
    size_t heapInUse = 0;                // malloc'd bytes the app holds (0 if unknown).
    size_t graphicsBytes = 0;            // memory the OS says the process holds for graphics, textures included (0 if it can't say)
    size_t heapReserved = 0;             // bytes the allocator has taken from the OS, including freed ones it hasn't returned
};

SE_EXPORT bool getMemoryStats(MemoryStats &out);
#ifdef VITA // SDL2 uses an arena for Graphics Memory on Vita
void captureTexturePool();
void setTexturePoolUsage(size_t (*usedBytes)());
#endif
} // namespace OS

#ifdef __XBOX__
#include "xbox/xbox_iostream_injector.hpp"
#endif
