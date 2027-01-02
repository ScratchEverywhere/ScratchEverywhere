#include <algorithm>
#include <filesystem.hpp>
#include <os.hpp>
#ifdef __PLAYDATE__
#include <log.hpp>
#include <playdate.hpp>
#endif

#include <sys/stat.h>
#include <sys/types.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <lmcons.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windows.h>
#elif defined(__HAIKU__)
#include <FindDirectory.h>
#include <Path.h>
#elif defined(__XBOX__)
#include <direct.h>
#include <windows.h>
#elif defined(__VFLASH__)
#include <unistd.h>
#else
#include <dirent.h>
#include <pwd.h>
#include <unistd.h>
#endif

nonstd::expected<void, std::string> FileSystem::createDirectory(const std::string &path) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm) {
        if (c == '/') c = '\\';
    }
    while (norm.size() > 3 && norm.back() == '\\') {
        norm.pop_back();
    }

    size_t pos = 0;
    while ((pos = norm.find('\\', pos)) != std::string::npos) {
        std::string dir = norm.substr(0, pos++);
        if (dir.empty() || dir.back() == ':') continue;

        DWORD attrs = GetFileAttributesA(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryA(dir.c_str(), NULL)) {
                DWORD err = GetLastError();
                if (err != ERROR_ALREADY_EXISTS) {
                    return nonstd::make_unexpected("Failed to create directory, " + dir + ", " + std::to_string(err));
                }
            }
        }
    }

    DWORD attrs = GetFileAttributesA(norm.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        if (!CreateDirectoryA(norm.c_str(), NULL)) {
            DWORD err = GetLastError();
            if (err != ERROR_ALREADY_EXISTS) {
                return nonstd::make_unexpected("Failed to create directory, " + norm + ", " + std::to_string(err));
            }
        }
    }

    return {};
#else
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');

    const std::string root = OS::getFilesystemRootPrefix() + "/";
    size_t pos = 0;
    while ((pos = p.find('/', pos)) != std::string::npos) {
        std::string dir = p.substr(0, pos++);
        if (dir.empty() || dir.back() == ':') continue;
        if (root.rfind(dir + "/", 0) == 0) continue;

        struct stat st;
        if (stat(dir.c_str(), &st) != 0) {
#ifdef _WIN32
            if (_mkdir(dir.c_str()) != 0 && errno != EEXIST) {
#else
            if (mkdir(dir.c_str(), 0777) != 0 && errno != EEXIST) {
#endif
                return nonstd::make_unexpected("Failed to create directory, " + dir + ", " + std::to_string(errno));
            }
        }
    }

    if (!p.empty() && p.back() != ':' && p.back() != '/' && p != OS::getFilesystemRootPrefix()) {
        struct stat st;
        if (stat(p.c_str(), &st) != 0) {
#ifdef _WIN32
            if (_mkdir(p.c_str()) != 0 && errno != EEXIST) {
#else
            if (mkdir(p.c_str(), 0777) != 0 && errno != EEXIST) {
#endif
                return nonstd::make_unexpected("Failed to create directory, " + p + ", " + std::to_string(errno));
            }
        }
    }

    return {};
#endif
}

void FileSystem::renameFile(const std::string &originalPath, const std::string &newPath) {
#if defined(__XBOX__)
    std::string normOrig = originalPath;
    std::string normNew = newPath;
    for (char &c : normOrig)
        if (c == '/') c = '\\';
    for (char &c : normNew)
        if (c == '/') c = '\\';
    MoveFileA(normOrig.c_str(), normNew.c_str());
#elif defined(__PLAYDATE__)
    if (se_pd->file->rename(originalPath.c_str(), newPath.c_str()) != 0)
        Log::logError("Could not rename '" + originalPath + "' to '" + newPath + "': " + (se_pd->file->geterr() ? se_pd->file->geterr() : "?"));
#else
    rename(originalPath.c_str(), newPath.c_str());
#endif
}

void FileSystem::removeFile(const std::string &path) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm)
        if (c == '/') c = '\\';
    DeleteFileA(norm.c_str());
#else
    std::remove(path.c_str());
#endif
}

