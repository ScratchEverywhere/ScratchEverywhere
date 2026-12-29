#include "menuManager.hpp"
#ifndef LIBRETRO
#include "bytecode_cache.hpp"
#include "image.hpp"
#include "replay.hpp"
#include "translation.hpp"
#include <filesystem>

#if (defined(__linux__) && !defined(__ANDROID__) && !defined(WEBOS) && !defined(LIBRETRO)) || (defined(__FreeBSD__) && !defined(__PS4__)) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4))
#include "hasdeps.hpp"
#ifndef SE_NO_LIBDLGMOD
#include <libdlgmod/libdlgmod.h>
#if !defined(USE_LIBDLGMOD)
#define USE_LIBDLGMOD
#endif
#endif
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <sstream>
#include <sys/stat.h>
#include <utility>
#endif

#include <discord.hpp>
#include <log.hpp>
#ifdef ENABLE_MENU
#include <mainMenu.hpp>
#endif
#include <cstdlib>
#include <inspector.hpp>
#include <renderer.hpp>
#ifdef RENDERER_FLATLAND
#include <flatland_backend.hpp>
#endif
#include <runtime.hpp>
#include <unzip.hpp>

#ifdef ENABLE_AUDIO
#include <audio.hpp>
#endif

#ifdef __SWITCH__
#include <switch.h>
#endif

#if defined(__PSP__) && defined(RENDERER_SDL3)
#include <SDL3/SDL_main.h>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten_browser_file.h>
#include <filesystem.hpp>
#endif

#ifdef __PLAYDATE__
#include <playdate.hpp>
#endif

static void exitApp() {
    MenuManager::cleanup();
    Discord::shutdown();
#ifdef ENABLE_AUDIO
    SoundPlayer::deinit();
#endif
    Render::deInit();
    OS::deinit();
}

static bool initApp() {
    return Scratch::initializeRuntime();
}

static void quitApp() {
#ifdef __EMSCRIPTEN__
    emscripten_cancel_main_loop();
#endif
    exitApp();
#ifdef __PLAYDATE__
    Playdate::appRunning = false;
#else
    exit(0);
#endif
}

#ifdef __PLAYDATE__
void playdateShutdown() {
    quitApp();
}
#endif

#ifdef ENABLE_MENU
enum class MenuStep { Running,
                      Loaded,
                      Quit };

static void beginMainMenu() {
    Replay::cancelPending();
    Replay::armRecording(false);
    Unzip::filePath = "";
    if (!MenuManager::initMainMenu()) return;
#ifdef SE_FILE_DROP
    OS::pendingOpenFile.clear();
#endif
    Discord::setInMenu();
}

static MenuStep stepMainMenu() {
    if (!Render::appShouldRun()) return MenuStep::Quit;

    // TODO: move these somewhere else?
    Input::getInput();
#ifdef __3DS__
    Render::beginFrame(0, UI::Theme::palette.background.r, UI::Theme::palette.background.g, UI::Theme::palette.background.b);
#endif
    Render::beginFrame(1, UI::Theme::palette.background.r, UI::Theme::palette.background.g, UI::Theme::palette.background.b);
    MenuManager::render();
    Render::endFrame(false);

#ifdef SE_FILE_DROP
    if (!OS::pendingOpenFile.empty() && MenuManager::isProjectLoaded == 0) {
        Unzip::filePath = std::move(OS::pendingOpenFile);
        OS::pendingOpenFile.clear();
        MenuManager::loadProject();
    }
#endif

    if (MenuManager::isProjectLoaded) {
        MenuManager::isProjectLoaded = false;
        return MenuStep::Loaded;
    }

#ifdef ENABLE_INSPECTOR
    Inspector::processCommands();
#endif
    return MenuStep::Running;
}
#endif

#ifdef SE_FRAME_STEPPED
#ifdef ENABLE_MENU
static bool menuActive = false;
#endif
#else
bool activateMainMenu() {
#ifdef ENABLE_MENU
    beginMainMenu();
    while (true) {
        switch (stepMainMenu()) {
        case MenuStep::Running:
            break;
        case MenuStep::Loaded:
            return true;
        case MenuStep::Quit:
            return false;
        }
    }
#else
    return false;
#endif
}
#endif

static bool enterMainMenu() {
#ifdef SE_FRAME_STEPPED
#ifdef ENABLE_MENU
    beginMainMenu();
    menuActive = true;
    return true;
#else
    return false;
#endif
#else
    return activateMainMenu();
#endif
}

