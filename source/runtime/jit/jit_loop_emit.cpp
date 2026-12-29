#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "jit_emitter.hpp"
#include "jit_loop.hpp"
#include "jit_runtime.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace BytecodeJitInternal {

namespace IR = BytecodeJitIR;

namespace {

constexpr uint32_t maxExits = 128;

} // namespace

void LoopCompiler::addCold(std::function<void()> code) {
    e_.addCold([this, code = std::move(code), restart = restart_, position = position_, block = block_]() {
        restart_ = restart;
        position_ = position;
        block_ = block;
        code();
    });
}

void LoopCompiler::stateAtExit(AbsState &state) const {
    e_.stateFromBlockParameters(head_, state);
    if (counted_) state.values.back().kind = ValueEntry::Number;
}

LoopCompiler::Operand LoopCompiler::operand(const Num &value, lir::Int scratch) {
    if (value.kind == Num::Home && homes_[value.index].reg == 0) return {lir::MEM1(lir::S0), Emitter::slotOffset(homes_[value.index].slot)};
    if (value.kind == Num::Constant) {
        for (const Literal &known : literals_)
            if (known.reg != 0 && std::memcmp(&known.value, &value.value, sizeof(double)) == 0) return {known.reg, 0};
        if (const int pool = e_.poolIndex(value.value); pool >= 0) return {lir::MEM1(lir::S0), Emitter::poolOffset(pool)};
    }
    return {inRegister(value, scratch), 0};
}

lir::Int LoopCompiler::inRegister(const Num &value, lir::Int scratch) {
    if (value.kind == Num::Temp) return temps_[value.index].reg;
    if (value.kind == Num::Home && homes_[value.index].reg != 0) return homes_[value.index].reg;
    if (value.kind == Num::Constant) {
        for (const Literal &known : literals_)
            if (known.reg != 0 && std::memcmp(&known.value, &value.value, sizeof(double)) == 0) return known.reg;
        lir::emitFSet64(e_.c_, scratch, value.value);
        return scratch;
    }
    lir::emitFOp1(e_.c_, lir::MOV_F64, scratch, 0, lir::MEM1(lir::S0), Emitter::slotOffset(homes_[value.index].slot));
    return scratch;
}

void LoopCompiler::requireOrdered(const Num &value) {
    if (!value.maybeNaN || value.kind != Num::Temp || temps_[value.index].checkedIn == block_) return;
    const lir::Int reg = temps_[value.index].reg;
    exitOn(lir::emitFCmp(e_.c_, lir::UNORDERED, reg, 0, reg, 0));
    if (!atEnd_) temps_[value.index].checkedIn = block_;
}

void LoopCompiler::emitCall(void *function, lir::Int signature) {
    lir::Builder *c = e_.c_;
    std::vector<lir::Int> floats = liveFloats_;
    for (const Temp &temp : temps_)
        if (temp.def < position_ && temp.last > position_) floats.push_back(temp.reg);
    const auto floatHome = [](lir::Int reg) { return static_cast<lir::Word>(offsetof(Context, loopFloats)) + static_cast<lir::Word>(reg - lir::FR0) * 8; };
    const auto wordHome = [](lir::Int reg) { return static_cast<lir::Word>(offsetof(Context, loopWords)) + static_cast<lir::Word>(reg - lir::R0) * static_cast<lir::Word>(sizeof(intptr_t)); };
    for (const lir::Int reg : floats)
        lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), floatHome(reg), reg, 0);
    for (const lir::Int reg : liveWords_)
        lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), wordHome(reg), reg, 0);
    lir::emitICall(c, lir::CALL, signature, lir::IMM, reinterpret_cast<lir::Word>(function));
    if (e_.poisonPins_) {
        for (const lir::Int reg : floats)
            lir::emitFSet64(c, reg, -123456.789);
        for (const lir::Int reg : liveWords_)
            lir::emitOp1(c, lir::MOV, reg, 0, lir::IMM, 0x10);
    }
    for (const lir::Int reg : floats)
        lir::emitFOp1(c, lir::MOV_F64, reg, 0, lir::MEM1(lir::S0), floatHome(reg));
    for (const lir::Int reg : liveWords_)
        lir::emitOp1(c, lir::MOV, reg, 0, lir::MEM1(lir::S0), wordHome(reg));
}

