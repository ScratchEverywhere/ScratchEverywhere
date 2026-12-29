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
constexpr double exactLimit = 4503599627370496.0;
constexpr lir::Word fewestPasses = 3;

constexpr lir::Word fixedOffset(uint32_t index) { return static_cast<lir::Word>(offsetof(Context, loopFixed)) + static_cast<lir::Word>(index) * 8; }
constexpr lir::Word fixedWordOffset(size_t index) { return static_cast<lir::Word>(offsetof(Context, loopFixedWords)) + static_cast<lir::Word>(index * sizeof(intptr_t)); }
constexpr lir::Word counterOffset(size_t level) { return static_cast<lir::Word>(offsetof(Context, loopCounters)) + static_cast<lir::Word>(level * sizeof(intptr_t)); }

} // namespace

void LoopCompiler::addCold(std::function<void()> code) {
    e_.addCold([this, code = std::move(code), restart = restart_, position = position_, block = block_, declining = declining_]() {
        restart_ = restart;
        position_ = position;
        block_ = block;
        declining_ = declining;
        code();
        declining_ = nullptr;
    });
}

void LoopCompiler::stateAtExit(BlockId block, AbsState &state) const {
    e_.stateFromBlockParameters(e_.hir_.function.blocks[block].startPc, state);
    for (size_t i = baseParams_; i < state.values.size(); i++)
        state.values[i].kind = ValueEntry::Number;
}

void LoopCompiler::exitOn(lir::Jump *jump) {
    if (declining_ != nullptr) {
        declining_->push_back(jump);
        return;
    }
    exits_[{block_, restart_}].push_back(jump);
}

lir::Int LoopCompiler::resultRegister(const IR::Instr &instr) {
    const Num &result = numbers_[instr.results[0]];
    if (result.kind != Num::Fixed) return temps_[result.index].reg;
    const Fixed &fixed = fixed_[result.index];
    return fixed.reg != 0 ? fixed.reg : lir::FR0;
}

LoopCompiler::Operand LoopCompiler::operand(const Num &value, lir::Int scratch) {
    if (value.kind == Num::Home && homes_[value.index].reg == 0) return {lir::MEM1(lir::S0), Emitter::slotOffset(homes_[value.index].slot)};
    if (value.kind == Num::Fixed && fixed_[value.index].reg == 0) return {lir::MEM1(lir::S0), fixedOffset(value.index)};
    if (value.kind == Num::Constant) {
        for (const Literal &known : literals_)
            if (known.reg != 0 && std::memcmp(&known.value, &value.value, sizeof(double)) == 0) return {known.reg, 0};
        if (const int pool = e_.poolIndex(value.value); pool >= 0) return {lir::MEM1(lir::S0), Emitter::poolOffset(pool)};
    }
    return {inRegister(value, scratch), 0};
}

lir::Int LoopCompiler::inRegister(const Num &value, lir::Int scratch) {
    if (value.kind == Num::Temp) return temps_[value.index].reg;
    if (value.kind == Num::Fixed) {
        if (fixed_[value.index].reg != 0) return fixed_[value.index].reg;
        lir::emitFOp1(e_.c_, lir::MOV_F64, scratch, 0, lir::MEM1(lir::S0), fixedOffset(value.index));
        return scratch;
    }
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
    if (!value.maybeNaN) return;
    if (value.kind == Num::Fixed) {
        const lir::Int reg = inRegister(value, lir::FR0);
        exitOn(lir::emitFCmp(e_.c_, lir::UNORDERED, reg, 0, reg, 0));
        return;
    }
    if (value.kind != Num::Temp || temps_[value.index].checkedIn == block_) return;
    const lir::Int reg = temps_[value.index].reg;
    exitOn(lir::emitFCmp(e_.c_, lir::UNORDERED, reg, 0, reg, 0));
    if (!atEnd_) temps_[value.index].checkedIn = block_;
}

void LoopCompiler::emitCall(void *function, lir::Int signature) {
    lir::Builder *c = e_.c_;
    std::vector<lir::Int> floats = liveFloats_;
    for (const Temp &temp : temps_)
        if (temp.needed && temp.def < position_ && temp.last > position_) floats.push_back(temp.reg);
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

void LoopCompiler::emitCounter(int32_t index, lir::Int from) {
    const Level &level = levels_[index];
    if (level.counter != 0) lir::emitOp1(e_.c_, lir::MOV, level.counter, 0, from, 0);
    else lir::emitOp1(e_.c_, lir::MOV, lir::MEM1(lir::S0), counterOffset(static_cast<size_t>(index)), from, 0);
}

void LoopCompiler::emitPoly(const Poly &poly) {
    lir::Builder *c = e_.c_;
    const auto whole = [&](int32_t index, lir::Int scratch) {
        const Home &home = homes_[index];
        if (home.word != 0) return home.word;
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, scratch, 0, home.reg != 0 ? home.reg : lir::MEM1(lir::S0), home.reg != 0 ? 0 : Emitter::slotOffset(home.slot));
        return scratch;
    };
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(poly.constant));
    for (const PolyTerm &term : poly.terms) {
        lir::Int from = whole(term.a, lir::R1);
        if (term.b >= 0) {
            const lir::Int by = whole(term.b, lir::R2);
            lir::emitOp2(c, lir::MUL, lir::R1, 0, from, 0, by, 0);
            from = lir::R1;
        }
        if (term.factor != 1) {
            lir::emitOp2(c, lir::MUL, lir::R1, 0, from, 0, lir::IMM, static_cast<lir::Word>(term.factor));
            from = lir::R1;
        }
        lir::emitOp2(c, lir::ADD, lir::R0, 0, lir::R0, 0, from, 0);
    }
}

