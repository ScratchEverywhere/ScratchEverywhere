#include "blockUtils.hpp"
#include <types.hpp>
#include <value.hpp>

SCRATCH_BLOCK(procedures, call) {
    BlockState *state = thread->getState(block);

    if (state->completedSteps == -2 && state->myBlockThread == nullptr) state->completedSteps = 0;

    if (state->completedSteps == -2) {
    executeBlock:
        BlockResult result = BlockExecutor::runThread(*state->myBlockThread, *sprite);
        if (result == BlockResult::RETURN || state->myBlockThread->finished) {
            if (outValue) *outValue = state->myBlockThread->returnValue;
            const bool redraw = state->myBlockThread->stoppedItself && !outValue;

            state->myBlockThread->clear();

            // delete instead of putting into thread pool, since otherwise it would just grow each time a call is made
            delete state->myBlockThread;
            state->myBlockThread = nullptr;

            thread->eraseState(block);
            if (redraw) {
                Scratch::resetInput(block);
                for (const std::string &argId : block->procedure().argumentIDs) {
                    Value ignored;
                    if (BytecodeCompiler::drawsRandom(Scratch::getInput(block, argId))) Scratch::getInputValue(block, argId, thread, sprite, ignored);
                }
            }
            if (result == BlockResult::CONTINUE_IMMEDIATELY) return BlockResult::CONTINUE_IMMEDIATELY;
            return BlockResult::CONTINUE;
        }
        return BlockResult::REPEAT;
    }

    if (state->completedSteps == 0) {
        if (block->MyBlockDefinitionID == nullptr) {
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        }

        const bool isRecursive = thread->isRecursiveProcedureCall(block->MyBlockDefinitionID);

        ScriptThread *newThread;
        if (!Pools::threads.empty()) {
            newThread = Pools::threads.back();
            Pools::threads.pop_back();
        } else {
            newThread = new ScriptThread();
        }
        newThread->blockHat = block->MyBlockDefinitionID;
        newThread->nextBlock = block->MyBlockDefinitionID;
        newThread->parentThread = thread;
        newThread->originId = thread->originId;
        newThread->withoutScreenRefresh = !thread->withoutScreenRefresh ? block->MyBlockWithoutScreenRefresh : true;
        newThread->finished = false;
        newThread->returnValue = Value();
        newThread->MyBlocksVariablen.clear();

        newThread->callStack = thread->callStack;
        newThread->callStack.push_back(block->MyBlockDefinitionID);

        state->myBlockThread = newThread;
        state->completedSteps = 1;
        Scratch::resetInput(block);

        if (isRecursive && !thread->withoutScreenRefresh && !block->MyBlockWithoutScreenRefresh) {
            return BlockResult::REPEAT;
        }
    }

    while ((size_t)(state->completedSteps - 1) < block->procedure().argumentIDs.size()) {
        int argIdx = state->completedSteps - 1;
        const std::string &argId = block->procedure().argumentIDs[argIdx];

        Value argVal;
        if (block->inputMap.find(argId) == block->inputMap.end() &&
            block->MyBlockDefinitionID != nullptr &&
            (size_t)argIdx < block->MyBlockDefinitionID->procedure().argumentDefaults.size()) {
            argVal = block->MyBlockDefinitionID->procedure().argumentDefaults[argIdx];
        } else if (!Scratch::getInputValue(block, argId, thread, sprite, argVal)) {
            return BlockResult::REPEAT;
        }
        state->myBlockThread->MyBlocksVariablen[argId] = argVal;
        state->completedSteps++;
    }

    state->completedSteps = -2;
    goto executeBlock;
    return BlockResult::REPEAT;
}

