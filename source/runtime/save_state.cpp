#include "save_state.hpp"

#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "runtime.hpp"
#include "runtime/data/blueprint.hpp"
#include "runtime/unzip.hpp"
#include <audiostack.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem.hpp>
#include <fstream>
#include <icon_snapshot.hpp>
#include <input.hpp>
#include <os.hpp>
#include <timer.hpp>
#include <unordered_set>
#include <vector>

namespace RuntimeSaveState {
namespace {

constexpr char kMagic[8] = {'S', 'E', 'S', 'A', 'V', '0', '1', '\0'};
constexpr char kFooter[8] = {'S', 'E', 'E', 'N', 'D', '0', '1', '\0'};
constexpr uint16_t kFormatMajor = 1;
constexpr uint16_t kFormatMinor = 0;
constexpr uint16_t kSaveVersion = 1;
constexpr uint32_t kHeaderSize = 128;
constexpr uint32_t kMaxPayload = 256u * 1024u * 1024u;
constexpr uint32_t kSectionMetadata = 1;
constexpr uint32_t kSectionSprites = 2;
constexpr uint32_t kSectionBytecode = 3;
constexpr uint32_t kSectionLegacy = 4;
constexpr uint32_t kSectionRuntime = 5;

#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
constexpr bool kHostBigEndian = true;
#else
constexpr bool kHostBigEndian = false;
#endif

// Fields can sit at any address, and some processors can't read a misaligned one directly.
template <typename T>
T loadAt(const void *address) {
    T value;
    std::memcpy(&value, address, sizeof(value));
    return value;
}
uint16_t swap16(uint16_t v) { return kHostBigEndian ? static_cast<uint16_t>((v << 8) | (v >> 8)) : v; }
uint32_t swap32(uint32_t v) {
    return kHostBigEndian ? ((v & 0x000000ffu) << 24) | ((v & 0x0000ff00u) << 8) |
                                ((v & 0x00ff0000u) >> 8) | ((v & 0xff000000u) >> 24)
                          : v;
}
uint64_t swap64(uint64_t v) {
    if (!kHostBigEndian) return v;
    return ((v & 0x00000000000000ffULL) << 56) | ((v & 0x000000000000ff00ULL) << 40) |
           ((v & 0x0000000000ff0000ULL) << 24) | ((v & 0x00000000ff000000ULL) << 8) |
           ((v & 0x000000ff00000000ULL) >> 8) | ((v & 0x0000ff0000000000ULL) >> 24) |
           ((v & 0x00ff000000000000ULL) >> 40) | ((v & 0xff00000000000000ULL) >> 56);
}

class Writer {
  public:
    bool ok = true;
    void u8(uint8_t v) {
        if (ok) out.push_back(v);
    }
    void u16(uint16_t v) {
        v = swap16(v);
        append(&v, 2);
    }
    void u32(uint32_t v) {
        v = swap32(v);
        append(&v, 4);
    }
    void u64(uint64_t v) {
        v = swap64(v);
        append(&v, 8);
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void f32(float v) {
        uint32_t b;
        std::memcpy(&b, &v, 4);
        u32(b);
    }
    void f64(double v) {
        uint64_t b;
        std::memcpy(&b, &v, 8);
        u64(b);
    }
    void boolV(bool v) { u8(v ? 1 : 0); }
    void string(const std::string &v) {
        u32(static_cast<uint32_t>(v.size()));
        append(v.data(), v.size());
    }
    std::string bytes() const { return std::string(reinterpret_cast<const char *>(out.data()), out.size()); }

  private:
    std::vector<uint8_t> out;
    void append(const void *p, size_t n) {
        if (!ok) return;
        const uint8_t *b = static_cast<const uint8_t *>(p);
        out.insert(out.end(), b, b + n);
    }
};

class Reader {
  public:
    explicit Reader(const std::string &b) : data(b), pos(0) {}
    bool ok = true;
    bool u8(uint8_t &v) {
        if (!take(&v, 1)) return false;
        return true;
    }
    bool u16(uint16_t &v) {
        if (!take(&v, 2)) return false;
        v = swap16(v);
        return true;
    }
    bool u32(uint32_t &v) {
        if (!take(&v, 4)) return false;
        v = swap32(v);
        return true;
    }
    bool u64(uint64_t &v) {
        if (!take(&v, 8)) return false;
        v = swap64(v);
        return true;
    }
    bool i32(int32_t &v) {
        uint32_t b;
        if (!u32(b)) return false;
        v = static_cast<int32_t>(b);
        return true;
    }

    template <typename T>
    bool i32(T &v) {
        int32_t t = 0;
        if (!i32(t)) return false;
        v = static_cast<T>(t);
        return true;
    }
    bool f32(float &v) {
        uint32_t b;
        if (!u32(b)) return false;
        std::memcpy(&v, &b, 4);
        return true;
    }
    bool f64(double &v) {
        uint64_t b;
        if (!u64(b)) return false;
        std::memcpy(&v, &b, 8);
        return true;
    }
    bool boolV(bool &v) {
        uint8_t b;
        if (!u8(b)) return false;
        v = b != 0;
        return true;
    }
    bool string(std::string &v) {
        uint32_t n;
        if (!u32(n) || n > kMaxPayload) return false;
        v.resize(n);
        if (n == 0) return true;
        if (!take(v.data(), n)) return false;
        return true;
    }
    bool finished() const { return pos == data.size(); }
    size_t pos;

