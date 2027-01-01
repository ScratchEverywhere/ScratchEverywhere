#pragma once
#include "bytecode_jit.hpp"
#include <atomic>

#ifdef SE_JIT

#include "blockExecutor.hpp"
#include "bytecode_analysis.hpp"
#include "ir/lir.hpp"
#include "ir/lir_caps.hpp"
#include "jit_word.hpp"
#include "renderer.hpp"
#include "runtime.hpp"
#include "runtime/data/blueprint.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <log.hpp>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>

namespace BytecodeJitInternal {

constexpr uint32_t maxSlots = 2048;
constexpr uint32_t maxPromoted = 1024;
constexpr uint32_t promotedWords = maxPromoted / 64;
inline long forcedYieldEvery() {
    static const long every = [] {
        const char *p = std::getenv("SE_JIT_FORCEYIELD");
        return p != nullptr ? std::max(1L, std::atol(p)) : 0L;
    }();
    return every;
}
inline uint32_t pollInterval() { return forcedYieldEvery() > 0 ? 1 : 1024; }

struct StrEntry {
    enum Kind : uint8_t { Opaque,
                          Const,
                          Temp,
                          Variable,
                          ValueRef,
                          Letter };
    Kind kind = Opaque;
    uint32_t constant = 0;
    uint8_t valueKind = 0;
    uint32_t valuePosition = 0;
};

struct EntryDescriptor {
    uint32_t numbers = 0;
    uint32_t booleans = 0;
    uint32_t strings = 0;
    std::vector<uint8_t> valueIsNumber;
    std::vector<uint8_t> valueKinds;
    std::vector<uint32_t> loadVariables;
};

struct ValueEntry {
    enum Kind : uint8_t { Opaque,
                          Number,
                          Constant,
                          Like,
                          VarValue,
                          Argument,
                          Temp,
                          Boolean,
                          ListItem
    };
    Kind kind = Opaque;
    uint32_t constant = 0;
};

struct StringOp {
    enum Kind : uint8_t { PushVariable,
                          StoreVariable,
                          AppendVariable,
                          Compare,
                          CallStringString,
                          CallStringStringBool,
                          CallStringNumber,
                          CallNumberStringString,
                          CallSpriteStringNumber,
                          CallSpriteStringBool,
                          CallSpriteString,
                          CallSpriteStringStringValue,
                          VoidString,
                          VoidStringNumber,
                          LetterOfVariable,
                          LengthOfVariable,
                          LetterOf,
                          LengthOf,
                          LetterOfString,
                          LengthOfString,
                          ValueToString,
                          StringToValue,
                          LetterOfJoin,
                          StringToNumber,
                          JoinToValue,
                          JoinToNumber,
                          Contains };
    Kind kind = PushVariable;
    BytecodeCompareKind compare = BytecodeCompareKind::Equals;
    void *fn = nullptr;
    bool join = false;
    uint32_t variable = 0;
    StrEntry a, b;
    uint32_t aPosition = 0, bPosition = 0;
    ValueEntry value;
    uint32_t valuePosition = 0;
    uint32_t outPosition = 0;
    uint32_t numberIn = 0;
    uint32_t numberOut = 0;
    mutable void *sensingSprite = nullptr;
    mutable void *sensingVariable = nullptr;
    mutable size_t sensingCount = 0;
    mutable uint64_t sensingEpoch = ~uint64_t(0);
};

struct ShadowDescriptor {
    uint32_t variable = 0;
    ValueEntry entry;
    uint32_t position = 0;
};

struct CompareDescriptor {
    BytecodeCompareKind kind = BytecodeCompareKind::Equals;
    ValueEntry a, b;
    uint32_t aPosition = 0, bPosition = 0;
    mutable Value memoA, memoB;
    mutable bool memoValid = false, memoResult = false;
    mutable uint16_t memoMisses = 0;
};

struct ValueCallDescriptor {
    void (*fn)(Sprite *, const Value &) = nullptr;
    bool (*fnBool)(const Value &) = nullptr;
    bool (*fnSpriteBool)(Sprite *, const Value &) = nullptr;
    uint32_t index = 0;
    ValueEntry second;
    uint32_t secondPosition = 0;
    ValueEntry item;
    uint32_t itemPosition = 0;
};

struct ListOpDescriptor {
    uint32_t list = 0;
    bool keepText = false;
    uint32_t indexPosition = 0;
    ValueEntry index;
    ValueEntry item;
    uint32_t itemPosition = 0;
    ValueEntry deleteAt;
};

struct InlineFrame {
    uint32_t procedure = 0;
    uint32_t callPc = 0;
    uint32_t argCount = 0;
    uint32_t valueStart = 0;
    bool wantsValue = false;
};

struct ExitDescriptor {
    std::vector<InlineFrame> frames;
    uint32_t pc = 0;
    uint32_t result = 0;
    uint32_t numbers = 0;
    uint32_t booleans = 0;
    std::vector<ValueEntry> values;
    std::vector<StrEntry> strings;
    bool suppressReentry = false;
};

struct CallCheck {
    uint32_t index = 0;
    uint32_t constant = 0;
    uint8_t kind = 0;
};

struct CallDescriptor {
    ExitDescriptor *state = nullptr;
    uint32_t callPc = 0;
    uint32_t procedure = 0;
    uint32_t argCount = 0;
    bool wantsValue = false;
    uint32_t calleeEntry = 0;
    bool leanKinds = false;
    bool lean = false;
    const BytecodeProcedure *proc = nullptr;
    bool procWarp = false;
    bool recursive = false;
    uint32_t numbers = 0, booleans = 0, values = 0;
    std::vector<CallCheck> checks;
    int32_t continuation = -1;
    int32_t restore = -1;
    bool resultNumber = true;
    uint32_t argNumbers = 0, argPlain = 0;
    uint32_t argBoxed = 0;
};

struct TrigPair {
    double angle = std::numeric_limits<double>::quiet_NaN();
    double sine = 0;
    double cosine = 0;
};

struct ReturnDescriptor {
    ExitDescriptor *state = nullptr;
    uint32_t pc = 0;
    bool isReturn = false;
    uint8_t resultMode = 0;
    uint32_t resultPosition = 0;
};

inline std::atomic<size_t> &liveCodeBytes() {
    static std::atomic<size_t> bytes{0};
    return bytes;
}

struct Code;

inline constexpr uint32_t constantPoolSize = 64;

inline constexpr uint32_t maxStrs = 64;
inline constexpr int32_t noLetter = 128;

namespace Dirty {
inline constexpr int64_t Untouched = 0;
inline constexpr int64_t Shadow = 1;
inline constexpr int64_t String = 2;
inline constexpr int64_t RawNumber = 3;
inline constexpr int64_t ValueNumber = 4;
inline constexpr int64_t Constant = 5;
inline constexpr bool numeric(int64_t kind) { return kind >= RawNumber; }
inline constexpr bool plainNumber(int64_t kind) { return kind == RawNumber || kind == ValueNumber; }
} // namespace Dirty

struct alignas(64) Context {
    BytecodeThread *thread = nullptr;
    const BytecodeChunk *chunk = nullptr;
    const Code *code = nullptr;
    void *sprite = nullptr;
    Timer *timer = nullptr;
    bool *timerStarted = nullptr;
    uint32_t numberBase = 0;
    uint32_t booleanBase = 0;
    uint32_t stringBase = 0;
    uint32_t valueBase = 0;
    uint32_t nativeDepth = 0;
    uint32_t saveTop = 0;
    uint32_t lazyDepth = 0;
    uint32_t tempHigh = 0;
    intptr_t secondListBase = 0;
    intptr_t secondListCount = 0;
    uint64_t shadowUsed[promotedWords] = {};
    uint32_t warp = 0;
    uint32_t argNumbers = 0, argPlain = 0;
    int64_t dirty[maxPromoted];
    double slots[maxSlots];
    List *const *lists = nullptr;
    uint32_t strHigh = 0;
    uint32_t stringExcess = 0;
    uint32_t depthLimit = 0;
    uint32_t saveCap = 0;
    double *savePtr = nullptr;
    bool *threadWarp = nullptr;
    BytecodeIndex *pendingRecursive = nullptr;
    uint64_t stringVariableUsed[promotedWords] = {};
    double one = 1.0;
    double loadedNumber[maxPromoted];
    uint8_t plainLoaded[maxPromoted];
    uint8_t numericTagged[maxPromoted];
    static constexpr size_t maxArgumentKeys = 32;
    uint32_t argTexts = 0;
    uint32_t argTextIds[maxArgumentKeys];
    uint32_t argKeys[maxArgumentKeys];
    uint32_t argLetterCounts[maxArgumentKeys];
    const char *argLetters[maxArgumentKeys];
    int32_t letters[maxStrs];
    uint32_t argLetterSetsKnown = 0;
    uint32_t argLetterSets[maxArgumentKeys][noLetter / 32 + 1];
    double pool[constantPoolSize];
    static constexpr size_t maxLoopLists = 8;
    intptr_t loopLists[maxLoopLists * 2];
    intptr_t loopWords[10];
    double loopFloats[24];
    static constexpr size_t maxLoopFixed = 24, maxLoopFixedWords = 12, maxLoopLevels = 12;
    double loopFixed[maxLoopFixed];
    intptr_t loopFixedWords[maxLoopFixedWords];
    intptr_t loopCounters[maxLoopLevels];
};

struct Code {
    void *machine = nullptr;
    const BytecodeJitLir::BackendOps *ops = nullptr;
    BytecodeAnalysis *analysis = nullptr;
    std::shared_ptr<void> analysisOwner;
    mutable std::vector<uint16_t> loopHeat;
    mutable std::vector<uint8_t> loopTried;
    BytecodeJitLir::Word (*fn)(Context *, BytecodeJitLir::Word) = nullptr;

