#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include "bytecode.hpp"
#include "ir/lir_caps.hpp"
#include "jit_runtime.hpp"
#include "jit_types.hpp"
#include "runtime/data/blueprint.hpp"
#include "value.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace BytecodeJitInternal::Runtime {

void LIR_FUNC jitListItem(Context *ctx, const ListOpDescriptor *op) {
    const List *list = listAt(*ctx->thread, op->list);
    Value &item = temps[op->indexPosition];
    static const Value empty;
    const Value *source = &empty;
    if (list != nullptr && !list->items.empty()) {
        const size_t position = listPosition(ctx->slots[ctx->code->slotValues + op->indexPosition], list->items.size());
        if (position < list->items.size()) source = &list->items.get(position);
    }
    ctx->tempHigh = std::max(ctx->tempHigh, op->indexPosition + 1);
    if (source->isRealNumber()) {
        ctx->slots[ctx->code->slotValues + op->indexPosition] = source->numberRaw();
        tempLazy[op->indexPosition] = 1;
        return;
    }
    if (source->isString()) source->numericFast();
    item = *source;
    ctx->slots[ctx->code->slotValues + op->indexPosition] = item.numberRaw();
    tempLazy[op->indexPosition] = 0;
}

static Value listItemToStore(Context *ctx, const ListOpDescriptor *op) {
    Value item = materializeEntry(ctx, op->item, op->itemPosition);
    if (!op->keepText) item.compactText();
    return item;
}

void LIR_FUNC jitListReplaceAny(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    const Value index = materializeEntry(ctx, op->index, op->indexPosition);
    const Value item = listItemToStore(ctx, op);
    if (list != nullptr) bytecodeListReplace(*list, index, item);
}

void LIR_FUNC jitListInsertAny(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    const Value index = materializeEntry(ctx, op->index, op->indexPosition);
    Value item = listItemToStore(ctx, op);
    if (list != nullptr) bytecodeListInsert(*list, index, std::move(item));
}

void LIR_FUNC jitListDeleteAny(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    const Value index = materializeEntry(ctx, op->index, op->indexPosition);
    if (list != nullptr) bytecodeListDelete(*list, index);
}

void LIR_FUNC jitListInsertThenDelete(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    const Value insertAt = materializeEntry(ctx, op->index, op->indexPosition);
    const Value deleteAt = materializeEntry(ctx, op->deleteAt, op->indexPosition + 1);
    Value item = listItemToStore(ctx, op);
    if (list != nullptr) bytecodeListInsertThenDelete(*list, insertAt, std::move(item), deleteAt);
}

void LIR_FUNC jitListItemAny(Context *ctx, const ListOpDescriptor *op) {
    const List *list = listAt(*ctx->thread, op->list);
    const Value index = materializeEntry(ctx, op->item, op->itemPosition);
    static const Value empty;
    const Value *source = &empty;
    if (list != nullptr && !list->items.empty()) {
        const size_t position = bytecodeResolveListIndex(index, list->items.size());
        if (position < list->items.size()) source = &list->items.get(position);
    }
    ctx->tempHigh = std::max(ctx->tempHigh, op->indexPosition + 1);
    if (source->isRealNumber()) {
        ctx->slots[ctx->code->slotValues + op->indexPosition] = source->numberRaw();
        tempLazy[op->indexPosition] = 1;
        return;
    }
    temps[op->indexPosition] = *source;
    ctx->slots[ctx->code->slotValues + op->indexPosition] = temps[op->indexPosition].numberRaw();
    tempLazy[op->indexPosition] = 0;
}

void LIR_FUNC jitResolveListIndex(Context *ctx, const ListOpDescriptor *op) {
    const List *list = listAt(*ctx->thread, op->list);
    const Value index = materializeEntry(ctx, op->item, op->itemPosition);
    double stored = 0.0;
    if (list != nullptr && !list->items.empty()) {
        const size_t position = bytecodeResolveListIndex(index, list->items.size());
        if (position < list->items.size()) stored = static_cast<double>(position + 1);
    }
    ctx->slots[ctx->code->slotValues + op->indexPosition] = stored;
}

