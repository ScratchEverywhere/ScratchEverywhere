#pragma once
#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "ir/hir.hpp"
#include "ir/lir.hpp"
#include "jit_types.hpp"
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace BytecodeJitInternal {

class Emitter;
struct AbsState;

class LoopCompiler {
  public:
    using BlockIndex = BytecodeJitIR::BlockId;

    LoopCompiler(Emitter &emitter, BytecodeIndex head, BytecodeIndex tail, std::vector<std::pair<BytecodeIndex, BytecodeIndex>> inner) : e_(emitter), head_(head), tail_(tail), inner_(std::move(inner)) {}

    static bool enabled();
    static long forcedExitEvery();
    bool plan();
    void emit();

    const std::string &why() const { return why_; }
    std::string describe() const;

    lir::Int scratchRegisters = 0, savedRegisters = 0, floatRegisters = 0;

    struct IndexTerm {
        uint32_t home = 0;
        int32_t fixed = -1;
        int64_t factor = 1;
    };
    struct IndexPlan {
        std::vector<IndexTerm> terms;
        int32_t fixed = -1;
        int64_t constant = 0;
    };
    struct Range {
        uint32_t list = 0;
        IndexPlan plan;
        std::vector<int64_t> steps;
        int64_t low = 0, high = 0;
    };
    struct Level {
        BytecodeIndex head = 0, tail = 0;
        int32_t parent = -1;
        uint32_t depth = 0, scope = 0;
        BlockIndex block = 0;
        bool counted = false;
        lir::Int counter = 0;
        uint32_t counterSlot = 0;
        std::set<uint32_t> writes, lists;
        std::vector<bool> always;
        lir::Label *entry = nullptr, *load = nullptr, *normal = nullptr;
        std::vector<lir::Jump *> decline, reload, inRange;
        std::vector<Range> ranges;
    };
    std::vector<Level> &levels() { return levels_; }

  private:
    using ValueId = BytecodeJitIR::ValueId;
    using BlockId = BytecodeJitIR::BlockId;

    struct Num {
        enum Kind : uint8_t { None,
                              Constant,
                              Home,
                              Temp,
                              Fixed } kind = None;
        uint32_t index = 0;
        double value = 0.0;
        uint32_t reference = 0;
        bool typed = false;
        bool raw = false;
        bool maybeNaN = false;
        int32_t poly = -1;
    };
    struct PolyTerm {
        int32_t a = -1, b = -1;
        int64_t factor = 0;
        double magnitude = 0.0;
    };
    struct Poly {
        int64_t constant = 0;
        double magnitude = 0.0;
        std::vector<PolyTerm> terms;
    };
    struct Home {
        uint32_t slot = 0;
        int64_t variable = -1;
        uint32_t argument = 0;
        bool read = false, written = false, settled = false, exact = false, typedWrite = false, used = false;
        uint32_t weight = 0;
        lir::Int reg = 0;
        lir::Int word = 0;
    };
    struct WordWrite {
        Poly value;
        bool whole = false;
        uint32_t weight = 0;
    };
    struct WordHome {
        uint32_t uses = 0, writeWeight = 0;
        bool whole = true, narrow = true, small = true;
        bool wanted = false, chosen = false;
        std::vector<WordWrite> writes;
    };
    struct IndexUse {
        Poly value;
        int32_t level = 0;
        uint32_t weight = 0;
    };
    struct Step {
        uint32_t writes = 0;
        int64_t amount = 0;
        size_t position = 0;
    };
    struct Access {
        BytecodeIndex pc = 0;
        uint32_t list = 0;
        int32_t level = 0;
        size_t position = 0;
    };
    struct FixedWord {
        Poly value;
        int32_t level = 0;
        uint32_t weight = 0;
        lir::Int reg = 0;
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
        std::vector<Num> operands;
    };
    struct Fixed {
        const BytecodeJitIR::Instr *instr = nullptr;
        int32_t level = 0;
        uint32_t weight = 0;
        lir::Int reg = 0;
        bool needed = false, check = false;
        ItemUse item = ItemUse::Convert;
        std::vector<Num> operands;
    };
    enum class Role : uint8_t { Final,
                                Operand,
                                Copy };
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
        int32_t level = -1;
        bool sameAs(const Known &other) const { return op == other.op && detail == other.detail && a == other.a && b == other.b; }
    };
    struct Operand {
        lir::Int where = 0;
        lir::Word offset = 0;
    };

    Emitter &e_;
    BytecodeIndex head_, tail_;
    std::vector<std::pair<BytecodeIndex, BytecodeIndex>> inner_;
    std::string why_;

    std::vector<Level> levels_;
    std::vector<int32_t> levelOf_;
    std::unordered_map<BlockId, size_t> orderOf_;
    std::unordered_map<BlockId, ValueId> startValue_;
    size_t baseParams_ = 0;
    std::vector<BlockId> blocks_;
    std::unordered_map<ValueId, Num> numbers_;
    std::unordered_map<ValueId, Condition> conditions_;
    std::unordered_map<ValueId, size_t> lastUse_;
    std::vector<Home> homes_;
    std::vector<Temp> temps_;
    std::vector<Literal> literals_;
    std::vector<ListUse> lists_;
    std::vector<WordHome> words_;
    std::vector<IndexUse> indexUses_;
    std::vector<Poly> polys_;
    std::vector<Fixed> fixed_;
    std::vector<FixedWord> fixedWords_;
    std::vector<Num> operands_;
    std::unordered_map<BytecodeIndex, IndexPlan> indexPlans_;
    std::map<std::pair<int32_t, uint32_t>, Step> steps_;
    std::vector<Access> accesses_;
    std::unordered_set<BytecodeIndex> ranged_;
    std::vector<Known> known_, knownFixed_;
    std::unordered_map<BlockId, std::vector<Known>> knownAt_;
    std::unordered_set<ValueId> reused_;
    std::unordered_map<ValueId, ItemUse> wanted_;
    bool reuse_ = false, noReuse_ = false;
    size_t base_ = 0;
    bool everyPass_ = true;
    bool needsWarp_ = false, needsFourth_ = false;
    int32_t level_ = 0;
    uint32_t weight_ = 1;
    uint32_t work_ = 0;

    std::unordered_map<BlockId, lir::Label *> labels_;
    std::vector<std::pair<lir::Jump *, BlockId>> internal_;
    struct ExitJumps {
        BlockId block = 0;
        std::vector<lir::Jump *> jumps;
    };
    struct Arrival {
        BlockId target = 0;
        std::vector<lir::Jump *> jumps;
    };
    std::map<BytecodeIndex, ExitJumps> exits_;
    std::vector<Arrival> arrivals_;
    int32_t declining_ = -1, unchecked_ = -1;
    std::vector<size_t> bases_;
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

    bool findLevels();
    void findAlways(Level &level, int32_t index);
    bool inside(int32_t level, int32_t outer) const;
    bool writtenIn(int32_t level, uint32_t home) const;
    static uint32_t weightAt(uint32_t depth) { return 1u << (3 * std::min(depth, 4u)); }
    int32_t fixedLevel(const BytecodeJitIR::Instr &instr) const;
    bool polyOf(const Num &number, Poly &out) const;
    bool combine(BytecodeJitIR::ArithKind kind, const Num &left, const Num &right, Poly &out) const;
    double bound(const Poly &poly) const;
    static bool bare(const Poly &poly) { return poly.constant == 0 && poly.terms.size() == 1 && poly.terms[0].b < 0 && poly.terms[0].factor == 1; }
    bool planIndex(const BytecodeJitIR::Instr &instr, const Num &index, int32_t level);
    int32_t fixedWord(const Poly &poly, int32_t level, bool exact, int64_t &extra);
    void settleNeeds();
    void noteAccess(const BytecodeJitIR::Instr &instr);
    void chooseRanges();
    bool planBlock(BlockId id);
    bool planInstruction(const BytecodeJitIR::Instr &instr);
    bool planEdges(BlockId id);
    bool analyse(bool reuse);
    void chooseWords();
    void allocateWords(bool again);
    bool allocate();
    Known describeCalculation(const BytecodeJitIR::Instr &instr) const;
    Term term(const Num &number) const;
    bool reuse(const Known &wanted, ValueId result);
    void forgetHome(uint32_t home);
    void forgetList(uint32_t list);
    bool sameList(uint32_t a, uint32_t b) const;
    bool wordForm(const Num &number, uint32_t &home, int64_t &offset) const;
    static bool singleHome(const Poly &poly, uint32_t &home, int64_t &offset);
    bool useIndex(const BytecodeJitIR::Instr &instr, size_t argument, int32_t level, Role role);
    void noteWrite(uint32_t home, const Num &value);
    void colorTemps(int &colors);
    bool use(ValueId id, bool exact = false, ItemUse item = ItemUse::Number, Role role = Role::Final);
    bool useCondition(ValueId id, int depth);
    void define(ValueId id, const Num &number) { numbers_[id] = number; }
    void defineTemp(ValueId id, bool maybeNaN, bool raw = false);
    void defineResult(const BytecodeJitIR::Instr &instr, const Known &known, int32_t level, bool maybeNaN, bool raw = false, int32_t poly = -1);
    uint32_t homeFor(uint32_t slot, int64_t variable, uint32_t argument);
    void literal(double value);
    uint32_t listFor(uint32_t list);
    bool divides(const BytecodeJitIR::Instr &instr, double &reciprocal) const;
    bool roundsNumber(const BytecodeJitIR::Instr &instr) const;
    bool constantDivisor(const BytecodeJitIR::Instr &instr, double &divisor) const;

    void emitEntry(int32_t level);
    void emitLoad(int32_t level);
    void emitFixed(int32_t level);
    void emitPoly(const Poly &poly);
    void emitFlush(int32_t level);
    void emitCalculation(const BytecodeJitIR::Instr &instr);
    bool startsLevel(BlockId target) const;
    bool hasFixed(int32_t level) const;
    void emitStart(BlockId target, BlockId next);
    void emitCounter(int32_t level, lir::Int from);
    void emitBlock(size_t order);
    void emitInstruction(const BytecodeJitIR::Instr &instr);
    void emitTerminator(size_t order);
    void emitEdge(BlockId target, std::vector<lir::Jump *> jumps, bool always, BlockId next);
    void emitBackEdge(int32_t level, lir::Label *top);
    BlockId following(size_t order) const;
    lir::Int emitPosition(const IndexPlan &plan);
    void emitRangeCheck(int32_t level);
    void emitUnchecked(int32_t level);
    void emitExits();
    void emitCount(lir::Word change);
    void emitRetry();
    void emitForcedExit();
    void emitBranch(ValueId id, bool when, std::vector<lir::Jump *> &out);
    void emitAddress(BytecodeIndex pc, const Num &index, const ListUse &list, std::vector<lir::Jump *> &outside);
    void emitItem(const BytecodeJitIR::Instr &instr);
    void emitReplace(const BytecodeJitIR::Instr &instr);
    void emitRounding(lir::Int out, int kind, std::function<void()> general);
    void emitMod(const BytecodeJitIR::Instr &instr, lir::Int out);
    void emitWord(const Home &home, const Num *value);
    void emitStore(const Num &value, uint32_t slot, lir::Word dirty);
    void emitCall(void *function, lir::Int signature);
    void requireOrdered(const Num &value);
    void exitOn(lir::Jump *jump);
    lir::Int inRegister(const Num &value, lir::Int scratch);
    Operand operand(const Num &value, lir::Int scratch);
    void addCold(std::function<void()> code);
    Num &number(ValueId id) { return numbers_[id]; }
    lir::Int resultRegister(const BytecodeJitIR::Instr &instr);
    void stateAtExit(BlockId block, AbsState &state) const;
};

} // namespace BytecodeJitInternal

#endif
