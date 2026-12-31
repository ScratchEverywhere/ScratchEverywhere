#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "bytecode.hpp"
#include "bytecode_analysis.hpp"
#include "jit_emitter.hpp"
#include "jit_planner.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace BytecodeJitInternal {

void Emitter::emitCompareValue(BytecodeCompareKind kind, uint32_t a, uint32_t b) {
    const uint32_t out = booleanSlot(state_.booleans);
    loadF(lir::FR0, a);
    loadF(lir::FR1, b);
    lir::Jump *unordered = lir::emitFCmp(c_, lir::UNORDERED, lir::FR0, 0, lir::FR1, 0);

    const lir::Int setFlag = kind == BytecodeCompareKind::Equals ? lir::SET_F_EQUAL : kind == BytecodeCompareKind::Less ? lir::SET_F_LESS
                                                                                                                        : lir::SET_F_GREATER;
    const lir::Int flag = kind == BytecodeCompareKind::Equals ? lir::F_EQUAL : kind == BytecodeCompareKind::Less ? lir::F_LESS
                                                                                                                 : lir::F_GREATER;
    lir::emitFOp1(c_, lir::CMP_F64 | setFlag, lir::FR0, 0, lir::FR1, 0);
    storeFlag(out, flag);
    lir::Label *done = lir::emitLabel(c_);

    addCold([this, unordered, done, kind, out]() {
        lir::setLabel(unordered, lir::emitLabel(c_));
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(kind));
        callHelper(reinterpret_cast<void *>(&Runtime::jitCompareUnordered), LIR_ARGS3(W, F64, F64, W));
        storeW(out, lir::R0);
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
}

void Emitter::emitCompareJump(const BytecodeInstruction &instr, BytecodeIndex pc) {
    const BytecodeCompareKind kind = static_cast<BytecodeCompareKind>(instr.b);
    const uint32_t a = numberSlot(state_.numbers - 2), b = numberSlot(state_.numbers - 1);
    state_.numbers -= 2;
    emitCompareBranch(kind, instr.op == BytecodeOp::JumpIfNumCompareTrue, instr.a, instr.a <= pc, {false, a, 0}, {false, b, 0}, state_);
}

void Emitter::loadOperand(lir::Int reg, const Operand &operand) {
    if (operand.reg >= 0) {
        if (operand.reg != reg) lir::emitFOp1(c_, lir::MOV_F64, reg, 0, operand.reg, 0);
        return;
    }
    if (operand.immediate) lir::emitFSet64(c_, reg, operand.value);
    else loadF(reg, operand.slot);
}

bool Emitter::fedCompare(BytecodeIndex compare, Operand &a, Operand &b) const {
    if (compare < 2 || regionOf_.empty()) return false;
    const BytecodeCompareKind unused = BytecodeCompareKind::Equals;
    (void)unused;
    const BytecodeOp op = chunk_.instructions[compare].op;
    if (op != BytecodeOp::ValueEquals && op != BytecodeOp::ValueLess && op != BytecodeOp::ValueGreater) return false;
    if (analysis_.isBlockStart(compare) || analysis_.isBlockStart(compare - 1)) return false;
    if (!plan_.supported[compare - 2] || !plan_.supported[compare - 1] || !plan_.supported[compare]) return false;
    if (plan_.entryOf[compare - 1] >= 0 || plan_.entryOf[compare] >= 0) return false;
    BytecodeAbstractState s;
    if (!analysis_.stateBefore(compare, s) || s.values.size() < 2) return false;
    if (!Planner::numericLike(s.values[s.values.size() - 1]) || !Planner::numericLike(s.values[s.values.size() - 2]) || strictVarOperand(compare)) return false;
    bool jumpIfTrue;
    BytecodeIndex jumpPc;
    if (!(compare < condLeaf_.size() && condLeaf_[compare]) && !fusableBranch(compare, jumpIfTrue, jumpPc)) return false;
    Operand *out[2] = {&a, &b};
    bool converted = false;
    for (int i = 0; i < 2; i++) {
        const BytecodeInstruction &push = chunk_.instructions[compare - 2 + i];
        if (push.op == BytecodeOp::ConvertNumberToValue) {
            if (converted) return false;
            converted = true;
            *out[i] = {false, numberSlot(state_.numbers), 0};
        } else if (push.op == BytecodeOp::PushVarValue) {
            if (push.a >= promotedIndex_.size() || promotedIndex_[push.a] < 0 || stringWritten_[push.a]) return false;
            *out[i] = {false, variableSlot(static_cast<uint32_t>(promotedIndex_[push.a])), 0};
        } else if (push.op == BytecodeOp::PushConstValue) {
            const Value &constant = chunk_.constants[push.a];
            if (!constant.isRealNumber() && !constant.isStringTyped()) return false;
            *out[i] = {true, 0, constant.numberRaw()};
        } else {
            return false;
        }
    }
    return true;
}

void Emitter::emitCompareBranch(BytecodeCompareKind kind, bool jumpIfTrue, BytecodeIndex target, bool backEdge, Operand a, Operand b, const AbsState &atTarget) {
    if (shadowSupported && active_ != nullptr && active_->shadowSlot >= 0 && a.immediate != b.immediate) {
        const bool variableFirst = !a.immediate;
        const Operand &variable = variableFirst ? a : b;
        const Operand &constant = variableFirst ? b : a;
        if (variable.slot == static_cast<uint32_t>(active_->shadowSlot) && std::isfinite(constant.value) && constant.value == std::floor(constant.value) && std::fabs(constant.value) < 2147483648.0) {
            lir::emitOp2U(c_, lir::SUB | lir::SET_OVERFLOW, lir::S1, 0, lir::IMM, 1);
            lir::Jump *notInteger = lir::emitJump(c_, lir::OVERFLOW_SET);
            const bool less = kind == BytecodeCompareKind::Less ? variableFirst : (kind == BytecodeCompareKind::Greater ? !variableFirst : false);
            lir::Int type;
            if (kind == BytecodeCompareKind::Equals) type = jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL;
            else if (less) type = jumpIfTrue ? lir::SIG_LESS : lir::SIG_GREATER_EQUAL;
            else type = jumpIfTrue ? lir::SIG_GREATER : lir::SIG_LESS_EQUAL;
            emitJumpTo(lir::emitCmp(c_, type, lir::S1, 0, lir::IMM, static_cast<lir::Word>(constant.value)), target, atTarget, backEdge);
            lir::Label *fall = lir::emitLabel(c_);
            addCold([this, notInteger, fall, kind, jumpIfTrue, target, backEdge, a, b, atTarget]() {
                lir::setLabel(notInteger, lir::emitLabel(c_));
                emitCompareBranchFloat(kind, jumpIfTrue, target, backEdge, a, b, atTarget);
                lir::setLabel(lir::emitJump(c_, lir::JUMP), fall);
            });
            return;
        }
    }
    emitCompareBranchFloat(kind, jumpIfTrue, target, backEdge, a, b, atTarget);
}

void Emitter::emitCompareBranchFloat(BytecodeCompareKind kind, bool jumpIfTrue, BytecodeIndex target, bool backEdge, Operand a, Operand b, const AbsState &atTarget) {
    lir::Int left = lir::FR0, right = lir::FR1;
    lir::Word rightOffset = 0;
    if (a.immediate) loadOperand(lir::FR0, a);
    else left = readF(a.slot, lir::FR0);
    const int poolSlot = b.immediate ? poolIndex(b.value) : -1;
    if (poolSlot >= 0) {
        right = lir::MEM1(lir::S0);
        rightOffset = poolOffset(poolSlot);
    } else if (b.immediate) {
        loadOperand(lir::FR1, b);
    } else {
        right = readF(b.slot, lir::FR1);
    }
    lir::Jump *unordered = lir::emitFCmp(c_, lir::UNORDERED, left, 0, right, rightOffset);

    lir::Int type;
    switch (kind) {
    case BytecodeCompareKind::Equals:
        type = jumpIfTrue ? lir::ORDERED_EQUAL : lir::ORDERED_NOT_EQUAL;
        break;
    case BytecodeCompareKind::Less:
        type = jumpIfTrue ? lir::ORDERED_LESS : lir::ORDERED_GREATER_EQUAL;
        break;
    default:
        type = jumpIfTrue ? lir::ORDERED_GREATER : lir::ORDERED_LESS_EQUAL;
        break;
    }
    emitJumpTo(lir::emitFCmp(c_, type, left, 0, right, rightOffset), target, atTarget, backEdge);
    lir::Label *fall = lir::emitLabel(c_);

    addCold([this, unordered, fall, kind, jumpIfTrue, atTarget, backEdge, target, a, b]() {
        lir::setLabel(unordered, lir::emitLabel(c_));
        loadOperand(lir::FR0, a);
        loadOperand(lir::FR1, b);
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(kind));
        callHelper(reinterpret_cast<void *>(&Runtime::jitCompareUnordered), LIR_ARGS3(W, F64, F64, W));
        lir::Jump *no = lir::emitCmp(c_, jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
        if (backEdge) {
            emitBackEdgeThenJump(target, atTarget);
        } else {
            pendUnconditional(target);
        }
        lir::setLabel(no, fall);
    });
}

bool Emitter::fusableBranch(BytecodeIndex pc, bool &jumpIfTrue, BytecodeIndex &jumpPc) const {
    if (suppressFusion_) return false;
    const size_t count = chunk_.instructions.size();
    bool negated = false;
    for (BytecodeIndex q = pc + 1; q < count; q++) {
        if (!plan_.supported[q] || analysis_.isBlockStart(q) || plan_.entryOf[q] >= 0) return false;
        const BytecodeInstruction &next = chunk_.instructions[q];
        if (next.op == BytecodeOp::CallNativeBoolean && plan_.nativeShape(next) == NativeShape::Not) {
            negated = !negated;
            continue;
        }
        if (next.op != BytecodeOp::JumpIfTrue && next.op != BytecodeOp::JumpIfFalse) return false;
        if (regionOf_[pc] >= 0 && !regions_[regionOf_[pc]].span && q >= regions_[regionOf_[pc]].tail) return false;
        jumpIfTrue = (next.op == BytecodeOp::JumpIfTrue) != negated;
        jumpPc = q;
        return true;
    }
    return false;
}

bool Emitter::conditionOperandOk(BytecodeIndex pc) const {
    const BytecodeInstruction &instr = chunk_.instructions[pc];
    switch (instr.op) {
    case BytecodeOp::PushConstNumber:
    case BytecodeOp::PushVarNumber:
    case BytecodeOp::PushConstValue:
    case BytecodeOp::PushVarValue:
    case BytecodeOp::ConvertNumberToValue:
    case BytecodeOp::ConvertValueToNumber:
    case BytecodeOp::MathOp:
    case BytecodeOp::RandomInt:
    case BytecodeOp::PushArg:
    case BytecodeOp::ItemOfList:
    case BytecodeOp::LengthOfList:
        return true;
    case BytecodeOp::CallNativeNumber: {
        const NativeShape shape = plan_.nativeShape(instr);
        const std::string &name = plan_.opcodeName(instr.a);
        return shape == NativeShape::Add || shape == NativeShape::Subtract || shape == NativeShape::Multiply || shape == NativeShape::Divide || name == "operator_mod" || name == "operator_round";
    }
    default:
        return false;
    }
}

bool Emitter::drawsRandom(const BytecodeInstruction &instr) const {
    if (instr.op == BytecodeOp::RandomInt) return true;
    if (instr.op != BytecodeOp::PushConstValue || instr.a >= chunk_.constants.size() || !chunk_.constants[instr.a].isString()) return false;
    const std::string_view text = chunk_.constants[instr.a].asStringView();
    return text == "random" || text == "any";
}

bool Emitter::parseCondition(BytecodeIndex jump, CondTree &tree, BytecodeIndex &start) const {
    BytecodeAbstractState end;
    if (!analysis_.stateBefore(jump, end) || end.booleans == 0) return false;
    const uint32_t n0 = end.numbers, b0 = end.booleans - 1, v0 = static_cast<uint32_t>(end.values.size());

    BytecodeIndex q = jump;
    bool found = false;
    while (q > 0 && jump - q < 96) {
        q--;
        BytecodeAbstractState s;
        if (!analysis_.stateBefore(q, s) || !plan_.supported[q]) return false;
        if (s.numbers == n0 && s.booleans == b0 && s.values.size() == v0 && s.strings == end.strings) {
            found = true;
            break;
        }
    }
    if (!found) return false;
    for (BytecodeIndex p = q + 1; p <= jump; p++) {
        if (!plan_.supported[p] || analysis_.isBlockStart(p) || plan_.entryOf[p] >= 0) return false;
    }

    std::vector<int> stack;
    BytecodeIndex pending = q;
    for (BytecodeIndex pc = q; pc < jump; pc++) {
        const BytecodeInstruction &instr = chunk_.instructions[pc];
        switch (instr.op) {
        case BytecodeOp::NumEquals:
        case BytecodeOp::NumLess:
        case BytecodeOp::NumGreater:
        case BytecodeOp::ValueEquals:
        case BytecodeOp::ValueLess:
        case BytecodeOp::ValueGreater: {
            if (pending >= pc) return false;
            BytecodeAbstractState before, atCompare;
            if (!analysis_.stateBefore(pending, before) || !analysis_.stateBefore(pc, atCompare)) return false;
            const bool numeric = instr.op == BytecodeOp::NumEquals || instr.op == BytecodeOp::NumLess || instr.op == BytecodeOp::NumGreater;
            if (atCompare.booleans != before.booleans) return false;
            if (numeric) {
                if (atCompare.numbers != before.numbers + 2 || atCompare.values.size() != before.values.size()) return false;
            } else if (atCompare.values.size() != before.values.size() + 2 || atCompare.numbers != before.numbers) {
                return false;
            }
            CondNode node;
            node.kind = CondNode::Leaf;
            node.rangeStart = pending;
            node.compare = pc;
            tree.nodes.push_back(node);
            stack.push_back(static_cast<int>(tree.nodes.size()) - 1);
            pending = pc + 1;
            break;
        }
        case BytecodeOp::CallNativeBoolean: {
            const NativeShape shape = plan_.nativeShape(instr);
            CondNode node;
            if (shape == NativeShape::Not) {
                if (stack.empty()) return false;
                node.kind = CondNode::Not;
                node.a = stack.back();
                stack.pop_back();
            } else if (shape == NativeShape::And || shape == NativeShape::Or) {
                if (stack.size() < 2) return false;
                node.kind = shape == NativeShape::And ? CondNode::And : CondNode::Or;
                node.b = stack.back();
                stack.pop_back();
                node.a = stack.back();
                stack.pop_back();
            } else {
                return false;
            }
            tree.nodes.push_back(node);
            stack.push_back(static_cast<int>(tree.nodes.size()) - 1);
            pending = pc + 1;
            break;
        }
        default:
            if (!conditionOperandOk(pc)) return false;
            if (!tree.nodes.empty() && drawsRandom(instr)) return false;
            break;
        }
    }
    if (stack.size() != 1 || pending != jump) return false;
    tree.root = stack.back();
    tree.jump = jump;
    start = q;
    return true;
}

void Emitter::buildConditions() {
    const size_t count = chunk_.instructions.size();
    for (BytecodeIndex pc = 0; pc < count; pc++) {
        const BytecodeOp op = chunk_.instructions[pc].op;
        if ((op != BytecodeOp::JumpIfFalse && op != BytecodeOp::JumpIfTrue) || !plan_.supported[pc] || !analysis_.isReachable(pc)) continue;
        CondTree tree;
        BytecodeIndex start = 0;
        if (!parseCondition(pc, tree, start) || conditions_.count(start)) continue;
        for (const CondNode &node : tree.nodes) {
            if (node.kind == CondNode::Leaf) condLeaf_[node.compare] = 1;
        }
        conditions_[start] = std::move(tree);
    }
}

void Emitter::bindCondLabel(CondLabel &label) {
    label.label = lir::emitLabel(c_);
    for (lir::Jump *jump : label.pending)
        lir::setLabel(jump, label.label);
    label.pending.clear();
}

void Emitter::routeJump(lir::Jump *jump, const CondTarget &target) {
    if (target.kind == CondTarget::Bytecode) {
        emitJumpTo(jump, target.pc, *target.state, target.backEdge);
    } else if (target.label->label != nullptr) {
        lir::setLabel(jump, target.label->label);
    } else {
        target.label->pending.push_back(jump);
    }
}

void Emitter::routeUnconditional(const CondTarget &target) {
    if (target.kind == CondTarget::Bytecode) {
        if (target.backEdge) emitBackEdgeThenJump(target.pc, *target.state);
        else pendUnconditional(target.pc);
    } else {
        routeJump(lir::emitJump(c_, lir::JUMP), target);
    }
}

void Emitter::emitLeafTest(BytecodeCompareKind kind, bool jumpIfTrue, Operand a, Operand b, const CondTarget &target, const std::vector<lir::Jump *> &notPlain, const CompareDescriptor *general, const Shortcuts &shortcuts) {
    if (shadowSupported && active_ != nullptr && active_->shadowSlot >= 0 && a.immediate != b.immediate && notPlain.empty() && general == nullptr) {
        const bool variableFirst = !a.immediate;
        const Operand &variable = variableFirst ? a : b;
        const Operand &constant = variableFirst ? b : a;
        if (variable.slot == static_cast<uint32_t>(active_->shadowSlot) && std::isfinite(constant.value) && constant.value == std::floor(constant.value) && std::fabs(constant.value) < 2147483648.0) {
            lir::emitOp2U(c_, lir::SUB | lir::SET_OVERFLOW, lir::S1, 0, lir::IMM, 1);
            lir::Jump *notInteger = lir::emitJump(c_, lir::OVERFLOW_SET);
            const bool less = kind == BytecodeCompareKind::Less ? variableFirst : (kind == BytecodeCompareKind::Greater ? !variableFirst : false);
            lir::Int type;
            if (kind == BytecodeCompareKind::Equals) type = jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL;
            else if (less) type = jumpIfTrue ? lir::SIG_LESS : lir::SIG_GREATER_EQUAL;
            else type = jumpIfTrue ? lir::SIG_GREATER : lir::SIG_LESS_EQUAL;
            routeJump(lir::emitCmp(c_, type, lir::S1, 0, lir::IMM, static_cast<lir::Word>(constant.value)), target);
            lir::Label *fall = lir::emitLabel(c_);
            addCold([this, notInteger, fall, kind, jumpIfTrue, a, b, target]() {
                lir::setLabel(notInteger, lir::emitLabel(c_));
                emitLeafTestFloat(kind, jumpIfTrue, a, b, target, {}, nullptr);
                lir::setLabel(lir::emitJump(c_, lir::JUMP), fall);
            });
            return;
        }
    }
    emitLeafTestFloat(kind, jumpIfTrue, a, b, target, notPlain, general, shortcuts);
}

void Emitter::emitLeafTestFloat(BytecodeCompareKind kind, bool jumpIfTrue, Operand a, Operand b, const CondTarget &target, const std::vector<lir::Jump *> &notPlain, const CompareDescriptor *general, const Shortcuts &shortcuts) {
    bool retries = false;
    for (const ItemShortcut &shortcut : shortcuts)
        retries = retries || (shortcut.retry && shortcut.jump != nullptr) || !shortcut.temp.empty();
    lir::Label *top = retries && general != nullptr ? lir::emitLabel(c_) : nullptr;
    lir::Int left = lir::FR0, right = lir::FR1;
    lir::Word rightOffset = 0;
    if (a.reg < 0 && !a.immediate) left = readF(a.slot, lir::FR0);
    else loadOperand(lir::FR0, a);
    const int poolSlot = b.reg < 0 && b.immediate ? poolIndex(b.value) : -1;
    if (poolSlot >= 0) {
        right = lir::MEM1(lir::S0);
        rightOffset = poolOffset(poolSlot);
    } else if (b.reg < 0 && !b.immediate) {
        right = readF(b.slot, lir::FR1);
    } else {
        loadOperand(lir::FR1, b);
    }
    lir::Jump *unordered = a.ordered && b.ordered ? nullptr : lir::emitFCmp(c_, lir::UNORDERED, left, 0, right, rightOffset);

    lir::Int type;
    switch (kind) {
    case BytecodeCompareKind::Equals:
        type = jumpIfTrue ? lir::F_EQUAL : lir::ORDERED_NOT_EQUAL;
        break;
    case BytecodeCompareKind::Less:
        type = jumpIfTrue ? lir::ORDERED_LESS : lir::ORDERED_GREATER_EQUAL;
        break;
    default:
        type = jumpIfTrue ? lir::ORDERED_GREATER : lir::ORDERED_LESS_EQUAL;
        break;
    }
    routeJump(lir::emitFCmp(c_, type, left, 0, right, rightOffset), target);
    lir::Label *fall = lir::emitLabel(c_);

    addCold([this, unordered, fall, kind, jumpIfTrue, target, notPlain, general, a, b, shortcuts, top, compared = compared_]() {
        if (unordered != nullptr) {
            lir::setLabel(unordered, lir::emitLabel(c_));
            loadOperand(lir::FR0, a);
            loadOperand(lir::FR1, b);
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, static_cast<lir::Word>(kind));
            callHelper(reinterpret_cast<void *>(&Runtime::jitCompareUnordered), LIR_ARGS3(W, F64, F64, W));
            lir::Jump *no = lir::emitCmp(c_, jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
            routeUnconditional(target);
            lir::setLabel(no, fall);
        }

        if (general != nullptr) {
            std::vector<lir::Jump *> toGeneral;
            const Operand operands[2] = {a, b};
            for (const ItemShortcut &shortcut : shortcuts) {
                emitShortcutCold(
                    shortcut, operands, [&](lir::Jump *jump, bool equal) {
                    if (equal == jumpIfTrue) routeJump(jump, target);
                    else lir::setLabel(jump, fall); }, toGeneral, top != nullptr ? std::function<void()>([&]() { lir::setLabel(lir::emitJump(c_, lir::JUMP), top); }) : std::function<void()>{}, top != nullptr ? std::function<void()>([&]() { lir::setLabel(lir::emitJump(c_, lir::JUMP), top); }) : std::function<void()>{});
            }
            lir::Label *here = lir::emitLabel(c_);
            for (lir::Jump *jump : notPlain)
                lir::setLabel(jump, here);
            for (lir::Jump *jump : toGeneral)
                lir::setLabel(jump, here);
            emitCompareGeneral(*general, compared, [&](lir::Jump *jump, bool result) {
                if (result == jumpIfTrue) routeJump(jump, target);
                else lir::setLabel(jump, fall); });
            lir::Jump *skip = lir::emitCmp(c_, jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
            routeUnconditional(target);
            lir::setLabel(skip, fall);
        }
    });
}

bool Emitter::emitTextKey(const AbsValue &entry, uint32_t position, lir::Int key, uint32_t sameId, const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &general) {
    std::vector<lir::Jump *> number, done;
    const auto bindAll = [&](const std::vector<lir::Jump *> &jumps) {
        lir::Label *at = lir::emitLabel(c_);
        for (lir::Jump *jump : jumps)
            lir::setLabel(jump, at);
    };
    const auto finish = [&](uint32_t numberSlotAt) {
        if (!number.empty()) {
            done.push_back(lir::emitJump(c_, lir::JUMP));
            bindAll(number);
        }
        loadF(lir::FR0, numberSlotAt);
        lir::emitFOp2(c_, lir::SUB_F64, lir::FR1, 0, lir::FR0, 0, lir::FR0, 0);
        general.push_back(lir::emitFCmp(c_, lir::UNORDERED, lir::FR1, 0, lir::FR1, 0));
        lir::emitOp1(c_, lir::MOV, key, 0, lir::IMM, static_cast<lir::Word>(Math::keyNumber));
        bindAll(done);
    };
    const auto known = [&]() { general.push_back(lir::emitCmp(c_, lir::EQUAL, key, 0, lir::IMM, 0)); };
    const auto keyOfValue = [&]() {
        const Runtime::ListLayout &layout = Runtime::listLayout();
        static const StringPool::KeyLayout keys = StringPool::keyLayout();
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.tag);
        lir::Jump *notNumber = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.numberTag);
        lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
        lir::emitFOp2(c_, lir::SUB_F64, lir::FR1, 0, lir::FR0, 0, lir::FR0, 0);
        general.push_back(lir::emitFCmp(c_, lir::UNORDERED, lir::FR1, 0, lir::FR1, 0));
        lir::emitOp1(c_, lir::MOV, key, 0, lir::IMM, static_cast<lir::Word>(Math::keyNumber));
        done.push_back(lir::emitJump(c_, lir::JUMP));
        lir::setLabel(notNumber, lir::emitLabel(c_));
        general.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag));
        lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
        if (sameId != 0) outcome(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, static_cast<lir::Word>(sameId)), true);
        lir::emitOp2(c_, lir::LSHR, lir::R1, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(keys.chunkBits));
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(keys.directory));
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM2(lir::R2, lir::R1), lir::WORD_SHIFT);
        lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, (lir::Word(1) << keys.chunkBits) - 1);
        lir::emitOp2(c_, lir::MUL, lir::R0, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(keys.entrySize));
        lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::R0, 0);
        lir::emitOp1(c_, lir::MOV_U32, key, 0, lir::MEM1(lir::R2), static_cast<lir::Word>(keys.key));
        known();
    };

    switch (entry.kind) {
    case ValueEntry::Number:
        finish(valueSlot(position));
        return true;
    case ValueEntry::Argument: {
        const lir::Word bit = static_cast<lir::Word>(1u << entry.constant);
        lir::emitOp1(c_, lir::MOV_U32, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argTexts)));
        lir::emitOp2(c_, lir::AND, lir::R2, 0, lir::R2, 0, lir::IMM, bit);
        lir::Jump *unknown = lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0);
        const lir::Word at = static_cast<lir::Word>(entry.constant * sizeof(uint32_t));
        if (sameId != 0) {
            lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argTextIds)) + at);
            outcome(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, static_cast<lir::Word>(sameId)), true);
        }
        lir::emitOp1(c_, lir::MOV_U32, key, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argKeys)) + at);
        done.push_back(lir::emitJump(c_, lir::JUMP));
        lir::setLabel(unknown, lir::emitLabel(c_));
        lir::emitOp1(c_, lir::MOV_U32, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argNumbers)));
        lir::emitOp2(c_, lir::AND, lir::R2, 0, lir::R2, 0, lir::IMM, bit);
        number.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0));
        general.push_back(lir::emitJump(c_, lir::JUMP));
        finish(valueSlot(position));
        return true;
    }
    case ValueEntry::VarValue: {
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), dirtyOffset(entry.constant));
        lir::Jump *constantKind = lir::emitCmp(c_, lir::SIG_GREATER_EQUAL, lir::R2, 0, lir::IMM, Dirty::Constant);
        number.push_back(lir::emitCmp(c_, lir::SIG_GREATER_EQUAL, lir::R2, 0, lir::IMM, Dirty::RawNumber));
        lir::Jump *text = lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, Dirty::String);
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, numericTagged)) + static_cast<lir::Word>(entry.constant));
        number.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 1));
        lir::setLabel(text, lir::emitLabel(c_));
        lir::emitOp1(c_, lir::MOV_U32, key, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::variableKeys[entry.constant]));
        known();
        done.push_back(lir::emitJump(c_, lir::JUMP));
        lir::setLabel(constantKind, lir::emitLabel(c_));
        lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, Dirty::Constant);
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(code_.constantKeys.data()));
        lir::emitOp1(c_, lir::MOV_U32, key, 0, lir::MEM2(lir::R0, lir::R2), 2);
        known();
        finish(variableSlot(entry.constant));
        return true;
    }
    case ValueEntry::ListItem: {
        std::vector<lir::Jump *> empty;
        emitListItemAddress(entry.constant, itemIndex(entry, valueSlot(position)), empty);
        keyOfValue();
        done.push_back(lir::emitJump(c_, lir::JUMP));
        bindAll(empty);
        lir::emitOp1(c_, lir::MOV, key, 0, lir::IMM, static_cast<lir::Word>(Math::keyEmpty));
        bindAll(done);
        return true;
    }
    case ValueEntry::Temp:
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[position]));
        number.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0));
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[position]));
        keyOfValue();
        finish(valueSlot(position));
        return true;
    default:
        return false;
    }
}

