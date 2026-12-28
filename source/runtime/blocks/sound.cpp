#include "blockUtils.hpp"
#include "runtime.hpp"
#include <audio.hpp>
#include <audiostack.hpp>
#include <cstdlib>
#include <log.hpp>
#include <math.hpp>
#include <replay.hpp>
#include <types.hpp>
#include <unordered_map>
#include <unordered_set>
#include <unzip.hpp>
#include <value.hpp>

bool Scratch::resolveSoundName(Sprite *sprite, const Value &soundValue, std::string &outFullName, std::string &outName) {
    if (soundValue.isStringTyped()) {
        for (const Sound &sound : sprite->sounds) {
            if (sound.name == soundValue.get<std::string>()) {
                outFullName = sound.fullName;
                outName = sound.name;
                return true;
            }
        }
    }

    if (sprite->sounds.empty()) return false;
    const std::string text = soundValue.asString();
    const char *begin = text.c_str();
    char *end = nullptr;
    const long long parsed = std::strtoll(begin, &end, 10);
    if (end == begin) return false;
    const double index = static_cast<double>(parsed);
    double soundIndex = index - (std::floor((index - 1) / sprite->sounds.size()) * sprite->sounds.size()) - 1;
    outFullName = sprite->sounds[soundIndex].fullName;
    outName = sprite->sounds[soundIndex].name;
    return true;
}

namespace {
std::unordered_map<std::string, uint32_t> latestStarts;
std::unordered_set<uint32_t> liveStarts;

uint32_t recordSoundStart(const Sprite *sprite, const std::string &soundName) {
    static uint32_t lastStart = 0;
    uint32_t &latest = latestStarts[sprite->name + '\x1f' + soundName];
    liveStarts.erase(latest);
    latest = ++lastStart;
    liveStarts.insert(latest);
    return latest;
}
} // namespace

bool Scratch::isSoundStillPlaying(const std::string &fullName, uint32_t start) {
#ifdef ENABLE_AUDIO
    return liveStarts.count(start) != 0 && Mixer::isSoundPlaying(fullName);
#else
    return false;
#endif
}

uint32_t Scratch::startSoundUntilDone(Sprite *sprite, const std::string &fullName, const std::string &soundName) {
    const uint32_t start = recordSoundStart(sprite, soundName);
#ifdef ENABLE_AUDIO
    if (!Mixer::audioEnabled || Mixer::hasLoadFailed(fullName)) return start;
    SoundStream *strm;
    if (Scratch::projectType == ProjectType::UNZIPPED)
        strm = new SoundStream(fullName);
    else
#ifdef __XBOX__
        strm = new SoundStream(Unzip::zipArchive ? Unzip::zipArchive.get() : nullptr, fullName);
#else
        strm = new SoundStream(Scratch::sb3InRam ? Unzip::zipArchive.get() : nullptr, fullName);
#endif
    if (strm->error.has_value()) {
        Log::logError("[Sound] " + strm->error.value());
        Mixer::rememberLoadFailure(fullName);
        delete strm;
        return start;
    }

    Mixer::setSoundVolume(fullName, sprite->volume);
#endif
    return start;
}

SCRATCH_BLOCK(sound, playuntildone) {
#ifdef ENABLE_AUDIO
    BlockState *state = thread->getState(block);
    if (state->completedSteps == 0) {
        Value soundValue;
        if (!Scratch::getInputValue(block, "SOUND_MENU", thread, sprite, soundValue)) return BlockResult::REPEAT;

        if (Replay::soundOff()) {
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        }

        std::string soundName;
        if (!Scratch::resolveSoundName(sprite, soundValue, state->name, soundName)) {
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        }

        state->completedSteps = Scratch::startSoundUntilDone(sprite, state->name, soundName);
        thread->waitingSoundName = state->name;

        return BlockResult::REPEAT;
    }

    if (!state->name.empty() && Scratch::isSoundStillPlaying(state->name, state->completedSteps)) return BlockResult::REPEAT;

    Mixer::setAutoClean(state->name, true);
    thread->waitingSoundName.clear();

    thread->eraseState(block);
    return BlockResult::CONTINUE_IMMEDIATELY;
#else
    return BlockResult::CONTINUE;
#endif
}
SCRATCH_BYTECODE_BLOCK(sound, playuntildone) {
    outFirstInstr = compiler.here();
    compiler.compileInput(block, "SOUND_MENU", BytecodeStackKind::Value);
    compiler.emit(BytecodeOp::PlaySoundUntilDone);
    return true;
}