bool LoopCompiler::hasFixed(int32_t level) const {
    return std::any_of(fixed_.begin(), fixed_.end(), [level](const Fixed &fixed) { return fixed.needed && fixed.level == level; }) || std::any_of(fixedWords_.begin(), fixedWords_.end(), [level](const FixedWord &fixed) { return fixed.level == level; });
}

void LoopCompiler::emitFixed(int32_t level) {
    lir::Builder *c = e_.c_;
    for (size_t i = 0; i < fixedWords_.size(); i++) {
        const FixedWord &fixed = fixedWords_[i];
        if (fixed.level != level) continue;
        emitPoly(fixed.value);
        if (fixed.reg != 0) lir::emitOp1(c, lir::MOV, fixed.reg, 0, lir::R0, 0);
        else lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), fixedWordOffset(i), lir::R0, 0);
    }
    for (size_t i = 0; i < fixed_.size(); i++) {
        const Fixed &fixed = fixed_[i];
        if (fixed.level != level || !fixed.needed) continue;
        const lir::Int reg = resultRegister(*fixed.instr);
        emitCalculation(*fixed.instr);
        if (fixed.check) exitOn(lir::emitFCmp(c, lir::UNORDERED, reg, 0, reg, 0));
        if (fixed.reg == 0 || interrupted_ != 0) lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), fixedOffset(static_cast<uint32_t>(i)), reg, 0);
    }
}

void LoopCompiler::emitLoad(Door &door) {
    lir::Builder *c = e_.c_;
    const int32_t level = door.level;
    for (int32_t outer = level; outer >= 0; outer = levels_[outer].parent) {
        if (!levels_[outer].counted) continue;
        const lir::Int counter = levels_[outer].counter != 0 ? levels_[outer].counter : lir::R0;
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, counter, 0, lir::MEM1(lir::S0), Emitter::slotOffset(levels_[outer].counterSlot));
        if (levels_[outer].counter == 0) emitCounter(outer, counter);
    }
    std::vector<lir::Jump *> &decline = door.decline;
    for (const ListUse &list : lists_)
        e_.emitHoistLoad(static_cast<int64_t>(list.list), {list.base, list.count, list.baseOffset, list.countOffset});
    for (const Home &home : homes_)
        if (home.reg != 0) lir::emitFOp1(c, lir::MOV_F64, home.reg, 0, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot));
    for (const Literal &constant : literals_)
        if (constant.reg != 0) lir::emitFSet64(c, constant.reg, constant.value);
    for (size_t i = 0; i < homes_.size(); i++) {
        const Home &home = homes_[i];
        const bool check = words_[i].whole && words_[i].wanted && (level == 0 && !door.resumes ? home.read : home.used);
        if (home.word == 0 && !check) continue;
        const lir::Int word = home.word != 0 ? home.word : lir::R0;
        Num value;
        value.kind = Num::Home;
        value.index = static_cast<uint32_t>(i);
        const lir::Int from = inRegister(value, lir::FR0);
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, word, 0, from, 0);
        if (!check) continue;
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, word, 0);
        decline.push_back(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, from, 0, lir::FR1, 0));
        const lir::Word limit = static_cast<lir::Word>(limitOf(words_[i]));
        lir::emitOp2(c, lir::ADD, lir::R0, 0, word, 0, lir::IMM, limit);
        decline.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R0, 0, lir::IMM, 2 * limit - 1));
    }
    std::vector<int32_t> chain;
    for (int32_t outer = level; outer >= 0; outer = levels_[outer].parent)
        chain.push_back(outer);
    declining_ = &decline;
    while (!chain.empty()) {
        emitFixed(chain.back());
        chain.pop_back();
    }
    declining_ = nullptr;
    emitRangeCheck(level);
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

