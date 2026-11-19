#!/usr/bin/env python3
"""Check the production unpacked-project deletion result used by the settings UI."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
source = (ROOT / "source/runtime/unzip.cpp").read_text()
start = source.index("bool Unzip::deleteProjectFolder(")
end = source.index("nlohmann::json Unzip::getSetting(", start)

DRIVER = r'''
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace Log {
void logWarning(const std::string &) {}
void log(const std::string &) {}
void logCritical(const std::string &, bool) {}
}
namespace Unzip {
bool deleteProjectFolder(const std::string &directory);
}
namespace FileSystem {
struct Result {
    std::optional<std::string> message;
    bool has_value() const { return !message; }
    const std::string &error() const { return *message; }
};
static int calls = 0;
static bool denyRemoval = false;
Result removeDirectory(const std::string &path) {
    ++calls;
    if (denyRemoval) return {"permission denied"};
    if (::rmdir(path.c_str()) != 0) return {"rmdir failed"};
    return {};
}
}
static std::string failingPath;
static int statError = 0;
static int testStat(const char *path, struct stat *info) {
    if (path == failingPath) { errno = statError; return -1; }
    return ::stat(path, info);
}
#define stat(...) testStat(__VA_ARGS__)
'''
MAIN = r'''
#undef stat
int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string directory = std::string(argv[1]) + "/Unpacked game";
    // A stale catalog entry must be removable even if its folder is gone.
    assert(Unzip::deleteProjectFolder(directory));
    assert(FileSystem::calls == 0);
    assert(::mkdir(directory.c_str(), 0700) == 0);
    assert(Unzip::deleteProjectFolder(directory));
    assert(FileSystem::calls == 1);
    assert(Unzip::deleteProjectFolder(directory));
    assert(FileSystem::calls == 1);

    // Do not clear the catalog when stat fails for anything other than ENOENT.
    failingPath = directory;
    for (int error : {EACCES, EIO, ENOTDIR}) {
        statError = error;
        assert(!Unzip::deleteProjectFolder(directory));
        assert(FileSystem::calls == 1);
    }
    failingPath.clear();
    // A packed project at the requested path must never be deleted as a folder.
    std::ofstream(directory) << "packed project";
    assert(!Unzip::deleteProjectFolder(directory));
    assert(FileSystem::calls == 1);
    assert(::unlink(directory.c_str()) == 0);
    assert(::mkdir(directory.c_str(), 0700) == 0);
    FileSystem::denyRemoval = true;
    assert(!Unzip::deleteProjectFolder(directory));
    assert(FileSystem::calls == 2);
    struct stat info;
    assert(::stat(directory.c_str(), &info) == 0 && S_ISDIR(info.st_mode));
    FileSystem::denyRemoval = false;
    assert(Unzip::deleteProjectFolder(directory));
    assert(FileSystem::calls == 3);
    puts("PASS: missing unpacked folders succeed; existing folders delete; I/O errors and packed files stay protected");
}
'''

with tempfile.TemporaryDirectory(prefix="project-delete-") as temp:
    temp = pathlib.Path(temp)
    cpp = temp / "test.cpp"
    cpp.write_text(DRIVER + source[start:end] + MAIN)
    binary = temp / "test"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(temp)], check=True)