void Emitter::emitTextCompare(const CompareDescriptor &compare, const std::array<AbsValue, 2> &sides, const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &general) {
    const uint32_t positions[2] = {compare.aPosition, compare.bPosition};
    uint32_t constants[2] = {0, 0}, ids[2] = {0, 0};
    int texts = 0;
    for (int side = 0; side < 2; side++) {
        const AbsValue &entry = sides[side];
        switch (entry.kind) {
        case ValueEntry::Number:
            break;
        case ValueEntry::Constant:
            if (entry.constant >= chunk_.constants.size() || code_.constantKeys[entry.constant] == 0) return;
            constants[side] = code_.constantKeys[entry.constant];
            if (chunk_.constants[entry.constant].isString()) ids[side] = chunk_.constants[entry.constant].stringId();
            break;
        case ValueEntry::Argument:
            if (entry.constant >= Runtime::maxTypedArguments) return;
            texts++;
            break;
        case ValueEntry::VarValue:
            if (entry.constant >= code_.promoted.size()) return;
            texts++;
            break;
        case ValueEntry::ListItem:
        case ValueEntry::Temp:
            if (!Runtime::listLayout().ok) return;
            texts++;
            break;
        default:
            return;
        }
    }
    if (texts == 0) return;

    const bool equals = compare.kind == BytecodeCompareKind::Equals;
    for (int side = 0; side < 2; side++) {
        const ValueEntry::Kind other = sides[1 - side].kind;
        if ((constants[side] & Math::keyNumeric) != 0 && (other == ValueEntry::VarValue || (equals && other == ValueEntry::ListItem))) return;
    }
    const lir::Int registers[2] = {lir::R3, lir::R0};
    lir::Int keys[2];
    lir::Word words[2] = {0, 0};
    for (int side = 0; side < 2; side++) {
        keys[side] = registers[side];
        if (constants[side] != 0) {
            keys[side] = lir::IMM;
            words[side] = static_cast<lir::Word>(constants[side]);
        } else {
            emitTextKey(sides[side], positions[side], keys[side], equals ? ids[1 - side] : 0, outcome, general);
        }
    }

    if (equals) {
        if ((constants[0] | constants[1]) == 0 || ((constants[0] | constants[1]) & Math::keyNumeric) != 0) {
            lir::emitOp2(c_, lir::AND, lir::R1, 0, keys[0], words[0], keys[1], words[1]);
            lir::emitOp2(c_, lir::AND, lir::R1, 0, lir::R1, 0, lir::IMM, Math::keyNumeric);
            general.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R1, 0, lir::IMM, 0));
        }
        lir::emitOp2(c_, lir::XOR, lir::R1, 0, keys[0], words[0], keys[1], words[1]);
        outcome(lir::emitCmp(c_, lir::GREATER, lir::R1, 0, lir::IMM, Math::keyNumeric), false);
        if ((constants[0] | constants[1]) != 0) {
            if (((constants[0] | constants[1]) & Math::keyExact) != 0) outcome(lir::emitJump(c_, lir::JUMP), true);
        } else {
            lir::emitOp2(c_, lir::AND, lir::R1, 0, lir::R0, 0, lir::IMM, Math::keyExact);
            outcome(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R1, 0, lir::IMM, 0), true);
        }
        return;
    }

    for (int low = 0; low < 2; low++) {
        const int high = 1 - low;
        const bool result = (compare.kind == BytecodeCompareKind::Less) == (low == 0);
        if (constants[high] != Math::keyEmpty && (constants[low] == 0 || constants[low] == Math::keyEmpty)) {
            lir::Jump *notEmpty = constants[low] == 0 ? lir::emitCmp(c_, lir::NOT_EQUAL, keys[low], 0, lir::IMM, Math::keyEmpty) : nullptr;
            if (constants[high] == 0) outcome(lir::emitCmp(c_, lir::NOT_EQUAL, keys[high], 0, lir::IMM, Math::keyEmpty), result);
            else outcome(lir::emitJump(c_, lir::JUMP), result);
            if (notEmpty != nullptr) lir::setLabel(notEmpty, lir::emitLabel(c_));
        }
        const uint32_t kindBits = Math::keyAfterNumbers | Math::keyNumeric;
        if ((constants[low] == 0 || constants[low] == Math::keyNumber) && (constants[high] == 0 || (constants[high] & kindBits) == Math::keyAfterNumbers)) {
            lir::Jump *notNumber = constants[low] == 0 ? lir::emitCmp(c_, lir::NOT_EQUAL, keys[low], 0, lir::IMM, Math::keyNumber) : nullptr;
            if (constants[high] == 0) {
                lir::emitOp2(c_, lir::AND, lir::R1, 0, keys[high], 0, lir::IMM, kindBits);
                outcome(lir::emitCmp(c_, lir::EQUAL, lir::R1, 0, lir::IMM, Math::keyAfterNumbers), result);
            } else {
                outcome(lir::emitJump(c_, lir::JUMP), result);
            }
            if (notNumber != nullptr) lir::setLabel(notNumber, lir::emitLabel(c_));
        }
    }
}

