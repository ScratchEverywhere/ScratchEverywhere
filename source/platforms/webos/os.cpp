#include <cstdio>
#include <os.hpp>
#include <pwd.h>
#include <unistd.h>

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
    return "webOS TV";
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
    return getFilesystemRootPrefix() + "projects/";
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

bool OS::initWifi() {
    return true;
}

void OS::deInitWifi() {
}

std::string OS::getUsername() {
    uid_t uid = geteuid();
    struct passwd *pw = getpwuid(uid);
    if (pw) return std::string(pw->pw_name);

    return "Player";
}

float OS::getDeviceBatteryLevel() {
    return -1.0f;
}

bool OS::getMemoryStats(MemoryStats &out) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return false;
    char line[256];
    unsigned long long totalKb = 0, availKb = 0;
    bool haveAvail = false;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %llu kB", &totalKb) == 1) continue;
        if (sscanf(line, "MemAvailable: %llu kB", &availKb) == 1) haveAvail = true;
    }
    fclose(f);
    if (totalKb == 0 || !haveAvail) return false;
    MemoryStats s;
    s.totalBytes = static_cast<size_t>(totalKb * 1024ULL);
    s.availableBytes = static_cast<size_t>(availKb * 1024ULL);

    if (FILE *statm = fopen("/proc/self/statm", "r")) {
        unsigned long long size = 0, resident = 0;
        if (fscanf(statm, "%llu %llu", &size, &resident) == 2) s.processBytes = static_cast<size_t>(resident * static_cast<unsigned long long>(sysconf(_SC_PAGESIZE)));
        fclose(statm);
    }
    out = s;
    return true;
}
