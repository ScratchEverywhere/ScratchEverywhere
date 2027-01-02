#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#include "audiostack.hpp"
#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "interpolation.hpp"
#include "memoryWarning.hpp"
#include "menuManager.hpp"
#include "parser/parser.hpp"
#include "replay.hpp"
#include "runtime.hpp"
#include "translation.hpp"
#include "unzip.hpp"
#include "xbox_variable_watch.hpp"
#include <algorithm>
#include <cstdio>
#include <input.hpp>
#include <iostream>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <optional>
#include <os.hpp>
#include <overlay.hpp>
#include <renderer.hpp>
#include <speech_manager.hpp>
#ifdef __PLAYDATE__
#include <playdate.hpp>
#endif
#include <touch_controls.hpp>
#include <utility>

#include <ingameMenu.hpp>
#ifdef ENABLE_MENU
#include <pauseMenu.hpp>
#endif
#ifdef __XBOX360__
#include <platforms/xbox360/frame_times.hpp>
#include <windowing/xbox360/window_xbox360.hpp>
#endif

#ifdef ENABLE_INSPECTOR
#include <inspector.hpp>
#endif

#ifdef ENABLE_CUSTOM_EXTENSIONS
#include <extensions/interface.hpp>
#include <extensions/meta.hpp>
#endif

void Scratch::initializeScratchProject() {
    if (!Replay::begin()) shouldStop = true;
    const std::string projectName = Unzip::getProjectName();
    Render::setWindowTitle(projectName.empty() ? "Scratch Everywhere!" : projectName);

    Parser::loadUsernameFromSettings();
#ifdef ENABLE_CLOUDVARS
    if (cloudProject) Parser::initCloud();
#endif
    Scratch::nextProject = false;
#ifdef __XBOX360__
    WindowXbox360::clearPauseRequest();
#endif

#ifdef ENABLE_CACHING
    for (auto &sprite : sprites) {
        BlockExecutor::linkPointers(sprite);
    }
#endif

    Scratch::tempo = 60;
    Interpolation::reset();
    Input::clearLatched();

    if (Render::currentRenderer == Renderers::Citro2D) {
        // Render first before running any blocks, otherwise 3DS rendering may get weird
        Render::renderSprites();
    }

    Render::setRenderScale();

    TouchControls::init();

    Overlay::load();

    BlockExecutor::tickFrameClock();
    if (!Replay::replaying()) Scratch::greenFlagClicked();
}

