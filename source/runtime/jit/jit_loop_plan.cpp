#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "bytecode_disassembler.hpp"
#include "jit_emitter.hpp"
#include "jit_loop.hpp"
#include "jit_runtime.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace BytecodeJitInternal {

namespace IR = BytecodeJitIR;

namespace {
constexpr size_t maxLoopInstructions = 600;
constexpr size_t minWorkPerInterruption = 12;
constexpr double maxOffset = 1048576.0;
constexpr double smallBound = wide ? 33554432.0 : 16384.0;
constexpr double mediumBound = wide ? smallBound : 1048576.0;
constexpr double narrowBound = wide ? 8589934592.0 : 536870912.0;
constexpr double wideBound = wide ? 1125899906842624.0 : 1073741824.0;
constexpr double exactBound = wide ? 4503599627370496.0 : 2147483648.0;
constexpr double maxSmallDrift = wide ? 4096.0 : 8.0, maxMediumDrift = wide ? maxSmallDrift : 512.0, maxDrift = wide ? HUGE_VAL : 131072.0;
constexpr double maxSelfChange = 262144.0, maxRepeats = 1073741824.0;
constexpr size_t maxCopied = 200;
constexpr int highestFloat = lir::floatRegisters < 22 ? lir::floatRegisters : 22;
constexpr int savedWords = std::min({8, lir::savedRegisters, lir::integerRegisters - 5});
#ifdef SE_SLJIT_SOFT_F64
constexpr int mostScratch = 6;
#else
constexpr int mostScratch = 10;
#endif
constexpr int scratchWords = std::min(mostScratch, lir::integerRegisters - savedWords);
#if defined(SLJIT_CONFIG_X86_32) && SLJIT_CONFIG_X86_32
constexpr bool scratchInMemory = true;
#else
constexpr bool scratchInMemory = false;
#endif

#if defined(JIT_BACKEND_WASM)
constexpr bool loopsSupported = false;
#else
constexpr bool loopsSupported = scratchWords >= 4 && highestFloat >= 7;
#endif
#if defined(__3DS__) || defined(__PSP__) || defined(__PLAYDATE__) || defined(__OGC__) || defined(GAMECUBE) || defined(__XBOX__)
constexpr bool loopsByDefault = false;
#else
constexpr bool loopsByDefault = true;
#endif
} // namespace

bool LoopCompiler::enabled() {
    static const bool on = [] {
        const char *value = std::getenv("SE_JIT_LOOPS");
        return value == nullptr ? loopsByDefault : std::string(value) != "0";
    }();
    return loopsSupported && on;
}

long LoopCompiler::forcedExitEvery() {
    static const long value = [] {
        const char *text = std::getenv("SE_JIT_LOOP_EXIT");
        return text != nullptr ? std::min(255L, std::max(0L, std::atol(text))) : 0L;
    }();
    return value;
}

std::string LoopCompiler::describe() const {
    size_t pinned = 0;
    for (const Home &home : homes_)
        if (home.reg != 0) pinned++;
    return std::to_string(blocks_.size()) + " blocks, " + std::to_string(levels_.size()) + " loops, " + std::to_string(pinned) + "/" + std::to_string(homes_.size()) + " variables and arguments in registers, " + std::to_string(lists_.size()) + " lists, " + std::to_string(temps_.size()) + " temporaries, " + std::to_string(std::count_if(homes_.begin(), homes_.end(), [](const Home &home) { return home.word != 0; })) + " whole number indexes, " + std::to_string(reused_.size()) + " values reused, " + std::to_string(fixed_.size()) + " fixed values, " + std::to_string(fixedWords_.size()) + " fixed index parts, " + std::to_string(indexPlans_.size()) + " whole number accesses, " + std::to_string(ranged_.size()) + " checked up front, " + std::to_string(stretches_.size()) + " runs of other blocks, " + std::to_string(sites_.size()) + " custom blocks copied in, " + std::to_string(resumes_.size()) + " real calls";
}

uint32_t LoopCompiler::homeFor(uint32_t slot, int64_t variable, uint32_t argument) {
    for (size_t i = 0; i < homes_.size(); i++)
        if (homes_[i].slot == slot) return static_cast<uint32_t>(i);
    Home home;
    home.slot = slot;
    home.variable = variable;
    home.argument = argument;
    homes_.push_back(home);
    return static_cast<uint32_t>(homes_.size() - 1);
}

uint32_t LoopCompiler::listFor(uint32_t list) {
    for (size_t i = 0; i < lists_.size(); i++)
        if (lists_[i].list == list) return static_cast<uint32_t>(i);
    ListUse use;
    use.list = list;
    lists_.push_back(use);
    return static_cast<uint32_t>(lists_.size() - 1);
}

void LoopCompiler::literal(double value) {
    for (Literal &known : literals_) {
        if (std::memcmp(&known.value, &value, sizeof value) == 0) {
            known.weight += weight_;
            return;
        }
    }
    literals_.push_back({value, weight_, 0});
}

void LoopCompiler::defineTemp(ValueId id, bool maybeNaN, bool raw) {
    Temp temp;
    temp.block = block_;
    temp.def = temp.last = position_;
    temp.operands = std::move(operands_);
    operands_.clear();
    temps_.push_back(temp);
    Num number;
    number.kind = Num::Temp;
    number.index = static_cast<uint32_t>(temps_.size() - 1);
    number.maybeNaN = maybeNaN;
    number.raw = raw;
    define(id, number);
}

void LoopCompiler::defineResult(const IR::Instr &instr, const Known &known, int32_t level, bool maybeNaN, bool raw, int32_t poly) {
    const ValueId result = instr.results[0];
    if (level < 0) {
        defineTemp(result, maybeNaN, raw);
        numbers_[result].poly = poly;
        if (!reuse_) return;
        known_.push_back(known);
        known_.back().result = numbers_[result];
        return;
    }
    Fixed fixed;
    fixed.instr = &instr;
    fixed.level = level;
    fixed.operands = std::move(operands_);
    operands_.clear();
    fixed.check = maybeNaN && !raw && levels_[level].always[orderOf_.at(block_)];
    fixed_.push_back(std::move(fixed));
    Num number;
    number.kind = Num::Fixed;
    number.index = static_cast<uint32_t>(fixed_.size() - 1);
    number.maybeNaN = maybeNaN && !fixed_.back().check;
    number.raw = raw;
    number.poly = poly;
    define(result, number);
    knownFixed_.push_back(known);
    knownFixed_.back().result = number;
    knownFixed_.back().level = level;
}

bool LoopCompiler::use(ValueId id, bool exact, ItemUse item, Role role) {
    const auto found = numbers_.find(id);
    if (found == numbers_.end()) return false;
    useNumber(found->second, exact, item, role);
    return true;
}

void LoopCompiler::useNumber(const Num &number, bool exact, ItemUse item, Role role) {
    if (role == Role::Operand) operands_.push_back(number);
    if (number.kind == Num::Temp) {
        Temp &temp = temps_[number.index];
        temp.last = std::max(temp.last, position_);
        temp.needed |= role == Role::Final;
        if (number.raw) temp.item = std::max(temp.item, exact ? ItemUse::Plain : item);
    }
    if (number.kind == Num::Fixed) {
        Fixed &fixed = fixed_[number.index];
        fixed.needed |= role == Role::Final;
        fixed.weight += weight_;
        if (number.raw) fixed.item = std::max(fixed.item, exact ? ItemUse::Plain : item);
    }
    if (number.kind == Num::Home) {
        homes_[number.index].weight += weight_;
        if (exact && number.raw) homes_[number.index].exact = true;
    }
}

