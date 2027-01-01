#pragma once
#include "bytecode.hpp"
#include "runtime/data/entity_components.hpp"
#include "shared_map.hpp"
#include "small_string_map.hpp"
#include "value.hpp"
#include "value_list.hpp"
#include <functional>
#include <memory>
#include <se_export.hpp>
#include <string>
#include <timer.hpp>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

class Sprite;

enum class BlockResult : uint8_t {
    /**
     * Continues to the next block.
     * If the current block is last in a loop, it will yield for a screen refresh and run the block at the top of the loop.
     */
    CONTINUE,

    // Continues to the next block, but never waits for the next screen refresh (used for things like loops)
    CONTINUE_IMMEDIATELY,

    // Yield for a screen refresh and re-run current block.
    REPEAT,

    // Stop the thread, and don't continue.
    RETURN,
};

struct BlockState;
struct ScriptThread;
struct Block;

struct SE_EXPORT Pools {
    static std::vector<BlockState *> states;
    static std::vector<ScriptThread *> threads;
};

struct SE_EXPORT BlockState {
    int completedSteps = 0;
    double repeatTimes = -1;
    double waitDuration = 0;
    double waitStartMs = 0;
    double glideStartX = 0, glideStartY = 0;
    double glideEndX = 0, glideEndY = 0;
    int musicChannel = 0;
    std::string name;

    Timer waitTimer;
    std::vector<uint64_t> threads;
    ScriptThread *myBlockThread;

    void clear();
};

struct SE_EXPORT ScriptThread {
    uint64_t id;
    Sprite *sprite;
    Block *blockHat;
    Block *nextBlock;
    ScriptThread *parentThread;

    uint64_t originId = 0;
    std::unordered_map<Block *, BlockState *> states;
    int finished = true;
    bool withoutScreenRefresh = false;
    bool stoppedItself = false;
    bool stoppedByOther = false;
    bool waitsForFrame = false;

    std::string waitingSoundName;

    SmallStringMap<Value> MyBlocksVariablen;
    Value returnValue;

    std::vector<Block *> callStack;

    bool isRecursiveProcedureCall(Block *procedureDefinition) const {
        for (const auto &block : callStack) {
            if (block == procedureDefinition) return true;
        }
        return false;
    }

    BlockState *getState(Block *block) {
        auto it = states.find(block);
        if (it != states.end()) return it->second;

        BlockState *newState;
        if (!Pools::states.empty()) {
            newState = Pools::states.back();
            Pools::states.pop_back();
        } else {
            newState = new BlockState();
        }

        states[block] = newState;
        return newState;
    }

    void eraseState(Block *block) {
        auto it = states.find(block);
        if (it != states.end()) {
            it->second->clear();
            Pools::states.push_back(it->second);
            states.erase(it);
        }
    }

    void clear() {
        std::vector<ScriptThread *> threadStack;
        threadStack.push_back(this);

        while (!threadStack.empty()) {
            ScriptThread *curr = threadStack.back();
            threadStack.pop_back();

            curr->finished = true;
            curr->withoutScreenRefresh = false;
            curr->stoppedItself = false;
            curr->returnValue = Value();
            curr->MyBlocksVariablen.clear();
            curr->callStack.clear();
            curr->waitingSoundName.clear();

            for (auto &pair : curr->states) {
                BlockState *state = pair.second;

                state->clear();
                Pools::states.push_back(state);
            }
            curr->states.clear();

            if (curr != this) {
                Pools::threads.push_back(curr);
            }
        }
    }

    ~ScriptThread() { clear(); }
};

inline void BlockState::clear() {
    completedSteps = 0;
    repeatTimes = -1;
    waitDuration = 0;
    waitStartMs = 0;
    glideStartX = glideStartY = glideEndX = glideEndY = 0;
    waitTimer = Timer();
    name = "";
    threads.clear();
}

struct SE_EXPORT Variable {
    std::string id;
    std::string name;
#ifdef ENABLE_CLOUDVARS
    bool cloud;
#endif

    std::variant<Value, double, std::shared_ptr<const std::string>, bool> value;
};

