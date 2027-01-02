#include "runtime.hpp"
#include "audiostack.hpp"
#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "bytecode_jit.hpp"
#include "collision.hpp"
#include "discord.hpp"
#include "math.hpp"
#include "menuManager.hpp"
#include "replay.hpp"
#include "settings.hpp"
#include "translation.hpp"
#include "types.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <downloader.hpp>
#include <font_atlas.hpp>
#include <image.hpp>
#include <input.hpp>
#include <iostream>
#include <log.hpp>
#include <math.h>
#include <memory>
#include <memory_monitor.hpp>
#include <os.hpp>
#include <parser.hpp>
#include <renderer.hpp>
#include <set>
#include <speech_manager.hpp>
#include <string>
#include <string_view>
#include <touch_controls.hpp>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(__XBOX__)
#include <malloc.h>
#ifdef RENDERER_XBOX
#include "renderer_xbox.hpp"
#include "image_xbox.hpp"
#endif
#endif

#ifdef ENABLE_MENU
#include <popupMenu.hpp>
#endif

#ifdef ENABLE_INSPECTOR
#include <inspector.hpp>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#ifdef ENABLE_CUSTOM_EXTENSIONS
#include <extensions/interface.hpp>
#include <extensions/meta.hpp>

std::vector<std::unique_ptr<extensions::Extension>> Scratch::extensions;
#endif

#if defined(ENABLE_DECTALK) && defined(ENABLE_AUDIO)
#define DT_EXTERN
#ifdef DECTALK_USE_KONTALK
#include <DTCompat.h>
#else
#include <epsonapi.h>
#endif
#endif

std::vector<Block *> Scratch::blocks;
std::vector<Sprite *> Scratch::sprites;
uint64_t Scratch::spritesEpoch = 0;
Sprite *Scratch::stageSprite;
std::string Scratch::answer;
ProjectType Scratch::projectType;

std::vector<BlockState *> Pools::states;
std::vector<ScriptThread *> Pools::threads;
BlockExecutor executor;

bool Scratch::hasNativeExtensions = false;

double Scratch::tempo = 60;

std::unordered_map<std::string, std::string> Scratch::unresolvedVariableNames;
int Scratch::projectWidth = 480;
int Scratch::projectHeight = 360;
int Scratch::cloneCount;
int Scratch::maxClones = 300;
int Scratch::FPS = 30;
uint8_t Scratch::textureQuality = 2;
bool Scratch::qualityLowered = false;
bool Scratch::smartQuality = false;
bool Scratch::turbo = false;
bool Scratch::interpolation = false;
bool Scratch::hqpen = false;
bool Scratch::fencing = true;
bool Scratch::miscellaneousLimits = true;
bool Scratch::shouldStop = false;
bool Scratch::forceRedraw = false;
bool Scratch::accuratePen = false;
bool Scratch::accurateCollision = true;
bool Scratch::debugVars = false;
bool Scratch::sb3InRam = true;
bool Scratch::warpTimer = true;
bool Scratch::bitmapHalfQuality = true;
bool Scratch::imageCache = false;
#if defined(__NDS__) || defined(GAMECUBE) || defined(__PSP__)
bool Scratch::useBytecode = false;
#else
bool Scratch::useBytecode = true;
#endif
bool Scratch::useJit = false;
std::string Scratch::runtimeOverride;
bool Scratch::bytecodeCacheTooNew = false;
bool Scratch::highQualitySvgs = true;

double Scratch::counter = 0;

bool Scratch::nextProject = false;
Value Scratch::dataNextProject;
std::string Scratch::newBroadcast; // Once a broadcast block is executed, it stores the message here and starts all Hat blocks.

bool Scratch::useCustomUsername = false;
std::string Scratch::customUsername;

std::unordered_map<std::string, std::shared_ptr<Image>> Scratch::costumeImages;
uint64_t Scratch::costumeImagesGeneration = 1;
std::set<std::string> Scratch::failedCostumeImages;
std::unordered_map<std::string, Scratch::CostumeRetry> Scratch::costumeRetries;