void LoopCompiler::emitLoad() {
    lir::Builder *c = e_.c_;
    for (const ListUse &list : lists_)
        e_.emitHoistLoad(static_cast<int64_t>(list.list), {list.base, list.count, list.baseOffset, list.countOffset});
    for (const Home &home : homes_)
        if (home.reg != 0) lir::emitFOp1(c, lir::MOV_F64, home.reg, 0, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot));
    for (const Literal &constant : literals_)
        if (constant.reg != 0) lir::emitFSet64(c, constant.reg, constant.value);
    for (size_t i = 0; i < homes_.size(); i++) {
        const Home &home = homes_[i];
        const bool check = words_[i].whole && home.read;
        if (home.word == 0 && !check) continue;
        const lir::Int word = home.word != 0 ? home.word : lir::R0;
        Num value;
        value.kind = Num::Home;
        value.index = static_cast<uint32_t>(i);
        const lir::Int from = inRegister(value, lir::FR0);
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, word, 0, from, 0);
        if (!check) continue;
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, word, 0);
        decline_.push_back(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, from, 0, lir::FR1, 0));
        lir::emitOp2(c, lir::ADD, lir::R0, 0, word, 0, lir::IMM, 0x40000000);
        decline_.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R0, 0, lir::IMM, 0x7FFFFFFF));
    }
}

void LoopCompiler::emitWord(const Home &home, const Num *value) {
    if (home.word == 0) return;
    lir::Builder *c = e_.c_;
    uint32_t source;
    int64_t offset;
    if (value != nullptr && value->kind == Num::Constant && std::fabs(value->value) < 1073741824.0) {
        lir::emitOp1(c, lir::MOV, home.word, 0, lir::IMM, static_cast<lir::Word>(value->value));
        return;
    }
    if (value != nullptr && wordForm(*value, source, offset) && homes_[source].word != 0) {
        const lir::Int from = homes_[source].word;
        if (offset != 0) lir::emitOp2(c, lir::ADD, home.word, 0, from, 0, lir::IMM, static_cast<lir::Word>(offset));
        else if (from != home.word) lir::emitOp1(c, lir::MOV, home.word, 0, from, 0);
        return;
    }
    const lir::Int at = home.reg != 0 ? home.reg : lir::MEM1(lir::S0);
    lir::emitFOp1(c, lir::CONV_SW_FROM_F64, home.word, 0, at, home.reg != 0 ? 0 : Emitter::slotOffset(home.slot));
}

void LoopCompiler::emitFlush(bool withCounter) {
    lir::Builder *c = e_.c_;
    for (const Home &home : homes_)
        if (home.written && home.reg != 0) lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot), home.reg, 0);
    if (counted_ && withCounter) {
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR0, 0, counter_, 0);
        lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(counterSlot_), lir::FR0, 0);
    }
}

void LoopCompiler::emitCount(lir::Word change) {
    lir::Builder *c = e_.c_;
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(exitCount_));
    lir::emitOp1(c, lir::MOV_U32, lir::R2, 0, lir::MEM1(lir::R0), 0);
    lir::Jump *none = change < 0 ? lir::emitCmp(c, lir::EQUAL, lir::R2, 0, lir::IMM, 0) : nullptr;
    lir::emitOp2(c, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, change);
    lir::emitOp1(c, lir::MOV32, lir::MEM1(lir::R0), 0, lir::R2, 0);
    if (none != nullptr) lir::setLabel(none, lir::emitLabel(c));
}

void LoopCompiler::emitRetry() {
    emitCount(2);
    lir::emitOp1(e_.c_, lir::MOV32, lir::S2, 0, lir::IMM, 1);
}