  private:
    const std::string &data;
    bool take(void *p, size_t n) {
        if (!ok || pos > data.size() || n > data.size() - pos) {
            ok = false;
            return false;
        }
        if (n) std::memcpy(p, data.data() + pos, n);
        pos += n;
        return true;
    }
};

uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xffffffffu;
}
uint32_t crc32(const std::string &v) { return crc32(reinterpret_cast<const uint8_t *>(v.data()), v.size()); }

uint64_t fnv1a(const std::string &v) {
    uint64_t h = 1469598103934665603ULL;
    for (uint8_t c : v) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

void writeValue(Writer &w, const Value &v) {
    if (v.isDouble() && v.isStringTyped()) {
        w.u8(0x80);
        w.f64(v.numberRaw());
        return;
    }
    w.u8(static_cast<uint8_t>(v.getTag()));
    switch (v.getTag()) {
    case Value::Tag::UNDEFINED:
        break;
    case Value::Tag::BOOLEAN:
        w.boolV(v.get<bool>());
        break;
    case Value::Tag::NUMBER:
        w.f64(v.numberRaw());
        break;
    case Value::Tag::STRING_ID:
        w.string(v.get<std::string>());
        break;
    case Value::Tag::COLOR: {
        Color c = v.asColor();
        w.f32(c.hue);
        w.f32(c.saturation);
        w.f32(c.brightness);
        w.f32(c.transparency);
        break;
    }
    }
}

bool readValue(Reader &r, Value &v) {
    uint8_t tag;
    if (!r.u8(tag)) return false;
    if (tag == 0x80) {
        double d;
        if (!r.f64(d)) return false;
        v = Value::stringTypedNumber(d);
        return true;
    }
    switch (static_cast<Value::Tag>(tag)) {
    case Value::Tag::UNDEFINED:
        v = Value(Undefined{});
        return r.ok;
    case Value::Tag::BOOLEAN: {
        bool b;
        if (!r.boolV(b)) return false;
        v = Value(b);
        return true;
    }
    case Value::Tag::NUMBER: {
        double d;
        if (!r.f64(d)) return false;
        v = Value(d);
        return true;
    }
    case Value::Tag::STRING_ID: {
        std::string s;
        if (!r.string(s)) return false;
        v = Value(s);
        return true;
    }
    case Value::Tag::COLOR: {
        float h, s, b, t;
        if (!r.f32(h) || !r.f32(s) || !r.f32(b) || !r.f32(t)) return false;
        v = Value(Color{h, s, b, t});
        return true;
    }
    }
    return false;
}

int32_t blockOrdinal(const Block *b) {
    if (!b) return -1;
    for (size_t i = 0; i < Scratch::blocks.size(); i++)
        if (Scratch::blocks[i] == b) return static_cast<int32_t>(i);
    return -1;
}
Block *blockAt(int32_t ordinal) {
    if (ordinal < 0 || static_cast<size_t>(ordinal) >= Scratch::blocks.size()) return nullptr;
    return Scratch::blocks[static_cast<size_t>(ordinal)];
}

uint32_t nameId(const std::string &name) {
    return static_cast<uint32_t>(fnv1a(name)) & 0x7fffffffu;
}
uint32_t stableSpriteId(const Sprite *s) {
    if (!s) return 0xffffffffu;
    if (!s->isClone) return nameId(s->name);
    return 0x80000000u | static_cast<uint32_t>(s->spawnOrder & 0x7fffffffu);
}
Sprite *spriteAtStableId(uint32_t id) {
    if ((id & 0x80000000u) == 0) {
        for (Sprite *s : Scratch::sprites)
            if (!s->isClone && nameId(s->name) == id) return s;
        return nullptr;
    }
    uint32_t order = id & 0x7fffffffu;
    for (Sprite *s : Scratch::sprites)
        if (s->isClone && (s->spawnOrder & 0x7fffffffu) == order) return s;
    return nullptr;
}

struct SpriteRecord {
    uint32_t id = 0xffffffffu;
    uint32_t originalId = 0xffffffffu;
    std::string name;
    bool isStage = false, draggable = false, visible = false, isClone = false, toDelete = false, shouldDoSpriteClick = false;
    int32_t currentCostume = 0, layer = 0;
    double x = 0, y = 0, rotation = 0, size = 100, stretchX = 100, stretchY = 100;
    uint8_t rotationStyle = 0;
    float ghost = 0, brightness = 0, color = 0, fisheye = 0, whirl = 0, pixelate = 0, mosaic = 0;
    float volume = 100, pitch = 100, pan = 100;
    int instrument = 1;
    bool penDown = false;
    double penSize = 1, penHue = 66.66, penSaturation = 100, penBrightness = 100, penTransparency = 0, penShade = 50;
    std::string ttsGender, ttsLanguage, ttsPlaybackRate;
    uint64_t spawnOrder = 0;
    std::vector<std::pair<std::string, uint8_t>> variableVariant;
    struct VariableRecord {
        std::string mapId, id, name;
        uint8_t variant = 0;
        double number = 0;
        std::string string;
        bool boolean = false;
        bool cloud = false;
        Value value;
    };
    std::vector<VariableRecord> variables;
    struct ListRecord {
        std::string id, name, mapId;
        std::vector<Value> items;
    };
    std::vector<ListRecord> lists;
};

void writeSpriteRecord(Writer &w, const SpriteRecord &r) {
    w.u32(r.id);
    w.u32(r.originalId);
    w.string(r.name);
    w.boolV(r.isStage);
    w.boolV(r.draggable);
    w.boolV(r.visible);
    w.boolV(r.isClone);
    w.boolV(r.toDelete);
    w.boolV(r.shouldDoSpriteClick);
    w.i32(r.currentCostume);
    w.i32(r.layer);
    w.f64(r.x);
    w.f64(r.y);
    w.f64(r.rotation);
    w.f64(r.size);
    w.f64(r.stretchX);
    w.f64(r.stretchY);
    w.u8(r.rotationStyle);
    w.f32(r.ghost);
    w.f32(r.brightness);
    w.f32(r.color);
    w.f32(r.fisheye);
    w.f32(r.whirl);
    w.f32(r.pixelate);
    w.f32(r.mosaic);
    w.f32(r.volume);
    w.f32(r.pitch);
    w.f32(r.pan);
    w.i32(r.instrument);
    w.boolV(r.penDown);
    w.f64(r.penSize);
    w.f64(r.penHue);
    w.f64(r.penSaturation);
    w.f64(r.penBrightness);
    w.f64(r.penTransparency);
    w.f64(r.penShade);
    w.string(r.ttsGender);
    w.string(r.ttsLanguage);
    w.string(r.ttsPlaybackRate);
    w.u64(r.spawnOrder);
    w.u32(static_cast<uint32_t>(r.variables.size()));
    for (const auto &v : r.variables) {
        w.string(v.mapId);
        w.string(v.id);
        w.string(v.name);
        w.u8(v.variant);
#ifdef ENABLE_CLOUDVARS
        w.boolV(v.cloud);
#else
        w.boolV(false);
#endif
        if (v.variant == 0) writeValue(w, v.value);
        else if (v.variant == 1) w.f64(v.number);
        else if (v.variant == 2) w.string(v.string);
        else w.boolV(v.boolean);
    }
    w.u32(static_cast<uint32_t>(r.lists.size()));
    for (const auto &l : r.lists) {
        w.string(l.mapId);
        w.string(l.id);
        w.string(l.name);
        w.u32(static_cast<uint32_t>(l.items.size()));
        for (const Value &v : l.items)
            writeValue(w, v);
    }
}

bool readSpriteRecord(Reader &r, SpriteRecord &s) {
    if (!r.u32(s.id) || !r.u32(s.originalId) || !r.string(s.name)) return false;
    if (!r.boolV(s.isStage) || !r.boolV(s.draggable) || !r.boolV(s.visible) || !r.boolV(s.isClone) || !r.boolV(s.toDelete) || !r.boolV(s.shouldDoSpriteClick)) return false;
    if (!r.i32(s.currentCostume) || !r.i32(s.layer) || !r.f64(s.x) || !r.f64(s.y) || !r.f64(s.rotation) || !r.f64(s.size) || !r.f64(s.stretchX) || !r.f64(s.stretchY) || !r.u8(s.rotationStyle)) return false;
    if (!r.f32(s.ghost) || !r.f32(s.brightness) || !r.f32(s.color) || !r.f32(s.fisheye) || !r.f32(s.whirl) || !r.f32(s.pixelate) || !r.f32(s.mosaic)) return false;
    if (!r.f32(s.volume) || !r.f32(s.pitch) || !r.f32(s.pan) || !r.i32(s.instrument)) return false;
    if (!r.boolV(s.penDown) || !r.f64(s.penSize) || !r.f64(s.penHue) || !r.f64(s.penSaturation) || !r.f64(s.penBrightness) || !r.f64(s.penTransparency) || !r.f64(s.penShade)) return false;
    if (!r.string(s.ttsGender) || !r.string(s.ttsLanguage) || !r.string(s.ttsPlaybackRate) || !r.u64(s.spawnOrder)) return false;
    uint32_t vc;
    if (!r.u32(vc) || vc > 100000) return false;
    for (uint32_t i = 0; i < vc; i++) {
        SpriteRecord::VariableRecord v;
        if (!r.string(v.mapId) || !r.string(v.id) || !r.string(v.name) || !r.u8(v.variant) || !r.boolV(v.cloud)) return false;
        if (v.variant == 0) {
            if (!readValue(r, v.value)) return false;
        } else if (v.variant == 1) {
            if (!r.f64(v.number)) return false;
        } else if (v.variant == 2) {
            if (!r.string(v.string)) return false;
        } else {
            if (!r.boolV(v.boolean)) return false;
        }
        s.variables.push_back(std::move(v));
    }
    uint32_t lc;
    if (!r.u32(lc) || lc > 100000) return false;
    for (uint32_t i = 0; i < lc; i++) {
        SpriteRecord::ListRecord l;
        uint32_t ic;
        if (!r.string(l.mapId) || !r.string(l.id) || !r.string(l.name) || !r.u32(ic) || ic > 1000000) return false;
        for (uint32_t j = 0; j < ic; j++) {
            Value v;
            if (!readValue(r, v)) return false;
            l.items.push_back(std::move(v));
        }
        s.lists.push_back(std::move(l));
    }
    return r.ok;
}

SpriteRecord captureSprite(Sprite *s) {
    SpriteRecord r;
    r.id = stableSpriteId(s);
    r.originalId = s->isClone ? stableSpriteId(s->cloneOriginal) : r.id;
    r.name = s->name;
    r.isStage = s->isStage;
    r.draggable = s->draggable;
    r.visible = s->visible;
    r.isClone = s->isClone;
    r.toDelete = s->toDelete;
    r.shouldDoSpriteClick = s->shouldDoSpriteClick;
    r.currentCostume = s->currentCostume;
    r.layer = s->layer;
    r.x = s->xPosition;
    r.y = s->yPosition;
    r.rotation = s->rotation;
    r.size = s->size;
    r.stretchX = s->stretchX;
    r.stretchY = s->stretchY;
    r.rotationStyle = static_cast<uint8_t>(s->rotationStyle);
    r.ghost = s->ghostEffect;
    r.brightness = s->brightnessEffect;
    r.color = s->colorEffect;
    r.fisheye = s->fisheyeEffect;
    r.whirl = s->whirlEffect;
    r.pixelate = s->pixelateEffect;
    r.mosaic = s->mosaicEffect;
    r.volume = s->volume;
    r.pitch = s->pitch;
    r.pan = s->pan;
    r.instrument = s->instrument;
    r.penDown = s->penData.down;
    r.penSize = s->penData.size;
    r.penHue = s->penData.color.hue;
    r.penSaturation = s->penData.color.saturation;
    r.penBrightness = s->penData.color.brightness;
    r.penTransparency = s->penData.color.transparency;
    r.penShade = s->penData.shade;
    r.ttsGender = s->textToSpeechData.gender;
    r.ttsLanguage = s->textToSpeechData.language;
    r.ttsPlaybackRate = s->textToSpeechData.playbackRate;
    r.spawnOrder = s->spawnOrder;
    for (const auto &kv : s->variables) {
        const Variable &v = kv.second;
#ifdef ENABLE_CLOUDVARS
        if (v.cloud) continue;
#endif
        SpriteRecord::VariableRecord q;
        q.mapId = kv.first;
        q.id = v.id;
        q.name = v.name;
        q.variant = static_cast<uint8_t>(v.value.index());
        if (v.value.index() == 0) q.value = std::get<Value>(v.value);
        else if (v.value.index() == 1) q.number = std::get<double>(v.value);
        else if (v.value.index() == 2) q.string = *std::get<std::shared_ptr<const std::string>>(v.value);
        else q.boolean = std::get<bool>(v.value);
        r.variables.push_back(std::move(q));
    }
    for (const auto &kv : s->lists) {
        const List &l = kv.second;
        SpriteRecord::ListRecord q;
        q.mapId = kv.first;
        q.id = l.id;
        q.name = l.name;
        for (const Value &value : l.items) q.items.push_back(value);
        r.lists.push_back(std::move(q));
    }
    return r;
}

void applySpriteRecord(Sprite *s, const SpriteRecord &r) {
    s->name = r.name;
    s->isStage = r.isStage;
    s->draggable = r.draggable;
    s->visible = r.visible;
    s->isClone = r.isClone;
    s->toDelete = r.toDelete;
    s->shouldDoSpriteClick = r.shouldDoSpriteClick;
    s->currentCostume = (r.currentCostume >= 0 && r.currentCostume < static_cast<int>(s->costumes.size())) ? r.currentCostume : 0;
    s->xPosition = r.x;
    s->yPosition = r.y;
    s->rotation = r.rotation;
    s->size = r.size;
    s->stretchX = static_cast<float>(r.stretchX);
    s->stretchY = static_cast<float>(r.stretchY);
    s->layer = r.layer;
    s->rotationStyle = static_cast<Sprite::RotationStyle>(r.rotationStyle);
    s->ghostEffect = r.ghost;
    s->brightnessEffect = r.brightness;
    s->colorEffect = r.color;
    s->fisheyeEffect = r.fisheye;
    s->whirlEffect = r.whirl;
    s->pixelateEffect = r.pixelate;
    s->mosaicEffect = r.mosaic;
    s->volume = r.volume;
    s->pitch = r.pitch;
    s->pan = r.pan;
    s->instrument = r.instrument;
    s->penData.down = r.penDown;
    s->penData.size = r.penSize;
    s->penData.color.hue = r.penHue;
    s->penData.color.saturation = r.penSaturation;
    s->penData.color.brightness = r.penBrightness;
    s->penData.color.transparency = r.penTransparency;
    s->penData.color.changed();
    s->penData.shade = r.penShade;
    s->textToSpeechData.gender = r.ttsGender;
    s->textToSpeechData.language = r.ttsLanguage;
    s->textToSpeechData.playbackRate = r.ttsPlaybackRate;
    s->spawnOrder = r.spawnOrder;
    for (const auto &q : r.variables) {
#ifdef ENABLE_CLOUDVARS
        if (q.cloud) continue;
#endif
        Variable &v = s->variables[q.mapId];
        v.id = q.id;
        v.name = q.name;
#ifdef ENABLE_CLOUDVARS
        v.cloud = q.cloud;
#endif
        if (q.variant == 0) v.value = q.value;
        else if (q.variant == 1) v.value = q.number;
        else if (q.variant == 2) v.value = std::make_shared<const std::string>(q.string);
        else v.value = q.boolean;
    }
    s->variablesByNameFor = static_cast<size_t>(-1);
    for (const auto &q : r.lists) {
        List &l = s->lists[q.mapId];
        l.id = q.id;
        l.name = q.name;
        l.items.clear();
        for (const Value &value : q.items) l.items.push_back(value);
    }
}

struct LegacyStateRecord;
struct LegacyThreadRecord {
    uint64_t id = 0, originId = 0, parentId = 0;
    uint32_t spriteId = 0xffffffffu, hatOrd = 0xffffffffu, nextOrd = 0xffffffffu;
    int32_t finished = 1;
    bool warp = false;
    std::string waitingSound;
    Value returnValue;
    struct ScopeRecord {
        std::string key;
        Value value;
    };
    std::vector<ScopeRecord> scopes;
    std::vector<int32_t> callStack;
    std::vector<LegacyStateRecord *> states;
};
struct LegacyStateRecord {
    int32_t blockOrd = -1;
    int completed = 0;
    double repeat = -1, waitDuration = 0, glideSX = 0, glideSY = 0, glideEX = 0, glideEY = 0;
    int musicChannel = 0;
    std::string name;
    double waitElapsed = 0;
    std::vector<uint64_t> threads;
    LegacyThreadRecord nested;
    bool hasNested = false;
};

void writeLegacyThreadFields(Writer &w, const LegacyThreadRecord &t) {
    w.u64(t.id);
    w.u64(t.originId);
    w.u32(t.spriteId);
    w.i32(static_cast<int32_t>(t.hatOrd));
    w.i32(static_cast<int32_t>(t.nextOrd));
    w.u64(t.parentId);
    w.i32(t.finished);
    w.boolV(t.warp);
    w.string(t.waitingSound);
    writeValue(w, t.returnValue);
    w.u32(static_cast<uint32_t>(t.scopes.size()));
    for (const auto &s : t.scopes) {
        w.string(s.key);
        writeValue(w, s.value);
    }
    w.u32(static_cast<uint32_t>(t.callStack.size()));
    for (int32_t b : t.callStack)
        w.i32(b);
}

void writeLegacyState(Writer &w, const LegacyStateRecord &s);
void writeLegacyThreadStates(Writer &w, const LegacyThreadRecord &t) {
    writeLegacyThreadFields(w, t);
    w.u32(static_cast<uint32_t>(t.states.size()));
    for (const LegacyStateRecord *st : t.states) {
        if (st) writeLegacyState(w, *st);
        else {
            static const LegacyStateRecord empty;
            writeLegacyState(w, empty);
        }
    }
}
void writeLegacyState(Writer &w, const LegacyStateRecord &s) {
    w.i32(s.blockOrd);
    w.i32(s.completed);
    w.f64(s.repeat);
    w.f64(s.waitDuration);
    w.f64(s.glideSX);
    w.f64(s.glideSY);
    w.f64(s.glideEX);
    w.f64(s.glideEY);
    w.i32(s.musicChannel);
    w.string(s.name);
    w.f64(s.waitElapsed);
    w.u32(static_cast<uint32_t>(s.threads.size()));
    for (uint64_t i : s.threads)
        w.u64(i);
    w.boolV(s.hasNested);
    if (s.hasNested) writeLegacyThreadStates(w, s.nested);
}

bool readLegacyThreadFields(Reader &r, LegacyThreadRecord &t) {
    uint32_t so, cs;
    int32_t hat, next;
    if (!r.u64(t.id) || !r.u64(t.originId) || !r.u32(t.spriteId) || !r.i32(hat) || !r.i32(next) || !r.u64(t.parentId) || !r.i32(t.finished) || !r.boolV(t.warp) || !r.string(t.waitingSound) || !readValue(r, t.returnValue) || !r.u32(so) || so > 100000) return false;
    t.hatOrd = hat < 0 ? 0xffffffffu : static_cast<uint32_t>(hat);
    t.nextOrd = next < 0 ? 0xffffffffu : static_cast<uint32_t>(next);
    for (uint32_t i = 0; i < so; i++) {
        LegacyThreadRecord::ScopeRecord s;
        if (!r.string(s.key) || !readValue(r, s.value)) return false;
        t.scopes.push_back(std::move(s));
    }
    if (!r.u32(cs) || cs > 100000) return false;
    for (uint32_t i = 0; i < cs; i++) {
        int32_t b;
        if (!r.i32(b)) return false;
        t.callStack.push_back(b);
    }
    return r.ok;
}
bool readLegacyState(Reader &r, LegacyStateRecord &s);
bool readLegacyThreadStates(Reader &r, LegacyThreadRecord &t) {
    if (!readLegacyThreadFields(r, t)) return false;
    uint32_t n;
    if (!r.u32(n) || n > 100000) return false;
    for (uint32_t i = 0; i < n; i++) {
        LegacyStateRecord *st = new LegacyStateRecord();
        if (!readLegacyState(r, *st)) {
            delete st;
            return false;
        }
        t.states.push_back(st);
    }
    return r.ok;
}
bool readLegacyState(Reader &r, LegacyStateRecord &s) {
    uint32_t tc;
    if (!r.i32(s.blockOrd) || !r.i32(s.completed) || !r.f64(s.repeat) || !r.f64(s.waitDuration) || !r.f64(s.glideSX) || !r.f64(s.glideSY) || !r.f64(s.glideEX) || !r.f64(s.glideEY) || !r.i32(s.musicChannel) || !r.string(s.name) || !r.f64(s.waitElapsed) || !r.u32(tc) || tc > 100000) return false;
    for (uint32_t i = 0; i < tc; i++) {
        uint64_t q;
        if (!r.u64(q)) return false;
        s.threads.push_back(q);
    }
    if (!r.boolV(s.hasNested)) return false;
    if (s.hasNested && !readLegacyThreadStates(r, s.nested)) return false;
    return r.ok;
}

void captureLegacyThreadStates(ScriptThread *t, LegacyThreadRecord &r) {
    r.id = t->id;
    r.originId = t->originId;
    r.spriteId = stableSpriteId(t->sprite);
    r.hatOrd = blockOrdinal(t->blockHat);
    r.nextOrd = blockOrdinal(t->nextBlock);
    r.parentId = t->parentThread ? t->parentThread->id : 0;
    r.finished = t->finished;
    r.warp = t->withoutScreenRefresh;
    r.waitingSound = t->waitingSoundName;
    r.returnValue = t->returnValue;
    for (const auto &kv : t->MyBlocksVariablen) {
        LegacyThreadRecord::ScopeRecord s;
        s.key = kv.first;
        s.value = kv.second;
        r.scopes.push_back(std::move(s));
    }
    for (Block *b : t->callStack)
        r.callStack.push_back(blockOrdinal(b));
    for (const auto &kv : t->states) {
        BlockState *st = kv.second;
        if (!st) continue;
        LegacyStateRecord *s = new LegacyStateRecord();
        s->blockOrd = blockOrdinal(kv.first);
        s->completed = st->completedSteps;
        s->repeat = st->repeatTimes;
        s->waitDuration = st->waitDuration;
        s->glideSX = st->glideStartX;
        s->glideSY = st->glideStartY;
        s->glideEX = st->glideEndX;
        s->glideEY = st->glideEndY;
        s->musicChannel = st->musicChannel;
        s->name = st->name;
        s->waitElapsed = st->waitTimer.getTimeMsDouble();
        s->threads = st->threads;
        if (st->myBlockThread) {
            s->hasNested = true;
            captureLegacyThreadStates(st->myBlockThread, s->nested);
        }
        r.states.push_back(s);
    }
}

ScriptThread *restoreLegacyThread(const LegacyThreadRecord &r) {
    ScriptThread *t = new ScriptThread();
    t->id = r.id;
    t->originId = r.originId;
    t->sprite = spriteAtStableId(r.spriteId);
    t->blockHat = blockAt(static_cast<int32_t>(r.hatOrd));
    t->nextBlock = blockAt(static_cast<int32_t>(r.nextOrd));
    t->parentThread = nullptr;
    t->finished = r.finished;
    t->withoutScreenRefresh = r.warp;
    t->waitingSoundName = r.waitingSound;
    if (t->sprite && !t->waitingSoundName.empty()) Scratch::startSoundUntilDone(t->sprite, t->waitingSoundName, t->waitingSoundName);
    t->returnValue = r.returnValue;
    for (const auto &s : r.scopes)
        t->MyBlocksVariablen[s.key] = s.value;
    for (int32_t b : r.callStack)
        t->callStack.push_back(blockAt(b));
    return t;
}

void restoreLegacyStates(ScriptThread *t, const std::vector<LegacyStateRecord *> &states) {
    for (const LegacyStateRecord *sp : states) {
        if (!sp) continue;
        const LegacyStateRecord &s = *sp;
        Block *b = blockAt(s.blockOrd);
        if (!b) continue;
        BlockState *st = t->getState(b);
        st->completedSteps = s.completed;
        st->repeatTimes = s.repeat;
        st->waitDuration = s.waitDuration;
        st->glideStartX = s.glideSX;
        st->glideStartY = s.glideSY;
        st->glideEndX = s.glideEX;
        st->glideEndY = s.glideEY;
        st->musicChannel = s.musicChannel;
        st->name = s.name;
        st->waitTimer.start();
        st->waitTimer.setElapsedMs(s.waitElapsed);
        st->threads = s.threads;
        if (s.hasNested) {
            st->myBlockThread = restoreLegacyThread(s.nested);
            if (st->myBlockThread) restoreLegacyStates(st->myBlockThread, s.nested.states);
        } else st->myBlockThread = nullptr;
    }
}

struct BytecodeCallRecord {
    uint32_t procedure = 0xffffffffu, ret = 0xffffffffu, stackBase = 0, argCount = 0;
    bool wants = false, previous = false;
};
struct BytecodeThreadRecord {
    uint64_t id = 0;
    uint32_t spriteId = 0xffffffffu, hatOrd = 0xffffffffu;
    uint32_t pc = 0xffffffffu, hatInstruction = 0xffffffffu;
    int finished = 1;
    bool warp = false, jitSuppress = false;
    std::vector<double> numbers;
    std::vector<std::string> strings;
    std::vector<uint8_t> bools;
    std::vector<Color> colors;
    std::vector<Value> values;
    std::vector<BytecodeCallRecord> frames;
    uint32_t pending = 0xffffffffu;
    double waitElapsed = 0, sleep = 0;
    bool sleeping = false, waitingBroadcast = false, waitingSound = false, killed = false, escaped = false;
    std::vector<uint64_t> waitHandles;
    std::string soundName;
    bool hasBlocking = false;
    std::string blockingOpcode;
    std::vector<std::pair<std::string, Value>> blockingInputs;
    bool hasBridge = false;
    LegacyThreadRecord bridge;
    uint64_t legacyId = 0;
};

void writeBytecodeThread(Writer &w, const BytecodeThreadRecord &t) {
    w.u64(t.id);
    w.u32(t.spriteId);
    w.u32(t.hatOrd);
    w.u32(t.pc);
    w.u32(t.hatInstruction);
    w.i32(t.finished);
    w.boolV(t.warp);
    w.boolV(t.jitSuppress);
    w.u32(t.numbers.size());
    for (double v : t.numbers)
        w.f64(v);
    w.u32(t.strings.size());
    for (const auto &s : t.strings)
        w.string(s);
    w.u32(t.bools.size());
    for (uint8_t v : t.bools)
        w.u8(v);
    w.u32(t.colors.size());
    for (const Color &c : t.colors) {
        w.f32(c.hue);
        w.f32(c.saturation);
        w.f32(c.brightness);
        w.f32(c.transparency);
    }
    w.u32(t.values.size());
    for (const Value &v : t.values)
        writeValue(w, v);
    w.u32(t.frames.size());
    for (const auto &f : t.frames) {
        w.u32(f.procedure);
        w.u32(f.ret);
        w.u32(f.stackBase);
        w.u32(f.argCount);
        w.boolV(f.wants);
        w.boolV(f.previous);
    }
    w.u32(t.pending);
    w.f64(t.waitElapsed);
    w.f64(t.sleep);
    w.boolV(t.sleeping);
    w.boolV(t.waitingBroadcast);
    w.boolV(t.waitingSound);
    w.boolV(t.killed);
    w.boolV(t.escaped);
    w.u32(t.waitHandles.size());
    for (uint64_t h : t.waitHandles)
        w.u64(h);
    w.string(t.soundName);
    w.boolV(t.hasBlocking);
    w.string(t.blockingOpcode);
    w.u32(t.blockingInputs.size());
    for (const auto &kv : t.blockingInputs) {
        w.string(kv.first);
        writeValue(w, kv.second);
    }
    w.boolV(t.hasBridge);
    if (t.hasBridge) writeLegacyThreadStates(w, t.bridge);
    w.u64(t.legacyId);
}

bool readBytecodeThread(Reader &r, BytecodeThreadRecord &t) {
    uint32_t n;
    if (!r.u64(t.id) || !r.u32(t.spriteId) || !r.u32(t.hatOrd) || !r.u32(t.pc) || !r.u32(t.hatInstruction) || !r.i32(t.finished) || !r.boolV(t.warp) || !r.boolV(t.jitSuppress)) return false;
    if (!r.u32(n) || n > 1000000) return false;
    for (uint32_t i = 0; i < n; i++) {
        double v;
        if (!r.f64(v)) return false;
        t.numbers.push_back(v);
    }
    if (!r.u32(n) || n > 1000000) return false;
    for (uint32_t i = 0; i < n; i++) {
        std::string v;
        if (!r.string(v)) return false;
        t.strings.push_back(std::move(v));
    }
    if (!r.u32(n) || n > 1000000) return false;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t v;
        if (!r.u8(v)) return false;
        t.bools.push_back(v);
    }
    if (!r.u32(n) || n > 1000000) return false;
    for (uint32_t i = 0; i < n; i++) {
        float h, s, b, tr;
        if (!r.f32(h) || !r.f32(s) || !r.f32(b) || !r.f32(tr)) return false;
        t.colors.push_back(Color{h, s, b, tr});
    }
    if (!r.u32(n) || n > 1000000) return false;
    for (uint32_t i = 0; i < n; i++) {
        Value v;
        if (!readValue(r, v)) return false;
        t.values.push_back(std::move(v));
    }
    if (!r.u32(n) || n > 100000) return false;
    for (uint32_t i = 0; i < n; i++) {
        BytecodeCallRecord f;
        if (!r.u32(f.procedure) || !r.u32(f.ret) || !r.u32(f.stackBase) || !r.u32(f.argCount) || !r.boolV(f.wants) || !r.boolV(f.previous)) return false;
        t.frames.push_back(f);
    }
    if (!r.u32(t.pending) || !r.f64(t.waitElapsed) || !r.f64(t.sleep) || !r.boolV(t.sleeping) || !r.boolV(t.waitingBroadcast) || !r.boolV(t.waitingSound) || !r.boolV(t.killed) || !r.boolV(t.escaped) || !r.u32(n) || n > 100000) return false;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t h;
        if (!r.u64(h)) return false;
        t.waitHandles.push_back(h);
    }
    if (!r.string(t.soundName) || !r.boolV(t.hasBlocking) || !r.string(t.blockingOpcode)) return false;
    {
        uint32_t bn;
        if (!r.u32(bn) || bn > 100000) return false;
        for (uint32_t i = 0; i < bn; i++) {
            std::string nm;
            Value bv;
            if (!r.string(nm) || !readValue(r, bv)) return false;
            t.blockingInputs.push_back({std::move(nm), std::move(bv)});
        }
    }
    if (!r.boolV(t.hasBridge)) return false;
    if (t.hasBridge && !readLegacyThreadStates(r, t.bridge)) return false;
    if (!r.u64(t.legacyId)) return false;
    return r.ok;
}

struct StagedSnapshot {
    std::vector<SpriteRecord> sprites;
    std::vector<LegacyThreadRecord> legacy;
    std::vector<BytecodeThreadRecord> bytecode;
    std::string projectRef;
    uint64_t virtualNs = 0;
    bool virtualActive = false;
    uint64_t fast0 = 0, fast1 = 0;
    uint32_t fa = 0, fb = 0, fc = 0, fd = 0;
    bool sfc = false;
    double tempo = 60, counter = 0;
    int fps = 30, projectWidth = 480, projectHeight = 360, cloneCount = 0, maxClones = 300;
    bool turbo = false, fencing = true, hq = false, accuratePen = false, accurateCollision = true, misc = false, highQuality = false, forceRedraw = false;
    std::string answer, nextProjectData, newBroadcast;
    bool nextProject = false;
};

std::string projectReferencePath() {
    std::string path = Unzip::filePath;
    while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
        path.pop_back();
    std::string root = OS::getScratchFolderLocation();
    while (!root.empty() && (root.back() == '/' || root.back() == '\\'))
        root.pop_back();
    const std::string cachePrefix = root + "/cache/";
    if (path.compare(0, cachePrefix.size(), cachePrefix) == 0) {
        std::string relative = path.substr(cachePrefix.size());
        const std::string base = root + "/" + relative;
        for (const char *ext : {".sb3", ".sb2", ".sb"})
            if (FileSystem::fileExists(base + ext)) return base + ext;
        return base + ".sb3";
    }
    return path;
}

uint64_t currentProjectFingerprint() {
    return fnv1a(projectReferencePath());
}

uint64_t hashFileContents(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return 0;
    uint64_t hash = 1469598103934665603ULL;
    char buffer[16384];
    while (file) {
        file.read(buffer, sizeof(buffer));
        const std::streamsize count = file.gcount();
        for (std::streamsize i = 0; i < count; i++) {
            hash ^= static_cast<uint8_t>(buffer[i]);
            hash *= 1099511628211ULL;
        }
    }
    return file.bad() ? 0 : hash;
}

uint64_t computeProjectContentHash() {
    const std::string reference = projectReferencePath();
    if (FileSystem::fileExists(reference)) return hashFileContents(reference);
    if (!Unzip::zipBuffer.empty()) {
        uint64_t hash = 1469598103934665603ULL;
        for (char byte : Unzip::zipBuffer) {
            hash ^= static_cast<uint8_t>(byte);
            hash *= 1099511628211ULL;
        }
        return hash;
    }
    if (FileSystem::isDirectory(Unzip::filePath)) {
        const std::string jsonPath = Unzip::filePath + "/project.json";
        if (FileSystem::fileExists(jsonPath)) return hashFileContents(jsonPath);
    }
    // An unpacked project built into the app has no file path.
    if (Unzip::filePath.empty() && Scratch::projectType == ProjectType::UNZIPPED) {
        for (const char *name : {"project/project.json", "project/bytecode.cache"}) {
            const std::string path = OS::getRomFSLocation() + name;
            if (FileSystem::fileExists(path)) return hashFileContents(path);
        }
    }
    return 0;
}

uint64_t currentProjectContentHash() {
#ifdef __VFLASH__
    // The project is on a disc, which is slow to read and doesn't change.
    static std::string hashedPath;
    static uint64_t hash = 0;
    if (hash == 0 || hashedPath != Unzip::filePath) {
        hash = computeProjectContentHash();
        hashedPath = Unzip::filePath;
    }
    return hash;
#else
    return computeProjectContentHash();
#endif
}

std::string buildId() { return std::string("1.3.0"); }
Writer captureSections() {
    return Writer();
}

void appendSection(std::string &payload, uint32_t id, const std::string &body) {
    uint32_t reserved = 0;
    Writer w;
    w.u32(id);
    w.u32(static_cast<uint32_t>(body.size()));
    w.u32(crc32(body));
    w.u32(reserved);
    payload += w.bytes();
    payload += body;
}

} // anonymous namespace

