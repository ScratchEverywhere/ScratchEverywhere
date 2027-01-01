#ifdef SE_JIT

#include "bytecode.hpp"
#include "jit_emitter.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

namespace BytecodeJitInternal {

namespace {

constexpr lir::Word field(size_t offset) { return static_cast<lir::Word>(offset); }

} // namespace

void Emitter::planCall(CallDescriptor &call) const {
    const std::vector<ValueEntry> &values = call.state->values;
    const uint32_t kept = call.values - call.argCount;
    if (call.calleeEntry >= code_.entries.size() || call.values < call.argCount) return;
    const EntryDescriptor &entry = code_.entries[call.calleeEntry];
    for (uint32_t j = 0; j < call.argCount; j++) {
        const bool booleanParameter = j < entry.valueKinds.size() && entry.valueKinds[j] == ValueEntry::Boolean;
        if (values[kept + j].kind == ValueEntry::Boolean || booleanParameter) call.argBoxed |= 1u << j;
    }
    const int32_t continuation = call.callPc + 1 < plan_.entryOf.size() ? plan_.entryOf[call.callPc + 1] : -1;
    if (continuation < 0 || entry.numbers != 0 || entry.booleans != 0 || entry.strings != 0 || entry.valueIsNumber.size() != call.argCount) return;
    for (uint32_t j = 0; j < call.argCount; j++)
        if (!entry.valueIsNumber[j] && !(((call.argBoxed >> j) & 1) != 0 && entry.valueKinds[j] == ValueEntry::Boolean)) return;
    const EntryDescriptor &after = code_.entries[continuation];
    if (after.numbers != call.numbers || after.booleans != call.booleans || after.strings != call.state->strings.size() || after.valueKinds.size() != kept + (call.wantsValue ? 1 : 0)) return;
    for (uint32_t i = 0; i < kept; i++) {
        const ValueEntry::Kind was = values[i].kind, will = static_cast<ValueEntry::Kind>(after.valueKinds[i]);
        const bool stored = will == ValueEntry::Opaque || will == ValueEntry::Like;
        if (was == ValueEntry::Opaque || was == ValueEntry::Like ? !stored : !((was == ValueEntry::Number || was == ValueEntry::Boolean) && will == was)) return;
    }
    call.lean = true;
    call.continuation = continuation;
    call.resultNumber = !call.wantsValue || after.valueKinds[kept] == ValueEntry::Number;
}

bool Emitter::runsWithoutRefresh(BytecodeIndex pc) const {
    const int procedure = analysis_.procedureAt(pc);
    return procedure >= 0 && static_cast<size_t>(procedure) < chunk_.procedures.size() && chunk_.procedures[procedure].runWithoutScreenRefresh;
}

bool Emitter::hasArguments(BytecodeIndex pc) const {
    const int procedure = analysis_.procedureAt(pc);
    return procedure >= 0 && static_cast<size_t>(procedure) < chunk_.procedures.size() && chunk_.procedures[procedure].argCount > 0;
}

void Emitter::shareRestore(CallDescriptor &call) {
    const auto [shared, fresh] = restoreAt_.try_emplace(call.callPc, static_cast<uint32_t>(restores_.size()));
    if (fresh) restores_.push_back(&call);
    const CallDescriptor &like = *restores_[shared->second];
    if (like.numbers == call.numbers && like.booleans == call.booleans && like.values == call.values) call.restore = static_cast<int32_t>(plan_.entryPcs.size() + shared->second);
}

void Emitter::emitSlowCall(const CallDescriptor &call, BytecodeJitIR::BlockId target) {
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&call));
    callHelper(reinterpret_cast<void *>(&Runtime::jitCall), LIR_ARGS2(W, P, P));
    lir::Jump *native = lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
    leaveJumps_.push_back(lir::emitJump(c_, lir::JUMP));
    lir::setLabel(native, lir::emitLabel(c_));
    pending_.push_back({lir::emitJump(c_, lir::JUMP), target});
}