void LoopCompiler::emitEntry() {
    lir::Builder *c = e_.c_;
    lir::Jump *used = nullptr;
    lir::Label *resume = nullptr;
    if (forcedExitEvery() == 0) {
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(exitCount_));
        lir::emitOp1(c, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R0), 0);
        used = lir::emitCmp(c, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
        resume = lir::emitLabel(c);
        e_.addCold([this, c, used, resume]() {
            lir::setLabel(used, lir::emitLabel(c));
            lir::setLabel(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R0, 0, lir::IMM, maxExits), normal);
            emitCount(-1);
            lir::setLabel(lir::emitJump(c, lir::JUMP), resume);
        });
    }
    if (needsWarp_) {
        lir::emitOp1(c, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::S0), Emitter::warpOffset());
        decline_.push_back(lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    }
    const std::vector<IR::ValueId> &params = e_.hir_.function.blocks[blocks_[0]].params;
    for (const Home &home : homes_) {
        if (!home.read) continue;
        const lir::Word request = static_cast<lir::Word>((home.variable >= 0 ? home.variable : home.argument) * 2 + (home.exact ? 1 : 0));
        const auto ask = [this, c, request](void *helper) {
            lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
            lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, request);
            lir::emitICall(c, lir::CALL, LIR_ARGS2(W, P, W), lir::IMM, reinterpret_cast<lir::Word>(helper));
            decline_.push_back(lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
        };
        if (home.variable < 0) {
            if (e_.hir_.function.values[params[home.argument]].kind != BytecodeValueType::Number) ask(reinterpret_cast<void *>(&Runtime::jitLoopArgument));
            lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot));
            decline_.push_back(lir::emitFCmp(c, lir::UNORDERED, lir::FR0, 0, lir::FR0, 0));
            continue;
        }
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), Emitter::dirtyOffset(static_cast<uint32_t>(home.variable)));
        lir::emitOp2(c, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, Dirty::RawNumber);
        lir::Jump *other = lir::emitCmp(c, lir::GREATER, lir::R0, 0, lir::IMM, 1);
        lir::Label *back = lir::emitLabel(c);
        lir::Label **normalAt = &normal;
        e_.addCold([this, c, other, back, request, normalAt]() {
            lir::setLabel(other, lir::emitLabel(c));
            lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
            lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, request);
            lir::emitICall(c, lir::CALL, LIR_ARGS2(W, P, W), lir::IMM, reinterpret_cast<lir::Word>(&Runtime::jitLoopVariable));
            lir::setLabel(lir::emitCmp(c, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0), back);
            emitRetry();
            lir::setLabel(lir::emitJump(c, lir::JUMP), *normalAt);
        });
    }
    if (counted_) {
        lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::S0), Emitter::slotOffset(counterSlot_));
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, counter_, 0, lir::FR0, 0);
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, counter_, 0);
        decline_.push_back(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, lir::FR0, 0, lir::FR1, 0));
    }
    emitLoad();
}

void LoopCompiler::emitForcedExit() {
    if (forcedExitEvery() == 0) return;
    static uint8_t arrivals[4096];
    static uint32_t next = 0;
    lir::Builder *c = e_.c_;
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&arrivals[next++ % 4096]));
    lir::emitOp1(c, lir::MOV_U8, lir::R1, 0, lir::MEM1(lir::R0), 0);
    lir::emitOp2(c, lir::ADD, lir::R1, 0, lir::R1, 0, lir::IMM, 1);
    lir::Jump *notYet = lir::emitCmp(c, lir::NOT_EQUAL, lir::R1, 0, lir::IMM, forcedExitEvery());
    lir::emitOp1(c, lir::MOV_U8, lir::MEM1(lir::R0), 0, lir::IMM, 0);
    exitOn(lir::emitJump(c, lir::JUMP));
    lir::setLabel(notYet, lir::emitLabel(c));
    lir::emitOp1(c, lir::MOV_U8, lir::MEM1(lir::R0), 0, lir::R1, 0);
}

void LoopCompiler::emitAddress(const Num &index, const ListUse &list, std::vector<lir::Jump *> &outside) {
    lir::Builder *c = e_.c_;
    const Runtime::ListLayout &layout = Runtime::listLayout();
    uint32_t home;
    int64_t offset;
    if (wordForm(index, home, offset) && homes_[home].word != 0) {
        lir::Int position = homes_[home].word;
        if (offset != 1) {
            lir::emitOp2(c, lir::ADD, lir::R2, 0, position, 0, lir::IMM, static_cast<lir::Word>(offset - 1));
            position = lir::R2;
        }
        outside.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, position, 0, list.count, list.countOffset));
        lir::emitOp2(c, lir::SHL, lir::R2, 0, position, 0, lir::IMM, layout.valueShift);
        lir::emitOp2(c, lir::ADD, lir::R1, 0, lir::R2, 0, list.base, list.baseOffset);
        return;
    }
    if (index.kind == Num::Constant) {
        const bool usable = std::fabs(index.value) < 1073741824.0;
        lir::emitOp1(c, lir::MOV, lir::R2, 0, lir::IMM, usable ? static_cast<lir::Word>(index.value) - 1 : -1);
    } else {
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, lir::R2, 0, inRegister(index, lir::FR0), 0);
        lir::emitOp2(c, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, 1);
    }
    outside.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R2, 0, list.count, list.countOffset));
    lir::emitOp2(c, lir::SHL, lir::R2, 0, lir::R2, 0, lir::IMM, layout.valueShift);
    lir::emitOp2(c, lir::ADD, lir::R1, 0, lir::R2, 0, list.base, list.baseOffset);
}