void LoopCompiler::emitFlush(int32_t level, bool changedOnly) {
    lir::Builder *c = e_.c_;
    for (size_t i = 0; i < homes_.size(); i++) {
        const Home &home = homes_[i];
        if (!home.written || home.reg == 0 || (changedOnly && !unsaved_[i])) continue;
        lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot), home.reg, 0);
        if (changedOnly) unsaved_[i] = 0;
    }
    for (; level >= 0; level = levels_[level].parent) {
        if (!levels_[level].counted) continue;
        const lir::Int counter = levels_[level].counter;
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR0, 0, counter != 0 ? counter : lir::MEM1(lir::S0), counter != 0 ? 0 : counterOffset(static_cast<size_t>(level)));
        lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(levels_[level].counterSlot), lir::FR0, 0);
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

void LoopCompiler::emitEntry(Door &door) {
    lir::Builder *c = e_.c_;
    const int32_t index = door.level;
    std::vector<lir::Jump *> &decline = door.decline;
    lir::Label **normalAt = &door.normal;
    door.entry = lir::emitLabel(c);
    lir::Jump *used = nullptr;
    lir::Label *resume = nullptr;
    if (forcedExitEvery() == 0) {
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(exitCount_));
        lir::emitOp1(c, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R0), 0);
        used = lir::emitCmp(c, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
        resume = lir::emitLabel(c);
        e_.addCold([this, c, used, resume, normalAt]() {
            lir::setLabel(used, lir::emitLabel(c));
            lir::setLabel(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R0, 0, lir::IMM, maxExits), *normalAt);
            emitCount(-1);
            lir::setLabel(lir::emitJump(c, lir::JUMP), resume);
        });
    }
    if (needsWarp_) {
        lir::emitOp1(c, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::S0), Emitter::warpOffset());
        decline.push_back(lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    }
    const std::vector<IR::ValueId> &params = e_.hir_.function.blocks[blocks_[0]].params;
    for (const Home &home : homes_) {
        if (!(index == 0 && !door.resumes ? home.read : home.used)) continue;
        const lir::Word request = static_cast<lir::Word>((home.variable >= 0 ? home.variable : home.argument) * 2 + (home.exact ? 1 : 0));
        const auto ask = [this, c, request, &decline](void *helper) {
            lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
            lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, request);
            lir::emitICall(c, lir::CALL, LIR_ARGS2(W, P, W), lir::IMM, reinterpret_cast<lir::Word>(helper));
            decline.push_back(lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
        };
        if (home.variable < 0) {
            if (e_.hir_.function.values[params[home.argument]].kind != BytecodeValueType::Number) ask(reinterpret_cast<void *>(&Runtime::jitLoopArgument));
            lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot));
            decline.push_back(lir::emitFCmp(c, lir::UNORDERED, lir::FR0, 0, lir::FR0, 0));
            continue;
        }
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), Emitter::dirtyOffset(static_cast<uint32_t>(home.variable)));
        lir::emitOp2(c, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, Dirty::RawNumber);
        lir::Jump *other = lir::emitCmp(c, lir::GREATER, lir::R0, 0, lir::IMM, 1);
        lir::Label *back = lir::emitLabel(c);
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
    for (int32_t outer = index; outer >= 0; outer = levels_[outer].parent) {
        if (!levels_[outer].counted) continue;
        lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::S0), Emitter::slotOffset(levels_[outer].counterSlot));
        lir::emitFOp1(c, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
        lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, lir::R0, 0);
        decline.push_back(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, lir::FR0, 0, lir::FR1, 0));
        if (outer != index || door.resumes || !hasFixed(index)) continue;
        lir::Jump *empty = lir::emitCmp(c, lir::SIG_LESS_EQUAL, lir::R0, 0, lir::IMM, 0);
        e_.addCold([c, empty, normalAt]() { lir::setLabel(empty, *normalAt); });
    }
    door.load = lir::emitLabel(c);
    emitLoad(door);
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

lir::Int LoopCompiler::emitPosition(const IndexPlan &plan) {
    lir::Builder *c = e_.c_;
    lir::Int position = 0;
    const auto add = [&](lir::Int where, lir::Word offset) {
        if (position == 0 && lir::isRegister(where)) {
            position = where;
            return;
        }
        if (position == 0) lir::emitOp1(c, lir::MOV, lir::R2, 0, where, offset);
        else lir::emitOp2(c, lir::ADD, lir::R2, 0, position, 0, where, offset);
        position = lir::R2;
    };
    const auto addFixed = [&](int32_t fixed) {
        const lir::Int reg = fixedWords_[fixed].reg;
        add(reg != 0 ? reg : lir::MEM1(lir::S0), reg != 0 ? 0 : fixedWordOffset(static_cast<size_t>(fixed)));
    };
    if (plan.fixed >= 0) addFixed(plan.fixed);
    for (const IndexTerm &term : plan.terms) {
        const lir::Int home = homes_[term.home].word;
        if (term.fixed < 0 && term.factor == 1) {
            add(home, 0);
            continue;
        }
        const lir::Int to = position == 0 ? lir::R2 : lir::R1;
        if (term.fixed < 0) lir::emitOp2(c, lir::MUL, to, 0, home, 0, lir::IMM, static_cast<lir::Word>(term.factor));
        else {
            const lir::Int reg = fixedWords_[term.fixed].reg;
            lir::emitOp2(c, lir::MUL, to, 0, home, 0, reg != 0 ? reg : lir::MEM1(lir::S0), reg != 0 ? 0 : fixedWordOffset(static_cast<size_t>(term.fixed)));
        }
        add(to, 0);
    }
    if (plan.constant != 0 || position == 0) add(lir::IMM, static_cast<lir::Word>(plan.constant));
    return position;
}