    std::vector<EntryDescriptor> entries;
    std::deque<ExitDescriptor> exits;
    std::deque<uint32_t> loopExits;
    std::deque<ListOpDescriptor> listOps;
    std::deque<ValueCallDescriptor> valueCalls;
    std::deque<ShadowDescriptor> shadows;
    std::vector<uint8_t> constantIsNumber;
    std::vector<uint8_t> constantNumberKind;
    std::vector<uint8_t> constantNotNumeric;
    std::vector<uint8_t> constantCompareNumber;
    std::vector<uint32_t> constantKeys;
    std::deque<StringOp> stringOps;
    std::deque<std::array<uint8_t, noLetter + 1>> letterTables;
    std::deque<double> doubles;
    std::deque<TrigPair> trigPairs;
    std::deque<CompareDescriptor> compares;
    std::deque<CallDescriptor> calls;
    std::deque<ReturnDescriptor> returns;
    std::vector<int32_t> entryIdAt;
    std::vector<void *> entryTable;
    std::vector<uint32_t> promoted;
    std::vector<uint32_t> storedVariables;
    struct TextValue {
        std::shared_ptr<const std::string> text;
        Value value;
    };
    mutable std::vector<TextValue> textValues;
    std::vector<uint8_t> strictNaN;
    std::vector<double> pool;
    uint32_t slotBooleans = 0;
    uint32_t slotValues = 0;
    uint32_t slotVariables = 0;

    size_t machineBytes = 0;

    ~Code() {
        if (machine != nullptr && ops != nullptr) BytecodeJitLir::freeMachine(*ops, machine);
        liveCodeBytes().fetch_sub(machineBytes, std::memory_order_relaxed);
    }
};

} // namespace BytecodeJitInternal

struct BytecodeJitCode : BytecodeJitInternal::Code {};

#endif