SCRATCH_BLOCK(sound, play) {
#ifdef ENABLE_AUDIO
    Value soundValue;
    if (!Scratch::getInputValue(block, "SOUND_MENU", thread, sprite, soundValue)) return BlockResult::REPEAT;
    if (Replay::soundOff()) return BlockResult::CONTINUE;

    std::string soundFullName, soundName;
    const bool soundFound = Scratch::resolveSoundName(sprite, soundValue, soundFullName, soundName);
    if (soundFound) recordSoundStart(sprite, soundName);

    if (soundFound && Mixer::audioEnabled && !Mixer::hasLoadFailed(soundFullName)) {
        SoundStream *strm;
        if (Scratch::projectType == ProjectType::UNZIPPED)
            strm = new SoundStream(soundFullName, false);
        else
#ifdef __XBOX__
            strm = new SoundStream(Unzip::zipArchive ? Unzip::zipArchive.get() : nullptr, soundFullName);
#else
            strm = new SoundStream(Scratch::sb3InRam ? Unzip::zipArchive.get() : nullptr, soundFullName);
#endif
        if (strm->error.has_value()) {
            Log::logError("[Sound] " + strm->error.value());
            Mixer::rememberLoadFailure(soundFullName);
            delete strm;
            return BlockResult::CONTINUE;
        }

        Mixer::setSoundVolume(soundFullName, sprite->volume);
        Mixer::setAutoClean(soundFullName, true);
    }
#endif
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sound, play, {"SOUND_MENU", BytecodeStackKind::Value});

SCRATCH_BLOCK_POSITIONAL_VOID(sound, stopallsounds) {
#ifdef ENABLE_AUDIO
    for (auto &currentSprite : Scratch::sprites) {
        for (const Sound &sound : currentSprite->sounds) {
            Mixer::setAutoClean(sound.fullName, true);
            Mixer::stopSound(sound.fullName);
        }
    }
#endif
}
SCRATCH_BLOCK(sound, stopallsounds) {
    block_sound_stopallsounds_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sound, stopallsounds);

static bool waitsForNextFrame() {
    if (Scratch::miscellaneousLimits) return true;
    Scratch::forceRedraw = true;
    return false;
}

static bool updateSoundEffect(Sprite *sprite, const std::string &effect, double amount, bool change) {
    if (Math::caseInsensitiveEqual(effect, "pitch")) {
        const float pitchLimit = Scratch::miscellaneousLimits ? 360.0f : 1000.0f;
        sprite->pitch = std::clamp(static_cast<float>(change ? sprite->pitch + amount : amount), -pitchLimit, pitchLimit);
        Mixer::setPitch(sprite->sounds, sprite->pitch);
        return waitsForNextFrame();
    }
    if (Math::caseInsensitiveEqual(effect, "pan")) {
        sprite->pan = std::clamp(static_cast<float>(change ? sprite->pan + amount : amount), -100.0f, 100.0f);
        Mixer::setPan(sprite->sounds, sprite->pan);
        return waitsForNextFrame();
    }
    return false;
}

static BlockResult soundEffectBlock(Block *block, ScriptThread *thread, Sprite *sprite, bool change) {
    BlockState *state = thread->getState(block);
    if (state->completedSteps != 0) {
        if (state->waitStartMs == BlockExecutor::frameClockMs) return BlockResult::REPEAT;
        thread->eraseState(block);
        return BlockResult::CONTINUE_IMMEDIATELY;
    }

    double amount;
    std::string effect;
    if (!Scratch::getInputValueAs(block, "VALUE", thread, sprite, amount) ||
        !Scratch::getInputValueAs(block, "EFFECT", thread, sprite, effect)) return BlockResult::REPEAT;

    if (!updateSoundEffect(sprite, effect, amount, change)) {
        thread->eraseState(block);
        return BlockResult::CONTINUE;
    }
    state->completedSteps = 1;
    state->waitStartMs = BlockExecutor::frameClockMs;
    return BlockResult::REPEAT;
}

