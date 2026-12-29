#pragma once
#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "ir/hir.hpp"
#include "ir/lir.hpp"
#include "jit_types.hpp"
#include <cstdint>
#include <deque>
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

struct InlineInstance;

class LoopCompiler {
  public:
    using BlockIndex = BytecodeJitIR::BlockId;

    LoopCompiler(Emitter &emitter, BytecodeIndex head, BytecodeIndex tail, std::vector<std::pair<BytecodeIndex, BytecodeIndex>> inner, std::set<BytecodeIndex> outlined = {}) : e_(emitter), head_(head), tail_(tail), inner_(std::move(inner)), outlined_(std::move(outlined)) {}

    static bool enabled();
    static long forcedExitEvery();
    bool plan();
    void emit();

    const std::string &why() const { return why_; }
    bool retry() const { return retry_; }
    const std::set<BytecodeIndex> &outlined() const { return outlined_; }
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
    struct Door {
        BytecodeIndex pc = 0;
        int32_t level = 0;
        BlockIndex block = 0;
        bool resumes = false;
        lir::Label *entry = nullptr, *load = nullptr, *normal = nullptr;
        std::vector<lir::Jump *> decline, reload;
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
        bool calls = false, anyList = false;
        std::vector<bool> always;
        Door door;
        std::vector<lir::Jump *> inRange;
        std::vector<Range> ranges;
        lir::Word mostPasses = 0;
    };
    std::vector<Door *> doors();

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
        bool whole = true, narrow = true, medium = true, small = true;
        bool multiplied = false;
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
        const BytecodeJitIR::Instr *instr = nullptr;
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
                              Or,
                              Slot } kind = Constant;
        bool value = false;
        BytecodeCompareKind compare = BytecodeCompareKind::Equals;
        ValueId a = 0, b = 0;
        uint32_t slot = 0;
    };
    struct Entry {
        enum How : uint8_t { Place,
                             Store,
                             Test } how = Place;
        ValueId id = 0;
        BytecodeJitIR::Type type = BytecodeJitIR::Type::Val;
        Num num;
        Condition test;
    };
    struct Shape {
        int32_t site = -1;
        std::vector<Entry> entries;
    };
    struct Stacks {
        std::vector<ValueId> numbers, booleans, strings, colors, values;
        std::vector<ValueId> &of(BytecodeJitIR::Type type);
        std::vector<ValueId> flat() const;
    };
    struct Site {
        int32_t caller = -1;
        uint32_t procedure = 0, argCount = 0;
        BytecodeIndex callPc = 0;
        bool wantsValue = false;
        BlockId from = 0, entry = 0, next = 0;
        std::unordered_map<BlockId, BlockId> blocks;
        std::vector<ValueId> arguments, returned, kept;
        std::set<uint32_t> writes;
        Shape shape;
        std::vector<Num> numbers;
        Num result;
        InlineInstance *instance = nullptr;
    };
    struct Stretch {
        size_t first = 0, last = 0;
        uint32_t weight = 0;
        bool call = false, anyList = false;
        std::set<uint32_t> lists;
        Shape before;
        std::vector<std::pair<ValueId, uint32_t>> loads;
        std::vector<ValueId> strings, values;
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
    std::set<BytecodeIndex> outlined_;
    std::string why_;
    bool retry_ = false;

    std::deque<BytecodeJitIR::Block> clones_;
    std::vector<int32_t> cloneSite_;
    std::vector<ValueId> cloneValues_;
    std::vector<Site> sites_;
    std::unordered_map<BlockId, int32_t> callAt_, returnAt_;
    std::deque<Door> resumes_;
    std::unordered_set<BlockId> resumed_;
    std::unordered_map<BlockId, std::vector<uint8_t>> normal_;
    std::unordered_map<ValueId, std::pair<BlockId, size_t>> producer_, consumer_;
    std::set<uint32_t> loose_, resized_;

    Stacks stack_;
    Shape below_;
    std::unordered_set<ValueId> stored_;
    std::map<std::pair<BlockId, BytecodeIndex>, Shape> restarts_;
    Shape *restarted_ = nullptr;
    std::map<std::pair<BlockId, size_t>, Stretch> stretches_;
    std::unordered_map<BlockId, std::vector<std::pair<ValueId, uint32_t>>> loads_;
    std::unordered_map<BlockId, std::vector<std::pair<Num, Num>>> copies_;
    std::unordered_map<BlockId, std::vector<std::pair<uint32_t, Condition>>> tests_;
    std::unordered_map<BlockId, std::vector<Num>> ordered_;
    std::unordered_map<ValueId, ValueId> alias_;
    std::unordered_map<ValueId, ValueEntry> placedValues_;
    std::unordered_map<ValueId, StrEntry> placedStrings_;
    std::vector<uint8_t> unsaved_;
    uint32_t interrupted_ = 0;

    std::vector<Level> levels_;
    std::vector<int32_t> levelOf_;
    std::unordered_map<BlockId, size_t> orderOf_;
    std::unordered_map<BlockId, ValueId> startValue_;
    size_t baseParams_ = 0;
    std::vector<BlockId> blocks_;
    std::unordered_map<ValueId, Num> numbers_;
    std::unordered_map<ValueId, Condition> conditions_;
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
    std::unordered_map<const BytecodeJitIR::Instr *, IndexPlan> indexPlans_;
    std::map<std::pair<int32_t, uint32_t>, Step> steps_;
    std::vector<Access> accesses_;
    std::unordered_set<const BytecodeJitIR::Instr *> ranged_;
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
    struct Arrival {
        BlockId target = 0;
        std::vector<lir::Jump *> jumps;
    };
    std::map<std::pair<BlockId, BytecodeIndex>, std::vector<lir::Jump *>> exits_;
    std::vector<Arrival> arrivals_;
    std::vector<lir::Jump *> *declining_ = nullptr;
    int32_t unchecked_ = -1;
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

    bool refuse(int32_t site);
    const BytecodeJitIR::Block &body(BlockId id) const;
    const BytecodeJitIR::ValueInfo &info(ValueId id) const;
    ValueId origin(ValueId id) const;
    int32_t siteOf(BlockId id) const;
    BytecodeIndex rootPc(BlockId id) const;
    std::vector<BlockId> successors(BlockId id) const;
    bool gather();
    bool canInline(BlockId id, const BytecodeJitIR::Instr &call) const;
    void copyCallee(BlockId id, const BytecodeJitIR::Instr &call, BlockId next, size_t order);
    bool expandCalls();
    bool compiles(const BytecodeJitIR::Instr &instr, int32_t site) const;
    bool isNormal(ValueId id) const;
    bool comparesOnly(ValueId id) const;
    bool chooseNormal();
    int64_t variableOf(const BytecodeJitIR::Instr &instr) const;
    static bool writesVariable(BytecodeOp op);
    bool touchesLists(const BytecodeJitIR::Instr &instr) const;
    bool isLoose(const BytecodeJitIR::Instr &instr) const;
    void apply(const BytecodeJitIR::Instr &instr);
    Entry entryFor(ValueId id) const;
    Shape shapeNow() const;
    void hold(const Num &number, uint32_t weight);
    void holdShape(const Shape &shape);
    bool restartAt(BytecodeIndex pc);
    bool startBlock(BlockId id);
    bool planStretch(BlockId id, size_t first, size_t last);
    bool planCall(BlockId id, const BytecodeJitIR::Instr &instr);
    bool planReturn(BlockId id);
    void carryKnown(BlockId target);
    bool startsOutside(BlockId target) const;
    uint32_t loadResult(ValueId id, const Shape &shape);
    bool findLevels();
    void findAlways(Level &level, int32_t index);
    bool inside(int32_t level, int32_t outer) const;
    bool writtenIn(int32_t level, uint32_t home) const;
    static uint32_t weightAt(uint32_t depth) { return 1u << (3 * std::min<uint32_t>(depth, 4u)); }
    int32_t fixedLevel(const BytecodeJitIR::Instr &instr) const;
    bool polyOf(const Num &number, Poly &out) const;
    bool combine(BytecodeJitIR::ArithKind kind, const Num &left, const Num &right, Poly &out) const;
    double bound(const Poly &poly) const;
    static double boundOf(const WordHome &home);
    static double limitOf(const WordHome &home);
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
    void forgetLength(uint32_t list);
    bool sameList(uint32_t a, uint32_t b) const;
    bool wordForm(const Num &number, uint32_t &home, int64_t &offset) const;
    static bool singleHome(const Poly &poly, uint32_t &home, int64_t &offset);
    bool useIndex(const BytecodeJitIR::Instr &instr, size_t argument, int32_t level, Role role);
    void noteWrite(uint32_t home, const Num &value);
    void colorTemps(int &colors);
    bool use(ValueId id, bool exact = false, ItemUse item = ItemUse::Number, Role role = Role::Final);
    void useNumber(const Num &number, bool exact, ItemUse item, Role role);
    bool useCondition(ValueId id, int depth);
    bool useCondition(const Condition &condition, int depth);
    void define(ValueId id, const Num &number) { numbers_[id] = number; }
    void defineTemp(ValueId id, bool maybeNaN, bool raw = false);
    void defineResult(const BytecodeJitIR::Instr &instr, const Known &known, int32_t level, bool maybeNaN, bool raw = false, int32_t poly = -1);
    uint32_t homeFor(uint32_t slot, int64_t variable, uint32_t argument);
    void literal(double value);
    uint32_t listFor(uint32_t list);
    bool divides(const BytecodeJitIR::Instr &instr, double &reciprocal) const;
    bool roundsNumber(const BytecodeJitIR::Instr &instr) const;
    bool constantDivisor(const BytecodeJitIR::Instr &instr, double &divisor) const;

    AbsState stateOf(const Shape &shape) const;
    ValueEntry kindOf(const Entry &entry) const;
    void emitStores(const Shape &shape, bool leaving);
    void emitStretch(const Stretch &stretch, const BytecodeJitIR::Block &block);
    void emitTest(const Condition &test, uint32_t slot);
    void emitLoose(const BytecodeJitIR::Instr &instr, lir::Int out);
    void emitCopies();
    void emitCondition(const Condition &condition, std::vector<lir::Jump *> &yes);
    void emitAdd(const BytecodeJitIR::Instr &instr);
    void emitLoads(const std::vector<std::pair<ValueId, uint32_t>> &loads);
    void emitEntry(Door &door);
    void emitLoad(Door &door);
    void emitFixed(int32_t level);
    void emitPoly(const Poly &poly);
    void emitFlush(int32_t level, bool changedOnly = false);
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
    void emitBranch(const Condition &condition, bool when, std::vector<lir::Jump *> &out);
    void emitAddress(const BytecodeJitIR::Instr &instr, const Num &index, const ListUse &list, std::vector<lir::Jump *> &outside);
    void emitItem(const BytecodeJitIR::Instr &instr);
    void emitReplace(const BytecodeJitIR::Instr &instr);
    void emitRounding(lir::Int out, int kind, std::function<void()> general);
    void emitMod(const BytecodeJitIR::Instr &instr, lir::Int out);
    void emitWord(const Home &home, const Num *value);
    void emitStore(const Num &value, uint32_t variable, lir::Word dirty);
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
