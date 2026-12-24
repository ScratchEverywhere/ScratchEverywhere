#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "collision.hpp"
#include <algorithm>
#include <audio.hpp>
#include <input.hpp>
#include <renderer.hpp>
#include <replay.hpp>
#ifdef ENABLE_MENU
#include <menuManager.hpp>
#endif
#include <runtime.hpp>
#include <string>
#include <touch_controls.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ToDo: That could be optimized, but it works for now and i want to move on to other stuff
namespace {
struct HatPresence {
    bool known = false;
    bool keyPressed = false, makeyKeyPressed = false, makeyCodePressed = false, edge = false;
} hatPresence;

void scanHatPresence() {
    hatPresence = {};
    hatPresence.known = true;
    for (Sprite *sprite : Scratch::sprites) {
        hatPresence.keyPressed = hatPresence.keyPressed || !sprite->hatsFor("event_whenkeypressed").empty();
        hatPresence.makeyKeyPressed = hatPresence.makeyKeyPressed || !sprite->hatsFor("makeymakey_whenMakeyKeyPressed").empty();
        hatPresence.makeyCodePressed = hatPresence.makeyCodePressed || !sprite->hatsFor("makeymakey_whenCodePressed").empty();
        hatPresence.edge = hatPresence.edge || !sprite->hatsFor("event_whengreaterthan").empty() || !sprite->hatsFor("event_whentouchingobject").empty();
    }
}
} // namespace

void BlockExecutor::executeKeyHats() {
    if (Replay::suppressingRealInput()) return;
    TouchControls::update();
    Input::applyShiftedKeys();
    if (Input::sampling) {
        Input::latchKeys();
        return;
    }
    Input::applyLatchedKeys();

    for (const auto &key : Input::keyHeldDuration) {
        if (std::find(Input::inputKeys.begin(), Input::inputKeys.end(), key.first) == Input::inputKeys.end()) {
            Input::keyHeldDuration[key.first] = 0;
        } else {
            Input::keyHeldDuration[key.first]++;
        }
    }

    for (const auto &key : Input::inputKeys) {
        if (Input::keyHeldDuration.find(key) == Input::keyHeldDuration.end()) Input::keyHeldDuration[key] = 1;
    }

#ifdef ENABLE_MENU
    // Consume menu input until release, including keys held while resuming.
    static std::unordered_set<std::string> menuKeys;
    for (auto it = menuKeys.begin(); it != menuKeys.end();) {
        if (std::find(Input::inputKeys.begin(), Input::inputKeys.end(), *it) == Input::inputKeys.end()) {
            it = menuKeys.erase(it);
        } else {
            ++it;
        }
    }
    if (MenuManager::currentMenu == MenuId::PauseMenu) {
        menuKeys.insert(Input::inputKeys.begin(), Input::inputKeys.end());
        Input::inputBuffer.clear();
        Input::codePressedBlockOpcodes.clear();
    }
    // The UI reads the same held counters; suppress project dispatch only.
    if (MenuManager::currentMenu == MenuId::PauseMenu || !menuKeys.empty()) return;
#endif

    for (const auto &key : Input::inputKeys) {
        if (key == "any" || Input::keyHeldDuration[key] != 1) continue;

        Input::codePressedBlockOpcodes.clear();
        std::string addKey = (key.find(' ') == std::string::npos) ? key : key.substr(0, key.find(' '));
        std::transform(addKey.begin(), addKey.end(), addKey.begin(), ::tolower);
        Input::inputBuffer.push_back(addKey);
        if (Input::inputBuffer.size() == 101) Input::inputBuffer.erase(Input::inputBuffer.begin());
    }

    // storing here prevents heap allocations every frame
    static const std::string whenKeyPressed("event_whenkeypressed");
    static const std::string whenMakeyKeyPressed("makeymakey_whenMakeyKeyPressed");
    static const std::string whenCodePressed("makeymakey_whenCodePressed");
    if (!hatPresence.known) scanHatPresence();
    if (!hatPresence.keyPressed && !hatPresence.makeyKeyPressed && !hatPresence.makeyCodePressed) return;

    for (Sprite *currentSprite : Scratch::sprites) {
        if (!hatPresence.keyPressed && !hatPresence.makeyKeyPressed) break;
        const std::vector<Block *> &keyHats = currentSprite->hatsFor(whenKeyPressed);
        if (!keyHats.empty()) {
            for (Block *block : keyHats) {
                std::string key = Scratch::getFieldValue(*block, "KEY_OPTION");
                if (Input::keyHeldDuration.find(key) != Input::keyHeldDuration.end() && (Input::keyHeldDuration.find(key)->second == 1 || Input::keyHeldDuration.find(key)->second > 15 * (Scratch::FPS / 30.0f))) {
                    BlockExecutor::startThread(currentSprite, block, false);
                }
            }
        }
        BlockExecutor::runAllBlocksByOpcodeInSprite(whenMakeyKeyPressed, currentSprite);
    }
    BlockExecutor::runAllBlocksByOpcode(whenCodePressed);
}

namespace {
bool hatRunning(Sprite *sprite, Block *hat) {
    for (BytecodeThread *t : BytecodeExecutor::threads) {
        if (t->sprite == sprite && t->hatBlock == hat && !t->finished) return true;
    }
    for (ScriptThread *t : BlockExecutor::threads) {
        if (t->sprite == sprite && t->blockHat == hat && !t->finished) return true;
    }
    return false;
}
} // namespace

