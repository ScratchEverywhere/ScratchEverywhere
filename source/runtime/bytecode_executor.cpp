#include "bytecode_executor.hpp"
#include <cstdio>
#include <map>
#include <unordered_map>
#include "bytecode_jit.hpp"
#include "bytecode_poll.hpp"
#include "blockExecutor.hpp"
#include "math.hpp"
#include "renderer.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <log.hpp>
#include <random>
#include <replay.hpp>
#ifdef ENABLE_AUDIO
#include <audiostack.hpp>
#endif

std::vector<BytecodeThread *> BytecodeExecutor::threads;

namespace {
struct ThreadKey {
    const Sprite *sprite;
    const Block *hat;
    bool operator==(const ThreadKey &o) const { return sprite == o.sprite && hat == o.hat; }
};
struct ThreadKeyHash {
    size_t operator()(const ThreadKey &k) const {
        const size_t a = reinterpret_cast<uintptr_t>(k.sprite), b = reinterpret_cast<uintptr_t>(k.hat);
        return (a * 0x9E3779B97F4A7C15ull) ^ ((b + (a >> 7)) * 0xC2B2AE3D27D4EB4Full);
    }
};
std::unordered_map<ThreadKey, BytecodeThread *, ThreadKeyHash> threadIndex;
struct HatEntry {
    const BytecodeChunk *chunk;
    BytecodeIndex entry;
};
std::unordered_map<const Block *, HatEntry> hatEntryCache;

void unindexThread(BytecodeThread *t) {
    auto it = threadIndex.find({t->sprite, t->hatBlock});
    if (it != threadIndex.end() && it->second == t) threadIndex.erase(it);
}
} // namespace
int64_t BytecodeExecutor::fastPassesLeft = -1;
uint64_t BytecodeExecutor::fastPassesTaken = 0;
Timer *BytecodeExecutor::fastPassTimer = nullptr;
double BytecodeExecutor::fastPassWorkMs = 0;
bool BytecodeExecutor::sliceIdle = false;
bool BytecodeExecutor::passIdle = false;

bool BytecodeExecutor::fastPass(const BytecodeThread &thread) {
    if (threads.size() != 1 || threads[0] != &thread || !BlockExecutor::threads.empty() || Scratch::shouldStop || BlockExecutor::stoppedUpTo != 0) return false;
    if (thread.finished || thread.escapedToLegacy || thread.killed) return false;
    if (fastPassesLeft >= 0) {
        if (fastPassesLeft == 0) return false;
        fastPassesLeft--;
        fastPassesTaken++;
        Replay::onFastPass(fastPassesTaken);
        return true;
    }
    if (fastPassTimer == nullptr) return false;
    if (Scratch::forceRedraw && !Scratch::turbo) return false;
    if (fastPassTimer->getTimeMsDouble() >= fastPassWorkMs) return false;
    if (Scratch::turbo) Scratch::forceRedraw = false;
    Replay::recordPass();
    return true;
}

static BytecodeThread *runningThread = nullptr;

#ifdef SE_BYTECODE_STATS
std::unordered_map<const BytecodeChunk *, std::vector<BytecodeValueType>> BytecodeExecutor::factTables;

namespace {
uint64_t statsOpCounts[256] = {};
uint64_t factChecks = 0;
uint64_t factViolations = 0;

BytecodeValueType concreteTypeOf(const Variable &var, std::string &text) {
    switch (var.value.index()) {
    case 1:
        return BytecodeValueType::Number;
    case 2: {
        const auto &str = std::get<std::shared_ptr<const std::string>>(var.value);
        text = str ? *str : std::string();
        return BytecodeValueType::String;
    }
    case 3:
        return BytecodeValueType::Boolean;
    default:
        break;
    }
    const Value &value = std::get<Value>(var.value);
    if (value.isRealNumber()) return BytecodeValueType::Number;
    if (value.isStringTyped()) {
        text = value.asString();
        return BytecodeValueType::String;
    }
    if (value.isBoolean()) return BytecodeValueType::Boolean;
    if (value.isColor()) return BytecodeValueType::Color;
    return BytecodeValueType::Unknown;
}

bool factHolds(BytecodeValueType claimed, const Variable &var, BytecodeValueType &actual) {
    std::string text;
    actual = concreteTypeOf(var, text);
    switch (claimed) {
    case BytecodeValueType::NumericString:
        return actual == BytecodeValueType::String && BytecodeAnalysis::isCanonicalNumericString(text);
    case BytecodeValueType::NumberLike:
        return actual == BytecodeValueType::Number || (actual == BytecodeValueType::String && BytecodeAnalysis::isCanonicalNumericString(text));
    default:
        return actual == claimed;
    }
}

const char *factName(BytecodeValueType t) {
    switch (t) {
    case BytecodeValueType::Number:
        return "number";
    case BytecodeValueType::String:
        return "string";
    case BytecodeValueType::Boolean:
        return "boolean";
    case BytecodeValueType::Color:
        return "color";
    case BytecodeValueType::NumericString:
        return "numeric string";
    case BytecodeValueType::NumberLike:
        return "number-like";
    default:
        return "unknown";
    }
}
} // namespace

std::string BytecodeExecutor::takeStatsReport() {
    uint64_t total = 0;
    for (uint64_t c : statsOpCounts)
        total += c;

    std::vector<std::pair<uint64_t, unsigned>> ranked;
    for (unsigned i = 0; i < 256; i++) {
        if (statsOpCounts[i] != 0) ranked.emplace_back(statsOpCounts[i], i);
    }
    std::sort(ranked.rbegin(), ranked.rend());

    std::string report = " instrs=" + std::to_string(total) + " factChecks=" + std::to_string(factChecks) + " factViolations=" + std::to_string(factViolations) + " top=";
    for (size_t i = 0; i < ranked.size() && i < 6; i++) {
        if (i != 0) report += ",";
        report += std::to_string(ranked[i].second) + ":" + std::to_string(ranked[i].first);
    }
    std::fill(std::begin(statsOpCounts), std::end(statsOpCounts), 0);
    return report;
}
#endif

static uint64_t randState0 = 0;
static uint64_t randState1 = 0;

static uint64_t fastRandomNext() {
    if (randState0 == 0 && randState1 == 0) {
        std::random_device rd;
        randState0 = (static_cast<uint64_t>(rd()) << 32) ^ rd() ^ 0x9E3779B97F4A7C15ULL;
        randState1 = (static_cast<uint64_t>(rd()) << 32) ^ rd() ^ 0xBF58476D1CE4E5B9ULL;
        if (randState0 == 0) randState0 = 1;
        if (randState1 == 0) randState1 = 2;
    }

    uint64_t s1 = randState0;
    const uint64_t s0 = randState1;
    randState0 = s0;
    s1 ^= s1 << 23;
    s1 ^= s1 >> 17;
    s1 ^= s0;
    s1 ^= s0 >> 26;
    randState1 = s1;
    return randState0 + randState1;
}

