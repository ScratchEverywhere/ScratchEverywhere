#ifdef SE_JIT

#include "conversions.hpp"
#include "jit_emitter.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include "math.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace BytecodeJitInternal {

bool Emitter::emitInlineAppend(StringOp &op) {
    const Runtime::StringLayout &layout = Runtime::stringLayout();
    if (!wide || !layout.ok || op.a.kind != StrEntry::Const || op.a.constant >= chunk_.stringConstants.size() || op.variable >= maxPromoted) return false;
    const std::string &literal = chunk_.stringConstants[op.a.constant];
    if (literal.empty() || literal.size() > 7 || literal[0] == '\xED') return false;

    const uint16_t endianProbe = 1;
    const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
    uint64_t bits = 0;
    for (size_t i = 0; i < literal.size(); i++) {
        const uint64_t byte = static_cast<unsigned char>(literal[i]);
        bits |= little ? byte << (8 * i) : byte << (8 * (7 - i));
    }

    const uint32_t k = op.variable;
    std::vector<lir::Jump *> slow;
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::String));
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::textVariables[k]));
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), layout.size);
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R1, 0, lir::IMM, 0));
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R0), layout.pointer);
    lir::emitOp2(c_, lir::ADD, lir::R3, 0, lir::R0, 0, lir::IMM, layout.buffer);
    lir::emitOp1(c_, lir::MOV, lir::R4, 0, lir::IMM, layout.smallCapacity);
    lir::Jump *inBuffer = lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::R3, 0);
    lir::emitOp1(c_, lir::MOV, lir::R4, 0, lir::MEM1(lir::R0), layout.capacity);
    lir::setLabel(inBuffer, lir::emitLabel(c_));
    lir::emitOp2(c_, lir::ADD, lir::R3, 0, lir::R1, 0, lir::IMM, 7);
    slow.push_back(lir::emitCmp(c_, lir::GREATER, lir::R3, 0, lir::R4, 0));
    lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::R1, 0);
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R2), 0, lir::IMM, static_cast<lir::Word>(bits));
    lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R1, 0, lir::IMM, static_cast<lir::Word>(literal.size()));
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), layout.size, lir::R1, 0);
    lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, key), lir::IMM, 0);
    bool asciiLiteral = true;
    for (const unsigned char byte : literal)
        asciiLiteral &= byte < 0x80;
    if (!asciiLiteral) lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, ascii), lir::IMM, 0);
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, letter), lir::IMM, -1);
    lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, numberValid), lir::IMM, 0);
    emitColdStringOp(op, std::move(slow));
    return true;
}