void LIR_FUNC jitStoreShadow(Context *ctx, const ShadowDescriptor *shadow) {
    const Value *source = nullptr;
    switch (shadow->entry.kind) {
    case ValueEntry::Argument:
        findArgument(ctx, shadow->entry.constant, source);
        break;
    case ValueEntry::Constant:
        source = &ctx->chunk->constants[shadow->entry.constant];
        break;
    case ValueEntry::Temp:
        if (tempLazy[shadow->position] != 1) source = &temps[shadow->position];
        break;
    default:
        break;
    }
    if (source != nullptr) shadowValues[shadow->variable] = *source;
    else shadowValues[shadow->variable] = materializeEntry(ctx, shadow->entry, shadow->position);
    const Value &stored = shadowValues[shadow->variable];
    textVariables[shadow->variable].key = 0;
    ctx->numericTagged[shadow->variable] = stored.isDouble() && !stored.isNaN() ? 1 : 0;
    if (stored.isBoolean()) {
        ctx->slots[ctx->code->slotValues + shadow->position] = stored.asBoolean() ? 1.0 : 0.0;
        ctx->numericTagged[shadow->variable] = booleanTagged;
    }
    if (stored.isString() && ctx->code->strictNaN[shadow->variable]) {
        double text;
        if (stored.plainNumber(text) && text == text) {
            ctx->slots[ctx->code->slotValues + shadow->position] = text;
            ctx->numericTagged[shadow->variable] = 2;
        }
    }
    ctx->shadowUsed[shadow->variable >> 6] |= uint64_t(1) << (shadow->variable & 63);
}

BytecodeJitLir::Word LIR_FUNC jitPushVarBoolean(Context *ctx, BytecodeJitLir::Word k) {
    return materializeVariable(ctx, static_cast<uint32_t>(k)).asBoolean() ? 1 : 0;
}

void LIR_FUNC jitStoreBoolean(Context *ctx, BytecodeJitLir::Word k, BytecodeJitLir::Word value) {
    ctx->slots[ctx->code->slotVariables + k] = value != 0 ? 1.0 : 0.0;
    ctx->numericTagged[k] = booleanTagged;
    shadowValues[k] = Value(value != 0);
    textVariables[k].key = 0;
    ctx->shadowUsed[k >> 6] |= uint64_t(1) << (k & 63);
    ctx->dirty[k] = Dirty::Shadow;
}

void LIR_FUNC jitSetNaN(Context *ctx, BytecodeJitLir::Word k) {
    ctx->slots[ctx->code->slotVariables + k] = 0.0;
    ctx->numericTagged[k] = 0;
    shadowValues[k] = Value(std::numeric_limits<double>::quiet_NaN());
    textVariables[k].key = 0;
    ctx->shadowUsed[k >> 6] |= uint64_t(1) << (k & 63);
    ctx->dirty[k] = Dirty::Shadow;
}

static const Value *entryValue(Context *ctx, const ValueEntry &entry, uint32_t position) {
    switch (entry.kind) {
    case ValueEntry::Constant:
        return &ctx->chunk->constants[entry.constant];
    case ValueEntry::Temp:
        return tempLazy[position] == 0 ? &temps[position] : nullptr;
    case ValueEntry::ListItem:
        return listItemValue(*ctx->thread, entry.constant, ctx->slots[ctx->code->slotValues + position]);
    case ValueEntry::VarValue: {
        const uint32_t k = entry.constant;
        const int64_t kind = ctx->dirty[k];
        if (kind == Dirty::Shadow) return &shadowValues[k];
        if (kind >= Dirty::Constant) return &ctx->chunk->constants[kind - Dirty::Constant];
        if (kind != Dirty::Untouched) return nullptr;
        const Variable *var = variableAt(*ctx->thread, ctx->code->promoted[k]);
        return var != nullptr ? std::get_if<Value>(&var->value) : nullptr;
    }
    case ValueEntry::Argument: {
        const Value *stored = nullptr;
        findArgument(ctx, entry.constant, stored);
        return stored;
    }
    default:
        return nullptr;
    }
}