void fastRandomSeed(uint64_t seed) {
    auto mix = [&seed]() {
        uint64_t z = (seed += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    };
    randState0 = mix() | 1;
    randState1 = mix() | 2;
}

static bool sfc32Active = false;
static uint32_t sfc32A = 0, sfc32B = 0, sfc32C = 0, sfc32D = 0;

static uint32_t sfc32Next() {
    uint32_t t = sfc32A + sfc32B;
    sfc32A = sfc32B ^ (sfc32B >> 9);
    sfc32B = sfc32C + (sfc32C << 3);
    sfc32C = (sfc32C << 21) | (sfc32C >> 11);
    sfc32D += 1;
    t += sfc32D;
    sfc32C += t;
    return t;
}

void fastRandomSeedSfc32(uint32_t seed) {
    sfc32A = 0x9e3779b9u;
    sfc32B = 0x243f6a88u;
    sfc32C = 0xb7e15162u;
    sfc32D = seed;
    for (int i = 0; i < 16; i++)
        sfc32Next();
    sfc32Active = true;
}

double fastRandomIntBetween(double from, double to) {
    const double span = to + 1.0 - from;
    if (span == std::floor(span) && span < 9007199254740992.0) return from + static_cast<double>(fastRandomBelow(static_cast<uint64_t>(span)));
    return from + std::floor(fastRandomDouble() * span);
}

double fastRandomDouble() {
    if (sfc32Active) return static_cast<double>(sfc32Next()) * (1.0 / 4294967296.0);
    return static_cast<double>(fastRandomNext() >> 11) * (1.0 / 9007199254740992.0);
}

uint64_t fastRandomBelow(uint64_t bound) {
    if (sfc32Active) return (static_cast<uint64_t>(sfc32Next()) * bound) >> 32;
    return fastRandomNext() % bound;
}

namespace {

#define SE_BYTECODE_COMPUTED_GOTO 0

#define SE_CASE(name) case BytecodeOp::name:
#define SE_CASE_ALIAS(name) case BytecodeOp::name:
#define SE_NEXT()                                                                                               \
    {                                                                                                           \
        if (Scratch::warpTimer && thread.withoutScreenRefresh && ++blocksSinceTimeCheck >= 64) goto checkpoint; \
        continue;                                                                                               \
    }

constexpr unsigned int MAX_LIST_ITEMS = BYTECODE_MAX_LIST_ITEMS;

Value popValue(BytecodeThread &thread, BytecodeStackKind kind) {
    switch (kind) {
    case BytecodeStackKind::Number: {
        double v = thread.numberStack.back();
        thread.numberStack.pop_back();
        return Value(v);
    }
    case BytecodeStackKind::String: {
        std::string v = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        return Value(std::move(v));
    }
    case BytecodeStackKind::Boolean: {
        bool v = thread.boolStack.back();
        thread.boolStack.pop_back();
        return Value(v);
    }
    case BytecodeStackKind::Color: {
        Color v = thread.colorStack.back();
        thread.colorStack.pop_back();
        return Value(v);
    }
    case BytecodeStackKind::Value: {
        Value v = std::move(thread.valueStack.back());
        thread.valueStack.pop_back();
        return v;
    }
    }
    return Value();
}

void pushValue(BytecodeThread &thread, BytecodeStackKind kind, const Value &v) {
    switch (kind) {
    case BytecodeStackKind::Number:
        thread.numberStack.push_back(v.get<double>());
        return;
    case BytecodeStackKind::String:
        thread.stringStack.push_back(v.get<std::string>());
        return;
    case BytecodeStackKind::Boolean:
        thread.boolStack.push_back(v.get<bool>());
        return;
    case BytecodeStackKind::Color:
        thread.colorStack.push_back(v.asColor());
        return;
    case BytecodeStackKind::Value:
        thread.valueStack.push_back(v);
        return;
    }
}

Variable *variableAt(BytecodeThread &thread, BytecodeIndex slot) {
    if (thread.link == nullptr || slot >= thread.link->variables.size()) return nullptr;
    return thread.link->variables[slot];
}

const std::string &variableIdAt(BytecodeThread &thread, BytecodeIndex varSlot);

Variable *resolveOrCreateVariable(BytecodeThread &thread, BytecodeIndex slot) {
    Variable *var = variableAt(thread, slot);
    if (var != nullptr) return var;
    if (thread.sprite == nullptr || thread.link == nullptr) return nullptr;

    Variable &newVar = BlockExecutor::createVariable(variableIdAt(thread, slot), thread.sprite);
    const_cast<BytecodeLinkTable *>(thread.link)->variables[slot] = &newVar;
    return &newVar;
}

List *listAt(BytecodeThread &thread, BytecodeIndex slot) {
    if (thread.link == nullptr || slot >= thread.link->lists.size()) return nullptr;
    return thread.link->lists[slot];
}

const std::string &stringAt(BytecodeThread &thread, BytecodeIndex idx) {
    static const std::string empty;
    if (thread.chunk == nullptr || idx >= thread.chunk->strings.size()) return empty;
    return thread.chunk->strings[idx];
}

const std::string &listIdAt(BytecodeThread &thread, BytecodeIndex listSlot) {
    if (thread.chunk == nullptr || listSlot >= thread.chunk->listSlots.size()) return stringAt(thread, invalidBytecodeIndex);
    return stringAt(thread, thread.chunk->listSlots[listSlot]);
}

const std::string &variableIdAt(BytecodeThread &thread, BytecodeIndex varSlot) {
    if (thread.chunk == nullptr || varSlot >= thread.chunk->variableSlots.size()) return stringAt(thread, invalidBytecodeIndex);
    return stringAt(thread, thread.chunk->variableSlots[varSlot]);
}

size_t resolveListIndex(const Value &indexValue, size_t size) {
    if (size == 0) return size;
    SE_LIKELY_IF(indexValue.isDouble()) {
        double d = indexValue.get<double>();
        if (!std::isfinite(d)) return size;
        double idx = std::floor(d) - 1;
        if (idx < 0 || idx >= static_cast<double>(size)) return size;
        return static_cast<size_t>(idx);
    }
    if (indexValue.isString()) {
        std::string_view indexStr = indexValue.asStringView();
        if (indexStr == "last") return size - 1;
        if (indexStr == "random" || indexStr == "any") return static_cast<size_t>(fastRandomBelow(size));
    }

    double d = indexValue.get<double>();
    if (!std::isfinite(d)) return size;
    double idx = std::floor(d) - 1;
    if (idx < 0 || idx >= static_cast<double>(size)) return size;
    return static_cast<size_t>(idx);
}

Value popListItem(BytecodeThread &thread, const BytecodeInstruction &instr) {
    Value item = popValue(thread, BytecodeStackKind::Value);
    if (instr.b == bytecodeKeepText) return item;
    item.compactText();
    return item;
}

void listInsert(List &list, const Value &index, Value item) {
    size_t pos;
    SE_LIKELY_IF(index.isDouble()) {
        double d = index.get<double>();
        if (!std::isfinite(d)) return;
        double idx = std::floor(d) - 1;
        if (idx < 0 || idx > static_cast<double>(list.items.size())) return;
        pos = static_cast<size_t>(idx);
    }
    else {
        std::string_view indexStr = index.isString() ? index.asStringView() : std::string_view();
        if (indexStr == "last") pos = list.items.size();
        else if (indexStr == "random" || indexStr == "any") pos = static_cast<size_t>(fastRandomBelow(list.items.size() + 1));
        else {
            double d = index.get<double>();
            if (!std::isfinite(d)) return;
            double idx = std::floor(d) - 1;
            if (idx < 0 || idx > static_cast<double>(list.items.size())) return;
            pos = static_cast<size_t>(idx);
        }
    }
    if (pos <= list.items.size()) {
        list.items.insert(pos, std::move(item));
        if (list.items.size() > BYTECODE_MAX_LIST_ITEMS) list.items.pop_back();
    }
}

void listDelete(List &list, const Value &index) {
    if (!index.isDouble() && index.isString()) {
        std::string_view indexStr = index.asStringView();
        if (indexStr == "all") {
            list.items.clear();
            return;
        }
        if (indexStr == "last") {
            if (!list.items.empty()) list.items.pop_back();
            return;
        }
        if (indexStr == "random" || indexStr == "any") {
            if (!list.items.empty()) list.items.erase(fastRandomBelow(list.items.size()));
            return;
        }
    }
    double d = index.get<double>();
    if (std::isfinite(d)) {
        double idx = std::floor(d) - 1;
        if (idx >= 0 && idx < static_cast<double>(list.items.size())) {
            list.items.erase(static_cast<size_t>(idx));
        }
    }
}

void listInsertThenDelete(List &list, const Value &insertAt, Value item, const Value &deleteAt) {
    const size_t size = list.items.size();
    if (insertAt.isDouble() && deleteAt.isDouble() && size < BYTECODE_MAX_LIST_ITEMS) {
        const double inserted = std::floor(insertAt.get<double>()) - 1, erased = std::floor(deleteAt.get<double>()) - 1;
        if (inserted >= 0 && inserted <= static_cast<double>(size) && erased >= 0 && erased <= static_cast<double>(size)) {
            list.items.insertThenErase(static_cast<size_t>(inserted), std::move(item), static_cast<size_t>(erased));
            return;
        }
    }
    listInsert(list, insertAt, std::move(item));
    listDelete(list, deleteAt);
}

void listReplace(List &list, const Value &index, const Value &item) {
    if (list.items.empty()) return;
    size_t pos = resolveListIndex(index, list.items.size());
    if (pos < list.items.size()) list.items.set(pos, item);
}

bool valuesEqual(const Value &a, const Value &b) { return a == b; }

size_t findInList(const ValueList &items, const Value &target) {
    double wanted;
    if (target.plainNumber(wanted)) {
        const bool textCanMatch = std::isinf(wanted);
        for (size_t i = 0; i < items.size(); i++) {
            const Value &existing = items.get(i);
            if (existing.isDouble() && !existing.isNaN()) {
                if (existing.numberRaw() == wanted) return i;
                continue;
            }
            if (existing.isString() && !textCanMatch && !existing.isNumeric()) continue;
            if (existing == target) return i;
        }
        return items.size();
    }
    if (target.isString() && !target.isNumeric()) {
        const std::string &text = StringPool::get(target.stringId());
        if (text.empty()) {
            for (size_t i = 0; i < items.size(); i++) {
                const Value &existing = items.get(i);
                if (existing.isString()) {
                    if (existing.stringId() == target.stringId()) return i;
                } else if (!existing.isDouble() && existing == target) {
                    return i;
                }
            }
            return items.size();
        }
        for (size_t i = 0; i < items.size(); i++) {
            const Value &existing = items.get(i);
            if (existing.isString()) {
                if (existing.stringId() == target.stringId() || Math::caseInsensitiveEqual(StringPool::get(existing.stringId()), text)) return i;
            } else if (existing.isDouble() && std::isfinite(existing.numberRaw())) {
                continue;
            } else if (existing == target) {
                return i;
            }
        }
        return items.size();
    }
    for (size_t i = 0; i < items.size(); i++) {
        if (items.get(i) == target) return i;
    }
    return items.size();
}

ScriptThread *acquireScriptThread() {
    ScriptThread *t;
    if (!Pools::threads.empty()) {
        t = Pools::threads.back();
        Pools::threads.pop_back();
    } else {
        t = new ScriptThread();
    }
    return t;
}

void releaseScriptThread(ScriptThread *t) {
    t->clear();
    Pools::threads.push_back(t);
}

bool legacyThreadFinished(uint64_t legacyId) {
    for (ScriptThread *t : BlockExecutor::threads) {
        if (t->id == legacyId) return t->finished;
    }
    return true;
}

void killLegacyThread(uint64_t legacyId) {
    for (ScriptThread *t : BlockExecutor::threads) {
        if (t->id == legacyId) {
            t->finished = true;
            return;
        }
    }
}

void fillBridgeBlock(Block &block, BytecodeThread &thread, BytecodeIndex opSlot) {
    const BytecodeIndex start = thread.chunk->paramKindsStart[opSlot];
    const BytecodeIndex count = thread.chunk->paramKindsCount[opSlot];

    std::vector<Value> args(count);
    for (BytecodeIndex i = count; i-- > 0;) {
        args[i] = popValue(thread, thread.chunk->paramKinds[start + i]);
    }

    block.inputs.reserve(count);
    block.inputMap.reserve(count);
    for (BytecodeIndex i = 0; i < count; i++) {
        const std::string &name = stringAt(thread, thread.chunk->paramNames[start + i]);
        block.inputs.push_back({name, ParsedInput(args[i])});
        block.inputMap[name] = &block.inputs.back().second;
    }
}

void copyArguments(BytecodeThread &thread, ScriptThread &target) {
    target.MyBlocksVariablen.clear();
    if (thread.callStack.empty()) return;

    const BytecodeCallFrame &frame = thread.callStack.back();
    const BytecodeProcedure &proc = thread.chunk->procedures[frame.procedureIndex];
    const size_t argsStart = frame.stackBase >= frame.argCount ? static_cast<size_t>(frame.stackBase - frame.argCount) : 0;
    for (BytecodeIndex i = 0; i < proc.argumentNamesCount; i++) {
        const size_t index = argsStart + i;
        target.MyBlocksVariablen[stringAt(thread, proc.argumentNamesStart + i)] = (i < frame.argCount && index < thread.valueStack.size()) ? thread.valueStack[index] : Value();
    }
}

BlockResult invokeHandler(BytecodeThread &thread, const BlockFunc *handler, Block *block, Value *outValue) {
    if (thread.bridgeThread == nullptr) {
        thread.bridgeThread = acquireScriptThread();
        thread.bridgeThread->sprite = thread.sprite;
    }

    thread.bridgeThread->finished = false;
    thread.bridgeThread->blockHat = thread.hatBlock;
    thread.bridgeThread->id = thread.id;
    thread.bridgeThread->originId = thread.id;

    return (*handler)(block, thread.bridgeThread, thread.sprite, outValue);
}

BlockResult callGenericNative(BytecodeThread &thread, BytecodeIndex opSlot, Value *outValue) {
    const BlockFunc *handler = (thread.link && opSlot < thread.link->opcodes.size()) ? thread.link->opcodes[opSlot] : nullptr;

    Block bridgeBlock;
    fillBridgeBlock(bridgeBlock, thread, opSlot);

    if (handler == nullptr) {
        if (outValue) *outValue = Value();
        return BlockResult::CONTINUE;
    }

    const BlockResult result = invokeHandler(thread, handler, &bridgeBlock, outValue);
    Scratch::resetInput(&bridgeBlock);
    return result;
}

bool tryPositionalYield(BytecodeThread &thread, BytecodeIndex opSlot, bool &waits) {
    if (thread.link == nullptr || opSlot >= thread.link->positional.size()) return false;
    const BytecodePositionalFn &fn = thread.link->positional[opSlot];
    const BytecodeIndex start = thread.chunk->paramKindsStart[opSlot], count = thread.chunk->paramKindsCount[opSlot];
    const auto &kinds = thread.chunk->paramKinds;
    if (fn.n_yield && count == 1 && kinds[start] == BytecodeStackKind::Number) {
        const double num = thread.numberStack.back();
        thread.numberStack.pop_back();
        waits = fn.n_yield(thread.sprite, std::isnan(num) ? 0.0 : num);
        return true;
    }
    if (fn.ns_yield && count == 2 && kinds[start] == BytecodeStackKind::Number && kinds[start + 1] == BytecodeStackKind::String) {
        const double num = thread.numberStack.back();
        thread.numberStack.pop_back();
        const std::string str = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        waits = fn.ns_yield(thread.sprite, std::isnan(num) ? 0.0 : num, str);
        return true;
    }
    return false;
}

bool tryPositionalVoid(BytecodeThread &thread, const BytecodePositionalFn &fn, BytecodeIndex start, BytecodeIndex count) {
    const auto &kinds = thread.chunk->paramKinds;
    if (fn.v_void && count == 1 && kinds[start] == BytecodeStackKind::Value) {
        Value a = std::move(thread.valueStack.back());
        thread.valueStack.pop_back();
        fn.v_void(thread.sprite, a);
        return true;
    }
    if (fn.voidFn && count == 0) {
        fn.voidFn(thread.sprite);
        return true;
    }
    if (fn.n_void && count == 1 && kinds[start] == BytecodeStackKind::Number) {
        double a = thread.numberStack.back();
        thread.numberStack.pop_back();
        fn.n_void(thread.sprite, a);
        return true;
    }
    if (fn.nn_void && count == 2 && kinds[start] == BytecodeStackKind::Number && kinds[start + 1] == BytecodeStackKind::Number) {
        double b = thread.numberStack.back();
        thread.numberStack.pop_back();
        double a = thread.numberStack.back();
        thread.numberStack.pop_back();
        fn.nn_void(thread.sprite, a, b);
        return true;
    }
    if (fn.s_void && count == 1 && kinds[start] == BytecodeStackKind::String) {
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        fn.s_void(thread.sprite, a);
        return true;
    }
    if (fn.sn_void && count == 2 && kinds[start] == BytecodeStackKind::String && kinds[start + 1] == BytecodeStackKind::Number) {
        double num = thread.numberStack.back();
        thread.numberStack.pop_back();
        std::string str = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        fn.sn_void(thread.sprite, str, num);
        return true;
    }
    if (fn.c_void && count == 1 && kinds[start] == BytecodeStackKind::Color) {
        Color a = thread.colorStack.back();
        thread.colorStack.pop_back();
        fn.c_void(thread.sprite, a);
        return true;
    }
    return false;
}

bool tryPositionalReturning(BytecodeThread &thread, const BytecodePositionalFn &fn, BytecodeIndex start, BytecodeIndex count, BytecodeStackKind returnKind) {
    const auto &kinds = thread.chunk->paramKinds;
    if (count == 0) {
        if (fn.sprite_n && returnKind == BytecodeStackKind::Number) {
            thread.numberStack.push_back(fn.sprite_n(thread.sprite));
            return true;
        }
        if (fn.sprite_b && returnKind == BytecodeStackKind::Boolean) {
            thread.boolStack.push_back(fn.sprite_b(thread.sprite));
            return true;
        }
        if (fn.sprite_s && returnKind == BytecodeStackKind::String) {
            thread.stringStack.push_back(fn.sprite_s(thread.sprite));
            return true;
        }
        return false;
    }
    if (fn.v_b && count == 1 && returnKind == BytecodeStackKind::Boolean && kinds[start] == BytecodeStackKind::Value) {
        Value a = std::move(thread.valueStack.back());
        thread.valueStack.pop_back();
        thread.boolStack.push_back(fn.v_b(a));
        return true;
    }
    if (fn.spriteSS_v && count == 2 && returnKind == BytecodeStackKind::Value && kinds[start] == BytecodeStackKind::String && kinds[start + 1] == BytecodeStackKind::String) {
        std::string b = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        thread.valueStack.push_back(fn.spriteSS_v(thread.sprite, a, b));
        return true;
    }
    if (fn.nn_n && count == 2 && returnKind == BytecodeStackKind::Number && kinds[start] == BytecodeStackKind::Number && kinds[start + 1] == BytecodeStackKind::Number) {
        double b = thread.numberStack.back();
        thread.numberStack.pop_back();
        double a = thread.numberStack.back();
        thread.numberStack.pop_back();
        thread.numberStack.push_back(fn.nn_n(a, b));
        return true;
    }
    if (fn.n_n && count == 1 && returnKind == BytecodeStackKind::Number && kinds[start] == BytecodeStackKind::Number) {
        double a = thread.numberStack.back();
        thread.numberStack.pop_back();
        thread.numberStack.push_back(fn.n_n(a));
        return true;
    }
    if (fn.b_b && count == 1 && returnKind == BytecodeStackKind::Boolean && kinds[start] == BytecodeStackKind::Boolean) {
        bool a = thread.boolStack.back();
        thread.boolStack.pop_back();
        thread.boolStack.push_back(fn.b_b(a));
        return true;
    }
    if (fn.bb_b && count == 2 && returnKind == BytecodeStackKind::Boolean && kinds[start] == BytecodeStackKind::Boolean && kinds[start + 1] == BytecodeStackKind::Boolean) {
        bool b = thread.boolStack.back();
        thread.boolStack.pop_back();
        bool a = thread.boolStack.back();
        thread.boolStack.pop_back();
        thread.boolStack.push_back(fn.bb_b(a, b));
        return true;
    }
    if (fn.ss_s && count == 2 && returnKind == BytecodeStackKind::String && kinds[start] == BytecodeStackKind::String && kinds[start + 1] == BytecodeStackKind::String) {
        std::string b = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        thread.stringStack.push_back(fn.ss_s(a, b));
        return true;
    }
    if (fn.ss_b && count == 2 && returnKind == BytecodeStackKind::Boolean && kinds[start] == BytecodeStackKind::String && kinds[start + 1] == BytecodeStackKind::String) {
        std::string b = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        thread.boolStack.push_back(fn.ss_b(a, b));
        return true;
    }
    if (fn.s_n && count == 1 && returnKind == BytecodeStackKind::Number && kinds[start] == BytecodeStackKind::String) {
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        thread.numberStack.push_back(fn.s_n(a));
        return true;
    }
    if (fn.ns_s && count == 2 && returnKind == BytecodeStackKind::String && kinds[start] == BytecodeStackKind::Number && kinds[start + 1] == BytecodeStackKind::String) {
        std::string b = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        double a = thread.numberStack.back();
        thread.numberStack.pop_back();
        thread.stringStack.push_back(fn.ns_s(a, b));
        return true;
    }
    if (fn.spriteS_n && count == 1 && returnKind == BytecodeStackKind::Number && kinds[start] == BytecodeStackKind::String) {
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        thread.numberStack.push_back(fn.spriteS_n(thread.sprite, a));
        return true;
    }
    if (fn.spriteS_b && count == 1 && returnKind == BytecodeStackKind::Boolean && kinds[start] == BytecodeStackKind::String) {
        std::string a = std::move(thread.stringStack.back());
        thread.stringStack.pop_back();
        thread.boolStack.push_back(fn.spriteS_b(thread.sprite, a));
        return true;
    }
    if (fn.spriteV_b && count == 1 && returnKind == BytecodeStackKind::Boolean && kinds[start] == BytecodeStackKind::Value) {
        const Value a = popValue(thread, BytecodeStackKind::Value);
        thread.boolStack.push_back(fn.spriteV_b(thread.sprite, a));
        return true;
    }
    return false;
}

void sortSpritesAfterReorder(int lo, int hi) {
    for (int i = lo; i <= hi; i++) {
        Scratch::sprites[i]->layer = (static_cast<int>(Scratch::sprites.size()) - 1) - i;
    }
    BlockExecutor::sortSprites = true;
}

void applyEffect(Sprite *sprite, BytecodeEffect effect, double amount, bool set) {
    switch (effect) {
    case BytecodeEffect::Color:
        sprite->colorEffect = set ? amount : sprite->colorEffect + amount;
        break;
    case BytecodeEffect::Fisheye:
        sprite->fisheyeEffect = set ? amount : sprite->fisheyeEffect + amount;
        break;
    case BytecodeEffect::Whirl:
        sprite->whirlEffect = set ? amount : sprite->whirlEffect + amount;
        break;
    case BytecodeEffect::Pixelate:
        sprite->pixelateEffect = set ? amount : sprite->pixelateEffect + amount;
        break;
    case BytecodeEffect::Mosaic:
        sprite->mosaicEffect = set ? amount : sprite->mosaicEffect + amount;
        break;
    case BytecodeEffect::Brightness:
        sprite->brightnessEffect = std::clamp(set ? amount : sprite->brightnessEffect + amount, -100.0, 100.0);
        break;
    case BytecodeEffect::Ghost:
        sprite->ghostEffect = std::clamp(set ? amount : sprite->ghostEffect + amount, 0.0, 100.0);
        break;
    }
    if (sprite->visible) Scratch::forceRedraw = true;
}

void goToFrontBack(Sprite *sprite, uint32_t mode) {
    if (sprite->isStage) return;
    int currentIndex = (static_cast<int>(Scratch::sprites.size()) - 1) - sprite->layer;
    int targetIndex = mode == 0 ? 0 : (static_cast<int>(Scratch::sprites.size()) - 2);
    if (currentIndex != targetIndex) {
        if (targetIndex < currentIndex) {
            std::rotate(Scratch::sprites.begin() + targetIndex, Scratch::sprites.begin() + currentIndex, Scratch::sprites.begin() + currentIndex + 1);
        } else {
            std::rotate(Scratch::sprites.begin() + currentIndex, Scratch::sprites.begin() + currentIndex + 1, Scratch::sprites.begin() + targetIndex + 1);
        }
        sortSpritesAfterReorder(std::min(currentIndex, targetIndex), std::max(currentIndex, targetIndex));
    }
}

void goLayers(Sprite *sprite, double num, uint32_t mode) {
    if (sprite->isStage) return;
    double signedNum = mode == 0 ? num : -num;
    int spriteCount = static_cast<int>(Scratch::sprites.size());
    int shift;
    if (std::isnan(signedNum)) shift = 0;
    else if (signedNum >= spriteCount) shift = spriteCount;
    else if (signedNum <= -spriteCount) shift = -spriteCount;
    else shift = static_cast<int>(std::floor(signedNum));

    int currentIndex = (static_cast<int>(Scratch::sprites.size()) - 1) - sprite->layer;
    int targetIndex = std::clamp<int>(currentIndex - shift, 0, static_cast<int>(Scratch::sprites.size()) - 2);

    if (targetIndex != currentIndex) {
        if (targetIndex < currentIndex) {
            std::rotate(Scratch::sprites.begin() + targetIndex, Scratch::sprites.begin() + currentIndex, Scratch::sprites.begin() + currentIndex + 1);
        } else {
            std::rotate(Scratch::sprites.begin() + currentIndex, Scratch::sprites.begin() + currentIndex + 1, Scratch::sprites.begin() + targetIndex + 1);
        }
        sortSpritesAfterReorder(std::min(currentIndex, targetIndex), std::max(currentIndex, targetIndex));
    }
}

double currentDateTime(uint32_t which) {
    switch (which) {
    case 0:
        return TimeSE::getYear();
    case 1:
        return TimeSE::getMonth();
    case 2:
        return TimeSE::getDay();
    case 3:
        return TimeSE::getDayOfWeek();
    case 4:
        return TimeSE::getHours();
    case 5:
        return TimeSE::getMinutes();
    case 6:
        return TimeSE::getSeconds();
    }
    return 0;
}

void setMonitorVisible(BytecodeThread &thread, bool list, BytecodeIndex slot, bool visible) {
    auto it = Render::monitors.find(list ? listIdAt(thread, slot) : variableIdAt(thread, slot));
    if (it != Render::monitors.end()) it->second.visible = visible;
}

double mathOpApply(BytecodeMathOp op, double value) {
    switch (op) {
    case BytecodeMathOp::Abs:
        return std::fabs(value);
    case BytecodeMathOp::Floor:
        return std::floor(value);
    case BytecodeMathOp::Ceiling:
        return std::ceil(value);
    case BytecodeMathOp::Sqrt:
        return std::sqrt(value);
    case BytecodeMathOp::Sin:
        return Math::scratchSin(value);
    case BytecodeMathOp::Cos:
        return Math::scratchCos(value);
    case BytecodeMathOp::Tan:
        return Math::scratchTan(value);
    case BytecodeMathOp::Asin:
        return Math::radiansToDegrees(std::asin(value));
    case BytecodeMathOp::Acos:
        return Math::radiansToDegrees(std::acos(value));
    case BytecodeMathOp::Atan:
        return Math::radiansToDegrees(std::atan(value));
    case BytecodeMathOp::Ln:
        return std::log(value);
    case BytecodeMathOp::Log:
        return std::log(value) / std::log(10);
    case BytecodeMathOp::Exp:
        return std::exp(value);
    case BytecodeMathOp::Pow10:
        return std::pow(10, value);
    case BytecodeMathOp::NanToZero:
        return std::isnan(value) ? 0.0 : value;
    }
    return 0;
}

} // namespace

double bytecodeMathOpApply(BytecodeMathOp op, double value) {
    return mathOpApply(op, value);
}

void bytecodeListInsert(List &list, const Value &index, Value item) { listInsert(list, index, std::move(item)); }
void bytecodeListDelete(List &list, const Value &index) { listDelete(list, index); }
void bytecodeListInsertThenDelete(List &list, const Value &insertAt, Value item, const Value &deleteAt) { listInsertThenDelete(list, insertAt, std::move(item), deleteAt); }
void bytecodeListReplace(List &list, const Value &index, const Value &item) { listReplace(list, index, item); }

void bytecodeApplyEffect(Sprite *sprite, uint32_t effect, double amount, bool set) {
    applyEffect(sprite, static_cast<BytecodeEffect>(effect), amount, set);
}
size_t bytecodeFindInList(const ValueList &items, const Value &target) {
    return findInList(items, target);
}

void bytecodeGoToFrontBack(Sprite *sprite, uint32_t mode) {
    goToFrontBack(sprite, mode);
}

void bytecodeGoLayers(Sprite *sprite, double amount, uint32_t mode) {
    goLayers(sprite, amount, mode);
}

void bytecodeSetMonitorVisible(BytecodeThread &thread, bool list, BytecodeIndex slot, bool visible) {
    setMonitorVisible(thread, list, slot, visible);
}

Value bytecodeListValue(BytecodeThread &thread, BytecodeIndex slot) {
    const std::string &id = listIdAt(thread, slot);
    return BlockExecutor::getListValue(id, thread.sprite);
}

double bytecodeCurrentDateTime(uint32_t which) {
    return currentDateTime(which);
}

void fastRandomSaveState(uint64_t &state0, uint64_t &state1, uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d, bool &sfcActive) {
    state0 = randState0;
    state1 = randState1;
    a = sfc32A;
    b = sfc32B;
    c = sfc32C;
    d = sfc32D;
    sfcActive = sfc32Active;
}

void fastRandomRestoreState(uint64_t state0, uint64_t state1, uint32_t a, uint32_t b, uint32_t c, uint32_t d, bool sfcActive) {
    randState0 = state0;
    randState1 = state1;
    sfc32A = a;
    sfc32B = b;
    sfc32C = c;
    sfc32D = d;
    sfc32Active = sfcActive;
}

static inline void leaveProcedure(BytecodeThread &thread, bool returnsValue) {
    const BytecodeCallFrame frame = thread.callStack.back();
    thread.callStack.pop_back();

    Value ret;
    if (returnsValue && frame.wantsValue && !thread.valueStack.empty()) {
        ret = std::move(thread.valueStack.back());
        thread.valueStack.pop_back();
    }
    thread.withoutScreenRefresh = frame.previousWarp;

    const size_t base = frame.stackBase >= frame.argCount ? static_cast<size_t>(frame.stackBase - frame.argCount) : 0;
    if (thread.valueStack.size() > base) thread.valueStack.resize(base);

    if (frame.wantsValue) thread.valueStack.push_back(std::move(ret));
    thread.pc = frame.returnInstruction;
}

static bool isRedrawCheck(const std::vector<BytecodeInstruction> &instructions, BytecodeIndex pc) {
    return pc + 1 < instructions.size() && instructions[pc].op == BytecodeOp::ConvertValueToBoolean && instructions[pc + 1].op == BytecodeOp::JumpIfFalse && instructions[pc + 1].b == bytecodeSkipRedraw;
}

static void resumeAfterWait(BytecodeThread &thread) {
    thread.pc++;
    const auto &instructions = thread.chunk->instructions;
    BytecodeIndex next = thread.pc;
    size_t depth = thread.callStack.size();
    for (int jumps = 0; next < instructions.size();) {
        if (instructions[next].op == BytecodeOp::Jump && jumps++ < 16) next = instructions[next].a;
        else if (instructions[next].op == BytecodeOp::Halt && instructions[next].a != 1 && depth > 0) {
            const BytecodeCallFrame &frame = thread.callStack[depth - 1];
            if (!frame.wantsValue) next = frame.returnInstruction;
            else if (isRedrawCheck(instructions, frame.returnInstruction)) next = instructions[frame.returnInstruction + 1].a;
            else break;
            depth--;
        } else break;
    }
    if (next >= instructions.size() || instructions[next].op != BytecodeOp::Yield) return;
    while (thread.callStack.size() > depth) {
        const bool unusedResult = thread.callStack.back().wantsValue;
        leaveProcedure(thread, false);
        if (unusedResult) thread.valueStack.pop_back();
    }
    thread.pc = next + 1;
}

void BytecodeExecutor::runThread(BytecodeThread &thread) {
    sliceIdle = false;
    if (thread.finished || thread.escapedToLegacy) return;
    if (thread.heldFrameMs == BlockExecutor::frameClockMs) {
        sliceIdle = true;
        return;
    }

    Timer executionTimer(false);
    bool timerStarted = false;
    unsigned int blocksSinceTimeCheck = 0;
#ifdef SE_JIT
    const int32_t *jitEntries = nullptr;
    if (BytecodeJit::enabled() && thread.chunk != nullptr && thread.link != nullptr) {
        if (!thread.chunk->jitTried) BytecodeJit::compile(*thread.chunk, *thread.link);
        if (thread.chunk->jit) jitEntries = thread.chunk->jitEntryAt.data();
    }
    const bool native = jitEntries != nullptr;
#else
    constexpr bool native = false;
#endif
    if (thread.chunk != nullptr && !(native && thread.jitSuppressOnce) && !Scratch::shouldStop && BytecodePoll::runSlice(thread, native)) return;
#ifdef SE_BYTECODE_STATS
    const std::vector<BytecodeValueType> *facts = nullptr;
    if (const auto it = factTables.find(thread.chunk); it != factTables.end()) facts = &it->second;
#endif

    for (;;) {
        if (thread.finished || thread.escapedToLegacy || Scratch::shouldStop) goto done;
        if (thread.chunk == nullptr || thread.pc >= thread.chunk->instructions.size()) {
            thread.finished = true;
            goto done;
        }

#ifdef SE_JIT
        if (jitEntries != nullptr) {
            if (thread.jitSuppressOnce) {
                thread.jitSuppressOnce = false;
            } else {
                const int32_t jitEntry = jitEntries[thread.pc];
                if (jitEntry >= 0) {
#if defined(SE_JIT_EXEC_LOG)
                    thread.nativeEntries++;
                    const BytecodeJit::Result res = BytecodeJit::run(*thread.chunk, thread, static_cast<uint32_t>(jitEntry), executionTimer, timerStarted);
                    if (res == BytecodeJit::Result::Yield) {
                        thread.nativeYields++;
                        goto done;
                    }
                    if (thread.finished) {
                        thread.nativeHalts++;
                    } else {
                        thread.nativeDeopts++;
                    }
                    continue;
#else
                    if (BytecodeJit::run(*thread.chunk, thread, static_cast<uint32_t>(jitEntry), executionTimer, timerStarted) == BytecodeJit::Result::Yield) goto done;
                    continue;
#endif
                }
            }
        }
#endif
#if defined(SE_JIT_EXEC_LOG)
        thread.interpreterSteps++;
#endif

        const BytecodeInstruction &instr = thread.chunk->instructions[thread.pc];
#ifdef SE_BYTECODE_STATS
        statsOpCounts[static_cast<uint8_t>(instr.op)]++;
        if (facts != nullptr) {
            const BytecodeValueType claimed = (*facts)[thread.pc];
            if (claimed != BytecodeValueType::Unreached && claimed != BytecodeValueType::Unknown) {
                if (const Variable *var = variableAt(thread, instr.a)) {
                    factChecks++;
                    BytecodeValueType actual;
                    if (!factHolds(claimed, *var, actual) && factViolations++ < 20) {
                        Log::logError(std::string("[fact check] instruction ") + std::to_string(thread.pc) + " (op " + std::to_string(static_cast<int>(instr.op)) + ") variable \"" +
                                      variableIdAt(thread, instr.a) + "\": analysis said " + factName(claimed) + ", it is " + factName(actual));
                    }
                }
            }
        }
#endif

        switch (instr.op) {

            SE_CASE(Nop)
            thread.pc++;
            SE_NEXT();

            SE_CASE(PushConstNumber)
            thread.numberStack.push_back(thread.chunk->numberConstants[instr.a]);
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushConstString)
            thread.stringStack.push_back(thread.chunk->stringConstants[instr.a]);
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushConstBoolean)
            thread.boolStack.push_back(thread.chunk->boolConstants[instr.a]);
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushConstColor)
            thread.colorStack.push_back(thread.chunk->colorConstants[instr.a]);
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushConstValue)
            thread.valueStack.push_back(thread.chunk->constants[instr.a]);
            thread.pc++;
            SE_NEXT();

            SE_CASE(PushVarNumber)
            thread.numberStack.push_back(BlockExecutor::getVariableValueAs<double>(variableAt(thread, instr.a)));
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushVarString)
            thread.stringStack.push_back(BlockExecutor::getVariableValueAs<std::string>(variableAt(thread, instr.a)));
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushVarBoolean)
            thread.boolStack.push_back(BlockExecutor::getVariableValueAs<bool>(variableAt(thread, instr.a)));
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushVarColor)
            thread.colorStack.push_back(BlockExecutor::getVariableValueAs<Color>(variableAt(thread, instr.a)));
            thread.pc++;
            SE_NEXT();
            SE_CASE(PushVarValue)
            thread.valueStack.push_back(BlockExecutor::getVariableValueAs<Value>(variableAt(thread, instr.a)));
            thread.pc++;
            SE_NEXT();

            SE_CASE(PushList)
            thread.valueStack.push_back(BlockExecutor::getListValue(listIdAt(thread, instr.a), thread.sprite));
            thread.pc++;
            SE_NEXT();

            SE_CASE(PushArg) {
                Value v;
                if (!thread.callStack.empty()) {
                    const BytecodeCallFrame &frame = thread.callStack.back();
                    if (frame.stackBase >= frame.argCount && instr.a < frame.argCount) {
                        const size_t idx = static_cast<size_t>(frame.stackBase - frame.argCount) + instr.a;
                        if (idx < thread.valueStack.size()) v = thread.valueStack[idx];
                    }
                }
                thread.valueStack.push_back(std::move(v));
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(StoreVarNumber) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                double v = thread.numberStack.back();
                thread.numberStack.pop_back();
                if (var) var->value = v;
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(StoreVarString) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                std::string v = std::move(thread.stringStack.back());
                thread.stringStack.pop_back();
                if (var) var->value = std::make_shared<std::string>(std::move(v));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(StoreVarBoolean) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                bool v = thread.boolStack.back();
                thread.boolStack.pop_back();
                if (var) var->value = v;
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(AppendVarString) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                std::string suffix = std::move(thread.stringStack.back());
                thread.stringStack.pop_back();
                if (var) {
                    auto *current = std::get_if<std::shared_ptr<const std::string>>(&var->value);
                    if (current != nullptr && *current && current->use_count() == 1) {
                        Math::appendString(const_cast<std::string &>(**current), suffix);
                    } else {
                        std::string joined = BlockExecutor::getVariableValueAs<std::string>(var);
                        Math::appendString(joined, suffix);
                        var->value = std::make_shared<std::string>(std::move(joined));
                    }
                }
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(StoreVarColor) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                Color v = thread.colorStack.back();
                thread.colorStack.pop_back();
                if (var) var->value = Value(v);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(StoreVarValue) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                Value v = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                if (var) var->value = v;
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(ChangeVarNumber) {
                Variable *var = resolveOrCreateVariable(thread, instr.a);
                double delta = thread.numberStack.back();
                thread.numberStack.pop_back();
                if (var) {
                    double current = BlockExecutor::getVariableValueAs<double>(var);
                    var->value = current + delta;
                }
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(AddToList) {
                List *list = listAt(thread, instr.a);
                Value item = popListItem(thread, instr);
                if (list && list->items.size() < MAX_LIST_ITEMS) list->items.push_back(std::move(item));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(DeleteFromList) {
                List *list = listAt(thread, instr.a);
                Value index = popValue(thread, BytecodeStackKind::Value);
                if (list) listDelete(*list, index);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(DeleteAllOfList) {
                List *list = listAt(thread, instr.a);
                if (list) list->items.clear();
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(InsertInList) {
                List *list = listAt(thread, instr.a);
                Value index = popValue(thread, BytecodeStackKind::Value);
                Value item = popListItem(thread, instr);
                if (list) listInsert(*list, index, std::move(item));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(InsertThenDelete) {
                List *list = listAt(thread, instr.a);
                const Value deleteAt = popValue(thread, BytecodeStackKind::Value);
                const Value insertAt = popValue(thread, BytecodeStackKind::Value);
                Value item = popListItem(thread, instr);
                if (list) listInsertThenDelete(*list, insertAt, std::move(item), deleteAt);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ReplaceInList) {
                List *list = listAt(thread, instr.a);
                Value index = popValue(thread, BytecodeStackKind::Value);
                Value item = popListItem(thread, instr);
                if (list) listReplace(*list, index, item);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ItemOfList) {
                List *list = listAt(thread, instr.a);
                Value index = popValue(thread, BytecodeStackKind::Value);
                Value result;
                if (list && !list->items.empty()) {
                    size_t pos = resolveListIndex(index, list->items.size());
                    if (pos < list->items.size()) result = list->items.get(pos);
                }
                thread.valueStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ItemNumOfList) {
                List *list = listAt(thread, instr.a);
                Value item = popValue(thread, BytecodeStackKind::Value);
                double result = 0;
                if (list) {
                    const size_t found = findInList(list->items, item);
                    if (found < list->items.size()) result = static_cast<double>(found + 1);
                }
                thread.numberStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(LengthOfList) {
                List *list = listAt(thread, instr.a);
                thread.numberStack.push_back(list ? static_cast<double>(list->items.size()) : 0.0);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ListContainsItem) {
                List *list = listAt(thread, instr.a);
                Value item = popValue(thread, BytecodeStackKind::Value);
                bool found = false;
                if (list) found = findInList(list->items, item) < list->items.size();
                thread.boolStack.push_back(found);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(ShowListMonitor)
            SE_CASE_ALIAS(HideListMonitor) {
                setMonitorVisible(thread, true, instr.a, instr.op == BytecodeOp::ShowListMonitor);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ShowVariableMonitor)
            SE_CASE_ALIAS(HideVariableMonitor) {
                setMonitorVisible(thread, false, instr.a, instr.op == BytecodeOp::ShowVariableMonitor);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(CallNative)
            SE_CASE_ALIAS(CallNativeNumber)
            SE_CASE_ALIAS(CallNativeString)
            SE_CASE_ALIAS(CallNativeBoolean)
            SE_CASE_ALIAS(CallNativeColor)
            SE_CASE_ALIAS(CallNativeValue) {
                BytecodeIndex opSlot = instr.a;
                BytecodeIndex start = thread.chunk->paramKindsStart[opSlot];
                BytecodeIndex count = thread.chunk->paramKindsCount[opSlot];
                const BytecodePositionalFn &fn = (thread.link && opSlot < thread.link->positional.size()) ? thread.link->positional[opSlot] : BytecodePositionalFn{};

                if (instr.op == BytecodeOp::CallNative) {
                    if (!tryPositionalVoid(thread, fn, start, count)) {
                        const BlockResult result = callGenericNative(thread, opSlot, nullptr);
                        if (result == BlockResult::RETURN || (thread.bridgeThread && thread.bridgeThread->finished)) {
                            thread.finished = true;
                            goto done;
                        }
                    }
                    thread.pc++;
                    SE_NEXT();
                }

                BytecodeStackKind returnKind = instr.op == BytecodeOp::CallNativeNumber    ? BytecodeStackKind::Number
                                               : instr.op == BytecodeOp::CallNativeString  ? BytecodeStackKind::String
                                               : instr.op == BytecodeOp::CallNativeBoolean ? BytecodeStackKind::Boolean
                                               : instr.op == BytecodeOp::CallNativeColor   ? BytecodeStackKind::Color
                                                                                           : BytecodeStackKind::Value;

                if (!tryPositionalReturning(thread, fn, start, count, returnKind)) {
                    Value result;
                    callGenericNative(thread, opSlot, &result);
                    pushValue(thread, returnKind, result);
                }
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(CallNativeBlocking)
            SE_CASE_ALIAS(CallNativeBlockingValue) {
                const BytecodeIndex opSlot = instr.a;
                bool waits = false;
                if (thread.blockingBlock == nullptr && instr.op == BytecodeOp::CallNativeBlocking && tryPositionalYield(thread, opSlot, waits)) {
                    if (waits) {
                        resumeAfterWait(thread);
                        thread.heldFrameMs = BlockExecutor::frameClockMs;
                        goto done;
                    }
                    thread.pc++;
                    SE_NEXT();
                }
                const BlockFunc *handler = (thread.link && opSlot < thread.link->opcodes.size()) ? thread.link->opcodes[opSlot] : nullptr;

                if (thread.blockingBlock == nullptr) {
                    thread.blockingBlock = std::make_shared<Block>();
                    fillBridgeBlock(*thread.blockingBlock, thread, opSlot);
                    thread.blockingBlock->opcode = stringAt(thread, thread.chunk->opcodeSlots[opSlot]);
                }

                Value result;
                BlockResult handlerResult = BlockResult::CONTINUE;
                if (handler != nullptr) handlerResult = invokeHandler(thread, handler, thread.blockingBlock.get(), &result);

                if (handlerResult == BlockResult::REPEAT) goto done;

                if (thread.bridgeThread) thread.bridgeThread->eraseState(thread.blockingBlock.get());
                Scratch::resetInput(thread.blockingBlock.get());
                const bool shouldStop = handlerResult == BlockResult::RETURN || (thread.bridgeThread && thread.bridgeThread->finished);

                thread.blockingBlock.reset();

                if (instr.op == BytecodeOp::CallNativeBlockingValue) thread.valueStack.push_back(std::move(result));

                if (shouldStop) {
                    thread.finished = true;
                    goto done;
                }
                if (handlerResult == BlockResult::CONTINUE_IMMEDIATELY) resumeAfterWait(thread);
                else thread.pc++;
                SE_NEXT();
            }

            SE_CASE(CallProcedure)
            SE_CASE_ALIAS(CallProcedureValue) {
                const BytecodeIndex procIndex = instr.a;
                const BytecodeIndex argCount = instr.b;

                if (thread.callStack.size() >= MAX_CALL_DEPTH) {
                    thread.pc++;
                    SE_NEXT();
                }

                const BytecodeProcedure &proc = thread.chunk->procedures[procIndex];

                if (!thread.withoutScreenRefresh && !proc.runWithoutScreenRefresh && thread.pendingRecursiveCallPc != thread.pc) {
                    if (bytecodeIsRecursiveCall(*thread.chunk, thread.callStack, procIndex, thread.pc)) {
                        thread.pendingRecursiveCallPc = thread.pc;
                        goto done;
                    }
                }
                thread.pendingRecursiveCallPc = invalidBytecodeIndex;

                BytecodeCallFrame frame;
                frame.procedureIndex = procIndex;
                frame.returnInstruction = thread.pc + 1;
                frame.stackBase = static_cast<BytecodeIndex>(thread.valueStack.size());
                frame.argCount = argCount;
                frame.wantsValue = (instr.op == BytecodeOp::CallProcedureValue);
                frame.previousWarp = thread.withoutScreenRefresh;

                thread.callStack.push_back(frame);
                thread.withoutScreenRefresh = thread.withoutScreenRefresh || proc.runWithoutScreenRefresh;
                thread.pc = proc.entryInstruction;
                SE_NEXT();
            }

            SE_CASE(Return) {
                if (thread.callStack.empty()) {
                    thread.finished = true;
                    goto done;
                }

                leaveProcedure(thread, true);
                SE_NEXT();
            }

            SE_CASE(CallLegacyReporter) {
                BytecodeIndex slot = instr.a;
                Block *reporterBlock = (thread.link && slot < thread.link->escapeBlocks.size()) ? thread.link->escapeBlocks[slot] : nullptr;
                if (reporterBlock == nullptr) {
                    thread.valueStack.push_back(Value());
                    thread.pc++;
                    SE_NEXT();
                }

                if (thread.bridgeThread == nullptr) {
                    thread.bridgeThread = acquireScriptThread();
                    thread.bridgeThread->sprite = thread.sprite;
                }
                thread.bridgeThread->id = thread.id;
                thread.bridgeThread->originId = thread.id;
                thread.bridgeThread->blockHat = thread.hatBlock;
                copyArguments(thread, *thread.bridgeThread);

                Value outValue;
                BlockResult result = reporterBlock->blockFunction(reporterBlock, thread.bridgeThread, thread.sprite, &outValue);
                if (result == BlockResult::REPEAT) {
                    goto done;
                }
                Scratch::resetInput(reporterBlock);
                thread.valueStack.push_back(outValue);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(CallLegacyStatement) {
                BytecodeIndex slot = instr.a;
                Block *stmtBlock = (thread.link && slot < thread.link->escapeBlocks.size()) ? thread.link->escapeBlocks[slot] : nullptr;
                if (stmtBlock == nullptr) {
                    thread.pc++;
                    SE_NEXT();
                }

                if (thread.bridgeThread == nullptr) {
                    thread.bridgeThread = acquireScriptThread();
                    thread.bridgeThread->sprite = thread.sprite;
                }
                thread.bridgeThread->id = thread.id;
                thread.bridgeThread->originId = thread.id;
                thread.bridgeThread->blockHat = thread.hatBlock;
                thread.bridgeThread->nextBlock = nullptr;
                copyArguments(thread, *thread.bridgeThread);

                Value outValue;
                BlockResult result = stmtBlock->blockFunction(stmtBlock, thread.bridgeThread, thread.sprite, &outValue);
                if (result == BlockResult::REPEAT) {
                    goto done;
                }
                Scratch::resetInput(stmtBlock);

                if (result == BlockResult::RETURN) {
                    thread.finished = true;
                    goto done;
                }

                if (result == BlockResult::CONTINUE_IMMEDIATELY) {
                    Block *resumeAt = thread.bridgeThread->nextBlock;
                    if (resumeAt == nullptr) {
                        thread.finished = true;
                        goto done;
                    }
                    ScriptThread *newThread = BlockExecutor::startThread(thread.sprite, resumeAt, true);
                    if (newThread == nullptr) {
                        thread.finished = true;
                        goto done;
                    }
                    newThread->nextBlock = resumeAt;
                    newThread->withoutScreenRefresh = thread.withoutScreenRefresh;
                    newThread->originId = thread.id;
                    for (auto &[stateBlock, state] : thread.bridgeThread->states)
                        newThread->states[stateBlock] = state;
                    thread.bridgeThread->states.clear();
                    thread.legacyThread = newThread;
                    thread.legacyThreadId = newThread->id;
                    thread.escapedToLegacy = true;
                    thread.finished = true;
                    goto done;
                }

                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(EscapeToLegacyThread) {
                BytecodeIndex slot = instr.a;
                Block *escapeBlock = (thread.link && slot < thread.link->escapeBlocks.size()) ? thread.link->escapeBlocks[slot] : nullptr;
                if (escapeBlock == nullptr) {
                    thread.finished = true;
                    goto done;
                }

                ScriptThread *newThread = BlockExecutor::startThread(thread.sprite, escapeBlock, true);
                if (newThread == nullptr) {
                    thread.finished = true;
                    goto done;
                }
                newThread->withoutScreenRefresh = thread.withoutScreenRefresh;
                newThread->originId = thread.id;
                copyArguments(thread, *newThread);

                thread.legacyThread = newThread;
                thread.legacyThreadId = newThread->id;
                thread.escapedToLegacy = true;
                thread.finished = true;
                goto done;
            }

            SE_CASE(ConvertNumberToValue) {
                double v = thread.numberStack.back();
                thread.numberStack.pop_back();
                thread.valueStack.push_back(Value(v));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertStringToValue) {
                if (thread.pc + 1 < static_cast<BytecodeIndex>(thread.chunk->instructions.size()) &&
                    thread.chunk->instructions[thread.pc + 1].op == BytecodeOp::ConvertValueToNumber) {
                    const std::string &str = thread.stringStack.back();
                    const auto parsed = Math::parseNumber(str);
                    const double num = parsed.has_value() ? *parsed : 0.0;
                    thread.stringStack.pop_back();
                    thread.numberStack.push_back(num);
                    thread.pc += 2;
                    SE_NEXT();
                }
                std::string v = std::move(thread.stringStack.back());
                thread.stringStack.pop_back();
                thread.valueStack.push_back(Value(std::move(v)));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertBooleanToValue) {
                bool v = thread.boolStack.back();
                thread.boolStack.pop_back();
                thread.valueStack.push_back(Value(v));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertColorToValue) {
                Color v = thread.colorStack.back();
                thread.colorStack.pop_back();
                thread.valueStack.push_back(Value(v));
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertValueToNumber) {
                Value v = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                thread.numberStack.push_back(v.get<double>());
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertValueToString) {
                Value v = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                thread.stringStack.push_back(v.get<std::string>());
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertValueToBoolean) {
                Value v = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                thread.boolStack.push_back(v.get<bool>());
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ConvertValueToColor) {
                Value v = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                thread.colorStack.push_back(v.asColor());
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(Jump)
            thread.pc = instr.a;
            SE_NEXT();
            SE_CASE(JumpIfFalse) {
                bool v = thread.boolStack.back();
                thread.boolStack.pop_back();
                thread.pc = v ? thread.pc + 1 : instr.a;
                SE_NEXT();
            }
            SE_CASE(JumpIfTrue) {
                bool v = thread.boolStack.back();
                thread.boolStack.pop_back();
                thread.pc = v ? instr.a : thread.pc + 1;
                SE_NEXT();
            }

            SE_CASE(JumpIfNumCompareFalse)
            SE_CASE_ALIAS(JumpIfNumCompareTrue) {
                double op2 = thread.numberStack.back();
                thread.numberStack.pop_back();
                double op1 = thread.numberStack.back();
                thread.numberStack.pop_back();
                bool result;
                const BytecodeCompareKind kind = static_cast<BytecodeCompareKind>(instr.b);
                const bool nan1 = std::isnan(op1), nan2 = std::isnan(op2);
                if (nan1 || nan2) {
                    result = kind == BytecodeCompareKind::Equals ? (nan1 && nan2)
                             : kind == BytecodeCompareKind::Less ? (nan2 && !nan1)
                                                                 : (nan1 && !nan2);
                } else {
                    switch (kind) {
                    case BytecodeCompareKind::Equals:
                        result = op1 == op2;
                        break;
                    case BytecodeCompareKind::Less:
                        result = op1 < op2;
                        break;
                    default:
                        result = op1 > op2;
                        break;
                    }
                }
                const bool shouldJump = (instr.op == BytecodeOp::JumpIfNumCompareTrue) ? result : !result;
                thread.pc = shouldJump ? instr.a : thread.pc + 1;
                SE_NEXT();
            }

            SE_CASE(RepeatCheck) {
                if (thread.valueStack.empty()) {
                    thread.pc = instr.a;
                    SE_NEXT();
                }
                const double remaining = std::round(thread.valueStack.back().get<double>()) - 1.0;
                if (remaining < 0.0) {
                    thread.valueStack.pop_back();
                    thread.pc = instr.a;
                    SE_NEXT();
                }
                thread.valueStack.back() = Value(remaining);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ForEachCheck) {
                if (thread.valueStack.size() < 2) {
                    thread.pc = instr.a;
                    SE_NEXT();
                }
                const double bound = thread.valueStack[thread.valueStack.size() - 2].get<double>();
                const double preCounter = thread.valueStack.back().get<double>();
                if (preCounter >= bound) {
                    thread.valueStack.pop_back();
                    thread.valueStack.pop_back();
                    thread.pc = instr.a;
                    SE_NEXT();
                }
                const double counter = preCounter + 1.0;
                thread.valueStack.back() = Value(counter);
                Variable *var = variableAt(thread, instr.b);
                if (var) var->value = counter;
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(SetForEachBound) {
                const double bound = thread.numberStack.back();
                thread.numberStack.pop_back();
                if (thread.valueStack.size() >= 2) thread.valueStack[thread.valueStack.size() - 2] = Value(bound);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(Wait) {
                if (!thread.isSleeping) {
                    double seconds = thread.numberStack.back();
                    thread.numberStack.pop_back();
                    thread.sleepTimer = seconds;
                    thread.waitStartMs = BlockExecutor::frameClockMs;
                    thread.isSleeping = true;
                    Scratch::forceRedraw = true;
                    if (!thread.withoutScreenRefresh || Replay::replayingBaseRecording()) goto done;
                    if (thread.sleepTimer > 0.0) {
                        thread.sleepTimer = 0.0;
                        goto done;
                    }
                }
                if (BlockExecutor::frameClockMs - thread.waitStartMs >= thread.sleepTimer * 1000.0) {
                    thread.isSleeping = false;
                    thread.pc++;
                    SE_NEXT();
                }
                sliceIdle = true;
                goto done;
            }

            SE_CASE(BroadcastAndWait) {
                if (!thread.isWaitingForBroadcast) {
                    std::string broadcast = std::move(thread.stringStack.back());
                    thread.stringStack.pop_back();

                    thread.waitHandle = BlockExecutor::startBroadcastHats(broadcast);
                    if (thread.waitHandle.empty()) {
                        thread.pc++;
                        SE_NEXT();
                    }
                    thread.isWaitingForBroadcast = true;
                    goto done;
                }

                if (BlockExecutor::waitForThreads(thread.waitHandle) != BlockExecutor::ThreadWait::Over) {
                    sliceIdle = true;
                    goto done;
                }
                thread.waitHandle.clear();
                thread.isWaitingForBroadcast = false;
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(PlaySoundUntilDone) {
#ifdef ENABLE_AUDIO
                if (!thread.isWaitingForSound) {
                    Value soundValue = std::move(thread.valueStack.back());
                    thread.valueStack.pop_back();

                    std::string soundName;
                    if (!Replay::soundOff() && Scratch::resolveSoundName(thread.sprite, soundValue, thread.soundName, soundName)) {
                        thread.soundStart = Scratch::startSoundUntilDone(thread.sprite, thread.soundName, soundName);
                        thread.isWaitingForSound = true;
                        goto done;
                    }
                    thread.pc++;
                    SE_NEXT();
                }
                if (!thread.soundName.empty() && Scratch::isSoundStillPlaying(thread.soundName, thread.soundStart)) {
                    sliceIdle = true;
                    goto done;
                }
                Mixer::setAutoClean(thread.soundName, true);
                thread.soundName.clear();
                thread.isWaitingForSound = false;
                resumeAfterWait(thread);
                SE_NEXT();
#else
                thread.valueStack.pop_back();
                thread.pc++;
                SE_NEXT();
#endif
            }

            SE_CASE(LetterOf) {
                const Value strValue = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                const double indexD = std::floor(thread.numberStack.back()) - 1;
                thread.numberStack.pop_back();

                std::string result;
                if (indexD >= 0 && indexD < static_cast<double>(strValue.utf16Length())) {
                    const Value charValue = strValue.utf16CharAtValue(static_cast<size_t>(indexD));
                    if (charValue.isString()) result = charValue.get<std::string>();
                }
                thread.stringStack.push_back(std::move(result));
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(LengthOf) {
                const Value strValue = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();

                thread.numberStack.push_back(static_cast<double>(strValue.utf16Length()));
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(LetterOfVar) {
                const double indexD = std::floor(thread.numberStack.back()) - 1;
                thread.numberStack.pop_back();

                std::string result;
                Variable *var = variableAt(thread, instr.a);
                if (var != nullptr) {
                    if (const auto *str = std::get_if<std::shared_ptr<const std::string>>(&var->value)) {
                        if (indexD >= 0 && indexD < static_cast<double>(Math::utf16Length(*str))) {
                            const Value charValue = Value(*str).utf16CharAtValue(static_cast<size_t>(indexD));
                            if (charValue.isString()) result = charValue.get<std::string>();
                        }
                    } else {
                        const Value strValue = BlockExecutor::getVariableValueAs<Value>(var);
                        if (indexD >= 0 && indexD < static_cast<double>(strValue.utf16Length())) {
                            const Value charValue = strValue.utf16CharAtValue(static_cast<size_t>(indexD));
                            if (charValue.isString()) result = charValue.get<std::string>();
                        }
                    }
                }
                thread.stringStack.push_back(std::move(result));
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(LengthOfVar) {
                size_t units = 0;
                Variable *var = variableAt(thread, instr.a);
                if (var != nullptr) {
                    if (const auto *str = std::get_if<std::shared_ptr<const std::string>>(&var->value)) {
                        units = Math::utf16Length(*str);
                    } else {
                        const Value strValue = BlockExecutor::getVariableValueAs<Value>(var);
                        units = strValue.utf16Length();
                    }
                }
                thread.numberStack.push_back(static_cast<double>(units));
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(ValueEquals)
            SE_CASE_ALIAS(ValueLess)
            SE_CASE_ALIAS(ValueGreater) {
                const Value op2 = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                const Value op1 = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                thread.boolStack.push_back(instr.op == BytecodeOp::ValueEquals ? op1 == op2
                                           : instr.op == BytecodeOp::ValueLess ? op1 < op2
                                                                               : op1 > op2);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(Random) {
                Value toValue = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();
                Value fromValue = std::move(thread.valueStack.back());
                thread.valueStack.pop_back();

                const double a = fromValue.get<double>();
                const double b = toValue.get<double>();
                double result;
                if (a == b) {
                    result = a;
                } else {
                    const double from = std::min(a, b);
                    const double to = std::max(a, b);
                    if (fromValue.isScratchInt() && toValue.isScratchInt())
                        result = fastRandomIntBetween(from, to);
                    else
                        result = from + fastRandomDouble() * (to - from);
                }
                thread.numberStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(RandomInt) {
                double b = thread.numberStack.back();
                thread.numberStack.pop_back();
                double a = thread.numberStack.back();
                thread.numberStack.pop_back();
                double result;
                if (a == b) {
                    result = a;
                } else {
                    double from = std::min(a, b);
                    double to = std::max(a, b);
                    result = fastRandomIntBetween(from, to);
                }
                thread.numberStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(MathOp) {
                double v = thread.numberStack.back();
                thread.numberStack.pop_back();
                thread.numberStack.push_back(mathOpApply(static_cast<BytecodeMathOp>(instr.b), v));
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(NumEquals)
            SE_CASE_ALIAS(NumLess)
            SE_CASE_ALIAS(NumGreater) {
                double op2 = thread.numberStack.back();
                thread.numberStack.pop_back();
                double op1 = thread.numberStack.back();
                thread.numberStack.pop_back();
                bool result;
                const bool nan1 = std::isnan(op1), nan2 = std::isnan(op2);
                if (nan1 || nan2) {
                    result = instr.op == BytecodeOp::NumEquals ? (nan1 && nan2)
                             : instr.op == BytecodeOp::NumLess ? (nan2 && !nan1)
                                                               : (nan1 && !nan2);
                } else {
                    result = instr.op == BytecodeOp::NumEquals ? op1 == op2
                             : instr.op == BytecodeOp::NumLess ? op1 < op2
                                                               : op1 > op2;
                }
                thread.boolStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(StrEquals)
            SE_CASE_ALIAS(StrLess)
            SE_CASE_ALIAS(StrGreater) {
                std::string op2 = std::move(thread.stringStack.back());
                thread.stringStack.pop_back();
                std::string op1 = std::move(thread.stringStack.back());
                thread.stringStack.pop_back();
                const bool result = Value::compareStrings(instr.op == BytecodeOp::StrEquals ? 0 : instr.op == BytecodeOp::StrLess ? 1
                                                                                                                                  : 2,
                                                          op1, op2);
                thread.boolStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(SetEffectTo) {
                Value v = popValue(thread, BytecodeStackKind::Value);
                applyEffect(thread.sprite, static_cast<BytecodeEffect>(instr.b), v.get<double>(), true);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(ChangeEffectBy) {
                double amount = thread.numberStack.back();
                thread.numberStack.pop_back();
                applyEffect(thread.sprite, static_cast<BytecodeEffect>(instr.b), amount, false);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(GoToFrontBack) {
                goToFrontBack(thread.sprite, instr.b);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(GoForwardBackwardLayers) {
                double num = thread.numberStack.back();
                thread.numberStack.pop_back();
                goLayers(thread.sprite, num, instr.b);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(CostumeNumberName) {
                Sprite *sprite = thread.sprite;
                Value result = instr.b == 0 ? Value(sprite->costumes[sprite->currentCostume].name) : Value(sprite->currentCostume + 1);
                thread.valueStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }
            SE_CASE(BackdropNumberName) {
                Sprite *stage = Scratch::stageSprite;
                Value result = instr.b == 0 ? Value(stage->costumes[stage->currentCostume].name) : Value(stage->currentCostume + 1);
                thread.valueStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(SetRotationStyle)
            thread.sprite->rotationStyle = instr.b == 0 ? Sprite::LEFT_RIGHT : instr.b == 1 ? Sprite::NONE
                                                                                            : Sprite::ALL_AROUND;
            thread.pc++;
            SE_NEXT();

            SE_CASE(SetDragMode)
            thread.sprite->draggable = instr.b == 1;
            thread.pc++;
            SE_NEXT();

            SE_CASE(CurrentDateTime) {
                double result = currentDateTime(instr.b);
                thread.numberStack.push_back(result);
                thread.pc++;
                SE_NEXT();
            }

            SE_CASE(PopNumber)
            thread.numberStack.pop_back();
            thread.pc++;
            SE_NEXT();
            SE_CASE(PopString)
            thread.stringStack.pop_back();
            thread.pc++;
            SE_NEXT();
            SE_CASE(PopBoolean)
            thread.boolStack.pop_back();
            thread.pc++;
            SE_NEXT();
            SE_CASE(PopColor)
            thread.colorStack.pop_back();
            thread.pc++;
            SE_NEXT();
            SE_CASE(PopValue)
            thread.valueStack.pop_back();
            thread.pc++;
            SE_NEXT();

            SE_CASE(Yield)
            thread.pc++;
            if (thread.withoutScreenRefresh) {
                SE_NEXT();
            }
            goto done;

            SE_CASE(Halt)
            if (!thread.callStack.empty()) {
                leaveProcedure(thread, false);
                SE_NEXT();
            }
            thread.finished = true;
            goto done;

        default:
            thread.finished = true;
            goto done;
        }

    checkpoint:
        blocksSinceTimeCheck = 0;
        if (!timerStarted) {
            executionTimer.start();
            timerStarted = true;
        } else if (executionTimer.getTimeMs() > 500) {
            goto done;
        }
    }

done:;
#if defined(SE_JIT_EXEC_LOG)
    if (thread.finished && !thread.statsReported) {
        thread.statsReported = true;
        const std::string spriteName = thread.sprite ? thread.sprite->name : "<unknown>";
        Log::log("[jit exec] sprite '" + spriteName + "' hat=" + std::to_string(thread.hatInstruction) +
                 " nativeEntries=" + std::to_string(thread.nativeEntries) +
                 " nativeYields=" + std::to_string(thread.nativeYields) +
                 " nativeDeopts=" + std::to_string(thread.nativeDeopts) +
                 " nativeHalts=" + std::to_string(thread.nativeHalts) +
                 " interpreterSteps=" + std::to_string(thread.interpreterSteps));
    }
#endif
}

bool BytecodeExecutor::isRunning(Sprite *sprite, Block *hat) {
    for (BytecodeThread *t : threads) {
        if (t->sprite == sprite && t->hatBlock == hat && !t->finished && !t->escapedToLegacy) return true;
    }
    return false;
}

void BytecodeExecutor::stopThread(Sprite *sprite, Block *hat) {
    for (size_t i = 0; i < threads.size(); i++) {
        BytecodeThread *t = threads[i];
        const bool threadDone = t->escapedToLegacy ? legacyThreadFinished(t->legacyThreadId) : t->finished;
        if (!threadDone && t->sprite == sprite && t->hatBlock == hat) {
            t->finished = true;
            t->killed = true;
            if (t->escapedToLegacy) killLegacyThread(t->legacyThreadId);
            return;
        }
    }
}

void BytecodeExecutor::stopAllThreads() {
    for (BytecodeThread *t : threads) {
        if (t->bridgeThread) releaseScriptThread(t->bridgeThread);
        delete t;
    }
    threads.clear();
    threadIndex.clear();
    hatEntryCache.clear();
}

void BytecodeExecutor::buildCloneLinkTable(Sprite *clone, Sprite *original) {
    if (original == nullptr || !original->bytecode || !original->bytecodeLink) return;
    const BytecodeChunk &chunk = *original->bytecode;

    auto cloneLink = std::make_unique<BytecodeLinkTable>();
    cloneLink->opcodes = original->bytecodeLink->opcodes;
    cloneLink->positional = original->bytecodeLink->positional;
    cloneLink->escapeBlocks = original->bytecodeLink->escapeBlocks;
    cloneLink->scriptBlocks = original->bytecodeLink->scriptBlocks;

    cloneLink->variables.resize(chunk.variableSlots.size(), nullptr);
    for (size_t i = 0; i < chunk.variableSlots.size(); i++) {
        const BytecodeIndex strIdx = chunk.variableSlots[i];
        if (strIdx >= chunk.strings.size()) continue;
        cloneLink->variables[i] = BlockExecutor::getVariable(chunk.strings[strIdx], clone);
    }

    cloneLink->lists.resize(chunk.listSlots.size(), nullptr);
    for (size_t i = 0; i < chunk.listSlots.size(); i++) {
        const BytecodeIndex strIdx = chunk.listSlots[i];
        if (strIdx >= chunk.strings.size()) continue;
        const std::string &listId = chunk.strings[strIdx];

        auto listIt = clone->lists.find(listId);
        if (listIt != clone->lists.end()) {
            cloneLink->lists[i] = &listIt->second;
        } else if (Scratch::stageSprite != nullptr) {
            auto globalIt = Scratch::stageSprite->lists.find(listId);
            if (globalIt != Scratch::stageSprite->lists.end()) cloneLink->lists[i] = &globalIt->second;
        }
    }

    clone->bytecodeLink = std::move(cloneLink);
}

BytecodeThread *BytecodeExecutor::startThread(Sprite *sprite, Block *hat, bool shouldRestart) {
    const BytecodeChunk *chunk = sprite->bytecodeChunk();
    const BytecodeLinkTable *link = sprite->bytecodeLink.get();
    if (chunk == nullptr || link == nullptr) return nullptr;

    BytecodeIndex entry = invalidBytecodeIndex;
    auto cached = hatEntryCache.find(hat);
    if (cached != hatEntryCache.end() && cached->second.chunk == chunk) {
        entry = cached->second.entry;
    } else {
        const auto &scriptBlocks = link->scriptBlocks;
        for (size_t i = 0; i < chunk->scripts.size() && i < scriptBlocks.size(); i++) {
            if (scriptBlocks[i] == hat) {
                entry = chunk->scripts[i].entryInstruction;
                break;
            }
        }
        if (entry != invalidBytecodeIndex) hatEntryCache[hat] = {chunk, entry};
    }
    if (entry == invalidBytecodeIndex) return nullptr;

    size_t restartIndex = static_cast<size_t>(-1);
    const auto existing = threadIndex.find({sprite, hat});
    if (existing != threadIndex.end()) {
        BytecodeThread *t = existing->second;
        const bool threadDone = t->escapedToLegacy ? legacyThreadFinished(t->legacyThreadId) : t->finished;
        if (!threadDone && !shouldRestart) return nullptr;
        if (shouldRestart) {
            const auto pos = std::find(threads.begin(), threads.end(), t);
            if (pos != threads.end()) restartIndex = static_cast<size_t>(pos - threads.begin());
        }
    }

    for (ScriptThread *t : BlockExecutor::threads) {
        if (t->sprite == sprite && t->blockHat == hat && !t->finished) {
            if (!shouldRestart) return nullptr;
            t->finished = true;
        }
    }

    BytecodeThread *newThread = new BytecodeThread();
    newThread->id = BlockExecutor::nextThreadId();
    newThread->sprite = sprite;
    newThread->chunk = chunk;
    newThread->link = link;
    newThread->pc = entry;
    newThread->hatInstruction = entry;
    newThread->hatBlock = hat;
    newThread->finished = false;

    if (restartIndex != static_cast<size_t>(-1)) {
        BytecodeThread *old = threads[restartIndex];
        if (old->escapedToLegacy) killLegacyThread(old->legacyThreadId);
        threads[restartIndex] = newThread;
        threadIndex[{sprite, hat}] = newThread;
        if (old == runningThread) {
            return newThread;
        }
        if (old->bridgeThread) releaseScriptThread(old->bridgeThread);
        delete old;
        return newThread;
    }
    threads.push_back(newThread);
    threadIndex[{sprite, hat}] = newThread;

    return newThread;
}

void BytecodeExecutor::rebuildThreadIndex() {
    threadIndex.clear();
    hatEntryCache.clear();
    for (BytecodeThread *thread : threads) {
        if (thread != nullptr && thread->sprite != nullptr && thread->hatBlock != nullptr) {
            threadIndex[{thread->sprite, thread->hatBlock}] = thread;
        }
    }
}

void BytecodeExecutor::dumpThreads() {
    std::fprintf(stderr, "[diag] %zu bytecode threads, %zu legacy threads\n", threads.size(), BlockExecutor::threads.size());
    for (const BytecodeThread *thread : threads) {
        std::fprintf(stderr, "[diag]   thread %llu sprite=%s hat=%u pc=%u finished=%d warp=%d callDepth=%zu sleeping=%d waitingBroadcast=%d waitingSound=%d escapedToLegacy=%d killed=%d",
                     static_cast<unsigned long long>(thread->id), thread->sprite != nullptr ? thread->sprite->name.c_str() : "?", static_cast<unsigned>(thread->hatInstruction), static_cast<unsigned>(thread->pc),
                     thread->finished, thread->withoutScreenRefresh ? 1 : 0, thread->callStack.size(), thread->isSleeping ? 1 : 0, thread->isWaitingForBroadcast ? 1 : 0, thread->isWaitingForSound ? 1 : 0,
                     thread->escapedToLegacy ? 1 : 0, thread->killed ? 1 : 0);
        if (thread->isWaitingForBroadcast) {
            std::fprintf(stderr, " waitingOn=[");
            for (uint64_t id : thread->waitHandle)
                std::fprintf(stderr, " %llu(%s)", static_cast<unsigned long long>(id), BlockExecutor::waitForThreads({id}) != BlockExecutor::ThreadWait::Over ? "running" : "gone");
            std::fprintf(stderr, " ]");
        }
        std::fprintf(stderr, "\n");
    }
}

void BytecodeExecutor::runThreads() {
    size_t i = 0;
    passIdle = false;
    bool idle = !threads.empty() && BlockExecutor::threads.empty();
    bool anyFinished = false;
    while (i < threads.size()) {
        BytecodeThread *thread = threads[i];

        if (BlockExecutor::startedAfterStop(thread->id)) {
            idle = false;
            i++;
            continue;
        }

        if (thread->escapedToLegacy) {
            idle = false;
            if (!legacyThreadFinished(thread->legacyThreadId)) {
                i++;
                continue;
            }

            thread->legacyThread = nullptr;
            thread->escapedToLegacy = false;

            if (thread->killed || thread->callStack.empty()) {
                thread->finished = true;
            } else {
                const BytecodeCallFrame frame = thread->callStack.back();
                thread->callStack.pop_back();

                if (frame.wantsValue) thread->valueStack.push_back(Value());

                thread->withoutScreenRefresh = frame.previousWarp;
                const size_t base = frame.stackBase >= frame.argCount ? static_cast<size_t>(frame.stackBase - frame.argCount) : 0;
                if (thread->valueStack.size() > base) thread->valueStack.resize(base);

                thread->pc = frame.returnInstruction;
                thread->finished = false;
            }
        }

        if (thread->finished) {
            anyFinished = true;
            idle = false;
            i++;
            continue;
        }

        if (BlockExecutor::firstPass) thread->waitsForFrame = false;
        if (!thread->escapedToLegacy && !thread->waitsForFrame) {
            BlockExecutor::yieldedFrame = false;
            runningThread = thread;
            runThread(*thread);
            runningThread = nullptr;
            thread->waitsForFrame = BlockExecutor::yieldedFrame;
            anyFinished = anyFinished || (thread->finished && !thread->escapedToLegacy);
            idle = idle && sliceIdle;
        }

        if (i < threads.size() && threads[i] != thread && std::find(threads.begin(), threads.end(), thread) == threads.end()) {
            if (thread->bridgeThread) releaseScriptThread(thread->bridgeThread);
            unindexThread(thread);
            delete thread;
        }

        if (Scratch::shouldStop) return;
        i++;
    }

    passIdle = idle && BlockExecutor::stoppedUpTo == 0;
    if (BlockExecutor::stoppedUpTo != 0) {
        BlockExecutor::finishStoppedThreads();
        anyFinished = true;
    }
    BlockExecutor::firstPass = false;
    removeFinished(anyFinished);
}

void BytecodeExecutor::removeFinished(bool all) {
    threads.erase(std::remove_if(threads.begin(), threads.end(),
                                 [all](BytecodeThread *thread) {
                                     if (!thread->finished || (thread->escapedToLegacy && !thread->killed) || (!all && thread->stoppedByOther)) return false;
                                     if (thread->bridgeThread) releaseScriptThread(thread->bridgeThread);
                                     unindexThread(thread);
                                     delete thread;
                                     return true;
                                 }),
                  threads.end());
}

size_t bytecodeResolveListIndex(const Value &index, size_t size) {
    return resolveListIndex(index, size);
}

// size_t bytecodeFindInList(const ValueList &items, const Value &target) {
//     return findInList(items, target);
// }