uint64_t projectFingerprint() { return currentProjectFingerprint(); }
uint64_t projectContentHash() { return currentProjectContentHash(); }

Result createSnapshot(std::string &out) {
    if (Scratch::sprites.empty() || Scratch::stageSprite == nullptr) return Result::MissingProject;

    std::string metadataPayload, runtimePayload, spritePayload, bytePayload, legacyPayload;
    Writer m;
    m.string(projectReferencePath());
    m.string(OS::getPlatform());
    m.string(buildId());
    m.u64(currentProjectContentHash());
    metadataPayload = m.bytes();

    Writer sp;
    sp.u32(static_cast<uint32_t>(Scratch::sprites.size()));
    for (Sprite *s : Scratch::sprites) {
        SpriteRecord r = captureSprite(s);
        writeSpriteRecord(sp, r);
    }
    spritePayload = sp.bytes();

    Writer bc;
    bc.u32(static_cast<uint32_t>(BytecodeExecutor::threads.size()));
    for (BytecodeThread *t : BytecodeExecutor::threads) {
        BytecodeThreadRecord r;
        r.id = t->id;
        r.spriteId = stableSpriteId(t->sprite);
        r.hatOrd = blockOrdinal(t->hatBlock);
        r.pc = t->pc;
        r.hatInstruction = t->hatInstruction;
        r.finished = t->finished;
        r.warp = t->withoutScreenRefresh;
        r.jitSuppress = t->jitSuppressOnce;
        r.numbers = t->numberStack;
        r.strings = t->stringStack;
        r.bools = t->boolStack;
        r.colors = t->colorStack;
        r.values = t->valueStack;
        for (const BytecodeCallFrame &f : t->callStack) {
            BytecodeCallRecord q;
            q.procedure = f.procedureIndex;
            q.ret = f.returnInstruction;
            q.stackBase = f.stackBase;
            q.argCount = f.argCount;
            q.wants = f.wantsValue;
            q.previous = f.previousWarp;
            r.frames.push_back(q);
        }
        r.pending = t->pendingRecursiveCallPc;
        r.waitElapsed = t->isSleeping ? BlockExecutor::frameClockMs - t->waitStartMs : 0.0;
        r.sleep = t->sleepTimer;
        r.sleeping = t->isSleeping;
        r.waitingBroadcast = t->isWaitingForBroadcast;
        r.waitingSound = t->isWaitingForSound;
        r.waitHandles = t->waitHandle;
        r.soundName = t->soundName;
        r.killed = t->killed;
        r.escaped = t->escapedToLegacy;
        r.legacyId = t->legacyThreadId;
        r.hasBlocking = t->blockingBlock != nullptr;
        if (r.hasBlocking && t->blockingBlock) {
            r.blockingOpcode = t->blockingBlock->opcode;
            for (const auto &kv : t->blockingBlock->inputs)
                r.blockingInputs.push_back({kv.first, kv.second.value});
        }
        r.hasBridge = t->bridgeThread != nullptr;
        if (r.hasBridge) captureLegacyThreadStates(t->bridgeThread, r.bridge);
        writeBytecodeThread(bc, r);
    }
    bytePayload = bc.bytes();

    Writer lp;
    lp.u32(static_cast<uint32_t>(BlockExecutor::threads.size()));
    for (ScriptThread *t : BlockExecutor::threads) {
        LegacyThreadRecord r;
        captureLegacyThreadStates(t, r);
        writeLegacyThreadStates(lp, r);
    }
    legacyPayload = lp.bytes();

    Writer rp;
    rp.string(Unzip::filePath);
    rp.i32(Scratch::projectWidth);
    rp.i32(Scratch::projectHeight);
    rp.i32(Scratch::cloneCount);
    rp.i32(Scratch::maxClones);
    rp.i32(Scratch::FPS);
    rp.f64(Scratch::tempo);
    rp.f64(Scratch::counter);
    rp.boolV(Scratch::turbo);
    rp.boolV(Scratch::fencing);
    rp.boolV(Scratch::hqpen);
    rp.boolV(Scratch::accuratePen);
    rp.boolV(Scratch::accurateCollision);
    rp.boolV(Scratch::miscellaneousLimits);
    rp.boolV(Scratch::highQualitySvgs);
    rp.boolV(Scratch::forceRedraw);
    rp.string(Scratch::answer);
    rp.boolV(Scratch::nextProject);
    rp.string(Scratch::dataNextProject.asString());
    rp.string(Scratch::newBroadcast);
    uint64_t r0, r1;
    uint32_t a, b, c, d;
    bool sfc;
    fastRandomSaveState(r0, r1, a, b, c, d, sfc);
    rp.u64(r0);
    rp.u64(r1);
    rp.u32(a);
    rp.u32(b);
    rp.u32(c);
    rp.u32(d);
    rp.boolV(sfc);
    rp.boolV(Timer::virtualClockActive());
    rp.u64(Timer::virtualClockActive() ? static_cast<uint64_t>(Timer::virtualClockNs()) : 0);
    rp.i32(Input::mousePointer.x);
    rp.i32(Input::mousePointer.y);
    rp.i32(Input::mousePointer.rawX);
    rp.i32(Input::mousePointer.rawY);
    rp.u64(static_cast<uint64_t>(Input::mousePointer.heldFrames));
    rp.boolV(Input::mousePointer.isPressed);
    rp.boolV(Input::mousePointer.isMoving);
    rp.i32(Input::mousePointer.mouseButton);
    rp.u32(Input::keyHeldDuration.size());
    for (const auto &kv : Input::keyHeldDuration) {
        rp.string(kv.first);
        rp.i32(kv.second);
    }
    rp.u32(Input::inputBuffer.size());
    for (const std::string &s : Input::inputBuffer)
        rp.string(s);
    rp.u32(Input::codePressedBlockOpcodes.size());
    for (Block *block : Input::codePressedBlockOpcodes)
        rp.i32(blockOrdinal(block));
    rp.string(Input::inputText);
    rp.f64(static_cast<double>(Input::mouseScrollDelta));
    rp.f64(static_cast<double>(Input::mouseScrollPrecise));
    runtimePayload = rp.bytes();

    std::string payload;
    Writer pc;
    pc.u32(5);
    payload = pc.bytes();
    appendSection(payload, kSectionMetadata, metadataPayload);
    appendSection(payload, kSectionSprites, spritePayload);
    appendSection(payload, kSectionBytecode, bytePayload);
    appendSection(payload, kSectionLegacy, legacyPayload);
    appendSection(payload, kSectionRuntime, runtimePayload);

    uint64_t fingerprint = currentProjectFingerprint();
    uint64_t ts = static_cast<uint64_t>(std::time(nullptr));
    uint32_t flags = 0;
    std::string h(kHeaderSize, '\0');
    uint8_t *hp = reinterpret_cast<uint8_t *>(&h[0]);
    std::memcpy(hp, kMagic, 8);
    uint16_t major = swap16(kFormatMajor), minor = swap16(kFormatMinor), hs = swap16(static_cast<uint16_t>(kHeaderSize));
    uint32_t fv = swap32(kSaveVersion), fl = swap32(flags);
    uint32_t pcCrc = swap32(crc32(payload));
    uint64_t tsle = swap64(ts), ps = swap64(payload.size()), fple = swap64(fingerprint);
    std::memcpy(hp + 8, &major, 2);
    std::memcpy(hp + 10, &minor, 2);
    std::memcpy(hp + 12, &hs, 2);
    std::memcpy(hp + 16, &fl, 4);
    std::memcpy(hp + 20, &fv, 4);
    std::memcpy(hp + 24, &tsle, 8);
    std::memcpy(hp + 32, &ps, 8);
    std::memcpy(hp + 40, &pcCrc, 4);
    std::memcpy(hp + 44, &fple, 8);
    std::string footer(kFooter, 8);
    uint32_t fc = swap32(crc32(payload));
    footer.append(reinterpret_cast<const char *>(&fc), 4);
    out = h + payload + footer;
    return Result::Ok;
}

