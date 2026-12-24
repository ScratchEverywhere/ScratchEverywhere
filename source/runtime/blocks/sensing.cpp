#include "blockUtils.hpp"
#include <algorithm>
#include <audio.hpp>
#include <cmath>
#include <collision.hpp>
#include <input.hpp>
#include <replay.hpp>
#include <types.hpp>
#include <utility>
#include <value.hpp>
#include <vector>

SCRATCH_BLOCK(sensing, resettimer) {
    BlockExecutor::timer.start();
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, resettimer);
SCRATCH_BLOCK_POSITIONAL_VOID(sensing, resettimer) {
    BlockExecutor::timer.start();
}

SCRATCH_BLOCK(sensing, askandwait) {
    BlockState *state = thread->getState(block);
    if (!Render::createSpeechManager()) return BlockResult::CONTINUE;
    SpeechManager *speechManager = Render::getSpeechManager();
    if (state->completedSteps == 0) {
        std::string message;
        if (!Scratch::getInputValueAs(block, "QUESTION", thread, sprite, message)) return BlockResult::REPEAT;

        Input::startTextInput(message);

        speechManager->showSpeech(sprite, message, -1, "say");
        state->completedSteps = 1;
        return BlockResult::REPEAT;
    }

    if (!Input::isTextInputActive()) {
        thread->eraseState(block);
        speechManager->showSpeech(sprite, "", 0.01, "say");
        Scratch::answer = Input::inputText;
        Input::inputText.clear();
        return BlockResult::CONTINUE;
    }
    return BlockResult::REPEAT;
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(sensing, askandwait, {"QUESTION", BytecodeStackKind::String});

SCRATCH_BLOCK(sensing, setdragmode) {
    const std::string mode = Scratch::getFieldValue(*block, "DRAG_MODE");

    if (mode == "draggable") {
        sprite->draggable = true;
    } else if (mode == "not draggable") {
        sprite->draggable = false;
    }

    return BlockResult::CONTINUE;
}
SCRATCH_BYTECODE_BLOCK(sensing, setdragmode) {
    const std::string mode = Scratch::getFieldValue(*block, "DRAG_MODE");
    BytecodeIndex draggable = (mode == "draggable") ? 1 : 0;

    outFirstInstr = compiler.emit(BytecodeOp::SetDragMode, invalidBytecodeIndex, draggable);
    return true;
}

double BlockExecutor::timerSeconds() {
    if (Timer::virtualClockActive()) return timer.getTimeMsDouble() / 1000.0;
    return timer.getTimeMs() / 1000.0;
}

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(sensing, timer) {
    return Replay::timerReading(BlockExecutor::timerSeconds());
}
SCRATCH_BLOCK_DOUBLE(sensing, timer) {
    *outValue = block_sensing_timer_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, timer);

namespace {
Sprite *sensingOfTarget(const std::string &object) {
    if (object == "_stage_") return Scratch::stageSprite;
    for (Sprite *currentSprite : Scratch::sprites) {
        if (!currentSprite->isClone && !currentSprite->isStage && currentSprite->name == object) return currentSprite;
    }
    return nullptr;
}

Value valueOfVariable(const Variable &variable) {
    Value result(0);
    std::visit([&result](auto &&v) {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, Value>) {
            result = v;
        } else {
            result = Value(v);
        }
    },
               variable.value);
    return result;
}
} // namespace

Variable *sensingOfVariable(const std::string &object, const std::string &value, Sprite *&target) {
    target = sensingOfTarget(object);
    if (!target) return nullptr;
    if (target->isStage) {
        if (value == "background #" || value == "backdrop #" || value == "backdrop name" || value == "volume") return nullptr;
    } else {
        if (value == "x position" || value == "y position" || value == "direction" || value == "costume #" || value == "costume name" || value == "size" || value == "volume") return nullptr;
    }
    return target->findVariableByName(value);
}

Value sensingOfVariableValue(const Variable &variable) {
    return valueOfVariable(variable);
}