void Emitter::emitCompareGeneral(const CompareDescriptor &compare, const std::array<AbsValue, 2> &sides, const std::function<void(lir::Jump *, bool)> &outcome) {
    std::vector<lir::Jump *> general;
    emitTextCompare(compare, sides, outcome, general);
    lir::Label *here = lir::emitLabel(c_);
    for (lir::Jump *jump : general)
        lir::setLabel(jump, here);
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&compare));
    callHelper(reinterpret_cast<void *>(&Runtime::jitCompareValues), LIR_ARGS2(W, P, P));
}

bool Emitter::itemShortcutFor(BytecodeIndex compare, const AbsValue &other, bool otherIsLast, int otherIndex, ItemShortcut &out) const {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    if (!layout.ok || layout.flags != layout.tag + 1 || !little || layout.numericMask == 0) return false;
    uint32_t index;
    if (other.kind == ValueEntry::Constant) {
        index = other.constant;
    } else if (other.kind == ValueEntry::Number && otherIsLast && compare >= 1 && chunk_.instructions[compare - 1].op == BytecodeOp::PushConstValue && chunk_.instructions[compare - 1].a == other.constant) {
        index = other.constant;
    } else if ((other.kind == ValueEntry::VarValue || other.kind == ValueEntry::Number || other.kind == ValueEntry::Temp)) {
        out.constId = 0;
        out.numberLike = true;
        out.emptyEqual = false;
        out.finiteOperand = otherIndex;
        return true;
    } else {
        return false;
    }
    if (index >= chunk_.constants.size()) return false;
    const Value &constant = chunk_.constants[index];
    out.constId = constant.isString() ? constant.stringId() : 0;
    if (constant.isString()) {
        const std::string_view text = StringPool::get(constant.stringId());
        out.numberLike = numericTextConstant(constant) && std::none_of(text.begin(), text.end(), [](unsigned char c) { return std::isalpha(c) || c >= 0x80; });
    } else {
        out.numberLike = (constant.isRealNumber() || constant.isStringTyped()) && std::isfinite(constant.numberRaw());
    }
    static const Value empty;
    out.emptyEqual = empty == constant;
    return true;
}