Result restoreSnapshot(const std::string &bytes) {
    Metadata meta;
    StagedSnapshot s;
    if (bytes.size() < kHeaderSize + 17) return Result::Corrupt;
    if (std::memcmp(bytes.data(), kMagic, 8) != 0) return Result::Corrupt;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(bytes.data());
    uint16_t major = swap16(loadAt<uint16_t>(p + 8));
    uint16_t minor = swap16(loadAt<uint16_t>(p + 10));
    uint16_t hs = swap16(loadAt<uint16_t>(p + 12));
    uint32_t fl = swap32(loadAt<uint32_t>(p + 16));
    uint32_t fv = swap32(loadAt<uint32_t>(p + 20));
    uint64_t ts = swap64(loadAt<uint64_t>(p + 24));
    uint64_t ps = swap64(loadAt<uint64_t>(p + 32));
    uint32_t pcrc = swap32(loadAt<uint32_t>(p + 40));
    uint64_t fp = swap64(loadAt<uint64_t>(p + 44));
    if (major != kFormatMajor || fv != kSaveVersion || hs != kHeaderSize) return Result::UnsupportedVersion;
    if (ps > kMaxPayload || kHeaderSize + ps + 12 > bytes.size()) return Result::Corrupt;
    std::string payload = bytes.substr(kHeaderSize, static_cast<size_t>(ps));
    if (crc32(payload) != pcrc) return Result::Corrupt;
    if (std::memcmp(bytes.data() + kHeaderSize + ps, kFooter, 8) != 0) return Result::Corrupt;
    uint32_t fcrc = swap32(loadAt<uint32_t>(bytes.data() + kHeaderSize + ps + 8));
    if (fcrc != crc32(payload)) return Result::Corrupt;
    if (fp != currentProjectFingerprint()) return Result::ProjectMismatch;

    size_t off = 0;
    Reader pr(payload);
    uint32_t sections;
    if (!pr.u32(sections) || sections != 5) return Result::Corrupt;
    struct Section {
        uint32_t id, size, crc;
        std::string body;
    };
    std::vector<Section> list;
    for (uint32_t i = 0; i < sections; i++) {
        uint32_t id, size, crc, res;
        size_t pos = pr.pos;
        if (!pr.u32(id) || !pr.u32(size) || !pr.u32(crc) || !pr.u32(res) || size > kMaxPayload) return Result::Corrupt;
        size_t remaining = payload.size() - pr.pos;
        if (size > remaining) return Result::Corrupt;
        std::string body = payload.substr(pr.pos, size);
        pr.pos += size;
        if (crc32(body) != crc) return Result::Corrupt;
        list.push_back({id, size, crc, body});
    }
    if (!pr.finished()) return Result::Corrupt;

    for (const Section &sec : list) {
        Reader r(sec.body);
        if (sec.id == kSectionMetadata) {
            if (!r.string(s.projectRef) || !r.string(meta.platform) || !r.string(meta.runtimeBuild) || !r.u64(meta.projectContentHash)) return Result::Corrupt;
            if (s.projectRef != projectReferencePath()) return Result::ProjectMismatch;
            if (meta.projectContentHash == 0 || meta.projectContentHash != currentProjectContentHash()) return Result::ProjectMismatch;
        } else if (sec.id == kSectionSprites) {
            uint32_t n;
            if (!r.u32(n) || n > 100000) return Result::Corrupt;
            for (uint32_t i = 0; i < n; i++) {
                SpriteRecord sr;
                if (!readSpriteRecord(r, sr)) return Result::Corrupt;
                s.sprites.push_back(std::move(sr));
            }
        } else if (sec.id == kSectionBytecode) {
            uint32_t n;
            if (!r.u32(n) || n > 100000) return Result::Corrupt;
            for (uint32_t i = 0; i < n; i++) {
                BytecodeThreadRecord tr;
                if (!readBytecodeThread(r, tr)) return Result::Corrupt;
                s.bytecode.push_back(std::move(tr));
            }
        } else if (sec.id == kSectionLegacy) {
            uint32_t n;
            if (!r.u32(n) || n > 100000) return Result::Corrupt;
            for (uint32_t i = 0; i < n; i++) {
                LegacyThreadRecord tr;
                if (!readLegacyThreadStates(r, tr)) return Result::Corrupt;
                s.legacy.push_back(std::move(tr));
            }
        } else if (sec.id == kSectionRuntime) {
            if (!r.string(s.projectRef) || !r.i32(s.projectWidth) || !r.i32(s.projectHeight) || !r.i32(s.cloneCount) || !r.i32(s.maxClones) || !r.i32(s.fps) || !r.f64(s.tempo) || !r.f64(s.counter) || !r.boolV(s.turbo) || !r.boolV(s.fencing) || !r.boolV(s.hq) || !r.boolV(s.accuratePen) || !r.boolV(s.accurateCollision) || !r.boolV(s.misc) || !r.boolV(s.highQuality) || !r.boolV(s.forceRedraw) || !r.string(s.answer) || !r.boolV(s.nextProject) || !r.string(s.nextProjectData) || !r.string(s.newBroadcast) || !r.u64(s.fast0) || !r.u64(s.fast1) || !r.u32(s.fa) || !r.u32(s.fb) || !r.u32(s.fc) || !r.u32(s.fd) || !r.boolV(s.sfc) || !r.boolV(s.virtualActive) || !r.u64(s.virtualNs)) return Result::Corrupt;
        }
    }

    if (s.sprites.empty()) return Result::InvalidRuntime;
    if (!Scratch::stageSprite) return Result::InvalidRuntime;

    BytecodeExecutor::stopAllThreads();
    for (ScriptThread *t : BlockExecutor::threads) {
        for (const auto &kv : t->states)
            if (kv.second && kv.second->myBlockThread) delete kv.second->myBlockThread;
        t->clear();
        Pools::threads.push_back(t);
    }
    BlockExecutor::threads.clear();

    for (Sprite *spr : Scratch::sprites)
        if (spr && spr->isClone) spr->toDelete = true;
    if (Input::draggingSprite && Input::draggingSprite->isClone) Input::draggingSprite = nullptr;
    Scratch::cloneCount = 0;
    Scratch::maxClones = s.maxClones;
    BlockExecutor::removeDeletedSprites();

    for (const SpriteRecord &sr : s.sprites) {
        if (sr.isClone) continue;
        Sprite *dst = spriteAtStableId(sr.id);
        if (!dst && sr.isStage) dst = Scratch::stageSprite;
        if (dst) applySpriteRecord(dst, sr);
    }

    for (const SpriteRecord &sr : s.sprites) {
        if (!sr.isClone) continue;
        Sprite *original = spriteAtStableId(sr.originalId);
        if (!original || original->isStage || original->isClone) continue;
        Sprite *c = Scratch::createClone(original);
        if (!c) return Result::InvalidRuntime;
        applySpriteRecord(c, sr);
        c->isClone = true;
        c->cloneOriginal = original;
        c->spawnOrder = sr.spawnOrder;
    }
    for (const SpriteRecord &sr : s.sprites) {
        Sprite *dst = spriteAtStableId(sr.id);
        if (dst) dst->layer = sr.layer;
    }
    BytecodeExecutor::stopAllThreads();
    for (ScriptThread *t : BlockExecutor::threads) {
        for (const auto &kv : t->states)
            if (kv.second && kv.second->myBlockThread) delete kv.second->myBlockThread;
        t->clear();
        Pools::threads.push_back(t);
    }
    BlockExecutor::threads.clear();

    Scratch::projectWidth = s.projectWidth;
    Scratch::projectHeight = s.projectHeight;
    Scratch::cloneCount = s.cloneCount;
    Scratch::maxClones = s.maxClones;
    Scratch::FPS = s.fps;
    Scratch::tempo = s.tempo;
    Scratch::counter = s.counter;
    Scratch::turbo = s.turbo;
    Scratch::fencing = s.fencing;
    Scratch::hqpen = s.hq;
    Scratch::accuratePen = s.accuratePen;
    Scratch::accurateCollision = s.accurateCollision;
    Scratch::miscellaneousLimits = s.misc;
    Scratch::highQualitySvgs = s.highQuality;
    Scratch::forceRedraw = s.forceRedraw;
    Scratch::answer = s.answer;
    Scratch::nextProject = s.nextProject;
    Scratch::dataNextProject = Value(s.nextProjectData);
    Scratch::newBroadcast = s.newBroadcast;
    fastRandomRestoreState(s.fast0, s.fast1, s.fa, s.fb, s.fc, s.fd, s.sfc);
    if (s.virtualActive) Timer::setVirtualClock(static_cast<int64_t>(s.virtualNs));
    else Timer::setVirtualClock(-1);

    for (const LegacyThreadRecord &lr : s.legacy) {
        ScriptThread *t = restoreLegacyThread(lr);
        if (!t->sprite) {
            delete t;
            continue;
        }
        restoreLegacyStates(t, lr.states);
        BlockExecutor::threads.push_back(t);
    }

    for (const BytecodeThreadRecord &br : s.bytecode) {
        Sprite *sp = spriteAtStableId(br.spriteId);
        if (!sp) {
            continue;
        }
        BytecodeThread *t = new BytecodeThread();
        t->id = br.id;
        t->sprite = sp;
        t->chunk = sp->bytecodeChunk();
        t->link = sp->bytecodeLink.get();
        if (!t->chunk || !t->link || br.pc >= t->chunk->instructions.size()) {
            delete t;
            continue;
        }
        t->pc = br.pc;
        t->hatInstruction = br.hatInstruction;
        t->hatBlock = blockAt(br.hatOrd);
        t->finished = br.finished;
        t->withoutScreenRefresh = br.warp;
        t->jitSuppressOnce = br.jitSuppress;
        t->numberStack = br.numbers;
        t->stringStack = br.strings;
        t->boolStack = br.bools;
        t->colorStack = br.colors;
        t->valueStack = br.values;
        for (const BytecodeCallRecord &fr : br.frames) {
            BytecodeCallFrame f;
            f.procedureIndex = fr.procedure;
            f.returnInstruction = fr.ret;
            f.stackBase = fr.stackBase;
            f.argCount = fr.argCount;
            f.wantsValue = fr.wants;
            f.previousWarp = fr.previous;
            t->callStack.push_back(f);
        }
        t->pendingRecursiveCallPc = br.pending;
        t->waitStartMs = BlockExecutor::frameClockMs - br.waitElapsed;
        t->sleepTimer = br.sleep;
        t->isSleeping = br.sleeping;
        t->isWaitingForBroadcast = br.waitingBroadcast;
        t->isWaitingForSound = br.waitingSound;
        t->waitHandle = br.waitHandles;
        t->soundName = br.soundName;
        t->killed = br.killed;
        t->escapedToLegacy = br.escaped;
        t->legacyThreadId = br.legacyId;
        if (t->isWaitingForSound && !t->soundName.empty()) t->soundStart = Scratch::startSoundUntilDone(sp, t->soundName, t->soundName);
        if (br.hasBlocking) {
            t->blockingBlock = std::make_shared<Block>();
            t->blockingBlock->opcode = br.blockingOpcode;
            t->blockingBlock->inputs.reserve(br.blockingInputs.size());
            for (const auto &kv : br.blockingInputs) {
                t->blockingBlock->inputs.push_back({kv.first, ParsedInput(kv.second)});
                t->blockingBlock->inputMap[kv.first] = &t->blockingBlock->inputs.back().second;
            }
        }
        if (br.hasBridge) {
            t->bridgeThread = restoreLegacyThread(br.bridge);
            if (t->bridgeThread) restoreLegacyStates(t->bridgeThread, br.bridge.states);
        }
#ifdef SE_JIT
        if (t->chunk) {
            t->chunk->jit.reset();
            t->chunk->jitRegions.clear();
            t->chunk->jitTried = false;
            t->chunk->jitEntryAt.clear();
        }
#endif
        BytecodeExecutor::threads.push_back(t);
    }
    BytecodeExecutor::rebuildThreadIndex();

    Scratch::sortSprites();

    for (Sprite *spr : Scratch::sprites) {
        if (!spr) continue;
        if (spr->currentCostume >= 0 && spr->currentCostume < static_cast<int>(spr->costumes.size()))
            Scratch::loadCurrentCostumeImage(spr);
        spr->renderInfo.forceUpdate = true;
    }

    Scratch::forceRedraw = true;
    return Result::Ok;
}