void LoopCompiler::settleNeeds() {
    const auto pass = [this](const std::vector<Num> &operands) {
        for (const Num &number : operands) {
            if (number.kind == Num::Temp) temps_[number.index].needed = true;
            if (number.kind == Num::Fixed) fixed_[number.index].needed = true;
        }
    };
    for (size_t i = temps_.size(); i-- > 0;)
        if (temps_[i].needed) pass(temps_[i].operands);
    for (size_t i = fixed_.size(); i-- > 0;)
        if (fixed_[i].needed) pass(fixed_[i].operands);
}

LoopCompiler::Term LoopCompiler::term(const Num &number) const {
    Term out;
    out.kind = number.kind;
    if (number.kind == Num::Constant) std::memcpy(&out.bits, &number.value, sizeof out.bits);
    else out.index = number.index;
    return out;
}

bool LoopCompiler::reuse(const Known &wanted, ValueId result) {
    if (!reuse_ || noReuse_) return false;
    for (const Known &known : knownFixed_) {
        if (!inside(level_, known.level) || !known.sameAs(wanted)) continue;
        define(result, known.result);
        reused_.insert(result);
        return true;
    }
    for (const Known &known : known_) {
        if (!known.sameAs(wanted)) continue;
        const Temp &temp = temps_[known.result.index];
        if (known.result.raw && temp.block != block_ && wanted_[result] > temp.item) continue;
        define(result, known.result);
        reused_.insert(result);
        return true;
    }
    return false;
}

void LoopCompiler::forgetHome(uint32_t home) {
    const auto reads = [home](const Term &term) { return term.kind == Num::Home && term.index == home; };
    known_.erase(std::remove_if(known_.begin(), known_.end(), [&](const Known &known) { return reads(known.a) || reads(known.b); }), known_.end());
}

bool LoopCompiler::sameList(uint32_t a, uint32_t b) const {
    if (a == b || a >= e_.link_.lists.size() || b >= e_.link_.lists.size()) return true;
    return e_.link_.lists[a] == e_.link_.lists[b];
}

void LoopCompiler::forgetList(uint32_t list) {
    known_.erase(std::remove_if(known_.begin(), known_.end(), [&](const Known &known) { return known.op == BytecodeOp::ItemOfList && sameList(known.detail, list); }), known_.end());
}

void LoopCompiler::forgetLength(uint32_t list) {
    known_.erase(std::remove_if(known_.begin(), known_.end(), [&](const Known &known) { return known.op == BytecodeOp::LengthOfList && sameList(known.detail, list); }), known_.end());
}

bool LoopCompiler::singleHome(const Poly &poly, uint32_t &home, int64_t &offset) {
    if (poly.terms.size() != 1 || poly.terms[0].b >= 0 || poly.terms[0].factor != 1) return false;
    home = static_cast<uint32_t>(poly.terms[0].a);
    offset = poly.constant;
    return true;
}

bool LoopCompiler::wordForm(const Num &number, uint32_t &home, int64_t &offset) const {
    Poly poly;
    if (!polyOf(number, poly) || !singleHome(poly, home, offset)) return false;
    return offset == 0 || words_[home].whole;
}

bool LoopCompiler::polyOf(const Num &number, Poly &out) const {
    out = Poly();
    if (number.kind == Num::Constant) {
        if (std::fabs(number.value) > maxOffset || number.value != std::floor(number.value)) return false;
        out.constant = static_cast<int64_t>(number.value);
        out.magnitude = std::fabs(number.value);
        return true;
    }
    if (number.kind == Num::Home) {
        out.terms.push_back({static_cast<int32_t>(number.index), -1, 1, 1.0});
        return true;
    }
    if (number.poly < 0) return false;
    out = polys_[number.poly];
    return true;
}

bool LoopCompiler::combine(IR::ArithKind kind, const Num &left, const Num &right, Poly &out) const {
    Poly a, b;
    if (!polyOf(left, a) || !polyOf(right, b)) return false;
    const auto add = [&out](const PolyTerm &term) {
        for (PolyTerm &known : out.terms) {
            if (known.a != term.a || known.b != term.b) continue;
            known.factor += term.factor;
            known.magnitude += term.magnitude;
            return;
        }
        out.terms.push_back(term);
    };
    out = Poly();
    if (kind == IR::ArithKind::Add || kind == IR::ArithKind::Subtract) {
        out = a;
        const int64_t sign = kind == IR::ArithKind::Add ? 1 : -1;
        out.constant += sign * b.constant;
        out.magnitude += b.magnitude;
        for (PolyTerm term : b.terms) {
            term.factor *= sign;
            add(term);
        }
    } else if (kind == IR::ArithKind::Multiply) {
        out.constant = a.constant * b.constant;
        out.magnitude = a.magnitude * b.magnitude;
        for (const PolyTerm &term : a.terms)
            if (b.magnitude != 0.0) add({term.a, term.b, term.factor * b.constant, term.magnitude * b.magnitude});
        for (const PolyTerm &term : b.terms)
            if (a.magnitude != 0.0) add({term.a, term.b, term.factor * a.constant, term.magnitude * a.magnitude});
        for (const PolyTerm &x : a.terms) {
            for (const PolyTerm &y : b.terms) {
                if (x.b >= 0 || y.b >= 0) return false;
                add({std::min(x.a, y.a), std::max(x.a, y.a), x.factor * y.factor, x.magnitude * y.magnitude});
            }
        }
    } else return false;
    if (out.terms.size() > 8 || out.magnitude > maxOffset) return false;
    return std::all_of(out.terms.begin(), out.terms.end(), [](const PolyTerm &term) { return term.magnitude <= maxOffset; });
}

double LoopCompiler::boundOf(const WordHome &home) {
    if (home.small && (wide || home.multiplied)) return smallBound;
    return home.medium ? mediumBound : home.narrow ? narrowBound
                                                   : wideBound;
}

double LoopCompiler::limitOf(const WordHome &home) {
    if (wide) return home.small ? 16777216.0 : 1073741824.0;
    return std::min(boundOf(home), narrowBound) / 2;
}

double LoopCompiler::bound(const Poly &poly) const {
    double total = poly.magnitude;
    for (const PolyTerm &term : poly.terms) {
        double size = term.magnitude;
        for (const int32_t home : {term.a, term.b}) {
            if (home < 0) continue;
            if (!words_[home].whole || (term.b >= 0 && !words_[home].small)) return HUGE_VAL;
            size *= boundOf(words_[home]);
        }
        total += size;
    }
    return total;
}

bool LoopCompiler::inside(int32_t level, int32_t outer) const {
    while (level >= 0 && level != outer)
        level = levels_[level].parent;
    return level == outer;
}

bool LoopCompiler::writtenIn(int32_t level, uint32_t home) const {
    return levels_[level].calls || levels_[level].writes.count(homes_[home].slot) != 0;
}

int32_t LoopCompiler::fixedLevel(const IR::Instr &instr) const {
    if (!reuse_ || noReuse_ || fixed_.size() >= Context::maxLoopFixed) return -1;
    std::vector<int32_t> chain;
    for (int32_t level = level_; level >= 0; level = levels_[level].parent)
        chain.push_back(level);
    const bool item = instr.bc == BytecodeOp::ItemOfList;
    const auto grown = std::count_if(levels_[chain.back()].lists.begin(), levels_[chain.back()].lists.end(), [&](uint32_t list) { return resized_.count(list) != 0 && sameList(list, instr.a); });
    const bool ordered = (instr.bc == BytecodeOp::CallNativeNumber && !roundsNumber(instr) && static_cast<IR::ArithKind>(instr.sub) == IR::ArithKind::Mod) || instr.bc == BytecodeOp::MathOp;
    for (size_t i = chain.size(); i-- > 0;) {
        const int32_t level = chain[i];
        const bool list = item || instr.bc == BytecodeOp::LengthOfList;
        bool fixed = !list || (!levels_[level].anyList && (item ? levels_[level].always[orderOf_.at(block_)] && std::none_of(levels_[level].lists.begin(), levels_[level].lists.end(), [&](uint32_t list) { return sameList(list, instr.a); }) : grown == 0));
        for (const ValueId id : instr.args) {
            const auto found = numbers_.find(id);
            if (found == numbers_.end()) return -1;
            const Num &number = found->second;
            if (number.kind == Num::Home) fixed &= !writtenIn(level, number.index);
            else if (number.kind == Num::Fixed) fixed &= inside(level, fixed_[number.index].level);
            else fixed &= number.kind == Num::Constant;
            if (ordered && number.maybeNaN) return -1;
        }
        if (fixed) return level;
    }
    return -1;
}