void LoopCompiler::emitRangeCheck(int32_t index) {
    Level &level = levels_[index];
    if (level.ranges.empty()) return;
    lir::Builder *c = e_.c_;
    const auto passes = [&]() {
        lir::emitOp2(c, lir::SUB, lir::R0, 0, level.counter != 0 ? level.counter : lir::MEM1(lir::S0), level.counter != 0 ? 0 : counterOffset(static_cast<size_t>(index)), lir::IMM, 1);
    };
    std::vector<lir::Jump *> checked;
    passes();
    lir::emitOp2(c, lir::SUB, lir::R1, 0, lir::R0, 0, lir::IMM, fewestPasses);
    checked.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R1, 0, lir::IMM, level.mostPasses));
    for (const Range &range : level.ranges) {
        const ListUse &list = lists_[listFor(range.list)];
        const auto within = [&]() {
            for (const int64_t offset : {range.low, range.high}) {
                lir::Int at = lir::R2;
                if (offset != 0) {
                    lir::emitOp2(c, lir::ADD, lir::R1, 0, lir::R2, 0, lir::IMM, static_cast<lir::Word>(offset));
                    at = lir::R1;
                }
                checked.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, at, 0, list.count, list.countOffset));
                if (range.low == range.high) break;
            }
        };
        const lir::Int position = emitPosition(range.plan);
        if (position != lir::R2) lir::emitOp1(c, lir::MOV, lir::R2, 0, position, 0);
        within();
        if (range.plan.terms.empty()) continue;
        passes();
        for (size_t i = 0; i < range.plan.terms.size(); i++) {
            const IndexTerm &term = range.plan.terms[i];
            lir::emitOp2(c, lir::MUL, lir::R1, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(term.factor * range.steps[i]));
            if (term.fixed >= 0) {
                const lir::Int reg = fixedWords_[term.fixed].reg;
                lir::emitOp2(c, lir::MUL, lir::R1, 0, lir::R1, 0, reg != 0 ? reg : lir::MEM1(lir::S0), reg != 0 ? 0 : fixedWordOffset(static_cast<size_t>(term.fixed)));
            }
            lir::emitOp2(c, lir::ADD, lir::R2, 0, lir::R2, 0, lir::R1, 0);
        }
        within();
    }
    level.inRange.push_back(lir::emitJump(c, lir::JUMP));
    lir::Label *here = lir::emitLabel(c);
    for (lir::Jump *jump : checked)
        lir::setLabel(jump, here);
}

