#include "blockUtils.hpp"
#ifdef SE_JIT
#include "bytecode_jit.hpp"
#endif
#include "os.hpp"
#include "platforms/capabilities.hpp"
#include "renderer.hpp"
#include "runtime.hpp"
#include "types.hpp"

#if defined(WINDOWING_SDL1) && defined(PLATFORM_HAS_CONTROLLER)
#include <SDL.h>

extern SDL_Joystick *controller;
#elif defined(WINDOWING_SDL2) && defined(PLATFORM_HAS_CONTROLLER)
#include <SDL.h>

extern SDL_GameController *controller;
#elif defined(WINDOWING_SDL3) && defined(PLATFORM_HAS_CONTROLLER)
#include <SDL3/SDL.h>

extern SDL_Gamepad *controller;
#endif

SCRATCH_BLOCK(SE, isScratchEverywhere) {
    *outValue = Value(true);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, isScratchEverywhere);

SCRATCH_BLOCK(SE, isCompiled) {
#ifdef SE_JIT
    *outValue = Value(Scratch::useBytecode && BytecodeJit::enabled());
#else
    *outValue = Value(false);
#endif
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, isCompiled);

SCRATCH_BLOCK(SE, isNew3DS) {
    *outValue = Value(OS::getPlatform() == "3DS" && OS::isEnhancedPlatform());
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, isNew3DS);

SCRATCH_BLOCK(SE, isDSi) {
    *outValue = Value(OS::getPlatform() == "DS" && OS::isEnhancedPlatform());
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, isDSi);

SCRATCH_BLOCK(SE, platform) {
    *outValue = Value(OS::getPlatform());
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, platform);

SCRATCH_BLOCK(SE, controller) {

    switch (Render::currentRenderer) {
    case Renderers::Citro2D:
        *outValue = Value("3DS");
        break;
    case Renderers::GL2D:
        *outValue = Value("NDS");
        break;
#if defined(WINDOWING_SDL1) && defined(PLATFORM_HAS_CONTROLLER)
    case Renderers::SDL1:
        if (controller != nullptr) *outValue = Value(std::string(SDL_JoystickName(SDL_JoystickIndex(controller))));
        break;
#endif
#if defined(WINDOWING_SDL2) && defined(PLATFORM_HAS_CONTROLLER)
    case Renderers::SDL2:
        if (controller != nullptr) *outValue = Value(std::string(SDL_GameControllerName(controller)));
        break;
#endif
#if defined(WINDOWING_SDL3) && defined(PLATFORM_HAS_CONTROLLER)
    case Renderers::SDL3:
        if (controller != nullptr) *outValue = Value(std::string(SDL_GetGamepadName(controller)));
        break;
#endif
    case Renderers::Xbox:
        *outValue = Value("Xbox Controller");
        break;
    default:
        break;
    }
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, controller);

SCRATCH_BLOCK(SE, exitProject) {
    Scratch::shouldStop = true;
    return BlockResult::RETURN;
}
SCRATCH_BLOCK_SIGNATURE(SE, exitProject);

SCRATCH_BLOCK_BOOLEAN(SE, hasCapability) {
    std::string cap;
    if (!Scratch::getInputValueAs(block, "CAPABILITY", thread, sprite, cap)) {
        return BlockResult::REPEAT;
    }
    *outValue = Capabilities::isAvailable(cap);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, hasCapability,
                        {"CAPABILITY", BytecodeStackKind::String});

SCRATCH_BLOCK_BOOLEAN(SE, capabilityCompiled) {
    std::string cap;
    if (!Scratch::getInputValueAs(block, "CAPABILITY", thread, sprite, cap)) {
        return BlockResult::REPEAT;
    }
    *outValue = Capabilities::isCompiled(cap);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, capabilityCompiled,
                        {"CAPABILITY", BytecodeStackKind::String});

SCRATCH_BLOCK_STRING(SE, capabilityState) {
    std::string cap;
    if (!Scratch::getInputValueAs(block, "CAPABILITY", thread, sprite, cap)) {
        return BlockResult::REPEAT;
    }
    *outValue = Capabilities::stateToString(Capabilities::query(cap).state);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, capabilityState,
                        {"CAPABILITY", BytecodeStackKind::String});

SCRATCH_BLOCK_STRING(SE, metadata) {
    std::string key;
    if (!Scratch::getInputValueAs(block, "KEY", thread, sprite, key)) {
        return BlockResult::REPEAT;
    }
    *outValue = Capabilities::metadata(key);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, metadata, {"KEY", BytecodeStackKind::String});

SCRATCH_BLOCK_STRING(SE, capabilitySnapshot) {
    *outValue = Capabilities::snapshot();
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(SE, capabilitySnapshot);