int32_t LoopCompiler::fixedWord(const Poly &poly, int32_t level, bool exact, int64_t &extra) {
    while (levels_[level].parent >= 0 && std::none_of(poly.terms.begin(), poly.terms.end(), [&](const PolyTerm &term) { return writtenIn(levels_[level].parent, static_cast<uint32_t>(term.a)) || (term.b >= 0 && writtenIn(levels_[level].parent, static_cast<uint32_t>(term.b))); }))
        level = levels_[level].parent;
    const auto same = [&](const Poly &other) {
        return other.terms.size() == poly.terms.size() && std::all_of(poly.terms.begin(), poly.terms.end(), [&](const PolyTerm &term) { return std::any_of(other.terms.begin(), other.terms.end(), [&](const PolyTerm &known) { return known.a == term.a && known.b == term.b && known.factor == term.factor; }); });
    };
    for (size_t i = 0; i < fixedWords_.size(); i++) {
        FixedWord &known = fixedWords_[i];
        if (known.level != level || !same(known.value) || (exact && known.value.constant != poly.constant)) continue;
        extra = poly.constant - known.value.constant;
        known.weight += weight_;
        return static_cast<int32_t>(i);
    }
    if (fixedWords_.size() >= Context::maxLoopFixedWords) return -1;
    extra = 0;
    fixedWords_.push_back({poly, level, weight_, 0});
    return static_cast<int32_t>(fixedWords_.size() - 1);
}

bool LoopCompiler::planIndex(const IR::Instr &instr, const Num &index, int32_t level) {
    Poly poly;
    if (index.kind == Num::Constant || !polyOf(index, poly)) return false;
    if (!bare(poly)) {
        if (bound(poly) >= exactBound) return false;
        for (const PolyTerm &term : poly.terms)
            if (!words_[term.a].wanted || (term.b >= 0 && !words_[term.b].wanted)) return false;
    }
    poly.terms.erase(std::remove_if(poly.terms.begin(), poly.terms.end(), [](const PolyTerm &term) { return term.factor == 0; }), poly.terms.end());
    poly.constant -= 1;
    IndexPlan plan;
    Poly rest;
    rest.constant = poly.constant;
    std::map<int32_t, Poly> factors;
    for (const PolyTerm &term : poly.terms) {
        const bool a = writtenIn(level, static_cast<uint32_t>(term.a)), b = term.b >= 0 && writtenIn(level, static_cast<uint32_t>(term.b));
        if (a && b) return false;
        if (!a && !b) {
            rest.terms.push_back(term);
            continue;
        }
        Poly &factor = factors[a ? term.a : term.b];
        if (term.b < 0) factor.constant += term.factor;
        else factor.terms.push_back({a ? term.b : term.a, -1, term.factor, term.magnitude});
    }
    if (factors.size() > 3) return false;
    const std::vector<FixedWord> before = fixedWords_;
    int64_t extra = 0;
    for (const auto &[home, factor] : factors) {
        if (homes_[home].word == 0) {
            fixedWords_ = before;
            return false;
        }
        IndexTerm term;
        term.home = static_cast<uint32_t>(home);
        if (factor.terms.empty()) term.factor = factor.constant;
        else term.fixed = fixedWord(factor, level, true, extra);
        if (!factor.terms.empty() && term.fixed < 0) {
            fixedWords_ = before;
            return false;
        }
        plan.terms.push_back(term);
    }
    plan.constant = rest.constant;
    if (!rest.terms.empty()) {
        plan.fixed = fixedWord(rest, level, false, plan.constant);
        if (plan.fixed < 0) {
            fixedWords_ = before;
            return false;
        }
    }
    indexPlans_[&instr] = plan;
    return true;
}

bool LoopCompiler::useIndex(const IR::Instr &instr, size_t argument, int32_t level, Role role) {
    const ValueId id = instr.args[argument];
    const auto found = numbers_.find(id);
    if (found == numbers_.end()) return false;
    Poly poly;
    if (!reuse_ && polyOf(found->second, poly) && !poly.terms.empty()) indexUses_.push_back({poly, level, weight_});
    if (reuse_ && !noReuse_ && planIndex(instr, found->second, level)) {
        return true;
    }
    return use(id, false, ItemUse::Number, role);
}

void LoopCompiler::noteWrite(uint32_t home, const Num &value) {
    forgetHome(home);
    steps_[{level_, home}].writes++;
    if (reuse_) return;
    if (words_.size() < homes_.size()) words_.resize(homes_.size());
    WordWrite write;
    write.whole = polyOf(value, write.value);
    write.weight = weight_;
    words_[home].writes.push_back(std::move(write));
}

void LoopCompiler::noteAccess(const IR::Instr &instr) {
    if (levels_[level_].always[orderOf_.at(block_)]) accesses_.push_back({&instr, instr.a, level_, position_});
}

void LoopCompiler::chooseRanges() {
    for (const Access &access : accesses_) {
        Level &level = levels_[access.level];
        const auto found = indexPlans_.find(access.instr);
        if (level.calls || level.anyList || std::any_of(level.lists.begin(), level.lists.end(), [&](uint32_t list) { return resized_.count(list) != 0 && sameList(list, access.list); })) continue;
        if (!level.counted || level.tail - level.head + 1 > maxCopied || found == indexPlans_.end()) continue;
        if (std::any_of(levels_.begin(), levels_.end(), [&](const Level &inner) { return inner.parent == access.level; })) continue;
        const IndexPlan &plan = found->second;
        Range range;
        range.list = access.list;
        range.plan = plan;
        int64_t shift = 0;
        const bool steady = std::all_of(plan.terms.begin(), plan.terms.end(), [&](const IndexTerm &term) {
            const auto at = steps_.find({access.level, term.home});
            if (at == steps_.end() || at->second.writes != 1 || at->second.amount == 0 || !words_[term.home].whole || !words_[term.home].wanted) return false;
            const bool after = at->second.position < access.position;
            if (after && term.fixed >= 0) return false;
            if (after) shift += term.factor * at->second.amount;
            range.steps.push_back(at->second.amount);
            return true;
        });
        if (!steady) continue;
        double change = 0.0;
        for (size_t i = 0; i < plan.terms.size(); i++)
            change += std::fabs(static_cast<double>(range.steps[i])) * (plan.terms[i].fixed >= 0 ? bound(fixedWords_[plan.terms[i].fixed].value) : std::fabs(static_cast<double>(plan.terms[i].factor)));
        const double passes = std::min(16777216.0, std::floor((wide ? 4611686018427387904.0 : wideBound) / std::max(1.0, change)));
        if (passes < 64.0) continue;
        level.mostPasses = std::min(level.mostPasses, static_cast<lir::Word>(passes));
        ranged_.insert(access.instr);
        range.low = range.high = plan.constant + shift;
        range.plan.constant = 0;
        const auto same = std::find_if(level.ranges.begin(), level.ranges.end(), [&](const Range &known) {
            return known.list == range.list && known.plan.fixed == plan.fixed && known.plan.terms.size() == plan.terms.size() && std::equal(plan.terms.begin(), plan.terms.end(), known.plan.terms.begin(), [](const IndexTerm &a, const IndexTerm &b) { return a.home == b.home && a.fixed == b.fixed && a.factor == b.factor; });
        });
        if (same == level.ranges.end()) level.ranges.push_back(std::move(range));
        else {
            same->low = std::min(same->low, range.low);
            same->high = std::max(same->high, range.high);
        }
    }
}