static bool entryNumber(Context *ctx, const ValueEntry &entry, uint32_t position, double &out, const Value **seen = nullptr) {
    switch (entry.kind) {
    case ValueEntry::Number:
        out = ctx->slots[ctx->code->slotValues + position];
        return true;
    case ValueEntry::VarValue: {
        const uint32_t k = entry.constant;
        const int64_t kind = ctx->dirty[k];
        if (Dirty::plainNumber(kind)) {
            out = ctx->slots[ctx->code->slotVariables + k];
            return true;
        }
        if ((kind == Dirty::Untouched || kind == Dirty::Shadow) && ctx->numericTagged[k]) {
            out = ctx->slots[ctx->code->slotVariables + k];
            return true;
        }
        break;
    }
    case ValueEntry::Argument:
        if (entry.constant < maxTypedArguments && ((ctx->argNumbers >> entry.constant) & 1) != 0) {
            out = ctx->slots[ctx->code->slotValues + entry.constant];
            return true;
        }
        break;
    case ValueEntry::Temp:
        if (tempLazy[position] == 1 || tempLazy[position] == 2) {
            out = ctx->slots[ctx->code->slotValues + position];
            return true;
        }
        break;
    default:
        break;
    }
    if (const Value *value = entryValue(ctx, entry, position)) {
        if (seen != nullptr) *seen = value;
        return value->plainNumber(out);
    }
    if (entry.kind == ValueEntry::VarValue && ctx->dirty[entry.constant] == Dirty::Untouched) {
        const Variable *var = variableAt(*ctx->thread, ctx->code->promoted[entry.constant]);
        if (var != nullptr) {
            if (const double *number = std::get_if<double>(&var->value)) {
                out = *number;
                return true;
            }
        }
    }
    return false;
}

static const Value &compareOperand(Context *ctx, const ValueEntry &entry, uint32_t position, Value &scratch) {
    if (const Value *stored = entryValue(ctx, entry, position)) return *stored;
    if (entry.kind == ValueEntry::VarValue && ctx->dirty[entry.constant] == Dirty::Untouched && ctx->numericTagged[entry.constant] != 1) {
        if (const Value *text = untouchedTextValue(ctx, entry.constant)) return *text;
    }
    return peekEntry(ctx, entry, position, scratch);
}

static void learnTextKey(Context *ctx, const ValueEntry &entry, uint32_t position, const Value *value) {
    const uint32_t index = entry.constant;
    switch (entry.kind) {
    case ValueEntry::Argument: {
        if (index >= maxTypedArguments || ((ctx->argNumbers >> index) & 1) != 0 || (((ctx->argTexts >> index) & 1) != 0 && ctx->argKeys[index] != 0)) return;
        if (value == nullptr) value = entryValue(ctx, entry, position);
        if (value == nullptr || !value->isString()) return;
        StringPool::textKey(value->stringId());
        learnArgumentText(ctx, index, value->stringId());
        return;
    }
    case ValueEntry::VarValue: {
        const int64_t kind = ctx->dirty[index];
        if (Dirty::numeric(kind) || textVariables[index].key != 0) return;
        variableKeyUsed[index >> 6] |= uint64_t(1) << (index & 63);
        if (kind == Dirty::String) {
            textVariables[index].key = Math::textKey(textVariables[index].text);
            return;
        }
        if (value == nullptr) value = entryValue(ctx, entry, position);
        if (value == nullptr && kind == Dirty::Untouched) value = untouchedTextValue(ctx, index);
        if (value != nullptr && value->isString()) textVariables[index].key = StringPool::textKey(value->stringId());
        return;
    }
    case ValueEntry::ListItem:
    case ValueEntry::Temp: {
        if (value == nullptr) value = entryValue(ctx, entry, position);
        if (value != nullptr && value->isString()) StringPool::textKey(value->stringId());
        return;
    }
    default:
        return;
    }
}