void LoopCompiler::emitItem(const IR::Instr &instr) {
    lir::Builder *c = e_.c_;
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const ItemUse how = temps_[number(instr.results[0]).index].item;
    const lir::Int out = resultRegister(instr);
    std::vector<lir::Jump *> outside;
    emitAddress(number(instr.args[0]), lists_[listFor(instr.a)], outside);
    lir::Jump *other;
    if (how == ItemUse::Plain) {
        lir::emitOp1(c, lir::MOV_U16, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        other = lir::emitCmp(c, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, bigEndian ? layout.numberTag << 8 : layout.numberTag);
    } else {
        lir::emitOp1(c, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        other = lir::emitCmp(c, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag);
    }
    if (how != ItemUse::Convert) {
        exitOn(other);
        for (lir::Jump *jump : outside)
            exitOn(jump);
        lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::MEM1(lir::R1), layout.number);
        return;
    }
    lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::MEM1(lir::R1), layout.number);
    lir::Label *done = lir::emitLabel(c);
    addCold([this, c, outside, other, done, out, &layout]() {
        lir::Label *empty = lir::emitLabel(c);
        for (lir::Jump *jump : outside)
            lir::setLabel(jump, empty);
        lir::emitFSet64(c, out, 0.0);
        lir::setLabel(lir::emitJump(c, lir::JUMP), done);
        lir::setLabel(other, lir::emitLabel(c));
        exitOn(lir::emitCmp(c, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.stringTag));
        lir::emitOp1(c, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
        emitCall(reinterpret_cast<void *>(&Runtime::jitStringIdNumber), LIR_ARGS1(F64, W));
        lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::FR0, 0);
        lir::setLabel(lir::emitJump(c, lir::JUMP), done);
    });
}

void LoopCompiler::emitReplace(const IR::Instr &instr) {
    lir::Builder *c = e_.c_;
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const Num item = number(instr.args[0]);
    requireOrdered(item);
    const lir::Int value = inRegister(item, lir::FR1);
    std::vector<lir::Jump *> outside;
    emitAddress(number(instr.args[1]), lists_[listFor(instr.a)], outside);
    lir::emitOp1(c, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
    lir::Jump *text = lir::emitCmp(c, lir::EQUAL, lir::R2, 0, lir::IMM, layout.stringTag);
    const lir::Word flags = item.typed ? layout.typedFlags : 0;
    lir::emitOp1(c, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::IMM, bigEndian ? ((layout.numberTag << 8) | flags) : (layout.numberTag | (flags << 8)));
    lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::R1), layout.number, value, 0);
    lir::Label *done = lir::emitLabel(c);
    for (lir::Jump *jump : outside)
        lir::setLabel(jump, done);
    if (item.typed) {
        exitOn(text);
        return;
    }
    addCold([this, c, text, value, done]() {
        lir::setLabel(text, lir::emitLabel(c));
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::R1, 0);
        lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, value, 0);
        emitCall(reinterpret_cast<void *>(&Runtime::jitLoopReplaceText), LIR_ARGS2V(P, F64));
        lir::setLabel(lir::emitJump(c, lir::JUMP), done);
    });
}

void LoopCompiler::emitRounding(lir::Int out, int kind, std::function<void()> general) {
    lir::Builder *c = e_.c_;
    lir::Jump *unrepresentable;
    if constexpr (lir::floatToWordOverflowsToMinimum) {
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
        unrepresentable = lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, static_cast<lir::Word>(static_cast<lir::UWord>(1) << (sizeof(lir::Word) * 8 - 1)));
    } else {
        lir::emitFOp1(c, lir::ABS_F64, lir::FR1, 0, lir::FR0, 0);
        lir::emitFSet64(c, lir::FR2, 4503599627370496.0);
        unrepresentable = lir::emitFCmp(c, lir::UNORDERED_OR_GREATER_EQUAL, lir::FR1, 0, lir::FR2, 0);
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
    }
    lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, lir::R0, 0);
    const bool up = kind == static_cast<int>(Emitter::Rounding::Ceiling);
    lir::Jump *exact = lir::emitFCmp(c, up ? lir::ORDERED_GREATER_EQUAL : lir::ORDERED_LESS_EQUAL, lir::FR1, 0, lir::FR0, 0);
    lir::emitFSet64(c, lir::FR2, 1.0);
    lir::emitFOp2(c, up ? lir::ADD_F64 : lir::SUB_F64, lir::FR1, 0, lir::FR1, 0, lir::FR2, 0);
    lir::setLabel(exact, lir::emitLabel(c));
    if (kind == static_cast<int>(Emitter::Rounding::Round)) {
        lir::emitFOp2(c, lir::SUB_F64, lir::FR2, 0, lir::FR0, 0, lir::FR1, 0);
        lir::emitFSet64(c, lir::FR3, 0.5);
        lir::Jump *down = lir::emitFCmp(c, lir::ORDERED_LESS, lir::FR2, 0, lir::FR3, 0);
        lir::emitFSet64(c, lir::FR2, 1.0);
        lir::emitFOp2(c, lir::ADD_F64, lir::FR1, 0, lir::FR1, 0, lir::FR2, 0);
        lir::setLabel(down, lir::emitLabel(c));
    }
    lir::emitFSet64(c, lir::FR2, 0.0);
    lir::Jump *zero = lir::emitFCmp(c, lir::ORDERED_EQUAL, lir::FR1, 0, lir::FR2, 0);
    lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::FR1, 0);
    lir::Label *done = lir::emitLabel(c);
    addCold([this, c, unrepresentable, zero, done, out, general]() {
        lir::Label *here = lir::emitLabel(c);
        lir::setLabel(unrepresentable, here);
        lir::setLabel(zero, here);
        general();
        lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::FR0, 0);
        lir::setLabel(lir::emitJump(c, lir::JUMP), done);
    });
}