struct SE_EXPORT List {
    std::string id;
    std::string name;
    ValueList items;
};

struct SE_EXPORT ParsedInput {
    enum InputType : uint8_t {
        VALUE,
        VARIABLE,
        BLOCK
    } inputType = InputType::VALUE;
    bool calculated = false;

    enum class CacheKind : uint8_t {
        Value,
        Double,
        Bool
    } cacheKind = CacheKind::Value;
    bool cachedBool = false;
    double cachedDouble = 0.0;

    Value value;
    Block *block = nullptr;
    std::string variableId = "";
    bool list = false;

    ParsedInput() : inputType(InputType::VALUE) {}
    explicit ParsedInput(Value value) : value(value), inputType(InputType::VALUE) {}
    explicit ParsedInput(Block *block) : block(block), inputType(InputType::BLOCK) {}
    explicit ParsedInput(std::string variableId) : variableId(variableId), inputType(InputType::VARIABLE) {}

#ifdef ENABLE_CACHING
    Variable *variable = nullptr;
#endif
};

struct SE_EXPORT ParsedField {
    std::string value;
    std::string id;
};

template <typename T>
using RawBlockFuncBase = BlockResult (*)(Block *, ScriptThread *, Sprite *, T *);
using RawBlockFuncDouble = RawBlockFuncBase<double>;
using RawBlockFuncString = RawBlockFuncBase<std::string>;
using RawBlockFuncBool = RawBlockFuncBase<bool>;
using RawBlockFuncColor = RawBlockFuncBase<Color>;

using BlockFuncValue = std::function<BlockResult(Block *, ScriptThread *, Sprite *, Value *)>;

struct BlockFunc {
    Type type = Type::Value;

    union FuncUnion {
        BlockFuncValue value;
        RawBlockFuncDouble number;
        RawBlockFuncString string;
        RawBlockFuncBool boolean;
        RawBlockFuncColor color;

        FuncUnion() {}
        ~FuncUnion() {}
    } func;

    BlockFunc() : type(Type::Value) {
        new (&func.value) BlockFuncValue();
    }

    BlockFunc(BlockFuncValue fn) : type(Type::Value) {
        new (&func.value) BlockFuncValue(std::move(fn));
    }

    BlockFunc(RawBlockFuncDouble fn) : type(Type::Number) {
        func.number = fn;
    }

    BlockFunc(RawBlockFuncString fn) : type(Type::String) {
        func.string = fn;
    }

    BlockFunc(RawBlockFuncBool fn) : type(Type::Boolean) {
        func.boolean = fn;
    }

    BlockFunc(RawBlockFuncColor fn) : type(Type::Color) {
        func.color = fn;
    }

    ~BlockFunc() {
        destroy();
    }

    BlockFunc(const BlockFunc &other) : type(other.type) {
        copyFrom(other);
    }

    BlockFunc(BlockFunc &&other) noexcept : type(other.type) {
        moveFrom(std::move(other));
    }

    BlockFunc &operator=(const BlockFunc &other) {
        if (this != &other) {
            destroy();
            type = other.type;
            copyFrom(other);
        }
        return *this;
    }

    BlockFunc &operator=(BlockFunc &&other) noexcept {
        if (this != &other) {
            destroy();
            type = other.type;
            moveFrom(std::move(other));
        }
        return *this;
    }

    BlockResult operator()(Block *block, ScriptThread *thread, Sprite *sprite, Value *outValue) const {
        switch (type) {
        case Type::Value: {
            if (func.value) {
                return func.value(block, thread, sprite, outValue);
            }
            return BlockResult::CONTINUE;
        }
        case Type::Number: {
            double temp = 0.0;
            BlockResult res = func.number(block, thread, sprite, &temp);
            if (outValue) *outValue = Value(temp);
            return res;
        }
        case Type::String: {
            std::string temp;
            BlockResult res = func.string(block, thread, sprite, &temp);
            if (outValue) *outValue = Value(std::move(temp));
            return res;
        }
        case Type::Boolean: {
            bool temp = false;
            BlockResult res = func.boolean(block, thread, sprite, &temp);
            if (outValue) *outValue = Value(temp);
            return res;
        }
        case Type::Color: {
            Color temp{};
            BlockResult res = func.color(block, thread, sprite, &temp);
            if (outValue) *outValue = Value(temp);
            return res;
        }
        }
        return BlockResult::CONTINUE;
    }

