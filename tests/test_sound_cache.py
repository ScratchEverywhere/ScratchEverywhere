#!/usr/bin/env python3
"""Check real cache eviction and cleanup while active audio streams hold bytes."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
source = (ROOT / "source/audiostack.cpp").read_text()
cache = source[source.index("#ifdef SE_SOUND_FILE_CACHE\nnamespace {"):source.index("SoundConfig::SoundConfig()")]
driver = r'''
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#define SE_SOUND_FILE_CACHE
#define SE_SOUND_CACHE_MB 1
struct SoundStream { static void clearFileCache(); };
'''
main = r'''
static unsigned char *bytes(size_t n, unsigned char value) {
    auto *p = static_cast<unsigned char *>(malloc(n));
    assert(p); memset(p, value, n); return p;
}
int main() {
    const size_t n = 400 * 1024;
    auto playing = storeSoundFile("project-A/sound", bytes(n, 42), n);
    size_t size = 0;
    assert(lookupSoundFile("project-A/sound", size) == playing && size == n);
    storeSoundFile("project-A/second", bytes(n, 43), n);
    storeSoundFile("project-A/third", bytes(n, 44), n);
    assert(!lookupSoundFile("project-A/sound", size));
    assert(soundFileCacheBytes <= kSoundFileCacheLimit);
    assert(playing.get()[n - 1] == 42); // Eviction cannot invalidate a decoder.
    auto uncached = storeSoundFile("large", bytes(600 * 1024, 99), 600 * 1024);
    assert(!lookupSoundFile("large", size));
    SoundStream::clearFileCache();
    assert(soundFileCacheBytes == 0 && soundFileCache.empty() && soundFileCacheOrder.empty());
    assert(playing.get()[0] == 42 && uncached.get()[0] == 99);
    auto reloaded = storeSoundFile("project-A/sound", bytes(n, 55), n);
    assert(reloaded != playing && reloaded.get()[0] == 55);
    SoundStream::clearFileCache();
}
'''
with tempfile.TemporaryDirectory(prefix="sound-cache-") as tmp:
    cpp = pathlib.Path(tmp) / "cache.cpp"
    cpp.write_text(driver + cache + main)
    binary = pathlib.Path(tmp) / "cache"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: sound cache budget, eviction, active-buffer lifetime and project reload cleanup")
