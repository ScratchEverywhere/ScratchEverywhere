#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#include "audiostack.hpp"
#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "memoryWarning.hpp"
#include "menuManager.hpp"
#include "parser/parser.hpp"
#include <memory_monitor.hpp>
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
#include <os.hpp>
#include <renderer.hpp>
#include <speech_manager.hpp>
#include <touch_controls.hpp>
#include <utility>

#ifdef ENABLE_MENU
#include <pauseMenu.hpp>
#endif
#ifdef __XBOX360__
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

    if (Render::currentRenderer == Renderers::Citro2D) {
        // Render first before running any blocks, otherwise 3DS rendering may get weird
        Render::renderSprites();
    }

    Render::setRenderScale();

    TouchControls::init();

    if (!Replay::replaying()) Scratch::greenFlagClicked();

    if (debugVars) fpsTimer.start();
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

    const bool checkFPS = forcedStep || Render::checkFramerate();
    if (Scratch::turbo) forceRedraw = false;

    if (!forceRedraw || checkFPS) {
        forceRedraw = false;

#ifdef ENABLE_CLOUDVARS
        Parser::updateCloud();
#endif

        float currentFPS;
        if (debugVars) {
            double frameTimeMs = fpsTimer.getTimeMsDouble();
            fpsTimer.start();
            currentFPS = (frameTimeMs > 0) ? (1000.0f / frameTimeMs) : 0;
        }

        Timer scriptTimer(false);
        if (debugVars) scriptTimer.start();

#ifdef __XBOX__
        // Bypasses the NXDK's broken std::to_string(double) implementation
        auto formatMs = [](double timeMs) -> std::string {
            int ms = static_cast<int>(timeMs);
            int us = static_cast<int>((timeMs - ms) * 1000.0);
            std::string usStr = std::to_string(std::abs(us));
            if (usStr.length() == 1) usStr = "00" + usStr;
            else if (usStr.length() == 2) usStr = "0" + usStr;
            return std::to_string(ms) + "." + usStr + " ms";
        };
#endif

#ifdef ENABLE_CUSTOM_EXTENSIONS
        extensions::runUpdateFunctions(extensions::PRE_UPDATE);
#endif
#ifdef ENABLE_JS_EXTENSIONS
        jsext::update();
#endif

        if (checkFPS) {
            Input::getInput();
            BlockExecutor::executeWhenGreaterThanHats();
        }
        Replay::recordFrameInputs(checkFPS);
        static const bool diagStall = std::getenv("SE_DIAG_STALL") != nullptr;
        Timer diagTimer(false);
        if (diagStall) diagTimer.start();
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
        if (morePasses) {
            while ((!forceRedraw || Scratch::turbo) && !shouldStop && work.getTimeMsDouble() < workMs && (!BytecodeExecutor::threads.empty() || !BlockExecutor::threads.empty())) {
                forceRedraw = false;
                BlockExecutor::runThreads();
                BytecodeExecutor::runThreads();
                Replay::recordPass();
            }
        }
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

#ifdef __XBOX__
        if (debugVars) stageSprite->variables["SE!__ScriptTime"].value = Value(formatMs(scriptTimer.getTimeMsDouble()));
#else
        if (debugVars) stageSprite->variables["SE!__ScriptTime"].value = Value(std::to_string(scriptTimer.getTimeMsDouble()) + " ms");
#endif

        Timer renderTimer(false);
        if (debugVars) renderTimer.start();

        BlockExecutor::updateMonitors(&monitorDisplayThread);
        SpeechManager *speechManager = Render::getSpeechManager();
        if (speechManager) {
            speechManager->update();
        }
        if (checkFPS) {
#ifdef ENABLE_CUSTOM_EXTENSIONS
            extensions::runUpdateFunctions(extensions::PRE_RENDER);
#endif

            Render::renderSprites();
            MenuManager::builder.dirty = true; // TODO: way of not having to do this every frame
            Scratch::flushCostumeImages();
            MemoryMonitor::update();
            if (MemoryMonitor::takePendingWarning() && MemoryWarning::show()) shouldStop = true;

            if (debugVars) stageSprite->variables["SE!__FPS"].value = Value(std::to_string(std::clamp(static_cast<int>(currentFPS), 0, FPS)));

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
        if (pauseRequested) {
            MenuManager::changeMenu(MenuId::PauseMenu);
            UI::Theme::loadMenuFonts();
            return std::make_pair(true, false);
        }

#endif

        if (shouldStop) {
            if (projectType != ProjectType::UNEMBEDDED && !(projectType == ProjectType::UNZIPPED && Unzip::UnpackedInSD)) {
                OS::toExit = true;
                cleanupScratchProject();
                return std::make_pair(false, false);
            }
            cleanupScratchProject();
            shouldStop = false;
            return std::make_pair(false, true);
        }
#ifdef __XBOX__
        if (debugVars) stageSprite->variables["SE!__RenderTime"].value = Value(formatMs(renderTimer.getTimeMsDouble()));
#else
        if (debugVars) stageSprite->variables["SE!__RenderTime"].value = Value(std::to_string(renderTimer.getTimeMsDouble()) + " ms");
#endif
    }

    return std::make_pair(true, false);
}