bool Emitter::varShortcutFor(BytecodeIndex compare, uint32_t depth, int varIndex, ItemShortcut &out) const {
    const AbsValue &var = state_.values[depth - 2 + varIndex];
    const AbsValue &other = state_.values[depth - 1 - varIndex];
    if (var.kind != ValueEntry::VarValue || var.constant >= code_.promoted.size()) return false;
    if (!itemShortcutFor(compare, other, varIndex == 0, 1 - varIndex, out)) return false;
    out.variable = var.constant;
    out.guardOther = out.finiteOperand >= 0 && varIndex == 0;
    out.other = other;
    out.otherPosition = depth - 1 - varIndex;
    return true;
}

bool Emitter::itemRetryOk() const {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    return layout.ok && layout.flags == layout.tag + 1 && little && layout.numericMask != 0;
}

bool Emitter::tempShortcutFor(uint32_t depth, int side, BytecodeCompareKind kind, ItemShortcut &out) const {
    const AbsValue &temp = state_.values[depth - 2 + side];
    const AbsValue &other = state_.values[depth - 1 - side];
    if (temp.kind != ValueEntry::Temp || !itemRetryOk()) return false;
    out.tempPosition = static_cast<int>(depth - 2 + side);
    out.equality = false;
    out.booleanRetry = kind == BytecodeCompareKind::Equals;
    out.guardOther = side == 0 && other.kind != ValueEntry::Constant && other.kind != ValueEntry::Number;
    out.other = other;
    out.otherPosition = depth - 1 - side;
    return true;
}