namespace {
template <class F>
void forEachImage(F &&visit, bool includeMasks = true) {
    std::unordered_set<const Image *> seen;
    auto add = [&](const Image *image) {
        if (image && seen.insert(image).second) visit(*image);
    };
    for (const auto &[name, image] : Scratch::costumeImages)
        add(image.get());
    if (includeMasks) {
        for (const Sprite *sprite : Scratch::sprites) {
            for (const Costume &costume : sprite->costumes) {
                if (costume.collisionMask) add(costume.collisionMask->image.get());
            }
        }
    }
#ifdef ENABLE_MENU
    if (MenuManager::elements) {
        for (const auto &[path, image] : MenuManager::elements->imageData)
            add(image.get());
    }
#endif
}

void registerMemoryReporters() {
    using MemoryMonitor::Category;
    static const auto gpuIsInProcess = [] { return MemoryMonitor::lastStats().secondaryTotal == 0 && Render::currentRenderer != Renderers::GL2D; };
    MemoryMonitor::registerReporter(Category::Images, [] {
        size_t bytes = 0;
        const bool gpu = gpuIsInProcess();
        const Scratch::ImageMemory *counted = Scratch::countedMaskImageMemory();
        forEachImage([&](const Image &image) { bytes += image.cpuBytes() + (gpu ? image.gpuBytes() : 0); }, counted == nullptr);
        if (counted) bytes += counted->cpuBytes + (gpu ? counted->gpuBytes : 0);
        return bytes;
    });
    MemoryMonitor::registerReporter(Category::Graphics, [] {
        const size_t penCopy = globalRenderer ? globalRenderer->penColorBytes() : size_t(0);
        const OS::MemoryStats &stats = MemoryMonitor::lastStats();
        if (stats.graphicsBytes == 0 || stats.secondaryTotal) return penCopy;
        size_t counted = FontManager::gpuBytes();
        forEachImage([&](const Image &image) { counted += image.gpuBytes(); });
        return penCopy + (stats.graphicsBytes > counted ? stats.graphicsBytes - counted : size_t(0));
    });
    MemoryMonitor::registerReporter(Category::Audio, [] { return Mixer::memoryBytes(); });
    MemoryMonitor::registerReporter(Category::Fonts, [] { return FontManager::memoryBytes() + (gpuIsInProcess() ? FontManager::gpuBytes() : 0); });
    MemoryMonitor::registerReporter(Category::Project, [] { return Scratch::projectMemoryBytes() + (Scratch::sb3InRam ? Unzip::zipBuffer.capacity() : size_t(0)); });
#ifdef VITA
    OS::setTexturePoolUsage([]() -> size_t {
        size_t bytes = FontManager::gpuBytes();
        forEachImage([&](const Image &image) { bytes += image.gpuBytes(); });
        return bytes;
    });
#endif
    MemoryMonitor::registerSecondaryReporter(Category::Images, [] {
        size_t bytes = 0;
        forEachImage([&](const Image &image) { bytes += image.gpuBytes(); });
        return bytes;
    });
    MemoryMonitor::registerSecondaryReporter(Category::Fonts, [] { return FontManager::gpuBytes(); });
    MemoryMonitor::registerSecondaryReporter(Category::Audio, [] { return globalSoundDevice ? globalSoundDevice->secondaryMemoryBytes() : size_t(0); });
#ifdef SE_JIT
    MemoryMonitor::registerReporter(Category::Code, [] { return BytecodeJit::codeBytes(); });
    MemoryMonitor::registerReporter(Category::BytecodeData, [] { return BytecodeJit::analysisBytes(); });
#endif
}
} // namespace