LoopCompiler::Known LoopCompiler::describeCalculation(const IR::Instr &instr) const {
    Known known;
    known.op = instr.bc;
    known.detail = instr.bc == BytecodeOp::MathOp ? instr.b : instr.bc == BytecodeOp::ItemOfList || instr.bc == BytecodeOp::LengthOfList ? instr.a
                                                          : roundsNumber(instr)                                                          ? UINT32_MAX
                                                                                                                                         : static_cast<uint32_t>(instr.sub);
    const auto operand = [&](size_t i) {
        const auto found = i < instr.args.size() ? numbers_.find(instr.args[i]) : numbers_.end();
        return found == numbers_.end() ? Term() : term(found->second);
    };
    known.a = operand(0);
    known.b = operand(1);
    return known;
}

bool LoopCompiler::useCondition(ValueId id, int depth) {
    const auto found = conditions_.find(id);
    return found != conditions_.end() && useCondition(found->second, depth);
}

bool LoopCompiler::useCondition(const Condition &condition, int depth) {
    if (depth > 12) return false;
    switch (condition.kind) {
    case Condition::Constant:
    case Condition::Slot:
        return true;
    case Condition::Not:
        return useCondition(condition.a, depth + 1);
    case Condition::And:
    case Condition::Or:
        return useCondition(condition.a, depth + 1) && useCondition(condition.b, depth + 1);
    default:
        for (const ValueId side : {condition.a, condition.b}) {
            if (!use(side)) return false;
            if (number(side).kind == Num::Constant) literal(number(side).value);
        }
        return true;
    }
}

bool LoopCompiler::divides(const IR::Instr &instr, double &reciprocal) const {
    if (static_cast<IR::ArithKind>(instr.sub) != IR::ArithKind::Divide) return false;
    const Num &right = numbers_.at(instr.args[1]);
    if (right.kind != Num::Constant || !Emitter::exactReciprocal(right.value)) return false;
    reciprocal = 1.0 / right.value;
    return true;
}

bool LoopCompiler::constantDivisor(const IR::Instr &instr, double &divisor) const {
    const Num &right = numbers_.at(instr.args[1]);
    divisor = right.value;
    return right.kind == Num::Constant && Emitter::constantModDivisor(divisor);
}

bool LoopCompiler::roundsNumber(const IR::Instr &instr) const {
    const BytecodeInstruction &code = e_.chunk_.instructions[instr.pc];
    return instr.bc == BytecodeOp::CallNativeNumber && instr.args.size() == 1 && e_.plan_.nativeShape(code) == NativeShape::Number && e_.plan_.opcodeName(code.a) == "operator_round";
}