void BlockExecutor::resetEdgeHats() {
    for (Sprite *sprite : Scratch::sprites)
        sprite->edgeHatValues.clear();
    hatPresence.known = false;
}

void BlockExecutor::executeEdgeHats() {
    static ScriptThread conditionThread;
    static const std::string whenGreaterThan("event_whengreaterthan"); // storing this makes this skip an allocation every frame
    static const std::string whenTouching("event_whentouchingobject");
    if (!hatPresence.known) scanHatPresence();
    if (!hatPresence.edge) return;

    const auto update = [](Sprite *sprite, Block *block, bool nowTrue) {
        bool &wasTrue = sprite->edgeHatValues[block];
        const bool fire = nowTrue && !wasTrue;
        wasTrue = nowTrue;
        if (fire) BlockExecutor::startHat(sprite, block);
    };

    for (Sprite *currentSprite : Scratch::sprites) {
        for (Block *block : currentSprite->hatsFor(whenGreaterThan)) {
            if (hatRunning(currentSprite, block)) continue;

            std::string menu = Scratch::getFieldValue(*block, "WHENGREATERTHANMENU");
            std::transform(menu.begin(), menu.end(), menu.begin(), ::tolower);

            double current = 0;
            if (menu == "timer") current = BlockExecutor::timerSeconds();
            else if (menu == "loudness") current = SoundPlayer::getLoudness();
            else continue;

            double threshold = 0;
            Scratch::getInputValueAs(block, "VALUE", &conditionThread, currentSprite, threshold);
            Scratch::resetInput(block, "VALUE");

            update(currentSprite, block, current > threshold);
        }

        for (Block *block : currentSprite->hatsFor(whenTouching)) {
            if (hatRunning(currentSprite, block)) continue;

            std::string target;
            Scratch::getInputValueAs(block, "TOUCHINGOBJECTMENU", &conditionThread, currentSprite, target);
            Scratch::resetInput(block, "TOUCHINGOBJECTMENU");

            update(currentSprite, block, Scratch::isTouchingObject(currentSprite, target));
        }
    }
}

void BlockExecutor::doSpriteClicking() {
    if (Replay::suppressingRealInput()) return;
    if (Input::sampling) {
        Input::latchMouse();
        return;
    }
    Input::applyLatchedMouse();
    // Pointer edges are shared with menu input, even when project clicks stop.
    if (Input::mousePointer.isPressed) Input::mousePointer.heldFrames++;
    else Input::mousePointer.heldFrames = 0;
#ifdef ENABLE_MENU
    static bool menuPointerHeld = false;
    if (!Input::mousePointer.isPressed) menuPointerHeld = false;
    if (MenuManager::currentMenu == MenuId::PauseMenu) menuPointerHeld = Input::mousePointer.isPressed;
    if (MenuManager::currentMenu == MenuId::PauseMenu || menuPointerHeld) {
        Input::draggingSprite = nullptr;
        return;
    }
#endif
    if (Input::mousePointer.isPressed) {
        bool blockedByMonitor = false;
#if !defined(__NDS__) && !defined(__3DS__) && !defined(__OGC__) && !defined(__PSP__)
        if (Input::draggingSprite == nullptr) {
            std::array<int, 2> touchPos = Input::getTouchPosition();
            // blockedByMonitor = Render::isPointOverMonitor(touchPos[0], touchPos[1]);
        }
#endif

        if (!blockedByMonitor) {
            bool hasClicked = false;
            for (auto &sprite : Scratch::sprites) {
                if (!sprite->visible || sprite->ghostEffect == 100.0) continue;

                // click a sprite
                if (sprite->shouldDoSpriteClick) {
                    bool colliding;
                    if (Scratch::accurateCollision) colliding = collision::pointInSprite(sprite, Input::mousePointer.x, Input::mousePointer.y, true);
                    else colliding = collision::pointInSpriteFast(sprite, Input::mousePointer.x, Input::mousePointer.y);
                    if (Input::mousePointer.heldFrames < 2 && colliding) {

                        // run all "when this sprite clicked" blocks in the sprite
                        hasClicked = true;
                        BlockExecutor::runAllBlocksByOpcodeInSprite("event_whenthisspriteclicked", sprite);
                        if (sprite->isStage) BlockExecutor::runAllBlocksByOpcodeInSprite("event_whenstageclicked", sprite);
                    }
                }
                // start dragging a sprite
                if (Input::draggingSprite == nullptr && Input::mousePointer.heldFrames < 2 && sprite->draggable && Scratch::isColliding("mouse", sprite)) {
                    Input::draggingSprite = sprite;
                    dragPositionOffsetX = Input::mousePointer.x - sprite->xPosition;
                    dragPositionOffsetY = Input::mousePointer.y - sprite->yPosition;
                }
                if (hasClicked) break;
            }
        }
    }

    // move a dragging sprite
    if (Input::draggingSprite == nullptr) return;

    if (Input::mousePointer.heldFrames == 0) {
        Input::draggingSprite = nullptr;
        return;
    }
    Input::draggingSprite->xPosition = Input::mousePointer.x - dragPositionOffsetX;
    Input::draggingSprite->yPosition = Input::mousePointer.y - dragPositionOffsetY;
}
