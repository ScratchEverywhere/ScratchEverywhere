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
        if (sizeof(std::string) != 32 || sizeof(void *) != 8) return found;
        const std::string small("abc");
        std::string large(100, 'x');
        large.reserve(200);
        const auto word = [](const void *object, size_t offset) {
            size_t value;
            std::memcpy(&value, static_cast<const char *>(object) + offset, sizeof value);
            return value;
        };
        const char *base = reinterpret_cast<const char *>(&small);
        const bool smallOk = word(&small, 0) == reinterpret_cast<size_t>(small.data()) && reinterpret_cast<const char *>(word(&small, 0)) == base + 16 && word(&small, 8) == small.size() && small.capacity() == 15;
        const bool largeOk = word(&large, 0) == reinterpret_cast<size_t>(large.data()) && word(&large, 8) == large.size() && word(&large, 16) == large.capacity() && large.capacity() > 15;
        if (!smallOk || !largeOk) return found;
        found.pointer = 0;
        found.size = 8;
        found.capacity = 16;
        found.buffer = 16;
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

void refreshStringChar(uint32_t k) {
    const std::string &text = stringVariables[k];
    if (text == "\u212A") { // KELVIN SIGN
        stringChar[k] = 'k';
        return;
    }
    const unsigned char c = text.size() == 1 ? static_cast<unsigned char>(text[0]) : 0x80;
    stringChar[k] = c < 0x80 ? static_cast<BytecodeJitLir::Word>(c >= 'A' && c <= 'Z' ? c + 32 : c) : -1;
}

bool stringVariableIsAscii(uint32_t k) {
    if (stringAscii[k] < 0) {
        bool ascii = true;
        for (unsigned char ch : stringVariables[k]) {
            if (ch >= 0x80) {
                ascii = false;
                break;
            }
        }
        stringAscii[k] = ascii ? 1 : 0;
    }
    return stringAscii[k] == 1;
}

const std::string &stringOfVariable(Context *ctx, uint32_t k, uint32_t position) {
    const int64_t kind = ctx->dirty[k];
    if (kind == Dirty::String) return stringVariables[k];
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
    Value scratch;
    setString(ctx, position, peekEntry(ctx, value, entry.valuePosition, scratch).asString());
    return strs[position];
}

const std::string &stringOf(Context *ctx, const StrEntry &entry, uint32_t position) {
    switch (entry.kind) {
    case StrEntry::Const:
        return ctx->chunk->stringConstants[entry.constant];
    case StrEntry::Temp:
        return strs[position];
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
        return stringVariables[k];
    default:
        return ctx->chunk->constants[kind - Dirty::Constant].asString();
    }
}

void setString(Context *ctx, uint32_t position, std::string &&value) {
    strs[position] = std::move(value);
    ctx->strHigh = std::max(ctx->strHigh, position + 1);
}

void setStringVariable(Context *ctx, uint32_t k, std::string &&value) {
    stringVariables[k] = std::move(value);
    stringAscii[k] = -1;
    stringNumberValid[k] = 0;
    variableKeys[k] = 0;
    refreshStringChar(k);
    ctx->stringVariableUsed[k >> 6] |= uint64_t(1) << (k & 63);
    ctx->dirty[k] = Dirty::String;
}