void Emitter::emitNativeCall(const CallDescriptor &call, BytecodeIndex target, std::vector<lir::Jump *> &slow) {
    const uint32_t n = call.numbers, b = call.booleans, v = call.values, argc = call.argCount;
    const uint32_t kept = v - argc;
    const uint32_t need = n + b + v;
    const bool alreadyWarp = runsWithoutRefresh(call.callPc);
    const auto load32 = [&](lir::Int reg, size_t offset) { lir::emitOp1(c_, lir::MOV_U32, reg, 0, lir::MEM1(lir::S0), field(offset)); };
    const auto store32 = [&](size_t offset, lir::Int reg) { lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offset), reg, 0); };
    const auto orBits = [&](lir::Int into, lir::Word bits) { lir::emitOp2(c_, lir::OR, into, 0, into, 0, lir::IMM, bits); };

    emitSpill();
    if (call.recursive && !call.procWarp && !alreadyWarp) {
        load32(lir::R0, offsetof(Context, warp));
        slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    }
    load32(lir::R0, offsetof(Context, lazyDepth));
    load32(lir::R1, offsetof(Context, depthLimit));
    slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R0, 0, lir::R1, 0));
    load32(lir::R0, offsetof(Context, stringExcess));
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0));
    load32(lir::R0, offsetof(Context, saveTop));
    lir::emitOp2(c_, lir::ADD, lir::R0, 0, lir::R0, 0, lir::IMM, need);
    load32(lir::R1, offsetof(Context, saveCap));
    slow.push_back(lir::emitCmp(c_, lir::GREATER, lir::R0, 0, lir::R1, 0));

    std::map<int, uint32_t> passed;
    bool computed = false;
    for (const CallCheck &check : call.checks) {
        if (check.index < kept || check.kind == ValueEntry::Opaque || check.kind == ValueEntry::Like) continue;
        computed = true;
        if (check.kind == ValueEntry::Argument) passed[static_cast<int>(check.index - kept) - static_cast<int>(check.constant)] |= 1u << check.constant;
    }
    if (computed) {
        lir::emitOp1(c_, lir::MOV, lir::R3, 0, lir::IMM, static_cast<lir::Word>(call.argNumbers));
        lir::emitOp1(c_, lir::MOV, lir::R4, 0, lir::IMM, static_cast<lir::Word>(call.argPlain));
    }
    for (const auto &[from, into] : {std::pair<size_t, lir::Int>{offsetof(Context, argNumbers), lir::R3}, {offsetof(Context, argPlain), lir::R4}}) {
        if (passed.empty()) break;
        load32(lir::R1, from);
        for (const auto &[shift, mask] : passed) {
            lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R1, 0, lir::IMM, static_cast<lir::Word>(mask));
            if (shift != 0) lir::emitOp2(c_, shift > 0 ? lir::SHL : lir::LSHR, lir::R0, 0, lir::R0, 0, lir::IMM, shift > 0 ? shift : -shift);
            lir::emitOp2(c_, lir::OR, into, 0, into, 0, lir::R0, 0);
        }
    }
    for (const CallCheck &check : call.checks) {
        if (check.index < kept) continue;
        const uint32_t bit = check.index - kept;
        if (check.kind == ValueEntry::Temp) {
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::tempLazy[check.index]));
            lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R0), 0);
            slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
            orBits(lir::R3, 1 << bit);
            lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
            if (bit != 0) lir::emitOp2(c_, lir::SHL, lir::R0, 0, lir::R0, 0, lir::IMM, bit);
            lir::emitOp2(c_, lir::OR, lir::R4, 0, lir::R4, 0, lir::R0, 0);
        } else if (check.kind == ValueEntry::VarValue) {
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), dirtyOffset(check.constant));
            lir::emitOp2(c_, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, Dirty::RawNumber);
            lir::Jump *plain = lir::emitCmp(c_, lir::LESS_EQUAL, lir::R0, 0, lir::IMM, 1);
            lir::Jump *constantKind = lir::emitCmp(c_, lir::SIG_GREATER_EQUAL, lir::R0, 0, lir::IMM, Dirty::Constant - Dirty::RawNumber);
            slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, Dirty::Untouched - Dirty::RawNumber));
            lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::S0), field(offsetof(Context, numericTagged)) + static_cast<lir::Word>(check.constant));
            slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 1));
            lir::Jump *tagged = lir::emitJump(c_, lir::JUMP);
            lir::setLabel(constantKind, lir::emitLabel(c_));
            lir::emitOp2(c_, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, Dirty::Constant - Dirty::RawNumber);
            lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(code_.constantNumberKind.data()));
            lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM2(lir::R1, lir::R0), 0);
            slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R0, 0, lir::IMM, 2));
            lir::Jump *typed = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
            lir::setLabel(plain, lir::emitLabel(c_));
            orBits(lir::R4, 1 << bit);
            lir::Label *usable = lir::emitLabel(c_);
            lir::setLabel(tagged, usable);
            lir::setLabel(typed, usable);
            orBits(lir::R3, 1 << bit);
        }
    }

    load32(lir::R1, offsetof(Context, saveTop));
    if (need > 0) {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), field(offsetof(Context, savePtr)));
        lir::emitOp2(c_, lir::SHL, lir::R2, 0, lir::R1, 0, lir::IMM, 3);
        lir::emitOp2(c_, lir::ADD, lir::R0, 0, lir::R0, 0, lir::R2, 0);
    }
    for (uint32_t i = 0; i < need; i++) {
        loadF(lir::FR0, i < n ? i : i < n + b ? booleanSlot(i - n) : valueSlot(i - n - b));
        lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R0), static_cast<lir::Word>(i) * 8, lir::FR0, 0);
    }

    load32(lir::R0, offsetof(Context, nativeDepth));
    lir::emitOp2(c_, lir::SHL, lir::R2, 0, lir::R0, 0, lir::IMM, Runtime::frameShift);
    lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, reinterpret_cast<lir::Word>(Runtime::frames));
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R2), field(offsetof(Runtime::NativeFrame, call)), lir::IMM, reinterpret_cast<lir::Word>(&call));
    lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R2), field(offsetof(Runtime::NativeFrame, saveTop)), lir::R1, 0);
    if (need > 0) {
        lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R1, 0, lir::IMM, need);
        store32(offsetof(Context, saveTop), lir::R1);
    }
    lir::emitOp2(c_, lir::ADD, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
    store32(offsetof(Context, nativeDepth), lir::R0);
    if (alreadyWarp || (call.recursive && !call.procWarp)) {
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R2), field(offsetof(Runtime::NativeFrame, flags)), lir::IMM, Runtime::lazyFlag | Runtime::previousWarpFlag);
    } else {
        load32(lir::R0, offsetof(Context, warp));
        lir::emitOp2(c_, lir::SHL, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
        lir::emitOp2(c_, lir::OR, lir::R0, 0, lir::R0, 0, lir::IMM, Runtime::lazyFlag);
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R2), field(offsetof(Runtime::NativeFrame, flags)), lir::R0, 0);
    }
    if (call.procWarp && !alreadyWarp) {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), field(offsetof(Context, threadWarp)));
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), 0, lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offsetof(Context, warp)), lir::IMM, 1);
    }
    for (const auto &[from, to] : {std::pair<size_t, size_t>{offsetof(Context, argNumbers), offsetof(Runtime::NativeFrame, callerNumbers)}, {offsetof(Context, argPlain), offsetof(Runtime::NativeFrame, callerPlain)}}) {
        if (!hasArguments(call.callPc)) break;
        load32(lir::R0, from);
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R2), field(to), lir::R0, 0);
    }
    if (computed) {
        store32(offsetof(Context, argNumbers), lir::R3);
        store32(offsetof(Context, argPlain), lir::R4);
    } else if (argc > 0) {
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offsetof(Context, argNumbers)), lir::IMM, static_cast<lir::Word>(call.argNumbers));
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offsetof(Context, argPlain)), lir::IMM, static_cast<lir::Word>(call.argPlain));
    }

    if (argc > 0) lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offsetof(Context, argTexts)), lir::IMM, 0);

    const auto advance = [&](size_t offset, uint32_t by) {
        if (by == 0) return;
        load32(lir::R0, offset);
        lir::emitOp2(c_, lir::ADD, lir::R0, 0, lir::R0, 0, lir::IMM, by);
        store32(offset, lir::R0);
    };
    advance(offsetof(Context, lazyDepth), 1);
    advance(offsetof(Context, numberBase), n);
    advance(offsetof(Context, booleanBase), b);
    advance(offsetof(Context, valueBase), kept);

    if (!alreadyWarp) {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), field(offsetof(Context, pendingRecursive)));
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R0), 0, lir::IMM, -1);
    }
    if (kept > 0) {
        for (uint32_t i = 0; i < argc; i++) {
            loadF(lir::FR0, valueSlot(kept + i));
            storeF(valueSlot(i), lir::FR0);
        }
        emitSpill();
    }
    pending_.push_back({lir::emitJump(c_, lir::JUMP), labelFor(target)});
}

