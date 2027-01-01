#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "jit_emitter.hpp"
#include "jit_loop.hpp"
#include "jit_runtime.hpp"
#include <algorithm>
#include <string>

namespace BytecodeJitInternal {

namespace IR = BytecodeJitIR;

namespace {

constexpr size_t maxNestedCalls = 3;
constexpr size_t maxCopiedInstructions = 600;

} // namespace

std::vector<LoopCompiler::ValueId> &LoopCompiler::Stacks::of(IR::Type type) {
    switch (type) {
    case IR::Type::F64:
        return numbers;
    case IR::Type::Bool:
        return booleans;
    case IR::Type::Str:
        return strings;
    case IR::Type::Color:
        return colors;
    default:
        return values;
    }
}

std::vector<LoopCompiler::ValueId> LoopCompiler::Stacks::flat() const {
    std::vector<ValueId> all;
    for (const std::vector<ValueId> *part : {&numbers, &booleans, &strings, &colors, &values})
        all.insert(all.end(), part->begin(), part->end());
    return all;
}

const IR::Block &LoopCompiler::body(BlockId id) const {
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    return id < blocks.size() ? blocks[id] : clones_[id - blocks.size()];
}

LoopCompiler::ValueId LoopCompiler::origin(ValueId id) const {
    const size_t own = e_.hir_.function.values.size();
    return id < own ? id : cloneValues_[id - own];
}

const IR::ValueInfo &LoopCompiler::info(ValueId id) const { return e_.hir_.function.values[origin(id)]; }

int32_t LoopCompiler::siteOf(BlockId id) const {
    const size_t own = e_.hir_.function.blocks.size();
    return id < own ? -1 : cloneSite_[id - own];
}

BytecodeIndex LoopCompiler::rootPc(BlockId id) const {
    while (siteOf(id) >= 0)
        id = sites_[siteOf(id)].from;
    return body(id).startPc;
}

std::vector<LoopCompiler::BlockId> LoopCompiler::successors(BlockId id) const {
    if (const auto call = callAt_.find(id); call != callAt_.end()) return {sites_[call->second].entry};
    if (const auto back = returnAt_.find(id); back != returnAt_.end()) return {sites_[back->second].next};
    const IR::Block &block = body(id);
    std::vector<BlockId> next;
    const int edges = block.term == IR::Terminator::Br ? 1 : block.term == IR::Terminator::CondBr ? 2
                                                                                                  : 0;
    for (int i = 0; i < edges; i++)
        next.push_back(block.edges[i].target);
    return next;
}

bool LoopCompiler::gather() {
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    BlockId id = e_.blockStartingAt(head_);
    if (id == IR::noBlock) return reject("no block at the head");
    const BlockId first = id;
    std::vector<BlockId> all;
    std::unordered_set<BlockId> kept;
    for (; id < blocks.size() && blocks[id].startPc <= tail_; id++) {
        if (!blocks[id].reachable) continue;
        all.push_back(id);
        if (blocks[id].term == IR::Terminator::Br || blocks[id].term == IR::Terminator::CondBr) kept.insert(id);
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (const BlockId block : all) {
            if (kept.count(block) == 0 || blocks[block].instrs.empty() || !isCall(blocks[block].instrs.back().bc) || kept.count(blocks[block].edges[0].target) != 0) continue;
            kept.erase(block);
            changed = true;
        }
    }
    for (const BlockId block : all)
        if (kept.count(block) != 0) blocks_.push_back(block);
    if (blocks_.empty() || blocks_[0] != first) return reject("unreachable");
    if (blocks[blocks_.back()].endPc != tail_ + 1) return reject("no block at the tail");
    return true;
}

bool LoopCompiler::canInline(BlockId id, const IR::Instr &call) const {
    if (call.a >= e_.inlineInfo_.size() || !e_.inlineInfo_[call.a].simple || outlined_.count(call.pc) != 0) return false;
    size_t depth = 1;
    for (int32_t site = siteOf(id); site >= 0; site = sites_[site].caller)
        depth++;
    if (depth > maxNestedCalls) return false;
    size_t copied = 0;
    for (const IR::Block &block : clones_)
        copied += block.instrs.size();
    if (copied + e_.inlineInfo_[call.a].expanded > maxCopiedInstructions) return false;
    const InlineInfo &callee = e_.inlineInfo_[call.a];
    if (call.b != e_.chunk_.procedures[call.a].argCount || call.b > Runtime::maxTypedArguments) return false;
    if (call.bc != BytecodeOp::CallProcedureValue) return true;
    return callee.returnsNumber && !callee.hasHalt && !call.results.empty() && info(body(body(id).edges[0].target).params.back()).kind == BytecodeValueType::Number;
}

void LoopCompiler::copyCallee(BlockId id, const IR::Instr &call, BlockId next, size_t order) {
    const std::vector<IR::Block> &blocks = e_.hir_.function.blocks;
    const int32_t index = static_cast<int32_t>(sites_.size());
    Site site;
    site.caller = siteOf(id);
    site.procedure = call.a;
    site.argCount = call.b;
    site.callPc = call.pc;
    site.wantsValue = call.bc == BytecodeOp::CallProcedureValue;
    site.from = id;
    site.next = next;
    std::vector<BlockId> copies;
    for (const BlockId from : e_.inlineInfo_[call.a].blocks) {
        const BlockId copy = static_cast<BlockId>(blocks.size() + clones_.size());
        site.blocks[from] = copy;
        copies.push_back(copy);
        clones_.push_back(blocks[from]);
        cloneSite_.push_back(index);
    }
    site.entry = copies.front();
    std::unordered_map<ValueId, ValueId> renamed;
    const auto rename = [&](ValueId &value) {
        if (value == IR::noValue) return;
        const auto [at, fresh] = renamed.try_emplace(value, static_cast<ValueId>(e_.hir_.function.values.size() + cloneValues_.size()));
        if (fresh) cloneValues_.push_back(value);
        value = at->second;
    };
    for (const BlockId copy : copies) {
        IR::Block &block = clones_[copy - blocks.size()];
        for (ValueId &value : block.params)
            rename(value);
        for (IR::Instr &instr : block.instrs) {
            for (ValueId &value : instr.args)
                rename(value);
            for (ValueId &value : instr.results)
                rename(value);
        }
        rename(block.cond);
        for (IR::Edge &edge : block.edges) {
            for (ValueId &value : edge.args)
                rename(value);
            if (const auto target = site.blocks.find(edge.target); target != site.blocks.end()) edge.target = target->second;
        }
        if (block.term == IR::Terminator::Ret || block.term == IR::Terminator::Halt) {
            returnAt_[copy] = index;
            if (block.term == IR::Terminator::Ret) site.returned.push_back(block.cond);
        }
    }
    site.arguments = call.args;
    callAt_[id] = index;
    sites_.push_back(std::move(site));
    blocks_.insert(blocks_.begin() + static_cast<std::ptrdiff_t>(order) + 1, copies.begin(), copies.end());
}

bool LoopCompiler::expandCalls() {
    for (size_t order = 0; order < blocks_.size(); order++) {
        const BlockId id = blocks_[order];
        const IR::Block &block = body(id);
        if (block.instrs.empty() || !isCall(block.instrs.back().bc)) continue;
        const BlockId next = block.edges[0].target;
        if (canInline(id, block.instrs.back())) {
            copyCallee(id, block.instrs.back(), next, order);
            continue;
        }
        if (siteOf(id) >= 0) return refuse(siteOf(id));
        resumed_.insert(next);
    }
    for (size_t order = 0; order < blocks_.size(); order++)
        orderOf_[blocks_[order]] = order;
    return true;
}

bool LoopCompiler::refuse(int32_t site) {
    while (sites_[site].caller >= 0)
        site = sites_[site].caller;
    outlined_.insert(sites_[site].callPc);
    retry_ = true;
    return reject("custom block can't be copied in");
}

int64_t LoopCompiler::variableOf(const IR::Instr &instr) const {
    const int64_t variable = e_.plan_.promotedVariable(e_.chunk_.instructions[instr.pc]);
    if (variable < 0 || static_cast<size_t>(variable) >= e_.promotedIndex_.size() || e_.promotedIndex_[variable] < 0) return -1;
    return e_.promotedIndex_[variable];
}

bool LoopCompiler::writesVariable(BytecodeOp op) {
    switch (op) {
    case BytecodeOp::StoreVarNumber:
    case BytecodeOp::StoreVarString:
    case BytecodeOp::StoreVarBoolean:
    case BytecodeOp::StoreVarColor:
    case BytecodeOp::StoreVarValue:
    case BytecodeOp::AppendVarString:
    case BytecodeOp::ChangeVarNumber:
    case BytecodeOp::ForEachCheck:
        return true;
    default:
        return false;
    }
}

bool LoopCompiler::touchesLists(const IR::Instr &instr) const {
    switch (instr.bc) {
    case BytecodeOp::CallNative:
    case BytecodeOp::CallNativeNumber:
    case BytecodeOp::CallNativeString:
    case BytecodeOp::CallNativeBoolean:
    case BytecodeOp::CallNativeColor:
    case BytecodeOp::CallNativeValue: {
        const std::string &name = e_.plan_.opcodeName(instr.a);
        for (const char *family : {"pen_", "motion_", "looks_", "sound_", "sensing_", "operator_", "music_"})
            if (name.rfind(family, 0) == 0) return false;
        return true;
    }
    default:
        return isCall(instr.bc);
    }
}

bool LoopCompiler::isLoose(const IR::Instr &instr) const {
    const int64_t variable = variableOf(instr);
    return variable >= 0 && loose_.count(static_cast<uint32_t>(variable)) != 0;
}

bool LoopCompiler::isNormal(ValueId id) const {
    if (const auto producer = producer_.find(id); producer != producer_.end()) {
        const std::vector<uint8_t> &normal = normal_.at(producer->second.first);
        return normal[producer->second.second] != 0;
    }
    return false;
}

bool LoopCompiler::comparesOnly(ValueId id) const {
    const auto consumer = consumer_.find(id);
    if (consumer == consumer_.end()) return false;
    const BytecodeOp op = body(consumer->second.first).instrs[consumer->second.second].bc;
    return op == BytecodeOp::ValueEquals || op == BytecodeOp::ValueLess || op == BytecodeOp::ValueGreater;
}

bool LoopCompiler::compiles(const IR::Instr &instr, int32_t site) const {
    switch (instr.bc) {
    case BytecodeOp::Nop:
    case BytecodeOp::PopNumber:
    case BytecodeOp::PopBoolean:
    case BytecodeOp::PopValue:
    case BytecodeOp::Yield:
    case BytecodeOp::PushConstBoolean:
    case BytecodeOp::ConvertNumberToValue:
    case BytecodeOp::ConvertValueToNumber:
    case BytecodeOp::MathOp:
    case BytecodeOp::NumEquals:
    case BytecodeOp::NumLess:
    case BytecodeOp::NumGreater:
    case BytecodeOp::ValueEquals:
    case BytecodeOp::ValueLess:
    case BytecodeOp::ValueGreater:
    case BytecodeOp::JumpIfNumCompareFalse:
    case BytecodeOp::JumpIfNumCompareTrue:
    case BytecodeOp::ItemOfList:
    case BytecodeOp::ReplaceInList:
    case BytecodeOp::AddToList:
    case BytecodeOp::LengthOfList:
    case BytecodeOp::RepeatCheck:
        return true;
    case BytecodeOp::PushConstNumber:
        return e_.chunk_.numberConstants[instr.a] == e_.chunk_.numberConstants[instr.a];
    case BytecodeOp::PushConstValue:
        if (e_.code_.constantIsNumber[instr.a]) return e_.constantNumber(instr.a) == e_.constantNumber(instr.a);
        return e_.code_.constantCompareNumber[instr.a] && comparesOnly(instr.results[0]);
    case BytecodeOp::PushVarNumber:
    case BytecodeOp::StoreVarNumber:
    case BytecodeOp::StoreVarValue:
    case BytecodeOp::ChangeVarNumber:
        return variableOf(instr) >= 0;
    case BytecodeOp::PushVarValue:
    case BytecodeOp::ConvertBooleanToValue: {
        if (instr.bc == BytecodeOp::PushVarValue) {
            if (variableOf(instr) < 0) return false;
            if (!isLoose(instr)) return true;
        }
        const auto consumer = consumer_.find(instr.results[0]);
        return consumer != consumer_.end() && body(consumer->second.first).instrs[consumer->second.second].bc == BytecodeOp::ConvertValueToNumber;
    }
    case BytecodeOp::PushArg:
        return site < 0 ? instr.a < Runtime::maxTypedArguments && instr.a < baseParams_ : instr.a < sites_[site].argCount && !isNormal(sites_[site].arguments[instr.a]);
    case BytecodeOp::CallNativeBoolean:
        return instr.op == IR::Op::Arith;
    case BytecodeOp::CallNativeNumber:
        return roundsNumber(instr) || (instr.op == IR::Op::Arith && instr.args.size() == 2);
    default:
        return false;
    }
}

bool LoopCompiler::chooseNormal() {
    for (const BlockId id : blocks_) {
        const IR::Block &block = body(id);
        for (BytecodeIndex pc = block.startPc; pc < block.endPc; pc++)
            if (!e_.plan_.supported[pc] || e_.plan_.islandAt(pc)) return reject("unsupported block");
        for (size_t i = 0; i < block.instrs.size(); i++) {
            if (block.instrs[i].pc != block.startPc + i) return reject("instruction order");
            if (block.instrs[i].op == IR::Op::ForEachStep) return reject("for each");
            for (const ValueId value : block.instrs[i].results)
                producer_[value] = {id, i};
            for (const ValueId value : block.instrs[i].args)
                consumer_[value] = {id, i};
        }
        normal_[id].assign(block.instrs.size(), 0);
    }
    for (bool changed = true; changed;) {
        changed = false;
        const auto mark = [&](std::vector<uint8_t> &normal, size_t i) {
            if (normal[i]) return;
            normal[i] = 1;
            changed = true;
        };
        for (const BlockId id : blocks_) {
            const IR::Block &block = body(id);
            std::vector<uint8_t> &normal = normal_[id];
            const auto call = callAt_.find(id);
            for (size_t i = block.instrs.size(); i-- > 0;) {
                const IR::Instr &instr = block.instrs[i];
                if (call != callAt_.end() && i + 1 == block.instrs.size()) continue;
                if (!compiles(instr, siteOf(id))) mark(normal, i);
                for (const ValueId value : instr.args) {
                    const auto producer = producer_.find(value);
                    const IR::Type type = info(value).type;
                    if (producer == producer_.end()) {
                        const bool plain = type != IR::Type::Val || info(value).kind == BytecodeValueType::Number;
                        if (!plain && instr.bc != BytecodeOp::PopValue) mark(normal, i);
                        continue;
                    }
                    const size_t from = producer->second.second;
                    if (normal[i]) {
                        if (type != IR::Type::F64 || block.instrs[from].bc == BytecodeOp::PushConstNumber) mark(normal, from);
                    } else if (normal[from] && type != IR::Type::F64 && type != IR::Type::Bool && instr.bc != BytecodeOp::PopValue) mark(normal, i);
                }
                if (normal[i] && writesVariable(instr.bc) && variableOf(instr) >= 0 && loose_.insert(static_cast<uint32_t>(variableOf(instr))).second) changed = true;
            }
        }
    }
    bool copied = true;
    for (Site &site : sites_) {
        const int32_t index = static_cast<int32_t>(&site - sites_.data());
        bool ok = true;
        for (const ValueId value : site.arguments) {
            const auto producer = producer_.find(value);
            if (producer == producer_.end()) {
                ok = false;
                break;
            }
            const IR::Instr &instr = body(producer->second.first).instrs[producer->second.second];
            const bool passed = instr.bc == BytecodeOp::PushConstValue || (instr.bc == BytecodeOp::PushArg && siteOf(producer->second.first) >= 0);
            if (instr.bc == BytecodeOp::ConvertBooleanToValue || (isNormal(value) && !passed)) ok = false;
        }
        for (const ValueId value : site.returned)
            if (producer_.count(value) == 0 || isNormal(value)) ok = false;
        if (!ok) {
            refuse(index);
            copied = false;
            continue;
        }
        for (const auto &[from, copy] : site.blocks) {
            for (const IR::Instr &instr : body(copy).instrs) {
                if (!writesVariable(instr.bc) || variableOf(instr) < 0) continue;
                const uint32_t slot = e_.variableSlot(static_cast<uint32_t>(variableOf(instr)));
                for (int32_t at = index; at >= 0; at = sites_[at].caller)
                    sites_[at].writes.insert(slot);
            }
        }
    }
    return copied;
}

void LoopCompiler::apply(const IR::Instr &instr) {
    if (instr.bc == BytecodeOp::SetForEachBound) return;
    for (const ValueId value : instr.args) {
        std::vector<ValueId> &stack = stack_.of(info(value).type);
        if (!stack.empty()) stack.pop_back();
    }
    for (const ValueId value : instr.results)
        stack_.of(info(value).type).push_back(value);
}

LoopCompiler::Entry LoopCompiler::entryFor(ValueId id) const {
    Entry entry;
    entry.id = id;
    entry.type = info(id).type;
    if (entry.type == IR::Type::Bool) {
        const auto found = conditions_.find(id);
        if (found == conditions_.end() || found->second.kind == Condition::Slot) return entry;
        entry.how = Entry::Test;
        entry.test = found->second;
        return entry;
    }
    if (const auto found = numbers_.find(id); found != numbers_.end()) {
        entry.num = found->second;
        if (stored_.count(id) == 0) entry.how = Entry::Store;
    }
    return entry;
}

LoopCompiler::Shape LoopCompiler::shapeNow() const {
    Shape shape = below_;
    const size_t arguments = shape.site >= 0 ? sites_[shape.site].argCount : 0;
    for (const std::vector<ValueId> *part : {&stack_.numbers, &stack_.booleans, &stack_.strings, &stack_.colors})
        for (const ValueId id : *part)
            shape.entries.push_back(entryFor(id));
    for (size_t i = arguments; i < stack_.values.size(); i++)
        shape.entries.push_back(entryFor(stack_.values[i]));
    return shape;
}

void LoopCompiler::hold(const Num &number, uint32_t weight) {
    const uint32_t before = weight_;
    weight_ = weight;
    useNumber(number, true, ItemUse::Number, Role::Final);
    weight_ = before;
}

void LoopCompiler::holdShape(const Shape &shape) {
    for (const Entry &entry : shape.entries)
        if (entry.how == Entry::Store) hold(entry.num, 0);
}

bool LoopCompiler::restartAt(BytecodeIndex pc) {
    if (restarted_ != nullptr) holdShape(*restarted_);
    Shape shape = shapeNow();
    for (const Entry &entry : shape.entries) {
        if (entry.how == Entry::Test) return reject("condition kept across a write");
        if (entry.how == Entry::Store && entry.num.maybeNaN) return reject("unchecked value kept across a write");
    }
    restarted_ = &(restarts_[{block_, pc}] = std::move(shape));
    return true;
}

uint32_t LoopCompiler::loadResult(ValueId id, const Shape &shape) {
    uint32_t numbers = 0, booleans = 0, values = 0;
    for (const Entry &entry : shape.entries) {
        const bool here = entry.id == id;
        if (entry.type == IR::Type::F64) {
            if (here) return e_.numberSlot(numbers);
            numbers++;
        } else if (entry.type == IR::Type::Bool) {
            if (here) return e_.booleanSlot(booleans);
            booleans++;
        } else if (entry.type == IR::Type::Val) {
            if (here) return e_.valueSlot(values);
            values++;
        }
    }
    return 0;
}

bool LoopCompiler::startBlock(BlockId id) {
    const IR::Block &block = body(id);
    const int32_t site = siteOf(id);
    const size_t own = site >= 0 ? sites_[site].argCount : baseParams_ + levels_[level_].scope;
    stack_ = Stacks();
    stored_.clear();
    restarted_ = nullptr;
    below_ = site >= 0 ? sites_[site].shape : Shape();
    below_.site = site;
    size_t values = 0;
    std::vector<ValueId> extra;
    for (const ValueId param : block.params) {
        const IR::Type type = info(param).type;
        stack_.of(type).push_back(param);
        if (type != IR::Type::Val || values++ >= own) extra.push_back(param);
        else if (site >= 0 && sites_[site].numbers[values - 1].kind != Num::None) numbers_[param] = sites_[site].numbers[values - 1];
    }
    if (values < own) return reject("stack shape");
    const auto from = std::find_if(sites_.begin(), sites_.end(), [&](const Site &from) { return from.next == id; });
    if (extra.empty()) return restartAt(block.startPc);
    if (from != sites_.end()) {
        if (extra.size() != from->kept.size() + (from->wantsValue ? 1 : 0)) return reject("stack shape");
        for (size_t i = 0; i < extra.size(); i++) {
            if (i == from->kept.size()) {
                numbers_[extra[i]] = from->result;
                continue;
            }
            const ValueId kept = from->kept[i];
            const auto entry = std::find_if(from->shape.entries.begin(), from->shape.entries.end(), [&](const Entry &entry) { return entry.id == kept; });
            if (entry == from->shape.entries.end() || entry->type != info(extra[i]).type) return reject("stack shape");
            if (entry->num.kind != Num::None) numbers_[extra[i]] = entry->num;
            else alias_[extra[i]] = kept;
            if (entry->type == IR::Type::Bool) {
                Condition slot;
                slot.kind = Condition::Slot;
                slot.slot = loadResult(kept, from->shape);
                conditions_[extra[i]] = slot;
            }
            if (entry->how == Entry::Place) stored_.insert(extra[i]);
        }
        return restartAt(block.startPc);
    }
    if (resumed_.count(id) == 0) return reject("value kept across blocks");
    const Shape shape = shapeNow();
    for (const ValueId value : extra) {
        const IR::Type type = info(value).type;
        const uint32_t slot = loadResult(value, shape);
        if (type == IR::Type::Bool) {
            Condition condition;
            condition.kind = Condition::Slot;
            condition.slot = slot;
            conditions_[value] = condition;
        } else if (type == IR::Type::F64 || (type == IR::Type::Val && info(value).kind == BytecodeValueType::Number)) {
            defineTemp(value, true);
            loads_[id].push_back({value, slot});
            stored_.insert(value);
        } else if (type != IR::Type::Val) return reject("text kept across a custom block");
    }
    return restartAt(block.startPc);
}

bool LoopCompiler::planStretch(BlockId id, size_t first, size_t last) {
    const IR::Block &block = body(id);
    Stretch &stretch = stretches_[{id, first}] = Stretch();
    stretch.first = first;
    stretch.last = last;
    stretch.before = shapeNow();
    const bool always = levels_[level_].always[orderOf_.at(id)];
    stretch.weight = always ? weight_ : std::max<uint32_t>(1u, weight_ / 2);
    interrupted_ += stretch.weight;
    for (const Entry &entry : stretch.before.entries) {
        if (entry.how == Entry::Store) hold(entry.num, weight_);
        if (entry.how == Entry::Test && !useCondition(entry.test, 0)) return reject("condition");
    }
    for (Entry &entry : below_.entries)
        entry.how = Entry::Place;
    for (const ValueId value : stack_.flat()) {
        stored_.insert(value);
        if (info(value).type != IR::Type::Bool) continue;
        Condition slot;
        slot.kind = Condition::Slot;
        slot.slot = loadResult(value, stretch.before);
        conditions_[value] = slot;
    }
    std::unordered_set<ValueId> made;
    for (size_t i = first; i <= last; i++) {
        const IR::Instr &instr = block.instrs[i];
        apply(instr);
        for (const ValueId value : instr.results) {
            made.insert(value);
            stored_.insert(value);
        }
        if (isCall(instr.bc)) stretch.call = true;
        if (touchesLists(instr)) stretch.anyList = true;
        if (instr.op == IR::Op::List && (instr.effects & IR::Writes) != 0) stretch.lists.insert(instr.a);
    }
    if (stretch.call) {
        known_.clear();
        return true;
    }
    if (stretch.anyList) known_.erase(std::remove_if(known_.begin(), known_.end(), [](const Known &known) { return known.op == BytecodeOp::ItemOfList || known.op == BytecodeOp::LengthOfList; }), known_.end());
    for (const uint32_t list : stretch.lists) {
        forgetList(list);
        forgetLength(list);
    }
    position_ += last - first;
    for (const ValueId value : stack_.booleans) {
        if (made.count(value) == 0) continue;
        Condition slot;
        slot.kind = Condition::Slot;
        conditions_[value] = slot;
    }
    const Shape after = shapeNow();
    for (const ValueId value : stack_.booleans)
        if (made.count(value) != 0) conditions_[value].slot = loadResult(value, after);
    for (const ValueId value : stack_.numbers) {
        if (made.count(value) == 0) continue;
        defineTemp(value, true);
        stretch.loads.push_back({value, loadResult(value, after)});
    }
    stretch.strings = stack_.strings;
    stretch.values = stack_.values;
    return restartAt(block.instrs[last].pc + 1);
}

bool LoopCompiler::planCall(BlockId id, const IR::Instr &instr) {
    if (!stack_.strings.empty() || !stack_.colors.empty()) return refuse(callAt_.at(id));
    Site &site = sites_[callAt_.at(id)];
    site.shape = shapeNow();
    copies_[id].clear();
    tests_[id].clear();
    ordered_[id].clear();
    for (Entry &entry : site.shape.entries) {
        if (entry.how == Entry::Test) {
            if (!useCondition(entry.test, 0)) return reject("condition");
            tests_[id].push_back({loadResult(entry.id, site.shape), entry.test});
            entry.how = Entry::Place;
            continue;
        }
        if (entry.num.kind == Num::None) continue;
        if (entry.how == Entry::Store || entry.type == IR::Type::Val) hold(entry.num, 0);
        if (entry.num.maybeNaN) ordered_[id].push_back(entry.num);
        entry.num.maybeNaN = false;
        if (entry.num.kind != Num::Home || site.writes.count(homes_[entry.num.index].slot) == 0) continue;
        useNumber(entry.num, true, ItemUse::Number, Role::Final);
        const Num from = entry.num;
        defineTemp(entry.id, from.maybeNaN);
        entry.num = numbers_[entry.id];
        copies_[id].push_back({from, entry.num});
    }
    site.numbers.clear();
    for (const ValueId value : instr.args) {
        const auto entry = std::find_if(site.shape.entries.begin(), site.shape.entries.end(), [&](const Entry &entry) { return entry.id == value; });
        if (entry == site.shape.entries.end()) return reject("stack shape");
        site.numbers.push_back(entry->num);
    }
    apply(instr);
    if (site.wantsValue) stack_.values.pop_back();
    const size_t own = site.caller >= 0 ? sites_[site.caller].argCount : baseParams_ + levels_[level_].scope;
    std::vector<ValueId> &values = stack_.values;
    values.erase(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(std::min(own, values.size())));
    site.kept = stack_.flat();
    site.result = Num();
    return true;
}

bool LoopCompiler::planReturn(BlockId id) {
    Site &site = sites_[returnAt_.at(id)];
    const IR::Block &block = body(id);
    copies_[id].clear();
    ordered_[id].clear();
    if (!site.wantsValue) return true;
    const auto found = numbers_.find(block.cond);
    if (found == numbers_.end()) return reject("returned value");
    const Num value = found->second;
    useNumber(value, true, ItemUse::Number, Role::Final);
    if (value.maybeNaN) ordered_[id].push_back(value);
    if (site.returned.size() == 1) {
        site.result = value;
        site.result.maybeNaN = false;
        return true;
    }
    if (site.result.kind == Num::None) {
        defineTemp(block.cond, false);
        site.result = numbers_[block.cond];
        numbers_[block.cond] = value;
    }
    Temp &joined = temps_[site.result.index];
    joined.last = std::max(joined.last, position_);
    copies_[id].push_back({value, site.result});
    return true;
}

ValueEntry LoopCompiler::kindOf(const Entry &entry) const {
    ValueEntry out;
    if (entry.num.kind != Num::None) {
        const bool typed = entry.num.kind == Num::Constant && entry.num.typed;
        out.kind = typed ? ValueEntry::Constant : ValueEntry::Number;
        out.constant = typed ? entry.num.reference : 0;
        return out;
    }
    ValueId id = entry.id;
    for (auto next = alias_.find(id); next != alias_.end(); next = alias_.find(id))
        id = next->second;
    if (const auto placed = placedValues_.find(id); placed != placedValues_.end()) return placed->second;
    const BytecodeValueType kind = info(id).kind;
    if (kind == BytecodeValueType::Number) out.kind = ValueEntry::Number;
    else if (kind == BytecodeValueType::NumericString || kind == BytecodeValueType::NumberLike) out.kind = ValueEntry::Like;
    else if (kind == BytecodeValueType::Boolean) out.kind = ValueEntry::Boolean;
    return out;
}

AbsState LoopCompiler::stateOf(const Shape &shape) const {
    AbsState state;
    size_t root = 0;
    const size_t counters = baseParams_ + levels_[levelOf_[orderOf_.at(block_)]].scope;
    for (const Entry &entry : shape.entries) {
        if (entry.type == IR::Type::F64) state.numbers++;
        else if (entry.type == IR::Type::Bool) state.booleans++;
        else if (entry.type == IR::Type::Str) {
            ValueId id = entry.id;
            for (auto next = alias_.find(id); next != alias_.end(); next = alias_.find(id))
                id = next->second;
            const auto placed = placedStrings_.find(id);
            state.strings.push_back(placed != placedStrings_.end() ? placed->second : StrEntry{});
        } else if (entry.type == IR::Type::Val) {
            const ValueEntry kind = kindOf(entry);
            AbsValue value;
            value.kind = root >= baseParams_ && root < counters ? ValueEntry::Number : kind.kind;
            value.constant = kind.constant;
            state.values.push_back(value);
            root++;
        }
    }
    std::vector<int32_t> chain;
    for (int32_t site = shape.site; site >= 0; site = sites_[site].caller)
        chain.push_back(site);
    for (size_t i = chain.size(); i-- > 0;) {
        const Site &site = sites_[chain[i]];
        InlineFrame frame;
        frame.procedure = site.procedure;
        frame.callPc = site.callPc;
        frame.argCount = site.argCount;
        frame.valueStart = static_cast<uint32_t>(std::count_if(site.shape.entries.begin(), site.shape.entries.end(), [](const Entry &entry) { return entry.type == IR::Type::Val; }));
        frame.wantsValue = site.wantsValue;
        state.frames.push_back(frame);
    }
    return state;
}

void LoopCompiler::emitCondition(const Condition &condition, std::vector<lir::Jump *> &yes) {
    const bool atEnd = atEnd_;
    atEnd_ = true;
    emitBranch(condition, true, yes);
    atEnd_ = atEnd;
}

void LoopCompiler::emitTest(const Condition &test, uint32_t slot) {
    lir::Builder *c = e_.c_;
    std::vector<lir::Jump *> yes;
    emitCondition(test, yes);
    e_.storeImmW(slot, 0);
    lir::Jump *done = lir::emitJump(c, lir::JUMP);
    lir::Label *here = lir::emitLabel(c);
    for (lir::Jump *jump : yes)
        lir::setLabel(jump, here);
    e_.storeImmW(slot, 1);
    lir::setLabel(done, lir::emitLabel(c));
}

void LoopCompiler::emitStores(const Shape &shape, bool leaving) {
    lir::Builder *c = e_.c_;
    uint32_t numbers = 0, booleans = 0, values = 0;
    for (const Entry &entry : shape.entries) {
        const uint32_t slot = entry.type == IR::Type::F64 ? e_.numberSlot(numbers++) : entry.type == IR::Type::Bool ? e_.booleanSlot(booleans++)
                                                                                   : entry.type == IR::Type::Val    ? e_.valueSlot(values++)
                                                                                                                    : 0;
        if (entry.how == Entry::Test && !leaving) emitTest(entry.test, slot);
        if (entry.how != Entry::Store) continue;
        if (!leaving) requireOrdered(entry.num);
        const lir::Int from = inRegister(entry.num, lir::FR0);
        lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), Emitter::slotOffset(slot), from, 0);
    }
    e_.maxNumbers_ = std::max(e_.maxNumbers_, numbers);
    e_.maxBooleans_ = std::max(e_.maxBooleans_, booleans);
    e_.maxValues_ = std::max(e_.maxValues_, values);
}