SCRATCH_BLOCK_POSITIONAL_SPRITE_SS_V(sensing, of) {
    const std::string &object = str1;
    const std::string &value = str2;

    Sprite *spriteObject = sensingOfTarget(object);
    if (!spriteObject) return Value(0);

    if (spriteObject->isStage) {
        if (value == "background #" || value == "backdrop #") {
            return Value(spriteObject->currentCostume + 1);
        } else if (value == "backdrop name") {
            return Value(spriteObject->costumes[spriteObject->currentCostume].name);
        } else if (value == "volume") {
            return Value(static_cast<double>(spriteObject->volume));
        }
    } else {
        if (value == "x position") return Value(spriteObject->xPosition);
        if (value == "y position") return Value(spriteObject->yPosition);
        if (value == "direction") return Value(spriteObject->rotation);
        if (value == "costume #") return Value(spriteObject->currentCostume + 1);
        if (value == "costume name") return Value(spriteObject->costumes[spriteObject->currentCostume].name);
        if (value == "size") return Value(spriteObject->size);
        if (value == "volume") return Value(static_cast<double>(spriteObject->volume));
    }

    if (const Variable *variable = spriteObject->findVariableByName(value)) return valueOfVariable(*variable);
    return Value(0);
}
SCRATCH_BLOCK(sensing, of) {
    std::string object;
    if (!Scratch::getInputValueAs(block, "OBJECT", thread, sprite, object)) return BlockResult::REPEAT;

    std::string value;
    if (!Scratch::getInputValueAs(block, "PROPERTY", thread, sprite, value)) return BlockResult::REPEAT;
    *outValue = block_sensing_of_pos_(sprite, object, value);

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, of, {"OBJECT", BytecodeStackKind::String}, {"PROPERTY", BytecodeStackKind::String});

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(sensing, mousex) {
    return Input::mousePointer.x;
}
SCRATCH_BLOCK_DOUBLE(sensing, mousex) {
    *outValue = block_sensing_mousex_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, mousex);

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(sensing, mousey) {
    return Input::mousePointer.y;
}
SCRATCH_BLOCK_DOUBLE(sensing, mousey) {
    *outValue = block_sensing_mousey_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, mousey);

SCRATCH_BLOCK_DOUBLE(sensing, distanceto) {
    std::string distanceTo;
    if (!Scratch::getInputValueAs(block, "DISTANCETOMENU", thread, sprite, distanceTo)) return BlockResult::REPEAT;

    if (sprite->isStage) {
        *outValue = 10000;
        return BlockResult::CONTINUE;
    }

    if (distanceTo == "_mouse_") {
        const double dx = Input::mousePointer.x - sprite->xPosition;
        const double dy = Input::mousePointer.y - sprite->yPosition;
        *outValue = std::sqrt(dx * dx + dy * dy);
        return BlockResult::CONTINUE;
    }

    for (Sprite *currentSprite : Scratch::sprites) {
        if (currentSprite->isClone || currentSprite->name != distanceTo) continue;
        const double dx = currentSprite->xPosition - sprite->xPosition;
        const double dy = currentSprite->yPosition - sprite->yPosition;
        *outValue = std::sqrt(dx * dx + dy * dy);
        return BlockResult::CONTINUE;
    }
    *outValue = 10000;
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, distanceto, {"DISTANCETOMENU", BytecodeStackKind::String});
SCRATCH_BLOCK_POSITIONAL_SPRITE_S_N(sensing, distanceto) {
    if (sprite->isStage) return 10000;

    if (str == "_mouse_") {
        const double dx = Input::mousePointer.x - sprite->xPosition;
        const double dy = Input::mousePointer.y - sprite->yPosition;
        return std::sqrt(dx * dx + dy * dy);
    }

    for (Sprite *currentSprite : Scratch::sprites) {
        if (currentSprite->isClone || currentSprite->name != str) continue;
        const double dx = currentSprite->xPosition - sprite->xPosition;
        const double dy = currentSprite->yPosition - sprite->yPosition;
        return std::sqrt(dx * dx + dy * dy);
    }
    return 10000;
}

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(sensing, dayssince2000) {
    return TimeSE::getDaysSince2000();
}
SCRATCH_BLOCK_DOUBLE(sensing, dayssince2000) {
    *outValue = block_sensing_dayssince2000_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, dayssince2000);