Result save(const std::string &path) {
    std::string b;
    if (createSnapshot(b) != Result::Ok) return Result::MissingProject;
    std::string parent = FileSystem::parentPath(path);
    if (!parent.empty()) {
        auto created = FileSystem::createDirectory(parent);
        if (!created) { /* platform directory may already exist */
        }
    }
    std::string tmp = path + ".tmp";
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return Result::IoError;
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    f.close();
    if (!f) return Result::IoError;
    if (FileSystem::fileExists(path)) FileSystem::removeFile(path);
    FileSystem::renameFile(tmp, path);
    if (!FileSystem::fileExists(path)) {
        FileSystem::removeFile(tmp);
        return Result::IoError;
    }
    const std::string png = path.size() >= 6 && path.compare(path.size() - 6, 6, ".sesav") == 0 ? path.substr(0, path.size() - 6) + ".png" : path + ".png";
    (void)IconSnapshot::save(png);
    return Result::Ok;
}
Result load(const std::string &path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return Result::IoError;
    std::streamsize n = f.tellg();
    if (n < 0) return Result::IoError;
    f.seekg(0, std::ios::beg);
    std::string b(static_cast<size_t>(n), '\0');
    if (n && !f.read(&b[0], n)) return Result::IoError;
    return restoreSnapshot(b);
}
Result inspect(const std::string &bytes, Metadata &metadata) {
    if (bytes.size() < kHeaderSize + 12 || std::memcmp(bytes.data(), kMagic, 8) != 0) return Result::Corrupt;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(bytes.data());
    metadata.formatMajor = swap16(loadAt<uint16_t>(p + 8));
    metadata.formatMinor = swap16(loadAt<uint16_t>(p + 10));
    const uint16_t header = swap16(loadAt<uint16_t>(p + 12));
    metadata.saveVersion = static_cast<uint16_t>(swap32(loadAt<uint32_t>(p + 20)));
    metadata.flags = swap32(loadAt<uint32_t>(p + 16));
    metadata.timestamp = swap64(loadAt<uint64_t>(p + 24));
    metadata.projectFingerprint = swap64(loadAt<uint64_t>(p + 44));
    if (metadata.formatMajor != kFormatMajor || metadata.saveVersion != kSaveVersion) return Result::UnsupportedVersion;
    if (header != kHeaderSize) return Result::Corrupt;
    const uint64_t payloadSize = swap64(loadAt<uint64_t>(p + 32));
    if (payloadSize > kMaxPayload || kHeaderSize + payloadSize + 12 > bytes.size()) return Result::Corrupt;
    const std::string payload = bytes.substr(kHeaderSize, static_cast<size_t>(payloadSize));
    if (crc32(payload) != swap32(loadAt<uint32_t>(p + 40)) || std::memcmp(bytes.data() + kHeaderSize + payloadSize, kFooter, 8) != 0) return Result::Corrupt;
    if (swap32(loadAt<uint32_t>(bytes.data() + kHeaderSize + payloadSize + 8)) != crc32(payload)) return Result::Corrupt;
    Reader r(payload);
    uint32_t sections;
    if (!r.u32(sections) || sections > 16) return Result::Corrupt;
    bool foundMetadata = false;
    for (uint32_t i = 0; i < sections; i++) {
        uint32_t id, size, crc, reserved;
        if (!r.u32(id) || !r.u32(size) || !r.u32(crc) || !r.u32(reserved) || size > kMaxPayload || size > payload.size() - r.pos) return Result::Corrupt;
        if (id == kSectionMetadata) {
            if (foundMetadata) return Result::Corrupt;
            foundMetadata = true;
            const std::string body = payload.substr(r.pos, size);
            if (crc32(body) != crc) return Result::Corrupt;
            Reader mr(body);
            if (!mr.string(metadata.projectReference) || !mr.string(metadata.platform) || !mr.string(metadata.runtimeBuild)) return Result::Corrupt;
            if (!mr.u64(metadata.projectContentHash)) return Result::Corrupt;
            metadata.contentHashKnown = metadata.projectContentHash != 0;
        } else {
            const std::string body = payload.substr(r.pos, size);
            if (crc32(body) != crc) return Result::Corrupt;
        }
        r.pos += size;
    }
    if (!foundMetadata || !r.finished()) return Result::Corrupt;
    metadata.contentMatches = metadata.contentHashKnown && metadata.projectReference == projectReferencePath() && metadata.projectContentHash == currentProjectContentHash();
    metadata.projectMissing = !FileSystem::fileExists(metadata.projectReference) && !FileSystem::isDirectory(metadata.projectReference) && !(metadata.projectReference == projectReferencePath() && FileSystem::isDirectory(Unzip::filePath));
    return Result::Ok;
}
std::string projectSaveDirectory() {
    std::string root = OS::getScratchFolderLocation();
    if (!root.empty() && root.back() != '/' && root.back() != '\\') root += '/';
    std::string dir = root + "cache/savestates";
    (void)FileSystem::createDirectory(root + "cache");
    (void)FileSystem::createDirectory(dir);
    char suffix[24];
    std::snprintf(suffix, sizeof(suffix), "/project_%016llx", static_cast<unsigned long long>(projectFingerprint()));
    dir += suffix;
    (void)FileSystem::createDirectory(dir);
    return dir;
}