std::pair<bool, bool> Scratch::stepScratchProject(ScriptThread &monitorDisplayThread) {
    if (!Render::appShouldRun()) {
        OS::toExit = true;
        return std::make_pair(false, false);
    }
#ifdef ENABLE_MENU
    const bool browserProject = projectType == ProjectType::UNEMBEDDED || (projectType == ProjectType::UNZIPPED && Unzip::UnpackedInSD);
    if (MenuManager::currentMenu == MenuId::PauseMenu) {
        PauseMenu *pauseMenu = reinterpret_cast<PauseMenu *>(MenuManager::loadedMenus[MenuId::PauseMenu].get());
        Input::getInput();
        Render::renderSprites();
        if (Input::keyHeldDuration["escape"] == 1) pauseMenu->shouldUnpause = true;
        if (pauseMenu->shouldUnpause) {
            MenuManager::changeMenu(MenuId::Ingame);
            MenuManager::toUnload = MenuId::PauseMenu;
            UI::Theme::loadIngameFonts();
#ifdef __XBOX360__
            WindowXbox360::clearPauseRequest();
#endif
        }
        return std::make_pair(Render::appShouldRun(), false);
    }
#ifdef __XBOX360__
    if (WindowXbox360::consumePauseRequest() && browserProject) {
        MenuManager::changeMenu(MenuId::PauseMenu);
        UI::Theme::loadMenuFonts();
        return std::make_pair(true, false);
    }
#endif
#endif
    if (Replay::replaying()) return Replay::stepFrame(monitorDisplayThread);

    bool forcedStep = false;
#ifdef ENABLE_INSPECTOR
    if (Inspector::paused) {
        Inspector::processCommands();
        if (Inspector::stepsRemaining <= 0) {
            return std::make_pair(true, false);
        }
        Inspector::stepsRemaining--;
        forcedStep = true;
    }
#endif

    Interpolation::refresh();
    const bool interpolating = Interpolation::enabled();
    const bool checkFPS = forcedStep || (interpolating ? Interpolation::stepDue() : Render::checkFramerate());
    if (Scratch::turbo) forceRedraw = false;

    if (!checkFPS) Input::sample();

    if (interpolating && !checkFPS) {
        if (Interpolation::extraFrameDue()) {
#ifdef ENABLE_CUSTOM_EXTENSIONS
            extensions::runUpdateFunctions(extensions::PRE_RENDER);
#endif
            Interpolation::apply();
            Render::renderSprites();
            Interpolation::restore();
#ifdef ENABLE_CUSTOM_EXTENSIONS
            extensions::runUpdateFunctions(extensions::POST_RENDER);
#endif
        }
        return std::make_pair(true, false);
    }

    if ((!forceRedraw && !BytecodeExecutor::passIdle) || checkFPS) {
        forceRedraw = false;

#ifdef ENABLE_CLOUDVARS
        Parser::updateCloud();
#endif

        Overlay::beginFrame(checkFPS);
        if (interpolating && checkFPS) Interpolation::beginStep();

#ifdef ENABLE_CUSTOM_EXTENSIONS
        extensions::runUpdateFunctions(extensions::PRE_UPDATE);
#endif
#ifdef ENABLE_JS_EXTENSIONS
        jsext::update();
#endif

        if (checkFPS) {
            Input::getInput();
            BlockExecutor::startFrame();
            BlockExecutor::executeEdgeHats();
            BlockExecutor::tickFrameClock();
        }
        Replay::recordFrameInputs(checkFPS);
        static const bool diagStall = std::getenv("SE_DIAG_STALL") != nullptr;
        Timer diagTimer(false);
        if (diagStall) diagTimer.start();
#ifdef __XBOX360__
        std::optional<Xbox360FrameTimeScope> scriptTime(xbox360FrameTimes.scriptsUs);
#endif
        Timer work(false);
        const bool morePasses = checkFPS && !forcedStep && Scratch::FPS > 0;
        const double workMs = morePasses ? 0.75 * 1000.0 / Scratch::FPS : 0.0;
        if (morePasses) {
            work.start();
            BytecodeExecutor::fastPassTimer = &work;
            BytecodeExecutor::fastPassWorkMs = workMs;
        }
        BlockExecutor::runThreads();
        BytecodeExecutor::runThreads();
        Replay::recordPass();
        int passes = 1;
        if (morePasses) {
            while ((!forceRedraw || Scratch::turbo) && !shouldStop && !BytecodeExecutor::passIdle && work.getTimeMsDouble() < workMs && (!BytecodeExecutor::threads.empty() || !BlockExecutor::threads.empty())) {
                forceRedraw = false;
                BlockExecutor::runThreads();
                BytecodeExecutor::runThreads();
                Replay::recordPass();
                passes++;
            }
        }
#ifdef __XBOX360__
        scriptTime.reset();
#endif
        Overlay::setPasses(passes);
        BytecodeExecutor::fastPassTimer = nullptr;
        Replay::recordFrameEnd();
        if (diagStall) {
            static double average = 0, atOnset = 0;
            static int lightStreak = 0, cooldown = 0;
            const double ms = diagTimer.getTimeMsDouble();
            if (cooldown > 0) cooldown--;
            if (ms < 1.5) {
                if (lightStreak == 0) atOnset = average;
                lightStreak++;
                if (lightStreak == 20 && atOnset > 4.0 && cooldown == 0) {
                    std::fprintf(stderr, "[diag] script time collapsed from ~%.1f ms to %.2f ms per frame for 20 frames\n", atOnset, ms);
                    BytecodeExecutor::dumpThreads();
                    cooldown = 600;
                }
            } else {
                lightStreak = 0;
            }
            average = average * 0.9 + ms * 0.1;
        }
        // Bytecode scripts can mark clones for deletion after BlockExecutor's own
        // cleanup pass. Reconcile the sprite list again before rendering so a stale
        // frame of clones is not drawn behind the freshly generated ones.
        BlockExecutor::cleanupSprites();
#ifdef ENABLE_JS_EXTENSIONS
        jsext::emit("AFTER_EXECUTE");
#endif
        XboxVariableWatch::sample();
        // Auto-clean sounds are retired by the audio worker and destroyed here, off the
        // real-time thread, so decoder/buffer frees never stall audio mixing.
        Mixer::drainRetiredStreams();

#ifdef ENABLE_INSPECTOR
        if (forcedStep && Inspector::stepsRemaining <= 0) std::cout << "STEP_DONE\n";
#endif

#ifdef ENABLE_CUSTOM_EXTENSIONS
        extensions::runUpdateFunctions(extensions::POST_UPDATE);
#endif

#ifdef ENABLE_INSPECTOR
        Inspector::processCommands();
#endif

        Overlay::endScripts();
        if (checkFPS) Overlay::beginRender();

        BlockExecutor::updateMonitors(&monitorDisplayThread);
        SpeechManager *speechManager = Render::getSpeechManager();
        if (speechManager) {
            speechManager->update();
        }
        if (checkFPS) {
            if (interpolating) Interpolation::endStep();
#ifdef ENABLE_CUSTOM_EXTENSIONS
            extensions::runUpdateFunctions(extensions::PRE_RENDER);
#endif

            Interpolation::apply();
            Render::renderSprites();
            Interpolation::restore();
#ifdef ENABLE_MENU
            {
                static bool wasLive = false;
                const bool live = MenuManager::currentMenu != MenuId::Ingame || IngameMenu::hasLiveContent();
                if (live || wasLive) MenuManager::builder.dirty = true;
                wasLive = live;
            }
#endif
            Scratch::flushCostumeImages();
            MemoryMonitor::update();
            if (MemoryMonitor::takePendingWarning() && MemoryWarning::show()) shouldStop = true;

#ifdef ENABLE_CUSTOM_EXTENSIONS
            extensions::runUpdateFunctions(extensions::POST_RENDER);
#endif
        }
#ifdef ENABLE_MENU

#ifdef __XBOX360__
        bool pauseRequested = false;
#else
        static Timer pauseHoldTimer(false);
        static bool holdingPauseStart = false;
        bool pauseRequested = false;
        const bool startHeld = browserProject && Input::keyHeldDuration["1"] > 0;
        if (browserProject && startHeld) {
            if (!holdingPauseStart) {
                pauseHoldTimer.start();
                holdingPauseStart = true;
            }
            pauseRequested = pauseHoldTimer.hasElapsed(3000);
        } else {
            holdingPauseStart = false;
        }
        if (pauseRequested) holdingPauseStart = false;
#endif
        pauseRequested = pauseRequested || (browserProject && Input::keyHeldDuration["escape"] == 1);
        pauseRequested = pauseRequested || TouchControls::consumePauseRequest();
#ifdef __PLAYDATE__
        pauseRequested = pauseRequested || Playdate::consumePauseRequest();
#elif defined(WII)
        if (Input::getControllerType() == ControllerType::Wiimote || Input::getControllerType() == ControllerType::WiimoteNunchuk)
            pauseRequested = pauseRequested || Input::keyHeldDuration["l"] > 0;

#elif defined(__ANDROID__)
        pauseRequested = pauseRequested || Input::keyHeldDuration["back"] > 0;
#endif
        if (pauseRequested) {
            MenuManager::changeMenu(MenuId::PauseMenu);
            UI::Theme::loadMenuFonts();
            return std::make_pair(true, false);
        }

#endif

        if (shouldStop) {
            if (!Scratch::nextProject && projectType != ProjectType::UNEMBEDDED && !(projectType == ProjectType::UNZIPPED && Unzip::UnpackedInSD)) {
                OS::toExit = true;
                cleanupScratchProject();
                return std::make_pair(false, false);
            }
            cleanupScratchProject();
            shouldStop = false;
            return std::make_pair(false, true);
        }
        if (checkFPS) Overlay::endRender();
    }

    return std::make_pair(true, false);
}