bool LoopCompiler::planInstruction(const IR::Instr &instr) {
    const ValueId result = instr.results.empty() ? IR::noValue : instr.results[0];
    const bool loose = instr.op == IR::Op::Var && isLoose(instr);
    const auto variableHome = [&](Home *&home) {
        if (instr.a >= e_.promotedIndex_.size() || e_.promotedIndex_[instr.a] < 0) return false;
        const uint32_t k = e_.promoted(instr.a);
        home = &homes_[homeFor(e_.variableSlot(k), k, 0)];
        return true;
    };
    const auto copy = [&](bool raw) {
        Num number = numbers_[instr.args[0]];
        number.raw = raw;
        if (!raw) number.typed = false;
        define(result, number);
        return true;
    };
    switch (instr.bc) {
    case BytecodeOp::Nop:
    case BytecodeOp::PopNumber:
    case BytecodeOp::PopBoolean:
    case BytecodeOp::PopValue:
        return true;
    case BytecodeOp::Yield: {
        const int procedure = e_.analysis_.procedureAt(instr.pc);
        if (procedure < 0 || static_cast<size_t>(procedure) >= e_.chunk_.procedures.size() || !e_.chunk_.procedures[procedure].runWithoutScreenRefresh) needsWarp_ = true;
        return true;
    }
    case BytecodeOp::PushConstNumber:
    case BytecodeOp::PushConstValue: {
        Num number;
        number.kind = Num::Constant;
        if (instr.bc == BytecodeOp::PushConstNumber) {
            number.value = e_.chunk_.numberConstants[instr.a];
        } else {
            if (!e_.code_.constantCompareNumber[instr.a]) return reject("text constant");
            number.value = e_.constantNumber(instr.a);
            number.typed = !e_.chunk_.constants[instr.a].isRealNumber();
            number.reference = instr.a;
        }
        if (number.value != number.value) return reject("NaN constant");
        define(result, number);
        return true;
    }
    case BytecodeOp::PushConstBoolean: {
        Condition condition;
        condition.value = e_.chunk_.boolConstants[instr.a];
        conditions_[result] = condition;
        return true;
    }
    case BytecodeOp::PushVarNumber:
    case BytecodeOp::PushVarValue: {
        if (loose) {
            defineTemp(result, false);
            return true;
        }
        Home *home;
        if (!variableHome(home)) return reject("variable without a slot");
        home->read |= !home->settled;
        home->used = true;
        Num number;
        number.kind = Num::Home;
        number.index = static_cast<uint32_t>(home - homes_.data());
        number.raw = instr.bc == BytecodeOp::PushVarValue;
        define(result, number);
        return true;
    }
    case BytecodeOp::PushArg: {
        if (const int32_t site = siteOf(block_); site >= 0) {
            Num number = sites_[site].numbers[instr.a];
            if (number.kind == Num::None) return reject("argument");
            define(result, number);
            return true;
        }
        if (instr.a >= Runtime::maxTypedArguments || instr.a >= baseParams_) return reject("argument");
        Num number;
        number.kind = Num::Home;
        number.index = homeFor(e_.valueSlot(instr.a), -1, instr.a);
        number.raw = true;
        homes_[number.index].read = homes_[number.index].used = true;
        define(result, number);
        return true;
    }
    case BytecodeOp::StoreVarNumber:
    case BytecodeOp::StoreVarValue: {
        if (loose) {
            if (number(instr.args[0]).kind == Num::Constant) literal(number(instr.args[0]).value);
            return use(instr.args[0], true) || reject("stored value");
        }
        Home *home;
        if (!variableHome(home)) return reject("variable without a slot");
        home->written = true;
        home->settled |= everyPass_ && !home->read;
        home->weight += weight_;
        const Num value = numbers_[instr.args[0]];
        noteWrite(static_cast<uint32_t>(home - homes_.data()), value);
        if (value.typed) home->typedWrite = true;
        if (value.kind == Num::Constant) literal(value.value);
        return use(instr.args[0], true) || reject("stored value");
    }
    case BytecodeOp::ChangeVarNumber: {
        if (loose) {
            if (number(instr.args[0]).kind == Num::Constant) literal(number(instr.args[0]).value);
            return use(instr.args[0]) || reject("changed value");
        }
        Home *home;
        if (!variableHome(home)) return reject("variable without a slot");
        home->read |= !home->settled;
        home->used = true;
        home->written = true;
        home->weight += 2 * weight_;
        const Num amount = numbers_[instr.args[0]];
        const uint32_t index = static_cast<uint32_t>(home - homes_.data());
        Num before, after;
        before.kind = Num::Home;
        before.index = index;
        if (amount.kind == Num::Constant) literal(amount.value);
        Poly poly;
        if (combine(IR::ArithKind::Add, before, amount, poly)) {
            polys_.push_back(std::move(poly));
            after.kind = Num::Temp;
            after.poly = static_cast<int32_t>(polys_.size() - 1);
        }
        noteWrite(index, after);
        if (after.kind == Num::Temp && amount.kind == Num::Constant && std::fabs(amount.value) <= 1024.0 && levels_[level_].always[orderOf_.at(block_)]) {
            Step &step = steps_[{level_, index}];
            step.amount = static_cast<int64_t>(amount.value);
            step.position = position_;
        }
        work_++;
        return use(instr.args[0]) || reject("changed value");
    }
    case BytecodeOp::ConvertNumberToValue:
        return use(instr.args[0], false, ItemUse::Number, Role::Copy) ? copy(false) : reject("converted value");
    case BytecodeOp::ConvertValueToNumber:
        return use(instr.args[0], false, ItemUse::Convert, Role::Copy) ? copy(false) : reject("converted value");
    case BytecodeOp::ConvertBooleanToValue: {
        if (!useCondition(instr.args[0], 0)) return reject("condition");
        const Condition condition = conditions_[instr.args[0]];
        defineTemp(result, false);
        conditions_[result] = condition;
        return true;
    }
    case BytecodeOp::MathOp: {
        const bool copies = static_cast<BytecodeMathOp>(instr.b) == BytecodeMathOp::NanToZero;
        const Known known = describeCalculation(instr);
        if (!copies && reuse(known, result)) return true;
        if (copies) return use(instr.args[0], false, ItemUse::Number, Role::Copy) ? copy(false) : reject("math operand");
        const int32_t level = fixedLevel(instr);
        const uint32_t weight = weight_;
        if (level >= 0) weight_ = weightAt(levels_[level].depth) / 8;
        const bool ok = use(instr.args[0], false, ItemUse::Number, Role::Operand);
        weight_ = weight;
        if (!ok) return reject("math operand");
        work_++;
        const BytecodeMathOp op = static_cast<BytecodeMathOp>(instr.b);
        const bool keeps = op == BytecodeMathOp::Floor || op == BytecodeMathOp::Ceiling || op == BytecodeMathOp::Abs;
        defineResult(instr, known, level, !keeps || numbers_[instr.args[0]].maybeNaN);
        return true;
    }
    case BytecodeOp::NumEquals:
    case BytecodeOp::NumLess:
    case BytecodeOp::NumGreater:
    case BytecodeOp::ValueEquals:
    case BytecodeOp::ValueLess:
    case BytecodeOp::ValueGreater:
    case BytecodeOp::JumpIfNumCompareFalse:
    case BytecodeOp::JumpIfNumCompareTrue: {
        Condition condition;
        condition.kind = Condition::Compare;
        condition.a = instr.args[0];
        condition.b = instr.args[1];
        if (instr.op == IR::Op::NumCompare) condition.compare = static_cast<BytecodeCompareKind>(instr.b);
        else if (instr.bc == BytecodeOp::NumLess || instr.bc == BytecodeOp::ValueLess) condition.compare = BytecodeCompareKind::Less;
        else if (instr.bc == BytecodeOp::NumGreater || instr.bc == BytecodeOp::ValueGreater) condition.compare = BytecodeCompareKind::Greater;
        if (!use(condition.a) || !use(condition.b)) return reject("compared value");
        conditions_[result] = condition;
        work_++;
        return true;
    }
    case BytecodeOp::CallNativeBoolean: {
        const IR::ArithKind kind = static_cast<IR::ArithKind>(instr.sub);
        if (instr.op != IR::Op::Arith || (kind != IR::ArithKind::And && kind != IR::ArithKind::Or && kind != IR::ArithKind::Not)) return reject("boolean block");
        Condition condition;
        condition.kind = kind == IR::ArithKind::And ? Condition::And : kind == IR::ArithKind::Or ? Condition::Or
                                                                                                 : Condition::Not;
        condition.a = instr.args[0];
        condition.b = instr.args.size() > 1 ? instr.args[1] : instr.args[0];
        conditions_[result] = condition;
        return true;
    }
    case BytecodeOp::CallNativeNumber: {
        work_++;
        const bool known = roundsNumber(instr) || (instr.op == IR::Op::Arith && instr.args.size() == 2);
        const Known calculation = known ? describeCalculation(instr) : Known();
        if (known && reuse(calculation, result)) return true;
        if (!known) return reject("number block " + e_.plan_.opcodeName(e_.chunk_.instructions[instr.pc].a));
        const int32_t level = fixedLevel(instr);
        const uint32_t weight = weight_;
        if (level >= 0) weight_ = weightAt(levels_[level].depth) / 8;
        bool ok = true;
        for (const ValueId id : instr.args)
            ok = ok && use(id, false, ItemUse::Number, Role::Operand);
        if (!ok) return reject("operand");
        const Num left = numbers_[instr.args[0]], right = numbers_[instr.args.back()];
        const IR::ArithKind kind = static_cast<IR::ArithKind>(instr.sub);
        if (roundsNumber(instr) || kind == IR::ArithKind::Mod) {
            weight_ = weight;
            needsFourth_ = true;
            defineResult(instr, calculation, level, kind == IR::ArithKind::Mod || left.maybeNaN);
            return true;
        }
        double constant;
        if (left.kind == Num::Constant) literal(left.value);
        if (right.kind == Num::Constant) literal(divides(instr, constant) ? constant : right.value);
        weight_ = weight;
        int32_t index = -1;
        Poly poly;
        if (combine(kind, left, right, poly)) {
            index = static_cast<int32_t>(polys_.size());
            polys_.push_back(std::move(poly));
        }
        defineResult(instr, calculation, level, left.maybeNaN || right.maybeNaN || !e_.valueNonNan(origin(result)), false, index);
        return true;
    }
    case BytecodeOp::ItemOfList: {
        const Known known = describeCalculation(instr);
        if (reuse(known, result)) return true;
        const int32_t level = fixedLevel(instr);
        const uint32_t weight = weight_;
        if (level >= 0) weight_ = weightAt(levels_[level].depth) / 8;
        ListUse &list = lists_[listFor(instr.a)];
        list.baseWeight += weight_;
        list.countWeight += weight_;
        work_++;
        const bool ok = useIndex(instr, 0, level >= 0 ? level : level_, Role::Operand);
        weight_ = weight;
        if (!ok) return reject("list index");
        if (level < 0) noteAccess(instr);
        defineResult(instr, known, level, true, true);
        return true;
    }
    case BytecodeOp::ReplaceInList: {
        ListUse &list = lists_[listFor(instr.a)];
        list.baseWeight += weight_;
        list.countWeight += weight_;
        work_++;
        if (numbers_[instr.args[0]].kind == Num::Constant) literal(numbers_[instr.args[0]].value);
        forgetList(instr.a);
        noteAccess(instr);
        return (use(instr.args[0], true) && useIndex(instr, 1, level_, Role::Final)) || reject("list item");
    }
    case BytecodeOp::AddToList: {
        ListUse &list = lists_[listFor(instr.a)];
        list.baseWeight += weight_;
        list.countWeight += 2 * weight_;
        work_++;
        forgetList(instr.a);
        forgetLength(instr.a);
        return use(instr.args[0], true) || reject("list item");
    }
    case BytecodeOp::LengthOfList: {
        const Known known = describeCalculation(instr);
        if (reuse(known, result)) return true;
        const int32_t level = fixedLevel(instr);
        lists_[listFor(instr.a)].countWeight += level < 0 ? weight_ : weightAt(levels_[level].depth) / 8;
        defineResult(instr, known, level, false);
        return true;
    }
    default:
        return reject(std::string("block ") + BytecodeDisassembler::opMnemonic(instr.bc));
    }
}

void LoopCompiler::carryKnown(BlockId target) {
    const auto [at, first] = knownAt_.try_emplace(target, known_);
    if (first) return;
    std::vector<Known> &kept = at->second;
    kept.erase(std::remove_if(kept.begin(), kept.end(), [&](const Known &known) { return std::none_of(known_.begin(), known_.end(), [&](const Known &other) { return other.sameAs(known) && other.result.index == known.result.index; }); }), kept.end());
}