  private:
    void destroy() {
        if (type == Type::Value) {
            func.value.~BlockFuncValue();
        }
    }

    void copyFrom(const BlockFunc &other) {
        if (type == Type::Value) {
            new (&func.value) BlockFuncValue(other.func.value);
        } else {
            switch (type) {
            case Type::Number:
                func.number = other.func.number;
                break;
            case Type::String:
                func.string = other.func.string;
                break;
            case Type::Boolean:
                func.boolean = other.func.boolean;
                break;
            case Type::Color:
                func.color = other.func.color;
                break;
            default:
                break;
            }
        }
    }

    void moveFrom(BlockFunc &&other) {
        if (type == Type::Value) {
            new (&func.value) BlockFuncValue(std::move(other.func.value));
        } else {
            switch (type) {
            case Type::Number:
                func.number = other.func.number;
                break;
            case Type::String:
                func.string = other.func.string;
                break;
            case Type::Boolean:
                func.boolean = other.func.boolean;
                break;
            case Type::Color:
                func.color = other.func.color;
                break;
            default:
                break;
            }
        }
    }
};

struct SE_EXPORT BlockProcedureData {
    std::string bytecodeCallOpcode;
    std::vector<std::string> argumentIDs;
    std::vector<std::string> argumentNames;
    std::vector<Value> argumentDefaults;
};

struct SE_EXPORT Block {
    uint32_t bytecodeOrdinal = 0;

    Block *nextBlock = nullptr;
    std::string opcode = "";
    BlockFunc blockFunction;
    Block *MyBlockDefinitionID = nullptr;
    bool MyBlockWithoutScreenRefresh = false;
    bool hasReturnValue = false;
    bool isEndBlock = false;
    bool shadow = false;

    std::vector<std::pair<std::string, ParsedInput>> inputs;
    std::vector<std::pair<std::string, ParsedField>> fields;

    SmallStringMap<ParsedInput *> inputMap;
    SmallStringMap<ParsedField *> fieldMap;

    bool recalculateInputs = true;

    const BlockProcedureData &procedure() const {
        static const BlockProcedureData none;
        return procedureData_ ? *procedureData_ : none;
    }
    bool hasProcedure() const { return procedureData_ != nullptr; }
    BlockProcedureData &mutableProcedure() {
        if (!procedureData_) procedureData_ = std::make_unique<BlockProcedureData>();
        return *procedureData_;
    }

  private:
    std::unique_ptr<BlockProcedureData> procedureData_;
};

class SoundConfig;

struct SoundConfigEntry {
    SoundConfig *entry = nullptr;

    SoundConfigEntry() = default;
    SoundConfigEntry(const SoundConfigEntry &) {}
    SoundConfigEntry &operator=(const SoundConfigEntry &) {
        entry = nullptr;
        return *this;
    }
};

struct SE_EXPORT Sound {
    std::string id;
    std::string name;
    std::string dataFormat;
    std::string fullName;
    int sampleRate;
    int sampleCount;
    mutable SoundConfigEntry config;
};

struct CollisionMask;

struct SE_EXPORT Costume {
    std::string id;
    std::string name;
    std::string fullName;
    std::string dataFormat;
    int bitmapResolution;
    bool isSVG;
    double rotationCenterX;
    double rotationCenterY;
    // Runtime crop compensation; clones copy these alongside the adjusted center.
    double imageViewOffsetX = 0;
    double imageViewOffsetY = 0;

    std::shared_ptr<CollisionMask> collisionMask = nullptr;
};

struct SE_EXPORT Broadcast {
    std::string id;
    std::string name;
};

struct SE_EXPORT BlockChain {
    std::vector<Block *> blockChain;
    std::vector<std::string> blocksToRepeat;
};