void Scratch::greenFlagClicked() {
    stopClicked();
    XboxVariableWatch::reset();
    answer.clear();
    BlockExecutor::resetTimer();
    BlockExecutor::resetEdgeHats();
#ifdef ENABLE_JS_EXTENSIONS
    jsext::emit("PROJECT_START");
#endif
    BlockExecutor::runAllBlocksByOpcode("event_whenflagclicked");
}

static void resetStoppedSprite(Sprite *sprite) {
    sprite->ghostEffect = 0.0f;
    sprite->brightnessEffect = 0.0f;
    sprite->colorEffect = 0.0f;
    sprite->fisheyeEffect = 0.0f;
    sprite->whirlEffect = 0.0f;
    sprite->pixelateEffect = 0.0f;
    sprite->mosaicEffect = 0.0f;
    for (const Sound &sound : sprite->sounds)
        Mixer::stopSound(sound.fullName);
}

void Scratch::stopAll() {
#ifdef ENABLE_JS_EXTENSIONS
    jsext::emit("PROJECT_STOP_ALL");
#endif
    SpeechManager *speechManager = Render::getSpeechManager();
    for (Sprite *sprite : std::vector<Sprite *>(sprites)) {
        if (speechManager) speechManager->clearSpeech(sprite);
        if (sprite->isClone) deleteClone(sprite);
        else resetStoppedSprite(sprite);
    }
    forceRedraw = true;
    BlockExecutor::stopRunningThreads();
}

