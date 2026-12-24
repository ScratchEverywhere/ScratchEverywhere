#include <filesystem.hpp>
#include <filesystem>
namespace fs = std::filesystem;
namespace FileSystem {
nonstd::expected<void, std::string> createDirectory(const std::string &p) {
    std::error_code e;
    fs::create_directories(p, e);
    if (e) return nonstd::make_unexpected(e.message());
    return {};
}
void renameFile(const std::string &a, const std::string &b) {
    std::error_code e;
    fs::rename(a, b, e);
}
nonstd::expected<void, std::string> removeDirectory(const std::string &p) {
    std::error_code e;
    fs::remove_all(p, e);
    if (e) return nonstd::make_unexpected(e.message());
    return {};
}
bool fileExists(const std::string &p) {
    std::error_code e;
    return fs::exists(p, e);
}
std::string parentPath(const std::string &p) { return fs::path(p).parent_path().string(); }
nonstd::expected<std::vector<std::string>, std::string> listDirectory(const std::string &p) {
    std::vector<std::string> out;
    std::error_code e;
    fs::directory_iterator i(p, e), end;
    while (!e && i != end) {
        out.push_back(i->path().filename().string());
        i.increment(e);
    }
    if (e) return nonstd::make_unexpected(e.message());
    return out;
}
} // namespace FileSystem
