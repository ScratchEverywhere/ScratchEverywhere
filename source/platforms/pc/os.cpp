#include <algorithm>
#include <filesystem>
#include <log.hpp>
#include <os.hpp>

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>

#include <direct.h>
#include <io.h>
#include <lmcons.h>
#include <psapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#else
#include <dirent.h>
#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__HAIKU__)
#include <haiku.h>
#include <kits/user/User.h>
#include <apps/powerstatus/ACPIDriverInterface.h>
#endif
#endif
#include <__getbasepath/internal.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif
#if !defined(_WIN32) && !defined(_WIN64)
#include <cstdio>
#endif
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))
#include <sstream>
#include <fstream>
#endif

namespace OS {
bool toExit = false;
bool loadedSettings = false;
std::string *customProjectsPath = nullptr;
#ifdef SE_FILE_DROP
std::string pendingOpenFile;
#endif
} // namespace OS

bool OS::init() {
    return true;
}

void OS::deinit() {
}

std::string OS::getPlatform() {
#if defined(__UBUNTUTOUCH__)
    return "Ubuntu Touch device";
#else
    return "PC";
#endif
}

bool OS::getMemoryStats(MemoryStats &out) {
    MemoryStats s;
#if defined(_WIN32) || defined(_WIN64)
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status)) return false;
    s.totalBytes = static_cast<size_t>(std::min<unsigned long long>(status.ullTotalPhys, status.ullTotalVirtual));
    s.availableBytes = static_cast<size_t>(std::min<unsigned long long>(status.ullAvailPhys, status.ullAvailVirtual));
    PROCESS_MEMORY_COUNTERS_EX counters;
    counters.cb = sizeof(counters);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof(counters))) s.processBytes = static_cast<size_t>(counters.PrivateUsage);
#elif defined(__APPLE__)
    uint64_t memsize = 0;
    size_t len = sizeof(memsize);
    if (sysctlbyname("hw.memsize", &memsize, &len, nullptr, 0) != 0) return false;
    s.totalBytes = static_cast<size_t>(memsize);

    vm_statistics64_data_t vm;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &count) != KERN_SUCCESS) return false;
    vm_size_t pageSize = 0;
    host_page_size(mach_host_self(), &pageSize);
    s.availableBytes = static_cast<size_t>(vm.free_count + vm.inactive_count + vm.speculative_count) * pageSize;

    task_vm_info_data_t info;
    mach_msg_type_number_t infoCount = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &infoCount) == KERN_SUCCESS) s.processBytes = static_cast<size_t>(info.phys_footprint);

    s.graphicsBytes = static_cast<size_t>(std::max<int64_t>(0, info.ledger_tag_graphics_footprint) + std::max<int64_t>(0, info.ledger_tag_graphics_footprint_compressed));
#elif defined(__linux__)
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
    s.totalBytes = static_cast<size_t>(totalKb * 1024ULL);
    s.availableBytes = static_cast<size_t>(availKb * 1024ULL);

    if (FILE *statm = fopen("/proc/self/statm", "r")) {
        unsigned long long size = 0, resident = 0;
        if (fscanf(statm, "%llu %llu", &size, &resident) == 2) s.processBytes = static_cast<size_t>(resident * static_cast<unsigned long long>(sysconf(_SC_PAGESIZE)));
        fclose(statm);
    }
#elif defined(_SC_PHYS_PAGES) && defined(_SC_AVPHYS_PAGES)
    const long pageSize = sysconf(_SC_PAGESIZE);
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long freePages = sysconf(_SC_AVPHYS_PAGES);
    if (pageSize <= 0 || pages <= 0 || freePages < 0) return false;
    s.totalBytes = static_cast<size_t>(pages) * pageSize;
    s.availableBytes = static_cast<size_t>(freePages) * pageSize;
#else
    return false; // TODO: Haiku and friends
#endif
    out = s;
    return true;
}

bool OS::isEnhancedPlatform() {
    return false;
}

std::string OS::getFilesystemRootPrefix() {
#if defined(_WIN32) || defined(_WIN64)
    return std::filesystem::path(std::getenv("SystemDrive")).string();
#else
    return "";
#endif
}

std::string OS::getConfigFolderLocation() {
    const std::string prefix = getFilesystemRootPrefix();
    std::string path = getScratchFolderLocation();
#if defined(_WIN32) || defined(_WIN64)
    PWSTR szPath = NULL;
    if (SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, NULL, &szPath) == S_OK) {
        path = (std::filesystem::path(szPath) / "scratch-everywhere" / "").string();
        CoTaskMemFree(szPath);
    } else {
        Log::logCritical("Could not find RoamingData path.", false);
    }
#elif defined(__APPLE__)
    const char *home = std::getenv("HOME");
    if (home) {
        path = std::string(home) + "/Library/Application Support/scratch-everywhere/";
    }
#elif defined(__HAIKU__)
    BPath bpath;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &bpath) == B_OK) {
        path = (std::filesystem::path(bpath.Path()) / "scratch-everywhere" / "").string();
    }
#elif defined(__UBUNTUTOUCH__)
    path = "/home/phablet/.config/scratch-everywhere/";
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))
    const char *xdgHome = std::getenv("XDG_CONFIG_HOME");
    if (xdgHome && xdgHome[0] != '\0') {
        path = (std::filesystem::path(xdgHome) / "scratch-everywhere" / "").string();
    } else {
        const char *home = std::getenv("HOME");
        if (!home) {
            struct passwd *pw = getpwuid(getuid());
            if (pw) home = pw->pw_dir;
        }
        if (home) {
            path = (std::filesystem::path(home) / ".config" / "scratch-everywhere" / "").string();
            std::error_code ec;
            std::filesystem::create_directories(path, ec);
        }
    }