bool Emitter::emitStoreText(StringOp &op) {
    const Runtime::StringLayout &layout = Runtime::stringLayout();
    if (op.variable >= maxPromoted || (!layout.ok && !layout.sizeInLastByte)) return false;
    const bool letter = op.a.kind == StrEntry::Letter;
    if (!letter && (op.a.kind != StrEntry::Const || op.a.constant >= chunk_.stringConstants.size() || chunk_.stringConstants[op.a.constant].size() > 7)) return false;

    struct LetterFacts {
        std::array<uint32_t, noLetter> keys{};
        std::array<uint8_t, noLetter> lower{};
    };
    static const LetterFacts facts = [] {
        LetterFacts all;
        for (int c = 0; c < noLetter; c++) {
            const char text = static_cast<char>(c);
            all.keys[c] = Math::textKey(std::string_view(&text, 1));
            all.lower[c] = static_cast<uint8_t>(Runtime::singleLetter(std::string_view(&text, 1)));
        }
        return all;
    }();
    using Runtime::TextVariable;
    const lir::Opnd field = lir::MEM1(lir::R0);
    const uint32_t k = op.variable;
    const size_t size = letter ? 1 : chunk_.stringConstants[op.a.constant].size();
    std::vector<lir::Jump *> slow;
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::String));
    if (letter) {
        lir::emitOp1(c_, lir::MOV_U32, lir::R1, 0, lir::MEM1(lir::S0), letterOffset(op.aPosition));
        slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R1, 0, lir::IMM, noLetter));
    }
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::textVariables[k]));
    lir::Int at = lir::R0;
    if (layout.sizeInLastByte) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM1(lir::R0), 23);
        slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, lir::IMM, 0x80));
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), 23, lir::IMM, static_cast<lir::Word>(size));
    } else {
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R0), layout.pointer);
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), layout.size, lir::IMM, static_cast<lir::Word>(size));
        at = lir::R2;
    }
    if (letter) {
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(at), 0, lir::R1, 0);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(at), 1, lir::IMM, 0);
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::IMM, reinterpret_cast<lir::Word>(facts.keys.data()));
        lir::emitOp1(c_, lir::MOV_U32, lir::R2, 0, lir::MEM2(lir::R2, lir::R1), 2);
        lir::emitOp1(c_, lir::MOV32, field, offsetof(TextVariable, key), lir::R2, 0);
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::IMM, reinterpret_cast<lir::Word>(facts.lower.data()));
        lir::emitOp1(c_, lir::MOV_U8, lir::R2, 0, lir::MEM2(lir::R2, lir::R1), 0);
        lir::emitOp1(c_, lir::MOV, field, offsetof(TextVariable, letter), lir::R2, 0);
        lir::emitOp1(c_, lir::MOV_U8, field, offsetof(TextVariable, ascii), lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV_U8, field, offsetof(TextVariable, numberValid), lir::IMM, 0);
    } else {
        const std::string &text = chunk_.stringConstants[op.a.constant];
        lir::Word words[8 / sizeof(lir::Word)] = {};
        std::memcpy(words, text.data(), text.size());
        for (size_t i = 0; i * sizeof(lir::Word) <= text.size(); i++)
            lir::emitOp1(c_, lir::MOV, lir::MEM1(at), static_cast<lir::Word>(i * sizeof(lir::Word)), lir::IMM, words[i]);
        bool ascii = true;
        for (const unsigned char byte : text)
            ascii &= byte < 0x80;
        const double number = Conversions::stringToNumber(text);
        lir::emitOp1(c_, lir::MOV32, field, offsetof(TextVariable, key), lir::IMM, static_cast<int32_t>(Math::textKey(text)));
        lir::emitOp1(c_, lir::MOV, field, offsetof(TextVariable, letter), lir::IMM, Runtime::singleLetter(text));
        lir::emitOp1(c_, lir::MOV_U8, field, offsetof(TextVariable, ascii), lir::IMM, ascii ? 1 : 0);
        lir::emitOp1(c_, lir::MOV_U8, field, offsetof(TextVariable, numberValid), lir::IMM, 1);
        storeImmF(variableSlot(k), number == number ? number : 0.0);
    }
    emitColdStringOp(op, std::move(slow));
    return true;
}

void Emitter::emitPoolEntry() {
    static const StringPool::KeyLayout keys = StringPool::keyLayout();
    lir::emitOp2(c_, lir::LSHR, lir::R1, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(keys.chunkBits));
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM0(), reinterpret_cast<lir::Word>(keys.directory));
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM2(lir::R2, lir::R1), lir::WORD_SHIFT);
    lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, (lir::Word(1) << keys.chunkBits) - 1);
    lir::emitOp2(c_, lir::MUL, lir::R0, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(keys.entrySize));
    lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::R0, 0);
}

void Emitter::emitLetterAt(uint32_t numberIn, uint32_t outPosition, std::vector<lir::Jump *> &slow) {
    loadF(lir::FR0, numberIn);
    lir::emitFOp1(c_, lir::CONV_SW_FROM_F64, lir::R0, 0, lir::FR0, 0);
    lir::emitOp2(c_, lir::SUB, lir::R0, 0, lir::R0, 0, lir::IMM, 1);
    slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R0, 0, lir::R1, 0));
    lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM2(lir::R2, lir::R0), 0);
    lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::S0), letterOffset(outPosition), lir::R0, 0);
}

void Emitter::emitLetterOfPooled(uint32_t numberIn, uint32_t outPosition, std::vector<lir::Jump *> &slow) {
    static const StringPool::KeyLayout keys = StringPool::keyLayout();
    const Runtime::ListLayout &layout = Runtime::listLayout();
    lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM1(lir::R1), layout.tag);
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, layout.stringTag));
    lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::R1), layout.number);
    emitPoolEntry();
    lir::emitOp1(c_, lir::MOV_U32, lir::R1, 0, lir::MEM1(lir::R2), static_cast<lir::Word>(keys.letterCount));
    lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R2), static_cast<lir::Word>(keys.letters));
    emitLetterAt(numberIn, outPosition, slow);
}

