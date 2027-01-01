#pragma once
#include "color.hpp"
#include "value.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <se_export.hpp>
#include <string>
#include <timer.hpp>
#include <vector>

// used instead of pointers to make this serializable (yay)
using BytecodeIndex = uint32_t;
inline constexpr BytecodeIndex invalidBytecodeIndex = std::numeric_limits<BytecodeIndex>::max();

inline constexpr uint16_t bytecodeCacheVersion = 22;

inline constexpr std::size_t MAX_CALL_DEPTH = 10000;
inline constexpr unsigned int BYTECODE_MAX_LIST_ITEMS = 200000;

enum class BytecodeStackKind : uint8_t {
    Number,
    String,
    Boolean,
    Color,
    Value,
};

struct SE_EXPORT BytecodeInputSignature {
    std::string name;
    BytecodeStackKind kind;
};

enum class BytecodeOp : uint8_t {
    Nop,

    PushConstNumber,
    PushConstString,
    PushConstBoolean,
    PushConstColor,
    PushConstValue,

    PushVarNumber,
    PushVarString,
    PushVarBoolean,
    PushVarColor,
    PushVarValue,
    PushList,
    PushArg,

    StoreVarNumber,
    StoreVarString,
    StoreVarBoolean,
    StoreVarColor,
    StoreVarValue,

    AppendVarString,

    ChangeVarNumber,

    AddToList,
    DeleteFromList,
    DeleteAllOfList,
    InsertInList,
    InsertThenDelete,
    ReplaceInList,
    ItemOfList,
    ItemNumOfList,
    LengthOfList,
    ListContainsItem,

    ShowListMonitor,
    HideListMonitor,
    ShowVariableMonitor,
    HideVariableMonitor,

    CallNative, // no return
    CallNativeNumber,
    CallNativeString,
    CallNativeBoolean,
    CallNativeColor,
    CallNativeValue,
    CallNativeBlocking,
    CallNativeBlockingValue,

    CallProcedure,
    CallProcedureValue,
    Return,

    CallLegacyReporter,
    CallLegacyStatement,

    EscapeToLegacyThread,

    ConvertNumberToValue,
    ConvertStringToValue,
    ConvertBooleanToValue,
    ConvertColorToValue,

    ConvertValueToNumber,
    ConvertValueToString,
    ConvertValueToBoolean,
    ConvertValueToColor,

    Jump,
    JumpIfFalse,
    JumpIfTrue,

    JumpIfNumCompareFalse,
    JumpIfNumCompareTrue,

    RepeatCheck,
    ForEachCheck,
    SetForEachBound,
    Wait,
    BroadcastAndWait,
    PlaySoundUntilDone,

    RandomInt,
    LetterOf,
    LengthOf,
    LetterOfVar,
    LengthOfVar,
    MathOp,

    ValueEquals,
    ValueLess,
    ValueGreater,
    Random,
    NumEquals,
    NumLess,
    NumGreater,

    StrEquals,
    StrLess,
    StrGreater,

    SetEffectTo,
    ChangeEffectBy,
    GoToFrontBack,
    GoForwardBackwardLayers,
    CostumeNumberName,
    BackdropNumberName,

    SetRotationStyle,

    SetDragMode,
    CurrentDateTime,

    PopNumber,
    PopString,
    PopBoolean,
    PopColor,
    PopValue,

    Yield,
    Halt,
};

inline constexpr BytecodeIndex bytecodeKeepText = 1;
inline constexpr BytecodeIndex bytecodeSkipRedraw = 1;

struct SE_EXPORT BytecodeInstruction {
    BytecodeOp op = BytecodeOp::Nop;
    BytecodeIndex a = invalidBytecodeIndex;
    BytecodeIndex b = invalidBytecodeIndex;
};

struct SE_EXPORT BytecodeProcedure {
    BytecodeIndex procCodeIndex = invalidBytecodeIndex;
    BytecodeIndex entryInstruction = invalidBytecodeIndex;
    BytecodeIndex argCount = 0;
    bool runWithoutScreenRefresh = false;

    BytecodeIndex argumentNamesStart = invalidBytecodeIndex;
    BytecodeIndex argumentNamesCount = 0;
};