void Emitter::emitShortcutCold(const ItemShortcut &shortcut, const Operand operands[2], const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &toGeneral, const std::function<void()> &retry, const std::function<void()> &retryJump) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    std::vector<lir::Jump *> notNumeric;
    const auto bindAll = [&](const std::vector<lir::Jump *> &jumps) {
        lir::Label *at = lir::emitLabel(c_);
        for (lir::Jump *jump : jumps)
            lir::setLabel(jump, at);
    };
    const auto checkText = [&]() {
        lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R2, 0, lir::IMM, 0xff);
        toGeneral.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag));
        if (shortcut.constId != 0) {
            lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
            outcome(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, shortcut.constId), true);
        }
        if (shortcut.numberLike) {
            lir::emitOp2(c_, lir::LSHR, lir::R2, 0, lir::R2, 0, lir::IMM, 8);
            lir::emitOp2(c_, lir::AND, lir::R2, 0, lir::R2, 0, lir::IMM, layout.numericMask);
            notNumeric.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, layout.nonNumericFlags));
        }
        toGeneral.push_back(lir::emitJump(c_, lir::JUMP));
    };
    if (!shortcut.empty.empty()) {
        if (shortcut.finiteOperand >= 0 || !shortcut.equality) {
            toGeneral.insert(toGeneral.end(), shortcut.empty.begin(), shortcut.empty.end());
        } else {
            bindAll(shortcut.empty);
            outcome(lir::emitJump(c_, lir::JUMP), shortcut.emptyEqual);
        }
    }
    if (shortcut.jump != nullptr) {
        lir::setLabel(shortcut.jump, lir::emitLabel(c_));
        lir::emitOp1(c_, lir::MOV_U16, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        if (shortcut.retry && retry) {
            lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R2, 0, lir::IMM, 0xff);
            if (shortcut.booleanRetry) {
                lir::Jump *notBoolean = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.booleanTag);
                lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
                lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, lir::FR3, 0, lir::R0, 0);
                retry();
                lir::setLabel(notBoolean, lir::emitLabel(c_));
            }
            lir::Jump *notString = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag);
            lir::emitOp2(c_, lir::LSHR, lir::R0, 0, lir::R2, 0, lir::IMM, 8);
            lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, layout.numericMask);
            lir::Jump *notNumeric = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.numericMask);
            lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
            callPureHelper(reinterpret_cast<void *>(&Runtime::jitStringIdNumber), LIR_ARGS1(F64, W));
            lir::emitFOp1(c_, lir::MOV_F64, lir::FR3, 0, lir::FR0, 0);
            retry();
            lir::Label *text = lir::emitLabel(c_);
            lir::setLabel(notString, text);
            lir::setLabel(notNumeric, text);
        }
        checkText();
    }
    if (!shortcut.shadow.empty()) {
        bindAll(shortcut.shadow);
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), dirtyOffset(shortcut.variable));
        toGeneral.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, Dirty::Shadow));
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::shadowValues[shortcut.variable]));
        lir::emitOp1(c_, lir::MOV_U16, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        checkText();
    }
    if (!shortcut.constantKind.empty()) {
        if (!shortcut.numberLike) {
            toGeneral.insert(toGeneral.end(), shortcut.constantKind.begin(), shortcut.constantKind.end());
        } else {
            bindAll(shortcut.constantKind);
            lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), dirtyOffset(shortcut.variable));
            lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, Dirty::Constant);
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(code_.constantNotNumeric.data()));
            lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM2(lir::R0, lir::R2), 0);
            notNumeric.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0));
            toGeneral.push_back(lir::emitJump(c_, lir::JUMP));
        }
    }
    if (!shortcut.temp.empty()) {
        if (!retryJump || shortcut.tempPosition < 0) {
            toGeneral.insert(toGeneral.end(), shortcut.temp.begin(), shortcut.temp.end());
        } else {
            bindAll(shortcut.temp);
            if (shortcut.guardOther) guardPlainNumber(shortcut.other, shortcut.otherPosition, toGeneral);
            const uint32_t slot = valueSlot(static_cast<uint32_t>(shortcut.tempPosition));
            std::vector<lir::Jump *> loaded;
            lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[shortcut.tempPosition]));
            lir::emitOp1(c_, lir::MOV_U16, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
            lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R2, 0, lir::IMM, 0xff);
            lir::Jump *notNumber = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.numberTag);
            lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
            loaded.push_back(lir::emitJump(c_, lir::JUMP));
            lir::setLabel(notNumber, lir::emitLabel(c_));
            if (shortcut.booleanRetry) {
                lir::Jump *notBoolean = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.booleanTag);
                lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
                lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, lir::FR0, 0, lir::R0, 0);
                loaded.push_back(lir::emitJump(c_, lir::JUMP));
                lir::setLabel(notBoolean, lir::emitLabel(c_));
            }
            toGeneral.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag));
            lir::emitOp2(c_, lir::LSHR, lir::R0, 0, lir::R2, 0, lir::IMM, 8);
            lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, layout.numericMask);
            toGeneral.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.numericMask));
            lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
            callPureHelper(reinterpret_cast<void *>(&Runtime::jitStringIdNumber), LIR_ARGS1(F64, W));
            bindAll(loaded);
            storeF(slot, lir::FR0);
            retryJump();
        }
    }
    if (!notNumeric.empty()) {
        bindAll(notNumeric);
        if (shortcut.finiteOperand >= 0) {
            if (shortcut.guardOther) guardPlainNumber(shortcut.other, shortcut.otherPosition, toGeneral);
            loadOperand(lir::FR0, operands[shortcut.finiteOperand]);
            lir::emitFOp2(c_, lir::SUB_F64, lir::FR1, 0, lir::FR0, 0, lir::FR0, 0);
            toGeneral.push_back(lir::emitFCmp(c_, lir::UNORDERED, lir::FR1, 0, lir::FR1, 0));
        }
        outcome(lir::emitJump(c_, lir::JUMP), false);
    }
}

const Value *Emitter::itemStringConstant(const AbsValue &item, const AbsValue &other) const {
    if (item.kind != ValueEntry::ListItem || other.kind != ValueEntry::Constant || other.constant >= chunk_.constants.size()) return nullptr;
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    if (!layout.ok || layout.flags != layout.tag + 1 || !little) return nullptr;
    const Value &constant = chunk_.constants[other.constant];
    if (!constant.isString()) return nullptr;
    return &constant;
}