void Emitter::emitLetter(StringOp &op) {
    const bool pooled = Runtime::listLayout().ok;
    std::vector<lir::Jump *> slow;
    if (op.kind == StringOp::LetterOf && op.value.kind == ValueEntry::Argument && op.value.constant < Runtime::maxTypedArguments) {
        lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argTexts)));
        lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(1u << op.value.constant));
        slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
        lir::emitOp1(c_, lir::MOV_U32, lir::R1, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argLetterCounts) + op.value.constant * sizeof(uint32_t)));
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argLetters) + op.value.constant * sizeof(const char *)));
        emitLetterAt(op.numberIn, op.outPosition, slow);
    } else if (op.kind == StringOp::LetterOf && op.value.kind == ValueEntry::Temp && pooled) {
        lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::tempLazy[op.valuePosition]));
        slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, 0));
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::temps[op.valuePosition]));
        emitLetterOfPooled(op.numberIn, op.outPosition, slow);
    } else if (op.kind == StringOp::LetterOfVariable && op.variable < maxPromoted && pooled) {
        const uint32_t k = op.variable;
        const Runtime::StringLayout &layout = Runtime::stringLayout();
        lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::MEM1(lir::S0), dirtyOffset(k));
        lir::Jump *notShadow = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, Dirty::Shadow);
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::shadowValues[k]));
        emitLetterOfPooled(op.numberIn, op.outPosition, slow);
        if (layout.ok) {
            lir::Jump *read = lir::emitJump(c_, lir::JUMP);
            lir::setLabel(notShadow, lir::emitLabel(c_));
            slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R0, 0, lir::IMM, Dirty::String));
            lir::emitOp1(c_, lir::MOV_U8, lir::R1, 0, lir::MEM0(), reinterpret_cast<lir::Word>(&Runtime::textVariables[k].ascii));
            slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::R1, 0, lir::IMM, 1));
            lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::textVariables[k]));
            lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), layout.size);
            lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R0), layout.pointer);
            emitLetterAt(op.numberIn, op.outPosition, slow);
            lir::setLabel(read, lir::emitLabel(c_));
        } else {
            slow.push_back(notShadow);
        }
    } else {
        callStringOp(op);
        return;
    }
    emitColdStringOp(op, std::move(slow));
}

bool Emitter::emitLetterTable(StringOp &op) {
    const bool letterFirst = op.a.kind == StrEntry::Letter;
    const StrEntry &letter = letterFirst ? op.a : op.b, &constant = letterFirst ? op.b : op.a;
    if (letter.kind != StrEntry::Letter || constant.kind != StrEntry::Const) return false;
    const uint8_t *&table = letterTables_[{constant.constant, op.kind == StringOp::Contains ? -1 : static_cast<int>(op.compare), letterFirst}];
    if (table == nullptr) {
        auto &results = code_.letterTables.emplace_back();
        const std::string &text = chunk_.stringConstants[constant.constant];
        for (int32_t c = 0; c <= noLetter; c++) {
            const std::string one(c < noLetter ? 1 : 0, static_cast<char>(c));
            const std::string &a = letterFirst ? one : text, &b = letterFirst ? text : one;
            results[c] = (op.kind == StringOp::Contains ? Math::containsCaseInsensitive(a, b) : Value::compareStrings(static_cast<int>(op.compare), a, b)) ? 1 : 0;
        }
        table = results.data();
    }
    lir::emitOp1(c_, lir::MOV_S32, lir::R0, 0, lir::MEM1(lir::S0), letterOffset(letterFirst ? op.aPosition : op.bPosition));
    lir::Jump *slow = lir::emitCmp(c_, lir::SIG_LESS, lir::R0, 0, lir::IMM, 0);
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(table));
    lir::emitOp1(c_, lir::MOV_U8, lir::R0, 0, lir::MEM2(lir::R1, lir::R0), 0);
    storeW(op.numberOut, lir::R0);
    emitColdStringOp(op, {slow});
    return true;
}