void Scratch::stopClicked() {
#ifdef ENABLE_JS_EXTENSIONS
    jsext::emit("PROJECT_STOP_ALL");
#endif
    Scratch::cloneCount = 0;

    std::vector<Sprite *> toDelete;
    for (auto thread : BlockExecutor::threads) {
        thread->clear();
        Pools::threads.push_back(thread);
    }
    BlockExecutor::threads.clear();
    BytecodeExecutor::stopAllThreads();
    BlockExecutor::stoppedUpTo = 0;
    for (Sprite *currentSprite : sprites) {
        if (Render::getSpeechManager()) {
            Render::getSpeechManager()->clearSpeech(currentSprite);
        }
        if (currentSprite->isClone) {
            toDelete.push_back(currentSprite);
            continue;
        }
        resetStoppedSprite(currentSprite);
    }
    for (auto *spr : toDelete) {
        Scratch::sprites.erase(std::remove(Scratch::sprites.begin(), Scratch::sprites.end(), spr),
                               Scratch::sprites.end());
        for (ScriptThread *thread : BlockExecutor::threads) {
            if (thread->sprite == spr) {
                thread->finished = true;
            }
        }
        delete spr;
    }

    // ToDo: This fixes a crash that can occur when the maximum number of layers is higher than the number of sprites
    //  (due to cloning and layer shifting, or when re-executing "when flag clicked" blocks).
    //  However, this could potentially break projects logically if the content isn't currently sorted correctly.
    //  I'm too lazy to test that right now.
    for (unsigned int i = 0; i < Scratch::sprites.size(); i++) {
        Scratch::sprites[i]->layer = (Scratch::sprites.size() - 1) - i;
    }
    BlockExecutor::sortSprites = false;
}
