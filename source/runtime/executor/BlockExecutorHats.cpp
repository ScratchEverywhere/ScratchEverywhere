#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "collision.hpp"
#include <algorithm>
#include <audio.hpp>
#include <input.hpp>
#include <math.hpp>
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

    const char *const scrollKey = Input::mouseScrollDelta > 0 ? "up arrow" : Input::mouseScrollDelta < 0 ? "down arrow"
                                                                                                         : nullptr;
    const auto keyFires = [scrollKey](const std::string &key) {
        if (scrollKey != nullptr && key == scrollKey) return true;
        if (Input::keyEvents == nullptr) return Input::keyPressedOrRepeated(key);
        return std::find(Input::keyEvents->begin(), Input::keyEvents->end(), key) != Input::keyEvents->end();
    };

    for (const bool anyKey : {false, true}) {
        if (!hatPresence.keyPressed || (scrollKey == nullptr && (Input::keyEvents != nullptr ? Input::keyEvents->empty() : Input::inputKeys.empty()))) break;
        for (Sprite *currentSprite : Scratch::sprites) {
            for (Block *block : currentSprite->hatsFor(whenKeyPressed)) {
                const std::string key = Math::toLowerCaseJs(Scratch::getFieldValue(*block, "KEY_OPTION"));
                if ((key == "any") == anyKey && keyFires(key)) BlockExecutor::startHat(currentSprite, block, false);
            }
        }
    }
    if (hatPresence.makeyKeyPressed) BlockExecutor::runAllBlocksByOpcode(whenMakeyKeyPressed);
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
    resetBroadcastReceivers();
}

static const std::string whenGreaterThan("event_whengreaterthan");
static const std::string whenTouching("event_whentouchingobject");

void BlockExecutor::executeEdgeHats() {
    if (!hatPresence.known) scanHatPresence();
    if (!hatPresence.edge) return;

    for (Sprite *currentSprite : Scratch::sprites) {
        for (const std::string *opcode : {&whenGreaterThan, &whenTouching}) {
            for (Block *block : currentSprite->hatsFor(*opcode)) {
                if (hatRunning(currentSprite, block)) continue;
                if (BytecodeThread *thread = BytecodeExecutor::startThread(currentSprite, block, false)) thread->checkEdge = true;
                else if (ScriptThread *thread = BlockExecutor::startThread(currentSprite, block, false)) thread->checkEdge = true;
            }
        }
    }
}

bool BlockExecutor::edgeHatFires(Sprite *sprite, Block *hat) {
    static ScriptThread conditionThread;
    bool nowTrue = false;
    Scratch::resetInput(hat);

    if (hat->opcode == whenGreaterThan) {
        std::string menu = Scratch::getFieldValue(*hat, "WHENGREATERTHANMENU");
        std::transform(menu.begin(), menu.end(), menu.begin(), ::tolower);

        double threshold = 0;
        Scratch::getInputValueAs(hat, "VALUE", &conditionThread, sprite, threshold);
        if (menu == "timer") nowTrue = BlockExecutor::timerSeconds() > threshold;
        else if (menu == "loudness") nowTrue = !Replay::replaying() && SoundPlayer::getLoudness() > threshold;
    } else {
        std::string target;
        Scratch::getInputValueAs(hat, "TOUCHINGOBJECTMENU", &conditionThread, sprite, target);
        nowTrue = Scratch::isTouchingObject(sprite, target);
    }

    bool &wasTrue = sprite->edgeHatValues[hat];
    const bool fires = nowTrue && !wasTrue;
    wasTrue = nowTrue;
    return fires;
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

        if (!blockedByMonitor && Input::mousePointer.heldFrames < 2) {
            for (auto &sprite : Scratch::sprites) {
                bool colliding = sprite->isStage;
                if (!colliding) {
                    if (!sprite->visible || sprite->ghostEffect >= 100.0) continue;
                    if (Scratch::accurateCollision) colliding = collision::pointInSprite(sprite, Input::mouseTouchX(), Input::mouseTouchY());
                    else colliding = collision::pointInSpriteFast(sprite, Input::mouseTouchX(), Input::mouseTouchY());
                }
                if (!colliding) continue;

                if (sprite->draggable && Input::draggingSprite == nullptr) {
                    Input::draggingSprite = sprite;
                    dragPositionOffsetX = Input::mousePointer.x - sprite->xPosition;
                    dragPositionOffsetY = Input::mousePointer.y - sprite->yPosition;
                }
                if (sprite->shouldDoSpriteClick) {
                    BlockExecutor::runAllBlocksByOpcodeInSprite("event_whenthisspriteclicked", sprite);
                    if (sprite->isStage) BlockExecutor::runAllBlocksByOpcodeInSprite("event_whenstageclicked", sprite);
                }
                break;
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