bool LoopCompiler::startsOutside(BlockId target) const {
    return orderOf_.count(target) == 0 || (levelOf_[orderOf_.at(target)] != level_ && levels_[levelOf_[orderOf_.at(target)]].block != target);
}

bool LoopCompiler::planEdges(BlockId id) {
    const IR::Block &block = body(id);
    if (callAt_.count(id) != 0 || returnAt_.count(id) != 0) {
        const BlockId target = successors(id)[0];
        if (startsOutside(target)) return reject("jump into a loop");
        carryKnown(target);
        return true;
    }
    if (!block.instrs.empty() && resumed_.count(block.edges[0].target) != 0 && (block.instrs.back().bc == BytecodeOp::CallProcedure || block.instrs.back().bc == BytecodeOp::CallProcedureValue)) return true;
    const size_t own = siteOf(id) >= 0 ? sites_[siteOf(id)].argCount : baseParams_;
    const IR::Instr *step = !block.instrs.empty() && block.instrs.back().op == IR::Op::RepeatStep ? &block.instrs.back() : nullptr;
    const int edges = block.term == IR::Terminator::Br ? 1 : block.term == IR::Terminator::CondBr ? 2
                                                                                                  : 0;
    for (int i = 0; i < edges; i++) {
        const IR::Edge &edge = block.edges[i];
        if (!body(edge.target).reachable) return reject("edge");
        const bool within = orderOf_.count(edge.target) != 0;
        const BytecodeIndex target = body(edge.target).startPc;
        size_t carried = edge.args.size();
        if (!within) {
            const bool leaves = target >= head_ && target <= tail_;
            if (siteOf(id) >= 0 || carried > own + (leaves ? levels_[level_].scope : 0)) return reject("stack shape");
        } else {
            const size_t order = orderOf_.at(edge.target);
            const int32_t level = levelOf_[order];
            if (carried != body(edge.target).params.size()) return reject("stack shape");
            if (order <= orderOf_.at(id)) {
                if (levels_[level].block != edge.target || !inside(level_, level)) return reject("jump backwards");
            } else {
                if (!inside(level_, level)) {
                    if (levels_[level].block != edge.target || !inside(level_, levels_[level].parent)) return reject("jump into a loop");
                    if (levels_[level].counted) {
                        carried--;
                        if (!use(edge.args[carried])) return reject("repeat count");
                        if (!wide && number(edge.args[carried]).kind == Num::Constant && number(edge.args[carried]).value >= maxRepeats) return reject("repeat count");
                        if (!startValue_.emplace(id, edge.args[carried]).second) return reject("two loops start at once");
                        if (number(edge.args[carried]).kind == Num::Constant) literal(number(edge.args[carried]).value);
                    }
                }
                carryKnown(edge.target);
            }
        }
        if (carried > block.params.size()) return reject("stack shape");
        for (size_t k = 0; k < carried; k++) {
            if (edge.args[k] == block.params[k]) continue;
            if (step != nullptr && within && i == 1 && k + 1 == block.params.size() && edge.args[k] == step->results[0]) continue;
            return reject("value kept across blocks");
        }
    }
    return true;
}

bool LoopCompiler::planBlock(BlockId id) {
    const IR::Block &block = body(id);
    const size_t order = orderOf_.at(id);
    block_ = id;
    level_ = levelOf_[order];
    weight_ = weightAt(levels_[level_].depth);
    everyPass_ = levels_[0].always[order];
    operands_.clear();
    known_.clear();
    if (levels_[level_].block != id && resumed_.count(id) == 0) known_ = std::move(knownAt_[id]);
    position_ = base_;
    if (!startBlock(id)) return false;

    const std::vector<uint8_t> &normal = normal_.at(id);
    const bool counted = levels_[level_].counted && levels_[level_].block == id;
    bool called = false;
    for (size_t i = 0; i < block.instrs.size(); i++) {
        const IR::Instr &instr = block.instrs[i];
        position_ = base_ + 1 + i;
        if (instr.op == IR::Op::RepeatStep) {
            if (!counted) return reject("repeat inside the loop");
            break;
        }
        if (normal[i]) {
            size_t last = i;
            while (last + 1 < block.instrs.size() && normal[last + 1])
                last++;
            if (!planStretch(id, i, last)) return false;
            called = stretches_.at({id, i}).call;
            i = last;
            continue;
        }
        if (instr.op == IR::Op::Call) {
            if (!planCall(id, instr)) return false;
            operands_.clear();
            continue;
        }
        if (!planInstruction(instr)) return false;
        operands_.clear();
        if (instr.op != IR::Op::NumCompare) apply(instr);
        if ((instr.effects & IR::Writes) == 0) continue;
        if (writesVariable(instr.bc) && !isLoose(instr)) {
            const uint32_t slot = e_.variableSlot(static_cast<uint32_t>(variableOf(instr)));
            const Shape shape = shapeNow();
            for (const Entry &entry : shape.entries)
                if (entry.num.kind == Num::Home && homes_[entry.num.index].slot == slot) return reject("value kept across a write");
        }
        if (!restartAt(instr.pc + 1)) return false;
    }
    position_ = base_ + 1 + block.instrs.size();
    base_ = position_ + 1;
    if (returnAt_.count(id) != 0 && !planReturn(id)) return false;
    if (block.term == IR::Terminator::CondBr && !counted && !useCondition(block.cond, 0)) return reject("condition");
    if (!called && !planEdges(id)) return false;
    if (restarted_ != nullptr) holdShape(*restarted_);
    return true;
}

bool LoopCompiler::findLevels() {
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    inner_.insert(inner_.begin(), {head_, tail_});
    if (inner_.size() > Context::maxLoopLevels) return reject("too many loops");
    for (const auto &[head, tail] : inner_) {
        Level level;
        level.head = head;
        level.tail = tail;
        level.block = e_.blockStartingAt(head);
        level.door.pc = head;
        level.door.level = static_cast<int32_t>(levels_.size());
        level.door.block = level.block;
        if (level.block == IR::noBlock || orderOf_.count(level.block) == 0) return reject("unreachable");
        for (size_t i = 0; i < levels_.size(); i++)
            if (levels_[i].head <= head && levels_[i].tail >= tail) level.parent = static_cast<int32_t>(i);
            else if (levels_[i].tail >= head) return reject("loops overlap");
        level.depth = level.parent < 0 ? 0 : levels_[level.parent].depth + 1;
        const IR::Block &block = blocks[level.block];
        level.counted = !block.instrs.empty() && block.instrs.back().op == IR::Op::RepeatStep;
        if (level.counted && (block.params.empty() || block.instrs.back().args[0] != block.params.back() || block.term != IR::Terminator::CondBr)) return reject("repeat inside the loop");
        if (level.counted && level.parent >= 0 && block.instrs.size() != 1) return reject("repeat inside the loop");
        level.scope = (level.parent < 0 ? 0 : levels_[level.parent].scope) + (level.counted ? 1 : 0);
        if (level.counted) level.counterSlot = e_.valueSlot(static_cast<uint32_t>(block.params.size()) - 1);
        levels_.push_back(std::move(level));
    }
    baseParams_ = blocks[blocks_[0]].params.size() - levels_[0].scope;
    for (const BlockId id : blocks_) {
        int32_t innermost = 0;
        const BytecodeIndex at = rootPc(id);
        for (size_t i = 0; i < levels_.size(); i++)
            if (at >= levels_[i].head && at <= levels_[i].tail) innermost = static_cast<int32_t>(i);
        levelOf_.push_back(innermost);
    }
    if (!chooseNormal()) return false;
    for (size_t order = 0; order < blocks_.size(); order++) {
        const BlockId id = blocks_[order];
        for (const IR::Instr &instr : body(id).instrs) {
            const bool list = instr.op == IR::Op::List && (instr.effects & IR::Writes) != 0;
            const bool variable = writesVariable(instr.bc) && variableOf(instr) >= 0;
            const bool call = instr.op == IR::Op::Call && callAt_.count(id) == 0;
            const bool lists = !call && instr.op != IR::Op::Call && touchesLists(instr);
            if (list && instr.bc != BytecodeOp::ReplaceInList) resized_.insert(instr.a);
            for (int32_t level = levelOf_[order]; level >= 0; level = levels_[level].parent) {
                if (list) levels_[level].lists.insert(instr.a);
                if (variable) levels_[level].writes.insert(e_.variableSlot(static_cast<uint32_t>(variableOf(instr))));
                levels_[level].calls |= call;
                levels_[level].anyList |= call || lists;
            }
        }
    }
    for (const BlockId id : blocks_) {
        if (resumed_.count(id) == 0 || std::any_of(levels_.begin(), levels_.end(), [id](const Level &level) { return level.block == id; })) continue;
        Door door;
        door.pc = body(id).startPc;
        door.level = levelOf_[orderOf_.at(id)];
        door.block = id;
        door.resumes = true;
        resumes_.push_back(door);
    }
    for (size_t i = 0; i < levels_.size(); i++)
        findAlways(levels_[i], static_cast<int32_t>(i));
    return true;
}

