#ifdef SE_JIT

#include "jit_emitter.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace BytecodeJitInternal {

bool Emitter::parseIndexTerm(BytecodeIndex end, int depth, IndexTerm &out) const {
    constexpr double limit = 1073741824.0;
    if (depth > 8 || !plan_.supported[end]) return false;
    const BytecodeInstruction &instr = chunk_.instructions[end];
    const auto constant = [&](double value) {
        if (!std::isfinite(value) || value != std::floor(value) || std::fabs(value) >= limit) return false;
        out = {-1, static_cast<int64_t>(value), end};
        return true;
    };
    switch (instr.op) {
    case BytecodeOp::PushConstNumber:
        return constant(chunk_.numberConstants[instr.a]);
    case BytecodeOp::PushConstValue:
        return chunk_.constants[instr.a].isRealNumber() && constant(chunk_.constants[instr.a].numberRaw());
    case BytecodeOp::PushVarNumber:
    case BytecodeOp::PushVarValue:
        out = {plan_.promotedVariable(instr), 0, end};
        return out.variable >= 0;
    case BytecodeOp::MathOp:
        if (instr.b != static_cast<uint32_t>(BytecodeMathOp::NanToZero)) return false;
        [[fallthrough]];
    case BytecodeOp::ConvertNumberToValue:
    case BytecodeOp::ConvertValueToNumber:
        return end > 0 && !analysis_.isBlockStart(end) && parseIndexTerm(end - 1, depth + 1, out);
    case BytecodeOp::CallNativeNumber: {
        const NativeShape shape = plan_.nativeShape(instr);
        if ((shape != NativeShape::Add && shape != NativeShape::Subtract) || end == 0 || analysis_.isBlockStart(end)) return false;
        IndexTerm left, right;
        if (!parseIndexTerm(end - 1, depth + 1, right) || right.start == 0 || analysis_.isBlockStart(right.start) || !parseIndexTerm(right.start - 1, depth + 1, left)) return false;
        if (right.variable >= 0 && (left.variable >= 0 || shape == NativeShape::Subtract)) return false;
        out.variable = std::max(left.variable, right.variable);
        out.offset = shape == NativeShape::Add ? left.offset + right.offset : left.offset - right.offset;
        out.start = left.start;
        return std::fabs(static_cast<double>(out.offset)) < limit;
    }
    default:
        return false;
    }
}

bool Emitter::wholeIndexAt(BytecodeIndex user, int64_t &offset) const {
    if (!shadowSupported || active_ == nullptr || active_->shadowSlot < 0) return false;
    IndexTerm term;
    if (!parseIndex(user, term)) return false;
    if (static_cast<size_t>(term.variable) >= promotedIndex_.size() || promotedIndex_[term.variable] < 0 || variableSlot(promoted(static_cast<BytecodeIndex>(term.variable))) != static_cast<uint32_t>(active_->shadowSlot)) return false;
    offset = term.offset;
    return true;
}