void Emitter::emitItemStringChecks(const AbsValue &item, uint32_t position, const Value &constant, const std::function<void(lir::Jump *, bool)> &outcome, std::vector<lir::Jump *> &general) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const std::string_view text = StringPool::get(constant.stringId());
    const bool numberFalse = !constant.isNumeric() && (text.empty() || !((text.front() >= '0' && text.front() <= '9') || text.front() == '-' || text.front() == 'I' || text.front() == 'i'));
    std::vector<lir::Jump *> emptyJumps;
    emitListItemAddress(item.constant, itemIndex(item, valueSlot(position)), emptyJumps);
    lir::emitOp1(c_, lir::MOV_U16, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
    if (numberFalse) {
        lir::Jump *notNumber = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag);
        lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
        general.push_back(lir::emitFCmp(c_, lir::UNORDERED, lir::FR0, 0, lir::FR0, 0));
        outcome(lir::emitJump(c_, lir::JUMP), false);
        lir::setLabel(notNumber, lir::emitLabel(c_));
    }
    lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R2, 0, lir::IMM, 0xff);
    general.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag));
    lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
    outcome(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, constant.stringId()), true);
    general.push_back(lir::emitJump(c_, lir::JUMP));
    static const Value empty;
    lir::Label *at = lir::emitLabel(c_);
    for (lir::Jump *jump : emptyJumps)
        lir::setLabel(jump, at);
    outcome(lir::emitJump(c_, lir::JUMP), empty == constant);
}

bool Emitter::emitLeafItemString(BytecodeCompareKind kind, bool jumpIfTrue, uint32_t depth, const CondTarget &target) {
    if (kind != BytecodeCompareKind::Equals || depth < 2) return false;
    const AbsValue item = state_.values[depth - 2], other = state_.values[depth - 1];
    const Value *constant = itemStringConstant(item, other);
    if (constant == nullptr) return false;

    CompareDescriptor &compare = code_.compares.emplace_back();
    compare.kind = kind;
    compare.a = describe(item);
    compare.aPosition = depth - 2;
    compare.b = describe(other);
    compare.bPosition = depth - 1;
    compared_ = {item, other};
    state_.values.pop_back();
    state_.values.pop_back();

    std::vector<lir::Jump *> general, toFall;
    emitItemStringChecks(item, depth - 2, *constant, [&](lir::Jump *jump, bool equal) {
        if (equal == jumpIfTrue) routeJump(jump, target);
        else toFall.push_back(jump); }, general);
    lir::Label *fall = lir::emitLabel(c_);
    for (lir::Jump *jump : toFall)
        lir::setLabel(jump, fall);
    const CompareDescriptor *described = &compare;
    addCold([this, general, fall, jumpIfTrue, target, described, compared = compared_]() {
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : general)
            lir::setLabel(jump, here);
        emitCompareGeneral(*described, compared, [&](lir::Jump *jump, bool result) {
            if (result == jumpIfTrue) routeJump(jump, target);
            else lir::setLabel(jump, fall); });
        lir::Jump *skip = lir::emitCmp(c_, jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
        routeUnconditional(target);
        lir::setLabel(skip, fall);
    });
    return true;
}

int Emitter::textConstantSide(BytecodeCompareKind kind, uint32_t depth) const {
    if (kind != BytecodeCompareKind::Equals || depth < 2) return -1;
    for (int side = 0; side < 2; side++) {
        const AbsValue &text = state_.values[depth - 2 + side], &other = state_.values[depth - 1 - side];
        if (text.kind != ValueEntry::Constant || text.constant >= chunk_.constants.size()) continue;
        const Value &constant = chunk_.constants[text.constant];
        if (!constant.isString() || constant.isNumeric()) continue;
        if (other.kind == ValueEntry::VarValue || other.kind == ValueEntry::Number || other.kind == ValueEntry::Temp || other.kind == ValueEntry::Argument) return side;
    }
    return -1;
}

void Emitter::emitTextConstantCompare(uint32_t depth, int side, std::vector<lir::Jump *> &general, std::vector<lir::Jump *> &notEqual) {
    const uint32_t otherPosition = depth - 1 - side;
    if (!guardPlainNumber(state_.values[otherPosition], otherPosition, general)) {
        general.push_back(lir::emitJump(c_, lir::JUMP));
        return;
    }
    loadF(lir::FR0, valueSlot(otherPosition));
    lir::emitFOp2(c_, lir::SUB_F64, lir::FR1, 0, lir::FR0, 0, lir::FR0, 0);
    general.push_back(lir::emitFCmp(c_, lir::UNORDERED, lir::FR1, 0, lir::FR1, 0));
    notEqual.push_back(lir::emitJump(c_, lir::JUMP));
}

bool Emitter::emitLeafTextConstant(BytecodeCompareKind kind, bool jumpIfTrue, uint32_t depth, const CondTarget &target) {
    const int side = textConstantSide(kind, depth);
    if (side < 0) return false;
    CompareDescriptor &compare = code_.compares.emplace_back();
    compare.kind = kind;
    compare.a = describe(state_.values[depth - 2]);
    compare.aPosition = depth - 2;
    compare.b = describe(state_.values[depth - 1]);
    compare.bPosition = depth - 1;
    compared_ = {state_.values[depth - 2], state_.values[depth - 1]};
    std::vector<lir::Jump *> general, notEqual;
    emitTextConstantCompare(depth, side, general, notEqual);
    state_.values.pop_back();
    state_.values.pop_back();
    for (lir::Jump *jump : notEqual) {
        if (!jumpIfTrue) routeJump(jump, target);
    }
    lir::Label *fall = lir::emitLabel(c_);
    if (jumpIfTrue) {
        for (lir::Jump *jump : notEqual)
            lir::setLabel(jump, fall);
    }
    const CompareDescriptor *described = &compare;
    addCold([this, general, fall, jumpIfTrue, target, described, compared = compared_]() {
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : general)
            lir::setLabel(jump, here);
        emitCompareGeneral(*described, compared, [&](lir::Jump *jump, bool result) {
            if (result == jumpIfTrue) routeJump(jump, target);
            else lir::setLabel(jump, fall); });
        lir::Jump *skip = lir::emitCmp(c_, jumpIfTrue ? lir::EQUAL : lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0);
        routeUnconditional(target);
        lir::setLabel(skip, fall);
    });
    return true;
}

bool Emitter::numericTextConstant(const Value &constant) {
    if (!constant.isString() || !constant.isNumeric()) return false;
    double number;
    if (!constant.plainNumber(number) || number != number) return false;
    const std::string_view text = StringPool::get(constant.stringId());
    return !std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isspace(c) && c != '\t'; });
}

bool Emitter::guardable(const AbsValue &entry, const Code &code, const BytecodeChunk &chunk) {
    switch (entry.kind) {
    case ValueEntry::Number:
    case ValueEntry::Temp:
        return true;
    case ValueEntry::VarValue:
        return entry.constant < code.promoted.size();
    case ValueEntry::ListItem:
        return Runtime::listLayout().ok;
    case ValueEntry::Argument:
        return entry.constant < Runtime::maxTypedArguments;
    case ValueEntry::Constant: {
        if (entry.constant >= chunk.constants.size()) return false;
        const Value &constant = chunk.constants[entry.constant];
        return (!constant.isString() && (constant.isRealNumber() || constant.isStringTyped())) || numericTextConstant(constant);
    }
    default:
        return false;
    }
}

bool Emitter::leafDirectOperands(BytecodeIndex compare, BytecodeIndex rangeStart) const {
    if (compare < 2 || compare - 2 < rangeStart) return false;
    const BytecodeOp op = chunk_.instructions[compare].op;
    if (op != BytecodeOp::ValueEquals && op != BytecodeOp::ValueLess && op != BytecodeOp::ValueGreater) return false;
    if (analysis_.isBlockStart(compare) || analysis_.isBlockStart(compare - 1)) return false;
    for (BytecodeIndex q = compare - 2; q <= compare; q++) {
        if (!plan_.supported[q] || (q > compare - 2 && plan_.entryOf[q] >= 0)) return false;
    }
    BytecodeAbstractState at;
    if (analysis_.stateBefore(compare, at) && at.values.size() >= 2 && Planner::numericLike(at.values[at.values.size() - 1]) && Planner::numericLike(at.values[at.values.size() - 2]) && !strictVarOperand(compare)) return false;
    int variables = 0;
    for (BytecodeIndex q = compare - 2; q < compare; q++) {
        const BytecodeInstruction &push = chunk_.instructions[q];
        if (push.op == BytecodeOp::PushVarValue) {
            if (push.a >= promotedIndex_.size() || promotedIndex_[push.a] < 0) return false;
            variables++;
        } else if (push.op == BytecodeOp::PushConstValue) {
            if (push.a >= chunk_.constants.size()) return false;
            const Value &constant = chunk_.constants[push.a];
            if ((constant.isString() || !(constant.isRealNumber() || constant.isStringTyped())) && !numericTextConstant(constant)) return false;
            const double number = constant.numberRaw();
            if (number != number) return false;
        } else {
            return false;
        }
    }
    return variables > 0;
}

