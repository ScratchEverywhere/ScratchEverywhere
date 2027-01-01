#include <jsext/vm_host.hpp>

#include <jsext/manager.hpp>

#include <algorithm>
#include <blockExecutor.hpp>
#include <bytecode_compiler.hpp>
#include <bytecode_executor.hpp>
#include <cmath>
#include <collision.hpp>
#include <extension_assets.hpp>
#include <input.hpp>
#include <limits>
#include <math.hpp>
#include <parser/parser.hpp>
#include <renderer.hpp>
#include <runtime.hpp>
#include <se_json.hpp>
#include <types.hpp>
#include <unordered_map>
#include <unordered_set>
#include <zip_archive.hpp>

namespace {

std::unordered_map<Sprite *, int> idsBySprite;
std::unordered_map<Sprite *, std::string> storageNames;
std::unordered_map<int, Sprite *> spritesById;
int nextId = 0;
bool greenFlagPending = false;

using js::Scalar;

double num(const Scalar &v) {
    if (const auto *d = std::get_if<double>(&v)) return std::isnan(*d) ? 0 : *d;
    if (const auto *b = std::get_if<bool>(&v)) return *b ? 1 : 0;
    if (const auto *s = std::get_if<std::string>(&v)) return Value(*s).asDouble();
    return 0;
}

bool boolean(const Scalar &v) {
    if (const auto *b = std::get_if<bool>(&v)) return *b;
    if (const auto *d = std::get_if<double>(&v)) return *d != 0 && !std::isnan(*d);
    if (const auto *s = std::get_if<std::string>(&v)) return !(s->empty() || *s == "0" || Math::toLowerCaseJs(*s) == "false");
    return false;
}

std::string text(const Scalar &v) {
    if (const auto *s = std::get_if<std::string>(&v)) return *s;
    if (const auto *d = std::get_if<double>(&v)) return Value(*d).asString();
    if (const auto *b = std::get_if<bool>(&v)) return *b ? "true" : "false";
    return "";
}

Scalar toScalar(const Value &value) {
    if (value.isUndefined()) return std::monostate{};
    if (value.isBoolean()) return value.asBoolean();
    if (value.isDouble() && !value.isStringTyped()) return value.asDouble();
    return value.asString();
}

Value fromScalar(const Scalar &scalar) {
    if (const auto *b = std::get_if<bool>(&scalar)) return Value(*b);
    if (const auto *d = std::get_if<double>(&scalar)) return Value(*d);
    if (const auto *s = std::get_if<std::string>(&scalar)) return Value(*s);
    return Value(std::string());
}

struct TargetProp {
    const char *name;
    Scalar (*get)(Sprite *s);
    bool (*set)(Sprite *s, const Scalar &v);
};

#define TARGET_PROP(name, getBody, setBody) \
    {name, [](Sprite *s)->Scalar getBody, [](Sprite *s, const Scalar &v)->bool setBody},
const TargetProp targetProps[] = {
#include <jsext/target_props.def>
};
#undef TARGET_PROP

const TargetProp *findProp(const std::string &name) {
    for (const auto &prop : targetProps)
        if (name == prop.name) return &prop;
    return nullptr;
}

List *findList(Sprite *sprite, const std::string &id) {
    auto own = sprite->lists.find(id);
    if (own != sprite->lists.end()) return &own->second;
    if (Scratch::stageSprite) {
        auto global = Scratch::stageSprite->lists.find(id);
        if (global != Scratch::stageSprite->lists.end()) return &global->second;
    }
    return nullptr;
}

std::string unusedName(const std::string &name, const std::unordered_set<std::string> &taken) {
    if (taken.count(name) == 0) return name;
    std::string base = name;
    while (!base.empty() && std::isdigit(static_cast<unsigned char>(base.back())))
        base.pop_back();
    for (int n = 2;; n++) {
        const std::string candidate = base + std::to_string(n);
        if (taken.count(candidate) == 0) return candidate;
    }
}

std::vector<Sprite *> spriteAndClones(Sprite *sprite) {
    Sprite *original = sprite->isClone && sprite->cloneOriginal ? sprite->cloneOriginal : sprite;
    std::vector<Sprite *> result{original};
    for (Sprite *other : Scratch::sprites)
        if (other != original && other->cloneOriginal == original) result.push_back(other);
    return result;
}

std::string lowerAscii(std::string text) {
    for (char &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

const js::Bytes *bytesArg(const std::vector<Scalar> &args, size_t index) {
    return index < args.size() ? std::get_if<js::Bytes>(&args[index]) : nullptr;
}

std::string errorJson(const std::string &message) {
    return sejson::Mut::object({{"error", message}}).dump();
}

double numberArg(const std::vector<Scalar> &args, size_t index, double fallback = 0) {
    return index < args.size() ? num(args[index]) : fallback;
}

std::string stringArg(const std::vector<Scalar> &args, size_t index) {
    return index < args.size() ? text(args[index]) : std::string();
}

Sprite *spriteArg(const std::vector<Scalar> &args, size_t index = 0) {
    return jsext::vm::spriteFor(static_cast<int>(numberArg(args, index, -1)));
}

} // namespace

int jsext::vm::idFor(Sprite *sprite) {
    auto it = idsBySprite.find(sprite);
    if (it != idsBySprite.end()) return it->second;
    const int id = nextId++;
    idsBySprite[sprite] = id;
    spritesById[id] = sprite;
    return id;
}

Sprite *jsext::vm::spriteFor(int id) {
    auto it = spritesById.find(id);
    return it == spritesById.end() ? nullptr : it->second;
}

void jsext::vm::pruneHandles() {
    if (idsBySprite.empty()) return;
    std::unordered_set<Sprite *> alive(Scratch::sprites.begin(), Scratch::sprites.end());
    for (auto it = idsBySprite.begin(); it != idsBySprite.end();) {
        if (alive.count(it->first) == 0 || it->first->toDelete) {
            spritesById.erase(it->second);
            storageNames.erase(it->first);
            it = idsBySprite.erase(it);
        } else {
            ++it;
        }
    }
}

void jsext::vm::runDeferred() {
    if (greenFlagPending) {
        greenFlagPending = false;
        Scratch::greenFlagClicked();
    }
}

void jsext::vm::reset() {
    idsBySprite.clear();
    spritesById.clear();
    storageNames.clear();
    greenFlagPending = false;
}

void jsext::vm::registerNatives(js::Context &context) {
    context.defineNative("__se.vm.targets", [](const std::vector<Scalar> &) -> Scalar {
        sejson::Mut list = sejson::Mut::array();
        auto describe = [&list](Sprite *sprite) {
            Sprite *original = sprite->isClone && sprite->cloneOriginal ? sprite->cloneOriginal : sprite;
            list.push_object({{"id", jsext::vm::idFor(sprite)}, {"name", sprite->name}, {"isStage", sprite->isStage}, {"isClone", sprite->isClone}, {"original", jsext::vm::idFor(original)}, {"spawn", sprite->spawnOrder}});
        };
        if (Scratch::stageSprite) describe(Scratch::stageSprite);
        for (Sprite *sprite : Scratch::sprites)
            if (sprite != Scratch::stageSprite && !sprite->toDelete) describe(sprite);
        return list.dump();
    });

    context.defineNative("__se.vm.storageName", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite || sprite->isClone) return std::string();
        const auto it = storageNames.find(sprite);
        return it == storageNames.end() ? sprite->name : it->second;
    });

