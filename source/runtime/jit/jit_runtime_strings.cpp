#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "blockExecutor.hpp"
#include "bytecode.hpp"
#include "conversions.hpp"
#include "ir/lir_caps.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include "math.hpp"
#include "runtime.hpp"
#include "runtime/data/blueprint.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace BytecodeJitInternal::Runtime {

const StringLayout &stringLayout() {
    static const StringLayout layout = [] {
        StringLayout found;
        const std::string small("abc");
        std::string large(100, 'x');
        large.reserve(200);
        const auto word = [](const void *object, size_t offset) {
            size_t value;
            std::memcpy(&value, static_cast<const char *>(object) + offset, sizeof value);
            return value;
        };
        const char *base = reinterpret_cast<const char *>(&small);
        if (sizeof(std::string) == 24 && sizeof(void *) == 8) {
            const uint16_t endianProbe = 1;
            const bool little = *reinterpret_cast<const uint8_t *>(&endianProbe) == 1;
            const size_t top = size_t(1) << (sizeof(size_t) * 8 - 1);
            found.sizeInLastByte = little && small.data() == base && base[23] == 3 && small.capacity() == 22 &&
                                   word(&large, 0) == reinterpret_cast<size_t>(large.data()) && word(&large, 8) == large.size() && word(&large, 16) == ((large.capacity() + 1) | top);
        }
        constexpr size_t wordSize = sizeof(size_t);
        if (sizeof(std::string) != 16 + 2 * wordSize || sizeof(void *) != wordSize) return found;
        const bool smallOk = word(&small, 0) == reinterpret_cast<size_t>(small.data()) && reinterpret_cast<const char *>(word(&small, 0)) == base + 2 * wordSize && word(&small, wordSize) == small.size() && small.capacity() == 15;
        const bool largeOk = word(&large, 0) == reinterpret_cast<size_t>(large.data()) && word(&large, wordSize) == large.size() && word(&large, 2 * wordSize) == large.capacity() && large.capacity() > 15;
        if (!smallOk || !largeOk) return found;
        found.pointer = 0;
        found.size = wordSize;
        found.capacity = 2 * wordSize;
        found.buffer = 2 * wordSize;
        found.smallCapacity = 15;
        found.ok = true;
        return found;
    }();
    return layout;
}

inline double letterIndex(double n) {
    if (n >= 1 && n < 4.5e15) return static_cast<double>(static_cast<int64_t>(n)) - 1;
    return std::floor(n) - 1;
}

namespace {
bool allAscii(const char *data, size_t n) {
#if defined(__SSE2__)
    while (n >= 16) {
        if (_mm_movemask_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data))) != 0) return false;
        data += 16;
        n -= 16;
    }
#endif
    while (n >= 8) {
        uint64_t word;
        std::memcpy(&word, data, 8);
        if (word & 0x8080808080808080ULL) return false;
        data += 8;
        n -= 8;
    }
    while (n-- > 0) {
        if (static_cast<unsigned char>(*data++) >= 0x80) return false;
    }
    return true;
}
bool allAscii(const std::string &text) { return allAscii(text.data(), text.size()); }
} // namespace

BytecodeJitLir::Word singleLetter(std::string_view text) {
    if (text == "\u212A") return 'k'; // KELVIN SIGN
    const unsigned char c = text.size() == 1 ? static_cast<unsigned char>(text[0]) : 0x80;
    return c < 0x80 ? static_cast<BytecodeJitLir::Word>(c >= 'A' && c <= 'Z' ? c + 32 : c) : -1;
}

bool stringVariableIsAscii(uint32_t k) {
    if (textVariables[k].ascii < 0) {
        bool ascii = true;
        for (unsigned char ch : textVariables[k].text) {
            if (ch >= 0x80) {
                ascii = false;
                break;
            }
        }
        textVariables[k].ascii = ascii ? 1 : 0;
    }
    return textVariables[k].ascii == 1;
}