void LoopCompiler::emitLoads(const std::vector<std::pair<ValueId, uint32_t>> &loads) {
    for (const auto &[value, slot] : loads) {
        const Temp &temp = temps_[number(value).index];
        if (temp.needed) lir::emitFOp1(e_.c_, lir::MOV_F64, temp.reg, 0, lir::MEM1(lir::S0), Emitter::slotOffset(slot));
    }
}

void LoopCompiler::emitStretch(const Stretch &stretch, const IR::Block &block) {
    lir::Builder *c = e_.c_;
    const int32_t level = levelOf_[orderOf_.at(block_)];
    emitStores(stretch.before, false);
    std::vector<lir::Int> floats;
    const size_t end = position_ + stretch.last - stretch.first;
    for (const Temp &temp : temps_)
        if (temp.needed && temp.def < position_ && temp.last > end) floats.push_back(temp.reg);
    const auto floatHome = [](lir::Int reg) { return static_cast<lir::Word>(offsetof(Context, loopFloats)) + static_cast<lir::Word>(reg - lir::FR0) * 8; };
    const auto wordHome = [](lir::Int reg) { return static_cast<lir::Word>(offsetof(Context, loopWords)) + static_cast<lir::Word>(reg - lir::R0) * static_cast<lir::Word>(sizeof(intptr_t)); };
    emitFlush(level, true);
    if (!stretch.call) {
        for (const lir::Int reg : floats)
            lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::S0), floatHome(reg), reg, 0);
        for (const lir::Int reg : liveWords_)
            lir::emitOp1(c, lir::MOV, lir::MEM1(lir::S0), wordHome(reg), reg, 0);
    }

    e_.state_ = stateOf(stretch.before);
    if (const int32_t index = stretch.before.site; index >= 0) {
        Site &site = sites_[index];
        InlineInstance &instance = e_.inlineInstances_.emplace_back();
        const uint32_t depth = e_.state_.frames.back().valueStart;
        instance.argCount = site.argCount;
        instance.argBase = depth - site.argCount;
        instance.wantsValue = site.wantsValue;
        for (uint32_t i = instance.argBase; i < depth; i++)
            instance.arguments.push_back(e_.state_.values[i]);
        e_.inline_ = &instance;
    }
    const BytecodeIndex first = block.instrs[stretch.first].pc, last = block.instrs[stretch.last].pc;
    const std::vector<bool> fused(e_.fused_.begin() + first, e_.fused_.begin() + last + 1);
    std::fill(e_.fused_.begin() + first, e_.fused_.begin() + last + 1, false);
    const std::vector<uint8_t> leaves(e_.condLeaf_.begin() + first, e_.condLeaf_.begin() + last + 1);
    std::fill(e_.condLeaf_.begin() + first, e_.condLeaf_.begin() + last + 1, uint8_t{0});
    e_.suppressFusion_ = true;
    e_.fusionEnd_ = last;
    for (BytecodeIndex pc = first; pc <= last; pc++)
        if (!e_.fused_[pc]) e_.emitInstruction(pc);
    e_.suppressFusion_ = false;
    e_.fusionEnd_ = invalidBytecodeIndex;
    std::copy(fused.begin(), fused.end(), e_.fused_.begin() + first);
    std::copy(leaves.begin(), leaves.end(), e_.condLeaf_.begin() + first);
    e_.flushUncheckedNumbers();
    e_.fr0ItemPc_ = invalidBytecodeIndex;
    e_.inline_ = nullptr;
    if (stretch.call) return;

    for (size_t i = 0; i < stretch.values.size() && i < e_.state_.values.size(); i++) {
        const AbsValue &value = e_.state_.values[e_.state_.values.size() - 1 - i];
        placedValues_[stretch.values[stretch.values.size() - 1 - i]] = Emitter::describe(value);
    }
    for (size_t i = 0; i < stretch.strings.size() && i < e_.state_.strings.size(); i++)
        placedStrings_[stretch.strings[stretch.strings.size() - 1 - i]] = e_.state_.strings[e_.state_.strings.size() - 1 - i];

    if (e_.poisonPins_) {
        for (int reg = 0; reg < floatRegisters; reg++)
            lir::emitFSet64(c, lir::FR(reg), -123456.789);
        for (const lir::Int reg : liveWords_)
            lir::emitOp1(c, lir::MOV, reg, 0, lir::IMM, 0x10);
    }
    for (const lir::Int reg : liveWords_)
        lir::emitOp1(c, lir::MOV, reg, 0, lir::MEM1(lir::S0), wordHome(reg));
    for (const ListUse &list : lists_)
        if (stretch.anyList || std::any_of(stretch.lists.begin(), stretch.lists.end(), [&](uint32_t changed) { return sameList(changed, list.list); })) e_.emitHoistLoad(static_cast<int64_t>(list.list), {list.base, list.count, list.baseOffset, list.countOffset});
    for (const Home &home : homes_)
        if (home.reg != 0) lir::emitFOp1(c, lir::MOV_F64, home.reg, 0, lir::MEM1(lir::S0), Emitter::slotOffset(home.slot));
    for (size_t i = 0; i < fixed_.size(); i++)
        if (fixed_[i].reg != 0) lir::emitFOp1(c, lir::MOV_F64, fixed_[i].reg, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, loopFixed)) + static_cast<lir::Word>(i) * 8);
    for (const Literal &constant : literals_)
        if (constant.reg != 0) lir::emitFSet64(c, constant.reg, constant.value);
    for (const lir::Int reg : floats)
        lir::emitFOp1(c, lir::MOV_F64, reg, 0, lir::MEM1(lir::S0), floatHome(reg));
    emitLoads(stretch.loads);
}