void LoopCompiler::emitUnchecked(int32_t index) {
    Level &level = levels_[index];
    if (level.ranges.empty()) return;
    const size_t first = internal_.size();
    const std::unordered_map<BlockId, lir::Label *> labels = labels_;
    for (Temp &temp : temps_)
        temp.checkedIn = IR::noBlock;
    unchecked_ = index;
    for (size_t order = 0; order < blocks_.size(); order++) {
        if (levelOf_[order] != index) continue;
        base_ = bases_[order];
        emitBlock(order);
    }
    unchecked_ = -1;
    for (size_t i = first; i < internal_.size();) {
        const auto [jump, target] = internal_[i];
        if (levelOf_[orderOf_.at(target)] != index) {
            i++;
            continue;
        }
        lir::setLabel(jump, labels_[target]);
        internal_.erase(internal_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    for (lir::Jump *jump : level.inRange)
        lir::setLabel(jump, labels_[level.block]);
    labels_ = labels;
}

LoopCompiler::BlockId LoopCompiler::following(size_t order) const {
    if (order + 1 >= blocks_.size() || (unchecked_ >= 0 && levelOf_[order + 1] != unchecked_)) return IR::noBlock;
    return blocks_[order + 1];
}

void LoopCompiler::emitAddress(const IR::Instr &instr, const Num &index, const ListUse &list, std::vector<lir::Jump *> &outside) {
    lir::Builder *c = e_.c_;
    const Runtime::ListLayout &layout = Runtime::listLayout();
    if (const auto found = indexPlans_.find(&instr); found != indexPlans_.end()) {
        const lir::Int position = emitPosition(found->second);
        if (unchecked_ < 0 || ranged_.count(&instr) == 0) outside.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, position, 0, list.count, list.countOffset));
        lir::emitOp2(c, lir::SHL, lir::R2, 0, position, 0, lir::IMM, layout.valueShift);
        lir::emitOp2(c, lir::ADD, lir::R1, 0, lir::R2, 0, list.base, list.baseOffset);
        return;
    }
    if (index.kind == Num::Home && homes_[index.index].word != 0) {
        lir::emitOp2(c, lir::SUB, lir::R2, 0, homes_[index.index].word, 0, lir::IMM, 1);
    } else if (index.kind == Num::Constant) {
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
    const Num &result = number(instr.results[0]);
    const ItemUse how = result.kind == Num::Fixed ? fixed_[result.index].item : temps_[result.index].item;
    const lir::Int out = resultRegister(instr);
    std::vector<lir::Jump *> outside;
    emitAddress(instr, number(instr.args[0]), lists_[listFor(instr.a)], outside);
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
    emitAddress(instr, number(instr.args[1]), lists_[listFor(instr.a)], outside);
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
        lir::emitFSet64(c, lir::FR2, wide ? 4503599627370496.0 : 1073741824.0);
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
    if (wide && constantDivisor(instr, divisor) && divisor > 0) {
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

void LoopCompiler::emitStore(const Num &value, uint32_t variable, lir::Word dirty) {
    lir::Builder *c = e_.c_;
    requireOrdered(value);
    const uint32_t slot = e_.variableSlot(variable);
    const Home *home = nullptr;
    for (size_t i = 0; i < homes_.size(); i++) {
        if (homes_[i].slot != slot || loose_.count(variable) != 0) continue;
        home = &homes_[i];
        unsaved_[i] = 1;
    }
    if (home == nullptr) {
        lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(slot), inRegister(value, lir::FR0), 0);
        lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), Emitter::dirtyOffset(variable), lir::IMM, dirty);
        return;
    }
    const lir::Int from = inRegister(value, home->reg != 0 ? home->reg : lir::FR0);
    if (home->reg == 0) lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(slot), from, 0);
    else if (home->reg != from) lir::emitFOp1(c, lir::MOV_F64, home->reg, 0, from, 0);
    lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), Emitter::dirtyOffset(variable), lir::IMM, dirty);
    emitWord(*home, &value);
}

void LoopCompiler::emitInstruction(const IR::Instr &instr) {
    if (!instr.results.empty()) {
        const auto result = numbers_.find(instr.results[0]);
        if (result != numbers_.end() && (result->second.kind == Num::Fixed || reused_.count(instr.results[0]) != 0)) return;
        if (result != numbers_.end() && result->second.kind == Num::Temp && !temps_[result->second.index].needed) return;
    }
    emitCalculation(instr);
}

void LoopCompiler::emitCalculation(const IR::Instr &instr) {
    lir::Builder *c = e_.c_;
    switch (instr.bc) {
    case BytecodeOp::StoreVarNumber:
        emitStore(number(instr.args[0]), e_.promoted(instr.a), Dirty::RawNumber);
        return;
    case BytecodeOp::StoreVarValue: {
        const Num value = number(instr.args[0]);
        emitStore(value, e_.promoted(instr.a), value.typed ? Dirty::Constant + static_cast<lir::Word>(value.reference) : Dirty::ValueNumber);
        return;
    }
    case BytecodeOp::ChangeVarNumber: {
        const uint32_t k = e_.promoted(instr.a);
        const Num amount = number(instr.args[0]);
        if (loose_.count(k) != 0) {
            emitLoose(instr, lir::FR0);
            const Operand by = operand(amount, lir::FR1);
            lir::emitFOp2(c, lir::ADD_F64, lir::FR0, 0, lir::FR0, 0, by.where, by.offset);
            exitOn(lir::emitFCmp(c, lir::UNORDERED, lir::FR0, 0, lir::FR0, 0));
            lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(e_.variableSlot(k)), lir::FR0, 0);
            lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), Emitter::dirtyOffset(k), lir::IMM, Dirty::RawNumber);
            return;
        }
        Num variable;
        variable.kind = Num::Home;
        variable.index = homeFor(e_.variableSlot(k), k, 0);
        const lir::Int reg = homes_[variable.index].reg;
        unsaved_[variable.index] = 1;
        const bool finite = amount.kind == Num::Constant && std::isfinite(amount.value);
        const lir::Int out = finite && reg != 0 ? reg : lir::FR0;
        const Operand left = operand(variable, lir::FR0), right = operand(amount, lir::FR1);
        lir::emitFOp2(c, lir::ADD_F64, out, 0, left.where, left.offset, right.where, right.offset);
        if (!finite) exitOn(lir::emitFCmp(c, lir::UNORDERED, out, 0, out, 0));
        if (reg == 0) lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(homes_[variable.index].slot), out, 0);
        else if (reg != out) lir::emitFOp1(c, lir::MOV_F64, reg, 0, out, 0);
        lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), Emitter::dirtyOffset(k), lir::IMM, Dirty::RawNumber);
        const Home &home = homes_[variable.index];
        if (home.word != 0 && amount.kind == Num::Constant && words_[variable.index].whole) lir::emitOp2(c, lir::ADD, home.word, 0, home.word, 0, lir::IMM, static_cast<lir::Word>(amount.value));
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
    case BytecodeOp::AddToList:
        emitAdd(instr);
        return;
    case BytecodeOp::PushVarNumber:
    case BytecodeOp::PushVarValue:
        if (isLoose(instr)) emitLoose(instr, resultRegister(instr));
        return;
    case BytecodeOp::ConvertBooleanToValue: {
        std::vector<lir::Jump *> yes;
        const lir::Int out = resultRegister(instr);
        emitCondition(conditions_[instr.results[0]], yes);
        lir::emitFSet64(c, out, 0.0);
        lir::Jump *done = lir::emitJump(c, lir::JUMP);
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : yes)
            lir::setLabel(jump, here);
        lir::emitFSet64(c, out, 1.0);
        lir::setLabel(done, lir::emitLabel(c));
        return;
    }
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