void Emitter::emitListItemAddress(uint32_t slot, const Operand &index, std::vector<lir::Jump *> &slow) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    if (index.wholeIndex) {
        if (!index.slowIsEmpty) {
            lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::S1, 0, lir::IMM, static_cast<lir::Word>(index.indexOffset - 1));
        } else {
            lir::emitOp2(c_, lir::SUB | lir::SET_OVERFLOW, lir::R2, 0, lir::S1, 0, lir::IMM, 1);
            lir::Jump *notWhole = lir::emitJump(c_, lir::OVERFLOW_SET);
            if (index.indexOffset != 0) lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, static_cast<lir::Word>(index.indexOffset));
            lir::Label *check = lir::emitLabel(c_);
            addCold([this, notWhole, check, index]() {
                lir::setLabel(notWhole, lir::emitLabel(c_));
                loadOperand(lir::FR0, index);
                lir::emitFOp1(c_, lir::CONV_SW_FROM_F64, lir::R2, 0, lir::FR0, 0);
                lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, 1);
                lir::setLabel(lir::emitJump(c_, lir::JUMP), check);
            });
        }
    } else {
        loadOperand(lir::FR0, index);
        lir::emitFOp1(c_, lir::CONV_SW_FROM_F64, lir::R2, 0, lir::FR0, 0);
        lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, 1);
    }
    ListHome home;
    const bool hoisted = hoistedList(slot, home);
    if (hoisted) slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, home.count, home.countOffset));
    else slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, lir::IMM, static_cast<lir::Word>(BYTECODE_MAX_LIST_ITEMS)));
    if (static_cast<lir::Word>(layout.valueSize) == (static_cast<lir::Word>(1) << layout.valueShift)) lir::emitOp2(c_, lir::SHL, lir::R2, 0, lir::R2, 0, lir::IMM, layout.valueShift);
    else lir::emitOp2(c_, lir::MUL, lir::R2, 0, lir::R2, 0, lir::IMM, layout.valueSize);
    if (hoisted) {
        lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R2, 0, home.base, home.baseOffset);
        return;
    }
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, lists));
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::R0), static_cast<lir::Word>(slot) * static_cast<lir::Word>(sizeof(void *)));
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), layout.items);
    lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R1, 0, lir::R2, 0);
    slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R1, 0, lir::MEM1(lir::R0), layout.items + static_cast<lir::Word>(sizeof(void *))));
}

bool Emitter::emitInlineListItem(const ListOpDescriptor &op, const std::vector<lir::Jump *> &notPlain, void *helper, const Operand &index, bool indexNotStored, bool carry) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    if (!layout.ok) {
        for (lir::Jump *jump : notPlain)
            lir::setLabel(jump, lir::emitLabel(c_));
        return false;
    }
    if (helper == nullptr) helper = reinterpret_cast<void *>(&Runtime::jitListItem);
    const uint32_t out = valueSlot(op.indexPosition);
    std::vector<lir::Jump *> slow = notPlain;
    emitListItemAddress(op.list, index, slow);

    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    const bool combined = layout.flags == layout.tag + 1;
    lir::Jump *flagged;
    if (carry) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        flagged = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag);
    } else if (combined) {
        lir::emitOp1(c_, lir::MOV_U16, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        flagged = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, little ? layout.numberTag : layout.numberTag << 8);
    } else {
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.flags);
        flagged = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0);
    }
    lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
    if (!carry) {
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[op.indexPosition]), lir::IMM, 1);
        storeF(out, lir::FR0);
    }
    lir::Label *done = lir::emitLabel(c_);

    addCold([this, slow, flagged, done, &op, out, layout, helper, index, indexNotStored, combined, carry]() {
        const auto storeIndex = [&]() {
            if (!indexNotStored) return;
            loadOperand(lir::FR0, index);
            storeF(out, lir::FR0);
        };
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        storeIndex();
        callListHelper(helper, const_cast<ListOpDescriptor &>(op), LIR_ARGS2V(P, P));
        loadF(lir::FR0, out);
        lir::Jump *back = lir::emitJump(c_, lir::JUMP);
        lir::setLabel(back, done);

        lir::setLabel(flagged, lir::emitLabel(c_));
        if (carry) {
            lir::setLabel(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.stringTag), here);
            lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
            callPureHelper(reinterpret_cast<void *>(&Runtime::jitStringIdNumber), LIR_ARGS1(F64, W));
            lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
            return;
        }
        if (combined) {
            lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
            lir::setLabel(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag), here);
        }
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[op.indexPosition]));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R0), layout.tag);
        lir::Jump *notString = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.stringTag);
        lir::emitOp1(c_, lir::MOV_U32, lir::R2, 0, lir::MEM1(lir::R0), layout.number);
        lir::Jump *pooled = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0);
        lir::setLabel(notString, lir::emitLabel(c_));
        lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.flags);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), layout.flags, lir::R2, 0);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), layout.tag, lir::IMM, layout.numberTag);
        lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R0), layout.number, lir::FR0, 0);
        lir::Jump *otherFlags = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.typedFlags);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[op.indexPosition]), lir::IMM, 2);
        lir::Jump *marked = lir::emitJump(c_, lir::JUMP);
        lir::setLabel(otherFlags, lir::emitLabel(c_));
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[op.indexPosition]), lir::IMM, 0);
        lir::setLabel(marked, lir::emitLabel(c_));
        storeF(out, lir::FR0);
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
        lir::setLabel(pooled, lir::emitLabel(c_));
        storeIndex();
        callListHelper(helper, const_cast<ListOpDescriptor &>(op), LIR_ARGS2V(P, P));
        loadF(lir::FR0, out);
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
    return true;
}