SCRATCH_BLOCK(sound, changeeffectby) {
    return soundEffectBlock(block, thread, sprite, true);
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(sound, changeeffectby, {"VALUE", BytecodeStackKind::Number}, {"EFFECT", BytecodeStackKind::String});
SCRATCH_BLOCK_POSITIONAL_NS_YIELD(sound, changeeffectby) {
    return updateSoundEffect(sprite, str, num, true);
}

SCRATCH_BLOCK(sound, seteffectto) {
    return soundEffectBlock(block, thread, sprite, false);
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(sound, seteffectto, {"VALUE", BytecodeStackKind::Number}, {"EFFECT", BytecodeStackKind::String});
SCRATCH_BLOCK_POSITIONAL_NS_YIELD(sound, seteffectto) {
    return updateSoundEffect(sprite, str, num, false);
}

SCRATCH_BLOCK_POSITIONAL_VOID(sound, cleareffects) {
    sprite->pitch = 0.0f;
    sprite->pan = 0.0f;
    Mixer::setPitch(sprite->sounds, sprite->pitch);
    Mixer::setPan(sprite->sounds, sprite->pan);
}
SCRATCH_BLOCK(sound, cleareffects) {
    block_sound_cleareffects_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sound, cleareffects);

static void setVolume(Sprite *sprite, double volume) {
    sprite->volume = std::clamp(volume, 0.0, 100.0);
    Mixer::setSoundVolume(sprite->sounds, sprite->volume);
}

SCRATCH_BLOCK(sound, changevolumeby) {
    BlockState *state = thread->getState(block);
    if (state->completedSteps != 0) {
        if (state->waitStartMs == BlockExecutor::frameClockMs) return BlockResult::REPEAT;
        state->completedSteps = 0;
        return BlockResult::CONTINUE_IMMEDIATELY;
    }

    double volume;
    if (!Scratch::getInputValueAs(block, "VOLUME", thread, sprite, volume)) return BlockResult::REPEAT;

    setVolume(sprite, sprite->volume + volume);
    if (!waitsForNextFrame()) return BlockResult::CONTINUE;
    state->completedSteps = 1;
    state->waitStartMs = BlockExecutor::frameClockMs;
    return BlockResult::REPEAT;
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(sound, changevolumeby, {"VOLUME", BytecodeStackKind::Number});
SCRATCH_BLOCK_POSITIONAL_N_YIELD(sound, changevolumeby) {
    setVolume(sprite, sprite->volume + num);
    return waitsForNextFrame();
}

SCRATCH_BLOCK(sound, setvolumeto) {
    BlockState *state = thread->getState(block);
    if (state->completedSteps != 0) {
        if (state->waitStartMs == BlockExecutor::frameClockMs) return BlockResult::REPEAT;
        state->completedSteps = 0;
        return BlockResult::CONTINUE_IMMEDIATELY;
    }

    double volume;
    if (!Scratch::getInputValueAs(block, "VOLUME", thread, sprite, volume)) return BlockResult::REPEAT;

    setVolume(sprite, volume);
    if (!waitsForNextFrame()) return BlockResult::CONTINUE;
    state->completedSteps = 1;
    state->waitStartMs = BlockExecutor::frameClockMs;
    return BlockResult::REPEAT;
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(sound, setvolumeto, {"VOLUME", BytecodeStackKind::Number});
SCRATCH_BLOCK_POSITIONAL_N_YIELD(sound, setvolumeto) {
    setVolume(sprite, num);
    return waitsForNextFrame();
}

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(sound, volume) {
    return sprite->volume;
}
SCRATCH_BLOCK_DOUBLE(sound, volume) {
    *outValue = block_sound_volume_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(sound, volume);

SCRATCH_SHADOW_BLOCK(sound_sounds_menu, SOUND_MENU)