void Emitter::emitContains(StringOp &op) {
    op.kind = StringOp::Contains;
    if (emitLetterTable(op)) return;
    if (op.b.kind != StrEntry::Letter || op.a.kind != StrEntry::ValueRef || op.a.valueKind != ValueEntry::Argument || op.a.constant >= Runtime::maxTypedArguments) {
        callStringOp(op);
        return;
    }
    std::vector<lir::Jump *> slow;
    lir::emitOp1(c_, lir::MOV_U32, lir::R0, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argTexts)));
    lir::emitOp1(c_, lir::MOV_U32, lir::R1, 0, lir::MEM1(lir::S0), static_cast<lir::Word>(offsetof(Context, argLetterSetsKnown)));
    lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::R1, 0);
    lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, static_cast<lir::Word>(1u << op.a.constant));
    slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R0, 0, lir::IMM, 0));
    lir::emitOp1(c_, lir::MOV_S32, lir::R0, 0, lir::MEM1(lir::S0), letterOffset(op.bPosition));
    slow.push_back(lir::emitCmp(c_, lir::SIG_LESS, lir::R0, 0, lir::IMM, 0));
    lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::S0, 0, lir::IMM, static_cast<lir::Word>(offsetof(Context, argLetterSets) + op.a.constant * sizeof(Context::argLetterSets[0])));
    lir::emitOp2(c_, lir::LSHR, lir::R1, 0, lir::R0, 0, lir::IMM, 5);
    lir::emitOp1(c_, lir::MOV_U32, lir::R1, 0, lir::MEM2(lir::R2, lir::R1), 2);
    lir::emitOp2(c_, lir::AND, lir::R0, 0, lir::R0, 0, lir::IMM, 31);
    lir::emitOp2(c_, lir::LSHR, lir::R1, 0, lir::R1, 0, lir::R0, 0);
    lir::emitOp2(c_, lir::AND, lir::R1, 0, lir::R1, 0, lir::IMM, 1);
    storeW(op.numberOut, lir::R1);
    emitColdStringOp(op, std::move(slow));
}

void Emitter::emitStringToNumber(StringOp &op) {
    if (op.a.kind != StrEntry::Letter) {
        callStringOp(op);
        return;
    }
    static const std::array<double, noLetter + 1> numbers = [] {
        std::array<double, noLetter + 1> digits{};
        for (int c = '0'; c <= '9'; c++)
            digits[c] = c - '0';
        return digits;
    }();
    lir::emitOp1(c_, lir::MOV_S32, lir::R0, 0, lir::MEM1(lir::S0), letterOffset(op.aPosition));
    lir::Jump *slow = lir::emitCmp(c_, lir::SIG_LESS, lir::R0, 0, lir::IMM, 0);
    lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::IMM, reinterpret_cast<lir::Word>(numbers.data()));
    lir::emitFOp1(c_, lir::MOV_F64, lir::FR0, 0, lir::MEM2(lir::R1, lir::R0), 3);
    storeF(op.numberOut, lir::FR0);
    emitColdStringOp(op, {slow});
}