void LoopCompiler::emitMod(const IR::Instr &instr, lir::Int out) {
    lir::Builder *c = e_.c_;
    const Num left = number(instr.args[0]), right = number(instr.args[1]);
    requireOrdered(left);
    requireOrdered(right);
    void *general = reinterpret_cast<void *>(e_.link_.positional[e_.chunk_.instructions[instr.pc].a].nn_n);
    lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, inRegister(left, lir::FR0), 0);
    lir::emitFOp1(c, lir::MOV_F64, lir::FR1, 0, inRegister(right, lir::FR1), 0);
    std::vector<lir::Jump *> slow;
    lir::emitFOp1(c, lir::CONV_S32_FROM_F64, lir::R0, 0, lir::FR0, 0);
    lir::emitFOp1(c, lir::CONV_F64_FROM_S32, lir::FR2, 0, lir::R0, 0);
    slow.push_back(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, lir::FR0, 0, lir::FR2, 0));
    double divisor;
    if (constantDivisor(instr, divisor) && divisor > 0) {
        const uint64_t d = static_cast<uint64_t>(divisor);
        lir::emitOp1(c, lir::MOV_S32, lir::R0, 0, lir::R0, 0);
        slow.push_back(lir::emitCmp(c, lir::SIG_LESS_EQUAL, lir::R0, 0, lir::IMM, 0));
        lir::emitOp1(c, lir::MOV_U32, lir::R1, 0, lir::R0, 0);
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(UINT64_C(0xFFFFFFFFFFFFFFFF) / d + 1));
        lir::emitOp0(c, lir::LMUL_UW);
        lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, static_cast<lir::Word>(d));
        lir::emitOp0(c, lir::LMUL_UW);
        lir::emitFOp1(c, lir::CONV_F64_FROM_S32, out, 0, lir::R1, 0);
    } else {
        lir::emitFOp1(c, lir::CONV_S32_FROM_F64, lir::R1, 0, lir::FR1, 0);
        lir::emitFOp1(c, lir::CONV_F64_FROM_S32, lir::FR2, 0, lir::R1, 0);
        slow.push_back(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, lir::FR1, 0, lir::FR2, 0));
        slow.push_back(lir::emitCmp(c, lir::EQUAL | lir::OP32, lir::R1, 0, lir::IMM, 0));
        slow.push_back(lir::emitCmp(c, lir::EQUAL | lir::OP32, lir::R1, 0, lir::IMM, -1));
        lir::emitOp1(c, lir::MOV32, lir::R2, 0, lir::R1, 0);
        lir::emitOp0(c, lir::DIVMOD_S32);
        slow.push_back(lir::emitCmp(c, lir::EQUAL | lir::OP32, lir::R1, 0, lir::IMM, 0));
        lir::emitOp2(c, lir::XOR | lir::OP32, lir::R0, 0, lir::R1, 0, lir::R2, 0);
        lir::Jump *sameSign = lir::emitCmp(c, lir::SIG_GREATER_EQUAL | lir::OP32, lir::R0, 0, lir::IMM, 0);
        lir::emitOp2(c, lir::ADD | lir::OP32, lir::R1, 0, lir::R1, 0, lir::R2, 0);
        lir::setLabel(sameSign, lir::emitLabel(c));
        lir::emitFOp1(c, lir::CONV_F64_FROM_S32, out, 0, lir::R1, 0);
    }
    lir::Label *done = lir::emitLabel(c);
    addCold([this, c, slow, done, out, general]() {
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        emitCall(general, LIR_ARGS2(F64, F64, F64));
        lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::FR0, 0);
        lir::setLabel(lir::emitJump(c, lir::JUMP), done);
    });
}

