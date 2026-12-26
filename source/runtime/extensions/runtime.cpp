#include "blockExecutor.hpp"
#include "collision.hpp"
#include "interface.hpp"
#include "meta.hpp"
#include "runtime_extension.hpp"
#include "types.hpp"
#include <runtime.hpp>
#include <sol/forward.hpp>
#include <sol/sol.hpp>

namespace sol {
template <>
struct usertype_container<ValueList> {
    static ValueList &self(lua_State *L) { return stack::get<ValueList &>(L, 1); }
    static int get(lua_State *L) {
        const ValueList &items = self(L);
        const std::ptrdiff_t index = stack::get<std::ptrdiff_t>(L, 2) - 1;
        if (index < 0 || static_cast<size_t>(index) >= items.size()) return stack::push(L, lua_nil);
        return stack::push(L, items.get(static_cast<size_t>(index)));
    }
    static int at(lua_State *L) { return get(L); }
    static int index_get(lua_State *L) { return get(L); }
    static int set(lua_State *L) {
        ValueList &items = self(L);
        const std::ptrdiff_t index = stack::get<std::ptrdiff_t>(L, 2) - 1;
        if (index >= 0 && static_cast<size_t>(index) < items.size()) items.set(static_cast<size_t>(index), stack::get<Value>(L, 3));
        else if (static_cast<size_t>(index) == items.size()) items.push_back(stack::get<Value>(L, 3));
        return 0;
    }
    static int index_set(lua_State *L) { return set(L); }
    static int add(lua_State *L) {
        self(L).push_back(stack::get<Value>(L, 2));
        return 0;
    }
    static int insert(lua_State *L) {
        ValueList &items = self(L);
        const std::ptrdiff_t index = stack::get<std::ptrdiff_t>(L, 2) - 1;
        if (index >= 0 && static_cast<size_t>(index) <= items.size()) items.insert(static_cast<size_t>(index), stack::get<Value>(L, 3));
        return 0;
    }
    static int erase(lua_State *L) {
        ValueList &items = self(L);
        const std::ptrdiff_t index = stack::get<std::ptrdiff_t>(L, 2) - 1;
        if (index >= 0 && static_cast<size_t>(index) < items.size()) items.erase(static_cast<size_t>(index));
        return 0;
    }
    static int clear(lua_State *L) {
        self(L).clear();
        return 0;
    }
    static int size(lua_State *L) { return stack::push(L, self(L).size()); }
    static int empty(lua_State *L) { return stack::push(L, self(L).empty()); }
    static int next(lua_State *L) {
        const ValueList &items = self(L);
        const size_t index = static_cast<size_t>(stack::get<std::ptrdiff_t>(L, 2));
        if (index >= items.size()) return stack::push(L, lua_nil);
        const int pushed = stack::push(L, index + 1);
        return pushed + stack::push(L, items.get(index));
    }
    static int pairs(lua_State *L) {
        lua_pushcfunction(L, &next);
        lua_pushvalue(L, 1);
        lua_pushinteger(L, 0);
        return 3;
    }
    static int ipairs(lua_State *L) { return pairs(L); }
};
} // namespace sol

static ScriptThread *currentThread = nullptr;
static Sprite *currentSprite = nullptr;
static Block *currentBlock = nullptr;

void extensions::runtime::setThread(ScriptThread *thread) {
    currentThread = thread;
}

void extensions::runtime::setSprite(Sprite *sprite) {
    currentSprite = sprite;
}

void extensions::runtime::setBlock(Block *block) {
    currentBlock = block;
}

void extensions::runtime::clearData() {
    currentThread = nullptr;
    currentSprite = nullptr;
    currentBlock = nullptr;
}

