#pragma once
#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "blockExecutor.hpp"
#include "bytecode_analysis.hpp"
#include "ir/hir.hpp"
#include "ir/lir.hpp"
#include "jit_loop.hpp"
#include "jit_planner.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include "renderer.hpp"
#include "runtime.hpp"
#include "runtime/data/blueprint.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <log.hpp>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>

namespace BytecodeJitInternal {

namespace lir = BytecodeJitLir;

struct AbsValue {
    ValueEntry::Kind kind = ValueEntry::Opaque;
    uint32_t constant = 0;
    bool wholeIndex = false;
    int64_t indexOffset = 0;
};

struct FrameLocation {
    enum Where : uint8_t { Slot,
                           FloatReg,
                           WordReg,
                           Immediate };
    Where where = Slot;
    lir::Int reg = 0;
    double immediate = 0.0;
    ValueEntry::Kind kind = ValueEntry::Number;
    uint32_t reference = 0;
};

struct AbsState {
    uint32_t numbers = 0;
    uint32_t booleans = 0;
    std::vector<AbsValue> values;
    std::vector<StrEntry> strings;
    std::vector<InlineFrame> frames;
};

struct InlineInfo {
    bool ok = false;
    bool simple = false;
    std::vector<BytecodeJitIR::BlockId> blocks;
    uint32_t expanded = 0;
    uint32_t depth = 1;
    uint32_t wantsPlain = 0;
    uint32_t reserveNumbers = 0, reserveBooleans = 0, reserveValues = 0;
    bool returnsNumber = false;
    bool hasHalt = false;
};

struct InlineInstance {
    std::unordered_map<BytecodeIndex, BytecodeJitIR::BlockId> labels;
    uint32_t argBase = 0, argCount = 0;
    std::vector<AbsValue> arguments;
    AbsState prefix;
    std::vector<lir::Jump *> returns;
    bool wantsValue = false;
};

class Emitter {
  public:
    Emitter(const BytecodeChunk &chunk, const BytecodeLinkTable &link, BytecodeAnalysis &analysis, Planner &planner, Code &code, const lir::BackendOps &ops)
        : chunk_(chunk), link_(link), analysis_(analysis), plan_(planner), code_(code), ops_(ops) {}

    bool emit();

    bool giveUp(const std::string &why) const {
        if (const char *log = std::getenv("SE_JIT_LOG"); log != nullptr && std::string(log) != "0") Log::log("[jit] not compiled: " + why);
        return false;
    }

  private:
    friend class LoopCompiler;

    const BytecodeChunk &chunk_;
    const BytecodeLinkTable &link_;
    BytecodeAnalysis &analysis_;
    Planner &plan_;
    Code &code_;
    const lir::BackendOps &ops_;

    lir::Builder *c_ = nullptr;
    std::vector<lir::Label *> blockLabels_;
    std::vector<std::pair<lir::Jump *, BytecodeJitIR::BlockId>> pending_;
    std::map<BytecodeJitIR::BlockId, std::vector<lir::Jump *>> pendingInside_;

    struct Region {
        BytecodeIndex head = 0, tail = 0;
        std::vector<uint32_t> slots;
        int64_t counterSlot = -1;
        int64_t shadowSlot = -1;
        int64_t hoistList = -1;
        int64_t secondList = -1;
        bool span = false;
        int liveHead = -1;
        lir::Label *body = nullptr;
    };
    static constexpr int firstPin = 4;
    static constexpr size_t maxPins = std::min<size_t>(10, lir::floatRegisters - firstPin - 1);
    static constexpr size_t maxSpanPins = std::min<size_t>(6, maxPins);
    static_assert(lir::floatRegisters >= firstPin + 2, "the JIT needs four scratch floating point registers, one pin and one temporary");
    static_assert(lir::savedRegisters >= 6, "the JIT keeps the context, poll counter, repeat counter, shadow and list base and length in saved registers");
    static constexpr bool secondListInRegisters = lir::savedRegisters >= 8 && lir::integerRegisters >= 14;
    static_assert(offsetof(Context, slots) % 8 == 0, "number slots must be naturally aligned");

    static constexpr uint32_t minSpanInstructions = 4;
    std::deque<Region> regions_;
    std::vector<int32_t> regionOf_;
    const Region *active_ = nullptr;
    std::vector<std::pair<lir::Jump *, const Region *>> pendingBody_;
    bool pinViolation_ = false;
    const bool poisonPins_ = [] {
        const char *poison = std::getenv("SE_JIT_POISON");
        return poison != nullptr && std::string(poison) != "0";
    }();
    std::vector<lir::Jump *> exitJumps_;
    std::vector<lir::Jump *> leaveJumps_;
    std::vector<std::function<void()>> cold_;
    std::vector<int32_t> promotedIndex_;
    std::vector<bool> stringWritten_;
    std::vector<bool> fused_;
    BytecodeIndex fusedStringToValue_ = invalidBytecodeIndex;
    BytecodeIndex fusedJoinPc_ = invalidBytecodeIndex;
    StrEntry pendingJoinA_, pendingJoinB_;
    uint32_t pendingJoinAPosition_ = 0, pendingJoinBPosition_ = 0;
    BytecodeIndex fuseEnd_ = 0;

    AbsState state_;
    uint32_t maxNumbers_ = 0, maxBooleans_ = 0, maxValues_ = 0, maxStrings_ = 0;

    static constexpr lir::Word slotsOffset() { return static_cast<lir::Word>(offsetof(Context, slots)); }
    static lir::Word slotOffset(uint32_t slot) { return slotsOffset() + static_cast<lir::Word>(slot) * 8; }
    static lir::Word dirtyOffset(uint32_t k) { return lowWord(static_cast<lir::Word>(offsetof(Context, dirty)) + static_cast<lir::Word>(k) * 8); }
    static constexpr lir::Word warpOffset() { return static_cast<lir::Word>(offsetof(Context, warp)); }

    uint32_t numberSlot(uint32_t depth) const { return depth; }
    uint32_t booleanSlot(uint32_t depth) const { return code_.slotBooleans + depth; }
    uint32_t valueSlot(uint32_t depth) const { return code_.slotValues + depth; }
    uint32_t variableSlot(uint32_t k) const { return code_.slotVariables + k; }