bool Emitter::leafConstOperand(BytecodeIndex compare, BytecodeIndex rangeStart) const {
    if (compare < 2 || compare - 1 <= rangeStart) return false;
    const BytecodeOp op = chunk_.instructions[compare].op;
    if (op != BytecodeOp::ValueEquals && op != BytecodeOp::ValueLess && op != BytecodeOp::ValueGreater) return false;
    if (analysis_.isBlockStart(compare) || analysis_.isBlockStart(compare - 1)) return false;
    if (!plan_.supported[compare - 1] || !plan_.supported[compare] || plan_.entryOf[compare - 1] >= 0 || plan_.entryOf[compare] >= 0) return false;
    const BytecodeInstruction &push = chunk_.instructions[compare - 1];
    if (push.op != BytecodeOp::PushConstValue || push.a >= chunk_.constants.size()) return false;
    const Value &constant = chunk_.constants[push.a];
    if ((constant.isString() || !(constant.isRealNumber() || constant.isStringTyped())) && !numericTextConstant(constant)) return false;
    const double number = constant.numberRaw();
    return number == number;
}

bool Emitter::reusableItemRange(BytecodeIndex start, BytecodeIndex end) const {
    if (end < start + 2 || chunk_.instructions[end - 1].op != BytecodeOp::ItemOfList) return false;
    for (BytecodeIndex q = start; q < end; q++) {
        if (!plan_.supported[q] || plan_.entryOf[q] >= 0 || analysis_.isBlockStart(q)) return false;
        const BytecodeOp op = chunk_.instructions[q].op;
        if (op == BytecodeOp::RandomInt || (op == BytecodeOp::ItemOfList && q != end - 1) || !conditionOperandOk(q)) return false;
    }
    return true;
}

bool Emitter::sameOperandRange(BytecodeIndex a, BytecodeIndex b, BytecodeIndex length) const {
    const auto sameBits = [](double u, double v) { return std::memcmp(&u, &v, sizeof u) == 0; };
    for (BytecodeIndex i = 0; i < length; i++) {
        const BytecodeInstruction &x = chunk_.instructions[a + i], &y = chunk_.instructions[b + i];
        if (x.op != y.op || x.b != y.b) return false;
        if (x.a == y.a) continue;
        if (x.op == BytecodeOp::PushConstNumber) {
            if (x.a >= chunk_.numberConstants.size() || y.a >= chunk_.numberConstants.size() || !sameBits(chunk_.numberConstants[x.a], chunk_.numberConstants[y.a])) return false;
        } else if (x.op == BytecodeOp::PushConstValue) {
            if (x.a >= chunk_.constants.size() || y.a >= chunk_.constants.size()) return false;
            const Value &p = chunk_.constants[x.a], &q = chunk_.constants[y.a];
            if (p.isString() || q.isString() || !p.isRealNumber() || !q.isRealNumber() || !sameBits(p.numberRaw(), q.numberRaw())) return false;
        } else {
            return false;
        }
    }
    return true;
}

void Emitter::emitLeaf(const CondTree &, const CondNode &node, const CondTarget &target, bool jumpIfTrue) {
    leafCompare_ = node.compare;
    const bool direct = leafDirectOperands(node.compare, node.rangeStart);
    const bool constOperand = !direct && leafConstOperand(node.compare, node.rangeStart);
    leafDirect_ = direct ? node.compare : invalidBytecodeIndex;
    leafConst_ = constOperand ? node.compare - 1 : invalidBytecodeIndex;
    const bool first = condFirstLeaf_;
    condFirstLeaf_ = false;
    const uint32_t depth0 = static_cast<uint32_t>(state_.values.size());
    const uint32_t numbers0 = state_.numbers;
    const BytecodeIndex itemEnd = node.compare - 1;
    const bool itemShape = node.compare >= node.rangeStart + 3 && reusableItemRange(node.rangeStart, itemEnd);
    const bool reuse = !first && itemShape && condItem_.valid && condItem_.depth == depth0 && condItem_.numbers == numbers0 && condItem_.end - condItem_.start == itemEnd - node.rangeStart && sameOperandRange(condItem_.start, node.rangeStart, itemEnd - node.rangeStart);
    if (first) condItem_ = CondItem{};
    for (BytecodeIndex pc = node.rangeStart; pc < node.compare; pc++) {
        if (reuse && pc < itemEnd) continue;
        if (reuse && pc == itemEnd) state_.values.push_back(condItem_.item);
        emitInstruction(pc);
    }
    const bool recordItem = first && itemShape && state_.values.size() == depth0 + 2 && state_.values[depth0].kind == ValueEntry::ListItem;
    const AbsValue recordedItem = recordItem ? state_.values[depth0] : AbsValue{};
    leafCompare_ = invalidBytecodeIndex;
    leafDirect_ = invalidBytecodeIndex;
    leafConst_ = invalidBytecodeIndex;
    const bool constSkipped = constOperand && !feedsCompare(node.compare - 1);
    const BytecodeOp op = chunk_.instructions[node.compare].op;
    const bool numeric = op == BytecodeOp::NumEquals || op == BytecodeOp::NumLess || op == BytecodeOp::NumGreater;
    const BytecodeCompareKind kind = (op == BytecodeOp::NumEquals || op == BytecodeOp::ValueEquals) ? BytecodeCompareKind::Equals : (op == BytecodeOp::NumLess || op == BytecodeOp::ValueLess) ? BytecodeCompareKind::Less
                                                                                                                                                                                               : BytecodeCompareKind::Greater;
    Operand a, b;
    if (numeric) {
        a = {false, numberSlot(state_.numbers - 2), 0};
        b = {false, numberSlot(state_.numbers - 1), 0};
        state_.numbers -= 2;
    } else {
        const uint32_t depth = static_cast<uint32_t>(state_.values.size());
        a = {false, valueSlot(depth - 2), 0};
        b = {false, valueSlot(depth - 1), 0};
        BytecodeAbstractState at;
        const bool bothNumeric = analysis_.stateBefore(node.compare, at) && at.values.size() >= 2 && Planner::numericLike(at.values[at.values.size() - 1]) && Planner::numericLike(at.values[at.values.size() - 2]) && !strictVarOperand(node.compare);
        const bool guarded = !bothNumeric && guardable(state_.values[depth - 2], code_, chunk_) && guardable(state_.values[depth - 1], code_, chunk_) && !(state_.values[depth - 2].kind == ValueEntry::ListItem && state_.values[depth - 1].kind == ValueEntry::ListItem);
        const double constValue = constOperand ? chunk_.constants[chunk_.instructions[node.compare - 1].a].numberRaw() : 0.0;
        if (constSkipped && !guarded) storeImmF(valueSlot(depth - 1), constValue);
        if (constSkipped && guarded) state_.values[depth - 1].kind = ValueEntry::Constant;
        if (bothNumeric) {
            if (!fedCompare(node.compare, a, b)) {
                a = {false, valueSlot(depth - 2), 0};
                b = {false, valueSlot(depth - 1), 0};
            }
        } else if (guarded) {
            CompareDescriptor &compare = code_.compares.emplace_back();
            compare.kind = kind;
            compare.a = describe(state_.values[depth - 2]);
            compare.aPosition = depth - 2;
            compare.b = describe(state_.values[depth - 1]);
            compare.bPosition = depth - 1;
            std::vector<lir::Jump *> notPlain;
            Shortcuts shortcuts;
            const bool equals = kind == BytecodeCompareKind::Equals;
            if (state_.values[depth - 2].kind == ValueEntry::ListItem) {
                ItemShortcut shortcut;
                const bool fast = equals && itemShortcutFor(node.compare, state_.values[depth - 1], true, 1, shortcut);
                shortcut.retry = itemRetryOk();
                shortcut.booleanRetry = equals;
                if (!fast) shortcut.equality = false;
                guardPlainNumber(state_.values[depth - 1], depth - 1, notPlain);
                guardListItemNumber(state_.values[depth - 2], depth - 2, notPlain, fast || shortcut.retry ? &shortcut : nullptr);
                if (shortcut.active()) shortcuts.push_back(std::move(shortcut));
                a.reg = lir::FR3;
            } else if (state_.values[depth - 1].kind == ValueEntry::ListItem) {
                ItemShortcut shortcut;
                const bool fast = equals && itemShortcutFor(node.compare, state_.values[depth - 2], false, 0, shortcut);
                shortcut.retry = itemRetryOk();
                shortcut.booleanRetry = equals;
                if (!fast) shortcut.equality = false;
                guardPlainNumber(state_.values[depth - 2], depth - 2, notPlain);
                guardListItemNumber(state_.values[depth - 1], depth - 1, notPlain, fast || shortcut.retry ? &shortcut : nullptr);
                if (shortcut.active()) shortcuts.push_back(std::move(shortcut));
                b.reg = lir::FR3;
            } else {
                for (int side = 0; side < 2; side++) {
                    ItemShortcut shortcut;
                    const bool fast = (equals && varShortcutFor(node.compare, depth, side, shortcut)) || tempShortcutFor(depth, side, kind, shortcut);
                    guardPlainNumber(state_.values[depth - 2 + side], depth - 2 + side, notPlain, fast ? &shortcut : nullptr, numericConstantEntry(state_.values[depth - 1 - side]));
                    if (shortcut.active()) shortcuts.push_back(std::move(shortcut));
                }
            }
            if (direct) {
                Operand *out[2] = {&a, &b};
                for (int i = 0; i < 2; i++) {
                    AbsValue &entry = state_.values[depth - 2 + i];
                    if (entry.kind == ValueEntry::VarValue) {
                        *out[i] = {false, variableSlot(entry.constant), 0, -1, true};
                    } else {
                        *out[i] = {true, 0, chunk_.constants[entry.constant].numberRaw(), -1, true};
                        entry.kind = ValueEntry::Constant;
                    }
                }
                compare.a = describe(state_.values[depth - 2]);
                compare.b = describe(state_.values[depth - 1]);
            }
            if (constSkipped) b = {true, 0, constValue, -1, true};
            if (recordItem) condItem_ = CondItem{true, node.rangeStart, itemEnd, depth0, numbers0, recordedItem};
            compared_ = {state_.values[depth - 2], state_.values[depth - 1]};
            state_.values.pop_back();
            state_.values.pop_back();
            emitLeafTest(kind, jumpIfTrue, a, b, target, notPlain, &compare, shortcuts);
            return;
        } else if (emitLeafTextConstant(kind, jumpIfTrue, depth, target)) {
            return;
        } else if (emitLeafItemString(kind, jumpIfTrue, depth, target)) {
            if (recordItem) condItem_ = CondItem{true, node.rangeStart, itemEnd, depth0, numbers0, recordedItem};
            return;
        } else {
            suppressFusion_ = true;
            emitInstruction(node.compare);
            suppressFusion_ = false;
            loadW(lir::R0, booleanSlot(state_.booleans - 1));
            state_.booleans--;
            routeJump(lir::emitCmp(c_, jumpIfTrue ? lir::NOT_EQUAL : lir::EQUAL, lir::R0, 0, lir::IMM, 0), target);
            return;
        }
        state_.values.pop_back();
        state_.values.pop_back();
    }
    emitLeafTest(kind, jumpIfTrue, a, b, target);
}