bool Scratch::initializeRuntime() {
    if (!OS::init()) {
        return false;
    }
#ifndef __XBOX__
    // Logging is already cleared on boot in OS::init on the Xbox.
    Log::deleteLogFile();
#endif
    MemoryMonitor::logStats("startup");
    MemoryMonitor::initReserve();
    registerMemoryReporters();
    MemoryMonitor::registerReclaimer("project archive", [](MemoryMonitor::ReclaimLevel level) {
        if (level == MemoryMonitor::ReclaimLevel::Hard) Scratch::releaseProjectArchive();
    });
    MemoryMonitor::registerReclaimer("costume images", [](MemoryMonitor::ReclaimLevel level) { Scratch::reclaimMemory(level == MemoryMonitor::ReclaimLevel::Hard); });
    MemoryMonitor::registerReclaimer("pen layer copy", [](MemoryMonitor::ReclaimLevel) {
        if (globalRenderer) globalRenderer->releasePenColor();
    });
#ifdef ENABLE_AUDIO
    MemoryMonitor::registerReclaimer("sound file cache", [](MemoryMonitor::ReclaimLevel) { SoundStream::clearFileCache(); });
#endif
    TranslationManager::loadLanguage();
#ifndef LIBRETRO
    if (!Render::init()) {
        return false;
    }
#endif
#ifdef ENABLE_DECTALK
    TextToSpeechSafeInit();
#endif
    if (!SoundPlayer::init()) {
        Log::logCritical("Failed to initialize audio.", false);
        return false;
    }
    return true;
}

#ifdef SE_FRAME_STEPPED
bool Scratch::projectStepping = false;
static ScriptThread *steppedMonitorThread = nullptr;

static bool stepProjectOnce() {
    std::pair<bool, bool> code = Scratch::stepScratchProject(*steppedMonitorThread);
    if (code.first) return false;

    Scratch::projectStepping = false;
    delete steppedMonitorThread;
    steppedMonitorThread = nullptr;
    Scratch::cleanupScratchProject();
    return code.second;
}
#endif

bool Scratch::startScratchProject() {
#ifdef SE_FRAME_STEPPED
    if (projectStepping) return stepProjectOnce();
#endif

#ifdef ENABLE_MENU
    auto renderMenu = [&]() -> void {
        Render::beginFrame(1, 0, 0, 0);
        Input::getInput();
        MenuManager::render();
        Render::endFrame();
    };

    auto popup = [&](PopupType type, const std::string &text) -> PopupMenu * {
        MenuManager::unloadMenu(MenuId::PopupMenu);
        MenuManager::loadedMenus[MenuId::PopupMenu] = std::make_unique<PopupMenu>(type, text);
        MenuManager::changeMenu(MenuId::PopupMenu);
        return reinterpret_cast<PopupMenu *>(MenuManager::loadedMenus[MenuId::PopupMenu].get());
    };

    if (hasNativeExtensions) {
        PopupMenu *popupMenu = popup(PopupType::AcceptOrCancel, TranslationManager::getProjectTranslation("ui.popup.extensions"));

        while (Render::appShouldRun() && popupMenu->accepted == -1) {
            renderMenu();
        }
        MenuManager::toUnload = MenuId::PopupMenu;
        if (popupMenu->accepted < 1) {
            cleanupScratchProject();
            return false;
        }
        MenuManager::changeMenu(MenuId::Ingame);
        UI::Theme::loadIngameFonts();
    }

    if (bytecodeCacheTooNew) {
        PopupMenu *popupMenu = popup(PopupType::Acknowledgement, TranslationManager::getTranslation("ui.popup.bytecodeCacheTooNew"));
        while (Render::appShouldRun() && popupMenu->accepted == -1) {
            renderMenu();
        }
        MenuManager::toUnload = MenuId::PopupMenu;
        cleanupScratchProject();
        return false;
    }

#endif

#ifdef SE_FRAME_STEPPED
#ifdef ENABLE_JS_EXTENSIONS
    jsext::emit("PROJECT_LOADED");
#endif
    initializeScratchProject();
    Discord::setPlaying(Unzip::filePath);
    steppedMonitorThread = new ScriptThread;
    projectStepping = true;
    return stepProjectOnce();
#else
#ifdef ENABLE_JS_EXTENSIONS
    jsext::emit("PROJECT_LOADED");
#endif
    std::pair<bool, bool> code;
    initializeScratchProject();
    Discord::setPlaying(Unzip::filePath);
    ScriptThread monitorDisplayThread;
    while (true) {
        code = stepScratchProject(monitorDisplayThread);
        if (!code.first) {
            cleanupScratchProject();
            return code.second;
        }
    }

    cleanupScratchProject();
    return false;
#endif
}