struct SE_EXPORT BytecodeScript {
    BytecodeIndex opcodeIndex = invalidBytecodeIndex;
    BytecodeIndex entryInstruction = invalidBytecodeIndex;
    BytecodeIndex blockOrdinal = invalidBytecodeIndex;
};

struct BytecodeJitCode;

struct SE_EXPORT BytecodeChunk {
    std::vector<BytecodeInstruction> instructions;

    std::vector<double> numberConstants;
    std::vector<std::string> stringConstants;
    std::vector<bool> boolConstants;
    std::vector<Color> colorConstants;
    std::vector<Value> constants;

    std::vector<std::string> strings;

    std::vector<BytecodeIndex> opcodeSlots;
    std::vector<BytecodeIndex> variableSlots;
    std::vector<BytecodeIndex> listSlots;

    std::vector<BytecodeStackKind> paramKinds;
    std::vector<BytecodeIndex> paramNames;
    std::vector<BytecodeIndex> paramKindsStart;
    std::vector<BytecodeIndex> paramKindsCount;

    std::vector<BytecodeProcedure> procedures;
    std::vector<BytecodeScript> scripts;

    std::vector<BytecodeIndex> escapeBlockOrdinals;

    std::vector<BytecodeIndex> callSitePcs;
    std::vector<BytecodeIndex> callSiteDepths;
    uint32_t callSiteDepth(BytecodeIndex pc) const {
        auto it = std::lower_bound(callSitePcs.begin(), callSitePcs.end(), pc);
        return (it != callSitePcs.end() && *it == pc) ? callSiteDepths[static_cast<size_t>(it - callSitePcs.begin())] : 0;
    }

    std::vector<BytecodeIndex> escapeWriteStart;
    std::vector<BytecodeIndex> escapeWriteCount;
    std::vector<BytecodeIndex> escapeWrittenVariables;

#ifdef SE_JIT
    mutable bool jitTried = false;
    mutable std::shared_ptr<BytecodeJitCode> jit;
    mutable std::vector<std::shared_ptr<BytecodeJitCode>> jitRegions;
    mutable std::vector<int32_t> jitEntryAt;
#endif
    mutable std::vector<int8_t> pollScore;
    mutable std::vector<uint8_t> pureNatives;

    BytecodeIndex internString(const std::string &s) {
        for (BytecodeIndex i = 0; i < strings.size(); ++i) {
            if (strings[i] == s) return i;
        }
        strings.push_back(s);
        return static_cast<BytecodeIndex>(strings.size() - 1);
    }
};

class Sprite;

using BytecodePositionalFnNN_N = double (*)(double, double);
using BytecodePositionalFnN_N = double (*)(double);
using BytecodePositionalFnB_B = bool (*)(bool);
using BytecodePositionalFnBB_B = bool (*)(bool, bool);
using BytecodePositionalFnSS_S = std::string (*)(const std::string &, const std::string &);
using BytecodePositionalFnSS_B = bool (*)(const std::string &, const std::string &);
using BytecodePositionalFnS_N = double (*)(const std::string &);
using BytecodePositionalFnNS_S = std::string (*)(double, const std::string &);

using BytecodePositionalFnVoid = void (*)(Sprite *);
using BytecodePositionalFnN_Void = void (*)(Sprite *, double);
using BytecodePositionalFnNN_Void = void (*)(Sprite *, double, double);
using BytecodePositionalFnS_Void = void (*)(Sprite *, const std::string &);
using BytecodePositionalFnSN_Void = void (*)(Sprite *, const std::string &, double);
using BytecodePositionalFnC_Void = void (*)(Sprite *, Color);

using BytecodePositionalFnN_Yield = bool (*)(Sprite *, double);
using BytecodePositionalFnNS_Yield = bool (*)(Sprite *, double, const std::string &);

using BytecodePositionalFnSpriteS_N = double (*)(Sprite *, const std::string &);
using BytecodePositionalFnSpriteS_B = bool (*)(Sprite *, const std::string &);