    int pinOf(uint32_t slot) {
        if (active_ == nullptr) return -1;
        for (size_t i = 0; i < active_->slots.size(); i++) {
            if (active_->slots[i] == slot) return firstPin + static_cast<int>(i);
        }
        return -1;
    }
    void emitListExtent(lir::Int base, lir::Int count) {
        const Runtime::ListLayout &layout = Runtime::listLayout();
        lir::emitOp1(c_, lir::MOV, base, 0, lir::MEM1(lir::R0), layout.items);
        lir::emitOp1(c_, lir::MOV, count, 0, lir::MEM1(lir::R0), layout.items + static_cast<lir::Word>(sizeof(void *)));
        lir::emitOp2(c_, lir::SUB, count, 0, count, 0, base, 0);
        lir::emitOp2(c_, lir::LSHR, count, 0, count, 0, lir::IMM, layout.valueShift);
    }

    struct ListHome {
        lir::Int base = 0, count = 0;
        lir::Word baseOffset = 0, countOffset = 0;
    };
    static ListHome firstListHome() { return {lir::S4, lir::S5, 0, 0}; }
    static ListHome secondListHome() {
        if (secondListInRegisters) return {lir::S6, lir::S7, 0, 0};
        return {lir::MEM1(lir::S0), lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, secondListBase)), static_cast<lir::Word>(offsetof(Context, secondListCount))};
    }
    bool hoistedList(uint32_t list, ListHome &home) const {
        if (active_ == nullptr) return false;
        const bool second = active_->secondList == static_cast<int64_t>(list);
        if (!second && active_->hoistList != static_cast<int64_t>(list)) return false;
        home = second ? secondListHome() : firstListHome();
        return true;
    }

    void emitHoistLoad() {
        if (active_ == nullptr) return;
        emitHoistLoad(active_->hoistList, firstListHome());
        emitHoistLoad(active_->secondList, secondListHome());
    }
    void emitHoistLoad(int64_t list, const ListHome &home) {
        if (list < 0) return;
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, lists));
        lir::Jump *none = lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::R0), static_cast<lir::Word>(list) * static_cast<lir::Word>(sizeof(void *)));
        lir::Jump *missing = lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
        emitListExtent(lir::R1, lir::R2);
        lir::emitOp1(c_, lir::MOV, home.base, home.baseOffset, lir::R1, 0);
        lir::emitOp1(c_, lir::MOV, home.count, home.countOffset, lir::R2, 0);
        lir::Jump *loaded = lir::emitJump(c_, lir::JUMP);
        lir::Label *zero = lir::emitLabel(c_);
        lir::setLabel(none, zero);
        lir::setLabel(missing, zero);
        lir::emitOp1(c_, lir::MOV, home.base, home.baseOffset, lir::IMM, 0);
        lir::emitOp1(c_, lir::MOV, home.count, home.countOffset, lir::IMM, 0);
        lir::setLabel(loaded, lir::emitLabel(c_));
    }

    bool isCounterPin(uint32_t slot) const { return active_ != nullptr && active_->counterSlot == static_cast<int64_t>(slot); }

    bool wholeCounterAt(BytecodeIndex pc) const {
        if (!wide || pc < 2 || chunk_.instructions[pc - 1].op != BytecodeOp::ConvertNumberToValue || chunk_.instructions[pc - 2].op != BytecodeOp::PushConstNumber || analysis_.isBlockStart(pc - 1)) return false;
        const double start = chunk_.numberConstants[chunk_.instructions[pc - 2].a];
        if (!std::isfinite(start) || start != std::floor(start) || std::fabs(start) >= 4503599627370496.0) return false;
        for (BytecodeIndex q = 0; q < pc; q++) {
            if (plan_.supported[q] && isJump(chunk_.instructions[q].op) && chunk_.instructions[q].a == pc) return false;
        }
        return true;
    }

    bool emitFrameExit(BytecodeIndex pc, uint32_t result, const std::vector<BytecodeJitIR::ValueId> &frame, const std::function<FrameLocation(BytecodeJitIR::ValueId)> &locate);
    bool lowerBlock(BytecodeJitIR::BlockId blockId);
    void surveyLowering() const;
    bool testFrameExit(BytecodeIndex pc, bool conditional = false);
    uint32_t lowered_ = 0;
    std::vector<uint8_t> lowerSkip_;

    void emitEntryCounterNormalization(BytecodeIndex pc);

    bool entryOnlyRepeatAt(BytecodeIndex pc) const {
        if (!wide || pc < 1 || pc >= chunk_.instructions.size() || chunk_.instructions[pc].op != BytecodeOp::RepeatCheck || chunk_.instructions[pc - 1].op != BytecodeOp::ConvertNumberToValue || !plan_.supported[pc - 1] || analysis_.isBlockStart(pc - 1)) return false;
        for (BytecodeIndex q = 0; q < pc; q++) {
            if (plan_.supported[q] && isJump(chunk_.instructions[q].op) && chunk_.instructions[q].a == pc) return false;
        }
        return true;
    }

    int poolIndex(double value) {
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof bits);
        if (bits == 0) return -1;
        for (size_t i = 0; i < code_.pool.size(); i++) {
            uint64_t other;
            std::memcpy(&other, &code_.pool[i], sizeof other);
            if (other == bits) return static_cast<int>(i);
        }
        if (code_.pool.size() >= constantPoolSize) return -1;
        code_.pool.push_back(value);
        return static_cast<int>(code_.pool.size() - 1);
    }
    static lir::Word poolOffset(int index) { return static_cast<lir::Word>(offsetof(Context, pool)) + static_cast<lir::Word>(index) * 8; }

    static bool exactReciprocal(double c) {
        int exponent;
        return std::isfinite(c) && c != 0.0 && std::fabs(std::frexp(c, &exponent)) == 0.5 && exponent > -1000 && exponent < 1000;
    }
    static double poolValue(NativeShape shape, double c) { return shape == NativeShape::Divide && exactReciprocal(c) ? 1.0 / c : c; }
    static lir::Int poolOp(NativeShape shape, double c) {
        switch (shape) {
        case NativeShape::Add:
            return lir::ADD_F64;
        case NativeShape::Subtract:
            return lir::SUB_F64;
        case NativeShape::Multiply:
            return lir::MUL_F64;
        default:
            return exactReciprocal(c) ? lir::MUL_F64 : lir::DIV_F64;
        }
    }
    bool poolOperandFollows(BytecodeIndex pc) {
        if (pc + 1 >= chunk_.instructions.size() || analysis_.isBlockStart(pc + 1)) return false;
        const BytecodeInstruction &next = chunk_.instructions[pc + 1];
        if (next.op != BytecodeOp::CallNativeNumber) return false;
        const NativeShape shape = plan_.nativeShape(next);
        if (shape != NativeShape::Add && shape != NativeShape::Subtract && shape != NativeShape::Multiply && shape != NativeShape::Divide) return false;
        return poolIndex(poolValue(shape, chunk_.numberConstants[chunk_.instructions[pc].a])) >= 0;
    }

    bool shadowChangeFollows(BytecodeIndex pc) {
        if (!shadowSupported || active_ == nullptr || active_->shadowSlot < 0 || pc + 1 >= chunk_.instructions.size() || analysis_.isBlockStart(pc + 1)) return false;
        const BytecodeInstruction &next = chunk_.instructions[pc + 1];
        if (next.op != BytecodeOp::ChangeVarNumber) return false;
        const uint32_t slot = variableSlot(promoted(next.a));
        return active_->shadowSlot == static_cast<int64_t>(slot) && pinOf(slot) >= 0;
    }

    bool constantModFollows(BytecodeIndex pc) const {
        if (!wide || pc + 1 >= chunk_.instructions.size() || analysis_.isBlockStart(pc + 1)) return false;
        const BytecodeInstruction &next = chunk_.instructions[pc + 1];
        if (next.op != BytecodeOp::CallNativeNumber || plan_.nativeShape(next) != NativeShape::NumberNumber || plan_.opcodeName(next.a) != "operator_mod") return false;
        return constantModDivisor(chunk_.numberConstants[chunk_.instructions[pc].a]);
    }
    static bool constantModDivisor(double divisor) { return std::fabs(divisor) >= 2.0 && std::fabs(divisor) < 2147483648.0 && divisor == std::floor(divisor); }

    bool insideActive(BytecodeIndex target) const { return active_ != nullptr && target >= active_->head && target <= active_->tail; }

    int liveNumbersAt(BytecodeIndex pc) const {
        BytecodeAbstractState state;
        if (active_ == nullptr || !active_->span || pc >= chunk_.instructions.size() || !analysis_.stateBefore(pc, state)) return -1;
        return static_cast<int>(state.numbers);
    }

    void emitSpill(int live = -1) {
        if (active_ == nullptr) return;
        for (size_t i = 0; i < active_->slots.size() && (live < 0 || static_cast<int>(i) < live); i++)
            lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::S0), slotOffset(active_->slots[i]), lir::FR(firstPin + static_cast<int>(i)), 0);
        if (active_->counterSlot >= 0) {
            lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, lir::FR(firstPin + maxPins), 0, lir::S3, 0);
            lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::S0), slotOffset(static_cast<uint32_t>(active_->counterSlot)), lir::FR(firstPin + maxPins), 0);
        }
    }
    bool startsInsideRegion(BytecodeJitIR::BlockId id) const {
        const BytecodeIndex pc = hir_.function.blocks[id].startPc;
        return regionOf_[pc] >= 0 && pc != regions_[regionOf_[pc]].head;
    }
    lir::Label *emitRegionEntry(BytecodeJitIR::BlockId id, lir::Label *block) {
        const BytecodeIndex pc = hir_.function.blocks[id].startPc;
        lir::Label *entry = lir::emitLabel(c_);
        active_ = &regions_[regionOf_[pc]];
        emitReload(liveNumbersAt(pc));
        emitHoistLoad();
        active_ = nullptr;
        lir::setLabel(lir::emitJump(c_, lir::JUMP), block);
        return entry;
    }
    void emitReload(int live = -1) {
        if (active_ == nullptr) return;
        for (size_t i = 0; i < active_->slots.size() && (live < 0 || static_cast<int>(i) < live); i++)
            lir::emitFOp1(c_, lir::MOV_F64, lir::FR(firstPin + static_cast<int>(i)), 0, lir::MEM1(lir::S0), slotOffset(active_->slots[i]));
        if (active_->counterSlot >= 0) {
            lir::emitFOp1(c_, lir::MOV_F64, lir::FR(firstPin + maxPins), 0, lir::MEM1(lir::S0), slotOffset(static_cast<uint32_t>(active_->counterSlot)));
            lir::emitFOp1(c_, lir::CONV_SW_FROM_F64, lir::S3, 0, lir::FR(firstPin + maxPins), 0);
        }
        emitShadowSync();
    }

    static constexpr lir::Word shadowNone = static_cast<lir::Word>(std::numeric_limits<int64_t>::min());
    static constexpr bool shadowSupported = wide;

    void emitShadowSync() {
        if (!shadowSupported || active_ == nullptr || active_->shadowSlot < 0) return;
        const int pin = pinOf(static_cast<uint32_t>(active_->shadowSlot));
        if (pin < 0) return;
        const lir::Int variable = lir::FR(pin), probe = lir::FR(firstPin + maxPins);
        lir::emitFOp1(c_, lir::CONV_SW_FROM_F64, lir::S1, 0, variable, 0);
        lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, probe, 0, lir::S1, 0);
        lir::Jump *fractional = lir::emitFCmp(c_, lir::UNORDERED_OR_NOT_EQUAL, probe, 0, variable, 0);
        lir::emitOp2(c_, lir::ADD, lir::S1, 0, lir::S1, 0, lir::IMM, static_cast<lir::Word>(1) << 52);
        lir::Jump *large = lir::emitCmp(c_, lir::GREATER, lir::S1, 0, lir::IMM, static_cast<lir::Word>(1) << 53);
        lir::emitOp2(c_, lir::SUB, lir::S1, 0, lir::S1, 0, lir::IMM, static_cast<lir::Word>(1) << 52);
        lir::Jump *done = lir::emitJump(c_, lir::JUMP);
        lir::Label *none = lir::emitLabel(c_);
        lir::setLabel(fractional, none);
        lir::setLabel(large, none);
        lir::emitOp1(c_, lir::MOV, lir::S1, 0, lir::IMM, shadowNone);
        lir::setLabel(done, lir::emitLabel(c_));
    }

    bool profPcs_ = std::getenv("SE_PROF_PCS") != nullptr;
    std::vector<std::pair<BytecodeIndex, lir::Label *>> pcLabels_;
    void addCold(std::function<void()> fn) {
        const Region *region = active_;
        InlineInstance *inlined = inline_;
        const BytecodeIndex coldPc = currentPc_;
        cold_.push_back([this, region, inlined, coldPc, fn = std::move(fn)]() {
            active_ = region;
            inline_ = inlined;
            if (profPcs_) pcLabels_.push_back({coldPc, lir::emitLabel(c_)});
            fn();
            active_ = nullptr;
            inline_ = nullptr;
        });
    }

    void pendJump(lir::Jump *jump, BytecodeIndex target) {
        if (active_ != nullptr && !insideActive(target)) {
            addCold([this, jump, target]() {
                lir::setLabel(jump, lir::emitLabel(c_));
                emitSpill(liveNumbersAt(target));
                pending_.push_back({lir::emitJump(c_, lir::JUMP), labelFor(target)});
            });
        } else if (active_ != nullptr && target == active_->head) {
            pendingBody_.push_back({jump, active_});
        } else {
            pending_.push_back({jump, labelFor(target)});
        }
    }
    void pendUnconditional(BytecodeIndex target) {
        if (active_ != nullptr && !insideActive(target)) emitSpill(liveNumbersAt(target));
        pendJump(lir::emitJump(c_, lir::JUMP), target);
    }

    void loadF(lir::Int reg, uint32_t slot) {
        if (const int pin = pinOf(slot); pin >= 0) lir::emitFOp1(c_, lir::MOV_F64, reg, 0, lir::FR(pin), 0);
        else if (isCounterPin(slot)) lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, reg, 0, lir::S3, 0);
        else lir::emitFOp1(c_, lir::MOV_F64, reg, 0, lir::MEM1(lir::S0), slotOffset(slot));
    }
    void storeF(uint32_t slot, lir::Int reg) {
        if (isCounterPin(slot)) pinViolation_ = true;
        if (const int pin = pinOf(slot); pin >= 0) lir::emitFOp1(c_, lir::MOV_F64, lir::FR(pin), 0, reg, 0);
        else lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::S0), slotOffset(slot), reg, 0);
    }
    void loadW(lir::Int reg, uint32_t slot) {
        if (pinOf(slot) >= 0 || isCounterPin(slot)) pinViolation_ = true;
        lir::emitOp1(c_, lir::MOV, reg, 0, lir::MEM1(lir::S0), lowWord(slotOffset(slot)));
    }
    void storeW(uint32_t slot, lir::Int reg) {
        if (pinOf(slot) >= 0 || isCounterPin(slot)) pinViolation_ = true;
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), lowWord(slotOffset(slot)), reg, 0);
        if (!wide) lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), highWord(slotOffset(slot)), lir::IMM, 0);
    }
    void storeImmW(uint32_t slot, lir::Word value) {
        if (pinOf(slot) >= 0 || isCounterPin(slot)) pinViolation_ = true;
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), lowWord(slotOffset(slot)), lir::IMM, value);
        if (!wide) lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), highWord(slotOffset(slot)), lir::IMM, 0);
    }
    void storeFlag(uint32_t slot, lir::Int flag) {
        lir::emitOpFlags(c_, lir::MOV, lir::MEM1(lir::S0), lowWord(slotOffset(slot)), flag);
        if (!wide) lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), highWord(slotOffset(slot)), lir::IMM, 0);
    }
    void storeImmF(uint32_t slot, double value) {
        if (const int pin = pinOf(slot); pin >= 0) {
            lir::emitFSet64(c_, lir::FR(pin), value);
            return;
        }
        lir::emitFSet64(c_, lir::FR0, value);
        storeF(slot, lir::FR0);
    }

    lir::Int readF(uint32_t slot, lir::Int scratch) {
        if (const int pin = pinOf(slot); pin >= 0) return lir::FR(pin);
        loadF(scratch, slot);
        return scratch;
    }
    lir::Int destF(uint32_t slot, lir::Int scratch) {
        const int pin = pinOf(slot);
        return pin >= 0 ? lir::FR(pin) : scratch;
    }
    void commitF(uint32_t slot, lir::Int reg) {
        if (pinOf(slot) < 0) storeF(slot, reg);
    }
    lir::Int moveF(uint32_t to, uint32_t from) {
        const int pinTo = pinOf(to), pinFrom = pinOf(from);
        if (pinTo >= 0 && pinFrom >= 0) {
            lir::emitFOp1(c_, lir::MOV_F64, lir::FR(pinTo), 0, lir::FR(pinFrom), 0);
            return lir::FR(pinTo);
        }
        if (pinTo >= 0) {
            loadF(lir::FR(pinTo), from);
            return lir::FR(pinTo);
        }
        if (pinFrom >= 0) {
            storeF(to, lir::FR(pinFrom));
            return lir::FR(pinFrom);
        }
        loadF(lir::FR0, from);
        storeF(to, lir::FR0);
        return lir::FR0;
    }

    BytecodeJitIR::BuildResult hir_;
    std::vector<std::pair<uint32_t, uint32_t>> instructionAt_;
    void prepareHir();
    std::vector<InlineInfo> inlineInfo_;
    InlineInstance *inline_ = nullptr;
    std::deque<InlineInstance> inlineInstances_;
    bool inlineAbort_ = false;
    uint32_t inlinedInstructions_ = 0;
    std::vector<uint8_t> recursive_;
    void findRecursive();
    uint32_t inlineReserveNumbers_ = 0, inlineReserveBooleans_ = 0, inlineReserveValues_ = 0;
    void computeInlinable();
    bool inlineSite(BytecodeIndex pc, const BytecodeInstruction &instr, const CallDescriptor &call) const;
    bool emitInlineCall(BytecodeIndex pc, const BytecodeInstruction &instr, const CallDescriptor &call, std::vector<lir::Jump *> &slow);
    bool inlineEntryState(BytecodeIndex pc, AbsState &out) const;
    void emitInlineReturn(BytecodeIndex pc, bool isReturn);
    BytecodeJitIR::BlockId labelFor(BytecodeIndex pc) const;
    std::vector<BytecodeJitIR::BlockId> blockAt_;
    BytecodeJitIR::BlockId blockStartingAt(BytecodeIndex pc) const {
        if (pc >= blockAt_.size() || blockAt_[pc] == BytecodeJitIR::noBlock || hir_.function.blocks[blockAt_[pc]].startPc != pc) return BytecodeJitIR::noBlock;
        return blockAt_[pc];
    }
    const BytecodeJitIR::Instr *irInstruction(BytecodeIndex pc) const;
    bool valueNonNan(BytecodeJitIR::ValueId v) const { return v < hir_.function.values.size() && hir_.function.values[v].nonNaN; }
    bool topNumberNonNan(BytecodeIndex pc) const;
    bool boxedNumberNonNan(BytecodeIndex pc) const;

    int32_t comparedVariable(BytecodeIndex compare, uint32_t fromTop) const {
        BytecodeAbstractState state;
        if (!analysis_.stateBefore(compare, state) || state.values.size() < fromTop) return -1;
        const size_t depth = state.values.size() - fromTop;
        BytecodeIndex push = compare;
        while (push > 0) {
            push--;
            if (fromTop == 1 || !analysis_.stateBefore(push, state) || state.values.size() <= depth) break;
        }
        const BytecodeInstruction &instr = chunk_.instructions[push];
        return instr.op == BytecodeOp::PushVarValue && instr.a < promotedIndex_.size() ? promotedIndex_[instr.a] : -1;
    }

    bool strictVarOperand(BytecodeIndex compare) const {
        for (uint32_t fromTop = 1; fromTop <= 2; fromTop++) {
            if (const int32_t k = comparedVariable(compare, fromTop); k >= 0 && code_.strictNaN[k]) return true;
        }
        return false;
    }

    void guardNanWrite(lir::Int reg, BytecodeIndex next, uint32_t k) {
        (void)next;
        lir::Jump *nan = lir::emitFCmp(c_, lir::UNORDERED, reg, 0, reg, 0);
        lir::Label *back = lir::emitLabel(c_);
        addCold([this, nan, back, k]() {
            lir::setLabel(nan, lir::emitLabel(c_));
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
            lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, static_cast<lir::Word>(k));
            callHelper(reinterpret_cast<void *>(&Runtime::jitSetNaN), LIR_ARGS2V(P, W));
            lir::setLabel(lir::emitJump(c_, lir::JUMP), back);
        });
    }

    void nanToZero(lir::Int reg) {
        lir::Jump *nan = lir::emitFCmp(c_, lir::UNORDERED, reg, 0, reg, 0);
        lir::Label *back = lir::emitLabel(c_);
        addCold([this, nan, back, reg]() {
            lir::setLabel(nan, lir::emitLabel(c_));
            lir::emitFSet64(c_, reg, 0.0);
            lir::setLabel(lir::emitJump(c_, lir::JUMP), back);
        });
    }

    void callPureHelper(void *fn, lir::Int argTypes) {
        if (active_ == nullptr) {
            callHelper(fn, argTypes);
            return;
        }
        for (size_t i = 0; i < active_->slots.size(); i++)
            lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::S0), slotOffset(active_->slots[i]), lir::FR(firstPin + static_cast<int>(i)), 0);
        lir::emitICall(c_, lir::CALL, argTypes, lir::IMM, reinterpret_cast<lir::Word>(fn));
        for (size_t i = 0; i < active_->slots.size(); i++) {
            if (poisonPins_) lir::emitFSet64(c_, lir::FR(firstPin + static_cast<int>(i)), -123456.789);
            lir::emitFOp1(c_, lir::MOV_F64, lir::FR(firstPin + static_cast<int>(i)), 0, lir::MEM1(lir::S0), slotOffset(active_->slots[i]));
        }
    }
    void callHelper(void *fn, lir::Int argTypes) {
        emitSpill();
        lir::emitICall(c_, lir::CALL, argTypes, lir::IMM, reinterpret_cast<lir::Word>(fn));
        if (poisonPins_ && active_ != nullptr) {
            for (size_t i = 0; i < active_->slots.size(); i++)
                lir::emitFSet64(c_, lir::FR(firstPin + static_cast<int>(i)), -123456.789);
            if (shadowSupported && active_->shadowSlot >= 0) lir::emitOp1(c_, lir::MOV, lir::S1, 0, lir::IMM, 123456);
        }
        emitReload();
    }
    void findRegions();
    void planLoops();
    std::map<BytecodeIndex, LoopCompiler> loops_;
    std::map<BytecodeIndex, LoopCompiler::Door *> loopHeads_;
    std::vector<std::pair<lir::Jump *, BytecodeIndex>> pendingNormal_;
    bool leavesScript(BytecodeIndex pc, BytecodeIndex tail) const;

    void resetState(BytecodeIndex pc);
    bool stateUnknown_ = false;
    bool stateFromBlockParameters(BytecodeIndex pc, AbsState &out) const;
    AbsState stateAfterPop(const AbsState &s) const { return s; }
    void emitExitAt(BytecodeIndex pc, uint32_t result, const AbsState &state, bool suppressReentry = false);
    void emitIsland(BytecodeIndex pc, const BytecodeInstruction &instr);
    void emitJumpTo(lir::Jump *jump, BytecodeIndex target, const AbsState &stateAtTarget, bool backEdge);
    void emitBackEdgeThenJump(BytecodeIndex target, const AbsState &stateAtTarget);
    void emitInstruction(BytecodeIndex pc);
    void emitCompareValue(BytecodeCompareKind kind, uint32_t a, uint32_t b);

    static ValueEntry describe(const AbsValue &v) {
        ValueEntry e;
        e.kind = v.kind;
        e.constant = v.constant;
        return e;
    }

    StringOp &newStringOp(StringOp::Kind kind) {
        StringOp &op = code_.stringOps.emplace_back();
        op.kind = kind;
        return op;
    }

    bool emitInlineAppend(StringOp &op);
    void emitPoolEntry();
    static lir::Word typedNumberTag();
    void emitMarkShadow(uint32_t k);
    void emitShadowStored(uint32_t k, bool number);
    void emitStoreTextNumber(uint32_t k, bool tagLoaded, std::vector<lir::Jump *> &slow);
    void emitMoveText(uint32_t k, uint32_t position, std::vector<lir::Jump *> &slow);
    void emitStoreBoxed(const AbsValue &source, const ShadowDescriptor &shadow, BytecodeIndex next);
    void emitLetterOfPooled(uint32_t numberIn, uint32_t outPosition, std::vector<lir::Jump *> &slow);
    void emitLetterAt(uint32_t numberIn, uint32_t outPosition, std::vector<lir::Jump *> &slow);
    void emitLetter(StringOp &op);
    bool emitLetterTable(StringOp &op);
    void emitContains(StringOp &op);
    bool emitLetterAppend(StringOp &op);
    bool emitStoreText(StringOp &op);
    void emitStringToNumber(StringOp &op);
    void emitTextResult(StringOp &op, StringOp::Kind number, BytecodeIndex conversion);
    void emitColdStringOp(StringOp &op, std::vector<lir::Jump *> slow);
    static lir::Word letterOffset(uint32_t position) { return static_cast<lir::Word>(offsetof(Context, letters) + position * sizeof(int32_t)); }
    bool canAbsorb(BytecodeIndex pc, BytecodeOp op) const;
    std::map<std::tuple<uint32_t, int, bool>, const uint8_t *> letterTables_;
    BytecodeIndex absorbedEnd_ = 0, absorbedFrom_ = 0;
    BytecodeIndex fusionEnd_ = invalidBytecodeIndex;

    void callStringOp(StringOp &op) {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&op));
        void *helper = reinterpret_cast<void *>(&Runtime::jitStringOp);
        if (op.kind == StringOp::Compare) helper = reinterpret_cast<void *>(&Runtime::jitStringCompare);
        else if (op.kind == StringOp::LetterOfVariable) helper = reinterpret_cast<void *>(&Runtime::jitLetterOfVariable);
        else if (op.kind == StringOp::Contains) helper = reinterpret_cast<void *>(&Runtime::jitContains);
        else if (op.kind == StringOp::LetterOf) helper = reinterpret_cast<void *>(&Runtime::jitLetterOf);
        else if (op.kind == StringOp::AppendVariable) helper = reinterpret_cast<void *>(&Runtime::jitStringAppend);
        callHelper(helper, LIR_ARGS2V(P, P));
    }

    void ensureVariableNumber(BytecodeIndex variable) {
        if (!stringWritten_[variable]) return;
        const uint32_t k = promoted(variable);
        lir::Jump *holdsString = lir::emitCmp(c_, lir::EQUAL, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::String);
        lir::Label *back = lir::emitLabel(c_);
        addCold([this, holdsString, back, k]() {
            lir::setLabel(holdsString, lir::emitLabel(c_));
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::textVariables[k].numberValid));
            lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R0), 0);
            lir::setLabel(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0), back);
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
            lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, k);
            callHelper(reinterpret_cast<void *>(&Runtime::jitEnsureStringNumber), LIR_ARGS2V(P, W));
            lir::setLabel(lir::emitJump(c_, lir::JUMP), back);
        });
    }

    void callListHelper(void *fn, ListOpDescriptor &op, lir::Int argTypes) {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&op));
        callHelper(fn, argTypes);
    }
    void emitCompareJump(const BytecodeInstruction &instr, BytecodeIndex pc);
    BytecodeIndex fr0ItemPc_ = invalidBytecodeIndex;
    std::vector<const CallDescriptor *> restores_;
    std::unordered_map<BytecodeIndex, uint32_t> restoreAt_;
    void planCall(CallDescriptor &call) const;
    bool runsWithoutRefresh(BytecodeIndex pc) const;
    bool hasArguments(BytecodeIndex pc) const;
    void shareRestore(CallDescriptor &call);
    void emitSlowCall(const CallDescriptor &call, BytecodeJitIR::BlockId target);
    void emitNativeCall(const CallDescriptor &call, BytecodeIndex target, std::vector<lir::Jump *> &slow);
    void emitCallRestore(const CallDescriptor &call, lir::Label *continuation);
    void emitNativeReturn(const ReturnDescriptor &ret, std::vector<lir::Jump *> &slow);
    enum class Rounding { Floor,
                          Ceiling,
                          Round };
    std::vector<lir::Jump *> emitRoundingSteps(Rounding kind);
    void emitInlineRounding(Rounding kind, uint32_t slot, std::function<void()> general);
    static bool isSineOrCosine(const BytecodeInstruction &instr) {
        return instr.op == BytecodeOp::MathOp && (instr.b == static_cast<BytecodeIndex>(BytecodeMathOp::Sin) || instr.b == static_cast<BytecodeIndex>(BytecodeMathOp::Cos));
    }
    bool trigPairsFound_ = false;
    std::unordered_map<BytecodeIndex, TrigPair *> trigPairs_;
    bool trigAngle(BytecodeIndex pc, std::vector<uint64_t> &key) const;
    TrigPair *sharedTrig(BytecodeIndex pc);
    lir::Jump *emitTrigLoad(const TrigPair *pair, bool cosine, lir::Label *&loaded);
    struct Operand {
        bool immediate = false;
        uint32_t slot = 0;
        double value = 0;
        int reg = -1;
        bool ordered = false;
        bool wholeIndex = false;
        int64_t indexOffset = 0;
        bool slowIsEmpty = false;
    };
    struct ItemShortcut {
        lir::Jump *jump = nullptr;
        std::vector<lir::Jump *> empty;
        std::vector<lir::Jump *> shadow;
        std::vector<lir::Jump *> constantKind;
        uint32_t variable = 0;
        uint32_t constId = 0;
        bool numberLike = false;
        bool emptyEqual = false;
        int finiteOperand = -1;
        bool equality = true;
        bool retry = false;
        bool booleanRetry = false;
        int tempPosition = -1;
        std::vector<lir::Jump *> temp;
        bool guardOther = false;
        AbsValue other;
        uint32_t otherPosition = 0;
        bool active() const { return jump != nullptr || !shadow.empty() || !constantKind.empty() || !temp.empty(); }
    };
    using Shortcuts = std::vector<ItemShortcut>;
    void guardListItemNumber(const AbsValue &entry, uint32_t position, std::vector<lir::Jump *> &notPlain, ItemShortcut *shortcut = nullptr);
    bool itemShortcutFor(BytecodeIndex compare, const AbsValue &other, bool otherIsLast, int otherIndex, ItemShortcut &out) const;
    bool varShortcutFor(BytecodeIndex compare, uint32_t depth, int varIndex, ItemShortcut &out) const;
    void emitShortcutCold(const ItemShortcut &shortcut, const Operand operands[2], const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &toGeneral, const std::function<void()> &retry = {}, const std::function<void()> &retryJump = {});
    bool tempShortcutFor(uint32_t depth, int side, BytecodeCompareKind kind, ItemShortcut &out) const;
    bool itemRetryOk() const;
    const Value *itemStringConstant(const AbsValue &item, const AbsValue &other) const;
    void emitItemStringChecks(const AbsValue &item, uint32_t position, const Value &constant, const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &general);
    void loadOperand(lir::Int reg, const Operand &operand);
    void emitCompareBranch(BytecodeCompareKind kind, bool jumpIfTrue, BytecodeIndex target, bool backEdge, Operand a, Operand b, const AbsState &atTarget);
    void emitCompareBranchFloat(BytecodeCompareKind kind, bool jumpIfTrue, BytecodeIndex target, bool backEdge, Operand a, Operand b, const AbsState &atTarget);
    bool fedCompare(BytecodeIndex compare, Operand &a, Operand &b) const;
    bool convertFeedsStore(BytecodeIndex convert) const {
        const BytecodeIndex next = convert + 1;
        return next < chunk_.instructions.size() && chunk_.instructions[convert].op == BytecodeOp::ConvertNumberToValue && chunk_.instructions[next].op == BytecodeOp::StoreVarValue && plan_.supported[next] && !analysis_.isBlockStart(next) && plan_.entryOf[next] < 0;
    }
    bool feedsVarStore(BytecodeIndex push) const {
        const BytecodeIndex next = push + 1;
        if (next >= chunk_.instructions.size() || chunk_.instructions[next].op != BytecodeOp::StoreVarValue || !plan_.supported[next] || analysis_.isBlockStart(next) || plan_.entryOf[next] >= 0) return false;
        const int64_t source = plan_.promotedVariable(chunk_.instructions[push]);
        return source >= 0 && static_cast<size_t>(source) < promotedIndex_.size() && promotedIndex_[source] >= 0 && static_cast<uint32_t>(promotedIndex_[source]) < code_.promoted.size();
    }
    bool numberFedStore(BytecodeIndex store) const { return store > 0 && convertFeedsStore(store - 1); }
    bool feedsCompare(BytecodeIndex push) const {
        Operand a, b;
        return (push + 2 < chunk_.instructions.size() && fedCompare(push + 2, a, b)) || (push + 1 < chunk_.instructions.size() && fedCompare(push + 1, a, b));
    }
    bool fusableBranch(BytecodeIndex pc, bool &jumpIfTrue, BytecodeIndex &jumpPc) const;

    struct CondNode {
        enum Kind : uint8_t { Leaf,
                              Not,
                              And,
                              Or } kind = Leaf;
        BytecodeIndex rangeStart = 0, compare = 0;
        int a = -1, b = -1;
    };
    struct CondTree {
        std::vector<CondNode> nodes;
        int root = -1;
        BytecodeIndex jump = 0;
    };
    struct CondLabel {
        lir::Label *label = nullptr;
        std::vector<lir::Jump *> pending;
    };
    struct CondTarget {
        enum Kind : uint8_t { Fall,
                              Label,
                              Bytecode } kind = Fall;
        CondLabel *label = nullptr;
        BytecodeIndex pc = 0;
        bool backEdge = false;
        std::shared_ptr<AbsState> state;
    };
    bool suppressFusion_ = false;
    std::map<BytecodeIndex, CondTree> conditions_;
    std::vector<uint8_t> condLeaf_;
    std::deque<CondLabel> condLabels_;
    bool conditionOperandOk(BytecodeIndex pc) const;
    bool drawsRandom(const BytecodeInstruction &instr) const;
    void buildConditions();
    bool parseCondition(BytecodeIndex jump, CondTree &tree, BytecodeIndex &start) const;
    void emitCondition(const CondTree &tree, BytecodeIndex start);
    void emitCond(const CondTree &tree, int id, const CondTarget &whenTrue, const CondTarget &whenFalse, bool fallIsTrue);
    void emitLeaf(const CondTree &tree, const CondNode &node, const CondTarget &target, bool jumpIfTrue);
    void emitLeafTest(BytecodeCompareKind kind, bool jumpIfTrue, Operand a, Operand b, const CondTarget &target, const std::vector<lir::Jump *> &notPlain = {}, const CompareDescriptor *general = nullptr, const Shortcuts &shortcuts = {});
    bool emitLeafItemString(BytecodeCompareKind kind, bool jumpIfTrue, uint32_t depth, const CondTarget &target);
    void emitLeafTestFloat(BytecodeCompareKind kind, bool jumpIfTrue, Operand a, Operand b, const CondTarget &target, const std::vector<lir::Jump *> &notPlain, const CompareDescriptor *general, const Shortcuts &shortcuts = {});
    std::array<AbsValue, 2> compared_;
    bool emitTextKey(const AbsValue &entry, uint32_t position, lir::Int key, uint32_t sameId, const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &general);
    void emitTextCompare(const CompareDescriptor &compare, const std::array<AbsValue, 2> &sides, const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &general);
    void emitCompareGeneral(const CompareDescriptor &compare, const std::array<AbsValue, 2> &sides, const std::function<void(lir::Jump *, bool)> &outcome);
    static bool guardable(const AbsValue &entry, const Code &code, const BytecodeChunk &chunk);
    static bool numericTextConstant(const Value &constant);
    int textConstantSide(BytecodeCompareKind kind, uint32_t depth) const;
    void emitTextConstantCompare(uint32_t depth, int side, std::vector<lir::Jump *> &general, std::vector<lir::Jump *> &notEqual);
    bool emitLeafTextConstant(BytecodeCompareKind kind, bool jumpIfTrue, uint32_t depth, const CondTarget &target);
    void routeJump(lir::Jump *jump, const CondTarget &target);
    void routeUnconditional(const CondTarget &target);
    void bindCondLabel(CondLabel &label);
    void emitNative(const BytecodeInstruction &instr, NativeShape shape);
    bool emitInlineMotion(const BytecodeInstruction &instr, NativeShape shape);
    void emitInlineMod(const BytecodeInstruction &instr);
    bool guardPlainNumber(const AbsValue &entry, uint32_t position, std::vector<lir::Jump *> &notPlain, ItemShortcut *shortcut = nullptr, bool allowBoolean = false);
    bool numericConstantEntry(const AbsValue &entry) const;
    static Operand itemIndex(const AbsValue &item, uint32_t slot) { return {false, slot, 0, -1, false, item.wholeIndex, item.indexOffset, true}; }
    struct IndexTerm {
        int64_t variable = -1;
        int64_t offset = 0;
        BytecodeIndex start = 0;
    };
    bool parseIndexTerm(BytecodeIndex end, int depth, IndexTerm &out) const;
    bool parseIndex(BytecodeIndex user, IndexTerm &out) const { return user > 0 && !analysis_.isBlockStart(user) && parseIndexTerm(user - 1, 0, out) && out.variable >= 0; }
    bool wholeIndexAt(BytecodeIndex user, int64_t &offset) const;
    void emitListItemAddress(uint32_t slot, const Operand &index, std::vector<lir::Jump *> &slow);
    bool valueToStringFeedsLetterOfJoin(BytecodeIndex pc) const;
    bool listItemConsumedByCompare(BytecodeIndex item) const {
        const auto &code = chunk_.instructions;
        if (item + 2 >= code.size() || (code[item + 1].op != BytecodeOp::PushConstValue && code[item + 1].op != BytecodeOp::PushVarValue)) return false;
        const BytecodeOp consumer = code[item + 2].op;
        if (consumer != BytecodeOp::ValueEquals && consumer != BytecodeOp::ValueLess && consumer != BytecodeOp::ValueGreater) return false;
        for (BytecodeIndex q = item + 1; q <= item + 2; q++) {
            if (!plan_.supported[q] || analysis_.isBlockStart(q) || plan_.entryOf[q] >= 0) return false;
            if (fused_[q] && leafCompare_ != item + 2) return false;
        }
        return true;
    }
    BytecodeIndex leafCompare_ = invalidBytecodeIndex;
    struct CondItem {
        bool valid = false;
        BytecodeIndex start = 0, end = 0;
        uint32_t depth = 0, numbers = 0;
        AbsValue item;
    };
    CondItem condItem_;
    bool condFirstLeaf_ = false;
    bool sameOperandRange(BytecodeIndex a, BytecodeIndex b, BytecodeIndex length) const;
    bool reusableItemRange(BytecodeIndex start, BytecodeIndex end) const;
    BytecodeIndex leafDirect_ = invalidBytecodeIndex;
    BytecodeIndex leafConst_ = invalidBytecodeIndex;
    bool leafConstOperand(BytecodeIndex compare, BytecodeIndex rangeStart) const;
    bool leafDirectOperands(BytecodeIndex compare, BytecodeIndex rangeStart) const;
    bool skipLeafPush(BytecodeIndex pc) const { return (leafDirect_ != invalidBytecodeIndex && (pc + 1 == leafDirect_ || pc + 2 == leafDirect_)) || pc == leafConst_; }

    bool indexFed(BytecodeIndex item, uint32_t numbersAtItem, Operand &source) const {
        if (item < 1 || !Runtime::listLayout().ok || chunk_.instructions[item].op != BytecodeOp::ItemOfList || !plan_.supported[item] || analysis_.isBlockStart(item) || plan_.entryOf[item] >= 0) return false;
        if (!plan_.topValuesAreNumeric(item, 1)) return false;
        const BytecodeInstruction &previous = chunk_.instructions[item - 1];
        if (previous.op == BytecodeOp::PushVarValue) {
            if (previous.a >= promotedIndex_.size() || promotedIndex_[previous.a] < 0 || stringWritten_[previous.a]) return false;
            source = {false, variableSlot(static_cast<uint32_t>(promotedIndex_[previous.a])), 0};
            return true;
        }
        if (previous.op == BytecodeOp::ConvertNumberToValue && plan_.supported[item - 1]) {
            source = {false, numberSlot(numbersAtItem), 0};
            return true;
        }
        return false;
    }
    bool feedsIndex(BytecodeIndex push) const {
        Operand ignored;
        return push + 1 < chunk_.instructions.size() && indexFed(push + 1, 0, ignored);
    }
    bool emitInlineListItem(const ListOpDescriptor &op, const std::vector<lir::Jump *> &notPlain, void *helper, const Operand &index, bool indexNotStored, bool carry);
    bool convertCarries(BytecodeIndex convert) const {
        return convert < chunk_.instructions.size() && chunk_.instructions[convert].op == BytecodeOp::ConvertValueToNumber && plan_.supported[convert] && !analysis_.isBlockStart(convert) && plan_.entryOf[convert] < 0;
    }
    bool emitInlineListLength(ListOpDescriptor &op);
    bool emitInlineListReplace(const ListOpDescriptor &op, const AbsValue &item, const Operand &index);
    bool emitInlineListAdd(const ListOpDescriptor &op, const AbsValue &item);
    bool emitConstantMod(const BytecodeInstruction &instr, double divisor);
    BytecodeIndex currentPc_ = 0;
    BytecodeIndex nanFusedPc_ = invalidBytecodeIndex;
    uint64_t uncheckedNumbers_ = 0;

    static bool arithmeticShape(NativeShape shape) {
        return shape == NativeShape::Add || shape == NativeShape::Subtract || shape == NativeShape::Multiply || shape == NativeShape::Divide;
    }
    bool canDeferNan(BytecodeIndex pc) {
        if (!nanToZeroFollows(pc) || state_.numbers < 2 || state_.numbers > 60) return false;
        int above = 0;
        const BytecodeIndex limit = std::min<BytecodeIndex>(static_cast<BytecodeIndex>(chunk_.instructions.size()), pc + 40);
        for (BytecodeIndex q = pc + 2; q < limit; q++) {
            if (analysis_.isBlockStart(q) || !plan_.supported[q] || plan_.entryOf[q] >= 0 || fused_[q]) return false;
            const BytecodeInstruction &in = chunk_.instructions[q];
            switch (in.op) {
            case BytecodeOp::PushVarNumber:
            case BytecodeOp::PushConstNumber:
                above++;
                break;
            case BytecodeOp::MathOp:
                if (in.b != static_cast<BytecodeIndex>(BytecodeMathOp::NanToZero)) return false;
                break;
            case BytecodeOp::CallNativeNumber:
                if (!arithmeticShape(plan_.nativeShape(in))) return false;
                if (above <= 1) return nanToZeroFollows(q);
                above--;
                break;
            default:
                return false;
            }
        }
        return false;
    }
    bool allowedWhileUnchecked(const BytecodeInstruction &in) {
        switch (in.op) {
        case BytecodeOp::PushVarNumber:
        case BytecodeOp::PushConstNumber:
            return true;
        case BytecodeOp::MathOp:
            return in.b == static_cast<BytecodeIndex>(BytecodeMathOp::NanToZero);
        case BytecodeOp::CallNativeNumber:
            return arithmeticShape(plan_.nativeShape(in));
        default:
            return false;
        }
    }
    void flushUncheckedNumbers() {
        for (uint32_t i = 0; i < 64; i++) {
            if (((uncheckedNumbers_ >> i) & 1) == 0) continue;
            const uint32_t slot = numberSlot(i);
            const lir::Int reg = readF(slot, lir::FR0);
            nanToZero(reg);
            commitF(slot, reg);
        }
        uncheckedNumbers_ = 0;
    }
    bool nanToZeroFollows(BytecodeIndex pc) const {
        if (pc + 1 >= chunk_.instructions.size() || analysis_.isBlockStart(pc + 1)) return false;
        const BytecodeInstruction &next = chunk_.instructions[pc + 1];
        return next.op == BytecodeOp::MathOp && next.b == static_cast<BytecodeIndex>(BytecodeMathOp::NanToZero);
    }
    ExitDescriptor &makeExit(BytecodeIndex pc, uint32_t result, const AbsState &state);
    uint32_t promoted(BytecodeIndex variable) const { return static_cast<uint32_t>(promotedIndex_[variable]); }
    double constantNumber(BytecodeIndex index) const { return chunk_.constants[index].get<double>(); }
};

} // namespace BytecodeJitInternal

#endif