bool Emitter::emitInlineListLength(ListOpDescriptor &op) {
    if (!Runtime::listLayout().ok) return false;
    if (ListHome home; hoistedList(op.list, home)) {
        const bool stored = home.count == lir::MEM1(lir::S0);
        if (stored) lir::emitOp1(c_, lir::MOV, lir::R2, 0, home.count, home.countOffset);
        lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, lir::FR0, 0, stored ? lir::R2 : home.count, 0);
        return true;
    }
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, lists));
    lir::Jump *none = lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::R0), static_cast<lir::Word>(op.list) * static_cast<lir::Word>(sizeof(void *)));
    lir::Jump *missing = lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0);
    emitListExtent(lir::R1, lir::R2);
    lir::emitFOp1(c_, lir::CONV_F64_FROM_SW, lir::FR0, 0, lir::R2, 0);
    lir::Label *done = lir::emitLabel(c_);
    addCold([this, none, missing, done, &op]() {
        lir::Label *here = lir::emitLabel(c_);
        lir::setLabel(none, here);
        lir::setLabel(missing, here);
        callListHelper(reinterpret_cast<void *>(&Runtime::jitListLength), op, LIR_ARGS2(F64, P, P));
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
    return true;
}

bool Emitter::emitInlineListReplace(const ListOpDescriptor &op, const AbsValue &item, const Operand &index) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const bool variable = item.kind == ValueEntry::VarValue && item.constant < code_.promoted.size();
    const bool temporary = item.kind == ValueEntry::Temp;
    const bool typedConstant = item.kind == ValueEntry::Constant && item.constant < chunk_.constants.size() && chunk_.constants[item.constant].isStringTyped() && !chunk_.constants[item.constant].isString();
    if (!layout.ok || (item.kind != ValueEntry::Number && !typedConstant && !variable && !temporary)) return false;
    std::vector<lir::Jump *> slow;
    emitListItemAddress(op.list, index, slow);
    if (variable) {
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), dirtyOffset(item.constant));
        lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, Dirty::RawNumber);
        slow.push_back(lir::emitCmp(c_, lir::GREATER, lir::R2, 0, lir::IMM, 1));
    }
    if (temporary) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[op.itemPosition]));
        lir::Jump *lazy = lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[op.itemPosition]));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R0), layout.tag);
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R0), layout.flags);
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0));
        lir::setLabel(lazy, lir::emitLabel(c_));
    }

    lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R1), layout.tag);
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, layout.stringTag));
    loadF(lir::FR2, valueSlot(op.itemPosition));
    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    if (layout.flags == layout.tag + 1) {
        const lir::Word flags = typedConstant ? layout.typedFlags : 0;
        lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::IMM, little ? (layout.numberTag | (flags << 8)) : ((layout.numberTag << 8) | flags));
    } else {
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.tag, lir::IMM, layout.numberTag);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.flags, lir::IMM, typedConstant ? layout.typedFlags : 0);
    }
    lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R1), layout.number, lir::FR2, 0);
    lir::Label *done = lir::emitLabel(c_);

    addCold([this, slow, done, &op]() {
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        callListHelper(reinterpret_cast<void *>(&Runtime::jitListReplace), const_cast<ListOpDescriptor &>(op), LIR_ARGS2V(P, P));
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
    return true;
}

bool Emitter::emitInlineListAdd(const ListOpDescriptor &op, const AbsValue &item) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const bool isBoolean = item.kind == ValueEntry::Boolean;
    const bool variable = item.kind == ValueEntry::VarValue && item.constant < code_.promoted.size();
    const bool temporary = item.kind == ValueEntry::Temp;
    const bool typedConstant = item.kind == ValueEntry::Constant && item.constant < chunk_.constants.size() && chunk_.constants[item.constant].isStringTyped() && !chunk_.constants[item.constant].isString();
    if (!layout.ok || (item.kind != ValueEntry::Number && !isBoolean && !typedConstant && !variable && !temporary)) return false;
    std::vector<lir::Jump *> slow;
    if (variable) {
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), dirtyOffset(item.constant));
        lir::emitOp2(c_, lir::SUB, lir::R2, 0, lir::R2, 0, lir::IMM, Dirty::RawNumber);
        slow.push_back(lir::emitCmp(c_, lir::GREATER, lir::R2, 0, lir::IMM, 1));
    }
    if (temporary) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[op.itemPosition]));
        lir::Jump *lazy = lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[op.itemPosition]));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R0), layout.tag);
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, layout.numberTag));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R0), layout.flags);
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 0));
        lir::setLabel(lazy, lir::emitLabel(c_));
    }

    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), offsetof(Context, lists));
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::R0), static_cast<lir::Word>(op.list) * static_cast<lir::Word>(sizeof(void *)));
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    const lir::Word pointer = static_cast<lir::Word>(sizeof(void *));
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), layout.items + pointer);
    slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R1, 0, lir::MEM1(lir::R0), layout.items + 2 * pointer));
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R0), layout.items);
    lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, static_cast<lir::Word>(BYTECODE_MAX_LIST_ITEMS) * layout.valueSize);
    slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R1, 0, lir::R2, 0));

    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    if (isBoolean) {
        if (wide) {
            loadW(lir::R2, valueSlot(op.itemPosition));
        } else {
            lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), highWord(slotOffset(valueSlot(op.itemPosition))));
            lir::emitOp2(c_, lir::OR, lir::R2, 0, lir::R2, 0, lir::MEM1(lir::S0), lowWord(slotOffset(valueSlot(op.itemPosition))));
        }
        lir::emitOp2U(c_, lir::SUB | lir::SET_Z, lir::R2, 0, lir::IMM, 0);
        lir::emitOpFlags(c_, lir::MOV, lir::R2, 0, lir::NOT_EQUAL);
        if (layout.flags == layout.tag + 1) {
            lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::IMM, little ? layout.booleanTag : (layout.booleanTag << 8));
        } else {
            lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.tag, lir::IMM, layout.booleanTag);
            lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.flags, lir::IMM, 0);
        }
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R1), layout.number, lir::IMM, 0);
        if (!wide) {
            lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R1), layout.number + static_cast<lir::Word>(sizeof(lir::Word)), lir::IMM, 0);
        }
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.number, lir::R2, 0);
    } else {
        loadF(lir::FR2, valueSlot(op.itemPosition));
        if (layout.flags == layout.tag + 1) {
            const lir::Word flags = typedConstant ? layout.typedFlags : 0;
            lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::IMM, little ? (layout.numberTag | (flags << 8)) : ((layout.numberTag << 8) | flags));
        } else {
            lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.tag, lir::IMM, layout.numberTag);
            lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), layout.flags, lir::IMM, typedConstant ? layout.typedFlags : 0);
        }
        lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R1), layout.number, lir::FR2, 0);
    }
    lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R1, 0, lir::IMM, layout.valueSize);
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), layout.items + pointer, lir::R1, 0);
    lir::Label *done = lir::emitLabel(c_);

    addCold([this, slow, done, &op]() {
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        callListHelper(reinterpret_cast<void *>(&Runtime::jitListAdd), const_cast<ListOpDescriptor &>(op), LIR_ARGS2V(P, P));
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
    return true;
}

} // namespace BytecodeJitInternal

#endif