std::string slotPath(uint32_t slot) {
    char name[32];
    std::snprintf(name, sizeof(name), "/slot_%02u.sesav", static_cast<unsigned>(slot));
    return projectSaveDirectory() + name;
}

std::string thumbnailPath(uint32_t slot) {
    char name[32];
    std::snprintf(name, sizeof(name), "/slot_%02u.png", static_cast<unsigned>(slot));
    return projectSaveDirectory() + name;
}

uint32_t nextAvailableSlot() {
    for (uint32_t i = 1; i <= 16; i++)
        if (!FileSystem::fileExists(slotPath(i))) return i;
    return 0;
}

bool deleteSlot(uint32_t slot) {
    const std::string path = slotPath(slot);
    const std::string thumb = thumbnailPath(slot);
    std::string namePath = path + ".name";
    if (FileSystem::fileExists(path)) FileSystem::removeFile(path);
    if (FileSystem::fileExists(thumb)) FileSystem::removeFile(thumb);
    if (FileSystem::fileExists(namePath)) FileSystem::removeFile(namePath);
    return !FileSystem::fileExists(path) && !FileSystem::fileExists(thumb) && !FileSystem::fileExists(namePath);
}

static uint64_t contentHashAtReference(const std::string &reference) {
    if (FileSystem::fileExists(reference)) return hashFileContents(reference);
    if (FileSystem::isDirectory(reference)) {
        const std::string jsonPath = reference + "/project.json";
        if (FileSystem::fileExists(jsonPath)) return hashFileContents(jsonPath);
    }
    const std::string unpacked = Unzip::unpackedFolderFor(reference) + "/project.json";
    if (FileSystem::fileExists(unpacked)) return hashFileContents(unpacked);
    return 0;
}