void LoopCompiler::emitStore(const Num &value, uint32_t slot, lir::Word dirty) {
    lir::Builder *c = e_.c_;
    requireOrdered(value);
    const Home *home = nullptr;
    for (const Home &known : homes_)
        if (known.slot == slot) home = &known;
    const lir::Int from = inRegister(value, home->reg != 0 ? home->reg : lir::FR0);
    if (home->reg == 0) lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(slot), from, 0);
    else if (home->reg != from) lir::emitFOp1(c, lir::MOV_F64, home->reg, 0, from, 0);
    lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), Emitter::dirtyOffset(static_cast<uint32_t>(home->variable)), lir::IMM, dirty);
    emitWord(*home, &value);
}

void LoopCompiler::emitInstruction(const IR::Instr &instr) {
    lir::Builder *c = e_.c_;
    if (!instr.results.empty() && reused_.count(instr.results[0]) != 0) return;
    switch (instr.bc) {
    case BytecodeOp::StoreVarNumber:
        emitStore(number(instr.args[0]), e_.variableSlot(e_.promoted(instr.a)), Dirty::RawNumber);
        return;
    case BytecodeOp::StoreVarValue: {
        const Num value = number(instr.args[0]);
        emitStore(value, e_.variableSlot(e_.promoted(instr.a)), value.typed ? Dirty::Constant + static_cast<lir::Word>(value.reference) : Dirty::ValueNumber);
        return;
    }
    case BytecodeOp::ChangeVarNumber: {
        const uint32_t k = e_.promoted(instr.a);
        const Num amount = number(instr.args[0]);
        Num variable;
        variable.kind = Num::Home;
        variable.index = homeFor(e_.variableSlot(k), k, 0);
        const lir::Int reg = homes_[variable.index].reg;
        const bool finite = amount.kind == Num::Constant && std::isfinite(amount.value);
        const lir::Int out = finite && reg != 0 ? reg : lir::FR0;
        const Operand left = operand(variable, lir::FR0), right = operand(amount, lir::FR1);
        lir::emitFOp2(c, lir::ADD_F64, out, 0, left.where, left.offset, right.where, right.offset);
        if (!finite) exitOn(lir::emitFCmp(c, lir::UNORDERED, out, 0, out, 0));
        if (reg == 0) lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(homes_[variable.index].slot), out, 0);
        else if (reg != out) lir::emitFOp1(c, lir::MOV_F64, reg, 0, out, 0);
        lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), Emitter::dirtyOffset(k), lir::IMM, Dirty::RawNumber);
        const Home &home = homes_[variable.index];
        if (home.word != 0 && words_[variable.index].whole) lir::emitOp2(c, lir::ADD, home.word, 0, home.word, 0, lir::IMM, static_cast<lir::Word>(amount.value));
        else emitWord(home, nullptr);
        return;
    }
    case BytecodeOp::MathOp: {
        const BytecodeMathOp op = static_cast<BytecodeMathOp>(instr.b);
        if (op == BytecodeMathOp::NanToZero) return;
        const Num value = number(instr.args[0]);
        const lir::Int out = resultRegister(instr);
        const auto general = [this, c, op]() {
            lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(op));
            emitCall(reinterpret_cast<void *>(&Runtime::jitMathOp), LIR_ARGS2(F64, F64, W));
        };
        if (op == BytecodeMathOp::Abs) {
            lir::emitFOp1(c, lir::ABS_F64, out, 0, inRegister(value, lir::FR0), 0);
            return;
        }
        if (op == BytecodeMathOp::Sqrt && lir::hasSqrt) {
            lir::emitFOp1(c, lir::SQRT_F64, out, 0, inRegister(value, lir::FR0), 0);
            return;
        }
        if (op != BytecodeMathOp::Floor && op != BytecodeMathOp::Ceiling) requireOrdered(value);
        lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, inRegister(value, lir::FR0), 0);
        if (op == BytecodeMathOp::Floor || op == BytecodeMathOp::Ceiling) {
            emitRounding(out, static_cast<int>(op == BytecodeMathOp::Floor ? Emitter::Rounding::Floor : Emitter::Rounding::Ceiling), general);
            return;
        }
        general();
        lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::FR0, 0);
        return;
    }
    case BytecodeOp::CallNativeNumber: {
        const lir::Int out = resultRegister(instr);
        if (roundsNumber(instr)) {
            void *round = reinterpret_cast<void *>(e_.link_.positional[e_.chunk_.instructions[instr.pc].a].n_n);
            lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, inRegister(number(instr.args[0]), lir::FR0), 0);
            emitRounding(out, static_cast<int>(Emitter::Rounding::Round), [this, round]() { emitCall(round, LIR_ARGS1(F64, F64)); });
            return;
        }
        const IR::ArithKind kind = static_cast<IR::ArithKind>(instr.sub);
        if (kind == IR::ArithKind::Mod) {
            emitMod(instr, out);
            return;
        }
        Num right = number(instr.args[1]);
        lir::Int op = kind == IR::ArithKind::Add ? lir::ADD_F64 : kind == IR::ArithKind::Subtract ? lir::SUB_F64
                                                              : kind == IR::ArithKind::Multiply   ? lir::MUL_F64
                                                                                                  : lir::DIV_F64;
        if (double reciprocal; divides(instr, reciprocal)) {
            right.value = reciprocal;
            op = lir::MUL_F64;
        }
        if (number(instr.results[0]).source >= 0 && !temps_[number(instr.results[0]).index].needed) return;
        const Operand a = operand(number(instr.args[0]), lir::FR0), b = operand(right, lir::FR1);
        lir::emitFOp2(c, op, out, 0, a.where, a.offset, b.where, b.offset);
        return;
    }
    case BytecodeOp::ItemOfList:
        emitItem(instr);
        return;
    case BytecodeOp::ReplaceInList:
        emitReplace(instr);
        return;
    case BytecodeOp::LengthOfList: {
        const ListUse &list = lists_[listFor(instr.a)];
        lir::Int count = list.count;
        if (!lir::isRegister(count)) {
            lir::emitOp1(c, lir::MOV, lir::R2, 0, list.count, list.countOffset);
            count = lir::R2;
        }
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, resultRegister(instr), 0, count, 0);
        return;
    }
    default:
        return;
    }
}

