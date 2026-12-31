#ifdef SE_JIT

#include "blockExecutor.hpp"
#include "bytecode.hpp"
#include "jit_emitter.hpp"
#include "jit_planner.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>

namespace BytecodeJitInternal {

void Emitter::emitNative(const BytecodeInstruction &instr, NativeShape shape) {
    const BytecodePositionalFn &fn = link_.positional[instr.a];
    switch (shape) {
    case NativeShape::Add:
    case NativeShape::Subtract:
    case NativeShape::Multiply:
    case NativeShape::Divide: {
        const uint32_t a = numberSlot(state_.numbers - 2), b = numberSlot(state_.numbers - 1);
        const uint32_t indexA = state_.numbers - 2, indexB = state_.numbers - 1;
        const bool trackable = indexB < 64;
        const bool uncheckedA = trackable && ((uncheckedNumbers_ >> indexA) & 1) != 0, uncheckedB = trackable && ((uncheckedNumbers_ >> indexB) & 1) != 0;
        const bool repair = (uncheckedA || uncheckedB) && nanToZeroFollows(currentPc_);
        if (!repair && (uncheckedA || uncheckedB)) {
            for (const uint32_t i : {indexA, indexB}) {
                if (((uncheckedNumbers_ >> i) & 1) == 0) continue;
                const lir::Int reg = readF(numberSlot(i), lir::FR3);
                nanToZero(reg);
                commitF(numberSlot(i), reg);
            }
        }
        if (trackable) uncheckedNumbers_ &= ~((uint64_t(1) << indexA) | (uint64_t(1) << indexB));
        const lir::Int left = readF(a, lir::FR0);
        const lir::Int op = shape == NativeShape::Add ? lir::ADD_F64 : shape == NativeShape::Subtract ? lir::SUB_F64
                                                                   : shape == NativeShape::Multiply   ? lir::MUL_F64
                                                                                                      : lir::DIV_F64;
        if (repair) lir::emitFOp1(c_, lir::MOV_F64, lir::FR2, 0, left, 0);
        lir::Int right = lir::FR1;
        lir::Int cold = op;
        lir::Word poolMemory = 0;
        bool pooled = false;
        if (currentPc_ >= 1 && chunk_.instructions[currentPc_ - 1].op == BytecodeOp::PushConstNumber && poolOperandFollows(currentPc_ - 1)) {
            const double constant = chunk_.numberConstants[chunk_.instructions[currentPc_ - 1].a];
            cold = poolOp(shape, constant);
            poolMemory = poolOffset(poolIndex(poolValue(shape, constant)));
            pooled = true;
            lir::emitFOp2(c_, cold, left, 0, left, 0, lir::MEM1(lir::S0), poolMemory);
        } else {
            right = readF(b, lir::FR1);
            lir::emitFOp2(c_, op, left, 0, left, 0, right, 0);
        }
        if (nanToZeroFollows(currentPc_)) {
            if (repair) {
                lir::Jump *nan = lir::emitFCmp(c_, lir::UNORDERED, left, 0, left, 0);
                lir::Label *back = lir::emitLabel(c_);
                addCold([this, nan, back, left, right, cold, poolMemory, pooled, uncheckedB]() {
                    lir::setLabel(nan, lir::emitLabel(c_));
                    lir::Jump *savedOk = lir::emitFCmp(c_, lir::ORDERED_EQUAL, lir::FR2, 0, lir::FR2, 0);
                    lir::emitFSet64(c_, lir::FR2, 0.0);
                    lir::setLabel(savedOk, lir::emitLabel(c_));
                    if (uncheckedB && !pooled) {
                        lir::Jump *rightOk = lir::emitFCmp(c_, lir::ORDERED_EQUAL, right, 0, right, 0);
                        lir::emitFSet64(c_, right, 0.0);
                        lir::setLabel(rightOk, lir::emitLabel(c_));
                    }
                    if (pooled) lir::emitFOp2(c_, cold, left, 0, lir::FR2, 0, lir::MEM1(lir::S0), poolMemory);
                    else lir::emitFOp2(c_, cold, left, 0, lir::FR2, 0, right, 0);
                    lir::Jump *resultOk = lir::emitFCmp(c_, lir::ORDERED_EQUAL, left, 0, left, 0);
                    lir::emitFSet64(c_, left, 0.0);
                    lir::setLabel(resultOk, lir::emitLabel(c_));
                    lir::setLabel(lir::emitJump(c_, lir::JUMP), back);
                });
            } else if (trackable && canDeferNan(currentPc_)) {
                uncheckedNumbers_ |= uint64_t(1) << indexA;
            } else {
                nanToZero(left);
            }
            nanFusedPc_ = currentPc_ + 1;
        }
        commitF(a, left);
        state_.numbers -= 1;
        break;
    }
    case NativeShape::NumberNumber: {
        if (plan_.opcodeName(instr.a) == "operator_mod") {
            emitInlineMod(instr);
            state_.numbers -= 1;
            break;
        }
        const uint32_t a = numberSlot(state_.numbers - 2), b = numberSlot(state_.numbers - 1);
        loadF(lir::FR0, a);
        loadF(lir::FR1, b);
        callHelper(reinterpret_cast<void *>(fn.nn_n), LIR_ARGS2(F64, F64, F64));
        storeF(a, lir::FR0);
        state_.numbers -= 1;
        break;
    }
    case NativeShape::Number: {
        const uint32_t a = numberSlot(state_.numbers - 1);
        const auto general = [this, a, target = fn.n_n]() {
            loadF(lir::FR0, a);
            callHelper(reinterpret_cast<void *>(target), LIR_ARGS1(F64, F64));
            storeF(a, lir::FR0);
        };
        if (plan_.opcodeName(instr.a) == "operator_round") emitInlineRounding(Rounding::Round, a, general);
        else general();
        break;
    }
    case NativeShape::SpriteNumber: {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, sprite));
        callHelper(reinterpret_cast<void *>(fn.sprite_n), LIR_ARGS1(F64, P));
        storeF(numberSlot(state_.numbers), lir::FR0);
        state_.numbers += 1;
        break;
    }
    case NativeShape::And:
    case NativeShape::Or: {
        const uint32_t a = booleanSlot(state_.booleans - 2), b = booleanSlot(state_.booleans - 1);
        loadW(lir::R0, a);
        loadW(lir::R1, b);
        lir::emitOp2(c_, shape == NativeShape::And ? lir::AND : lir::OR, lir::R0, 0, lir::R0, 0, lir::R1, 0);
        storeW(a, lir::R0);
        state_.booleans -= 1;
        break;
    }
    case NativeShape::Not: {
        const uint32_t a = booleanSlot(state_.booleans - 1);
        loadW(lir::R0, a);
        lir::emitOp2(c_, lir::XOR, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
        storeW(a, lir::R0);
        break;
    }
    case NativeShape::BoolBool: {
        const uint32_t a = booleanSlot(state_.booleans - 2), b = booleanSlot(state_.booleans - 1);
        loadW(lir::R0, a);
        loadW(lir::R1, b);
        callHelper(reinterpret_cast<void *>(fn.bb_b), LIR_ARGS2(I32, I32, I32));
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::R0, 0);
        storeW(a, lir::R0);
        state_.booleans -= 1;
        break;
    }
    case NativeShape::BoolUnary: {
        const uint32_t a = booleanSlot(state_.booleans - 1);
        loadW(lir::R0, a);
        callHelper(reinterpret_cast<void *>(fn.b_b), LIR_ARGS1(I32, I32));
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::R0, 0);
        storeW(a, lir::R0);
        break;
    }
    case NativeShape::SpriteBoolean: {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, sprite));
        callHelper(reinterpret_cast<void *>(fn.sprite_b), LIR_ARGS1(I32, P));
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::R0, 0);
        storeW(booleanSlot(state_.booleans), lir::R0);
        state_.booleans += 1;
        break;
    }
    case NativeShape::VoidNone:
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, sprite));
        callHelper(reinterpret_cast<void *>(fn.voidFn), LIR_ARGS1V(P));
        break;
    case NativeShape::VoidColor:
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(fn.c_void));
        callHelper(reinterpret_cast<void *>(&Runtime::jitCallColorVoid), LIR_ARGS2V(P, P));
        break;
    case NativeShape::VoidNumber:
        if (emitInlineMotion(instr, shape)) {
            state_.numbers -= 1;
            break;
        }
        loadF(lir::FR0, numberSlot(state_.numbers - 1));
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, sprite));
        callHelper(reinterpret_cast<void *>(fn.n_void), LIR_ARGS2V(P, F64));
        state_.numbers -= 1;
        break;
    case NativeShape::VoidNumberNumber:
        if (emitInlineMotion(instr, shape)) {
            state_.numbers -= 2;
            break;
        }
        loadF(lir::FR0, numberSlot(state_.numbers - 2));
        loadF(lir::FR1, numberSlot(state_.numbers - 1));
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, sprite));
        callHelper(reinterpret_cast<void *>(fn.nn_void), LIR_ARGS3V(P, F64, F64));
        state_.numbers -= 2;
        break;
    case NativeShape::VoidValue: {
        const uint32_t depth = static_cast<uint32_t>(state_.values.size());
        ValueCallDescriptor &call = code_.valueCalls.emplace_back();
        call.fn = fn.v_void;
        call.itemPosition = depth - 1;
        call.item = describe(state_.values[depth - 1]);
        state_.values.pop_back();
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&call));
        callHelper(reinterpret_cast<void *>(&Runtime::jitCallValueVoid), LIR_ARGS2V(P, P));
        break;
    }
    case NativeShape::ValueBoolean: {
        const uint32_t depth = static_cast<uint32_t>(state_.values.size());
        ValueCallDescriptor &call = code_.valueCalls.emplace_back();
        call.fnBool = fn.v_b;
        call.itemPosition = depth - 1;
        call.item = describe(state_.values[depth - 1]);
        state_.values.pop_back();
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&call));
        callHelper(reinterpret_cast<void *>(&Runtime::jitCallValueBool), LIR_ARGS2(I32, P, P));
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::R0, 0);
        storeW(booleanSlot(state_.booleans), lir::R0);
        state_.booleans += 1;
        break;
    }
    case NativeShape::SpriteValueBool: {
        const uint32_t depth = static_cast<uint32_t>(state_.values.size());
        ValueCallDescriptor &call = code_.valueCalls.emplace_back();
        call.fnSpriteBool = fn.spriteV_b;
        call.itemPosition = depth - 1;
        call.item = describe(state_.values[depth - 1]);
        state_.values.pop_back();
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&call));
        callHelper(reinterpret_cast<void *>(&Runtime::jitCallSpriteValueBool), LIR_ARGS2(I32, P, P));
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::R0, 0);
        storeW(booleanSlot(state_.booleans), lir::R0);
        state_.booleans += 1;
        break;
    }
    case NativeShape::StringStringString: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        bool isJoin;
        {
            const auto &handlers = BlockExecutor::getPositionalHandlers();
            const auto joinHandler = handlers.find("operator_join");
            isJoin = joinHandler != handlers.end() && joinHandler->second.ss_s == fn.ss_s;
        }
        if (isJoin) {
            const BytecodeIndex pc = currentPc_;
            const auto &code = chunk_.instructions;
            if (pc + 2 < code.size() && code[pc + 1].op == BytecodeOp::ConvertStringToValue && code[pc + 2].op == BytecodeOp::LetterOf &&
                plan_.supported[pc + 1] && plan_.supported[pc + 2] && !analysis_.isBlockStart(pc + 1) && !analysis_.isBlockStart(pc + 2) && plan_.entryOf[pc + 1] < 0 && plan_.entryOf[pc + 2] < 0) {
                pendingJoinA_ = state_.strings[n - 2];
                pendingJoinB_ = state_.strings[n - 1];
                pendingJoinAPosition_ = n - 2;
                pendingJoinBPosition_ = n - 1;
                fusedJoinPc_ = pc + 2;
                state_.strings.pop_back();
                state_.strings.back().kind = StrEntry::Temp;
                break;
            }
        }
        StringOp &op = newStringOp(StringOp::CallStringString);
        op.fn = reinterpret_cast<void *>(fn.ss_s);
        op.join = isJoin;
        op.a = state_.strings[n - 2];
        op.aPosition = n - 2;
        op.b = state_.strings[n - 1];
        op.bPosition = n - 1;
        op.outPosition = n - 2;
        state_.strings.pop_back();
        if (const BytecodeIndex next = currentPc_ + 1; isJoin && canAbsorb(next, BytecodeOp::ConvertStringToValue) && !canAbsorb(next + 1, BytecodeOp::LengthOf)) {
            state_.strings.pop_back();
            op.kind = StringOp::JoinToValue;
            emitTextResult(op, StringOp::JoinToNumber, next);
            break;
        }
        state_.strings.back().kind = StrEntry::Temp;
        callStringOp(op);
        break;
    }
    case NativeShape::StringStringBool: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::CallStringStringBool);
        op.fn = reinterpret_cast<void *>(fn.ss_b);
        op.a = state_.strings[n - 2];
        op.aPosition = n - 2;
        op.b = state_.strings[n - 1];
        op.bPosition = n - 1;
        op.numberOut = booleanSlot(state_.booleans);
        state_.strings.pop_back();
        state_.strings.pop_back();
        state_.booleans++;
        if (plan_.opcodeName(instr.a) == "operator_contains") {
            emitContains(op);
            break;
        }
        callStringOp(op);
        break;
    }
    case NativeShape::StringNumber: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::CallStringNumber);
        op.fn = reinterpret_cast<void *>(fn.s_n);
        op.a = state_.strings[n - 1];
        op.aPosition = n - 1;
        op.numberOut = numberSlot(state_.numbers);
        state_.strings.pop_back();
        state_.numbers++;
        callStringOp(op);
        break;
    }
    case NativeShape::NumberStringString: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::CallNumberStringString);
        op.fn = reinterpret_cast<void *>(fn.ns_s);
        op.numberIn = numberSlot(state_.numbers - 1);
        op.a = state_.strings[n - 1];
        op.aPosition = n - 1;
        op.outPosition = n - 1;
        state_.numbers--;
        state_.strings.back().kind = StrEntry::Temp;
        callStringOp(op);
        break;
    }
    case NativeShape::SpriteStringNumber: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::CallSpriteStringNumber);
        op.fn = reinterpret_cast<void *>(fn.spriteS_n);
        op.a = state_.strings[n - 1];
        op.aPosition = n - 1;
        op.numberOut = numberSlot(state_.numbers);
        state_.strings.pop_back();
        state_.numbers++;
        callStringOp(op);
        break;
    }
    case NativeShape::SpriteStringBool: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::CallSpriteStringBool);
        op.fn = reinterpret_cast<void *>(fn.spriteS_b);
        op.a = state_.strings[n - 1];
        op.aPosition = n - 1;
        op.numberOut = booleanSlot(state_.booleans);
        state_.strings.pop_back();
        state_.booleans++;
        callStringOp(op);
        break;
    }
    case NativeShape::SpriteString: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::CallSpriteString);
        op.fn = reinterpret_cast<void *>(fn.sprite_s);
        op.outPosition = n;
        StrEntry entry;
        entry.kind = StrEntry::Temp;
        state_.strings.push_back(entry);
        callStringOp(op);
        break;
    }
    case NativeShape::SpriteStringStringValue: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        const uint32_t depth = static_cast<uint32_t>(state_.values.size());
        StringOp &op = newStringOp(StringOp::CallSpriteStringStringValue);
        op.fn = reinterpret_cast<void *>(fn.spriteSS_v);
        op.a = state_.strings[n - 2];
        op.aPosition = n - 2;
        op.b = state_.strings[n - 1];
        op.bPosition = n - 1;
        op.outPosition = depth;
        state_.strings.pop_back();
        state_.strings.pop_back();
        callStringOp(op);
        AbsValue v;
        v.kind = ValueEntry::Temp;
        state_.values.push_back(v);
        maxValues_ = std::max(maxValues_, depth + 1);
        break;
    }
    case NativeShape::VoidString: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::VoidString);
        op.fn = reinterpret_cast<void *>(fn.s_void);
        op.a = state_.strings[n - 1];
        op.aPosition = n - 1;
        state_.strings.pop_back();
        callStringOp(op);
        break;
    }
    case NativeShape::VoidStringNumber: {
        const uint32_t n = static_cast<uint32_t>(state_.strings.size());
        StringOp &op = newStringOp(StringOp::VoidStringNumber);
        op.fn = reinterpret_cast<void *>(fn.sn_void);
        op.a = state_.strings[n - 1];
        op.aPosition = n - 1;
        op.numberIn = numberSlot(state_.numbers - 1);
        state_.strings.pop_back();
        state_.numbers--;
        callStringOp(op);
        break;
    }
    case NativeShape::None:
        break;
    }
}

} // namespace BytecodeJitInternal

#endif