static bool readSaveFile(const std::string &path, std::string &bytes) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamsize n = f.tellg();
    if (n < 0 || static_cast<uint64_t>(n) > kMaxPayload + kHeaderSize + 12) return false;
    f.seekg(0, std::ios::beg);
    bytes.resize(static_cast<size_t>(n));
    return !n || static_cast<bool>(f.read(&bytes[0], n));
}

std::vector<Metadata> listAllSlots() {
    std::vector<Metadata> out;
    std::unordered_set<std::string> seen;
    const auto addSave = [&](const std::string &path) {
        if (!seen.insert(path).second) return;
        std::string bytes;
        if (!readSaveFile(path, bytes)) return;
        Metadata m;
        if (inspect(bytes, m) != Result::Ok) return;
        m.savePath = path;
        m.thumbnailPath = path.substr(0, path.size() - 6) + ".png";
        const std::string namePath = path + ".name";
        std::ifstream nf(namePath, std::ios::binary | std::ios::ate);
        if (nf) {
            const std::streamsize n = nf.tellg();
            if (n > 0 && n <= 96) {
                nf.seekg(0);
                m.displayName.resize(static_cast<size_t>(n));
                if (!nf.read(&m.displayName[0], n)) m.displayName.clear();
            }
        }
        m.projectMissing = !FileSystem::fileExists(m.projectReference) && !FileSystem::isDirectory(m.projectReference);
        const uint64_t actualHash = contentHashAtReference(m.projectReference);
        m.contentMatches = m.contentHashKnown && actualHash != 0 && m.projectContentHash == actualHash;
        const std::string filename = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
        unsigned slot = 0;
        if (std::sscanf(filename.c_str(), "slot_%u.sesav", &slot) == 1) m.slot = slot;
        out.push_back(std::move(m));
    };
    const auto scanRoot = [&](const std::string &root) {
        const auto entries = FileSystem::listDirectory(root);
        if (!entries.has_value()) return;
        for (const std::string &entry : entries.value()) {
            const std::string path = root + "/" + entry;
            if (FileSystem::isDirectory(path)) {
                const auto files = FileSystem::listDirectory(path);
                if (!files.has_value()) continue;
                for (const std::string &file : files.value())
                    if (file.size() >= 6 && file.compare(file.size() - 6, 6, ".sesav") == 0) addSave(path + "/" + file);
            } else if (entry.size() >= 6 && entry.compare(entry.size() - 6, 6, ".sesav") == 0) addSave(path);
        }
    };
    std::string root = OS::getScratchFolderLocation();
    if (!root.empty() && root.back() != '/' && root.back() != '\\') root += '/';
    scanRoot(root + "cache/savestates");
    std::sort(out.begin(), out.end(), [](const Metadata &a, const Metadata &b) { return a.projectReference == b.projectReference ? a.timestamp > b.timestamp : a.projectReference < b.projectReference; });
    return out;
}