void extensions::runtime::registerAPI(Extension *extension) {
    if (!extension->hasPermission(ExtensionPermission::RUNTIME)) return;

    extension->luaState.new_enum<BlockResult>("BlockResult", {{"Continue", BlockResult::CONTINUE},
                                                              {"ContinueImmediately", BlockResult::CONTINUE_IMMEDIATELY},
                                                              {"Repeat", BlockResult::REPEAT},
                                                              {"Return", BlockResult::RETURN}});

    extension->luaState.new_usertype<RenderInfo>("RenderInfo",
                                                 "renderRotation", &RenderInfo::renderRotation,
                                                 "renderScaleX", &RenderInfo::renderScaleX,
                                                 "renderScaleY", &RenderInfo::renderScaleY,
                                                 "renderX", &RenderInfo::renderX,
                                                 "renderY", &RenderInfo::renderY,
                                                 "oldX", &RenderInfo::oldX,
                                                 "oldY", &RenderInfo::oldY,
                                                 "oldCostumeID", &RenderInfo::oldCostumeID,
                                                 "oldRotation", &RenderInfo::oldRotation,
                                                 "oldSize", &RenderInfo::oldSize,
                                                 "forceUpdate", &RenderInfo::forceUpdate);

    extension->luaState.new_usertype<BlockState>("BlockState",
                                                 "myBlockThread", &BlockState::myBlockThread,
                                                 "completedSteps", &BlockState::completedSteps,
                                                 "threads", &BlockState::threads,
                                                 "glideEndX", &BlockState::glideEndX,
                                                 "glideEndY", &BlockState::glideEndY,
                                                 "glideStartX", &BlockState::glideStartX,
                                                 "glideStartY", &BlockState::glideStartY,
                                                 "clear", &BlockState::clear,
                                                 "waitTimer", &BlockState::waitTimer,
                                                 "waitDuration", &BlockState::waitDuration,
                                                 "repeatTimes", &BlockState::repeatTimes,
                                                 "name", &BlockState::name,
                                                 "musicChannel", &BlockState::musicChannel);

    // wtf clang-format, what is this
    extension->luaState.new_usertype<ScriptThread>("ScriptThread", "id", &ScriptThread::id, "sprite", &ScriptThread::sprite, "blockHat", &ScriptThread::blockHat, "nextBlock", &ScriptThread::nextBlock, "finished", &ScriptThread::finished, "withoutScreenRefresh", &ScriptThread::withoutScreenRefresh, "returnValue", &ScriptThread::returnValue, "callStack", &ScriptThread::callStack, "eraseState", &ScriptThread::eraseState, "getState", &ScriptThread::getState, "clear", &ScriptThread::clear, "isRecursiveProcedureCall", &ScriptThread::isRecursiveProcedureCall, "getStateForBlock", [](ScriptThread &s, Block *b) -> BlockState * { auto it = s.states.find(b); return (it != s.states.end()) ? it->second : nullptr; }, "setStateForBlock", [](ScriptThread &s, Block *b, BlockState *state) { s.states[b] = state; }, "getMyBlocksVariable", [](ScriptThread &s, const std::string &key) -> sol::optional<Value> { auto it = s.MyBlocksVariablen.find(key); if (it != s.MyBlocksVariablen.end()) return it->second; return sol::nullopt; }, "setMyBlocksVariable", [](ScriptThread &s, const std::string &key, Value val) { s.MyBlocksVariablen[key] = val; });

    // AND THIS
    extension->luaState.new_usertype<Sprite>("Sprite", "name", &Sprite::name, "isStage", &Sprite::isStage, "draggable", &Sprite::draggable, "visible", &Sprite::visible, "isClone", &Sprite::isClone, "toDelete", sol::property([](Sprite &s) { return s.toDelete; }, [](Sprite &s, bool value) { s.toDelete = value; if (value) BlockExecutor::spritesPendingDelete = true; }), "shouldDoSpriteClick", &Sprite::shouldDoSpriteClick, "currentCostume", &Sprite::currentCostume, "xPosition", &Sprite::xPosition, "yPosition", &Sprite::yPosition, "size", &Sprite::size, "rotation", &Sprite::rotation, "layer", &Sprite::layer, "renderInfo", &Sprite::renderInfo, "instrument", &Sprite::instrument, "ghostEffect", &Sprite::ghostEffect, "brightnessEffect", &Sprite::brightnessEffect, "colorEffect", &Sprite::colorEffect, "volume", &Sprite::volume, "pitch", &Sprite::pitch, "pan", &Sprite::pan, "rotationStyle", &Sprite::rotationStyle, "collisionPoints", &Sprite::collisionPoints, "spriteWidth", &Sprite::spriteWidth, "spriteHeight", &Sprite::spriteHeight, "sounds", sol::property([](const Sprite &s) { return std::vector<Sound>(s.sounds.begin(), s.sounds.end()); }, [](Sprite &s, const std::vector<Sound> &sounds) { s.sounds.clear(); for (const Sound &sound : sounds) s.sounds.push_back(sound); }), "costumes", &Sprite::costumes, "getVariable", [](Sprite &s, const std::string &id) -> sol::optional<Variable> { auto it = s.variables.find(id); if (it != s.variables.end()) return it->second;return sol::nullopt; }, "setVariable", [](Sprite &s, const std::string &id, Variable var) { s.variables[id] = var; }, "getList", [](Sprite &s, const std::string &id) -> sol::optional<List> {auto it = s.lists.find(id);if (it != s.lists.end()) return it->second;return sol::nullopt; }, "setList", [](Sprite &s, const std::string &id, List lst) { s.lists[id] = lst; }, "getBroadcast", [](Sprite &s, const std::string &id) -> sol::optional<Broadcast> {auto it = s.broadcasts.find(id);if (it != s.broadcasts.end()) return it->second;return sol::nullopt; }, "getCustomHatBlock", [](Sprite &s, const std::string &key) -> Block * {auto it = s.customHatBlock.find(key);return (it != s.customHatBlock.end()) ? it->second : nullptr; });

    extension->luaState.new_enum<Sprite::RotationStyle>("RotationStyle", {{"None", Sprite::RotationStyle::NONE},
                                                                          {"AllAround", Sprite::RotationStyle::ALL_AROUND},
                                                                          {"LeftRight", Sprite::RotationStyle::LEFT_RIGHT}});

    extension->luaState.new_usertype<Variable>("Variable",
                                               "id", &Variable::id,
                                               "name", &Variable::name,
                                               "value", &Variable::value);

    extension->luaState.new_usertype<List>("List",
                                           "id", &List::id,
                                           "name", &List::name,
                                           "items", sol::property([](List &l) -> ValueList & { return l.items; }, [](List &l, const std::vector<Value> &values) {
                                               l.items.clear();
                                               for (const Value &value : values)
                                                   l.items.push_back(value); }));

    // i hate u
    extension->luaState.new_usertype<Block>("Block", "nextBlock", &Block::nextBlock, "argumentNames", sol::property([](const Block &b) -> const std::vector<std::string> & { return b.procedure().argumentNames; }, [](Block &b, std::vector<std::string> v) { b.mutableProcedure().argumentNames = std::move(v); }), "hasReturnValue", &Block::hasReturnValue, "shadow", &Block::shadow, "argumentIDs", sol::property([](const Block &b) -> const std::vector<std::string> & { return b.procedure().argumentIDs; }, [](Block &b, std::vector<std::string> v) { b.mutableProcedure().argumentIDs = std::move(v); }), "argumentDefaults", sol::property([](const Block &b) -> const std::vector<Value> & { return b.procedure().argumentDefaults; }, [](Block &b, std::vector<Value> v) { b.mutableProcedure().argumentDefaults = std::move(v); }), "MyBlockDefinitionID", &Block::MyBlockDefinitionID, "opcode", &Block::opcode, "MyBlockWithoutScreenRefresh", &Block::MyBlockWithoutScreenRefresh, "isEndBlock", &Block::isEndBlock, "getInput", [](Block &b, const std::string &key) -> sol::optional<ParsedInput> {const auto* i = Scratch::getInput(&b,key);if(i != nullptr) return *i;return sol::nullopt; }, "getField", [](Block &b, const std::string &key) -> sol::optional<ParsedField> {const auto* f = Scratch::getField(b,key); if(f != nullptr) return *f;return sol::nullopt; });

    extension->luaState.new_usertype<ParsedInput>("ParsedInput",
                                                  "block", &ParsedInput::block,
                                                  "inputType", &ParsedInput::inputType,
                                                  "variableId", &ParsedInput::variableId,
                                                  "value", &ParsedInput::value,
                                                  "list", &ParsedInput::list,
                                                  "calculated", &ParsedInput::calculated
#ifdef ENABLE_CACHING
                                                  ,
                                                  "variable", &ParsedInput::variable
#endif
    );

    extension->luaState.new_enum<ParsedInput::InputType>("InputType", {{"Value", ParsedInput::InputType::VALUE},
                                                                       {"Variable", ParsedInput::InputType::VARIABLE},
                                                                       {"Block", ParsedInput::InputType::BLOCK}});

    extension->luaState.new_usertype<ParsedField>("ParsedField",
                                                  "id", &ParsedField::id,
                                                  "value", &ParsedField::value);

    extension->luaState.new_usertype<Sound>("Sound",
                                            "id", &Sound::id,
                                            "dataFormat", &Sound::dataFormat,
                                            "fullName", &Sound::fullName,
                                            "name", &Sound::name,
                                            "sampleRate", &Sound::sampleRate,
                                            "sampleCount", &Sound::sampleCount);

    extension->luaState.new_usertype<Costume>("Costume",
                                              "id", &Costume::id,
                                              "bitmapResolution", &Costume::bitmapResolution,
                                              "collisionMask", &Costume::collisionMask,
                                              "rotationCenterX", &Costume::rotationCenterX,
                                              "rotationCenterY", &Costume::rotationCenterY,
                                              "isSVG", &Costume::isSVG,
                                              "name", &Costume::name,
                                              "fullName", &Costume::fullName,
                                              "dataFormat", &Costume::dataFormat);

    extension->luaState.new_usertype<CollisionMask>("CollisionMask",
                                                    "getPixel", &CollisionMask::getPixel,
                                                    "width", &CollisionMask::width,
                                                    "height", &CollisionMask::height,
                                                    "maxRadius", &CollisionMask::maxRadius,
                                                    "scaleFactor", &CollisionMask::scaleFactor);

    extension->luaState["runtime"] = extension->luaState.create_table();

    extension->luaState["runtime"]["getThread"] = []() { return currentThread; };
    extension->luaState["runtime"]["getSprite"] = []() { return currentSprite; };
    extension->luaState["runtime"]["getBlock"] = []() { return currentBlock; };

    extension->luaState["runtime"]["getVariableValue"] = [](std::string variableId, Sprite *sprite) {
        return BlockExecutor::getVariableValue(variableId, sprite ? sprite : currentSprite);
    };

    extension->luaState["runtime"]["setVariableValue"] = [](std::string variableId, sol::object value, Sprite *sprite) {
        return BlockExecutor::setVariableValue(variableId, objectToValue(value), sprite ? sprite : currentSprite);
    };

    extension->luaState["runtime"]["getListItems"] = sol::overload(
        []() { return std::ref(*Scratch::getListItems(*currentBlock, currentSprite)); },
        [](Block &block, Sprite *sprite) { return std::ref(*Scratch::getListItems(block, sprite)); });
}