void mainLoop() {
#if defined(SE_FRAME_STEPPED) && defined(ENABLE_MENU)
    if (menuActive) {
        switch (stepMainMenu()) {
        case MenuStep::Running:
            return;
        case MenuStep::Loaded:
            menuActive = false;
            return;
        case MenuStep::Quit:
            quitApp();
            return;
        }
    }
#endif

    Scratch::startScratchProject();
#ifdef SE_FRAME_STEPPED
    // The project advances one step per frame; hand control back to the platform.
    if (Scratch::projectStepping) return;
#endif

    if (Scratch::nextProject) {
        Scratch::nextProject = false;
        Log::log(Unzip::filePath);
        if (MenuManager::loadProject()) {
            MenuManager::isProjectLoaded = false;
#if defined(__PLAYDATE__) && defined(ENABLE_MENU)
            menuActive = true;
#endif
            return;
        }

        if (Unzip::projectOpened != -3) { // main menu
            quitApp();
            return;
        }

        if (!enterMainMenu()) {
            quitApp();
            return;
        }

        return;
    }

    Unzip::filePath = "";
    Scratch::nextProject = false;
    Scratch::dataNextProject = Value();
    if (OS::toExit || !enterMainMenu()) {
        quitApp();
        return;
    }
}

#ifdef __EMSCRIPTEN__
static bool uploadComplete = false;

static void waitForUpload() {
    if (!Render::appShouldRun()) {
        emscripten_cancel_main_loop();
        exitApp();
        return;
    }
    if (!uploadComplete) return;

    emscripten_cancel_main_loop();
    if (!MenuManager::loadProject()) {
        Log::logCritical("Failed to load uploaded project.", false);
        exitApp();
        return;
    }
    emscripten_set_main_loop(mainLoop, 0, 0);
}
#endif

bool in_path = true;
bool hasdeps() {
    return in_path;
}

#ifdef SE_ASAN_BUILD
extern "C" const char *__asan_default_options() { return "detect_container_overflow=0"; }
#endif

#if defined(WINDOWING_SDL1) || defined(WINDOWING_SDL2)
#include <SDL.h>

extern "C" int main(int argc, char **argv) {
#else
int main(int argc, char **argv) {
#endif
#if defined(USE_LIBDLGMOD) && ((defined(__linux__) && !defined(__ANDROID__) && !defined(WEBOS) && !defined(__UBUNTUTOUCH__) && !defined(LIBRETRO)) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__) || (defined(__sun) && defined(__SVR4)))
    in_path = false;
    bool is_qt = false;
    const char *path = std::getenv("PATH");
    if (path && path[0] != '\0') {

        const char *ptr = std::getenv("XDG_CURRENT_DESKTOP");
        std::string str = ((ptr) ? ptr : "");

        if (!str.empty()) {
            std::transform(str.begin(), str.end(), str.begin(), ::toupper);
            is_qt = (str.find("KDE") != std::string::npos || str.find("TDE") != std::string::npos ||
                     str.find("LXQT") != std::string::npos || str.find("RAZOR") != std::string::npos ||
                     str.find("CUTEFISH") != std::string::npos || str.find("DEEPIN") != std::string::npos ||
                     str.find("DDE") != std::string::npos || str.find("UKUI") != std::string::npos ||
                     str.find("LUMINA") != std::string::npos || str.find("QT") != std::string::npos);
        }

        if (is_qt) {
            struct stat st;
            std::string buf;

            std::string cpp_path(path);
            std::stringstream ss(cpp_path);

            char resolved_path[PATH_MAX];
            std::string cmd = "kdialog";

            while (std::getline(ss, buf, ':')) {
                if (realpath((buf + std::string("/") + cmd).c_str(), resolved_path) && !stat(resolved_path, &st) && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR)) {
                    // Expected dialog CLI executable exists in path!
                    widget_set_system("KDialog");
                    in_path = true;
                    break;
                }
            }
            if (!in_path) {
                struct stat st;
                std::string buf;

                std::string cpp_path(path);
                std::stringstream ss(cpp_path);

                char resolved_path[PATH_MAX];
                std::string cmd = "zenity";

                while (std::getline(ss, buf, ':')) {
                    if (realpath((buf + std::string("/") + cmd).c_str(), resolved_path) && !stat(resolved_path, &st) && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR)) {
                        // Expected dialog CLI executable exists in path!
                        widget_set_system("Zenity");
                        in_path = true;
                        break;
                    }
                }
            }
        } else {
            struct stat st;
            std::string buf;

            std::string cpp_path(path);
            std::stringstream ss(cpp_path);

            char resolved_path[PATH_MAX];
            std::string cmd = "zenity";

            while (std::getline(ss, buf, ':')) {
                if (realpath((buf + std::string("/") + cmd).c_str(), resolved_path) && !stat(resolved_path, &st) && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR)) {
                    // Expected dialog CLI executable exists in path!
                    widget_set_system("Zenity");
                    in_path = true;
                    break;
                }
            }
            if (!in_path) {
                struct stat st;
                std::string buf;

                std::string cpp_path(path);
                std::stringstream ss(cpp_path);

                char resolved_path[PATH_MAX];
                std::string cmd = "kdialog";

                while (std::getline(ss, buf, ':')) {
                    if (realpath((buf + std::string("/") + cmd).c_str(), resolved_path) && !stat(resolved_path, &st) && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR)) {
                        // Expected dialog CLI executable exists in path!
                        widget_set_system("KDialog");
                        in_path = true;
                        break;
                    }
                }
            }
        }
    }