using BytecodePositionalFnSprite_N = double (*)(Sprite *);
using BytecodePositionalFnSprite_B = bool (*)(Sprite *);
using BytecodePositionalFnSprite_S = std::string (*)(Sprite *);

using BytecodePositionalFnV_Void = void (*)(Sprite *, const Value &);
using BytecodePositionalFnV_B = bool (*)(const Value &);
using BytecodePositionalFnSpriteV_B = bool (*)(Sprite *, const Value &);
using BytecodePositionalFnSpriteSS_V = Value (*)(Sprite *, const std::string &, const std::string &);

struct SE_EXPORT BytecodePositionalFn {
    BytecodePositionalFnNN_N nn_n = nullptr;
    BytecodePositionalFnN_N n_n = nullptr;
    BytecodePositionalFnB_B b_b = nullptr;
    BytecodePositionalFnBB_B bb_b = nullptr;
    BytecodePositionalFnSS_S ss_s = nullptr;
    BytecodePositionalFnSS_B ss_b = nullptr;
    BytecodePositionalFnS_N s_n = nullptr;
    BytecodePositionalFnNS_S ns_s = nullptr;

    BytecodePositionalFnVoid voidFn = nullptr;
    BytecodePositionalFnN_Void n_void = nullptr;
    BytecodePositionalFnNN_Void nn_void = nullptr;
    BytecodePositionalFnS_Void s_void = nullptr;
    BytecodePositionalFnSN_Void sn_void = nullptr;
    BytecodePositionalFnC_Void c_void = nullptr;

    BytecodePositionalFnN_Yield n_yield = nullptr;
    BytecodePositionalFnNS_Yield ns_yield = nullptr;

    BytecodePositionalFnSpriteS_N spriteS_n = nullptr;
    BytecodePositionalFnSpriteS_B spriteS_b = nullptr;

    BytecodePositionalFnSprite_N sprite_n = nullptr;
    BytecodePositionalFnSprite_B sprite_b = nullptr;
    BytecodePositionalFnSprite_S sprite_s = nullptr;
    BytecodePositionalFnV_Void v_void = nullptr;
    BytecodePositionalFnV_B v_b = nullptr;
    BytecodePositionalFnSpriteV_B spriteV_b = nullptr;
    BytecodePositionalFnSpriteSS_V spriteSS_v = nullptr;
};

enum class BytecodeMathOp : uint8_t {
    Abs,
    Floor,
    Ceiling,
    Sqrt,
    Sin,
    Cos,
    Tan,
    Asin,
    Acos,
    Atan,
    Ln,
    Log,
    Exp,
    Pow10,
    NanToZero,
};

enum class BytecodeCompareKind : uint8_t {
    Equals,
    Less,
    Greater,
};

enum class BytecodeEffect : uint8_t {
    Color,
    Fisheye,
    Whirl,
    Pixelate,
    Mosaic,
    Brightness,
    Ghost,
};

struct BlockFunc;
struct Variable;
struct List;
struct Block;
struct ScriptThread;

template <typename T>
class SharedVector {
  public:
    size_t size() const { return data_->size(); }
    bool empty() const { return data_->empty(); }
    const T &operator[](size_t index) const { return (*data_)[index]; }
    const T *begin() const { return data_->data(); }
    const T *end() const { return data_->data() + data_->size(); }
    void reserve(size_t count) { mutableData().reserve(count); }
    void push_back(const T &value) { mutableData().push_back(value); }
    void push_back(T &&value) { mutableData().push_back(std::move(value)); }
    void clear() {
        if (data_.use_count() > 1) data_ = std::make_shared<std::vector<T>>();
        else data_->clear();
    }
    size_t capacity() const { return data_->capacity(); }
    const void *storage() const { return data_.get(); }

  private:
    std::vector<T> &mutableData() {
        if (data_.use_count() > 1) data_ = std::make_shared<std::vector<T>>(*data_);
        return *data_;
    }
    std::shared_ptr<std::vector<T>> data_ = std::make_shared<std::vector<T>>();
};

struct SE_EXPORT BytecodeLinkTable {
    SharedVector<const BlockFunc *> opcodes;
    SharedVector<BytecodePositionalFn> positional;
    SharedVector<Block *> escapeBlocks;
    SharedVector<Block *> scriptBlocks;