bool deleteSaveFile(const std::string &path) {
    std::string root = OS::getScratchFolderLocation();
    if (!root.empty() && root.back() != '/' && root.back() != '\\') root += '/';
    const std::string cacheRoot = root + "cache/savestates/";
    if (path.compare(0, cacheRoot.size(), cacheRoot) != 0) return false;
    if (!FileSystem::fileExists(path)) return false;
    const std::string thumb = path.substr(0, path.size() - 6) + ".png";
    for (const std::string &extra : {thumb, path + ".name", path + ".tmp"})
        if (FileSystem::fileExists(extra)) FileSystem::removeFile(extra);
    FileSystem::removeFile(path);
    return !FileSystem::fileExists(path);
}

bool saveFileIsLoadable(const std::string &path) {
    std::string bytes;
    if (!readSaveFile(path, bytes)) return false;
    Metadata m;
    return inspect(bytes, m) == Result::Ok && m.saveVersion == kSaveVersion && m.contentMatches;
}

bool renameSlot(uint32_t slot, const std::string &name) {
    if (slot == 0 || slot > 16 || name.empty() || name.size() > 96) return false;
    const std::string savePath = slotPath(slot);
    if (!FileSystem::fileExists(savePath)) return false;
    const std::string namePath = savePath + ".name";
    const std::string tempPath = namePath + ".tmp";
    {
        std::ofstream f(tempPath, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(name.data(), static_cast<std::streamsize>(name.size()));
        f.close();
        if (!f) {
            FileSystem::removeFile(tempPath);
            return false;
        }
    }
    if (FileSystem::fileExists(namePath)) FileSystem::removeFile(namePath);
    FileSystem::renameFile(tempPath, namePath);
    if (!FileSystem::fileExists(namePath)) {
        FileSystem::removeFile(tempPath);
        return false;
    }
    return true;
}

std::vector<Metadata> listSlots() {
    std::vector<Metadata> out;
    for (uint32_t i = 1; i <= 16; i++) {
        const std::string path = slotPath(i);
        if (!FileSystem::fileExists(path)) continue;
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) continue;
        std::streamsize n = f.tellg();
        if (n < 0) continue;
        f.seekg(0, std::ios::beg);
        std::string bytes(static_cast<size_t>(n), '\0');
        if (n && !f.read(&bytes[0], n)) continue;
        Metadata m;
        if (inspect(bytes, m) == Result::Ok) {
            m.slot = i;
            m.thumbnailPath = path == slotPath(i) ? thumbnailPath(i) : path.substr(0, path.size() - 6) + ".png";
            m.savePath = path;
            m.displayName.clear();
            const std::string namePath = path + ".name";
            std::ifstream nameFile(namePath, std::ios::binary | std::ios::ate);
            if (nameFile) {
                const std::streamsize nameSize = nameFile.tellg();
                if (nameSize > 0 && nameSize <= 96) {
                    nameFile.seekg(0, std::ios::beg);
                    m.displayName.resize(static_cast<size_t>(nameSize));
                    if (!nameFile.read(&m.displayName[0], nameSize)) m.displayName.clear();
                }
            }
            if (m.projectReference != projectReferencePath()) continue;
            out.push_back(std::move(m));
        }
    }
    return out;
}

Result saveSnapshot(std::string &out) { return createSnapshot(out); }
Result loadSnapshot(const std::string &bytes) { return restoreSnapshot(bytes); }

} // namespace RuntimeSaveState