#endif

    bool enableInspector = false;
    std::string replayFile, replayId, recordFile;
    double replayBudget = 0;
    std::string unpackToDest;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--inspector") {
            enableInspector = true;
        } else if (arg == "--unpack-to" && i + 1 < argc) {
            unpackToDest = argv[++i];
        } else if (arg == "--runtime" && i + 1 < argc) {
            const std::string runtime = argv[++i];
            if (runtime == "jit" || runtime == "bytecode" || runtime == "interpreter") {
                Scratch::runtimeOverride = runtime;
            } else {
                Log::logCritical("--runtime must be one of: jit, bytecode, interpreter", true);
            }
        } else if (arg == "--replay" && i + 1 < argc) {
            replayFile = argv[++i];
        } else if (arg == "--replay-id" && i + 1 < argc) {
            replayId = argv[++i];
        } else if (arg == "--replay-budget" && i + 1 < argc) {
            char *endPtr;
            replayBudget = std::strtod(argv[++i], &endPtr);
        } else if (arg == "--replay-realtime") {
            Replay::setCliRealTime(true);
        } else if (arg == "--record" && i + 1 < argc) {
            recordFile = argv[++i];
        } else if (arg == "--glcore") {
            Render::currentRenderer = Renderers::OpenGLCore;
        } else if (arg == "--opengl") {
            Render::currentRenderer = Renderers::OpenGL;
        } else if (arg == "--d3d9") {
            Render::currentRenderer = Renderers::D3D9;
        } else if (arg == "--metal") {
            Render::currentRenderer = Renderers::Metal;
        } else if (arg == "--gdi") {
            Render::currentRenderer = Renderers::GDI;
        } else if (arg == "--headless") {
            Render::currentRenderer = Renderers::Headless;
        }
#ifdef RENDERER_FLATLAND
        else if (arg == "--flatland") {
            Render::currentRenderer = Renderers::Flatland;
        } else if (arg == "--flatland-port" && i + 1 < argc) {
            const long port = std::strtol(argv[++i], nullptr, 10);
            if (port < 1 || port > 65535) {
                Log::logError("Invalid --flatland-port value: " + std::string(argv[i]));
                return 1;
            }
            FlatlandBackend::port = static_cast<uint16_t>(port);
            Render::currentRenderer = Renderers::Flatland;
        }
#endif
        else if (arg == "--sdl1") {
            Render::currentRenderer = Renderers::SDL1;
        } else if (arg == "--sdl2") {
            Render::currentRenderer = Renderers::SDL2;
        } else if (arg == "--vflash") {
            Render::currentRenderer = Renderers::VFlash;
        } else if (arg == "--sdl3") {
            Render::currentRenderer = Renderers::SDL3;
        } else if (arg == "--xbox" || arg == "--nv2a") {
            // Keep the former command-line name as a compatibility alias.
            Render::currentRenderer = Renderers::Xbox;
        }
        // these will never ever be used but like consistency i guess
        else if (arg == "--c2d") {
            Render::currentRenderer = Renderers::Citro2D;
        } else if (arg == "--gl2d") {
            Render::currentRenderer = Renderers::GL2D;
        } else if (Unzip::filePath.empty()) {
#if defined(__PC__)
            Unzip::filePath = arg;
#endif
        }
    }

    if (!initApp()) {
        exitApp();
        return 1;
    }

    srand(time(NULL));
    Replay::configure(replayFile, replayId, replayBudget, recordFile);

    Discord::init();

