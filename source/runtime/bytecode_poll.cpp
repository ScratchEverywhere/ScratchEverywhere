#include "bytecode_poll.hpp"

#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "bytecode_jit.hpp"
#include "runtime.hpp"
#include <array>
#include <cmath>
#include <string>

namespace BytecodePoll {

namespace {

constexpr int maxInstructions = 64;
constexpr size_t maxDepth = 8;
constexpr size_t maxWrites = 8;
constexpr int8_t giveUpScore = -3;
constexpr int8_t bestScore = 4;
constexpr uint32_t retryInterval = 256;

struct Write {
    Variable *variable = nullptr;
    decltype(Variable::value) value;
};

std::array<Value, maxDepth> values;
std::array<std::string, maxDepth> strings;
std::array<Write, maxWrites> writes;

bool isPureOpcode(const std::string &opcode) {
    static constexpr const char *pure[] = {"operator_add", "operator_subtract", "operator_multiply", "operator_divide", "operator_mod", "operator_round",
                                           "operator_and", "operator_or", "operator_not",
                                           "sensing_keypressed", "sensing_mousedown", "sensing_mousex", "sensing_mousey",
                                           "motion_xposition", "motion_yposition", "motion_direction", "looks_size",
                                           "sensing_touchingobject", "sensing_distanceto", "sensing_of"};
    for (const char *name : pure)
        if (opcode == name) return true;
    return false;
}

void preparePollInfo(const BytecodeChunk &chunk) {
    chunk.pollScore.assign(chunk.instructions.size(), 0);
    chunk.pureNatives.assign(chunk.opcodeSlots.size(), 0);
    for (size_t slot = 0; slot < chunk.opcodeSlots.size(); slot++) {
        const BytecodeIndex name = chunk.opcodeSlots[slot];
        if (name < chunk.strings.size()) chunk.pureNatives[slot] = isPureOpcode(chunk.strings[name]);
    }
}

template <typename T>
bool compareNumbers(T kind, T equals, T less, double a, double b) {
    const bool nanA = std::isnan(a), nanB = std::isnan(b);
    if (nanA || nanB) return kind == equals ? (nanA && nanB) : kind == less ? (nanB && !nanA)
                                                                            : (nanA && !nanB);
    return kind == equals ? a == b : kind == less ? a < b
                                                  : a > b;
}

struct Counters {
    size_t popped = 0;
    bool changed = false;
    double top = 0;
};

bool interpret(BytecodeThread &thread, size_t &writeCount, Counters &counters) {
    const BytecodeChunk &chunk = *thread.chunk;
    const BytecodeLinkTable &link = *thread.link;
    double numbers[maxDepth];
    bool booleans[maxDepth];
    size_t n = 0, b = 0, v = 0, s = 0;
    BytecodeIndex pc = thread.pc;

    const auto pending = [&](const Variable *variable) -> const Write * {
        for (size_t i = writeCount; i-- > 0;)
            if (writes[i].variable == variable) return &writes[i];
        return nullptr;
    };
    const auto pushVariable = [&](BytecodeStackKind kind, BytecodeIndex slot) {
        Variable *variable = slot < link.variables.size() ? link.variables[slot] : nullptr;
        if (variable == nullptr) return false;
        const Write *write = writeCount != 0 ? pending(variable) : nullptr;
        const auto &held = write != nullptr ? write->value : variable->value;
        if (const Value *value = std::get_if<Value>(&held)) {
            if (kind == BytecodeStackKind::Number) numbers[n++] = value->get<double>();
            else if (kind == BytecodeStackKind::Boolean) booleans[b++] = value->get<bool>();
            else values[v++] = *value;
            return true;
        }
        if (const double *number = std::get_if<double>(&held)) {
            if (kind == BytecodeStackKind::Boolean) return false;
            if (kind == BytecodeStackKind::Number) numbers[n++] = std::isnan(*number) ? 0.0 : *number;
            else values[v++] = Value(*number);
            return true;
        }
        if (const bool *boolean = std::get_if<bool>(&held)) {
            if (kind == BytecodeStackKind::Number) return false;
            if (kind == BytecodeStackKind::Boolean) booleans[b++] = *boolean;
            else values[v++] = Value(*boolean);
            return true;
        }
        if (write != nullptr || kind != BytecodeStackKind::Value) return false;
        values[v++] = BlockExecutor::getVariableValueAs<Value>(variable);
        return true;
    };
    const auto store = [&](BytecodeIndex slot, auto &&value) {
        Variable *variable = slot < link.variables.size() ? link.variables[slot] : nullptr;
        if (variable == nullptr || writeCount == maxWrites) return false;
        writes[writeCount].variable = variable;
        writes[writeCount++].value = std::forward<decltype(value)>(value);
        return true;
    };

    for (int steps = 0; steps < maxInstructions; steps++) {
        if (pc >= chunk.instructions.size() || n >= maxDepth - 1 || b >= maxDepth - 1 || v >= maxDepth - 1 || s >= maxDepth - 1) return false;
        const BytecodeInstruction &instr = chunk.instructions[pc];
        switch (instr.op) {
        case BytecodeOp::Nop:
            break;
        case BytecodeOp::PushConstNumber:
            numbers[n++] = chunk.numberConstants[instr.a];
            break;
        case BytecodeOp::PushConstBoolean:
            booleans[b++] = chunk.boolConstants[instr.a];
            break;
        case BytecodeOp::PushConstString:
            strings[s++] = chunk.stringConstants[instr.a];
            break;
        case BytecodeOp::PushConstValue:
            values[v++] = chunk.constants[instr.a];
            break;
        case BytecodeOp::PushVarNumber:
            if (!pushVariable(BytecodeStackKind::Number, instr.a)) return false;
            break;
        case BytecodeOp::PushVarBoolean:
            if (!pushVariable(BytecodeStackKind::Boolean, instr.a)) return false;
            break;
        case BytecodeOp::PushVarValue:
            if (!pushVariable(BytecodeStackKind::Value, instr.a)) return false;
            break;
        case BytecodeOp::PushVarString: {
            Variable *variable = instr.a < link.variables.size() ? link.variables[instr.a] : nullptr;
            if (variable == nullptr || (writeCount != 0 && pending(variable) != nullptr)) return false;
            if (const auto *text = std::get_if<std::shared_ptr<const std::string>>(&variable->value); text != nullptr && *text) strings[s++] = **text;
            else strings[s++] = BlockExecutor::getVariableValueAs<std::string>(variable);
            break;
        }
        case BytecodeOp::StoreVarNumber:
            if (n < 1 || !store(instr.a, numbers[--n])) return false;
            break;
        case BytecodeOp::StoreVarBoolean:
            if (b < 1 || !store(instr.a, booleans[--b])) return false;
            break;
        case BytecodeOp::StoreVarValue:
            if (v < 1 || !store(instr.a, std::move(values[--v]))) return false;
            break;
        case BytecodeOp::LengthOfList:
        case BytecodeOp::ItemOfList: {
            const List *list = instr.a < link.lists.size() ? link.lists[instr.a] : nullptr;
            if (list == nullptr) return false;
            if (instr.op == BytecodeOp::LengthOfList) {
                numbers[n++] = static_cast<double>(list->items.size());
                break;
            }
            if (v < 1 || !values[v - 1].isRealNumber()) return false;
            const size_t at = list->items.empty() ? 0 : bytecodeResolveListIndex(values[v - 1], list->items.size());
            values[v - 1] = at < list->items.size() ? list->items.get(at) : Value();
            break;
        }
        case BytecodeOp::CallNativeNumber:
        case BytecodeOp::CallNativeBoolean: {
            const BytecodeIndex slot = instr.a;
            if (slot >= chunk.pureNatives.size() || !chunk.pureNatives[slot] || slot >= link.positional.size()) return false;
            const BytecodePositionalFn &fn = link.positional[slot];
            const BytecodeIndex start = chunk.paramKindsStart[slot], count = chunk.paramKindsCount[slot];
            const auto takes = [&](BytecodeStackKind kind) {
                for (BytecodeIndex i = 0; i < count; i++)
                    if (chunk.paramKinds[start + i] != kind) return false;
                return true;
            };
            if (instr.op == BytecodeOp::CallNativeNumber) {
                if (count == 0 && fn.sprite_n) {
                    numbers[n++] = fn.sprite_n(thread.sprite);
                } else if (count == 2 && fn.nn_n && n >= 2 && takes(BytecodeStackKind::Number)) {
                    numbers[n - 2] = fn.nn_n(numbers[n - 2], numbers[n - 1]);
                    n--;
                } else if (count == 1 && fn.n_n && n >= 1 && takes(BytecodeStackKind::Number)) {
                    numbers[n - 1] = fn.n_n(numbers[n - 1]);
                } else if (count == 1 && fn.spriteS_n && s >= 1 && takes(BytecodeStackKind::String)) {
                    numbers[n++] = fn.spriteS_n(thread.sprite, strings[--s]);
                } else return false;
            } else if (count == 0 && fn.sprite_b) {
                booleans[b++] = fn.sprite_b(thread.sprite);
            } else if (count == 2 && fn.bb_b && b >= 2 && takes(BytecodeStackKind::Boolean)) {
                booleans[b - 2] = fn.bb_b(booleans[b - 2], booleans[b - 1]);
                b--;
            } else if (count == 1 && fn.b_b && b >= 1 && takes(BytecodeStackKind::Boolean)) {
                booleans[b - 1] = fn.b_b(booleans[b - 1]);
            } else if (count == 1 && fn.v_b && v >= 1 && takes(BytecodeStackKind::Value)) {
                booleans[b++] = fn.v_b(values[--v]);
            } else if (count == 1 && fn.spriteS_b && s >= 1 && takes(BytecodeStackKind::String)) {
                booleans[b++] = fn.spriteS_b(thread.sprite, strings[--s]);
            } else return false;
            break;
        }
        case BytecodeOp::CallNativeValue: {
            const BytecodeIndex slot = instr.a;
            if (slot >= chunk.pureNatives.size() || !chunk.pureNatives[slot] || slot >= link.positional.size()) return false;
            const BytecodePositionalFn &fn = link.positional[slot];
            const BytecodeIndex start = chunk.paramKindsStart[slot];
            if (writeCount != 0 || !fn.spriteSS_v || s < 2 || chunk.paramKindsCount[slot] != 2 || chunk.paramKinds[start] != BytecodeStackKind::String || chunk.paramKinds[start + 1] != BytecodeStackKind::String) return false;
            s -= 2;
            values[v++] = fn.spriteSS_v(thread.sprite, strings[s], strings[s + 1]);
            break;
        }
        case BytecodeOp::ConvertNumberToValue:
            if (n < 1) return false;
            values[v++] = Value(numbers[--n]);
            break;
        case BytecodeOp::ConvertBooleanToValue:
            if (b < 1) return false;
            values[v++] = Value(booleans[--b]);
            break;
        case BytecodeOp::ConvertValueToString:
            if (v < 1) return false;
            strings[s++] = values[--v].get<std::string>();
            break;
        case BytecodeOp::ConvertStringToValue:
            if (s < 1) return false;
            values[v++] = Value(strings[--s]);
            break;
        case BytecodeOp::StrEquals:
        case BytecodeOp::StrLess:
        case BytecodeOp::StrGreater:
            if (s < 2) return false;
            s -= 2;
            booleans[b++] = Value::compareStrings(instr.op == BytecodeOp::StrEquals ? 0 : instr.op == BytecodeOp::StrLess ? 1
                                                                                                                          : 2,
                                                  strings[s], strings[s + 1]);
            break;
        case BytecodeOp::ConvertValueToNumber:
            if (v < 1) return false;
            numbers[n++] = values[--v].get<double>();
            break;
        case BytecodeOp::ConvertValueToBoolean:
            if (v < 1) return false;
            booleans[b++] = values[--v].get<bool>();
            break;
        case BytecodeOp::MathOp:
            if (n < 1) return false;
            numbers[n - 1] = bytecodeMathOpApply(static_cast<BytecodeMathOp>(instr.b), numbers[n - 1]);
            break;
        case BytecodeOp::Jump:
            pc = instr.a;
            continue;
        case BytecodeOp::JumpIfFalse:
        case BytecodeOp::JumpIfTrue:
            if (b < 1) return false;
            pc = booleans[--b] == (instr.op == BytecodeOp::JumpIfTrue) ? instr.a : pc + 1;
            continue;
        case BytecodeOp::JumpIfNumCompareFalse:
        case BytecodeOp::JumpIfNumCompareTrue: {
            if (n < 2) return false;
            n -= 2;
            const bool result = compareNumbers(static_cast<BytecodeCompareKind>(instr.b), BytecodeCompareKind::Equals, BytecodeCompareKind::Less, numbers[n], numbers[n + 1]);
            pc = result == (instr.op == BytecodeOp::JumpIfNumCompareTrue) ? instr.a : pc + 1;
            continue;
        }
        case BytecodeOp::NumEquals:
        case BytecodeOp::NumLess:
        case BytecodeOp::NumGreater:
            if (n < 2) return false;
            n -= 2;
            booleans[b++] = compareNumbers(instr.op, BytecodeOp::NumEquals, BytecodeOp::NumLess, numbers[n], numbers[n + 1]);
            break;
        case BytecodeOp::ValueEquals:
        case BytecodeOp::ValueLess:
        case BytecodeOp::ValueGreater: {
            if (v < 2) return false;
            v -= 2;
            const Value &left = values[v], &right = values[v + 1];
            booleans[b++] = instr.op == BytecodeOp::ValueEquals ? left == right : instr.op == BytecodeOp::ValueLess ? left < right
                                                                                                                    : left > right;
            break;
        }
        case BytecodeOp::CostumeNumberName: {
            const Sprite *sprite = thread.sprite;
            values[v++] = instr.b == 0 ? Value(sprite->costumes[sprite->currentCostume].name) : Value(sprite->currentCostume + 1);
            break;
        }
        case BytecodeOp::RepeatCheck: {
            if (v != 0 || thread.valueStack.size() <= counters.popped) return false;
            const double count = counters.changed ? counters.top : thread.valueStack[thread.valueStack.size() - 1 - counters.popped].get<double>();
            const double remaining = std::round(count) - 1.0;
            if (remaining < 0.0) {
                counters.popped++;
                counters.changed = false;
                pc = instr.a;
                continue;
            }
            counters.changed = true;
            counters.top = remaining;
            break;
        }
        case BytecodeOp::Halt:
            if (n != 0 || b != 0 || v != 0 || s != 0 || !thread.callStack.empty()) return false;
            thread.finished = true;
            return true;
        case BytecodeOp::Yield:
            if (n != 0 || b != 0 || v != 0 || s != 0) return false;
            pc++;
            if (thread.withoutScreenRefresh) continue;
            thread.pc = pc;
            return true;
        default:
            return false;
        }
        pc++;
    }
    return false;
}

bool sameNumber(double a, double b) {
    return a == b ? std::signbit(a) == std::signbit(b) : std::isnan(a) && std::isnan(b);
}

bool sameContent(const decltype(Variable::value) &a, const decltype(Variable::value) &b) {
    if (a.index() != b.index()) return false;
    if (const double *number = std::get_if<double>(&a)) return sameNumber(*number, std::get<double>(b));
    if (const bool *boolean = std::get_if<bool>(&a)) return *boolean == std::get<bool>(b);
    const Value *left = std::get_if<Value>(&a);
    if (left == nullptr) return false;
    const Value &right = std::get<Value>(b);
    if (left->getTag() != right.getTag() || left->isStringTyped() != right.isStringTyped()) return false;
    if (left->isString()) return left->stringId() == right.stringId();
    if (left->isDouble()) return sameNumber(left->get<double>(), right.get<double>());
    return left->isBoolean() && left->get<bool>() == right.get<bool>();
}

bool writesChangeNothing(size_t writeCount) {
    for (size_t i = 0; i < writeCount; i++) {
        bool last = true;
        for (size_t later = i + 1; later < writeCount; later++)
            last = last && writes[later].variable != writes[i].variable;
        if (last && !sameContent(writes[i].variable->value, writes[i].value)) return false;
    }
    return true;
}

} // namespace

bool runSlice(BytecodeThread &thread, bool native) {
    const BytecodeChunk &chunk = *thread.chunk;
    if (thread.link == nullptr || thread.pc >= chunk.instructions.size()) return false;
    switch (chunk.instructions[thread.pc].op) {
    case BytecodeOp::Wait:
    case BytecodeOp::BroadcastAndWait:
    case BytecodeOp::PlaySoundUntilDone:
    case BytecodeOp::CallNativeBlocking:
    case BytecodeOp::CallNativeBlockingValue:
        thread.jitSuppressOnce = native;
        return false;
    default:
        break;
    }
    if (chunk.pollScore.size() != chunk.instructions.size()) preparePollInfo(chunk);

    int8_t &score = chunk.pollScore[thread.pc];
    static uint32_t skipped = 0;
    if (score <= giveUpScore && ++skipped % retryInterval != 0) return false;

    size_t writeCount = 0;
    Counters counters;
    const BytecodeIndex start = thread.pc;
    const bool yielded = interpret(thread, writeCount, counters);
    if (yielded) {
        BytecodeExecutor::sliceIdle = !thread.finished && thread.pc == start && counters.popped == 0 && !counters.changed && writesChangeNothing(writeCount);
        for (size_t i = 0; i < writeCount; i++)
            writes[i].variable->value = std::move(writes[i].value);
        if (counters.popped != 0) thread.valueStack.resize(thread.valueStack.size() - counters.popped);
        if (counters.changed) thread.valueStack.back() = Value(counters.top);
        if (score < bestScore) score++;
    } else if (score > giveUpScore) {
        score--;
    }
    return yielded;
}

} // namespace BytecodePoll