const std::string &stringOfVariable(Context *ctx, uint32_t k, uint32_t position) {
    const int64_t kind = ctx->dirty[k];
    if (kind == Dirty::String) return textVariables[k].text;
    if (kind == Dirty::Untouched) {
        const Variable *var = variableAt(*ctx->thread, ctx->code->promoted[k]);
        if (var != nullptr) {
            if (const auto *text = std::get_if<std::shared_ptr<const std::string>>(&var->value)) return **text;
        }
    }
    setString(ctx, position, readVariableString(ctx, k));
    return strs[position];
}

__attribute__((noinline)) const std::string &stringOfValueRef(Context *ctx, const StrEntry &entry, uint32_t position) {
    ValueEntry value;
    value.kind = static_cast<ValueEntry::Kind>(entry.valueKind);
    value.constant = entry.constant;
    if (value.kind == ValueEntry::Argument && value.constant < maxTypedArguments && ((ctx->argTexts >> value.constant) & 1) != 0) return StringPool::get(ctx->argTextIds[value.constant]);
    Value scratch;
    const Value &found = peekEntry(ctx, value, entry.valuePosition, scratch);
    if (&found != &scratch && found.isString()) return StringPool::get(found.stringId());
    setString(ctx, position, found.asString());
    return strs[position];
}

__attribute__((noinline)) static const std::string &stringOfLetter(Context *ctx, uint32_t position) {
    if (const int32_t letter = ctx->letters[position]; letter >= 0) {
        strs[position].assign(letter < noLetter ? 1 : 0, static_cast<char>(letter));
        ctx->strHigh = std::max(ctx->strHigh, position + 1);
    }
    return strs[position];
}

const std::string &stringOf(Context *ctx, const StrEntry &entry, uint32_t position) {
    switch (entry.kind) {
    case StrEntry::Const:
        return ctx->chunk->stringConstants[entry.constant];
    case StrEntry::Temp:
        return strs[position];
    case StrEntry::Letter:
        return stringOfLetter(ctx, position);
    case StrEntry::Variable:
        return stringOfVariable(ctx, entry.constant, position);
    case StrEntry::ValueRef:
        return stringOfValueRef(ctx, entry, position);
    default:
        return ctx->thread->stringStack[ctx->stringBase + position];
    }
}

std::string readVariableString(Context *ctx, uint32_t k) {
    const Code &code = *ctx->code;
    const int64_t kind = ctx->dirty[k];
    switch (kind) {
    case Dirty::Untouched:
        return BlockExecutor::getVariableValueAs<std::string>(variableAt(*ctx->thread, code.promoted[k]));
    case Dirty::RawNumber:
    case Dirty::ValueNumber:
        return Math::toString(ctx->slots[code.slotVariables + k]);
    case Dirty::Shadow:
        return shadowValues[k].asString();
    case Dirty::String:
        return textVariables[k].text;
    default:
        return ctx->chunk->constants[kind - Dirty::Constant].asString();
    }
}

void setString(Context *ctx, uint32_t position, std::string &&value) {
    strs[position] = std::move(value);
    ctx->strHigh = std::max(ctx->strHigh, position + 1);
}

void setStringVariable(Context *ctx, uint32_t k, std::string &&value) {
    textVariables[k].text = std::move(value);
    textVariables[k].ascii = -1;
    textVariables[k].numberValid = 0;
    textVariables[k].key = 0;
    textVariables[k].letter = singleLetter(textVariables[k].text);
    ctx->stringVariableUsed[k >> 6] |= uint64_t(1) << (k & 63);
    variableKeyUsed[k >> 6] |= uint64_t(1) << (k & 63);
    ctx->dirty[k] = Dirty::String;
}

void LIR_FUNC jitEnsureStringNumber(Context *ctx, BytecodeJitLir::Word k) {
    const double number = Conversions::stringToNumber(textVariables[k].text);
    ctx->slots[ctx->code->slotVariables + k] = number == number ? number : 0.0;
    textVariables[k].numberValid = 1;
}