void LoopCompiler::emitLoose(const IR::Instr &instr, lir::Int out) {
    lir::Builder *c = e_.c_;
    const uint32_t k = static_cast<uint32_t>(variableOf(instr));
    if (e_.stringWritten_[instr.a]) {
        lir::Jump *text = lir::emitCmp(c, lir::EQUAL, lir::MEM1(lir::S0), Emitter::dirtyOffset(k), lir::IMM, Dirty::String);
        lir::Label *back = lir::emitLabel(c);
        addCold([this, c, text, back, k]() {
            lir::setLabel(text, lir::emitLabel(c));
            lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
            lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, static_cast<lir::Word>(k));
            emitCall(reinterpret_cast<void *>(&Runtime::jitEnsureStringNumber), LIR_ARGS2V(P, W));
            lir::setLabel(lir::emitJump(c, lir::JUMP), back);
        });
    }
    lir::emitFOp1(c, lir::MOV_F64, out, 0, lir::MEM1(lir::S0), Emitter::slotOffset(e_.variableSlot(k)));
}

void LoopCompiler::emitAdd(const IR::Instr &instr) {
    lir::Builder *c = e_.c_;
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const Num item = number(instr.args[0]);
    requireOrdered(item);
    const lir::Int value = inRegister(item, lir::FR1);
    const ListUse &own = lists_[listFor(instr.a)];
    const lir::Word pointer = static_cast<lir::Word>(sizeof(void *));
    std::vector<lir::Jump *> slow;
    slow.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, own.count, own.countOffset, lir::IMM, BYTECODE_MAX_LIST_ITEMS));
    slow.push_back(lir::emitCmp(c, lir::EQUAL, own.base, own.baseOffset, lir::IMM, 0));
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, lists));
    lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::MEM1(lir::R0), static_cast<lir::Word>(instr.a) * pointer);
    lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), layout.items + pointer);
    slow.push_back(lir::emitCmp(c, lir::GREATER_EQUAL, lir::R1, 0, lir::MEM1(lir::R0), layout.items + 2 * pointer));
    const lir::Word flags = item.typed ? layout.typedFlags : 0;
    lir::emitOp1(c, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::IMM, bigEndian ? ((layout.numberTag << 8) | flags) : (layout.numberTag | (flags << 8)));
    lir::emitFOp1(c, lir::MOV_F64, lir::MEM1(lir::R1), layout.number, value, 0);
    lir::emitOp2(c, lir::ADD, lir::R1, 0, lir::R1, 0, lir::IMM, layout.valueSize);
    lir::emitOp1(c, lir::MOV, lir::MEM1(lir::R0), layout.items + pointer, lir::R1, 0);
    for (const ListUse &list : lists_)
        if (sameList(list.list, instr.a)) lir::emitOp2(c, lir::ADD, list.count, list.countOffset, list.count, list.countOffset, lir::IMM, 1);
    lir::Label *done = lir::emitLabel(c);
    ListOpDescriptor &op = e_.code_.listOps.emplace_back();
    op.list = instr.a;
    op.item.kind = item.typed ? ValueEntry::Constant : ValueEntry::Number;
    op.item.constant = item.typed ? item.reference : 0;
    addCold([this, c, slow, done, value, &op, changed = instr.a]() {
        lir::Label *here = lir::emitLabel(c);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        lir::emitOp1(c, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&op));
        lir::emitFOp1(c, lir::MOV_F64, lir::FR0, 0, value, 0);
        emitCall(reinterpret_cast<void *>(&Runtime::jitLoopAdd), LIR_ARGS3V(P, F64, W));
        for (const ListUse &list : lists_)
            if (sameList(list.list, changed)) e_.emitHoistLoad(static_cast<int64_t>(list.list), {list.base, list.count, list.baseOffset, list.countOffset});
        lir::setLabel(lir::emitJump(c, lir::JUMP), done);
    });
}

} // namespace BytecodeJitInternal

#endif