class SE_EXPORT Image;

struct SE_EXPORT SpriteInterpolationState {
    int costume = 0;
    double x = 0;
    double y = 0;
    double rotation = 0;
    double size = 100;
    float ghost = 0;
};

class SE_EXPORT Sprite {
  public:
    std::string name;
    bool isStage;
    bool draggable;
    bool visible;
    bool isClone;
    bool toDelete;
    bool shouldDoSpriteClick = false;
    std::unordered_map<const Block *, bool> edgeHatValues;
    int currentCostume;
    Image *currentCostumeImage = nullptr;
    double xPosition;
    double yPosition;
    double rotation;
    double size;
    int layer;
    RenderInfo renderInfo;

    std::unique_ptr<SpriteInterpolationState> interpolation;

    /** Music **/
    int instrument = 1;

    /** Costume effects */
    double ghostEffect;
    double brightnessEffect;
    double colorEffect = 0.0;
    double fisheyeEffect = 0.0;
    double whirlEffect = 0.0;
    double pixelateEffect = 0.0;
    double mosaicEffect = 0.0;

    /** Audio effects */
    float volume = 100.0f;
    float pitch = 100.0f;
    float pan = 100.0f;

    enum RotationStyle {
        NONE,
        LEFT_RIGHT,
        ALL_AROUND
    };

    RotationStyle rotationStyle;
    std::vector<std::pair<double, double>> collisionPoints;
    int spriteWidth = 0;
    int spriteHeight = 0;
    float spriteWidthExact = 0.0f;
    float spriteHeightExact = 0.0f;
    bool centerOutsideImage = false;

    struct {
        bool down = false;
        double size = 1;
        PenColor color;
        double shade = 50;
    } penData;

    struct {
        std::string gender = "female";
        std::string language = "en";
        std::string playbackRate = "1.0";
    } textToSpeechData;

    std::unordered_map<std::string, Variable> variables;
    std::unordered_map<std::string, Variable *> variablesByName;
    size_t variablesByNameFor = static_cast<size_t>(-1);
    std::unordered_map<std::string, std::string> firstVariableIds;
    Variable *findVariableByName(const std::string &name) {
        if (variablesByNameFor != variables.size()) {
            variablesByName.clear();
            for (auto &entry : variables)
                variablesByName.emplace(entry.second.name, &entry.second);
            for (const auto &[sharedName, id] : firstVariableIds) {
                const auto first = variables.find(id);
                if (first != variables.end()) variablesByName[sharedName] = &first->second;
            }
            variablesByNameFor = variables.size();
        }
        const auto it = variablesByName.find(name);
        return it == variablesByName.end() ? nullptr : it->second;
    }
    std::unordered_map<std::string, List> lists;
    SharedVector<Sound> sounds;
    std::vector<Costume> costumes;
    SharedMap<std::string, size_t> costumeNameIndex;
    SharedMap<std::string, Broadcast> broadcasts;

    SharedMap<std::string, std::vector<Block *>> hats;
    const std::vector<Block *> &hatsFor(const std::string &opcode) const {
        static const std::vector<Block *> none;
        const auto it = hats.find(opcode);
        return it == hats.end() ? none : it->second;
    }
    std::unordered_map<std::string, Block *> customHatBlock;

    std::unique_ptr<BytecodeChunk> bytecode;
    std::unique_ptr<BytecodeLinkTable> bytecodeLink;

    Sprite *cloneOriginal = nullptr;

    uint64_t spawnOrder = 0;

    float stretchX = 100.0f;
    float stretchY = 100.0f;

    const BytecodeChunk *bytecodeChunk() const {
        return bytecode ? bytecode.get() : (cloneOriginal ? cloneOriginal->bytecode.get() : nullptr);
    }

    ~Sprite() {
        for (auto const &[proccode, blockPtr] : customHatBlock) {
            delete blockPtr;
        }
        customHatBlock.clear();

        variables.clear();
        lists.clear();
        sounds.clear();
        costumes.clear();
        broadcasts.clear();
        collisionPoints.clear();
        hats.clear();
    }
};