#endif
    return path;
}

std::string OS::getScratchFolderLocation() {
    const std::string custom = getCustomScratchFolderLocation();
    if (!custom.empty()) return custom;

    static const std::string cachedBasepath = [] {
        const char *basepath = __getbasepath();
        return std::string(basepath ? basepath : "");
    }();
    std::string cpp_basepath = cachedBasepath;
#if defined(_WIN32) || defined(_WIN64)
    const std::string portablePath = cpp_basepath + "scratch-everywhere\\";
    std::error_code ec;
    if (std::filesystem::is_directory(portablePath, ec)) return portablePath;

    PWSTR documentsPath = NULL;
    if (SHGetKnownFolderPath(FOLDERID_Documents, 0, NULL, &documentsPath) == S_OK) {
        const std::filesystem::path folder = std::filesystem::path(documentsPath) / "scratch-everywhere";
        CoTaskMemFree(documentsPath);
        std::filesystem::create_directories(folder, ec);
        return (folder / "").string();
    }
    CoTaskMemFree(documentsPath);
    return portablePath;
#elif defined(__UBUNTUTOUCH__)
    const std::string path = "/home/phablet/.local/share/scratch-everywhere/";
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return path;
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))
    const char *path = std::getenv("PATH");
    if (path && path[0] != '\0') {
        std::string str(path);
        std::string buf;
        std::stringstream ss(str);

        std::vector<std::string> tokens;

        while (getline(ss, buf, ':')) {
            tokens.push_back(buf);
        }

        cpp_basepath.pop_back();

        if (std::find(tokens.begin(), tokens.end(), cpp_basepath) != tokens.end()) {
            const char *xdgData = std::getenv("XDG_DATA_HOME");
            if (xdgData && xdgData[0] != '\0') {
                return (std::filesystem::path(xdgData) / "scratch-everywhere" / "").string();
            } else {
                const char *home = std::getenv("HOME");
                if (!home) {
                    struct passwd *pw = getpwuid(getuid());
                    if (pw) home = pw->pw_dir;
                }
                if (home) return (std::filesystem::path(home) / ".local" / "share" / "scratch-everywhere" / "").string();
            }
        } else {
            return cpp_basepath + "/scratch-everywhere/";
        }
    }
#elif defined(__APPLE__)
    if (cpp_basepath.find(".app/Contents/MacOS") != std::string::npos) {
        const char *home = std::getenv("HOME");
        if (!home) {
            struct passwd *pw = getpwuid(getuid());
            if (pw) home = pw->pw_dir;
        }
        if (home) {
            const std::filesystem::path folder = std::filesystem::path(home) / "Documents" / "scratch-everywhere";
            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
            return (folder / "").string();
        }
    }
    return cpp_basepath + "scratch-everywhere/";
#else
    return cpp_basepath + "scratch-everywhere/";
#endif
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

float OS::getDeviceBatteryLevel() {
#if defined(_WIN32) || defined(_WIN64)
    LPSYSTEM_POWER_STATUS lpSystemPowerStatus;
    if (!GetSystemPowerStatus(lpSystemPowerStatus) || lpSystemPowerStatus->BatteryLifePercent == 255) {
        return -1.0f;
    }

    return static_cast<float>(lpSystemPowerStatus->BatteryLifePercent) / 100.0f;

#elif defined(__APPLE__)
    return -1.0f; // Someone smarter than me needs to take the wheels.
#elif defined(__HAIKU__)
    battery_info info;
    Battery battery = Battery(0); // I don't know enough to actually do it properly. Someone help plsss!!!
    if (!battery.UpdateBatteryInfo() && !battery.GetBatteryInfoCached(&info)) {
        return -1.0f;
    }

    float battery_percent = static_cast<float>(info.capacity) / static_cast<float>(info.full_capacity);

    return battery_percent;
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))
    std::filesystem::path main_path = "/sys/class/power_supply/BAT0";
    if (!std::filesystem::exists(main_path)) {
        return -1.0f;
    }

    std::ifstream capacity_file(main_path.string() + "/capacity", std::ifstream::in);
    if (!capacity_file.good()) {
        return -1.0f;
    }

    // Worst Idea I've Ever HAD!!! HAHAHAHAHHAHAH
    std::string value;
    char c;
    while (capacity_file.get(c)) {
         value += c;
    }

    float battery_percent = std::stof(value) / 100.0f;
    Log::log("Battery Percent: " + std::to_string(battery_percent));

    return battery_percent;
#endif
}

std::string OS::getUsername() {
#if defined(_WIN32) || defined(_WIN64)
    TCHAR username[UNLEN + 1];
    DWORD size = UNLEN + 1;
    if (GetUserName((TCHAR *)username, &size)) return std::string(username);
#elif defined(__HAIKU__)
    BUser user;
    BString username;
    if (user.InitCheck() == B_OK) {
        user.GetUserName(&username);
        return std::string(username.String());
    }
#elif defined(__APPLE__) || defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))
    uid_t uid = geteuid();
    struct passwd *pw = getpwuid(uid);
    if (pw) return std::string(pw->pw_name);
#endif
    return "Player";
}
