#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <cstddef>
#include <math.hpp>
#include <renderer.hpp>
#include <runtime.hpp>
#include <speech_manager.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

uint64_t BlockExecutor::nextThreadId() {
    return ++lastThreadId;
}

void BlockExecutor::finishStoppedThreads() {
    for (ScriptThread *thread : threads)
        if (thread->originId <= stoppedUpTo) thread->finished = true;
    for (BytecodeThread *thread : BytecodeExecutor::threads) {
        if (thread->id > stoppedUpTo) continue;
        thread->finished = true;
        thread->escapedToLegacy = false;
    }
    stoppedUpTo = 0;
}

BlockExecutor::ThreadWait BlockExecutor::waitForThreads(const std::vector<uint64_t> &ids) {
    bool listed = false;
    bool active = false;
    const auto isWaited = [&ids](uint64_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
    for (const ScriptThread *t : threads) {
        if (!isWaited(t->id)) continue;
        listed = true;
        active = active || (!t->finished && !t->waitsForFrame);
    }
    for (const BytecodeThread *t : BytecodeExecutor::threads) {
        if (!isWaited(t->id)) continue;
        listed = true;
        active = active || (t->escapedToLegacy ? !t->killed : !t->finished && !t->waitsForFrame);
    }
    yieldedFrame = listed && !active;
    if (!listed) return ThreadWait::Over;
    return active ? ThreadWait::Pass : ThreadWait::Frame;
}

void BlockExecutor::stopOtherScripts(Sprite *sprite, ScriptThread *except) {
    for (ScriptThread *t : threads) {
        if (t->sprite != sprite || (except && (t == except || t == except->parentThread))) continue;
        t->finished = true;
        t->stoppedByOther = t->originId == t->id;
        if (!t->waitingSoundName.empty()) {
            Mixer::stopSound(t->waitingSoundName);
            t->waitingSoundName.clear();
        }
    }
    for (BytecodeThread *t : BytecodeExecutor::threads) {
        if (t->sprite != sprite || (except && (t->id == except->id || t->legacyThreadId == except->id))) continue;
        t->finished = true;
        t->killed = true;
        t->stoppedByOther = true;
        if (t->isWaitingForSound && !t->soundName.empty()) {
            Mixer::stopSound(t->soundName);
            t->soundName.clear();
            t->isWaitingForSound = false;
        }
    }
}

void BlockExecutor::startFrame() {
    removeFinished(true);
    BytecodeExecutor::removeFinished(true);
    firstPass = true;
}

void BlockExecutor::removeFinished(bool all) {
    threads.erase(std::remove_if(threads.begin(), threads.end(),
                                 [all](ScriptThread *thread) {
                                     if (!thread->finished || (!all && thread->stoppedByOther)) return false;
                                     thread->clear();
                                     Pools::threads.push_back(thread);
                                     return true;
                                 }),
                  threads.end());
}

uint64_t BlockExecutor::startHat(Sprite *sprite, Block *hat, bool shouldRestart) {
    if (BytecodeThread *t = BytecodeExecutor::startThread(sprite, hat, shouldRestart)) {
        return t->id;
    }
    if (ScriptThread *t = BlockExecutor::startThread(sprite, hat, shouldRestart)) {
        return t->id;
    }
    return 0;
}

namespace {
std::string broadcastKey(const std::string &name) {
    std::string key = Math::toLowerCaseJs(name);
    for (size_t at = key.find("\xC3\x9F"); at != std::string::npos; at = key.find("\xC3\x9F", at + 2))
        key.replace(at, 2, "ss");
    return key;
}

struct BroadcastReceivers {
    const void *hats;
    std::vector<Block *> blocks;
};
std::unordered_map<std::string, std::vector<BroadcastReceivers>> broadcastReceivers;
bool broadcastReceiversKnown = false;

void findBroadcastReceivers() {
    broadcastReceivers.clear();
    broadcastReceiversKnown = true;
    std::unordered_set<const void *> seen;
    for (Sprite *sprite : Scratch::sprites) {
        const void *hats = sprite->hats.storage();
        if (!seen.insert(hats).second) continue;
        for (Block *hat : sprite->hatsFor("event_whenbroadcastreceived")) {
            const ParsedField *field = Scratch::getField(*hat, "BROADCAST_OPTION");
            auto &receivers = broadcastReceivers[broadcastKey(field != nullptr ? field->value : "")];
            if (receivers.empty() || receivers.back().hats != hats) receivers.push_back({hats, {}});
            receivers.back().blocks.push_back(hat);
        }
    }
}
} // namespace

void BlockExecutor::resetBroadcastReceivers() {
    broadcastReceivers.clear();
    broadcastReceiversKnown = false;
}

std::vector<uint64_t> BlockExecutor::startBroadcastHats(const std::string &broadcast) {
    if (!broadcastReceiversKnown) findBroadcastReceivers();

    std::vector<uint64_t> startedThreads;
    const auto found = broadcastReceivers.find(broadcastKey(broadcast));
    if (found == broadcastReceivers.end()) return startedThreads;
    for (Sprite *sprite : Scratch::sprites) {
        for (const BroadcastReceivers &receivers : found->second) {
            if (receivers.hats != sprite->hats.storage()) continue;
            for (Block *hat : receivers.blocks)
                startedThreads.push_back(startHat(sprite, hat));
        }
    }
    return startedThreads;
}

ScriptThread *BlockExecutor::startThread(Sprite *sprite, Block *block, bool shouldRestart) {
    size_t restartThreadIndex = -1;
    for (size_t i = 0; i < threads.size(); i++) {
        if (threads[i]->blockHat == block && sprite == threads[i]->sprite) {
            if (shouldRestart) {
                restartThreadIndex = i;
                break;
            } else if (!threads[i]->finished) return nullptr;
        }
    }

    if (BytecodeExecutor::isRunning(sprite, block)) {
        if (!shouldRestart) return nullptr;
        BytecodeExecutor::stopThread(sprite, block);
    }

    ScriptThread *newThread = nullptr;

    if (Pools::threads.empty()) newThread = new ScriptThread();
    else {
        newThread = Pools::threads.back();
        Pools::threads.pop_back();
    }

    newThread->blockHat = block;
    newThread->nextBlock = block;
    newThread->parentThread = nullptr;
    newThread->finished = false;
    newThread->stoppedByOther = false;
    newThread->waitsForFrame = false;
    newThread->id = nextThreadId();
    newThread->originId = newThread->id;
    newThread->sprite = sprite;

    if (restartThreadIndex == -1) {
        threads.push_back(newThread);
    } else {
        auto &originalThread = threads[restartThreadIndex];
        originalThread->clear();
        Pools::threads.push_back(originalThread);
        threads[restartThreadIndex] = newThread;
    }

    return newThread;
}

void BlockExecutor::runThreads() {
    size_t i = 0;
    bool anyFinished = false;
    while (i < threads.size()) {
        ScriptThread *thread = threads[i];

        if (startedAfterStop(thread->originId)) {
            i++;
            continue;
        }

        if (firstPass) thread->waitsForFrame = false;
        if (!thread->finished && !thread->waitsForFrame) {
            yieldedFrame = false;
            runThread(*thread, *thread->sprite);
            if (Scratch::shouldStop) return;
            if (i >= threads.size() || threads[i] != thread) {
                i++;
                continue;
            }
            thread->waitsForFrame = yieldedFrame;
        }
        anyFinished = anyFinished || thread->finished;
        i++;
    }

    removeFinished(anyFinished);

    cleanupSprites();
}

void BlockExecutor::cleanupSprites() {
    if (spritesPendingDelete) {
        spritesPendingDelete = false;
        removeDeletedSprites();
    }

    if (sortSprites) {
        for (unsigned int i = 0; i < Scratch::sprites.size(); i++) {
            Scratch::sprites[i]->layer = (Scratch::sprites.size() - 1) - i;
        }
        sortSprites = false;
    }
}

void BlockExecutor::removeDeletedSprites() {
    Scratch::sprites.erase(
        std::remove_if(Scratch::sprites.begin(), Scratch::sprites.end(),
                       [](Sprite *s) {
                           if (s->toDelete) deletedSprites.push_back(s);
                           return s->toDelete;
                       }),
        Scratch::sprites.end());

    const std::vector<Sprite *> removed = std::move(deletedSprites);
    deletedSprites.clear();
    for (Sprite *s : removed) {
        for (auto &thread : threads) {
            if (thread->sprite == s) thread->finished = true;
        }
        for (auto &thread : BytecodeExecutor::threads) {
            if (thread->sprite == s) thread->finished = true;
        }
        SpeechManager *speechManager = Render::getSpeechManager();
        if (speechManager) speechManager->clearSpeech(s);
        sortSprites = true;
#ifdef ENABLE_JS_EXTENSIONS
        jsext::emitTargetRemoved(s);
#endif
        delete s;
    }
}

BlockResult BlockExecutor::runThread(ScriptThread &thread, Sprite &sprite) {
    if (thread.nextBlock == nullptr) return BlockResult::RETURN;
    BlockResult var = BlockResult::CONTINUE;
    Timer executionTimer(false);
    if (Scratch::warpTimer) executionTimer.start();
    Block *currentBlock = nullptr;
    unsigned int blocksSinceTimeCheck = 0;
    constexpr unsigned int timeCheckInterval = 64;
    do {
        currentBlock = thread.nextBlock;
        thread.nextBlock = currentBlock->nextBlock;

        switch (currentBlock->blockFunction.type) {
        case Type::Value: {
            var = currentBlock->blockFunction.func.value(currentBlock, &thread, &sprite, nullptr);
            break;
        }
        case Type::Number: {
            double blockOutDouble;
            var = currentBlock->blockFunction.func.number(currentBlock, &thread, &sprite, &blockOutDouble);
            break;
        }
        case Type::String: {
            std::string blockOutString;
            var = currentBlock->blockFunction.func.string(currentBlock, &thread, &sprite, &blockOutString);
            break;
        }
        case Type::Boolean: {
            bool blockOutBool;
            var = currentBlock->blockFunction.func.boolean(currentBlock, &thread, &sprite, &blockOutBool);
            break;
        }
        case Type::Color: {
            Color blockOutColor;
            var = currentBlock->blockFunction.func.color(currentBlock, &thread, &sprite, &blockOutColor);
            break;
        }
        }

        if (var == BlockResult::REPEAT) thread.nextBlock = currentBlock;
        else {
            Scratch::resetInput(currentBlock);
        }

        if (Scratch::warpTimer && thread.withoutScreenRefresh && ++blocksSinceTimeCheck >= timeCheckInterval) {
            blocksSinceTimeCheck = 0;
            if (executionTimer.getTimeMs() > 500) break;
        }

    } while ((var == BlockResult::CONTINUE_IMMEDIATELY || (var == BlockResult::CONTINUE && (!currentBlock->isEndBlock || thread.withoutScreenRefresh))) && !thread.finished && thread.nextBlock != nullptr && !Scratch::shouldStop);
    if (currentBlock == nullptr || var == BlockResult::RETURN || (var != BlockResult::REPEAT && currentBlock->nextBlock == nullptr)) thread.finished = true;
    return var;
}

void BlockExecutor::runAllBlocksByOpcode(const std::string &opcode, std::vector<ScriptThread *> *out) {
    for (auto *sprite : Scratch::sprites) {
        runAllBlocksByOpcodeInSprite(opcode, sprite);
    }
}

void BlockExecutor::runAllBlocksByOpcodeInSprite(const std::string &opcode, Sprite *sprite, std::vector<ScriptThread *> *out) {
    const std::vector<Block *> &found = sprite->hatsFor(opcode);
    if (found.empty()) return;
    std::vector<Block *> tempHats(found.begin(), found.end());

    for (auto it = tempHats.begin(); it != tempHats.end(); ++it) {
        auto &hat = *it;

        if (out == nullptr && BytecodeExecutor::startThread(sprite, hat, true) != nullptr) continue;

        ScriptThread *thread = BlockExecutor::startThread(sprite, hat);
        if (out) out->push_back(thread);
    }
}
