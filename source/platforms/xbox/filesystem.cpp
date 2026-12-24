#include <cstdio>
#include <filesystem.hpp>
#include <filesystem>
#include <os.hpp>
#include <sys/stat.h>
namespace fs = std::filesystem;
namespace FileSystem {
nonstd::expected<void, std::string> createDirectory(const std::string &p) {
    std::error_code e;
    fs::create_directories(OS::normalizePath(p), e);
    if (e) return nonstd::make_unexpected(e.message());
    return {};
}
void renameFile(const std::string &a, const std::string &b) {
    std::error_code e;
    fs::rename(OS::normalizePath(a), OS::normalizePath(b), e);
}
nonstd::expected<void, std::string> removeDirectory(const std::string &p) {
    std::error_code e;
    fs::remove_all(OS::normalizePath(p), e);
    if (e) return nonstd::make_unexpected(e.message());
    return {};
}
bool fileExists(const std::string &p) {
    std::error_code e;
    return fs::exists(OS::normalizePath(p), e);
}
std::string parentPath(const std::string &p) { return fs::path(OS::normalizePath(p)).parent_path().string(); }
nonstd::expected<std::vector<std::string>, std::string> listDirectory(const std::string &p) {
    std::vector<std::string> out;
    std::error_code e;
    fs::directory_iterator i(OS::normalizePath(p), e), end;
    while (!e && i != end) {
        out.push_back(i->path().filename().string());
        i.increment(e);
    }
    if (e) return nonstd::make_unexpected(e.message());
    return out;
}
void removeFile(const std::string &path) {
    std::error_code error;
    fs::remove(OS::normalizePath(path), error);
}

bool isDirectory(const std::string &path) {
    std::error_code error;
    return fs::is_directory(OS::normalizePath(path), error);
}

long getFileSize(const std::string &path) {
    std::error_code error;
    const auto bytes = fs::file_size(OS::normalizePath(path), error);
    return error ? 0 : static_cast<long>(bytes);
}

long getDirectorySize(const std::string &path, bool *cancel) {
    long bytes = 0;
    std::error_code error;
    fs::recursive_directory_iterator entry(OS::normalizePath(path), error), end;
    while (!error && entry != end && !(cancel && *cancel)) {
        if (entry->is_regular_file(error)) {
            const auto size = entry->file_size(error);
            if (!error) bytes += static_cast<long>(size);
        }
        if (!error) entry.increment(error);
    }
    return bytes;
}

long fileModifiedTime(const std::string &path) {
    struct stat info;
    return stat(OS::normalizePath(path).c_str(), &info) == 0 ? static_cast<long>(info.st_mtime) : 0;
}

std::string formatFilesize(long bytes) {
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
} // namespace FileSystem