SCRATCH_BLOCK_DOUBLE(sensing, current) {
    std::string inputValue = Scratch::getFieldValue(*block, "CURRENTMENU");
    std::transform(inputValue.begin(), inputValue.end(), inputValue.begin(), ::toupper);

    if (inputValue == "YEAR") *outValue = TimeSE::getYear();
    else if (inputValue == "MONTH") *outValue = TimeSE::getMonth();
    else if (inputValue == "DATE") *outValue = TimeSE::getDay();
    else if (inputValue == "DAYOFWEEK") *outValue = TimeSE::getDayOfWeek();
    else if (inputValue == "HOUR") *outValue = TimeSE::getHours();
    else if (inputValue == "MINUTE") *outValue = TimeSE::getMinutes();
    else if (inputValue == "SECOND") *outValue = TimeSE::getSeconds();
    else *outValue = 0;
    return BlockResult::CONTINUE;
}
SCRATCH_BYTECODE_BLOCK(sensing, current) {
    std::string inputValue = Scratch::getFieldValue(*block, "CURRENTMENU");
    std::transform(inputValue.begin(), inputValue.end(), inputValue.begin(), ::toupper);

    BytecodeIndex field;
    if (inputValue == "YEAR") field = 0;
    else if (inputValue == "MONTH") field = 1;
    else if (inputValue == "DATE") field = 2;
    else if (inputValue == "DAYOFWEEK") field = 3;
    else if (inputValue == "HOUR") field = 4;
    else if (inputValue == "MINUTE") field = 5;
    else if (inputValue == "SECOND") field = 6;
    else return false;

    outFirstInstr = compiler.emit(BytecodeOp::CurrentDateTime, invalidBytecodeIndex, field);
    return true;
}

SCRATCH_BLOCK_POSITIONAL_SPRITE_S(sensing, answer) {
    return Scratch::answer;
}
SCRATCH_BLOCK_STRING(sensing, answer) {
    *outValue = block_sensing_answer_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, answer);

SCRATCH_BLOCK_POSITIONAL_V_B(sensing, keypressed) {
    if (Input::inputKeys.empty()) return false;
    const std::string key = Input::convertToKey(value);
    for (const std::string &button : Input::inputKeys) {
        if (key == button) return true;
    }
    return false;
}
SCRATCH_BLOCK_BOOLEAN(sensing, keypressed) {
    Value keyOption;
    if (!Scratch::getInputValue(block, "KEY_OPTION", thread, sprite, keyOption)) return BlockResult::REPEAT;
    *outValue = block_sensing_keypressed_pos_(keyOption);

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, keypressed, {"KEY_OPTION", BytecodeStackKind::Value});

SCRATCH_BLOCK_BOOLEAN(sensing, touchingobject) {
    std::string touchingObject;
    if (!Scratch::getInputValueAs(block, "TOUCHINGOBJECTMENU", thread, sprite, touchingObject)) return BlockResult::REPEAT;

    if (touchingObject == "_mouse_")
        *outValue = Scratch::isColliding("mouse", sprite);
    else if (touchingObject == "_edge_")
        *outValue = Scratch::isColliding("edge", sprite);
    else {
        *outValue = false;
        for (size_t i = 0; i < Scratch::sprites.size(); i++) {
            Sprite *currentSprite = Scratch::sprites[i];
            if (currentSprite == sprite) continue;
            if (currentSprite->name == touchingObject &&
                Scratch::isColliding("sprite", sprite, currentSprite, touchingObject)) {
                *outValue = true;
                return BlockResult::CONTINUE;
            }
        }
    }
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, touchingobject, {"TOUCHINGOBJECTMENU", BytecodeStackKind::String});
SCRATCH_BLOCK_POSITIONAL_SPRITE_S_B(sensing, touchingobject) {
    if (str == "_mouse_") return Scratch::isColliding("mouse", sprite);
    if (str == "_edge_") return Scratch::isColliding("edge", sprite);

    for (size_t i = 0; i < Scratch::sprites.size(); i++) {
        Sprite *currentSprite = Scratch::sprites[i];
        if (currentSprite == sprite) continue;
        if (currentSprite->name == str && Scratch::isColliding("sprite", sprite, currentSprite, str)) return true;
    }
    return false;
}