void Scratch::setTextureQuality(const std::string &name) {
    qualityLowered = false;
    smartQuality = name == "Smart";
    if (smartQuality) {
        // Halving bitmaps also changes the project's geometry, so unlike the pixel format it can't vary by image.
        textureQuality = 2;
        bitmapHalfQuality = std::string_view(defaultTextureQuality) == "Low" && !OS::isEnhancedPlatform();
        return;
    }
    textureQuality = name == "Low" ? 0 : name == "Medium" ? 1
                                                          : 2;
    bitmapHalfQuality = textureQuality == 0;
}

void Scratch::cleanupScratchProject() {
    MemoryMonitor::logStats("cleanup:start");

    Replay::end();
    Render::setWindowTitle("Scratch Everywhere!");
#ifdef SE_JIT
    BytecodeJit::shutdownBackground();
#endif
    BytecodeExecutor::stopAllThreads();
    BlockExecutor::resetBroadcastReceivers();
    MemoryMonitor::logStats("cleanup:after_bytecode_jit");

#ifdef ENABLE_CUSTOM_EXTENSIONS
    extensions::cleanup();
#endif
#ifdef ENABLE_JS_EXTENSIONS
    jsext::cleanup();
#endif

    Input::draggingSprite = nullptr;

    if (Render::getSpeechManager())
        Render::destroySpeechManager();

    Scratch::cleanupSprites();
    costumeImages.clear();
    costumeImagesGeneration++;
    failedCostumeImages.clear();
    costumeRetries.clear();
    MemoryMonitor::logStats("cleanup:after_sprites_images");

    Mixer::cleanupAudio();
    Render::monitors.clear();
    MemoryMonitor::logStats("cleanup:after_audio_monitors");

    TextObject::cleanupText();
    Render::penClear();
    Render::cleanupPen();

#ifdef ENABLE_CLOUDVARS
    Parser::cleanupCloud();
#endif

    // Clean up ZIP archive and loader unconditionally
    Unzip::zipArchive.reset();
    Unzip::zipBuffer.clear();
    Unzip::zipBuffer.shrink_to_fit();
    Unzip::loader.reset();

    DownloadManager::deinit();
    MemoryMonitor::logStats("cleanup:after_archive_download");

    // Reset Runtime

    for (auto thread : BlockExecutor::threads) {
        thread->clear();
        Pools::threads.push_back(thread);
    }
    BlockExecutor::threads.clear();

    std::unordered_set<BlockState *> deletedStates;
    std::unordered_set<ScriptThread *> deletedThreads;

    while (!Pools::states.empty() || !Pools::threads.empty()) {

        if (!Pools::states.empty()) {
            BlockState *state = Pools::states.back();
            Pools::states.pop_back();
            if (deletedStates.insert(state).second) {
                state->clear();
                if (state->myBlockThread != nullptr) delete state->myBlockThread;
                delete state;
            }
        }

        if (!Pools::threads.empty()) {
            ScriptThread *thread = Pools::threads.back();
            Pools::threads.pop_back();
            if (deletedThreads.insert(thread).second) {
                thread->clear();
                delete thread;
            }
        }
    }

    Pools::states.clear();
    Pools::states.shrink_to_fit();
    Pools::threads.clear();
    Pools::threads.shrink_to_fit();

    for (Block *block : blocks) {
        delete block;
    }
    blocks.clear();
    blocks.shrink_to_fit();
    sprites.shrink_to_fit();
    stageSprite = nullptr;
    unresolvedVariableNames.clear();
    answer.clear();
    customUsername.clear();
    projectWidth = 480;
    projectHeight = 360;
    cloneCount = 0;
    maxClones = 300;
    FPS = 30;
    counter = 0;
    hasNativeExtensions = false;
    turbo = false;
    interpolation = false;
    hqpen = false;
    fencing = true;
    miscellaneousLimits = true;
    shouldStop = false;
    forceRedraw = false;
    imageCache = false;
    useCustomUsername = false;
#if defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE) || defined(__XBOX__)
    sb3InRam = false;
#else
    sb3InRam = true;
#endif
    warpTimer = true;
    bytecodeCacheTooNew = false;
    projectType = ProjectType::UNEMBEDDED;
    setTextureQuality("High");
    Render::renderMode = Render::TOP_SCREEN_ONLY;
    Unzip::UnpackedInSD = false;
    if (!Scratch::nextProject) Unzip::filePath.clear();
    TouchControls::cleanup();

#if defined(__XBOX__) && defined(RENDERER_XBOX)
    if (auto *r = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer())) {
        r->reclaimRetiredTextures();
    }