    std::vector<Variable *> variables;
    std::vector<List *> lists;
};

// runtime stuff:

class Sprite;

struct BytecodeThread;

struct SE_EXPORT BytecodeCallFrame {
    BytecodeIndex procedureIndex = invalidBytecodeIndex;
    BytecodeIndex returnInstruction = invalidBytecodeIndex;
    BytecodeIndex stackBase = 0;
    BytecodeIndex argCount = 0;
    bool wantsValue = false;
    bool previousWarp = false;
};

inline bool bytecodeIsRecursiveCall(const BytecodeChunk &chunk, const std::vector<BytecodeCallFrame> &callStack, BytecodeIndex procedure, BytecodeIndex callPc) {
    uint32_t between = chunk.callSiteDepth(callPc);
    for (size_t i = callStack.size(); i-- > 0;) {
        if (between > 5) return false;
        const BytecodeCallFrame &frame = callStack[i];
        if (frame.procedureIndex == procedure) return true;
        between += 1 + chunk.callSiteDepth(frame.returnInstruction - 1);
    }
    return false;
}

struct SE_EXPORT BytecodeThread {
    uint64_t id = 0;
    Sprite *sprite = nullptr;
    const BytecodeChunk *chunk = nullptr;
    const BytecodeLinkTable *link = nullptr;

    BytecodeIndex pc = invalidBytecodeIndex;
    BytecodeIndex hatInstruction = invalidBytecodeIndex;
    Block *hatBlock = nullptr;

    int finished = true;
    bool withoutScreenRefresh = false;
    bool jitSuppressOnce = false;

    std::vector<double> numberStack;
    std::vector<std::string> stringStack;
    std::vector<uint8_t> boolStack;
    std::vector<Color> colorStack;
    std::vector<Value> valueStack;

    std::vector<BytecodeCallFrame> callStack;
    BytecodeIndex pendingRecursiveCallPc = invalidBytecodeIndex;

    double waitStartMs = 0.0;
    double sleepTimer = 0.0;
    bool isSleeping = false;
    double heldFrameMs = -1.0;

    std::vector<uint64_t> waitHandle;
    bool isWaitingForBroadcast = false;
    bool isWaitingForSound = false;
    std::string soundName;
    uint32_t soundStart = 0;

    std::shared_ptr<Block> blockingBlock;

    ScriptThread *legacyThread = nullptr;
    uint64_t legacyThreadId = 0;
    bool escapedToLegacy = false;
    bool killed = false;
    bool stoppedByOther = false;
    bool waitsForFrame = false;

    ScriptThread *bridgeThread = nullptr;
#if defined(__XBOX__)
    uint64_t nativeEntries = 0;
    uint64_t nativeYields = 0;
    uint64_t nativeDeopts = 0;
    uint64_t nativeHalts = 0;
    uint64_t interpreterSteps = 0;
    bool statsReported = false;
#endif
};

uint64_t fastRandomBelow(uint64_t bound);
void fastRandomSeed(uint64_t seed);
void fastRandomSeedSfc32(uint32_t seed);
void fastRandomSaveState(uint64_t &state0, uint64_t &state1, uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d, bool &sfcActive);
void fastRandomRestoreState(uint64_t state0, uint64_t state1, uint32_t a, uint32_t b, uint32_t c, uint32_t d, bool sfcActive);
Variable *sensingOfVariable(const std::string &object, const std::string &value, Sprite *&target);
Value sensingOfVariableValue(const Variable &variable);

void bytecodeApplyEffect(Sprite *sprite, uint32_t effect, double amount, bool set);
void bytecodeGoToFrontBack(Sprite *sprite, uint32_t mode);
void bytecodeGoLayers(Sprite *sprite, double amount, uint32_t mode);
void bytecodeSetMonitorVisible(BytecodeThread &thread, bool list, BytecodeIndex slot, bool visible);
Value bytecodeListValue(BytecodeThread &thread, BytecodeIndex slot);
double bytecodeCurrentDateTime(uint32_t which);
double fastRandomDouble();
double fastRandomIntBetween(double from, double to);