void LIR_FUNC jitEnsureStringNumber(Context *ctx, BytecodeJitLir::Word k) {
    const double number = Conversions::stringToNumber(stringVariables[k]);
    ctx->slots[ctx->code->slotVariables + k] = number == number ? number : 0.0;
    stringNumberValid[k] = 1;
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
        std::string &text = stringVariables[k];
        const bool wasEmpty = text.empty();
        Math::appendString(text, suffix);
        stringNumberValid[k] = 0;
        variableKeys[k] = 0;
        if (!suffix.empty()) {
            if (stringAscii[k] == 1 && !allAscii(suffix)) stringAscii[k] = 0;
            if (wasEmpty) refreshStringChar(k);
            else stringChar[k] = -1;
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

static void letterOfValue(const Value &value, double index, std::string &letter) {
    if (value.isString()) {
        StringPool::utf16LetterAt(value.stringId(), index, letter);
        return;
    }
    letter.clear();
    if (!(index >= 0)) return;
    const std::string text = value.asString();
    if (index < static_cast<double>(text.size())) letter.push_back(text[static_cast<size_t>(index)]);
}

void LIR_FUNC jitLetterOfVariable(Context *ctx, const StringOp *op) {
    const Code &code = *ctx->code;
    const auto number = [&](uint32_t slot) { return ctx->slots[slot]; };
    const double index = letterIndex(number(op->numberIn));
    std::string &letter = strs[op->outPosition];
    ctx->strHigh = std::max(ctx->strHigh, op->outPosition + 1);
    letter.clear();
    int64_t kind = ctx->dirty[op->variable];
    if (kind == Dirty::Untouched) {
        const Variable *var = variableAt(*ctx->thread, code.promoted[op->variable]);
        if (var != nullptr) {
            if (const auto *text = std::get_if<std::shared_ptr<const std::string>>(&var->value)) {
                const TextInfo &info = textInfoOf(op->variable, *text);
                const std::string &source = **text;
                if (info.ascii) {
                    if (index >= 0 && index < static_cast<double>(source.size())) letter.push_back(source[static_cast<size_t>(index)]);
                } else if (index >= 0 && index < static_cast<double>(info.units)) {
                    letter = Math::utf16CharAt(std::string_view(source), static_cast<size_t>(index));
                }
            } else {
                letterOfValue(materializeVariable(ctx, op->variable), index, letter);
            }
        }
    }
    if (kind == Dirty::String) {
        const std::string &text = stringVariables[op->variable];
        if (stringVariableIsAscii(op->variable)) {
            if (index >= 0 && index < static_cast<double>(text.size())) letter.push_back(text[static_cast<size_t>(index)]);
        } else if (index >= 0 && index < static_cast<double>(Math::utf16Length(std::string_view(text)))) {
            letter = Math::utf16CharAt(std::string_view(text), static_cast<size_t>(index));
        }
    } else if (kind != Dirty::Untouched) {
        letterOfValue(materializeVariable(ctx, op->variable), index, letter);
    }
    return;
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
    setString(ctx, op->outPosition, std::move(letter));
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
            if (ctx->dirty[op->variable] == Dirty::String && stringVariables[op->variable] == text) return;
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
            // Built in the output slot's own buffer (it keeps its capacity), instead of a returned string that is moved in
            const std::string &x = stringOf(ctx, op->a, op->aPosition);
            const std::string &y = stringOf(ctx, op->b, op->bPosition);
            std::string &out = strs[op->outPosition];
            if (&x != &out) out.assign(x);
            Math::appendString(out, y);
            ctx->strHigh = std::max(ctx->strHigh, op->outPosition + 1);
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
            units = stringVariableIsAscii(op->variable) ? stringVariables[op->variable].size() : Math::utf16Length(std::string_view(stringVariables[op->variable]));
        } else {
            units = materializeVariable(ctx, op->variable).utf16Length();
        }
        setNumber(static_cast<double>(units));
        return;
    }

    case StringOp::LetterOf: {
        Value scratch;
        const Value &text = peekEntry(ctx, op->value, op->valuePosition, scratch);
        const double index = letterIndex(number(op->numberIn));
        std::string &letter = strs[op->outPosition];
        ctx->strHigh = std::max(ctx->strHigh, op->outPosition + 1);
        if (text.isString()) StringPool::utf16LetterAt(text.stringId(), index, letter);
        else letterOfValue(text, index, letter);
        return;
    }
    case StringOp::LetterOfJoin:
        letterOfJoin(ctx, op);
        return;
    case StringOp::LetterOfString: {
        const std::string &text = stringOf(ctx, op->a, op->aPosition);
        const double index = letterIndex(number(op->numberIn));
        std::string letter;
        if (index >= 0) {
            const size_t reach = index < static_cast<double>(text.size()) ? static_cast<size_t>(index) + 1 : text.size();
            if (allAscii(text.data(), reach)) {
                if (index < static_cast<double>(text.size())) letter.push_back(text[static_cast<size_t>(index)]);
            } else if (index < static_cast<double>(Math::utf16Length(std::string_view(text)))) {
                letter = Math::utf16CharAt(std::string_view(text), static_cast<size_t>(index));
            }
        }
        setString(ctx, op->outPosition, std::move(letter));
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
    case StringOp::StringToValue: {
        Value value{std::string_view(stringOf(ctx, op->a, op->aPosition))};
        ctx->slots[code.slotValues + op->outPosition] = value.numberRaw();
        temps[op->outPosition] = std::move(value);
        tempLazy[op->outPosition] = 0;
        ctx->tempHigh = std::max(ctx->tempHigh, op->outPosition + 1);
        return;
    }
    }
}

} // namespace BytecodeJitInternal::Runtime

#endif
