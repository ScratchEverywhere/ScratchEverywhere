#include <platforms/capabilities.hpp>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif
#include <audio.hpp>
#include <audiostack.hpp>
#include <bytecode_jit.hpp>
#include <filesystem.hpp>
#include <input.hpp>
#include <os.hpp>
#include <renderer.hpp>
#include <runtime.hpp>
#include <unzip.hpp>
#include <window.hpp>

#include <array>
#include <cstdio>

namespace Capabilities {
namespace {

bool hasActiveRenderer() {
    return Render::getGlobalRenderer() != nullptr;
}

bool isHeadlessRenderer() {
    return !hasActiveRenderer() ||
           Render::currentRenderer == Renderers::Headless;
}

bool isFlatlandRenderer() {
    return Render::currentRenderer == Renderers::Flatland;
}

bool isNonVisualRenderer() {
    return isHeadlessRenderer() || isFlatlandRenderer();
}

bool rendererImplementsPenDraw() {
    switch (Render::currentRenderer) {
    case Renderers::Metal:
    case Renderers::D3D9:
    case Renderers::OpenGLCore:
    case Renderers::OpenGL:
    case Renderers::Xbox:
    case Renderers::GX2:
    case Renderers::SDL3:
    case Renderers::SDL2:
    case Renderers::Citro2D:
    case Renderers::SDL1:
    case Renderers::GDI:
    case Renderers::Playdate:
    case Renderers::Xbox360:
        return true;
    case Renderers::GL2D:     // initPen() explicitly returns false
    case Renderers::Headless: // no-op stub
    case Renderers::Flatland: // no-op stub
    case Renderers::_count:
        return false;
    }
    return false;
}

bool rendererImplementsPenColorSensing() {
    switch (Render::currentRenderer) {
    case Renderers::Metal:
    case Renderers::D3D9:
    case Renderers::OpenGLCore:
    case Renderers::OpenGL:
    case Renderers::Xbox:
    case Renderers::GX2:
    case Renderers::SDL3:
    case Renderers::SDL2:
    case Renderers::SDL1:
    case Renderers::GDI:
    case Renderers::Xbox360:
        return true;
    case Renderers::Citro2D: // samplePenColor inherits default false
    case Renderers::GL2D:
    case Renderers::Headless:
    case Renderers::Flatland:
    case Renderers::Playdate: // Monochrome backend; this full effect is absent.
    case Renderers::_count:
        return false;
    }
    return false;
}

bool rendererImplementsGhostEffect() {
    switch (Render::currentRenderer) {
    case Renderers::Metal:
    case Renderers::D3D9:
    case Renderers::OpenGLCore:
    case Renderers::OpenGL:
    case Renderers::Xbox:
    case Renderers::GX2:
    case Renderers::SDL3:
    case Renderers::SDL2:
    case Renderers::Citro2D:
    case Renderers::SDL1:
    case Renderers::GDI:
    case Renderers::Xbox360:
        return true;
    case Renderers::GL2D:
    case Renderers::Headless:
    case Renderers::Flatland:
    case Renderers::Playdate: // Monochrome backend; this full effect is absent.
    case Renderers::_count:
        return false;
    }
    return false;
}

bool rendererImplementsBrightnessEffect() {
    switch (Render::currentRenderer) {
    case Renderers::Metal:
    case Renderers::D3D9:
    case Renderers::OpenGLCore:
    case Renderers::Xbox:
    case Renderers::GX2:
    case Renderers::SDL3:
    case Renderers::SDL2:
    case Renderers::Citro2D:
    case Renderers::Xbox360:
        return true;
    case Renderers::OpenGL: // fixed-function glColor4f path ignores brightness
    case Renderers::SDL1:   // TODO comment in image_sdl1.cpp
    case Renderers::GDI:
    case Renderers::GL2D:
    case Renderers::Headless:
    case Renderers::Flatland:
    case Renderers::Playdate: // Monochrome backend; this full effect is absent.
    case Renderers::_count:
        return false;
    }
    return false;
}

bool rendererImplementsShaderEffects() {
    switch (Render::currentRenderer) {
    case Renderers::Metal:
    case Renderers::D3D9:
    case Renderers::OpenGLCore:
    case Renderers::Xbox:
    case Renderers::GX2:
    case Renderers::Xbox360:
        return true;
    case Renderers::OpenGL:
    case Renderers::SDL3:
    case Renderers::SDL2:
    case Renderers::Citro2D:
    case Renderers::GL2D:
    case Renderers::SDL1:
    case Renderers::GDI:
    case Renderers::Headless:
    case Renderers::Flatland:
    case Renderers::Playdate: // Monochrome backend; this full effect is absent.
    case Renderers::_count:
        return false;
    }
    return false;
}

bool audioCompiledWithRealBackend() {
#ifndef ENABLE_AUDIO
    return false;
#else
#if defined(AUDIO_HEADLESS) && !defined(AUDIO_SDL2) && !defined(AUDIO_SDL3) && \
    !defined(AUDIO_SDL1) && !defined(AUDIO_LIBPULSE) &&                        \
    !defined(AUDIO_WINMM) && !defined(AUDIO_N3DS) && !defined(AUDIO_NDS) &&    \
    !defined(AUDIO_WIIU) && !defined(AUDIO_XBOX) && !defined(AUDIO_XBOX360) && \
    !defined(AUDIO_LIBRETRO) && !defined(AUDIO_FLATLAND) &&                    \
    !defined(AUDIO_COREAUDIO) && !defined(AUDIO_PLAYDATE)
    return false;
#else
    return SoundPlayer::currentSoundBackend != AudioBackends::Disabled &&
           SoundPlayer::currentSoundBackend != AudioBackends::Headless;
#endif
#endif
}

bool audioOutputAvailable() {
    if (!audioCompiledWithRealBackend()) {
        return false;
    }
    return SoundPlayer::currentSoundBackend != AudioBackends::_default &&
           SoundPlayer::currentSoundBackend != AudioBackends::Disabled &&
           SoundPlayer::currentSoundBackend != AudioBackends::Headless;
}

bool audioBackendHasMicrophone() {
#ifndef ENABLE_AUDIO
    return false;
#else
    switch (SoundPlayer::currentSoundBackend) {
    case AudioBackends::CoreAudio:
    case AudioBackends::Libpulse:
    case AudioBackends::WinMM:
    case AudioBackends::N3DS:
    case AudioBackends::NDS:
    case AudioBackends::WiiU:
    case AudioBackends::SDL3:
    case AudioBackends::SDL2:
        return true;
    case AudioBackends::Libretro:
#ifdef SE_LIBRETRO_MICROPHONE
        return true;
#else
        return false;
#endif
    case AudioBackends::XboxAudio:
    case AudioBackends::Xbox360:
    case AudioBackends::SDL1:
    case AudioBackends::Headless:
    case AudioBackends::Disabled:
    case AudioBackends::Flatland:
    case AudioBackends::Playdate:
    case AudioBackends::_default:
        return false;
    }
    return false;
#endif
}

bool windowBackendImplementsSoftwareKeyboard() {
    if (isNonVisualRenderer()) {
        return false;
    }
    switch (WindowSE::currentWindowingBackend) {
    case WindowingBackends::SDL3:
    case WindowingBackends::SDL2:
    case WindowingBackends::GLFW:
    case WindowingBackends::N3DS:
    case WindowingBackends::Win32:
    case WindowingBackends::Cocoa:
    case WindowingBackends::Playdate:
    case WindowingBackends::Xbox360:
        return true;
    case WindowingBackends::Xbox:
    case WindowingBackends::NDS:
    case WindowingBackends::WiiU:
    case WindowingBackends::SDL1:
    case WindowingBackends::Libretro:
#ifdef ENABLE_MENU
        // InputDevice falls back to SE's in-application keyboard.
        return true;
#else
        return false;
#endif
    case WindowingBackends::Headless:
    case WindowingBackends::Flatland:
    case WindowingBackends::_default:
        return false;
    }
    return false;
}

bool platformImplementsOnlineCheck() {
#if defined(__PLAYDATE__) || defined(GAMECUBE) || defined(__NDS__) || \
    defined(__WIIU__) || defined(LIBRETRO)
    return false; // OS::isOnline() or platform networking is disabled
#elif defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS) || \
    defined(__XBOX360__) || defined(__XBOX__) || defined(__3DS__)
    return true;
#else
    return false;
#endif
}

struct CapabilitySpec {
    const char *name;
    const char *domain;
    const char *description;
    bool (*isCompiled)();
    bool (*isAvailable)();
};

#define BOOL_FN(name, expr) \
    bool name() {           \
        return (expr);      \
    }

// --- runtime.* ---
BOOL_FN(c_true, true)
BOOL_FN(a_bytecode, Scratch::useBytecode)

#ifdef SE_JIT
BOOL_FN(c_jit, true)
BOOL_FN(a_jit, Scratch::useBytecode &&BytecodeJit::enabled())
#else
BOOL_FN(c_jit, false)
BOOL_FN(a_jit, false)
#endif

#if defined(SE_JIT) && defined(JIT_BACKGROUND_COMPILE)
BOOL_FN(c_jit_bg, true)
BOOL_FN(a_jit_bg, Scratch::useBytecode &&BytecodeJit::enabled())
#else
BOOL_FN(c_jit_bg, false)
BOOL_FN(a_jit_bg, false)
#endif

#ifdef ENABLE_CACHING
BOOL_FN(c_caching, true)
#else
BOOL_FN(c_caching, false)
#endif

#if defined(__NDS__) || defined(__PLAYDATE__)
BOOL_FN(c_threads, false)
#else
BOOL_FN(c_threads, true)
#endif

#ifdef ENABLE_CUSTOM_EXTENSIONS
BOOL_FN(c_custom_ext, true)
#else
BOOL_FN(c_custom_ext, false)
#endif

#ifdef ENABLE_JS_EXTENSIONS
BOOL_FN(c_js_ext, true)
#else
BOOL_FN(c_js_ext, false)
#endif

#ifdef ENABLE_INSPECTOR
BOOL_FN(c_inspector, true)
#else
BOOL_FN(c_inspector, false)
#endif

// --- ui.* ---
#ifdef ENABLE_MENU
BOOL_FN(c_menu, true)
BOOL_FN(a_pause_menu, Scratch::projectType == ProjectType::UNEMBEDDED ||
                          (Scratch::projectType == ProjectType::UNZIPPED &&
                           Unzip::UnpackedInSD))
#else
BOOL_FN(c_menu, false)
BOOL_FN(a_pause_menu, false)
#endif

#ifdef ENABLE_LOADSCREEN
BOOL_FN(c_loadscreen, true)
#else
BOOL_FN(c_loadscreen, false)
#endif

// --- display.* ---
BOOL_FN(c_dual_screen, Render::currentRenderer == Renderers::Citro2D ||
                           Render::currentRenderer == Renderers::GL2D)
BOOL_FN(a_dual_screen,
        c_dual_screen() && Render::renderMode == Render::BOTH_SCREENS)
BOOL_FN(c_bitmap_half_quality, Scratch::bitmapHalfQuality)
BOOL_FN(c_framebuffer, !isHeadlessRenderer())
BOOL_FN(a_framebuffer, c_framebuffer() && hasActiveRenderer() &&
                           Render::getWidth() > 0 && Render::getHeight() > 0)

// --- gfx.* ---
#ifdef ENABLE_BITMAP
BOOL_FN(c_bitmap, !isHeadlessRenderer())
#else
BOOL_FN(c_bitmap, false)
#endif

#ifdef ENABLE_SVG
BOOL_FN(c_svg, !isHeadlessRenderer())
#else
BOOL_FN(c_svg, false)
#endif

BOOL_FN(a_has_renderer, hasActiveRenderer())
BOOL_FN(c_speech_bubbles, !isNonVisualRenderer() &&
                              Render::currentRenderer != Renderers::Playdate)
BOOL_FN(a_speech_bubbles, c_speech_bubbles() && hasActiveRenderer())

BOOL_FN(c_fx_ghost, rendererImplementsGhostEffect())
BOOL_FN(c_fx_brightness, rendererImplementsBrightnessEffect())
BOOL_FN(c_fx_shader, rendererImplementsShaderEffects())

// --- pen.* ---
BOOL_FN(c_pen_draw, rendererImplementsPenDraw())
BOOL_FN(c_pen_color_sensing, rendererImplementsPenColorSensing())

// --- audio.* ---
BOOL_FN(c_audio_output, audioCompiledWithRealBackend())
BOOL_FN(a_audio_output, audioOutputAvailable())

#if defined(ENABLE_AUDIO) && !defined(NO_MUSIC)
bool soundFontAvailable() {
    const std::string path = OS::getRomFSLocation() + "gfx/ingame/scratch.sf2";
#ifdef USE_BUNDLE
    const auto entry = Bundle::assets().find(path);
    return entry && entry->size() > 0;
#else
    return FileSystem::fileExists(path);
#endif
}
BOOL_FN(c_audio_music, audioCompiledWithRealBackend())
BOOL_FN(a_audio_music, audioOutputAvailable() &&
                           (Mixer::musicInitialized ? (Mixer::hTsf != nullptr)
                                                    : soundFontAvailable()))
#else
BOOL_FN(c_audio_music, false)
BOOL_FN(a_audio_music, false)
#endif

#if defined(ENABLE_AUDIO) && defined(ENABLE_DECTALK)
BOOL_FN(c_audio_dectalk, audioCompiledWithRealBackend())
BOOL_FN(a_audio_dectalk, audioOutputAvailable())
#else
BOOL_FN(c_audio_dectalk, false)
BOOL_FN(a_audio_dectalk, false)
#endif

#if defined(ENABLE_AUDIO) && defined(ENABLE_DOWNLOAD)
BOOL_FN(c_audio_tts_online, audioCompiledWithRealBackend())
BOOL_FN(a_audio_tts_online, audioOutputAvailable() && OS::isOnline())
#else
BOOL_FN(c_audio_tts_online, false)
BOOL_FN(a_audio_tts_online, false)
#endif

BOOL_FN(c_audio_mic, audioBackendHasMicrophone())
BOOL_FN(a_audio_mic, c_audio_mic() && audioOutputAvailable() &&
                         SoundPlayer::getLoudness() >= 0)

// --- net.* ---
BOOL_FN(c_net_online, platformImplementsOnlineCheck())
BOOL_FN(a_net_online, c_net_online() && OS::isOnline())

#ifdef ENABLE_DOWNLOAD
BOOL_FN(c_net_download, platformImplementsOnlineCheck())
BOOL_FN(a_net_download, c_net_download() && OS::isOnline())
#else
BOOL_FN(c_net_download, false)
BOOL_FN(a_net_download, false)
#endif

#ifdef ENABLE_CLOUDVARS
BOOL_FN(c_net_cloud, platformImplementsOnlineCheck())
BOOL_FN(a_net_cloud, c_net_cloud() && OS::isOnline())
#else
BOOL_FN(c_net_cloud, false)
BOOL_FN(a_net_cloud, false)
#endif

// --- input.* ---
#ifdef PLATFORM_HAS_CONTROLLER
BOOL_FN(c_controller, !isHeadlessRenderer())
BOOL_FN(a_controller, c_controller() && Input::hasConnectedGamepad())
#else
BOOL_FN(c_controller, false)
BOOL_FN(a_controller, false)
#endif

#ifdef PLATFORM_HAS_MOUSE
BOOL_FN(c_mouse, !isHeadlessRenderer())
#else
BOOL_FN(c_mouse, false)
#endif

#ifdef PLATFORM_HAS_TOUCH
BOOL_FN(c_touch, !isHeadlessRenderer())
#else
BOOL_FN(c_touch, false)
#endif

#ifdef PLATFORM_HAS_KEYBOARD
BOOL_FN(c_keyboard, !isHeadlessRenderer())
#else
BOOL_FN(c_keyboard, false)
#endif

BOOL_FN(c_soft_keyboard, windowBackendImplementsSoftwareKeyboard())

#undef BOOL_FN

constexpr std::array<CapabilitySpec, 41> kRegistry = {{
    {"runtime.bytecode", "runtime", "Compiled bytecode VM execution support",
     c_true, a_bytecode},
    {"runtime.jit", "runtime", "Native machine-code JIT compilation support",
     c_jit, a_jit},
    {"runtime.jit_background", "runtime",
     "Asynchronous background JIT tier-up thread", c_jit_bg, a_jit_bg},
    {"runtime.caching", "runtime", "Pointer caching for blocks/monitors/inputs",
     c_caching, c_caching},
    {"runtime.threads", "runtime", "Platform OS multi-threading support",
     c_threads, c_threads},
    {"runtime.js_extensions", "runtime",
     "JavaScript extension loader (QuickJS)", c_js_ext, c_js_ext},
    {"runtime.custom_extensions", "runtime",
     "External Lua (.see) extension loader", c_custom_ext, c_custom_ext},
    {"runtime.inspector", "runtime", "Runtime inspector debugging bridge",
     c_inspector, c_inspector},

    {"ui.menu", "ui", "Built-in Main Menu & project browser", c_menu, c_menu},
    {"ui.loadscreen", "ui", "Threaded loading screen support", c_loadscreen,
     c_loadscreen},
    {"ui.pause_menu", "ui",
     "In-game pause menu available for loaded browser/SD projects", c_menu,
     a_pause_menu},

    {"display.dual_screen", "display",
     "Dual-screen layout (3DS/NDS top+bottom screens)", c_dual_screen,
     a_dual_screen},
    {"display.bitmap_half_quality", "display",
     "Half-resolution bitmap scaling flag (NDS/GC/PSP)", c_bitmap_half_quality,
     c_bitmap_half_quality},
    {"display.window_framebuffer", "display",
     "Non-zero interactive graphical framebuffer", c_framebuffer,
     a_framebuffer},

    {"gfx.bitmap", "gfx", "Raster PNG/JPG costume decoding & rendering",
     c_bitmap, a_has_renderer},
    {"gfx.svg", "gfx", "Vector SVG costume decoding & rasterization", c_svg,
     a_has_renderer},
    {"gfx.speech_bubbles", "gfx", "Say/think speech bubble rendering manager",
     c_speech_bubbles, a_speech_bubbles},
    {"gfx.effect.ghost", "gfx",
     "Opacity / ghost graphic effect in active renderer", c_fx_ghost,
     a_has_renderer},
    {"gfx.effect.brightness", "gfx",
     "Brightness graphic effect in active renderer", c_fx_brightness,
     a_has_renderer},
    {"gfx.effect.color", "gfx", "HSV hue-shift color effect in active renderer",
     c_fx_shader, a_has_renderer},
    {"gfx.effect.mosaic", "gfx", "Mosaic tiling effect in active renderer",
     c_fx_shader, a_has_renderer},
    {"gfx.effect.pixelate", "gfx", "Pixelate grid effect in active renderer",
     c_fx_shader, a_has_renderer},
    {"gfx.effect.whirl", "gfx",
     "Whirl radial distortion shader effect in active renderer", c_fx_shader,
     a_has_renderer},
    {"gfx.effect.fisheye", "gfx",
     "Fisheye radial lens shader effect in active renderer", c_fx_shader,
     a_has_renderer},

    {"pen.draw", "pen", "Persistent pen canvas drawing (lines/dots/clear)",
     c_pen_draw, a_has_renderer},
    {"pen.stamp", "pen", "Sprite costume stamping onto persistent pen canvas",
     c_pen_draw, a_has_renderer},
    {"pen.color_sensing", "pen",
     "Pixel readback for touching-color & color-touching-color",
     c_pen_color_sensing, a_has_renderer},

    {"audio.output", "audio", "Active non-headless audio output mixer device",
     c_audio_output, a_audio_output},
    {"audio.music", "audio", "SoundFont2 MIDI synthesizer music extension",
     c_audio_music, a_audio_music},
    {"audio.dectalk", "audio",
     "Local SharpVox/DECtalk speech adapter (audible correctness requires "
     "testing)",
     c_audio_dectalk, a_audio_dectalk},
    {"audio.tts_online", "audio",
     "Downloaded Scratch online Text-to-Speech synthesis", c_audio_tts_online,
     a_audio_tts_online},
    {"audio.microphone", "audio", "Microphone loudness capture input",
     c_audio_mic, a_audio_mic},

    {"net.online", "net", "Network stack & link-status online reporting",
     c_net_online, a_net_online},
    {"net.download", "net",
     "HTTP/HTTPS requests through the configured network backend",
     c_net_download, a_net_download},
    {"net.translate", "net", "Scratch Translate web service via download stack",
     c_net_download, a_net_download},
    {"net.cloud", "net",
     "Cloud variables client through the configured WebSocket backend",
     c_net_cloud, a_net_cloud},

    {"input.controller", "input",
     "Physical gamepad compiled & currently connected", c_controller,
     a_controller},
    {"input.mouse", "input", "Pointer/mouse input supported on active platform",
     c_mouse, c_mouse},
    {"input.touch", "input",
     "Touchscreen pointer input supported on active platform", c_touch,
     c_touch},
    {"input.keyboard", "input", "Hardware keyboard key events", c_keyboard,
     c_keyboard},
    {"input.software_keyboard", "input",
     "Interactive ask-block software keyboard dialog", c_soft_keyboard,
     c_soft_keyboard},
}};

const CapabilitySpec *findSpec(std::string_view name) {
    for (const auto &spec : kRegistry) {
        if (name == spec.name) {
            return &spec;
        }
    }
    return nullptr;
}

CapabilityQuery evalSpec(const CapabilitySpec &spec) {
    const bool compiled = spec.isCompiled();
    const bool available = compiled && spec.isAvailable();
    CapabilityState state = CapabilityState::Unsupported;
    if (compiled) {
        state = available ? CapabilityState::Available
                          : CapabilityState::CompiledUnavailable;
    }
    return CapabilityQuery{true, compiled, available, state};
}

std::string rendererName() {
    const size_t idx = static_cast<size_t>(Render::currentRenderer);
    if (idx < RendererNames.size()) {
        return std::string(RendererNames[idx]);
    }
    return "Unknown";
}

std::string audioBackendName() {
    const size_t idx = static_cast<size_t>(SoundPlayer::currentSoundBackend);
    if (idx < AudioBackendNames.size()) {
        return std::string(AudioBackendNames[idx]);
    }
    return "Disabled";
}

std::string jitBackendName() {
#if !defined(SE_JIT)
    return "none";
#elif defined(JIT_BACKEND_LLVM)
    return "llvm";
#elif defined(JIT_BACKEND_ASMJIT)
    return "asmjit";
#elif defined(JIT_BACKEND_SLJIT)
    return "sljit";
#else
    return "unknown";
#endif
}

std::string localTtsBackendName() {
#if !defined(ENABLE_DECTALK)
    return "none";
#elif defined(DECTALK_USE_SHARPVOX)
    return "sharpvox";
#else
    return "dectalkmini";
#endif
}

std::string jsBackendName() {
#ifdef ENABLE_JS_EXTENSIONS
    return "quickjs";
#else
    return "none";
#endif
}

std::string executionMode() {
    if (!Scratch::useBytecode) {
        return "interpreter";
    }
#ifdef SE_JIT
    if (BytecodeJit::enabled()) {
        return "bytecode+jit";
    }
#endif
    return "bytecode";
}

std::string buildConfigString() {
    std::string out =
#ifdef NDEBUG
        "Release";
#else
        "Debug";
#endif
#ifdef ENABLE_MENU
    out += ",menu";
#else
    out += ",romfs";
#endif
#ifdef SE_JIT
    out += ",jit=" + jitBackendName();
#else
    out += ",nojit";
#endif
#ifdef ENABLE_AUDIO
    out += ",audio";
#endif
#ifdef ENABLE_DECTALK
    out += ",dectalk,local_tts=" + localTtsBackendName();
#endif
#ifdef ENABLE_JS_EXTENSIONS
    out += ",js=quickjs";
#endif
#ifdef ENABLE_DOWNLOAD
    out += ",download";
#endif
#ifdef ENABLE_CLOUDVARS
    out += ",cloud";
#endif
    return out;
}

} // namespace

const char *stateToString(CapabilityState state) {
    switch (state) {
    case CapabilityState::Available:
        return "available";
    case CapabilityState::CompiledUnavailable:
        return "compiled_unavailable";
    case CapabilityState::Unsupported:
        return "unsupported";
    }
    return "unsupported";
}

bool isKnown(std::string_view name) {
    return findSpec(name) != nullptr;
}

CapabilityQuery query(std::string_view name) {
    const CapabilitySpec *spec = findSpec(name);
    if (!spec) {
        return CapabilityQuery{false, false, false,
                               CapabilityState::Unsupported};
    }
    return evalSpec(*spec);
}

bool isCompiled(std::string_view name) {
    return query(name).compiled;
}

bool isAvailable(std::string_view name) {
    return query(name).available;
}

std::string metadata(std::string_view key) {
    if (key == "platform.name") {
        return OS::getPlatform();
    }
    if (key == "platform.enhanced") {
        return OS::isEnhancedPlatform() ? "true" : "false";
    }
    if (key == "platform.build_config") {
        return buildConfigString();
    }
    if (key == "renderer.name") {
        return rendererName();
    }
    if (key == "audio.backend") {
        return audioBackendName();
    }
    if (key == "audio.local_tts_backend") {
        return localTtsBackendName();
    }
    if (key == "js.backend") {
        return jsBackendName();
    }
    if (key == "jit.backend") {
        return jitBackendName();
    }
    if (key == "execution.mode") {
        return executionMode();
    }
    if (key == "display.width") {
        return std::to_string(hasActiveRenderer() ? Render::getWidth() : 0);
    }
    if (key == "display.height") {
        return std::to_string(hasActiveRenderer() ? Render::getHeight() : 0);
    }
    if (key == "display.pixel_density") {
        char buf[32];
        const float density =
            hasActiveRenderer() ? Render::getGlobalRenderer()->getPixelDensity()
                                : 1.0f;
        std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(density));
        return std::string(buf);
    }
    if (key == "stage.width") {
        return std::to_string(Scratch::projectWidth);
    }
    if (key == "stage.height") {
        return std::to_string(Scratch::projectHeight);
    }
    return "";
}

std::vector<CapabilityInfo> listAll() {
    std::vector<CapabilityInfo> out;
    out.reserve(kRegistry.size());
    for (const auto &spec : kRegistry) {
        out.push_back(
            {spec.name, spec.domain, spec.description, evalSpec(spec).state});
    }
    return out;
}

std::vector<MetadataEntry> listMetadata() {
    static constexpr std::array<const char *, 14> kKeys = {
        "platform.name",
        "platform.enhanced",
        "platform.build_config",
        "renderer.name",
        "audio.backend",
        "audio.local_tts_backend",
        "js.backend",
        "jit.backend",
        "execution.mode",
        "display.width",
        "display.height",
        "display.pixel_density",
        "stage.width",
        "stage.height",
    };
    std::vector<MetadataEntry> out;
    out.reserve(kKeys.size());
    for (const char *key : kKeys) {
        out.push_back({key, metadata(key)});
    }
    return out;
}

std::string snapshot() {
    std::string out;
    for (const auto &item : listAll()) {
        if (!out.empty()) {
            out += ';';
        }
        out += item.name;
        out += '=';
        out += stateToString(item.state);
    }
    return out;
}

} // namespace Capabilities