#endif
#if defined(__XBOX__)
    malloc_trim(0);
#endif
    Log::log("[leak check] sprites=" + std::to_string(Scratch::sprites.size()) +
             " costumeImages=" + std::to_string(Scratch::costumeImages.size()) +
             " blocks=" + std::to_string(Scratch::blocks.size()) +
             " bytecodeThreads=" + std::to_string(BytecodeExecutor::threads.size()) +
             " legacyThreads=" + std::to_string(BlockExecutor::threads.size()) +
             " monitors=" + std::to_string(Render::monitors.size()));
    MemoryMonitor::logStats("cleanup:end");
#ifdef SE_JIT
    Log::log("[leak check] jitCode=" + std::to_string(BytecodeJit::codeBytes()) +
         " jitAnalysis=" + std::to_string(BytecodeJit::analysisBytes()));
#endif
#if defined(__XBOX__) && defined(RENDERER_XBOX)
    const auto fx = Image_Xbox::getEffectCacheStats();
    Log::log("[leak check] fxBytes=" + std::to_string(fx.bytes) +
            " fxEntries=" + std::to_string(fx.entries));
#endif
    Log::log("Cleaned up Scratch project.");
}

std::vector<std::string> Scratch::getUsedControls() {
    std::vector<std::string> controls;

    auto addControl = [&controls](const std::string &control) {
        if (control.empty()) return;
        if (std::find(controls.begin(), controls.end(), control) == controls.end()) {
            controls.push_back(control);
        }
    };

    for (Block *block : blocks) {
        if (block == nullptr) continue;

        std::string buttonCheck;
        if (block->opcode == "sensing_keypressed") {
            const ParsedInput *input = Scratch::getInput(block, "KEY_OPTION");
            if (input != nullptr && input->inputType == ParsedInput::VALUE) {
                buttonCheck = input->value.get<std::string>();
            }
        } else if (block->opcode == "event_whenkeypressed") {
            buttonCheck = Scratch::getFieldValue(*block, "KEY_OPTION");
        } else if (block->opcode == "makeymakey_whenMakeyKeyPressed") {
            const ParsedInput *input = Scratch::getInput(block, "KEY");
            if (input != nullptr && input->inputType == ParsedInput::VALUE) {
                buttonCheck = input->value.get<std::string>();
            }
        } else if (block->opcode == "makeymakey_whenCodePressed") {
            const ParsedInput *input = Scratch::getInput(block, "SEQUENCE");
            if (input == nullptr || input->inputType != ParsedInput::VALUE) continue;

            const std::string inputSequence = input->value.get<std::string>();
            size_t start = 0;
            size_t end = 0;
            while ((end = inputSequence.find(' ', start)) != std::string::npos) {
                addControl(inputSequence.substr(start, end - start));
                start = end + 1;
            }
            addControl(inputSequence.substr(start));
            continue;
        } else {
            continue;
        }

        addControl(buttonCheck);
    }

    return controls;
}