bool Emitter::emitLetterAppend(StringOp &op) {
    const Runtime::StringLayout &layout = Runtime::stringLayout();
    if (op.a.kind != StrEntry::Letter || op.variable >= maxPromoted || (!layout.ok && !layout.sizeInLastByte)) return false;
    const uint32_t k = op.variable;
    std::vector<lir::Jump *> slow;
    const auto put = [this]() {
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), 0, lir::R4, 0);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R1), 1, lir::IMM, 0);
    };
    slow.push_back(lir::emitCmp(c_, lir::NOT_EQUAL, lir::MEM1(lir::S0), dirtyOffset(k), lir::IMM, Dirty::String));
    lir::emitOp1(c_, lir::MOV_U32, lir::R4, 0, lir::MEM1(lir::S0), letterOffset(op.aPosition));
    slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R4, 0, lir::IMM, noLetter));
    lir::emitOp1(c_, lir::MOV, lir::R0, 0, lir::IMM, reinterpret_cast<lir::Word>(&Runtime::textVariables[k]));
    if (layout.sizeInLastByte) {
        lir::emitOp1(c_, lir::MOV, lir::R3, 0, lir::MEM1(lir::R0), 16);
        lir::Jump *large = lir::emitCmp(c_, lir::SIG_LESS, lir::R3, 0, lir::IMM, 0);
        lir::emitOp2(c_, lir::LSHR, lir::R2, 0, lir::R3, 0, lir::IMM, 56);
        slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, lir::IMM, 22));
        lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R0, 0, lir::R2, 0);
        put();
        lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), 23, lir::R2, 0);
        lir::Jump *appended = lir::emitJump(c_, lir::JUMP);
        lir::setLabel(large, lir::emitLabel(c_));
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R0), 8);
        slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), 0);
        lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R1, 0, lir::R2, 0);
        lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, 1);
        lir::emitOp2(c_, lir::SHL, lir::R3, 0, lir::R3, 0, lir::IMM, 1);
        lir::emitOp2(c_, lir::LSHR, lir::R3, 0, lir::R3, 0, lir::IMM, 1);
        slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, lir::R3, 0));
        put();
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), 8, lir::R2, 0);
        lir::setLabel(appended, lir::emitLabel(c_));
    } else {
        lir::emitOp1(c_, lir::MOV, lir::R2, 0, lir::MEM1(lir::R0), layout.size);
        slow.push_back(lir::emitCmp(c_, lir::EQUAL, lir::R2, 0, lir::IMM, 0));
        lir::emitOp1(c_, lir::MOV, lir::R1, 0, lir::MEM1(lir::R0), layout.pointer);
        lir::emitOp2(c_, lir::ADD, lir::R3, 0, lir::R0, 0, lir::IMM, layout.buffer);
        lir::Jump *outside = lir::emitCmp(c_, lir::NOT_EQUAL, lir::R1, 0, lir::R3, 0);
        slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, lir::IMM, layout.smallCapacity));
        lir::Jump *fits = lir::emitJump(c_, lir::JUMP);
        lir::setLabel(outside, lir::emitLabel(c_));
        slow.push_back(lir::emitCmp(c_, lir::GREATER_EQUAL, lir::R2, 0, lir::MEM1(lir::R0), layout.capacity));
        lir::setLabel(fits, lir::emitLabel(c_));
        lir::emitOp2(c_, lir::ADD, lir::R1, 0, lir::R1, 0, lir::R2, 0);
        put();
        lir::emitOp2(c_, lir::ADD, lir::R2, 0, lir::R2, 0, lir::IMM, 1);
        lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), layout.size, lir::R2, 0);
    }
    lir::emitOp1(c_, lir::MOV32, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, key), lir::IMM, 0);
    lir::emitOp1(c_, lir::MOV, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, letter), lir::IMM, -1);
    lir::emitOp1(c_, lir::MOV_U8, lir::MEM1(lir::R0), offsetof(Runtime::TextVariable, numberValid), lir::IMM, 0);
    emitColdStringOp(op, std::move(slow));
    return true;
}

void Emitter::emitColdStringOp(StringOp &op, std::vector<lir::Jump *> slow) {
    lir::Label *done = lir::emitLabel(c_);
    addCold([this, slow = std::move(slow), done, &op]() {
        lir::Label *here = lir::emitLabel(c_);
        for (lir::Jump *jump : slow)
            lir::setLabel(jump, here);
        callStringOp(op);
        lir::setLabel(lir::emitJump(c_, lir::JUMP), done);
    });
}

bool Emitter::canAbsorb(BytecodeIndex pc, BytecodeOp op) const {
    return pc < chunk_.instructions.size() && pc <= fusionEnd_ && chunk_.instructions[pc].op == op && plan_.supported[pc] && !analysis_.isBlockStart(pc) && plan_.entryOf[pc] < 0 && !fused_[pc] &&
           conditions_.find(pc) == conditions_.end();
}

void Emitter::emitTextResult(StringOp &op, StringOp::Kind number, BytecodeIndex conversion) {
    if (canAbsorb(conversion + 1, BytecodeOp::ConvertValueToNumber)) {
        op.kind = number;
        op.numberOut = numberSlot(state_.numbers++);
        maxNumbers_ = std::max(maxNumbers_, state_.numbers);
        if (op.kind == StringOp::StringToNumber) emitStringToNumber(op);
        else callStringOp(op);
        absorbedFrom_ = currentPc_ + 1;
        absorbedEnd_ = conversion + 2;
        return;
    }
    op.outPosition = static_cast<uint32_t>(state_.values.size());
    callStringOp(op);
    AbsValue v;
    v.kind = ValueEntry::Temp;
    state_.values.push_back(v);
    maxValues_ = std::max(maxValues_, op.outPosition + 1);
    absorbedFrom_ = currentPc_ + 1;
    absorbedEnd_ = conversion + 1;
}

} // namespace BytecodeJitInternal

#endif