    context.defineNative("__se.vm.get", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        const TargetProp *prop = findProp(stringArg(args, 1));
        if (!sprite || !prop) return std::monostate{};
        return prop->get(sprite);
    });
    context.defineNative("__se.vm.set", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        const TargetProp *prop = findProp(stringArg(args, 1));
        if (!sprite || !prop || args.size() < 3) return false;
        return prop->set(sprite, args[2]);
    });
    context.defineNative("__se.vm.setXY", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite) return false;
        Scratch::gotoXY(sprite, numberArg(args, 1), numberArg(args, 2));
        return true;
    });

    context.defineNative("__se.vm.costumes", [](const std::vector<Scalar> &args) -> Scalar {
        sejson::Mut list = sejson::Mut::array();
        if (Sprite *sprite = spriteArg(args)) {
            for (const Costume &costume : sprite->costumes)
                list.push_object({{"name", costume.name}, {"dataFormat", costume.dataFormat}});
        }
        return list.dump();
    });

    context.defineNative("__se.vm.sounds", [](const std::vector<Scalar> &args) -> Scalar {
        sejson::Mut list = sejson::Mut::array();
        if (Sprite *sprite = spriteArg(args)) {
            for (const Sound &sound : sprite->sounds)
                list.push_object({{"name", sound.name}, {"dataFormat", sound.dataFormat}, {"assetId", sound.id}});
        }
        return list.dump();
    });
    context.defineNative("__se.vm.variables", [](const std::vector<Scalar> &args) -> Scalar {
        sejson::Mut list = sejson::Mut::array();
        if (Sprite *sprite = spriteArg(args)) {
            for (const auto &[id, variable] : sprite->variables)
                list.push_object({{"id", id}, {"name", variable.name}, {"type", ""}});
            for (const auto &[id, listVariable] : sprite->lists)
                list.push_object({{"id", id}, {"name", listVariable.name}, {"type", "list"}});
            for (const auto &[id, broadcast] : sprite->broadcasts)
                list.push_object({{"id", id}, {"name", broadcast.name}, {"type", "broadcast_msg"}});
        }
        return list.dump();
    });
    context.defineNative("__se.vm.varGet", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite) return std::monostate{};
        const std::string id = stringArg(args, 1);
        if (stringArg(args, 2) == "list") {
            sejson::Mut items = sejson::Mut::array();
            if (List *found = findList(sprite, id)) {
                for (const Value &item : found->items) {
                    Scalar s = toScalar(item);
                    if (const auto *d = std::get_if<double>(&s)) items.push_back(*d);
                    else if (const auto *b = std::get_if<bool>(&s)) items.push_back(*b);
                    else items.push_back(text(s));
                }
            }
            return items.dump();
        }
        return toScalar(BlockExecutor::getVariableValue(id, sprite));
    });
    context.defineNative("__se.vm.varSet", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite || args.size() < 4) return false;
        const std::string id = stringArg(args, 1);
        if (stringArg(args, 2) == "list") {
            List *found = findList(sprite, id);
            if (!found) return false;
            ValueList *values = &found->items;
            const sejson::Doc itemsDoc = sejson::Doc::parse(text(args[3]));
            if (!itemsDoc.root().is_array()) return false;
            values->clear();
            for (const auto &item : itemsDoc.root()) {
                if (item.is_number()) values->push_back(Value(item.get<double>()));
                else if (item.is_boolean()) values->push_back(Value(item.get<bool>()));
                else values->push_back(Value(item.is_string() ? item.get<std::string>() : item.dump()));
            }
            return true;
        }
        BlockExecutor::setVariableValue(id, fromScalar(args[3]), sprite);
        return true;
    });

    context.defineNative("__se.vm.touchingTarget", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *a = spriteArg(args, 0);
        Sprite *b = spriteArg(args, 1);
        if (!a || !b || a->isStage || b->isStage || !a->visible || !b->visible) return false;
        return collision::spriteInSprite(a, b);
    });

    context.defineNative("__se.vm.startHats", [](const std::vector<Scalar> &args) -> Scalar {
        return jsext::startHats(stringArg(args, 0), stringArg(args, 1), static_cast<int>(numberArg(args, 2, -1)));
    });

    context.defineNative("__se.vm.makeClone", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *clone = Scratch::createClone(spriteArg(args));
        return static_cast<double>(clone ? jsext::vm::idFor(clone) : -1);
    });
    context.defineNative("__se.vm.deleteTarget", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite || sprite->isStage) return false;
        Scratch::deleteSprite(sprite);
        return true;
    });
    context.defineNative("__se.vm.stopTarget", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite) return false;
        for (ScriptThread *t : BlockExecutor::threads)
            if (t->sprite == sprite) t->finished = true;
        for (BytecodeThread *t : BytecodeExecutor::threads)
            if (t->sprite == sprite) t->finished = true;
        return true;
    });
    context.defineNative("__se.vm.cloneCounter", [](const std::vector<Scalar> &) -> Scalar {
        return sejson::Mut::object({{"count", Scratch::cloneCount}, {"max", Scratch::maxClones}}).dump();
    });
    context.defineNative("__se.vm.rename", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite || sprite->isStage) return false;
        Sprite *original = sprite->isClone && sprite->cloneOriginal ? sprite->cloneOriginal : sprite;
        const std::string name = stringArg(args, 1);
        storageNames.emplace(original, original->name);
        for (Sprite *other : Scratch::sprites)
            if (other == original || other->cloneOriginal == original) other->name = name;
        return true;
    });

    context.defineNative("__se.vm.addCostume", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        const js::Bytes *bytes = bytesArg(args, 5);
        if (!sprite || !bytes || bytes->data.empty()) return std::string();

        const std::vector<Sprite *> owners = spriteAndClones(sprite);
        std::unordered_set<std::string> taken;
        for (const Costume &existing : owners.front()->costumes)
            taken.insert(existing.name);

        Costume costume;
        costume.id = stringArg(args, 2);
        costume.name = unusedName(stringArg(args, 1), taken);
        costume.fullName = stringArg(args, 3);
        costume.dataFormat = lowerAscii(stringArg(args, 4));
        costume.isSVG = costume.dataFormat == "svg";
        costume.rotationCenterX = numberArg(args, 6, -6767.6767);
        costume.rotationCenterY = numberArg(args, 7, -6767.6767);
        costume.bitmapResolution = static_cast<int>(numberArg(args, 8, 1));
        if (costume.bitmapResolution < 1) costume.bitmapResolution = 1;

        ExtensionAssets::add(costume.fullName, bytes->data);
        for (Sprite *owner : owners) {
            owner->costumeNameIndex.mutate().emplace(costume.name, owner->costumes.size());
            owner->costumes.push_back(costume);
        }
        return costume.name;
    });
    context.defineNative("__se.vm.addSound", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        const js::Bytes *bytes = bytesArg(args, 5);
        if (!sprite || !bytes || bytes->data.empty()) return std::string();

        const std::vector<Sprite *> owners = spriteAndClones(sprite);
        std::unordered_set<std::string> taken;
        for (const Sound &existing : owners.front()->sounds)
            taken.insert(existing.name);

        Sound sound;
        sound.id = stringArg(args, 2);
        sound.name = unusedName(stringArg(args, 1), taken);
        sound.fullName = stringArg(args, 3);
        sound.dataFormat = lowerAscii(stringArg(args, 4));
        sound.sampleRate = -1;
        sound.sampleCount = -1;

        ExtensionAssets::add(sound.fullName, bytes->data);
        for (Sprite *owner : owners)
            owner->sounds.push_back(sound);
        return sound.name;
    });
    context.defineNative("__se.vm.addSprite", [](const std::vector<Scalar> &args) -> Scalar {
        sejson::Doc targetDoc;
        sejson::Value target;
        if (const js::Bytes *bytes = bytesArg(args, 0)) {
            auto zip = createZipArchive();
            if (!zip->openMemory(bytes->data.data(), bytes->data.size())) return errorJson("Not a valid sprite3 file.");
            size_t size = 0;
            void *jsonData = zip->extractToHeap("sprite.json", &size);
            if (!jsonData) return errorJson("The sprite3 file has no sprite.json.");
            targetDoc = sejson::Doc::parse(static_cast<const char *>(jsonData), size);
            zip->freeHeap(jsonData);
            target = targetDoc.root();
            if (!target.is_object()) return errorJson("sprite.json is not valid.");

            for (const char *kind : {"costumes", "sounds"}) {
                if (!target.contains(kind) || !target[kind].is_array()) continue;
                for (const auto &asset : target[kind]) {
                    std::string fileName = asset.value("md5ext", "");
                    if (fileName.empty() && asset.contains("assetId") && asset.contains("dataFormat")) fileName = asset.value("assetId", "") + "." + asset.value("dataFormat", "");
                    if (fileName.empty()) continue;
                    size_t assetSize = 0;
                    if (void *data = zip->extractToHeap(fileName, &assetSize)) {
                        ExtensionAssets::add(fileName, std::vector<uint8_t>(static_cast<uint8_t *>(data), static_cast<uint8_t *>(data) + assetSize));
                        zip->freeHeap(data);
                    }
                }
            }
        } else {
            targetDoc = sejson::Doc::parse(stringArg(args, 0));
            target = targetDoc.root();
            if (!target.is_object()) return errorJson("The sprite is not valid JSON.");
        }
        if (target.value("isStage", false)) return errorJson("The stage cannot be added as a sprite.");

        std::unordered_set<std::string> takenSprites;
        std::unordered_set<std::string> assetNames;
        for (Sprite *other : Scratch::sprites) {
            if (!other->isClone) takenSprites.insert(other->name);
            for (const Costume &costume : other->costumes)
                assetNames.insert(costume.name);
            for (const Sound &sound : other->sounds)
                assetNames.insert(sound.name);
        }
        for (const char *kind : {"costumes", "sounds"})
            if (target.contains(kind) && target[kind].is_array())
                for (const auto &asset : target[kind])
                    if (asset.contains("name") && asset["name"].is_string()) assetNames.insert(asset["name"].get<std::string>());

        if (Scratch::useBytecode) BytecodeCompiler::setReservedLiterals(std::move(assetNames));
        Sprite *sprite = Parser::loadSpriteSb3(target, false);
        BytecodeCompiler::clearReservedLiterals();

        sprite->name = unusedName(target.value("name", "Sprite"), takenSprites);
        storageNames[sprite] = "";
#ifdef ENABLE_CACHING
        BlockExecutor::linkPointers(sprite);
#endif
        Scratch::sprites.insert(Scratch::sprites.begin(), sprite);
        BlockExecutor::sortSprites = true;
        Scratch::forceRedraw = true;
        jsext::emitTargetCreated(sprite, nullptr);
        return sejson::Mut::object({{"id", jsext::vm::idFor(sprite)}, {"name", sprite->name}}).dump();
    });

    context.defineNative("__se.vm.stage", [](const std::vector<Scalar> &) -> Scalar {
        return sejson::Mut::object({{"width", Scratch::projectWidth}, {"height", Scratch::projectHeight}, {"fps", Scratch::FPS}}).dump();
    });
    context.defineNative("__se.vm.options", [](const std::vector<Scalar> &) -> Scalar {
        return sejson::Mut::object({{"fencing", Scratch::fencing},
                                    {"miscLimits", Scratch::miscellaneousLimits},
                                    {"maxClones", Scratch::maxClones >= 1000000000 ? -1 : Scratch::maxClones},
                                    {"turbo", Scratch::turbo},
                                    {"interpolation", Scratch::interpolation},
                                    {"hqpen", Scratch::hqpen},
                                    {"fps", Scratch::FPS}})
            .dump();
    });
    context.defineNative("__se.vm.setOption", [](const std::vector<Scalar> &args) -> Scalar {
        const std::string name = stringArg(args, 0);
        const double value = numberArg(args, 1, 0);
        if (name == "fencing") Scratch::fencing = value != 0;
        else if (name == "miscLimits") Scratch::miscellaneousLimits = value != 0;
        else if (name == "maxClones") Scratch::maxClones = value < 0 || value >= 1e9 ? std::numeric_limits<int>::max() : std::max(0, static_cast<int>(value));
        else if (name == "turbo") Scratch::turbo = value != 0;
        else if (name == "interpolation") Scratch::setInterpolation(value != 0);
        else if (name == "hqpen") Scratch::setHighQualityPen(value != 0);
        else if (name == "fps") Scratch::setFramerate(static_cast<int>(value));
        else return false;
        return true;
    });
    context.defineNative("__se.vm.setStageSize", [](const std::vector<Scalar> &args) -> Scalar {
        Scratch::setStageSize(static_cast<int>(numberArg(args, 0, 480)), static_cast<int>(numberArg(args, 1, 360)));
        return std::monostate{};
    });
    context.defineNative("__se.vm.setUsername", [](const std::vector<Scalar> &args) -> Scalar {
        Scratch::customUsername = stringArg(args, 0);
        Scratch::useCustomUsername = true;
        return std::monostate{};
    });
    context.defineNative("__se.vm.costumeInfo", [](const std::vector<Scalar> &args) -> Scalar {
        Sprite *sprite = spriteArg(args);
        if (!sprite) return std::string();
        const auto mask = collision::currentMask(sprite);
        if (!mask || mask->width == 0 || mask->height == 0) return std::string();
        const Costume &costume = sprite->costumes[sprite->currentCostume];
        const double width = sprite->spriteWidthExact > 0.0f ? sprite->spriteWidthExact : sprite->spriteWidth;
        const double height = sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : sprite->spriteHeight;
        return sejson::Mut::object({{"w", width}, {"h", height}, {"rcx", costume.rotationCenterX}, {"rcy", costume.rotationCenterY}, {"mw", mask->width}, {"mh", mask->height}}).dump();
    });
    context.defineNative("__se.vm.costumeMask", [](const std::vector<Scalar> &args) -> Scalar {
        js::Bytes bytes;
        Sprite *sprite = spriteArg(args);
        const auto mask = sprite ? collision::currentMask(sprite) : nullptr;
        if (!mask) return bytes;
        bytes.data.resize(static_cast<size_t>(mask->width) * mask->height);
        for (unsigned y = 0; y < mask->height; y++)
            for (unsigned x = 0; x < mask->width; x++)
                bytes.data[y * mask->width + x] = mask->getPixel(static_cast<int>(x), static_cast<int>(y)) ? 1 : 0;
        return bytes;
    });
    context.defineNative("__se.window", [](const std::vector<Scalar> &) -> Scalar {
        return sejson::Mut::object({{"width", Render::getWidth()}, {"height", Render::getHeight()}}).dump();
    });
    context.defineNative("__se.screen", [](const std::vector<Scalar> &) -> Scalar {
        return sejson::Mut::object({{"width", Render::getScreenWidth()}, {"height", Render::getScreenHeight()}}).dump();
    });
    context.defineNative("__se.vm.requestRedraw", [](const std::vector<Scalar> &) -> Scalar {
        Scratch::forceRedraw = true;
        return std::monostate{};
    });
    context.defineNative("__se.vm.greenFlag", [](const std::vector<Scalar> &) -> Scalar {
        greenFlagPending = true;
        return std::monostate{};
    });
    context.defineNative("__se.vm.keyDown", [](const std::vector<Scalar> &args) -> Scalar {
        const std::string key = stringArg(args, 0);
        if (key == "any") return !Input::inputKeys.empty();
        return std::find(Input::inputKeys.begin(), Input::inputKeys.end(), key) != Input::inputKeys.end();
    });
    context.defineNative("__se.vm.mouse", [](const std::vector<Scalar> &) -> Scalar {
        return sejson::Mut::object({{"x", Input::mouseX()}, {"y", Input::mouseY()}, {"down", Input::mousePointer.isPressed}}).dump();
    });
}