void LIR_FUNC jitStringCompare(Context *ctx, const StringOp *op) {
    const auto setBoolean = [&](bool b) { ctx->slots[op->numberOut] = fromBits(b ? 1 : 0); };
    const std::string &x = stringOf(ctx, op->a, op->aPosition);
    const std::string &y = stringOf(ctx, op->b, op->bPosition);
    if (op->compare == BytecodeCompareKind::Equals && x.size() == 1 && y.size() == 1) {
        const unsigned char c = static_cast<unsigned char>(x[0]), d = static_cast<unsigned char>(y[0]);
        if (c < 0x80 && d < 0x80) {
            const unsigned char lc = (c >= 'A' && c <= 'Z') ? c + 32 : c, ld = (d >= 'A' && d <= 'Z') ? d + 32 : d;
            setBoolean(lc == ld);
            return;
        }
    }
    if (op->compare == BytecodeCompareKind::Equals) {
        const auto neverNumber = [](const std::string &text) {
            if (text.empty()) return false;
            const unsigned char c = static_cast<unsigned char>(text.front());
            return !((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.' || c == 'I' || c >= 0x80 || c <= ' ');
        };
        if ((op->b.kind == StrEntry::Const && neverNumber(y)) || (op->a.kind == StrEntry::Const && neverNumber(x))) {
            setBoolean(Math::caseInsensitiveEqual(x, y));
            return;
        }
    }
    setBoolean(Value::compareStrings(static_cast<int>(op->compare), x, y));
    return;
}

void LIR_FUNC jitStringAppend(Context *ctx, const StringOp *op) {
    const uint32_t k = op->variable;
    if (ctx->dirty[k] == Dirty::String) {
        const std::string &suffix = stringOf(ctx, op->a, op->aPosition);
        std::string &text = textVariables[k].text;
        const bool wasEmpty = text.empty();
        Math::appendString(text, suffix);
        textVariables[k].numberValid = 0;
        textVariables[k].key = 0;
        if (!suffix.empty()) {
            if (textVariables[k].ascii == 1 && !allAscii(suffix)) textVariables[k].ascii = 0;
            if (wasEmpty) textVariables[k].letter = singleLetter(textVariables[k].text);
            else textVariables[k].letter = -1;
        }
        return;
    }
    const std::string suffix = stringOf(ctx, op->a, op->aPosition);
    std::string joined = readVariableString(ctx, k);
    Math::appendString(joined, suffix);
    setStringVariable(ctx, k, std::move(joined));
}

namespace {
struct TextInfo {
    std::shared_ptr<const std::string> text;
    bool ascii = false;
    size_t units = 0;
};
TextInfo textInfos[maxPromoted];

const TextInfo &textInfoOf(uint32_t k, const std::shared_ptr<const std::string> &text) {
    TextInfo &info = textInfos[k];
    if (info.text != text) {
        info.text = text;
        info.ascii = true;
        for (unsigned char ch : *text) {
            if (ch >= 0x80) {
                info.ascii = false;
                break;
            }
        }
        info.units = info.ascii ? text->size() : Math::utf16Length(std::string_view(*text));
    }
    return info;
}
} // namespace

static void setLetter(Context *ctx, uint32_t position, std::string &&letter) {
    if (letter.empty()) {
        ctx->letters[position] = noLetter;
    } else if (letter.size() == 1 && static_cast<unsigned char>(letter[0]) < 0x80) {
        ctx->letters[position] = static_cast<unsigned char>(letter[0]);
    } else {
        ctx->letters[position] = -1;
        setString(ctx, position, std::move(letter));
    }
}

static void letterOfText(Context *ctx, uint32_t position, const std::string &text, double index, bool ascii) {
    if (!(index >= 0) || index >= static_cast<double>(text.size())) {
        ctx->letters[position] = noLetter;
        return;
    }
    const size_t at = static_cast<size_t>(index);
    if (ascii) ctx->letters[position] = static_cast<unsigned char>(text[at]);
    else setLetter(ctx, position, Math::utf16CharAt(std::string_view(text), at));
}

static void letterOfValue(Context *ctx, uint32_t position, const Value &value, double index) {
    if (value.isString()) {
        std::string letter;
        const int32_t code = StringPool::letterAt(value.stringId(), index, letter);
        ctx->letters[position] = code;
        if (code < 0) setString(ctx, position, std::move(letter));
        return;
    }
    letterOfText(ctx, position, value.asString(), index, true);
}

void learnArgumentText(Context *ctx, uint32_t argument, uint32_t id) {
    const uint32_t bit = 1u << argument;
    if ((ctx->argTexts & bit) == 0) ctx->argLetterSetsKnown &= ~bit;
    ctx->argTextIds[argument] = id;
    ctx->argKeys[argument] = StringPool::knownTextKey(id);
    ctx->argLetters[argument] = StringPool::letters(id, ctx->argLetterCounts[argument]);
    ctx->argTexts |= bit;
}

static void learnLetters(Context *ctx, uint32_t argument, const Value &value) {
    if (argument >= maxTypedArguments || ((ctx->argNumbers >> argument) & 1) != 0) return;
    uint32_t count;
    if (StringPool::letters(value.stringId(), count) != nullptr) learnArgumentText(ctx, argument, value.stringId());
}

static void learnLetterSet(Context *ctx, uint32_t argument) {
    if (argument >= maxTypedArguments || ((ctx->argNumbers >> argument) & 1) != 0) return;
    const uint32_t bit = 1u << argument;
    if ((ctx->argTexts & bit) == 0) {
        const Value *stored = nullptr;
        if (findArgument(ctx, argument, stored) != ArgumentPlace::Stored || !stored->isString()) return;
        learnArgumentText(ctx, argument, stored->stringId());
    }
    const uint32_t id = ctx->argTextIds[argument];
    if (StringPool::get(id).size() > 256 || !StringPool::isAscii(id)) return;
    learnArgumentText(ctx, argument, id);
    auto &set = ctx->argLetterSets[argument];
    std::fill(std::begin(set), std::end(set), 0u);
    const auto add = [&set](uint32_t letter) { set[letter >> 5] |= 1u << (letter & 31); };
    add(noLetter);
    for (uint32_t i = 0; i < ctx->argLetterCounts[argument]; i++) {
        const unsigned char letter = static_cast<unsigned char>(ctx->argLetters[argument][i]);
        add(letter);
        if ((letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z')) add(letter ^ 0x20);
    }
    ctx->argLetterSetsKnown |= bit;
}

void LIR_FUNC jitLetterOf(Context *ctx, const StringOp *op) {
    Value scratch;
    const Value &text = peekEntry(ctx, op->value, op->valuePosition, scratch);
    letterOfValue(ctx, op->outPosition, text, letterIndex(ctx->slots[op->numberIn]));
    if (op->value.kind == ValueEntry::Argument && text.isString()) learnLetters(ctx, op->value.constant, text);
}

void LIR_FUNC jitLetterOfVariable(Context *ctx, const StringOp *op) {
    const uint32_t k = op->variable, position = op->outPosition;
    const double index = letterIndex(ctx->slots[op->numberIn]);
    const int64_t kind = ctx->dirty[k];
    if (kind == Dirty::String) {
        letterOfText(ctx, position, textVariables[k].text, index, stringVariableIsAscii(k));
        return;
    }
    if (kind == Dirty::Untouched) {
        const Variable *var = variableAt(*ctx->thread, ctx->code->promoted[k]);
        if (var == nullptr) {
            ctx->letters[position] = noLetter;
            return;
        }
        if (const auto *text = std::get_if<std::shared_ptr<const std::string>>(&var->value)) {
            letterOfText(ctx, position, **text, index, textInfoOf(k, *text).ascii);
            return;
        }
    }
    if (kind == Dirty::Shadow) letterOfValue(ctx, position, shadowValues[k], index);
    else letterOfValue(ctx, position, materializeVariable(ctx, k), index);
}

static std::string_view pieceOf(Context *ctx, const StrEntry &entry, uint32_t position, char &letter) {
    if (entry.kind == StrEntry::Letter && ctx->letters[position] >= 0) {
        letter = static_cast<char>(ctx->letters[position]);
        return std::string_view(&letter, ctx->letters[position] < noLetter ? 1 : 0);
    }
    return stringOf(ctx, entry, position);
}

struct JoinedText {
    char small[64];
    std::string large;
    std::string_view text;

    JoinedText(Context *ctx, const StringOp *op) {
        char a, b;
        const std::string_view x = pieceOf(ctx, op->a, op->aPosition, a), y = pieceOf(ctx, op->b, op->bPosition, b);
        if (x.size() + y.size() <= sizeof small && (y.empty() || y[0] != '\xED')) {
            x.copy(small, x.size());
            y.copy(small + x.size(), y.size());
            text = std::string_view(small, x.size() + y.size());
            return;
        }
        large.assign(x);
        Math::appendString(large, y);
        text = large;
    }
};

static double numberOfText(std::string_view text) {
    const double number = Conversions::stringToNumber(text);
    return number == number ? number : 0.0;
}

static void setTemp(Context *ctx, uint32_t position, std::string_view text) {
    Value value{text};
    ctx->slots[ctx->code->slotValues + position] = value.numberRaw();
    value.numericFast();
    temps[position] = std::move(value);
    tempLazy[position] = 0;
    ctx->tempHigh = std::max(ctx->tempHigh, position + 1);
}

void LIR_FUNC jitContains(Context *ctx, const StringOp *op) {
    char a, b;
    const std::string_view text = pieceOf(ctx, op->a, op->aPosition, a), part = pieceOf(ctx, op->b, op->bPosition, b);
    ctx->slots[op->numberOut] = fromBits(Math::containsCaseInsensitive(text, part) ? 1 : 0);
    if (op->b.kind == StrEntry::Letter && op->a.kind == StrEntry::ValueRef && op->a.valueKind == ValueEntry::Argument) learnLetterSet(ctx, op->a.constant);
}

__attribute__((noinline)) static void convertText(Context *ctx, const StringOp *op) {
    char letter;
    switch (op->kind) {
    case StringOp::StringToValue:
        setTemp(ctx, op->outPosition, pieceOf(ctx, op->a, op->aPosition, letter));
        return;
    case StringOp::StringToNumber:
        ctx->slots[op->numberOut] = numberOfText(pieceOf(ctx, op->a, op->aPosition, letter));
        return;
    case StringOp::JoinToValue:
        setTemp(ctx, op->outPosition, JoinedText(ctx, op).text);
        return;
    default:
        ctx->slots[op->numberOut] = numberOfText(JoinedText(ctx, op).text);
        return;
    }
}

__attribute__((noinline)) static void joinInPlace(Context *ctx, const StringOp *op) {
    char letter;
    const std::string &x = stringOf(ctx, op->a, op->aPosition);
    const std::string_view y = pieceOf(ctx, op->b, op->bPosition, letter);
    std::string &out = strs[op->outPosition];
    if (&x != &out) out.assign(x);
    Math::appendString(out, y);
    ctx->strHigh = std::max(ctx->strHigh, op->outPosition + 1);
}

__attribute__((noinline)) static void letterOfJoin(Context *ctx, const StringOp *op) {
    const auto number = [&](uint32_t slot) { return ctx->slots[slot]; };
    Value valueScratch;
    std::string textScratch;
    const std::string *xp;
    uint32_t xId = 0;
    if (op->a.kind == StrEntry::ValueRef) {
        const Value &v = peekEntry(ctx, op->value, op->valuePosition, valueScratch);
        if (v.isString()) {
            xId = v.stringId();
            xp = &StringPool::get(xId);
        } else {
            textScratch = v.asString();
            xp = &textScratch;
        }
    } else {
        xp = &stringOf(ctx, op->a, op->aPosition);
    }
    const std::string &x = *xp;
    const std::string &y = stringOf(ctx, op->b, op->bPosition);
    const double index = letterIndex(number(op->numberIn));
    std::string letter;
    bool done = index < 0;
    if (!done) {
        if (index < static_cast<double>(x.size())) {
            const size_t at = static_cast<size_t>(index);
            if (xId != 0 ? StringPool::isAscii(xId) : allAscii(x.data(), at + 1)) {
                letter.push_back(x[at]);
                done = true;
            }
        } else if (xId != 0 ? StringPool::isAscii(xId) : allAscii(x)) {
            const double inY = index - static_cast<double>(x.size());
            if (inY < static_cast<double>(y.size())) {
                const size_t at = static_cast<size_t>(inY);
                if (allAscii(y.data(), at + 1)) {
                    letter.push_back(y[at]);
                    done = true;
                }
            } else if (allAscii(y)) {
                done = true;
            }
        }
    }
    if (!done) {
        const std::string text = x + y;
        if (index < static_cast<double>(Math::utf16Length(std::string_view(text)))) letter = Math::utf16CharAt(std::string_view(text), static_cast<size_t>(index));
    }
    setLetter(ctx, op->outPosition, std::move(letter));
}

void LIR_FUNC jitStringOp(Context *ctx, const StringOp *op) {
    const Code &code = *ctx->code;
    Sprite *sprite = static_cast<Sprite *>(ctx->sprite);
    const auto number = [&](uint32_t slot) { return ctx->slots[slot]; };
    const auto setNumber = [&](double d) { ctx->slots[op->numberOut] = d; };
    const auto setBoolean = [&](bool b) { ctx->slots[op->numberOut] = fromBits(b ? 1 : 0); };

    switch (op->kind) {
    case StringOp::PushVariable:
        setString(ctx, op->outPosition, readVariableString(ctx, op->variable));
        return;

    case StringOp::StoreVariable:
        if (op->a.kind == StrEntry::Temp) {
            setStringVariable(ctx, op->variable, std::move(strs[op->aPosition]));
        } else {
            const std::string &text = stringOf(ctx, op->a, op->aPosition);
            if (ctx->dirty[op->variable] == Dirty::String && textVariables[op->variable].text == text) return;
            setStringVariable(ctx, op->variable, std::string(text));
        }
        return;

    case StringOp::AppendVariable:
        jitStringAppend(ctx, op);
        return;

    case StringOp::Compare:
        jitStringCompare(ctx, op);
        return;

    case StringOp::CallStringString:
        if (op->join) {
            joinInPlace(ctx, op);
            return;
        }
        setString(ctx, op->outPosition, reinterpret_cast<std::string (*)(const std::string &, const std::string &)>(op->fn)(stringOf(ctx, op->a, op->aPosition), stringOf(ctx, op->b, op->bPosition)));
        return;
    case StringOp::CallStringStringBool:
        setBoolean(reinterpret_cast<bool (*)(const std::string &, const std::string &)>(op->fn)(stringOf(ctx, op->a, op->aPosition), stringOf(ctx, op->b, op->bPosition)));
        return;
    case StringOp::CallStringNumber:
        setNumber(reinterpret_cast<double (*)(const std::string &)>(op->fn)(stringOf(ctx, op->a, op->aPosition)));
        return;
    case StringOp::CallNumberStringString:
        setString(ctx, op->outPosition, reinterpret_cast<std::string (*)(double, const std::string &)>(op->fn)(number(op->numberIn), stringOf(ctx, op->a, op->aPosition)));
        return;
    case StringOp::CallSpriteStringNumber:
        setNumber(reinterpret_cast<double (*)(Sprite *, const std::string &)>(op->fn)(sprite, stringOf(ctx, op->a, op->aPosition)));
        return;
    case StringOp::CallSpriteStringBool:
        setBoolean(reinterpret_cast<bool (*)(Sprite *, const std::string &)>(op->fn)(sprite, stringOf(ctx, op->a, op->aPosition)));
        return;
    case StringOp::CallSpriteStringStringValue: {
        const std::string &object = stringOf(ctx, op->a, op->aPosition);
        const std::string &property = stringOf(ctx, op->b, op->bPosition);
        if (object == "_stage_" || (sprite != nullptr && object == sprite->name)) commitVariables(ctx, true);
        Value value;
        const bool constantTexts = op->a.kind == StrEntry::Const && op->b.kind == StrEntry::Const;
        if (constantTexts && op->sensingEpoch == Scratch::spritesEpoch && op->sensingVariable != nullptr && static_cast<Sprite *>(op->sensingSprite)->variables.size() == op->sensingCount) {
            const Variable &variable = *static_cast<Variable *>(op->sensingVariable);
            if (const Value *v = std::get_if<Value>(&variable.value); v != nullptr && !v->isString()) {
                Value &out = temps[op->outPosition];
                out = *v;
                ctx->slots[code.slotValues + op->outPosition] = out.numberRaw();
                tempLazy[op->outPosition] = 0;
                ctx->tempHigh = std::max(ctx->tempHigh, op->outPosition + 1);
                return;
            }
            value = sensingOfVariableValue(variable);
        } else {
            if (constantTexts) {
                Sprite *target = nullptr;
                Variable *variable = sensingOfVariable(object, property, target);
                op->sensingVariable = variable;
                op->sensingSprite = target;
                op->sensingCount = target != nullptr ? target->variables.size() : 0;
                op->sensingEpoch = Scratch::spritesEpoch;
            }
            value = reinterpret_cast<Value (*)(Sprite *, const std::string &, const std::string &)>(op->fn)(sprite, object, property);
        }
        ctx->slots[code.slotValues + op->outPosition] = value.numberRaw();
        temps[op->outPosition] = std::move(value);
        tempLazy[op->outPosition] = 0;
        ctx->tempHigh = std::max(ctx->tempHigh, op->outPosition + 1);
        return;
    }
    case StringOp::CallSpriteString:
        setString(ctx, op->outPosition, reinterpret_cast<std::string (*)(Sprite *)>(op->fn)(sprite));
        return;
    case StringOp::VoidString:
        reinterpret_cast<void (*)(Sprite *, const std::string &)>(op->fn)(sprite, stringOf(ctx, op->a, op->aPosition));
        return;
    case StringOp::VoidStringNumber:
        reinterpret_cast<void (*)(Sprite *, const std::string &, double)>(op->fn)(sprite, stringOf(ctx, op->a, op->aPosition), number(op->numberIn));
        return;

    case StringOp::LetterOfVariable:
        jitLetterOfVariable(ctx, op);
        return;
    case StringOp::Contains:
        jitContains(ctx, op);
        return;
    case StringOp::LengthOfVariable: {
        size_t units = 0;
        const int64_t kind = ctx->dirty[op->variable];
        if (kind == Dirty::Untouched) {
            const Variable *var = variableAt(*ctx->thread, code.promoted[op->variable]);
            if (var != nullptr) {
                if (const auto *text = std::get_if<std::shared_ptr<const std::string>>(&var->value)) units = textInfoOf(op->variable, *text).units;
                else units = materializeVariable(ctx, op->variable).utf16Length();
            }
        } else if (kind == Dirty::String) {
            units = stringVariableIsAscii(op->variable) ? textVariables[op->variable].text.size() : Math::utf16Length(std::string_view(textVariables[op->variable].text));
        } else {
            units = materializeVariable(ctx, op->variable).utf16Length();
        }
        setNumber(static_cast<double>(units));
        return;
    }

    case StringOp::LetterOf:
        jitLetterOf(ctx, op);
        return;
    case StringOp::LetterOfJoin:
        letterOfJoin(ctx, op);
        return;
    case StringOp::LetterOfString: {
        const std::string &text = stringOf(ctx, op->a, op->aPosition);
        const double index = letterIndex(number(op->numberIn));
        const size_t reach = index >= 0 && index < static_cast<double>(text.size()) ? static_cast<size_t>(index) + 1 : 0;
        letterOfText(ctx, op->outPosition, text, index, allAscii(text.data(), reach));
        return;
    }
    case StringOp::LengthOfString: {
        const std::string &text = stringOf(ctx, op->a, op->aPosition);
        setNumber(static_cast<double>(allAscii(text) ? text.size() : Math::utf16Length(std::string_view(text))));
        return;
    }
    case StringOp::LengthOf: {
        Value scratch;
        setNumber(static_cast<double>(peekEntry(ctx, op->value, op->valuePosition, scratch).utf16Length()));
        return;
    }

    case StringOp::ValueToString:
        if (op->value.kind == ValueEntry::Number) {
            setString(ctx, op->outPosition, Math::toString(ctx->slots[code.slotValues + op->valuePosition]));
            return;
        }
        {
            Value scratch;
            const Value &value = peekEntry(ctx, op->value, op->valuePosition, scratch);
            if (value.isString()) {
                strs[op->outPosition].assign(StringPool::get(value.stringId()));
                ctx->strHigh = std::max(ctx->strHigh, op->outPosition + 1);
                return;
            }
            setString(ctx, op->outPosition, value.get<std::string>());
        }
        return;
    case StringOp::StringToValue:
    case StringOp::StringToNumber:
    case StringOp::JoinToValue:
    case StringOp::JoinToNumber:
        convertText(ctx, op);
        return;
    }
}

} // namespace BytecodeJitInternal::Runtime

#endif