void LoopCompiler::emitBranch(ValueId id, bool when, std::vector<lir::Jump *> &out) {
    lir::Builder *c = e_.c_;
    const Condition condition = conditions_[id];
    switch (condition.kind) {
    case Condition::Constant:
        if (condition.value == when) out.push_back(lir::emitJump(c, lir::JUMP));
        return;
    case Condition::Not:
        emitBranch(condition.a, !when, out);
        return;
    case Condition::And:
    case Condition::Or: {
        if ((condition.kind == Condition::Or) == when) {
            emitBranch(condition.a, when, out);
            emitBranch(condition.b, when, out);
            return;
        }
        std::vector<lir::Jump *> skip;
        emitBranch(condition.a, !when, skip);
        emitBranch(condition.b, when, out);
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : skip)
            lir::setLabel(jump, here);
        return;
    }
    default:
        break;
    }
    const Num left = number(condition.a), right = number(condition.b);
    requireOrdered(left);
    requireOrdered(right);
    lir::Int type;
    if (condition.compare == BytecodeCompareKind::Equals) type = when ? lir::ORDERED_EQUAL : lir::ORDERED_NOT_EQUAL;
    else if (condition.compare == BytecodeCompareKind::Less) type = when ? lir::ORDERED_LESS : lir::ORDERED_GREATER_EQUAL;
    else type = when ? lir::ORDERED_GREATER : lir::ORDERED_LESS_EQUAL;
    out.push_back(lir::emitFCmp(c, type, inRegister(left, lir::FR0), 0, inRegister(right, lir::FR1), 0));
}

void LoopCompiler::emitBackEdge() {
    lir::Builder *c = e_.c_;
    lir::emitOp2(c, lir::SUB32 | lir::SET_Z, lir::S2, 0, lir::S2, 0, lir::IMM, 1);
    lir::setLabel(lir::emitJump(c, lir::NOT_ZERO), top_);
    emitFlush(true);
    lir::emitOp1(c, lir::MOV32, lir::S2, 0, lir::IMM, pollInterval());
    emitCount(-1);
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
    lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, static_cast<lir::Word>(head_));
    lir::emitICall(c, lir::CALL, LIR_ARGS2(W, P, W), lir::IMM, reinterpret_cast<lir::Word>(&Runtime::jitPreempt));
    lir::Jump *keepGoing = lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
    lir::Jump *switchCode = lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 2);
    AbsState state;
    stateAtExit(state);
    e_.emitExitAt(head_, static_cast<uint32_t>(BytecodeJit::Result::Yield), state);
    lir::setLabel(switchCode, lir::emitLabel(c));
    e_.emitExitAt(head_, static_cast<uint32_t>(BytecodeJit::Result::Interpret), state);
    lir::setLabel(keepGoing, lir::emitLabel(c));
    emitLoad();
    lir::setLabel(lir::emitJump(c, lir::JUMP), top_);
}