void LoopCompiler::findAlways(Level &level, int32_t index) {
    level.always.assign(blocks_.size(), false);
    size_t reach = 0;
    for (size_t order = 0; order < blocks_.size(); order++) {
        if (!inside(levelOf_[order], index)) continue;
        level.always[order] = reach <= order;
        const IR::Block &block = body(blocks_[order]);
        for (const BlockId next : successors(blocks_[order])) {
            const auto target = orderOf_.find(next);
            if (target == orderOf_.end() || !inside(levelOf_[target->second], index)) continue;
            if (blocks_[target->second] == level.block) {
                if (siteOf(blocks_[order]) >= 0 || block.endPc != level.tail + 1) reach = blocks_.size();
            } else reach = std::max(reach, target->second);
        }
    }
}

std::vector<LoopCompiler::Door *> LoopCompiler::doors() {
    std::vector<Door *> all;
    for (Level &level : levels_)
        all.push_back(&level.door);
    for (Door &door : resumes_)
        all.push_back(&door);
    return all;
}

bool LoopCompiler::startsLevel(BlockId target) const {
    const auto order = orderOf_.find(target);
    if (order == orderOf_.end()) return false;
    const int32_t level = levelOf_[order->second];
    return levels_[level].block == target && !inside(levelOf_[orderOf_.at(block_)], level);
}

void LoopCompiler::colorTemps(int &colors) {
    std::vector<uint32_t> active;
    std::vector<uint8_t> taken;
    for (uint32_t t = 0; t < temps_.size(); t++) {
        if (!temps_[t].needed) continue;
        for (size_t i = 0; i < active.size();) {
            if (temps_[active[i]].last <= temps_[t].def) {
                taken[temps_[active[i]].color] = 0;
                active.erase(active.begin() + static_cast<std::ptrdiff_t>(i));
            } else i++;
        }
        size_t color = 0;
        while (color < taken.size() && taken[color])
            color++;
        if (color == taken.size()) taken.push_back(0);
        taken[color] = 1;
        temps_[t].color = static_cast<int>(color);
        colors = std::max(colors, static_cast<int>(color) + 1);
        active.push_back(t);
    }
}

void LoopCompiler::chooseWords() {
    words_.resize(homes_.size());
    std::vector<uint32_t> queue;
    const auto want = [&](const Poly &poly) {
        for (const PolyTerm &term : poly.terms)
            for (const int32_t home : {term.a, term.b}) {
                if (home < 0 || words_[home].wanted) continue;
                words_[home].wanted = true;
                queue.push_back(static_cast<uint32_t>(home));
            }
    };
    const auto wantSources = [&]() {
        while (!queue.empty()) {
            const uint32_t home = queue.back();
            queue.pop_back();
            for (const WordWrite &write : words_[home].writes)
                want(write.value);
        }
    };
    for (const IndexUse &index : indexUses_)
        want(index.value);
    wantSources();
    if (!wide) {
        for (const IndexUse &index : indexUses_)
            for (const PolyTerm &term : index.value.terms)
                if (term.b >= 0) words_[term.a].multiplied = words_[term.b].multiplied = true;
        for (size_t i = 0; i < words_.size(); i++) {
            for (const WordWrite &write : words_[i].writes) {
                const bool own = std::any_of(write.value.terms.begin(), write.value.terms.end(), [i](const PolyTerm &term) { return term.a == static_cast<int32_t>(i) && term.b < 0; });
                for (const PolyTerm &term : write.value.terms) {
                    if (term.b >= 0) words_[term.a].multiplied = words_[term.b].multiplied = true;
                    else if (own && term.a != static_cast<int32_t>(i)) words_[term.a].multiplied = true;
                }
            }
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (const WordHome &home : words_) {
                uint32_t source;
                int64_t offset;
                for (const WordWrite &write : home.writes) {
                    if (!home.multiplied || !write.whole || !singleHome(write.value, source, offset) || words_[source].multiplied) continue;
                    words_[source].multiplied = changed = true;
                }
            }
        }
    }
    double drift = 0.0;
    size_t sums = 0;
    for (const WordHome &home : words_)
        for (const WordWrite &write : home.writes)
            if (write.value.terms.size() > 1) sums++;
    const double maxChange = wide ? 2 * narrowBound : maxSelfChange / static_cast<double>(std::max<size_t>(1, sums));
    for (WordHome &home : words_) {
        for (const WordWrite &write : home.writes)
            if (home.wanted && write.whole && !write.value.terms.empty()) drift += write.value.magnitude;
        home.wanted = false;
    }
    const auto settle = [&](size_t index) {
        WordHome &home = words_[index];
        const bool whole = home.whole, narrow = home.narrow, medium = home.medium, small = home.small;
        home.small &= drift <= maxSmallDrift;
        home.medium &= drift <= maxMediumDrift;
        home.whole &= drift <= maxDrift;
        for (const WordWrite &write : home.writes) {
            if (!write.whole) home.whole = false;
            if (!home.whole) break;
            uint32_t source;
            int64_t offset;
            if (write.value.terms.empty()) {
                if (wide) continue;
                home.small &= write.value.magnitude <= smallBound / 2;
                home.medium &= write.value.magnitude <= mediumBound / 2;
                continue;
            }
            if (singleHome(write.value, source, offset)) {
                home.whole &= words_[source].whole;
                home.narrow &= words_[source].narrow;
                home.medium &= words_[source].medium;
                home.small &= words_[source].small;
                continue;
            }
            home.narrow = home.medium = home.small = false;
            Poly rest = write.value;
            const auto self = std::find_if(rest.terms.begin(), rest.terms.end(), [&](const PolyTerm &term) { return term.a == static_cast<int32_t>(index) && term.b < 0; });
            if (self != rest.terms.end() && self->magnitude == 1.0) {
                rest.terms.erase(self);
                home.whole &= bound(rest) <= maxChange;
            } else home.whole &= bound(rest) < wideBound / 2;
        }
        if (!home.whole) home.narrow = home.medium = home.small = false;
        return whole != home.whole || narrow != home.narrow || medium != home.medium || small != home.small;
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 0; i < words_.size(); i++)
            changed |= settle(i);
    }
    for (const IndexUse &index : indexUses_) {
        const bool usable = bound(index.value) < exactBound;
        const bool alone = bare(index.value) && words_[index.value.terms[0].a].writes.empty();
        if (usable && !alone) want(index.value);
        if (!usable && !bare(index.value)) continue;
        for (const PolyTerm &term : index.value.terms)
            for (const int32_t home : {term.a, term.b})
                if (home >= 0 && writtenIn(index.level, static_cast<uint32_t>(home))) words_[home].uses += index.weight;
    }
    wantSources();
    for (WordHome &home : words_) {
        bool simple = home.whole;
        for (const WordWrite &write : home.writes) {
            home.writeWeight += write.weight;
            uint32_t source;
            int64_t offset;
            simple &= write.value.terms.empty() || singleHome(write.value, source, offset);
        }
        home.chosen = home.uses != 0 && (simple || home.uses > home.writeWeight);
    }
}

