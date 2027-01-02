#ifdef SE_JIT

#include "jit_emitter.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace BytecodeJitInternal {

lir::Word Emitter::typedNumberTag() {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    return little ? (layout.numberTag | (layout.typedFlags << 8)) : ((layout.numberTag << 8) | layout.typedFlags);
}

void Emitter::emitMarkShadow(uint32_t k) {
    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    const uint32_t byte = (k >> 6) * 8 + (little ? (k & 63) >> 3 : 7 - ((k & 63) >> 3));
    const lir::Word at = static_cast<lir::Word>(offsetof(Context, shadowUsed) + byte);
    lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::S0), at);
    lir::emitOp2(c_, lir::OR, lir::R0, 0, lir::R0, 0, lir::IMM, lir::Word(1) << (k & 7));
    lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::S0), at, lir::R0, 0);
}

void Emitter::emitShadowStored(uint32_t k, bool number) {
    lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, numericTagged) + k), lir::IMM, number ? 1 : 0);
    lir::emitOp1(c_, lir::MOV32, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::textVariables[k].key), lir::IMM, 0);
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::Shadow);
}

// Stores FR0 as a number that came from text. R2 holds the tag and flags if tagLoaded.
void Emitter::emitStoreTextNumber(uint32_t k, bool tagLoaded, std::vector<lir::Jump *> &slow) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    slow.push_back(lir::emitFCmp(c_, lir::UNORDERED, lir::FR0, 0, lir::FR0, 0));
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::shadowValues[k]));
    lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.tag);
    lir::Jump *notText = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag);
    lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0));
    lir::setLabel(notText, lir::emitLabel(c_));
    if (tagLoaded) lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::R2, 0);
    else lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::IMM, typedNumberTag());
    lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R1), layout.number, lir::FR0, 0);
    storeF(variableSlot(k), lir::FR0);
    emitShadowStored(k, true);
}

void Emitter::emitMoveText(uint32_t k, uint32_t position, std::vector<lir::Jump *> &slow) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[position]));
    lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.tag);
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag));
    if (code_.strictNaN[k]) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.flags);
        lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, layout.numericMask);
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.nonNumericFlags));
    }
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::shadowValues[k]));
    lir::emitOp1(c_, lir::MOV_U16, lir::R0, 0, lir::MEM1(lir::R1), layout.tag);
    lir::emitOp1(c_, lir::MOV_U16, lir::R3, 0, lir::MEM1(lir::R2), layout.tag);
    lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM1(lir::R1), layout.number);
    lir::emitFOp1(c_, lir::MOV_F64, lir::FR1, 0, lir::MEM1(lir::R2), layout.number);
    lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R2), layout.tag, lir::R0, 0);
    lir::emitOp1(c_, lir::MOV_U16, lir::MEM1(lir::R1), layout.tag, lir::R3, 0);
    lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R2), layout.number, lir::FR0, 0);
    lir::emitFOp1(c_, lir::MOV_F64, lir::MEM1(lir::R1), layout.number, lir::FR1, 0);
    loadF(lir::FR0, valueSlot(position));
    nanToZero(lir::FR0);
    storeF(variableSlot(k), lir::FR0);
    emitMarkShadow(k);
    emitShadowStored(k, false);
}

void Emitter::emitStoreBoxed(const AbsValue &source, const ShadowDescriptor &shadow, BytecodeIndex next) {
    const Runtime::ListLayout &layout = Runtime::listLayout();
    const uint32_t k = shadow.variable, position = shadow.position;
    const bool fast = layout.ok && layout.flags == layout.tag + 1;
    const bool variable = source.kind == ValueEntry::VarValue && source.constant < code_.promoted.size();
    const bool argument = fast && source.kind == ValueEntry::Argument && source.constant < Runtime::maxTypedArguments;
    const bool temporary = source.kind == ValueEntry::Temp;

    const auto callStore = [this, k, position, &shadow]() {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::S0, 0);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&shadow));
        callHelper(reinterpret_cast<void *>(&Runtime::jitStoreShadow), LIR_ARGS2V(P, P));
        loadF(lir::FR0, valueSlot(position));
        nanToZero(lir::FR0);
        storeF(variableSlot(k), lir::FR0);
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::Shadow);
    };
    const auto storePlain = [&](uint32_t from) {
        loadF(lir::FR0, from);
        storeF(variableSlot(k), lir::FR0);
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::ValueNumber);
        guardNanWrite(lir::FR0, next, k);
    };
    const auto argumentBit = [this, bit = static_cast<lir::Word>(argument ? 1u << source.constant : 0)](size_t mask) {
        lir::emitOp1(c_, lir::MOV_U32, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(mask));
        lir::emitOp2(c_, lir::AND, lir::R2, 0, lir::R2, 0, lir::IMM, bit);
        return lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0);
    };

    lir::Jump *boxed;
    if (variable) {
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), dirtyOffset(source.constant));
        boxed = lir::emitCmp(c_, lir::SIG_LESS, lir::R0, 0, lir::IMM, Dirty::RawNumber);
        moveF(variableSlot(k), variableSlot(source.constant));
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::S0), dirtyOffset(k), lir::R0, 0);
    } else if (temporary) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[position]));
        boxed = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 1);
        storePlain(valueSlot(position));
    } else if (argument) {
        boxed = argumentBit(offsetof(Context, argPlain));
        storePlain(valueSlot(source.constant));
    } else {
        callStore();
        return;
    }

    lir::Label *done = lir::emitLabel(c_);
    addCold([this, boxed, done, source, k, position, fast, variable, temporary, callStore, argumentBit]() {
        const Runtime::ListLayout &layout = Runtime::listLayout();
        std::vector<lir::Jump *> slow;
        lir::setLabel(boxed, lir::emitLabel(c_));
        if (fast && variable) {
            const uint32_t from = source.constant;
            slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, Dirty::String));
            lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, numericTagged) + from));
            slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 1));
            lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::IMM, typedNumberTag());
            lir::Jump *untouched = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, Dirty::Shadow);
            lir::emitOp1(c_, lir::MOV_U16, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::shadowValues[from]) + layout.tag);
            lir::setLabel(untouched, lir::emitLabel(c_));
            loadF(lir::FR0, variableSlot(from));
            emitStoreTextNumber(k, true, slow);
            lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
        } else if (fast && temporary) {
            lir::Jump *notNumber = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R2, 0, lir::IMM, 2);
            loadF(lir::FR0, valueSlot(position));
            emitStoreTextNumber(k, false, slow);
            lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
            lir::setLabel(notNumber, lir::emitLabel(c_));
            emitMoveText(k, position, slow);
            lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
        } else if (fast) {
            slow.push_back(argumentBit(offsetof(Context, argNumbers)));
            loadF(lir::FR0, valueSlot(source.constant));
            emitStoreTextNumber(k, false, slow);
            lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
        }
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        if (variable) {
            loadF(lir::FR0, variableSlot(source.constant));
            storeF(valueSlot(position), lir::FR0);
        }
        callStore();
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
}

} // namespace BytecodeJitInternal

#endif