void LoopCompiler::emitBranch(const Condition &condition, bool when, std::vector<lir::Jump *> &out) {
    lir::Builder *c = e_.c_;
    switch (condition.kind) {
    case Condition::Constant:
        if (condition.value == when) out.push_back(lir::emitJump(c, lir::JUMP));
        return;
    case Condition::Slot:
        out.push_back(lir::emitCmp(c, when ? lir::NOT_EQUAL : lir::EQUAL, lir::MEM1(lir::S0), lowWord(Emitter::slotOffset(condition.slot)), lir::IMM, 0));
        return;
    case Condition::Not:
        emitBranch(conditions_[condition.a], !when, out);
        return;
    case Condition::And:
    case Condition::Or: {
        if ((condition.kind == Condition::Or) == when) {
            emitBranch(conditions_[condition.a], when, out);
            emitBranch(conditions_[condition.b], when, out);
            return;
        }
        std::vector<lir::Jump *> skip;
        emitBranch(conditions_[condition.a], !when, skip);
        emitBranch(conditions_[condition.b], when, out);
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

void LoopCompiler::emitBackEdge(int32_t level, lir::Label *top) {
    lir::Builder *c = e_.c_;
    lir::emitOp2(c, lir::SUB32 | lir::SET_Z, lir::S2, 0, lir::S2, 0, lir::IMM, 1);
    lir::setLabel(lir::emitJump(c, lir::NOT_ZERO), top);
    emitFlush(level);
    lir::emitOp1(c, lir::MOV32, lir::S2, 0, lir::IMM, pollInterval());
    emitCount(-1);
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
    lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, static_cast<lir::Word>(levels_[level].head));
    lir::emitICall(c, lir::CALL, LIR_ARGS2(W, P, W), lir::IMM, reinterpret_cast<lir::Word>(&Runtime::jitPreempt));
    lir::Jump *keepGoing = lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
    lir::Jump *switchCode = lir::emitCmp(c, lir::EQUAL, lir::R0, 0, lir::IMM, 2);
    AbsState state;
    stateAtExit(levels_[level].block, state);
    e_.emitExitAt(levels_[level].head, static_cast<uint32_t>(BytecodeJit::Result::Yield), state);
    lir::setLabel(switchCode, lir::emitLabel(c));
    e_.emitExitAt(levels_[level].head, static_cast<uint32_t>(BytecodeJit::Result::Interpret), state);
    lir::setLabel(keepGoing, lir::emitLabel(c));
    Door &door = levels_[level].door;
    if (door.load != nullptr) lir::setLabel(lir::emitJump(c, lir::JUMP), door.load);
    else door.reload.push_back(lir::emitJump(c, lir::JUMP));
}

void LoopCompiler::emitStart(BlockId target, BlockId next) {
    lir::Builder *c = e_.c_;
    const int32_t index = levelOf_[orderOf_.at(target)];
    const IR::Block &head = body(target);
    if (levels_[index].counted) {
        const Num count = number(startValue_.at(block_));
        if (count.kind == Num::Constant) {
            const double times = std::max(0.0, std::min(std::round(count.value), exactLimit));
            lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(times));
        } else {
            const lir::Int from = inRegister(count, lir::FR0);
            lir::emitFOp1(c, lir::CONV_SW_FROM_F64, lir::R0, 0, from, 0);
            lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, lir::R0, 0);
            lir::Jump *uneven = lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, from, 0, lir::FR1, 0);
            lir::Label *done = lir::emitLabel(c);
            addCold([this, c, uneven, done, from]() {
                lir::setLabel(uneven, lir::emitLabel(c));
                if (from != lir::FR0) lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, from, 0);
                emitCall(reinterpret_cast<void *>(&Runtime::jitRepeatRound), LIR_ARGS1(F64, F64));
                lir::emitFOp1(c, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
                lir::emitFOp1(c, lir::CONV_F64_FROM_SW, lir::FR1, 0, lir::R0, 0);
                exitOn(lir::emitFCmp(c, lir::UNORDERED_OR_NOT_EQUAL, lir::FR0, 0, lir::FR1, 0));
                lir::setLabel(lir::emitJump(c, lir::JUMP), done);
            });
        }
        emitCounter(index, lir::R0);
        if (hasFixed(index)) {
            lir::Jump *empty = lir::emitCmp(c, lir::SIG_LESS_EQUAL, lir::R0, 0, lir::IMM, 0);
            const BlockId after = head.edges[0].target;
            if (startsLevel(after)) {
                arrivals_.push_back({after, {empty}});
                next = IR::noBlock;
            } else emitEdge(after, {empty}, false, next);
        }
    }
    emitFixed(index);
    emitRangeCheck(index);
    if (target != next) internal_.push_back({lir::emitJump(c, lir::JUMP), target});
}