static uint8_t toColorByte(float channel) {
    return static_cast<uint8_t>(std::clamp(std::round(channel), 0.0f, 255.0f));
}

SCRATCH_BLOCK_BOOLEAN(sensing, touchingcolor) {
    Value targetColor;
    if (!Scratch::getInputValue(block, "COLOR", thread, sprite, targetColor)) return BlockResult::REPEAT;
    const ColorRGBA rgb = targetColor.asRGB();

    *outValue = collision::isTouchingColor(sprite, toColorByte(rgb.r), toColorByte(rgb.g), toColorByte(rgb.b));
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, touchingcolor, {"COLOR", BytecodeStackKind::Value});
SCRATCH_BLOCK_POSITIONAL_SPRITE_V_B(sensing, touchingcolor) {
    const ColorRGBA rgb = value.asRGB();
    return collision::isTouchingColor(sprite, toColorByte(rgb.r), toColorByte(rgb.g), toColorByte(rgb.b));
}

SCRATCH_BLOCK_BOOLEAN(sensing, coloristouchingcolor) {
    Value maskColor;
    if (!Scratch::getInputValue(block, "COLOR", thread, sprite, maskColor)) return BlockResult::REPEAT;
    Value targetColor;
    if (!Scratch::getInputValue(block, "COLOR2", thread, sprite, targetColor)) return BlockResult::REPEAT;

    const ColorRGBA maskRgb = maskColor.asRGB();
    const ColorRGBA targetRgb = targetColor.asRGB();

    *outValue = collision::colorIsTouchingColor(sprite,
                                                toColorByte(maskRgb.r), toColorByte(maskRgb.g), toColorByte(maskRgb.b),
                                                toColorByte(targetRgb.r), toColorByte(targetRgb.g), toColorByte(targetRgb.b));
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, coloristouchingcolor, {"COLOR", BytecodeStackKind::Value}, {"COLOR2", BytecodeStackKind::Value});

SCRATCH_BLOCK_POSITIONAL_SPRITE_B(sensing, mousedown) {
    return Input::mousePointer.isPressed;
}
SCRATCH_BLOCK_BOOLEAN(sensing, mousedown) {
    *outValue = block_sensing_mousedown_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, mousedown);

SCRATCH_BLOCK_POSITIONAL_SPRITE_S(sensing, username) {
    if (Replay::replaying()) return Replay::username("");
    std::string name;
#ifdef ENABLE_CLOUDVARS
    if (Scratch::cloudProject) name = Scratch::cloudUsername;
    else
#endif
        name = Scratch::useCustomUsername ? Scratch::customUsername : OS::getUsername();
    return Replay::username(name);
}
SCRATCH_BLOCK_STRING(sensing, username) {
    *outValue = block_sensing_username_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, username);

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(sensing, loudness) {
    return SoundPlayer::getLoudness();
}
SCRATCH_BLOCK_DOUBLE(sensing, loudness) {
    *outValue = block_sensing_loudness_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, loudness);

SCRATCH_BLOCK_POSITIONAL_SPRITE_B(sensing, loud) {
    return SoundPlayer::getLoudness() > 10;
}
SCRATCH_BLOCK_BOOLEAN(sensing, loud) {
    *outValue = block_sensing_loud_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, loud);

SCRATCH_BLOCK_BOOLEAN(sensing, online) {
    *outValue = OS::isOnline();
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, online);

SCRATCH_BLOCK(sensing, userid) {
    *outValue = Value(Undefined{});
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sensing, userid);

SCRATCH_SHADOW_BLOCK(sensing_touchingobjectmenu, TOUCHINGOBJECTMENU)
SCRATCH_SHADOW_BLOCK(sensing_distancetomenu, DISTANCETOMENU)
SCRATCH_SHADOW_BLOCK(sensing_keyoptions, KEY_OPTION)
SCRATCH_SHADOW_BLOCK(sensing_of_object_menu, OBJECT)