#ifdef ENABLE_INSPECTOR
    if (enableInspector) Inspector::init();
#endif

#if defined(__PC__)
    if (!unpackToDest.empty()) {
        if (Unzip::filePath.empty()) {
            Log::logCritical("--unpack-to requires a project path, e.g: scratch-everywhere MyProject.sb3 --unpack-to romfs/project", true);
            exitApp();
            return 1;
        }

        ProjectFormat format = Unzip::detectFormat(Unzip::filePath);
        if (format == ProjectFormat::SB1) {
            Log::logCritical("Unpacking is not supported for .sb (Scratch 1.4) projects.", true);
            exitApp();
            return 1;
        }

        std::string sourcePath = Unzip::filePath;
        if (!Unzip::extractProject(sourcePath, unpackToDest)) {
            Log::logCritical("Failed to unpack project to: " + unpackToDest, true);
            exitApp();
            return 1;
        }

        // Load the freshly unpacked copy once, exactly like opening it normally would, so
        // Scratch::useBytecode's cache gets baked into unpackToDest alongside project.json -
        // ready to be copied straight into romfs/project for a bundle.cmake build.
        Unzip::filePath = unpackToDest;
        Unzip::unpackedFormatHint = format;
        if (!MenuManager::loadProject()) {
            Log::logCritical("Unpacked project to " + unpackToDest + ", but failed to load it back to bake its bytecode cache.", true);
            exitApp();
            return 1;
        }

        std::string folder = unpackToDest;
        if (!folder.empty() && folder.back() != '/' && folder.back() != '\\') folder += '/';
        if (BytecodeCache::isCompleteCacheFile(folder + "bytecode.cache")) {
            std::error_code removeError;
            if (std::filesystem::remove(folder + "project.json", removeError)) Log::log("Removed project.json (the bytecode cache replaces it).");
            else if (removeError) Log::logWarning("Could not remove project.json: " + removeError.message());
            Log::log("Unpacked '" + sourcePath + "' to '" + unpackToDest + "' (project.json replaced by a complete bytecode cache).");
        } else {
            Log::logWarning("The bytecode cache is not complete (no bytecode runtime, or an .sb2 project); keeping project.json.");
            Log::log("Unpacked '" + sourcePath + "' to '" + unpackToDest + "' (with a baked bytecode cache).");
        }
        exitApp();
        return 0;
    }
#endif

#ifdef SE_FILE_DROP
    if (Unzip::filePath.empty()) {
        Render::appShouldRun();
        if (!OS::pendingOpenFile.empty()) {
            Unzip::filePath = std::move(OS::pendingOpenFile);
            OS::pendingOpenFile.clear();
        }
    }
#endif

#if !defined(__EMSCRIPTEN__) && defined(ENABLE_MENU)
    if (!Unzip::filePath.empty()) {
#endif
        if (!MenuManager::initMainMenu()) {
            exitApp();
            return 0;
        }
        if (!MenuManager::loadProject()) {
            if (Unzip::projectOpened == -3) {
#ifdef __EMSCRIPTEN__
                emscripten_browser_file::upload(".sb3,.sb2,.sb", [](std::string const &filename, std::string const &mime_type, std::string_view buffer, void *userdata) {
                if (!FileSystem::fileExists(OS::getScratchFolderLocation())) FileSystem::createDirectory(OS::getScratchFolderLocation());
                std::ofstream f(OS::getScratchFolderLocation() + filename, std::ios::binary);
                f.write(buffer.data(), buffer.size());
                f.close();
                Unzip::filePath = OS::getScratchFolderLocation() + filename;
                *(bool *)userdata = true; }, &uploadComplete);
                emscripten_set_main_loop(waitForUpload, 0, 1);
#endif
            } else {
                exitApp();
                return 0;
            }
        }
#if !defined(__EMSCRIPTEN__) && defined(ENABLE_MENU)
    } else {
        if (!enterMainMenu()) {
            exitApp();
            return 0;
        }
    }
#endif

#ifdef __EMSCRIPTEN__
    emscripten_set_main_loop(mainLoop, 0, 1);
#elif defined(__PLAYDATE__)
    Playdate::appRunning = true;
    return 0;
#else
while (1)
    mainLoop();
#endif
    exitApp();
    return 0;
}
#endif