nonstd::expected<void, std::string> FileSystem::removeDirectory(const std::string &path) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm) {
        if (c == '/') c = '\\';
    }
    while (norm.size() > 3 && norm.back() == '\\') {
        norm.pop_back();
    }

    DWORD attrs = GetFileAttributesA(norm.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return {};
        }
        return nonstd::make_unexpected("Directory not found, " + norm + ", " + std::to_string(err));
    }

    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return nonstd::make_unexpected("Not a directory, " + norm);
    }

    std::string searchPattern = norm + "\\*";
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA(searchPattern.c_str(), &findData);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            const char *name = findData.cFileName;
            if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;

            std::string childPath = norm + "\\" + name;
            if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                auto res = removeDirectory(childPath);
                if (!res.has_value()) {
                    FindClose(hFind);
                    return res;
                }
            } else {
                if (findData.dwFileAttributes & FILE_ATTRIBUTE_READONLY) {
                    SetFileAttributesA(childPath.c_str(), FILE_ATTRIBUTE_NORMAL);
                }
                if (!DeleteFileA(childPath.c_str())) {
                    DWORD err = GetLastError();
                    FindClose(hFind);
                    return nonstd::make_unexpected("File removal failed, " + childPath + ", " + std::to_string(err));
                }
            }
        } while (FindNextFileA(hFind, &findData) != 0);
        FindClose(hFind);
    }

    if (attrs & FILE_ATTRIBUTE_READONLY) {
        SetFileAttributesA(norm.c_str(), FILE_ATTRIBUTE_NORMAL);
    }

    if (!RemoveDirectoryA(norm.c_str())) {
        DWORD err = GetLastError();
        return nonstd::make_unexpected("Directory removal failed, " + norm + ", " + std::to_string(err));
    }

    return {};
#elif defined(_WIN32)
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        return nonstd::make_unexpected("Directory not found, " + path + ", " + std::to_string(errno));
    }

    if (!(st.st_mode & S_IFDIR)) {
        return nonstd::make_unexpected("Not a directory, " + path + ", " + std::to_string(errno));
    }

    std::wstring wpath(path.size(), L' ');
    wpath.resize(std::mbstowcs(&wpath[0], path.c_str(), path.size()) + 1);

    SHFILEOPSTRUCTW options = {0};
    options.wFunc = FO_DELETE;
    options.pFrom = wpath.c_str();
    options.fFlags = FOF_NO_UI | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;

    if (SHFileOperationW(&options) != 0) {
        return nonstd::make_unexpected("Directory removal failed, " + path + ", " + std::to_string(errno));
    }

    return {};
#elif defined(__VFLASH__)
    (void)path;
    return nonstd::make_unexpected("Read-only filesystem on V.Flash");
#else
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        return nonstd::make_unexpected("Directory not found, " + path + ", " + std::to_string(errno));
    }

    if (!(st.st_mode & S_IFDIR)) {
        return nonstd::make_unexpected("Not a directory, " + path + ", " + std::to_string(errno));
    }

    DIR *dir = opendir(path.c_str());
    if (dir == nullptr) {
        return nonstd::make_unexpected("Directory open failed, " + path + ", " + std::to_string(errno));
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        std::string fullPath = path + "/" + entry->d_name;

        struct stat entrySt;
        if (stat(fullPath.c_str(), &entrySt) == 0) {
            if (S_ISDIR(entrySt.st_mode)) {
                auto potentialError = removeDirectory(fullPath);
                if (!potentialError.has_value()) return nonstd::make_unexpected(potentialError.error());
            } else {
                if (remove(fullPath.c_str()) != 0) {
                    return nonstd::make_unexpected("File removal failed, " + fullPath + ", " + std::to_string(errno));
                }
            }
        }
    }

    closedir(dir);

    if (rmdir(path.c_str()) != 0) {
        return nonstd::make_unexpected("Directory removal failed, " + path + ", " + std::to_string(errno));
    }

    return {};
#endif
}

bool FileSystem::fileExists(const std::string &path) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm) {
        if (c == '/') c = '\\';
    }
    while (norm.size() > 3 && norm.back() == '\\') {
        norm.pop_back();
    }
    DWORD attrs = GetFileAttributesA(norm.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES);