void LoopCompiler::allocateWords(bool again) {
    struct Candidate {
        uint32_t weight;
        lir::Int *reg;
    };
    std::vector<lir::Int> words = {lir::S3, lir::S1, lir::S4, lir::S5};
    if (scratchInMemory) std::swap(words[0], words[1]);
    for (int i = 6; i < savedWords; i++)
        words.push_back(lir::S0 + i);
    const size_t saved = words.size();
    for (int i = 3; i < scratchWords && !scratchInMemory; i++)
        words.push_back(lir::R0 + i);
    size_t used = 0;
    std::vector<Candidate> candidates;
    for (Level &level : levels_) {
        level.counter = 0;
        if (level.counted) candidates.push_back({weightAt(level.depth) * 4, &level.counter});
    }
    for (size_t i = 0; i < homes_.size(); i++) {
        if (again ? homes_[i].word != 0 : words_[i].chosen) candidates.push_back({again ? UINT32_MAX : words_[i].uses * 2 + 1, &homes_[i].word});
    }
    for (FixedWord &fixed : fixedWords_)
        candidates.push_back({fixed.weight * 2, &fixed.reg});
    for (size_t i = 0; i < lists_.size(); i++) {
        ListUse &list = lists_[i];
        list.base = list.count = 0;
        list.baseOffset = static_cast<lir::Word>(offsetof(Context, loopLists)) + static_cast<lir::Word>(2 * i * sizeof(intptr_t));
        list.countOffset = list.baseOffset + static_cast<lir::Word>(sizeof(intptr_t));
        candidates.push_back({list.baseWeight, &list.base});
        candidates.push_back({list.countWeight, &list.count});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) { return a.weight > b.weight; });
    for (const Candidate &candidate : candidates) {
        if (used == words.size()) break;
        if (candidate.weight == 0 || (used >= saved && candidate.weight <= 4 * interrupted_)) continue;
        *candidate.reg = words[used++];
    }
    for (ListUse &list : lists_) {
        if (list.base != 0) list.baseOffset = 0;
        else list.base = lir::MEM1(lir::S0);
        if (list.count != 0) list.countOffset = 0;
        else list.count = lir::MEM1(lir::S0);
    }
    scratchRegisters = 5;
    savedRegisters = 6;
    liveWords_.clear();
    for (size_t i = 0; i < used; i++) {
        if (words[i] >= lir::S6) savedRegisters = std::max(savedRegisters, wide ? 8 : words[i] - lir::S0 + 1);
        if (words[i] < lir::S0) {
            scratchRegisters = std::max(scratchRegisters, words[i] - lir::R0 + 1);
            liveWords_.push_back(words[i]);
        }
    }
}

bool LoopCompiler::allocate() {
    int colors = 0;
    colorTemps(colors);
    const int first = needsFourth_ ? 4 : 3;
    int room = highestFloat - first - colors;
    if (room < 0) return reject("needs " + std::to_string(colors) + " temporaries");
    for (Temp &temp : temps_)
        temp.reg = lir::FR(first + temp.color);
    int next = first + colors;
    allocateWords(true);

    struct Candidate {
        int64_t weight;
        lir::Int *reg;
    };
    std::vector<Candidate> floats;
    const int64_t reload = int64_t(2) * interrupted_;
    for (Home &home : homes_)
        floats.push_back({int64_t(home.weight) * 2 - reload, &home.reg});
    for (Literal &constant : literals_)
        floats.push_back({int64_t(constant.weight) * 2 - 1 - reload, &constant.reg});
    for (Fixed &fixed : fixed_)
        if (fixed.needed) floats.push_back({int64_t(fixed.weight) * 2 - reload, &fixed.reg});
    const auto heavier = [](const Candidate &a, const Candidate &b) { return a.weight > b.weight; };
    std::stable_sort(floats.begin(), floats.end(), heavier);
    for (const Candidate &candidate : floats) {
        if (room == 0 || (interrupted_ != 0 && candidate.weight <= 0)) break;
        *candidate.reg = lir::FR(next++);
        room--;
    }
    floatRegisters = next;

    for (const Fixed &fixed : fixed_)
        if (fixed.reg != 0) liveFloats_.push_back(fixed.reg);
    for (const Home &home : homes_)
        if (home.reg != 0) liveFloats_.push_back(home.reg);
    for (const Literal &constant : literals_)
        if (constant.reg != 0) liveFloats_.push_back(constant.reg);
    return true;
}

bool LoopCompiler::analyse(bool reuse) {
    reuse_ = reuse;
    numbers_.clear();
    conditions_.clear();
    stored_.clear();
    restarts_.clear();
    restarted_ = nullptr;
    stretches_.clear();
    loads_.clear();
    copies_.clear();
    tests_.clear();
    ordered_.clear();
    alias_.clear();
    interrupted_ = 0;
    temps_.clear();
    literals_.clear();
    known_.clear();
    knownAt_.clear();
    reused_.clear();
    knownFixed_.clear();
    fixed_.clear();
    fixedWords_.clear();
    indexPlans_.clear();
    polys_.clear();
    startValue_.clear();
    steps_.clear();
    accesses_.clear();
    ranged_.clear();
    for (Level &level : levels_) {
        level.ranges.clear();
        level.mostPasses = 1 << 24;
    }
    if (!reuse) indexUses_.clear();
    base_ = 0;
    for (ListUse &list : lists_)
        list.baseWeight = list.countWeight = 0;
    for (Home &home : homes_) {
        const Home old = home;
        home = Home();
        home.slot = old.slot;
        home.variable = old.variable;
        home.argument = old.argument;
        home.word = old.word;
    }
    for (const BlockId block : blocks_)
        if (!planBlock(block)) return false;
    settleNeeds();
    if (reuse && !noReuse_) chooseRanges();
    return true;
}

bool LoopCompiler::plan() {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    if (!layout.ok || layout.flags != layout.tag + 1) return reject("value layout");
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    if (!gather()) return false;
    if (tail_ - head_ + 1 > maxLoopInstructions || !expandCalls()) return !retry_ && reject("too large");
    for (const ValueId param : blocks[blocks_[0]].params) {
        const IR::Type type = e_.hir_.function.values[param].type;
        if (type != IR::Type::Val) return reject("open stack at the head");
    }
    if (!findLevels() || !analyse(false)) return false;
    for (const Home &home : homes_)
        if (home.exact && home.typedWrite) return reject("text number kept in a variable");
    if (lists_.empty() && forcedExitEvery() == 0) return reject("no list blocks");
    if (work_ == 0) return reject("nothing to gain");
    if (const size_t interruptions = stretches_.size() + resumes_.size(); interruptions != 0 && forcedExitEvery() == 0) {
        if (levels_.size() > 1) return reject("inner loops do better alone");
        if (work_ < minWorkPerInterruption * interruptions) return reject("too many other blocks");
    }
    if (lists_.size() > Context::maxLoopLists) return reject("too many lists");
    for (const auto &[value, number] : numbers_)
        if (number.kind == Num::Temp && number.raw) wanted_[value] = temps_[number.index].item;
    chooseWords();
    allocateWords(false);
    if (analyse(true) && allocate()) return true;
    for (Home &home : homes_)
        home.word = 0;
    for (WordHome &home : words_)
        home.whole = home.wanted = home.chosen = false;
    noReuse_ = true;
    return analyse(true) && allocate();
}

} // namespace BytecodeJitInternal

#endif