void Emitter::emitNativeReturn(const ReturnDescriptor &ret, std::vector<lir::Jump *> &slow) {
    const auto load32 = [&](lir::Int reg, size_t offset) { lir::emitOp1(c_, lir::MOV_U32, reg, 0, lir::MEM1(lir::S0), field(offset)); };
    const auto store32 = [&](size_t offset, lir::Int reg) { lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offset), reg, 0); };

    emitSpill();
    load32(lir::R0, offsetof(Context, lazyDepth));
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    load32(lir::R1, offsetof(Context, nativeDepth));
    lir::emitOp2(c_, lir::SUB, lir::R1, 0, lir::R1, 0, lir::IMM, 1);
    lir::emitOp2(c_, lir::SHL, lir::R4, 0, lir::R1, 0, lir::IMM, Runtime::frameShift);
    lir::emitOp2(c_, lir::ADD, lir::R4, 0, lir::R4, 0, lir::IMM, reinterpret_cast<lir::Word>(Runtime::frames));
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R4), field(offsetof(Runtime::NativeFrame, call)));
    if (ret.resultMode == 2) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R3, 0, lir::MEM1(lir::R2), field(offsetof(CallDescriptor, wantsValue)));
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R3, 0, lir::IMM, 0));
    }
    lir::emitOp1(c_, lir::MOV_S32, lir::R2, 0, lir::MEM1(lir::R2), field(offsetof(CallDescriptor, restore)));
    slow.push_back(lir::emitCmp(c_, lir::SIG_LESS, lir::R2, 0, lir::IMM, 0));
    if (ret.resultMode == 1) loadF(lir::FR1, valueSlot(ret.resultPosition));
    else lir::emitFSet64(c_, lir::FR1, 0.0);

    store32(offsetof(Context, nativeDepth), lir::R1);
    lir::emitOp2(c_, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
    store32(offsetof(Context, lazyDepth), lir::R0);
    lir::emitOp1(c_, lir::MOV_U32, lir::R3, 0, lir::MEM1(lir::R4), field(offsetof(Runtime::NativeFrame, saveTop)));
    store32(offsetof(Context, saveTop), lir::R3);
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(code_.entryTable.data()));
    lir::emitIJump(c_, lir::JUMP, lir::MEM2(lir::R1, lir::R2), lir::WORD_SHIFT);
}

