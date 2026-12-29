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
constexpr int highestFloat = lir::floatRegisters < 22 ? lir::floatRegisters : 22;
constexpr int scratchWords = std::min(10, lir::integerRegisters - lir::savedRegisters);
} // namespace

bool LoopCompiler::enabled() {
    static const bool on = [] {
        const char *value = std::getenv("SE_JIT_LOOPS");
        return value == nullptr || std::string(value) != "0";
    }();
    return wide && on && scratchWords >= 4 && highestFloat >= 12;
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
    return std::to_string(blocks_.size()) + " blocks, " + std::to_string(pinned) + "/" + std::to_string(homes_.size()) + " variables and arguments in registers, " + std::to_string(lists_.size()) + " lists, " + std::to_string(temps_.size()) + " temporaries";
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
            known.weight++;
            return;
        }
    }
    literals_.push_back({value, 1, 0});
}

void LoopCompiler::defineTemp(ValueId id, bool maybeNaN, bool raw) {
    Temp temp;
    temp.block = block_;
    temp.def = temp.last = position_;
    temps_.push_back(temp);
    Num number;
    number.kind = Num::Temp;
    number.index = static_cast<uint32_t>(temps_.size() - 1);
    number.maybeNaN = maybeNaN;
    number.raw = raw;
    define(id, number);
}

bool LoopCompiler::use(ValueId id, bool exact, ItemUse item) {
    const auto found = numbers_.find(id);
    if (found == numbers_.end()) return false;
    const Num &number = found->second;
    const auto last = lastUse_.find(id);
    if (last == lastUse_.end()) return false;
    last->second = std::max(last->second, position_);
    if (number.kind == Num::Temp) temps_[number.index].last = std::max(temps_[number.index].last, position_);
    if (number.kind == Num::Home) {
        homes_[number.index].weight++;
        if (exact && number.raw) homes_[number.index].exact = true;
    }
    if (const auto read = items_.find(id); read != items_.end()) read->second = std::max(read->second, exact ? ItemUse::Plain : item);
    return true;
}

bool LoopCompiler::useCondition(ValueId id, int depth) {
    const auto found = conditions_.find(id);
    if (found == conditions_.end() || depth > 12) return false;
    const Condition &condition = found->second;
    switch (condition.kind) {
    case Condition::Constant:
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
    for (const ValueId id : instr.results)
        lastUse_[id] = position_;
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
            if (!e_.code_.constantIsNumber[instr.a]) return reject("text constant");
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
        Home *home;
        if (!variableHome(home)) return reject("variable without a slot");
        home->read |= !home->settled;
        Num number;
        number.kind = Num::Home;
        number.index = static_cast<uint32_t>(home - homes_.data());
        number.raw = instr.bc == BytecodeOp::PushVarValue;
        define(result, number);
        return true;
    }
    case BytecodeOp::PushArg: {
        const IR::Block &head = e_.hir_.function.blocks[blocks_[0]];
        if (instr.a >= Runtime::maxTypedArguments || instr.a >= head.params.size()) return reject("argument");
        Num number;
        number.kind = Num::Home;
        number.index = homeFor(e_.valueSlot(instr.a), -1, instr.a);
        number.raw = true;
        homes_[number.index].read = true;
        define(result, number);
        return true;
    }
    case BytecodeOp::StoreVarNumber:
    case BytecodeOp::StoreVarValue: {
        Home *home;
        if (!variableHome(home)) return reject("variable without a slot");
        home->written = true;
        home->settled |= everyPass_ && !home->read;
        home->weight++;
        const Num &value = numbers_[instr.args[0]];
        if (value.typed) home->typedWrite = true;
        if (value.kind == Num::Constant) literal(value.value);
        return use(instr.args[0], true) || reject("stored value");
    }
    case BytecodeOp::ChangeVarNumber: {
        Home *home;
        if (!variableHome(home)) return reject("variable without a slot");
        home->read |= !home->settled;
        home->written = true;
        home->weight += 2;
        if (numbers_[instr.args[0]].kind == Num::Constant) literal(numbers_[instr.args[0]].value);
        work_++;
        return use(instr.args[0]) || reject("changed value");
    }
    case BytecodeOp::ConvertNumberToValue:
        return use(instr.args[0]) ? copy(false) : reject("converted value");
    case BytecodeOp::ConvertValueToNumber:
        return use(instr.args[0], false, ItemUse::Convert) ? copy(false) : reject("converted value");
    case BytecodeOp::MathOp: {
        if (!use(instr.args[0])) return reject("math operand");
        work_++;
        const Num &from = numbers_[instr.args[0]];
        switch (static_cast<BytecodeMathOp>(instr.b)) {
        case BytecodeMathOp::NanToZero:
            return copy(false);
        case BytecodeMathOp::Floor:
        case BytecodeMathOp::Ceiling:
        case BytecodeMathOp::Abs:
            defineTemp(result, from.maybeNaN);
            return true;
        default:
            defineTemp(result, true);
            return true;
        }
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
        if (roundsNumber(instr)) {
            if (!use(instr.args[0])) return reject("rounded value");
            needsFourth_ = true;
            defineTemp(result, numbers_[instr.args[0]].maybeNaN);
            return true;
        }
        if (instr.op != IR::Op::Arith || instr.args.size() != 2) return reject("number block " + e_.plan_.opcodeName(e_.chunk_.instructions[instr.pc].a));
        if (!use(instr.args[0]) || !use(instr.args[1])) return reject("operand");
        const Num left = numbers_[instr.args[0]], right = numbers_[instr.args[1]];
        double constant;
        if (static_cast<IR::ArithKind>(instr.sub) == IR::ArithKind::Mod) {
            needsFourth_ = true;
            defineTemp(result, true);
            return true;
        }
        if (left.kind == Num::Constant) literal(left.value);
        if (right.kind == Num::Constant) literal(divides(instr, constant) ? constant : right.value);
        defineTemp(result, left.maybeNaN || right.maybeNaN || !e_.valueNonNan(result));
        return true;
    }
    case BytecodeOp::ItemOfList: {
        ListUse &list = lists_[listFor(instr.a)];
        list.baseWeight++;
        list.countWeight++;
        work_++;
        if (!use(instr.args[0])) return reject("list index");
        defineTemp(result, true, true);
        items_[result] = ItemUse::Convert;
        return true;
    }
    case BytecodeOp::ReplaceInList: {
        ListUse &list = lists_[listFor(instr.a)];
        list.baseWeight++;
        list.countWeight++;
        work_++;
        if (numbers_[instr.args[0]].kind == Num::Constant) literal(numbers_[instr.args[0]].value);
        return (use(instr.args[0], true) && use(instr.args[1])) || reject("list item");
    }
    case BytecodeOp::LengthOfList:
        lists_[listFor(instr.a)].countWeight++;
        defineTemp(result, false);
        return true;
    default:
        return reject(std::string("block ") + BytecodeDisassembler::opMnemonic(instr.bc));
    }
}