SCRATCH_BYTECODE_BLOCK(procedures, call) {
    outFirstInstr = compiler.here();

    if (!block->procedure().bytecodeCallOpcode.empty()) {
        auto &sigMap = BlockExecutor::getInputSignatures();
        auto sigIt = sigMap.find(block->procedure().bytecodeCallOpcode);
        if (sigIt != sigMap.end()) {
            for (const auto &s : sigIt->second)
                compiler.compileInput(block, s.name, s.kind);
            BytecodeIndex opSlot = compiler.opcodeSlot(block->procedure().bytecodeCallOpcode, sigIt->second);
            compiler.emit(BytecodeOp::CallNative, opSlot,
                          static_cast<BytecodeIndex>(sigIt->second.size()));
        }
        return true;
    }

    if (block->MyBlockDefinitionID == nullptr) return true;
    BytecodeIndex procSlot = compiler.procedureSlot(block->MyBlockDefinitionID);
    if (procSlot == invalidBytecodeIndex) return true;

    for (size_t i = 0; i < block->procedure().argumentIDs.size(); i++) {
        const std::string &argId = block->procedure().argumentIDs[i];
        const ParsedInput *input = Scratch::getInput(block, argId);

        if (input == nullptr) {
            Value defaultVal;
            if (i < block->MyBlockDefinitionID->procedure().argumentDefaults.size())
                defaultVal = block->MyBlockDefinitionID->procedure().argumentDefaults[i];

            BytecodeIndex idx = static_cast<BytecodeIndex>(compiler.chunk().constants.size());
            compiler.chunk().constants.push_back(defaultVal);
            compiler.emit(BytecodeOp::PushConstValue, idx);
        } else {
            compiler.compileOperand(input, BytecodeStackKind::Value);
        }
    }

    const size_t declaredArgs = block->MyBlockDefinitionID->procedure().argumentIDs.size();
    for (size_t i = block->procedure().argumentIDs.size(); i < declaredArgs; i++) {
        BytecodeIndex idx = static_cast<BytecodeIndex>(compiler.chunk().constants.size());
        compiler.chunk().constants.push_back(Value());
        compiler.emit(BytecodeOp::PushConstValue, idx);
    }
    for (size_t i = declaredArgs; i < block->procedure().argumentIDs.size(); i++)
        compiler.emit(BytecodeOp::PopValue);

    BytecodeIndex argCount = static_cast<BytecodeIndex>(declaredArgs);
    const bool redraws = compiler.inStatementContext() && compiler.redrawsInputs(block);
    if (compiler.inStatementContext() && !redraws && block->MyBlockDefinitionID->nextBlock == nullptr) {
        for (size_t i = 0; i < declaredArgs; i++)
            compiler.emit(BytecodeOp::PopValue);
        return true;
    }
    const BytecodeIndex callPc = compiler.emit(compiler.inStatementContext() && !redraws ? BytecodeOp::CallProcedure : BytecodeOp::CallProcedureValue, procSlot, argCount);
    if (compiler.blockDepth() > 0) compiler.recordCallSite(callPc);
    if (redraws) {
        compiler.emit(BytecodeOp::ConvertValueToBoolean);
        const BytecodeIndex skip = compiler.emit(BytecodeOp::JumpIfFalse, invalidBytecodeIndex, bytecodeSkipRedraw);
        for (const std::string &argId : block->procedure().argumentIDs) {
            const ParsedInput *input = Scratch::getInput(block, argId);
            if (!BytecodeCompiler::drawsRandom(input)) continue;
            compiler.compileOperand(input, BytecodeStackKind::Value);
            compiler.emit(BytecodeOp::PopValue);
        }
        compiler.patchJumpTarget(skip, compiler.here());
    }
    return true;
}

SCRATCH_BLOCK(procedures, prototype) {
    for (size_t i = 0; i < block->procedure().argumentIDs.size(); i++) {
        const std::string &argId = block->procedure().argumentIDs[i];
        const std::string &argName = (i < block->procedure().argumentNames.size())
                                         ? block->procedure().argumentNames[i]
                                         : argId;

        auto it = thread->MyBlocksVariablen.find(argId);
        if (it != thread->MyBlocksVariablen.end()) {
            if (argName != argId) {
                Value renamedValue = std::move(it->second);
                thread->MyBlocksVariablen.erase(argId);
                thread->MyBlocksVariablen[argName] = std::move(renamedValue);
            }
        } else {
            thread->MyBlocksVariablen[argName] = (i < block->procedure().argumentDefaults.size())
                                                     ? block->procedure().argumentDefaults[i]
                                                     : Value();
        }
    }
    return BlockResult::CONTINUE;
}

BlockResult block_procedures_return_(Block *block, ScriptThread *thread, Sprite *sprite, Value *outValue);
static uint8_t block_procedures_return_reg_ =
    (BlockExecutor::getHandlers()["procedures_return"] = BlockFunc(block_procedures_return_), 0);
BlockResult block_procedures_return_(Block *block, ScriptThread *thread, Sprite *sprite, Value *outValue) {
    Value returnVal;
    if (!Scratch::getInputValue(block, "VALUE", thread, sprite, returnVal))
        return BlockResult::REPEAT;

    thread->returnValue = returnVal;
    thread->finished = true;
    return BlockResult::RETURN;
}
SCRATCH_BYTECODE_BLOCK(procedures, return) {
    outFirstInstr = compiler.here();
    compiler.compileInput(block, "VALUE", BytecodeStackKind::Value);
    compiler.emit(BytecodeOp::Return);
    return true;
}

SCRATCH_BLOCK(argument, reporter_string_number) {
    std::string name = Scratch::getFieldValue(*block, "VALUE");
    auto it = thread->MyBlocksVariablen.find(name);
    if (outValue)
        *outValue = (it != thread->MyBlocksVariablen.end()) ? it->second : Value(0);
    return BlockResult::CONTINUE;
}

SCRATCH_BLOCK(argument, reporter_boolean) {
    std::string name = Scratch::getFieldValue(*block, "VALUE");
    auto it = thread->MyBlocksVariablen.find(name);
    if (outValue)
        *outValue = (it != thread->MyBlocksVariablen.end()) ? it->second : Value(0);
    return BlockResult::CONTINUE;
}
