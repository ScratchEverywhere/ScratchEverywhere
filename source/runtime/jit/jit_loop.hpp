#pragma once
#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "ir/hir.hpp"
#include "ir/lir.hpp"
#include "jit_types.hpp"
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace BytecodeJitInternal {

class Emitter;
struct AbsState;

class LoopCompiler {
  public:
    LoopCompiler(Emitter &emitter, BytecodeIndex head, BytecodeIndex tail) : e_(emitter), head_(head), tail_(tail) {}

    static bool enabled();
    static long forcedExitEvery();
    bool plan();
    void emit();

    const std::string &why() const { return why_; }
    std::string describe() const;

    lir::Int scratchRegisters = 0, savedRegisters = 0, floatRegisters = 0;
    lir::Label *entry = nullptr, *normal = nullptr;

  private:
    using ValueId = BytecodeJitIR::ValueId;
    using BlockId = BytecodeJitIR::BlockId;

    struct Num {
        enum Kind : uint8_t { None,
                              Constant,
                              Home,
                              Temp } kind = None;
        uint32_t index = 0;
        double value = 0.0;
        uint32_t reference = 0;
        bool typed = false;
        bool raw = false;
        bool maybeNaN = false;
        int32_t source = -1;
        int64_t offset = 0;
    };
    struct Home {
        uint32_t slot = 0;
        int64_t variable = -1;
        uint32_t argument = 0;
        bool read = false, written = false, settled = false, exact = false, typedWrite = false, number = false;
        uint32_t weight = 0;
        lir::Int reg = 0;
        lir::Int word = 0;
    };
    struct WordWrite {
        uint32_t source = 0;
        bool whole = false, constant = false;
    };
    struct WordHome {
        uint32_t uses = 0, offsetUses = 0;
        bool whole = false, chosen = false;
        std::vector<WordWrite> writes;
    };
    enum class ItemUse : uint8_t { Convert,
                                   Number,
                                   Plain };
    struct Temp {
        BlockId block = 0, checkedIn = BytecodeJitIR::noBlock;
        size_t def = 0, last = 0;
        int color = -1;
        lir::Int reg = 0;
        bool needed = false;
        ItemUse item = ItemUse::Convert;
    };
    struct Literal {
        double value = 0.0;
        uint32_t weight = 0;
        lir::Int reg = 0;
    };
    struct ListUse {
        uint32_t list = 0;
        uint32_t baseWeight = 0, countWeight = 0;
        lir::Int base = 0, count = 0;
        lir::Word baseOffset = 0, countOffset = 0;
    };
    struct Condition {
        enum Kind : uint8_t { Constant,
                              Compare,
                              Not,
                              And,
                              Or } kind = Constant;
        bool value = false;
        BytecodeCompareKind compare = BytecodeCompareKind::Equals;
        ValueId a = 0, b = 0;
    };
    struct Term {
        uint8_t kind = 0;
        uint32_t index = 0;
        uint64_t bits = 0;
        bool operator==(const Term &other) const { return kind == other.kind && index == other.index && bits == other.bits; }
    };
    struct Known {
        BytecodeOp op = BytecodeOp::Nop;
        uint32_t detail = 0;
        Term a, b;
        Num result;
        bool sameAs(const Known &other) const { return op == other.op && detail == other.detail && a == other.a && b == other.b; }
    };
    struct Operand {
        lir::Int where = 0;
        lir::Word offset = 0;
    };

    Emitter &e_;
    BytecodeIndex head_, tail_;
    std::string why_;

    std::vector<BlockId> blocks_;
    std::unordered_map<ValueId, Num> numbers_;
    std::unordered_map<ValueId, Condition> conditions_;
    std::unordered_map<ValueId, size_t> lastUse_;
    std::vector<Home> homes_;
    std::vector<Temp> temps_;
    std::vector<Literal> literals_;
    std::vector<ListUse> lists_;
    std::vector<WordHome> words_;
    std::vector<Known> known_;
    std::unordered_map<BlockId, std::vector<Known>> knownAt_;
    std::unordered_set<ValueId> reused_;
    std::unordered_map<ValueId, ItemUse> wanted_;
    bool reuse_ = false, noReuse_ = false;
    size_t base_ = 0;
    bool everyPass_ = true;
    bool counted_ = false, needsWarp_ = false, needsFourth_ = false;
    lir::Int counter_ = 0;
    uint32_t counterSlot_ = 0;
    uint32_t work_ = 0;

    lir::Label *top_ = nullptr;
    std::unordered_map<BlockId, lir::Label *> labels_;
    std::vector<std::pair<lir::Jump *, BlockId>> internal_;
    std::map<BytecodeIndex, std::vector<lir::Jump *>> exits_;
    std::vector<lir::Jump *> decline_;
    std::vector<lir::Int> liveFloats_, liveWords_;
    uint32_t *exitCount_ = nullptr;
    BlockId block_ = 0;
    size_t position_ = 0;
    BytecodeIndex restart_ = 0;
    bool atEnd_ = false;

    bool reject(const std::string &why) {
        why_ = why;
        return false;
    }

    bool planBlock(BlockId id);
    bool planInstruction(const BytecodeJitIR::Instr &instr);
    bool planEdges(BlockId id);
    bool analyse(bool reuse);
    void chooseWords();
    void allocateWords();
    bool allocate();
    Known describeCalculation(const BytecodeJitIR::Instr &instr) const;
    Term term(const Num &number) const;
    bool reuse(const Known &wanted, ValueId result);
    void remember(Known known, ValueId result);
    void forgetHome(uint32_t home);
    void forgetList(uint32_t list);
    bool sameList(uint32_t a, uint32_t b) const;
    bool wordForm(const Num &number, uint32_t &home, int64_t &offset) const;
    bool useIndex(ValueId id);
    void noteWrite(uint32_t home, const Num &value);
    void colorTemps(int &colors);
    bool use(ValueId id, bool exact = false, ItemUse item = ItemUse::Number);
    bool useCondition(ValueId id, int depth);
    void define(ValueId id, const Num &number) { numbers_[id] = number; }
    void defineTemp(ValueId id, bool maybeNaN, bool raw = false);
    uint32_t homeFor(uint32_t slot, int64_t variable, uint32_t argument);
    void literal(double value);
    uint32_t listFor(uint32_t list);
    bool divides(const BytecodeJitIR::Instr &instr, double &reciprocal) const;
    bool roundsNumber(const BytecodeJitIR::Instr &instr) const;
    bool constantDivisor(const BytecodeJitIR::Instr &instr, double &divisor) const;

    void emitEntry();
    void emitLoad();
    void emitFlush(bool withCounter);
    void emitBlock(size_t order);
    void emitInstruction(const BytecodeJitIR::Instr &instr);
    void emitTerminator(size_t order);
    void emitEdge(BlockId target, std::vector<lir::Jump *> jumps, bool always, BlockId next);
    void emitBackEdge();
    void emitExits();
    void emitCount(lir::Word change);
    void emitRetry();
    void emitForcedExit();
    void emitBranch(ValueId id, bool when, std::vector<lir::Jump *> &out);
    void emitAddress(const Num &index, const ListUse &list, std::vector<lir::Jump *> &outside);
    void emitItem(const BytecodeJitIR::Instr &instr);
    void emitReplace(const BytecodeJitIR::Instr &instr);
    void emitRounding(lir::Int out, int kind, std::function<void()> general);
    void emitMod(const BytecodeJitIR::Instr &instr, lir::Int out);
    void emitWord(const Home &home, const Num *value);
    void emitStore(const Num &value, uint32_t slot, lir::Word dirty);
    void emitCall(void *function, lir::Int signature);
    void requireOrdered(const Num &value);
    void exitOn(lir::Jump *jump) { exits_[restart_].push_back(jump); }
    lir::Int inRegister(const Num &value, lir::Int scratch);
    Operand operand(const Num &value, lir::Int scratch);
    void addCold(std::function<void()> code);
    Num &number(ValueId id) { return numbers_[id]; }
    lir::Int resultRegister(const BytecodeJitIR::Instr &instr) { return temps_[numbers_[instr.results[0]].index].reg; }
    void stateAtExit(AbsState &state) const;
};

} // namespace BytecodeJitInternal

#endif