bool LoopCompiler::planEdges(BlockId id) {
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    const IR::Block &block = blocks[id];
    const IR::Block &head = blocks[blocks_[0]];
    const IR::Instr *step = !block.instrs.empty() && block.instrs.back().op == IR::Op::RepeatStep ? &block.instrs.back() : nullptr;
    const int edges = block.term == IR::Terminator::Br ? 1 : block.term == IR::Terminator::CondBr ? 2
                                                                                                  : 0;
    for (int i = 0; i < edges; i++) {
        const IR::Edge &edge = block.edges[i];
        if (edge.target >= blocks.size() || !blocks[edge.target].reachable) return reject("edge");
        const BytecodeIndex target = blocks[edge.target].startPc;
        const bool inside = target >= head_ && target <= tail_;
        if (inside ? edge.args.size() != head.params.size() : edge.args.size() > head.params.size()) return reject("stack shape");
        for (size_t k = 0; k < edge.args.size(); k++) {
            if (edge.args[k] == block.params[k]) continue;
            if (step != nullptr && inside && k + 1 == block.params.size() && edge.args[k] == step->results[0]) continue;
            return reject("value kept across blocks");
        }
    }
    return true;
}

bool LoopCompiler::planBlock(BlockId id) {
    const IR::Block &block = e_.hir_.function.blocks[id];
    const IR::Block &head = e_.hir_.function.blocks[blocks_[0]];
    block_ = id;
    if (block.params.size() != head.params.size()) return reject("stack shape");
    for (BytecodeIndex pc = block.startPc; pc < block.endPc; pc++)
        if (!e_.plan_.supported[pc]) return reject("unsupported block");

    std::vector<size_t> effects;
    std::vector<std::pair<ValueId, size_t>> defined;
    for (size_t i = 0; i < block.instrs.size(); i++) {
        const IR::Instr &instr = block.instrs[i];
        position_ = i;
        if (instr.op == IR::Op::RepeatStep) {
            if (id != blocks_[0] || i + 1 != block.instrs.size() || head.params.empty() || instr.args[0] != head.params.back()) return reject("repeat inside the loop");
            counted_ = true;
            break;
        }
        if (!planInstruction(instr)) return false;
        for (const ValueId result : instr.results)
            defined.push_back({result, i});
        if ((instr.effects & IR::Writes) != 0) effects.push_back(i);
    }
    position_ = block.instrs.size();
    if (block.term == IR::Terminator::CondBr && !(counted_ && id == blocks_[0]) && !useCondition(block.cond, 0)) return reject("condition");
    if (block.term == IR::Terminator::None) return reject("block end");
    for (const size_t effect : effects)
        for (const auto &[value, at] : defined)
            if (at <= effect && lastUse_[value] > effect) return reject("value kept across a write");
    return planEdges(id);
}