void Emitter::emitCond(const CondTree &tree, int id, const CondTarget &whenTrue, const CondTarget &whenFalse, bool fallIsTrue) {
    const CondNode &node = tree.nodes[id];
    switch (node.kind) {
    case CondNode::Leaf:
        if (fallIsTrue) emitLeaf(tree, node, whenFalse, false);
        else emitLeaf(tree, node, whenTrue, true);
        return;
    case CondNode::Not:
        emitCond(tree, node.a, whenFalse, whenTrue, !fallIsTrue);
        return;
    case CondNode::And: {
        CondLabel *end = nullptr;
        CondTarget leftFalse = whenFalse;
        if (whenFalse.kind == CondTarget::Fall) {
            end = &condLabels_.emplace_back();
            leftFalse = CondTarget{};
            leftFalse.kind = CondTarget::Label;
            leftFalse.label = end;
        }
        emitCond(tree, node.a, CondTarget{}, leftFalse, true);
        emitCond(tree, node.b, whenTrue, whenFalse, fallIsTrue);
        if (end != nullptr) bindCondLabel(*end);
        return;
    }
    case CondNode::Or: {
        CondLabel *end = nullptr;
        CondTarget leftTrue = whenTrue;
        if (whenTrue.kind == CondTarget::Fall) {
            end = &condLabels_.emplace_back();
            leftTrue = CondTarget{};
            leftTrue.kind = CondTarget::Label;
            leftTrue.label = end;
        }
        emitCond(tree, node.a, leftTrue, CondTarget{}, false);
        emitCond(tree, node.b, whenTrue, whenFalse, fallIsTrue);
        if (end != nullptr) bindCondLabel(*end);
        return;
    }
    }
}

void Emitter::emitCondition(const CondTree &tree, BytecodeIndex start) {
    const BytecodeInstruction &jump = chunk_.instructions[tree.jump];
    const bool jumpIfTrue = jump.op == BytecodeOp::JumpIfTrue;
    for (BytecodeIndex pc = start + 1; pc <= tree.jump; pc++)
        fused_[pc] = true;
    CondTarget target;
    target.kind = CondTarget::Bytecode;
    target.pc = jump.a;
    target.backEdge = jump.a <= tree.jump;
    target.state = std::make_shared<AbsState>(state_);
    condItem_ = CondItem{};
    condFirstLeaf_ = true;
    if (jumpIfTrue) emitCond(tree, tree.root, target, CondTarget{}, false);
    else emitCond(tree, tree.root, CondTarget{}, target, true);
}

void Emitter::guardListItemNumber(const AbsValue &entry, uint32_t position, std::vector<lir::Jump *> &notPlain, ItemShortcut *shortcut) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    emitListItemAddress(entry.constant, itemIndex(entry, valueSlot(position)), shortcut != nullptr ? shortcut->empty : notPlain);
    lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
    lir::Jump *other = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag);
    if (shortcut != nullptr) shortcut->jump = other;
    else notPlain.push_back(other);
    lir::emitFOp1(c_, lir::MOV_F64, lir::FR3, 0, lir::MEM1(lir::R1), layout.number);
}

bool Emitter::numericConstantEntry(const AbsValue &entry) const {
    if (entry.kind != ValueEntry::Constant || entry.constant >= chunk_.constants.size()) return false;
    const Value &constant = chunk_.constants[entry.constant];
    if (numericTextConstant(constant)) return true;
    if (constant.isString() || !(constant.isRealNumber() || constant.isStringTyped())) return false;
    const double number = constant.numberRaw();
    return number == number;
}

bool Emitter::guardPlainNumber(const AbsValue &entry, uint32_t position, std::vector<lir::Jump *> &notPlain, ItemShortcut *shortcut, bool allowBoolean) {
    switch (entry.kind) {
    case ValueEntry::Number:
        return true;
    case ValueEntry::Constant: {
        if (entry.constant >= chunk_.constants.size()) return false;
        const Value &constant = chunk_.constants[entry.constant];
        return (!constant.isString() && (constant.isRealNumber() || constant.isStringTyped())) || numericTextConstant(constant);
    }
    case ValueEntry::Temp:
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[position]));
        (shortcut != nullptr && shortcut->tempPosition == static_cast<int>(position) ? shortcut->temp : notPlain).push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        return true;
    case ValueEntry::VarValue: {
        if (entry.constant >= code_.promoted.size()) return false;
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), dirtyOffset(entry.constant));
        lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, Dirty::RawNumber);
        lir::Jump *plain = lir::emitCmp(c_, lir::LESS_EQUAL, lir::R2, 0, lir::IMM, 1);
        lir::Jump *constantKind = lir::emitCmp(c_, lir::SIG_GREATER_EQUAL, lir::R2, 0, lir::IMM, Dirty::Constant - Dirty::RawNumber);
        notPlain.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, Dirty::String - Dirty::RawNumber));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, numericTagged)) + static_cast<lir::Word>(entry.constant));
        (shortcut != nullptr ? shortcut->shadow : notPlain).push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        if (!allowBoolean) notPlain.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, Runtime::booleanTagged));
        lir::Jump *tagged = lir::emitJump(c_, lir::JUMP);
        lir::setLabel(constantKind, lir::emitLabel(c_));
        lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, Dirty::Constant - Dirty::RawNumber);
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(code_.constantCompareNumber.data()));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM2(lir::R0, lir::R2), 0);
        (shortcut != nullptr ? shortcut->constantKind : notPlain).push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        lir::Label *usable = lir::emitLabel(c_);
        lir::setLabel(plain, usable);
        lir::setLabel(tagged, usable);
        return true;
    }
    case ValueEntry::ListItem: {
        const Runtime::ListLayout &layout = Runtime::listLayout();
        const uint16_t endianProbe = 1;
        const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
        if (!layout.ok || layout.flags != layout.tag + 1 || !little) return false;
        emitListItemAddress(entry.constant, itemIndex(entry, valueSlot(position)), shortcut != nullptr ? shortcut->empty : notPlain);
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        lir::Jump *other = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag);
        if (shortcut != nullptr) shortcut->jump = other;
        else notPlain.push_back(other);
        lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
        storeF(valueSlot(position), lir::FR0);
        return true;
    }
    case ValueEntry::Argument: {
        if (entry.constant >= Runtime::maxTypedArguments) return false;
        lir::emitOp1(c_, lir::MOV_U32, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argNumbers)));
        lir::emitOp2(c_, lir::AND, lir::R2, 0, lir::R2, 0, lir::IMM, static_cast<lir::Word>(1u << entry.constant));
        notPlain.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        return true;
    }
    default:
        return false;
    }
}

} // namespace BytecodeJitInternal

#endif