void Scratch::greenFlagClicked() {
    stopClicked();
    XboxVariableWatch::reset();
    BlockExecutor::stopClicked = false;
    answer.clear();
    BlockExecutor::timer.start();
    BlockExecutor::resetWhenGreaterThanHats();
#ifdef ENABLE_JS_EXTENSIONS
    jsext::emit("PROJECT_START");
#endif
    BlockExecutor::runAllBlocksByOpcode("event_whenflagclicked");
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
    for (Sprite *currentSprite : sprites) {
        if (Render::getSpeechManager()) {
            Render::getSpeechManager()->clearSpeech(currentSprite);
        }
        if (currentSprite->isClone) {
            toDelete.push_back(currentSprite);
            continue;
        }
        currentSprite->ghostEffect = 0.0f;
        currentSprite->brightnessEffect = 0.0f;
        currentSprite->colorEffect = 0.0f;
        currentSprite->fisheyeEffect = 0.0f;
        currentSprite->whirlEffect = 0.0f;
        currentSprite->pixelateEffect = 0.0f;
        currentSprite->mosaicEffect = 0.0f;
        for (Sound sound : currentSprite->sounds)
            Mixer::stopSound(sound.fullName);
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

void Scratch::createDebugMonitor(const std::string &name, int x, int y) {
    Variable newVariable;
    newVariable.id = name;
    newVariable.name = name;
    newVariable.value = Value(0);

    stageSprite->variables[newVariable.id] = newVariable;

    Monitor newMonitor;
    newMonitor.displayName = newVariable.name;
    newMonitor.id = newVariable.id;
    newMonitor.opcode = "data_variable";
    newMonitor.parameters["VARIABLE"] = newVariable.name;
    newMonitor.visible = true;
    newMonitor.x = x;
    newMonitor.y = y;
    newMonitor.spriteName = "";
    newMonitor.mode = "67"; // i dont think this matters

    Render::monitors[newMonitor.id] = newMonitor;
}

void Scratch::toggleDebugVars(const bool enabled) {
    if (enabled) {
        createDebugMonitor("SE!__FPS", 0, 0);
        createDebugMonitor("SE!__ScriptTime", 0, 30);
        createDebugMonitor("SE!__RenderTime", 0, 60);
        debugVars = true;
    } else if (!enabled && debugVars) {
        stageSprite->variablesByNameFor = static_cast<size_t>(-1);
        stageSprite->variables.erase("SE!__FPS");
        stageSprite->variables.erase("SE!__ScriptTime");
        stageSprite->variables.erase("SE!__RenderTime");
        Render::monitors.erase("SE!__FPS");
        Render::monitors.erase("SE!__ScriptTime");
        Render::monitors.erase("SE!__RenderTime");
        debugVars = false;
    }
}