void LoopCompiler::emitEdge(BlockId target, std::vector<lir::Jump *> jumps, bool always, BlockId next) {
    lir::Builder *c = e_.c_;
    const auto order = orderOf_.find(target);
    const bool within = order != orderOf_.end();
    if (startsLevel(target)) {
        if (!always) {
            if (!jumps.empty()) arrivals_.push_back({target, jumps});
            return;
        }
        if (!jumps.empty()) {
            lir::Label *here = lir::emitLabel(c);
            for (lir::Jump *jump : jumps)
                lir::setLabel(jump, here);
        }
        emitStart(target, next);
        return;
    }
    const bool back = within && order->second <= orderOf_.at(block_);
    if (within && !back) {
        if (always && target != next) jumps.push_back(lir::emitJump(c, lir::JUMP));
        for (lir::Jump *jump : jumps)
            internal_.push_back({jump, target});
        return;
    }
    const int32_t level = back ? levelOf_[order->second] : -1;
    lir::Label *top = back ? labels_[levels_[level].block] : nullptr;
    const BytecodeIndex pc = body(target).startPc;
    const int32_t kept = pc >= head_ && pc <= tail_ ? levelOf_[orderOf_.at(block_)] : -1;
    const auto leave = [this, c, target, level, top, kept]() {
        if (level >= 0) {
            emitBackEdge(level, top);
            return;
        }
        emitFlush(kept);
        if (e_.startsInsideRegion(target)) e_.pendingInside_[target].push_back(lir::emitJump(c, lir::JUMP));
        else e_.pending_.push_back({lir::emitJump(c, lir::JUMP), target});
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

void LoopCompiler::emitCopies() {
    for (const Num &value : ordered_[block_])
        requireOrdered(value);
    for (const auto &[from, to] : copies_[block_]) {
        const Temp &temp = temps_[to.index];
        if (temp.needed) lir::emitFOp1(e_.c_, lir::MOV_F64, temp.reg, 0, inRegister(from, temp.reg), 0);
    }
}

void LoopCompiler::emitTerminator(size_t order) {
    lir::Builder *c = e_.c_;
    const IR::Block &block = body(blocks_[order]);
    const BlockId next = following(order);
    if (callAt_.count(block_) != 0 || returnAt_.count(block_) != 0) {
        emitEdge(successors(block_)[0], {}, true, next);
        return;
    }
    switch (block.term) {
    case IR::Terminator::Br:
        emitEdge(block.edges[0].target, {}, true, next);
        return;
    case IR::Terminator::CondBr: {
        if (levels_[levelOf_[order]].counted && levels_[levelOf_[order]].block == block_) {
            const lir::Int counter = levels_[levelOf_[order]].counter;
            lir::Jump *finished;
            if (counter != 0) {
                lir::emitOp2(c, lir::SUB | lir::SET_SIG_LESS, counter, 0, counter, 0, lir::IMM, 1);
                finished = lir::emitJump(c, lir::SIG_LESS);
            } else {
                lir::emitOp2(c, lir::SUB, lir::R0, 0, lir::MEM1(lir::S0), counterOffset(static_cast<size_t>(levelOf_[order])), lir::IMM, 1);
                emitCounter(levelOf_[order], lir::R0);
                finished = lir::emitCmp(c, lir::SIG_LESS, lir::R0, 0, lir::IMM, 0);
            }
            emitEdge(block.edges[0].target, {finished}, false, next);
            emitEdge(block.edges[1].target, {}, true, arrivals_.empty() ? next : IR::noBlock);
            return;
        }
        const bool fallIsTrue = block.edges[0].target == next;
        std::vector<lir::Jump *> jumps;
        emitBranch(conditions_[block.cond], !fallIsTrue, jumps);
        emitEdge(block.edges[fallIsTrue ? 1 : 0].target, jumps, false, next);
        emitEdge(block.edges[fallIsTrue ? 0 : 1].target, {}, true, arrivals_.empty() ? next : IR::noBlock);
        return;
    }
    default:
        exitOn(lir::emitJump(c, lir::JUMP));
        return;
    }
}

void LoopCompiler::emitBlock(size_t order) {
    const IR::Block &block = body(blocks_[order]);
    block_ = blocks_[order];
    restart_ = block.startPc;
    atEnd_ = false;
    labels_[block_] = lir::emitLabel(e_.c_);
    for (size_t i = 0; i < homes_.size(); i++)
        unsaved_[i] = homes_[i].written;
    position_ = base_;
    if (const auto loads = loads_.find(block_); loads != loads_.end()) emitLoads(loads->second);
    for (size_t i = 0; i < block.instrs.size(); i++) {
        const IR::Instr &instr = block.instrs[i];
        position_ = base_ + 1 + i;
        emitForcedExit();
        if (const auto stretch = stretches_.find({block_, i}); stretch != stretches_.end()) {
            emitStretch(stretch->second, block);
            restart_ = block.instrs[stretch->second.last].pc + 1;
            if (stretch->second.call) {
                base_ += block.instrs.size() + 2;
                return;
            }
            i = stretch->second.last;
            continue;
        }
        if (instr.op == IR::Op::Call) {
            for (const auto &[slot, test] : tests_[block_])
                emitTest(test, slot);
            emitCopies();
            continue;
        }
        if (instr.op == IR::Op::RepeatStep || instr.op == IR::Op::NumCompare) break;
        emitInstruction(instr);
        if ((instr.effects & IR::Writes) != 0) restart_ = instr.pc + 1;
    }
    position_ = base_ + 1 + block.instrs.size();
    base_ = position_ + 1;
    atEnd_ = true;
    if (returnAt_.count(block_) != 0) emitCopies();
    if (block.instrs.empty() || (block.instrs.back().effects & IR::Writes) == 0 || block.term == IR::Terminator::CondBr) emitForcedExit();
    emitTerminator(order);
    const BlockId next = following(order);
    while (!arrivals_.empty()) {
        const Arrival arrival = arrivals_.back();
        arrivals_.pop_back();
        lir::Label *here = lir::emitLabel(e_.c_);
        for (lir::Jump *jump : arrival.jumps)
            lir::setLabel(jump, here);
        emitStart(arrival.target, arrivals_.empty() ? next : IR::noBlock);
    }
}

void LoopCompiler::emitExits() {
    lir::Builder *c = e_.c_;
    std::map<int32_t, std::vector<lir::Jump *>> joined;
    for (const auto &[at, from] : exits_) {
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : from)
            lir::setLabel(jump, here);
        block_ = at.first;
        const Shape &shape = restarts_.at(at);
        emitStores(shape, true);
        ExitDescriptor &exit = e_.makeExit(at.second, static_cast<uint32_t>(BytecodeJit::Result::Interpret), stateOf(shape));
        exit.suppressReentry = true;
        lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&exit));
        joined[levelOf_[orderOf_.at(at.first)]].push_back(lir::emitJump(c, lir::JUMP));
    }
    for (const auto &[level, jumps] : joined) {
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : jumps)
            lir::setLabel(jump, here);
        emitCount(3);
        emitFlush(level);
        e_.exitJumps_.push_back(lir::emitJump(c, lir::JUMP));
    }
}