#else
    struct stat buffer;
    return (stat(path.c_str(), &buffer) == 0);
#endif
}

std::string FileSystem::parentPath(const std::string &path) {
    size_t pos = path.find_last_of("/\\");
    if (std::string::npos != pos)
        return path.substr(0, pos);
    return "";
}

bool FileSystem::isDirectory(const std::string &path) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm)
        if (c == '/') c = '\\';
    while (norm.size() > 3 && norm.back() == '\\')
        norm.pop_back();
    DWORD attrs = GetFileAttributesA(norm.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
#else
    std::string p = path;
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\'))
        p.pop_back();
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

nonstd::expected<std::vector<std::string>, std::string> FileSystem::listDirectory(const std::string &path) {
    std::vector<std::string> files;

#if defined(__XBOX__)
    std::string searchPath = path;
    if (searchPath.empty()) {
        searchPath = "D:\\";
    }
    for (char &c : searchPath) {
        if (c == '/') c = '\\';
    }
    if (searchPath.back() != '\\') {
        searchPath += "\\*";
    } else {
        searchPath += "*";
    }

    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA(searchPath.c_str(), &findData);

    if (hFind == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_NO_MORE_FILES) {
            return files;
        }
        std::string fallback = searchPath + ".*";
        hFind = FindFirstFileA(fallback.c_str(), &findData);
        if (hFind == INVALID_HANDLE_VALUE) {
            err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_NO_MORE_FILES) {
                return files;
            }
            return nonstd::make_unexpected("Failed to open directory, " + path + ", " + std::to_string(err));
        }
    }

    do {
        std::string fileName = findData.cFileName;
        if (fileName != "." && fileName != "..") {
            files.push_back(fileName);
        }
    } while (FindNextFileA(hFind, &findData) != 0);

    FindClose(hFind);

#elif defined(_WIN32)
    std::string searchPath = path;
    if (searchPath.empty()) {
        searchPath = ".";
    }
    if (searchPath.back() != '/' && searchPath.back() != '\\') {
        searchPath += "/*";
    } else {
        searchPath += "*";
    }

    std::wstring wsearchPath(searchPath.size(), L' ');
    wsearchPath.resize(std::mbstowcs(&wsearchPath[0], searchPath.c_str(), searchPath.size()));

    WIN32_FIND_DATAW findData;
    HANDLE hFind = FindFirstFileW(wsearchPath.c_str(), &findData);

    if (hFind == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_NO_MORE_FILES) {
            return files;
        }
        return nonstd::make_unexpected("Failed to open directory, " + path + ", " + std::to_string(err));
    }

    do {
        int size_needed = WideCharToMultiByte(CP_UTF8, 0, findData.cFileName, -1, NULL, 0, NULL, NULL);
        std::string fileName(size_needed - 1, 0);
        WideCharToMultiByte(CP_UTF8, 0, findData.cFileName, -1, &fileName[0], size_needed, NULL, NULL);

        if (fileName != "." && fileName != "..") {
            files.push_back(fileName);
        }
    } while (FindNextFileW(hFind, &findData) != 0);

    FindClose(hFind);

#elif defined(__VFLASH__)
    (void)path;
    return nonstd::make_unexpected("Directory listing unsupported on V.Flash");
#else
    DIR *dir = opendir(path.c_str());
    if (dir == nullptr) {
        return nonstd::make_unexpected("Failed to open directory, " + path + ", " + std::to_string(errno));
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
        const std::string fileName = entry->d_name;
        if (fileName != "." && fileName != "..") {
            files.push_back(fileName);
        }
    }

    closedir(dir);
#endif

    return files;
}

long FileSystem::getFileSize(const std::string &path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? static_cast<long>(st.st_size) : 0;
}

long FileSystem::getDirectorySize(const std::string &path, bool *cancel) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm) {
        if (c == '/') c = '\\';
    }
    while (norm.size() > 3 && norm.back() == '\\') {
        norm.pop_back();
    }

    DWORD attrs = GetFileAttributesA(norm.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return 0;
    }

    long totalSize = 0;
    std::string searchPattern = norm + "\\*";
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA(searchPattern.c_str(), &findData);
    if (hFind == INVALID_HANDLE_VALUE) {
        return 0;
    }

    do {
        const char *name = findData.cFileName;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;

        std::string childPath = norm + "\\" + name;
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            totalSize += getDirectorySize(childPath);
        } else {
            totalSize += (static_cast<long>(findData.nFileSizeHigh) << 32) | findData.nFileSizeLow;
        }
    } while (FindNextFileA(hFind, &findData) != 0);

    FindClose(hFind);
    return totalSize;