void LoopCompiler::emitEdge(BlockId target, std::vector<lir::Jump *> jumps, bool always, BlockId next) {
    lir::Builder *c = e_.c_;
    const BytecodeIndex pc = e_.hir_.function.blocks[target].startPc;
    if (pc >= head_ && pc <= tail_ && pc != head_) {
        if (always && target != next) jumps.push_back(lir::emitJump(c, lir::JUMP));
        for (lir::Jump *jump : jumps)
            internal_.push_back({jump, target});
        return;
    }
    const auto leave = [this, c, target, pc]() {
        if (pc == head_) {
            emitBackEdge();
            return;
        }
        emitFlush(false);
        e_.pending_.push_back({lir::emitJump(c, lir::JUMP), target});
    };
    if (always) {
        if (!jumps.empty()) {
            lir::Label *here = lir::emitLabel(c);
            for (lir::Jump *jump : jumps)
                lir::setLabel(jump, here);
        }
        leave();
        return;
    }
    if (jumps.empty()) return;
    addCold([c, jumps, leave]() {
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : jumps)
            lir::setLabel(jump, here);
        leave();
    });
}

void LoopCompiler::emitTerminator(size_t order) {
    lir::Builder *c = e_.c_;
    const IR::Block &block = e_.hir_.function.blocks[blocks_[order]];
    const BlockId next = order + 1 < blocks_.size() ? blocks_[order + 1] : IR::noBlock;
    switch (block.term) {
    case IR::Terminator::Br:
        emitEdge(block.edges[0].target, {}, true, next);
        return;
    case IR::Terminator::CondBr: {
        if (counted_ && order == 0) {
            lir::emitOp2(c, lir::SUB | lir::SET_SIG_LESS, counter_, 0, counter_, 0, lir::IMM, 1);
            emitEdge(block.edges[0].target, {lir::emitJump(c, lir::SIG_LESS)}, false, next);
            emitEdge(block.edges[1].target, {}, true, next);
            return;
        }
        const bool fallIsTrue = block.edges[0].target == next;
        std::vector<lir::Jump *> jumps;
        emitBranch(block.cond, !fallIsTrue, jumps);
        emitEdge(block.edges[fallIsTrue ? 1 : 0].target, jumps, false, next);
        emitEdge(block.edges[fallIsTrue ? 0 : 1].target, {}, true, next);
        return;
    }
    default:
        exitOn(lir::emitJump(c, lir::JUMP));
        return;
    }
}

void LoopCompiler::emitBlock(size_t order) {
    const IR::Block &block = e_.hir_.function.blocks[blocks_[order]];
    block_ = blocks_[order];
    restart_ = block.startPc;
    atEnd_ = false;
    labels_[block_] = lir::emitLabel(e_.c_);
    for (size_t i = 0; i < block.instrs.size(); i++) {
        const IR::Instr &instr = block.instrs[i];
        position_ = base_ + i;
        emitForcedExit();
        if (instr.op == IR::Op::RepeatStep || instr.op == IR::Op::NumCompare) break;
        emitInstruction(instr);
        if ((instr.effects & IR::Writes) != 0) restart_ = instr.pc + 1;
    }
    position_ = base_ + block.instrs.size();
    base_ = position_ + 1;
    atEnd_ = true;
    if (block.instrs.empty() || (block.instrs.back().effects & IR::Writes) == 0 || block.term == IR::Terminator::CondBr) emitForcedExit();
    emitTerminator(order);
}

void LoopCompiler::emitExits() {
    lir::Builder *c = e_.c_;
    std::vector<lir::Jump *> joined;
    AbsState state;
    stateAtExit(state);
    for (const auto &[pc, jumps] : exits_) {
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : jumps)
            lir::setLabel(jump, here);
        ExitDescriptor &exit = e_.makeExit(pc, static_cast<uint32_t>(BytecodeJit::Result::Interpret), state);
        exit.suppressReentry = true;
        lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&exit));
        joined.push_back(lir::emitJump(c, lir::JUMP));
    }
    if (joined.empty()) return;
    lir::Label *here = lir::emitLabel(c);
    for (lir::Jump *jump : joined)
        lir::setLabel(jump, here);
    emitCount(3);
    emitFlush(true);
    e_.exitJumps_.push_back(lir::emitJump(c, lir::JUMP));
}

void LoopCompiler::emit() {
    lir::Builder *c = e_.c_;
    exitCount_ = &e_.code_.loopExits.emplace_back(0);
    base_ = 0;
    entry = lir::emitLabel(c);
    emitEntry();
    top_ = lir::emitLabel(c);
    for (size_t i = 0; i < blocks_.size(); i++)
        emitBlock(i);
    for (const auto &[jump, target] : internal_)
        lir::setLabel(jump, labels_[target]);
    normal = lir::emitLabel(c);
    e_.addCold([this, c]() {
        if (!decline_.empty()) {
            lir::Label *here = lir::emitLabel(c);
            for (lir::Jump *jump : decline_)
                lir::setLabel(jump, here);
            emitRetry();
            lir::setLabel(lir::emitJump(c, lir::JUMP), normal);
        }
        emitExits();
    });
}

} // namespace BytecodeJitInternal

#endif