void LoopCompiler::emit() {
    lir::Builder *c = e_.c_;
    exitCount_ = &e_.code_.loopExits.emplace_back(0);
    base_ = 0;
    unsaved_.assign(homes_.size(), 1);
    emitEntry(levels_[0].door);
    for (size_t i = 0; i < blocks_.size(); i++) {
        bases_.push_back(base_);
        emitBlock(i);
    }
    for (Door *door : doors()) {
        if (door->load != nullptr) continue;
        emitEntry(*door);
        lir::setLabel(lir::emitJump(c, lir::JUMP), labels_[door->block]);
        for (lir::Jump *jump : door->reload)
            lir::setLabel(jump, door->load);
    }
    for (size_t i = 0; i < levels_.size(); i++)
        emitUnchecked(static_cast<int32_t>(i));
    for (const auto &[jump, target] : internal_)
        lir::setLabel(jump, labels_[target]);
    e_.addCold([this, c]() {
        for (Door *door : doors()) {
            if (door->decline.empty()) continue;
            lir::Label *here = lir::emitLabel(c);
            for (lir::Jump *jump : door->decline)
                lir::setLabel(jump, here);
            emitRetry();
            lir::setLabel(lir::emitJump(c, lir::JUMP), door->normal);
        }
        emitExits();
    });
}

} // namespace BytecodeJitInternal

#endif