void Emitter::emitCallRestore(const CallDescriptor &call, lir::Label *continuation) {
    const uint32_t n = call.numbers, b = call.booleans, kept = call.values - call.argCount;
    const auto store32 = [&](size_t offset, lir::Int reg) { lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offset), reg, 0); };

    if (n + b + kept > 0) {
        lir::emitOp2(c_, lir::SHL, lir::R3, 0, lir::R3, 0, lir::IMM, 3);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::S0), field(offsetof(Context, savePtr)));
        lir::emitOp2(c_, lir::ADD, lir::R3, 0, lir::R3, 0, lir::R1, 0);
    }
    for (uint32_t i = 0; i < n + b + kept; i++) {
        lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R3), static_cast<lir::Word>(i) * 8);
        storeF(i < n ? i : i < n + b ? booleanSlot(i - n) : valueSlot(i - n - b), lir::FR0);
    }
    if (call.wantsValue) storeF(valueSlot(kept), lir::FR1);

    const auto retreat = [&](size_t offset, uint32_t by) {
        if (by == 0) return;
        lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::S0), field(offset));
        lir::emitOp2(c_, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, by);
        store32(offset, lir::R0);
    };
    retreat(offsetof(Context, numberBase), n);
    retreat(offsetof(Context, booleanBase), b);
    retreat(offsetof(Context, valueBase), kept);
    if (hasArguments(call.callPc)) {
        lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R4), field(offsetof(Runtime::NativeFrame, callerNumbers)));
        store32(offsetof(Context, argNumbers), lir::R0);
        lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R4), field(offsetof(Runtime::NativeFrame, callerPlain)));
        store32(offsetof(Context, argPlain), lir::R0);
        lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), field(offsetof(Context, argTexts)), lir::IMM, 0);
    }
    if (call.procWarp && !runsWithoutRefresh(call.callPc)) {
        lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R4), field(offsetof(Runtime::NativeFrame, flags)));
        lir::emitOp2(c_, lir::LSHR, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
        lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::S0), field(offsetof(Context, threadWarp)));
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), 0, lir::R0, 0);
        store32(offsetof(Context, warp), lir::R0);
    }
    lir::setLabel(lir::emitJump(c_, lir::JUMP), continuation);
}

} // namespace BytecodeJitInternal

#endif