void LoopCompiler::colorTemps(BlockId id, int &colors) {
    std::vector<uint32_t> active;
    std::vector<uint8_t> taken;
    for (uint32_t t = 0; t < temps_.size(); t++) {
        if (temps_[t].block != id) continue;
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

bool LoopCompiler::allocate() {
    int colors = 0;
    for (const BlockId id : blocks_)
        colorTemps(id, colors);
    const int first = needsFourth_ ? 4 : 3;
    int room = highestFloat - first - colors;
    if (room < 0) return reject("needs " + std::to_string(colors) + " temporaries");
    for (Temp &temp : temps_)
        temp.reg = lir::FR(first + temp.color);
    int next = first + colors;

    struct Candidate {
        uint32_t weight;
        lir::Int *reg;
    };
    std::vector<Candidate> floats;
    for (Home &home : homes_)
        floats.push_back({home.weight * 2, &home.reg});
    for (Literal &constant : literals_)
        floats.push_back({constant.weight * 2 - 1, &constant.reg});
    const auto heavier = [](const Candidate &a, const Candidate &b) { return a.weight > b.weight; };
    std::stable_sort(floats.begin(), floats.end(), heavier);
    for (const Candidate &candidate : floats) {
        if (room == 0) break;
        *candidate.reg = lir::FR(next++);
        room--;
    }
    floatRegisters = next;

    std::vector<lir::Int> words = {lir::S3, lir::S1, lir::S4, lir::S5};
    if (lir::savedRegisters >= 8) words.insert(words.end(), {lir::S6, lir::S7});
    for (int i = 3; i < scratchWords; i++)
        words.push_back(lir::R0 + i);
    size_t used = 0;
    if (counted_) counter_ = words[used++];
    std::vector<Candidate> lists;
    if (lists_.size() > Context::maxLoopLists) return reject("too many lists");
    for (size_t i = 0; i < lists_.size(); i++) {
        ListUse &list = lists_[i];
        list.base = list.count = lir::MEM1(lir::S0);
        list.baseOffset = static_cast<lir::Word>(offsetof(Context, loopLists)) + static_cast<lir::Word>(2 * i * sizeof(intptr_t));
        list.countOffset = list.baseOffset + static_cast<lir::Word>(sizeof(intptr_t));
        lists.push_back({list.baseWeight, &list.base});
        lists.push_back({list.countWeight, &list.count});
    }
    std::stable_sort(lists.begin(), lists.end(), heavier);
    for (const Candidate &candidate : lists) {
        if (used == words.size()) break;
        *candidate.reg = words[used++];
    }
    for (ListUse &list : lists_) {
        if (lir::isRegister(list.base)) list.baseOffset = 0;
        if (lir::isRegister(list.count)) list.countOffset = 0;
    }
    scratchRegisters = 5;
    savedRegisters = 6;
    for (size_t i = 0; i < used; i++) {
        if (words[i] >= lir::S6) savedRegisters = 8;
        if (words[i] < lir::S0) {
            scratchRegisters = std::max(scratchRegisters, words[i] - lir::R0 + 1);
            liveWords_.push_back(words[i]);
        }
    }
    for (const Home &home : homes_)
        if (home.reg != 0) liveFloats_.push_back(home.reg);
    for (const Literal &constant : literals_)
        if (constant.reg != 0) liveFloats_.push_back(constant.reg);
    return true;
}

bool LoopCompiler::plan() {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    if (!layout.ok || layout.flags != layout.tag + 1) return reject("value layout");
    if (tail_ - head_ + 1 > maxLoopInstructions) return reject("too large");
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    BlockId id = e_.blockStartingAt(head_);
    if (id == IR::noBlock) return reject("no block at the head");
    for (; id < blocks.size() && blocks[id].startPc <= tail_; id++)
        if (blocks[id].reachable) blocks_.push_back(id);
    if (blocks_.empty() || blocks_[0] != e_.blockStartingAt(head_)) return reject("unreachable");
    if (blocks[blocks_.back()].endPc != tail_ + 1) return reject("no block at the tail");
    uint32_t valuesAtHead = 0;
    for (const ValueId param : blocks[blocks_[0]].params) {
        const IR::Type type = e_.hir_.function.values[param].type;
        if (type != IR::Type::Val) return reject("open stack at the head");
        valuesAtHead++;
    }
    BlockId always = blocks_[0];
    for (const BlockId block : blocks_) {
        everyPass_ = block == always;
        if (!planBlock(block)) return false;
        if (!everyPass_) continue;
        always = IR::noBlock;
        int inside = 0;
        for (int i = 0; i < (blocks[block].term == IR::Terminator::CondBr ? 2 : blocks[block].term == IR::Terminator::Br ? 1
                                                                                                                         : 0);
             i++) {
            const BlockId target = blocks[block].edges[i].target;
            if (blocks[target].startPc < head_ || blocks[target].startPc > tail_) continue;
            inside++;
            always = target;
        }
        if (inside != 1) always = IR::noBlock;
    }
    if (counted_) counterSlot_ = e_.valueSlot(valuesAtHead - 1);
    for (const Home &home : homes_)
        if (home.exact && home.typedWrite) return reject("text number kept in a variable");
    if (lists_.empty() && forcedExitEvery() == 0) return reject("no list blocks");
    if (work_ == 0) return reject("nothing to gain");
    return allocate();
}

} // namespace BytecodeJitInternal

#endif