#elif defined(_WIN32)
    std::string cleanPath = path;
    while (cleanPath.size() > 3 && (cleanPath.back() == '/' || cleanPath.back() == '\\')) {
        cleanPath.pop_back();
    }

    std::string searchPath = cleanPath;
    if (searchPath.empty()) {
        searchPath = ".";
    }
    if (searchPath.back() != '/' && searchPath.back() != '\\') {
        searchPath += "/*";
    } else {
        searchPath += "*";
    }

    std::wstring wsearchPath(searchPath.size(), L' ');
    wsearchPath.resize(std::mbstowcs(&wsearchPath[0], searchPath.c_str(), searchPath.size()));

    WIN32_FIND_DATAW findData;
    HANDLE hFind = FindFirstFileW(wsearchPath.c_str(), &findData);
    if (hFind == INVALID_HANDLE_VALUE) {
        return 0;
    }

    long totalSize = 0;
    do {
        int size_needed = WideCharToMultiByte(CP_UTF8, 0, findData.cFileName, -1, NULL, 0, NULL, NULL);
        std::string fileName(size_needed - 1, 0);
        WideCharToMultiByte(CP_UTF8, 0, findData.cFileName, -1, &fileName[0], size_needed, NULL, NULL);

        if (fileName == "." || fileName == "..") continue;

        std::string childPath = cleanPath + "/" + fileName;
        if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            totalSize += getDirectorySize(childPath);
        } else {
            totalSize += (static_cast<long>(findData.nFileSizeHigh) << 32) | findData.nFileSizeLow;
        }
    } while (FindNextFileW(hFind, &findData) != 0);

    FindClose(hFind);
    return totalSize;

#elif defined(__VFLASH__)
    // The disc has no writable or listable directories.
    return 0;

#else
    std::string cleanPath = path;
    while (cleanPath.size() > 1 && cleanPath.back() == '/') {
        cleanPath.pop_back();
    }

    struct stat st;
    if (stat(cleanPath.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        return 0;
    }

    DIR *dir = opendir(cleanPath.c_str());
    if (dir == nullptr) {
        return 0;
    }

    long totalSize = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (cancel != nullptr && *cancel) break;
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        std::string fullPath = cleanPath + "/" + entry->d_name;
        struct stat entrySt;
        if (stat(fullPath.c_str(), &entrySt) == 0) {
            if (S_ISDIR(entrySt.st_mode)) {
                totalSize += getDirectorySize(fullPath);
            } else {
                totalSize += static_cast<long>(entrySt.st_size);
            }
        }
    }

    closedir(dir);
    return totalSize;
#endif
}

long FileSystem::fileModifiedTime(const std::string &path) {
#if defined(__XBOX__)
    std::string norm = path;
    for (char &c : norm) {
        if (c == '/') c = '\\';
    }
    while (norm.size() > 3 && norm.back() == '\\') {
        norm.pop_back();
    }

    WIN32_FILE_ATTRIBUTE_DATA attrData;
    if (!GetFileAttributesExA(norm.c_str(), GetFileExInfoStandard, &attrData)) {
        return 0;
    }

    ULARGE_INTEGER ull;
    ull.LowPart = attrData.ftLastWriteTime.dwLowDateTime;
    ull.HighPart = attrData.ftLastWriteTime.dwHighDateTime;
    return static_cast<long>((ull.QuadPart - 116444736000000000ULL) / 10000000ULL);
#elif defined(_WIN32)
    struct _stat64 st;
    if (_stat64(path.c_str(), &st) != 0) {
        return 0;
    }
    return static_cast<long>(st.st_mtime);
#else
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        return 0;
    }
    return static_cast<long>(st.st_mtime);
#endif
}

std::string FileSystem::formatFilesize(long bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", bytes / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}
