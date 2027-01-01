#include "../../audiostack.hpp"
#include "blockUtils.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <replay.hpp>

SCRATCH_SHADOW_BLOCK(music_menu_DRUM, DRUM)
SCRATCH_SHADOW_BLOCK(music_menu_INSTRUMENT, INSTRUMENT)
SCRATCH_SHADOW_BLOCK(note, NOTE);

SCRATCH_BLOCK(music, setInstrument) {
    double instrument;
    if (!Scratch::getInputValueAs(block, "INSTRUMENT", thread, sprite, instrument)) return BlockResult::REPEAT;
    sprite->instrument = instrument;

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(music, setInstrument, {"INSTRUMENT", BytecodeStackKind::Number});

static BlockResult waitSilently(Block *block, ScriptThread *thread, Sprite *sprite, bool skipZeroBeats) {
    BlockState *state = thread->getState(block);
    if (state->completedSteps == 0) {
        double beats;
        if (!Scratch::getInputValueAs(block, "BEATS", thread, sprite, beats)) return BlockResult::REPEAT;
        beats = std::clamp(beats, 0.0, 100.0);
        if (beats > 0 || !skipZeroBeats) {
            state->waitDuration = Mixer::beatsToSec(beats) * 1000;
            state->waitTimer.start();
            state->completedSteps = 1;
            return BlockResult::REPEAT;
        }
    } else if (!state->waitTimer.hasElapsed(state->waitDuration)) {
        return BlockResult::REPEAT;
    }

    thread->eraseState(block);
    return BlockResult::CONTINUE;
}

SCRATCH_BLOCK(music, playNoteForBeats) {
    if (Replay::soundOff()) return waitSilently(block, thread, sprite, true);

    double note, beats;
    BlockState *state;
    if (!Scratch::getInputValueAs(block, "NOTE", thread, sprite, note)) return BlockResult::REPEAT;
    if (!Scratch::getInputValueAs(block, "BEATS", thread, sprite, beats)) return BlockResult::REPEAT;

    state = thread->getState(block);

    Mixer::initMusic();
    if (state->completedSteps == 0) {
        if ((state->musicChannel = Mixer::note(sprite->instrument, note, sprite->volume / 100.0, beats)) == -1) {
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        }

        state->completedSteps = 1;
        return BlockResult::REPEAT;
    } else if (state->completedSteps == 1) {
        if (Mixer::isInstrumentPlaying(state->musicChannel)) return BlockResult::REPEAT;
    }

    thread->eraseState(block);

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(music, playNoteForBeats, {"NOTE", BytecodeStackKind::Number}, {"BEATS", BytecodeStackKind::Number});

SCRATCH_BLOCK(music, playDrumForBeats) {
    if (Replay::soundOff()) return waitSilently(block, thread, sprite, false);

    double drum, beats;
    BlockState *state;
    if (!Scratch::getInputValueAs(block, "DRUM", thread, sprite, drum)) return BlockResult::REPEAT;
    if (!Scratch::getInputValueAs(block, "BEATS", thread, sprite, beats)) return BlockResult::REPEAT;

    state = thread->getState(block);

    Mixer::initMusic();
    if (state->completedSteps == 0) {
        if ((state->musicChannel = Mixer::drum(drum, sprite->volume / 100.0, beats)) == -1) {
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        }

        state->completedSteps = 1;
        return BlockResult::REPEAT;
    } else if (state->completedSteps == 1) {
        if (Mixer::isInstrumentPlaying(state->musicChannel)) return BlockResult::REPEAT;
    }

    thread->eraseState(block);

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(music, playDrumForBeats, {"DRUM", BytecodeStackKind::Number}, {"BEATS", BytecodeStackKind::Number});

SCRATCH_BLOCK_POSITIONAL_SPRITE_N(music, getTempo) {
    return Scratch::tempo;
}
SCRATCH_BLOCK_DOUBLE(music, getTempo) {
    *outValue = block_music_getTempo_pos_(sprite);
    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(music, getTempo);

SCRATCH_BLOCK_POSITIONAL_N_VOID(music, setTempo) {
    Scratch::tempo = num;
}
SCRATCH_BLOCK(music, setTempo) {
    double tempo;
    if (!Scratch::getInputValueAs(block, "TEMPO", thread, sprite, tempo)) return BlockResult::REPEAT;
    block_music_setTempo_pos_(sprite, tempo);

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(music, setTempo, {"TEMPO", BytecodeStackKind::Number});

SCRATCH_BLOCK_POSITIONAL_N_VOID(music, changeTempo) {
    Scratch::tempo += num;
}
SCRATCH_BLOCK(music, changeTempo) {
    double tempo;
    if (!Scratch::getInputValueAs(block, "TEMPO", thread, sprite, tempo)) return BlockResult::REPEAT;
    block_music_changeTempo_pos_(sprite, tempo);

    return BlockResult::CONTINUE;
}
SCRATCH_BLOCK_SIGNATURE(music, changeTempo, {"TEMPO", BytecodeStackKind::Number});

SCRATCH_BLOCK(music, restForBeats) {
    BlockState *state = thread->getState(block);
    if (state->completedSteps == 1) {
        if (state->waitTimer.hasElapsed(state->waitDuration)) {
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        }
        return BlockResult::REPEAT;
    }

    double beats;
    if (!Scratch::getInputValueAs(block, "BEATS", thread, sprite, beats)) return BlockResult::REPEAT;
    state->waitDuration = Mixer::beatsToSec(beats) * 1000;

    state->waitTimer.start();
    Scratch::forceRedraw = true;
    state->completedSteps = 1;
    return BlockResult::REPEAT;
}
SCRATCH_BLOCK_BLOCKING_SIGNATURE(music, restForBeats, {"BEATS", BytecodeStackKind::Number});
