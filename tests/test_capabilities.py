#!/usr/bin/env python3
"""Host tests for Capabilities registry + SE_* extension blocks (AST & bytecode dispatch)."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

# Compile and run the real source/platforms/capabilities.cpp against minimal header/runtime mocks!
se_cpp = (ROOT / "source/runtime/blocks/ScratchEverywhere.cpp").read_text()
for op in ("hasCapability", "capabilityCompiled", "capabilityState", "metadata", "capabilitySnapshot"):
    assert f"SE, {op}" in se_cpp, f"Missing block handler SE_{op}"
    assert f"SCRATCH_BLOCK_SIGNATURE(SE, {op}" in se_cpp, f"Missing bytecode signature SE_{op}"

with tempfile.TemporaryDirectory(prefix="cap-test-") as tmpdir:
    tmp = pathlib.Path(tmpdir)
    stub = tmp / "stubs"
    (stub / "nlohmann").mkdir(parents=True)
    (stub / "nlohmann/json.hpp").write_text(
        "#pragma once\n#include <string>\nnamespace nlohmann { struct json {"
        " template<typename T> T get() const { return T{}; }"
        " bool contains(const std::string&) const { return false; }"
        " bool is_string() const { return false; } bool is_boolean() const { return false; }"
        " const json& operator[](const std::string&) const { return *this; }"
        " bool operator==(bool) const { return false; }"
        "}; }\n"
    )
    (stub / "unzip.hpp").write_text("#pragma once\nnamespace Unzip { inline bool UnpackedInSD = false; }\n")
    (stub / "settings.hpp").write_text("#pragma once\n#include <nlohmann/json.hpp>\nnamespace SettingsManager { inline nlohmann::json getConfigSettings() { return {}; } }\n")
    (stub / "os.hpp").write_text(
        "#pragma once\n#include <string>\nnamespace OS { bool isOnline(); std::string getPlatform(); bool isEnhancedPlatform(); std::string getRomFSLocation(); }\n"
    )
    (stub / "filesystem.hpp").write_text("#pragma once\n#include <string>\nnamespace FileSystem { bool fileExists(const std::string &); }\n")
    (stub / "bytecode_jit.hpp").write_text("#pragma once\nnamespace BytecodeJit { bool enabled(); }\n")
    (stub / "audio.hpp").write_text(
        "#pragma once\n#include <array>\n#include <cstdint>\nenum class AudioBackends : uint8_t { Libpulse, WinMM, N3DS, NDS, WiiU, XboxAudio, Xbox360, SDL3, SDL2, SDL1, Libretro, Headless, Disabled, Flatland, _default };"
        "\nconstexpr std::array<const char*, 14> AudioBackendNames = {\"Libpulse\",\"Windows Native (WinMM)\",\"3DS\",\"NDS\",\"Wii U\",\"Xbox\",\"Xbox 360\",\"SDL3\",\"SDL2\",\"SDL1\",\"Libretro\",\"Headless\",\"Disabled\",\"Flatland\"};"
        "\nstruct SoundPlayer { static AudioBackends currentSoundBackend; static int getLoudness(); };\n"
    )
    (stub / "bundle_archives.hpp").write_text(
        "#pragma once\n#include <optional>\n#include <string>\nnamespace Bundle { inline bool sf2Exists = true; inline size_t sf2Size = 1024;"
        " struct Entry { size_t size() const { return sf2Size; } };"
        " struct Archive { std::optional<Entry> find(const std::string &path) const {"
        " if (sf2Exists && path == \"romfs/gfx/ingame/scratch.sf2\") return Entry{}; return std::nullopt; } };"
        " inline Archive assets() { return {}; } }\n"
    )
    (stub / "audiostack.hpp").write_text("#pragma once\nstruct tsf {};\nstruct Mixer { static bool musicInitialized; static tsf *hTsf; };\n")
    (stub / "input.hpp").write_text("#pragma once\nnamespace Input { bool hasConnectedGamepad(); }\n")
    (stub / "window.hpp").write_text(
        "#pragma once\n#include <cstdint>\nenum class WindowingBackends : uint8_t { Xbox, SDL3, SDL2, GLFW, N3DS, NDS, WiiU, SDL1, Win32, Libretro, Headless, Flatland, Xbox360, _default };"
        "\nstruct WindowSE { static WindowingBackends currentWindowingBackend; };\n"
    )
    (stub / "renderer.hpp").write_text(
        "#pragma once\n#include <array>\n#include <cstdint>\nenum class Renderers : uint8_t { D3D9, OpenGLCore, OpenGL, Xbox, GX2, SDL3, SDL2, Citro2D, GL2D, SDL1, GDI, Headless, Flatland, Xbox360, _count };"
        "\nconstexpr std::array<const char*, 14> RendererNames = {\"Direct3D 9\",\"OpenGL Core\",\"OpenGL Legacy\",\"Xbox\",\"GX2\",\"SDL3\",\"SDL2\",\"Citro2D\",\"GL2D\",\"SDL1\",\"GDI\",\"Headless\",\"Flatland\",\"Xbox 360\"};"
        "\nstruct SpeechManager { virtual ~SpeechManager() = default; };"
        "\nstruct Renderer { virtual ~Renderer() = default; virtual SpeechManager* getSpeechManager() = 0; virtual int getWidth() = 0; virtual int getHeight() = 0; virtual float getPixelDensity() = 0; };"
        "\nnamespace Render { enum RenderModes { TOP_SCREEN_ONLY, BOTTOM_SCREEN_ONLY, BOTH_SCREENS }; extern Renderers currentRenderer; extern RenderModes renderMode; Renderer* getGlobalRenderer(); int getWidth(); int getHeight(); }\n"
    )
    (stub / "runtime.hpp").write_text(
        "#pragma once\nenum class ProjectType { EMBEDDED, UNEMBEDDED, UNZIPPED };"
        "\nstruct Scratch { static bool useBytecode; static bool useJit; static int projectWidth; static int projectHeight; static ProjectType projectType; static constexpr bool bitmapHalfQuality = false; };\n"
    )
    (stub / "se_export.hpp").write_text("#pragma once\n#define SE_EXPORT\n")

    test_cpp = r'''
#include <cassert>
#include <iostream>
#include <set>
#include <string>
#include <platforms/capabilities.hpp>
#include <audio.hpp>
#include <audiostack.hpp>
#include <bytecode_jit.hpp>
#include <filesystem.hpp>
#include <input.hpp>
#include <os.hpp>
#include <renderer.hpp>
#include <runtime.hpp>
#include <window.hpp>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif

namespace OS {
bool g_online = true;
bool isOnline() { return g_online; }
std::string getPlatform() { return "PC-Mock"; }
bool isEnhancedPlatform() { return false; }
std::string getRomFSLocation() { return "romfs/"; }
}
namespace FileSystem {
bool g_sf2_exists = true;
bool fileExists(const std::string &p) { return p.find("scratch.sf2") != std::string::npos ? g_sf2_exists : false; }
}
namespace BytecodeJit {
bool g_jit = true;
bool enabled() { return g_jit; }
}
namespace Input {
bool g_pad = false;
bool hasConnectedGamepad() { return g_pad; }
}
struct MockSpeechMgr : public SpeechManager {};
struct MockRenderer : public Renderer {
    SpeechManager *sm = nullptr; int w = 640, h = 480; float d = 1.5f;
    SpeechManager *getSpeechManager() override { return sm; }
    int getWidth() override { return w; }
    int getHeight() override { return h; }
    float getPixelDensity() override { return d; }
};
namespace Render {
Renderers currentRenderer = Renderers::SDL2;
RenderModes renderMode = TOP_SCREEN_ONLY;
Renderer *g_rend = nullptr;
Renderer *getGlobalRenderer() { return g_rend; }
int getWidth() { return g_rend ? g_rend->getWidth() : 0; }
int getHeight() { return g_rend ? g_rend->getHeight() : 0; }
}
AudioBackends SoundPlayer::currentSoundBackend = AudioBackends::SDL2;
int SoundPlayerMock_loud = -1;
int SoundPlayer::getLoudness() { return SoundPlayerMock_loud; }
WindowingBackends WindowSE::currentWindowingBackend = WindowingBackends::SDL2;
bool Mixer::musicInitialized = false;
tsf *Mixer::hTsf = nullptr;
bool Scratch::useBytecode = true;
bool Scratch::useJit = true;
int Scratch::projectWidth = 480;
int Scratch::projectHeight = 360;
ProjectType Scratch::projectType = ProjectType::UNEMBEDDED;

int main() {
    MockSpeechMgr sm; MockRenderer rend; rend.sm = &sm; Render::g_rend = &rend;

    // 1. Unknown capability / metadata -> deterministic unsupported
    for (const char *unk : {"", "unknown.foo", "gfx.effect.nonexistent"}) {
        auto q = Capabilities::query(unk);
        assert(!q.known && !q.compiled && !q.available && q.state == Capabilities::CapabilityState::Unsupported);
        assert(std::string(Capabilities::stateToString(q.state)) == "unsupported");
        assert(!Capabilities::isKnown(unk) && !Capabilities::isCompiled(unk) && !Capabilities::isAvailable(unk));
        assert(Capabilities::metadata(unk).empty());
    }

    // 2. Renderer audit checks
    Render::currentRenderer = Renderers::SDL2;
    assert(Capabilities::isAvailable("pen.draw") && Capabilities::isAvailable("pen.color_sensing"));
    assert(Capabilities::isAvailable("gfx.effect.ghost") && Capabilities::isAvailable("gfx.effect.brightness"));
    assert(!Capabilities::isCompiled("gfx.effect.whirl") && !Capabilities::isAvailable("gfx.effect.whirl"));

    Render::currentRenderer = Renderers::Flatland;
    assert(!Capabilities::isCompiled("pen.draw") && !Capabilities::isCompiled("pen.color_sensing"));

    Render::currentRenderer = Renderers::Headless; rend.sm = nullptr; rend.w = 0; rend.h = 0;
    assert(!Capabilities::isCompiled("pen.draw") && !Capabilities::isCompiled("gfx.speech_bubbles") && !Capabilities::isCompiled("display.window_framebuffer"));

    Render::currentRenderer = Renderers::Xbox360;
    assert(Capabilities::isCompiled("gfx.effect.whirl") && Capabilities::isCompiled("gfx.effect.fisheye") && Capabilities::isCompiled("pen.color_sensing"));

    Render::currentRenderer = Renderers::Citro2D;
    assert(Capabilities::isCompiled("pen.draw") && !Capabilities::isCompiled("pen.color_sensing"));
    assert(Capabilities::isCompiled("display.dual_screen") && !Capabilities::isAvailable("display.dual_screen"));
    Render::renderMode = Render::BOTH_SCREENS;
    assert(Capabilities::isAvailable("display.dual_screen"));

    // 3. Runtime vs compile separation
    Render::currentRenderer = Renderers::SDL2; rend.w = 640; rend.h = 480; rend.sm = &sm;
    SoundPlayer::currentSoundBackend = AudioBackends::SDL2;
    FileSystem::g_sf2_exists = false;
#ifdef USE_BUNDLE
    Bundle::sf2Exists = false;
#endif
    assert(Capabilities::isCompiled("audio.music") && !Capabilities::isAvailable("audio.music"));
    assert(Capabilities::query("audio.music").state == Capabilities::CapabilityState::CompiledUnavailable);
#ifdef USE_BUNDLE
    // A bundled font works without any loose file; empty/missing entries do not.
    Bundle::sf2Exists = true;
    Bundle::sf2Size = 0;
    assert(!Capabilities::isAvailable("audio.music"));
    Bundle::sf2Size = 1024;
    assert(!FileSystem::g_sf2_exists);
#else
    FileSystem::g_sf2_exists = true;
#endif
    assert(Capabilities::isAvailable("audio.music"));
    Mixer::musicInitialized = true;
    assert(!Capabilities::isAvailable("audio.music")); // Failed initialization stays unavailable.
    tsf synth;
    Mixer::hTsf = &synth;
    assert(Capabilities::isAvailable("audio.music"));
    Mixer::hTsf = nullptr;
    Mixer::musicInitialized = false;

    SoundPlayer::currentSoundBackend = AudioBackends::Headless;
    assert(!Capabilities::isAvailable("audio.output") && !Capabilities::isAvailable("audio.music"));
    SoundPlayer::currentSoundBackend = AudioBackends::SDL2;

    SoundPlayerMock_loud = -1; assert(Capabilities::isCompiled("audio.microphone") && !Capabilities::isAvailable("audio.microphone"));
    SoundPlayerMock_loud = 42; assert(Capabilities::isAvailable("audio.microphone"));

    OS::g_online = false; assert(Capabilities::isCompiled("net.download") && !Capabilities::isAvailable("net.download"));
    OS::g_online = true; assert(Capabilities::isAvailable("net.download") && Capabilities::isAvailable("net.cloud"));

    Input::g_pad = false; assert(Capabilities::isCompiled("input.controller") && !Capabilities::isAvailable("input.controller"));
    Input::g_pad = true; assert(Capabilities::isAvailable("input.controller"));

    BytecodeJit::g_jit = false; assert(Capabilities::isCompiled("runtime.jit") && !Capabilities::isAvailable("runtime.jit"));
    assert(Capabilities::metadata("execution.mode") == "bytecode");
    BytecodeJit::g_jit = true; assert(Capabilities::isAvailable("runtime.jit"));
    assert(Capabilities::metadata("execution.mode") == "bytecode+jit");

    auto items = Capabilities::listAll();
    std::set<std::string> seen;
    for (const auto &it : items) assert(seen.insert(it.name).second);
    assert(Capabilities::metadata("display.width") == "640");
    assert(Capabilities::metadata("display.pixel_density") == "1.50");
    std::cout << "PASS: Capabilities registry verified (" << items.size() << " keys)\n";
    return 0;
}
'''
    (tmp / "test.cpp").write_text(test_cpp)
    for bundled in (False, True):
        exe = tmp / ("test_caps_bundle" if bundled else "test_caps")
        subprocess.run(
            [
                "c++", "-std=c++17", "-O2",
                *(["-DUSE_BUNDLE"] if bundled else []),
                "-DENABLE_AUDIO", "-DENABLE_DECTALK", "-DENABLE_DOWNLOAD", "-DENABLE_CLOUDVARS",
                "-DENABLE_SVG", "-DENABLE_BITMAP", "-DENABLE_MENU", "-DENABLE_LOADSCREEN",
                "-DENABLE_CACHING", "-DSE_JIT", "-DJIT_BACKEND_SLJIT",
                "-DPLATFORM_HAS_CONTROLLER", "-DPLATFORM_HAS_MOUSE", "-DPLATFORM_HAS_KEYBOARD",
                "-I" + str(stub),
                "-I" + str(ROOT / "include"),
                str(ROOT / "source/platforms/capabilities.cpp"),
                str(tmp / "test.cpp"),
                "-o", str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