BytecodeJitLir::Word LIR_FUNC jitCompareValues(Context *ctx, const CompareDescriptor *compare) {
    const Value *seenA = nullptr, *seenB = nullptr;
    if (double x, y; entryNumber(ctx, compare->a, compare->aPosition, x, &seenA) && entryNumber(ctx, compare->b, compare->bPosition, y, &seenB) && x == x && y == y) {
        switch (compare->kind) {
        case BytecodeCompareKind::Equals:
            return x == y;
        case BytecodeCompareKind::Less:
            return x < y;
        default:
            return x > y;
        }
    }
    learnTextKey(ctx, compare->a, compare->aPosition, seenA);
    learnTextKey(ctx, compare->b, compare->bPosition, seenB);
    if (compare->kind == BytecodeCompareKind::Equals) {
        const bool textA = compare->a.kind == ValueEntry::VarValue && ctx->dirty[compare->a.constant] == Dirty::String;
        const bool textB = compare->b.kind == ValueEntry::VarValue && ctx->dirty[compare->b.constant] == Dirty::String;
        if (textA != textB) {
            const std::string &text = textVariables[textA ? compare->a.constant : compare->b.constant].text;
            const Value *other = textA ? (seenB != nullptr ? seenB : entryValue(ctx, compare->b, compare->bPosition)) : (seenA != nullptr ? seenA : entryValue(ctx, compare->a, compare->aPosition));
            if (other != nullptr) {
                if (other->isString() && other->stringId() == 0) return text.empty();
                if (other->isDouble() && !other->isNaN() && !text.empty()) {
                    const unsigned char first = static_cast<unsigned char>(text.front());
                    const bool letter = (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z');
                    if (letter && first != 'i' && first != 'I' && first != 'n' && first != 'N') return false;
                }
            }
        }
        const Value *pa = seenA != nullptr ? seenA : entryValue(ctx, compare->a, compare->aPosition);
        const Value *pb = pa == nullptr ? nullptr : seenB != nullptr ? seenB
                                                                     : entryValue(ctx, compare->b, compare->bPosition);
        if (pb != nullptr) {
            if (pa->isString() && pb->isString() && compare->memoValid && compare->memoA.stringId() == pa->stringId() && compare->memoB.stringId() == pb->stringId()) return compare->memoResult;
            return *pa == *pb;
        }
    }
    Value scratchA, scratchB;
    const Value &a = compareOperand(ctx, compare->a, compare->aPosition, scratchA);
    const Value &b = compareOperand(ctx, compare->b, compare->bPosition, scratchB);
    const auto compute = [&] {
        switch (compare->kind) {
        case BytecodeCompareKind::Equals:
            return a == b;
        case BytecodeCompareKind::Less:
            return a < b;
        default:
            return a > b;
        }
    };
    if (a.isString() && b.isString()) {
        if (compare->memoValid && compare->memoA.stringId() == a.stringId() && compare->memoB.stringId() == b.stringId()) {
            compare->memoMisses = 0;
            return compare->memoResult;
        }
        const bool result = compute();
        if (compare->memoMisses < 8) {
            compare->memoMisses++;
            compare->memoA = a;
            compare->memoB = b;
            compare->memoResult = result;
            compare->memoValid = true;
        }
        return result;
    }
    return compute();
}

void LIR_FUNC jitListReplace(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    if (list == nullptr || list->items.empty()) return;
    const size_t position = listPosition(ctx->slots[ctx->code->slotValues + op->indexPosition], list->items.size());
    if (position < list->items.size()) list->items.set(position, listItemToStore(ctx, op));
}

void LIR_FUNC jitLoopReplaceText(Value *item, double number) {
    *item = Value(number);
}

void LIR_FUNC jitLoopAdd(Context *ctx, double number, BytecodeJitLir::Word descriptor) {
    const ListOpDescriptor *op = reinterpret_cast<const ListOpDescriptor *>(descriptor);
    List *list = listAt(*ctx->thread, op->list);
    if (list == nullptr || list->items.size() >= BYTECODE_MAX_LIST_ITEMS) return;
    if (op->item.kind == ValueEntry::Constant) list->items.push_back(ctx->chunk->constants[op->item.constant]);
    else list->items.push_back(Value(number));
}

BytecodeJitLir::Word LIR_FUNC jitLoopVariable(Context *ctx, BytecodeJitLir::Word request) {
    const int kind = variableNumberKind(ctx, static_cast<uint32_t>(request >> 1));
    return kind == 0 || (kind == 1 && (request & 1) == 0) ? 1 : 0;
}

BytecodeJitLir::Word LIR_FUNC jitLoopArgument(Context *ctx, BytecodeJitLir::Word request) {
    const int kind = argumentNumberKind(ctx, static_cast<uint32_t>(request >> 1));
    return kind == 0 || (kind == 1 && (request & 1) == 0) ? 1 : 0;
}

void LIR_FUNC jitListAdd(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    Value item = listItemToStore(ctx, op);
    if (list != nullptr && list->items.size() < BYTECODE_MAX_LIST_ITEMS) list->items.push_back(std::move(item));
}

void LIR_FUNC jitListInsert(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    Value item = listItemToStore(ctx, op);
    if (list == nullptr) return;
    double index = ctx->slots[ctx->code->slotValues + op->indexPosition];
    if (std::isnan(index)) index = 0.0;
    if (!std::isfinite(index)) return;
    const double position = std::floor(index) - 1;
    if (position < 0 || position > static_cast<double>(list->items.size())) return;
    list->items.insert(static_cast<size_t>(position), std::move(item));
    if (list->items.size() > BYTECODE_MAX_LIST_ITEMS) list->items.pop_back();
}

void LIR_FUNC jitListDelete(Context *ctx, const ListOpDescriptor *op) {
    List *list = listAt(*ctx->thread, op->list);
    if (list == nullptr) return;
    double index = ctx->slots[ctx->code->slotValues + op->indexPosition];
    if (std::isnan(index)) index = 0.0;
    if (!std::isfinite(index)) return;
    const double position = std::floor(index) - 1;
    if (position >= 0 && position < static_cast<double>(list->items.size())) list->items.erase(static_cast<size_t>(position));
}

void LIR_FUNC jitListClear(Context *ctx, const ListOpDescriptor *op) {
    if (List *list = listAt(*ctx->thread, op->list)) list->items.clear();
}

double LIR_FUNC jitListLength(Context *ctx, const ListOpDescriptor *op) {
    const List *list = listAt(*ctx->thread, op->list);
    return list != nullptr ? static_cast<double>(list->items.size()) : 0.0;
}

double LIR_FUNC jitListIndexOf(Context *ctx, const ListOpDescriptor *op) {
    const List *list = listAt(*ctx->thread, op->list);
    Value scratch;
    const Value &item = peekEntry(ctx, op->item, op->itemPosition, scratch);
    if (list == nullptr) return 0.0;
    const size_t found = bytecodeFindInList(list->items, item);
    return found < list->items.size() ? static_cast<double>(found + 1) : 0.0;
}

BytecodeJitLir::Word LIR_FUNC jitListContains(Context *ctx, const ListOpDescriptor *op) {
    const List *list = listAt(*ctx->thread, op->list);
    Value scratch;
    const Value &item = peekEntry(ctx, op->item, op->itemPosition, scratch);
    if (list == nullptr) return 0;
    return bytecodeFindInList(list->items, item) < list->items.size() ? 1 : 0;
}

} // namespace BytecodeJitInternal::Runtime

#endif
