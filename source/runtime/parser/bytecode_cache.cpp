#include "bytecode_cache.hpp"
#include <blockExecutor.hpp>
#include <cstring>
#include <filesystem.hpp>
#include <fstream>
#include <functional>
#include <image.hpp>
#include <input.hpp>
#include <log.hpp>
#include <os.hpp>
#include <parser.hpp>
#include <renderer.hpp>
#include <runtime.hpp>
#include <sstream>
#include <translation.hpp>
#include <types.hpp>
#include <unordered_map>
#include <unordered_set>
#include <unzip.hpp>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif

namespace {

constexpr char cacheMagic[4] = {'S', 'E', 'B', 'C'};

#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
constexpr bool hostIsBigEndian = true;
#else
constexpr bool hostIsBigEndian = false;
#endif

uint16_t byteSwap16(uint16_t v) { return static_cast<uint16_t>((v >> 8) | (v << 8)); }
uint32_t byteSwap32(uint32_t v) {
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
}
uint64_t byteSwap64(uint64_t v) {
    return ((v & 0x00000000000000FFull) << 56) | ((v & 0x000000000000FF00ull) << 40) |
           ((v & 0x0000000000FF0000ull) << 24) | ((v & 0x00000000FF000000ull) << 8) |
           ((v & 0x000000FF00000000ull) >> 8) | ((v & 0x0000FF0000000000ull) >> 24) |
           ((v & 0x00FF000000000000ull) >> 40) | ((v & 0xFF00000000000000ull) >> 56);
}

uint16_t swapToLE16(uint16_t v) { return hostIsBigEndian ? byteSwap16(v) : v; }
uint32_t swapToLE32(uint32_t v) { return hostIsBigEndian ? byteSwap32(v) : v; }
uint64_t swapToLE64(uint64_t v) { return hostIsBigEndian ? byteSwap64(v) : v; }

void writeU8(std::ostream &out, uint8_t v) { out.write(reinterpret_cast<const char *>(&v), sizeof(v)); }
void writeU16(std::ostream &out, uint16_t v) {
    uint16_t le = swapToLE16(v);
    out.write(reinterpret_cast<const char *>(&le), sizeof(le));
}
void writeU32(std::ostream &out, uint32_t v) {
    uint32_t le = swapToLE32(v);
    out.write(reinterpret_cast<const char *>(&le), sizeof(le));
}
void writeDouble(std::ostream &out, double v) {
    uint64_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    bits = swapToLE64(bits);
    out.write(reinterpret_cast<const char *>(&bits), sizeof(bits));
}
void writeFloat(std::ostream &out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    bits = swapToLE32(bits);
    out.write(reinterpret_cast<const char *>(&bits), sizeof(bits));
}
void writeBool(std::ostream &out, bool v) { writeU8(out, v ? 1 : 0); }
void writeString(std::ostream &out, const std::string &s) {
    writeU32(out, static_cast<uint32_t>(s.size()));
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
}
void writeColor(std::ostream &out, const Color &c) {
    writeFloat(out, c.hue);
    writeFloat(out, c.saturation);
    writeFloat(out, c.brightness);
    writeFloat(out, c.transparency);
}
constexpr uint8_t kStringTypedNumberTag = 0x80;

void writeValue(std::ostream &out, const Value &v) {
    if (v.isDouble() && v.isStringTyped()) {
        writeU8(out, kStringTypedNumberTag);
        writeDouble(out, v.numberRaw());
        return;
    }
    writeU8(out, static_cast<uint8_t>(v.getTag()));
    switch (v.getTag()) {
    case Value::Tag::UNDEFINED:
        break;
    case Value::Tag::BOOLEAN:
        writeBool(out, v.get<bool>());
        break;
    case Value::Tag::NUMBER:
        writeDouble(out, v.numberRaw());
        break;
    case Value::Tag::STRING_ID:
        writeString(out, v.get<std::string>());
        break;
    case Value::Tag::COLOR:
        writeColor(out, v.asColor());
        break;
    }
}
void writeIndexVec(std::ostream &out, const std::vector<BytecodeIndex> &v) {
    writeU32(out, static_cast<uint32_t>(v.size()));
    for (BytecodeIndex i : v)
        writeU32(out, i);
}

bool readU8(std::istream &in, uint8_t &v) { return static_cast<bool>(in.read(reinterpret_cast<char *>(&v), sizeof(v))); }
bool readU16(std::istream &in, uint16_t &v) {
    uint16_t raw;
    if (!in.read(reinterpret_cast<char *>(&raw), sizeof(raw))) return false;
    v = swapToLE16(raw);
    return true;
}
bool readU32(std::istream &in, uint32_t &v) {
    uint32_t raw;
    if (!in.read(reinterpret_cast<char *>(&raw), sizeof(raw))) return false;
    v = swapToLE32(raw);
    return true;
}
bool readDouble(std::istream &in, double &v) {
    uint64_t bits;
    if (!in.read(reinterpret_cast<char *>(&bits), sizeof(bits))) return false;
    bits = swapToLE64(bits);
    std::memcpy(&v, &bits, sizeof(v));
    return true;
}
bool readFloat(std::istream &in, float &v) {
    uint32_t bits;
    if (!in.read(reinterpret_cast<char *>(&bits), sizeof(bits))) return false;
    bits = swapToLE32(bits);
    std::memcpy(&v, &bits, sizeof(v));
    return true;
}
bool readBool(std::istream &in, bool &v) {
    uint8_t raw;
    if (!readU8(in, raw)) return false;
    v = raw != 0;
    return true;
}
bool readString(std::istream &in, std::string &s) {
    uint32_t len;
    if (!readU32(in, len)) return false;
    if (len > (1u << 28)) return false;
    s.resize(len);
    if (len == 0) return true;
    return static_cast<bool>(in.read(s.data(), static_cast<std::streamsize>(len)));
}
bool readColor(std::istream &in, Color &c) {
    return readFloat(in, c.hue) && readFloat(in, c.saturation) && readFloat(in, c.brightness) && readFloat(in, c.transparency);
}
bool readValue(std::istream &in, Value &out) {
    uint8_t tagRaw;
    if (!readU8(in, tagRaw)) return false;
    if (tagRaw == kStringTypedNumberTag) {
        double d;
        if (!readDouble(in, d)) return false;
        out = Value::stringTypedNumber(d);
        return true;
    }
    switch (static_cast<Value::Tag>(tagRaw)) {
    case Value::Tag::UNDEFINED:
        out = Value(Undefined{});
        return true;
    case Value::Tag::BOOLEAN: {
        bool b;
        if (!readBool(in, b)) return false;
        out = Value(b);
        return true;
    }
    case Value::Tag::NUMBER: {
        double d;
        if (!readDouble(in, d)) return false;
        out = Value(d);
        return true;
    }
    case Value::Tag::STRING_ID: {
        std::string s;
        if (!readString(in, s)) return false;
        out = Value(s);
        return true;
    }
    case Value::Tag::COLOR: {
        Color c;
        if (!readColor(in, c)) return false;
        out = Value(c);
        return true;
    }
    }
    return false;
}
bool readIndexVec(std::istream &in, std::vector<BytecodeIndex> &v) {
    uint32_t count;
    if (!readU32(in, count)) return false;
    v.clear();
    v.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        BytecodeIndex idx;
        if (!readU32(in, idx)) return false;
        v.push_back(idx);
    }
    return true;
}

void writeI32(std::ostream &out, int32_t v) { writeU32(out, static_cast<uint32_t>(v)); }
void writeStringVec(std::ostream &out, const std::vector<std::string> &v) {
    writeU32(out, static_cast<uint32_t>(v.size()));
    for (const std::string &s : v)
        writeString(out, s);
}
template <class Values>
void writeValueVec(std::ostream &out, const Values &v) {
    writeU32(out, static_cast<uint32_t>(v.size()));
    for (const Value &x : v)
        writeValue(out, x);
}

void writeChunk(std::ostream &out, const BytecodeChunk &chunk) {
    writeU32(out, static_cast<uint32_t>(chunk.instructions.size()));
    for (const BytecodeInstruction &instr : chunk.instructions) {
        writeU8(out, static_cast<uint8_t>(instr.op));
        writeU32(out, instr.a);
        writeU32(out, instr.b);
    }

    writeU32(out, static_cast<uint32_t>(chunk.numberConstants.size()));
    for (double d : chunk.numberConstants)
        writeDouble(out, d);

    writeU32(out, static_cast<uint32_t>(chunk.stringConstants.size()));
    for (const std::string &s : chunk.stringConstants)
        writeString(out, s);

    writeU32(out, static_cast<uint32_t>(chunk.boolConstants.size()));
    for (bool b : chunk.boolConstants)
        writeBool(out, b);

    writeU32(out, static_cast<uint32_t>(chunk.colorConstants.size()));
    for (const Color &c : chunk.colorConstants)
        writeColor(out, c);

    writeU32(out, static_cast<uint32_t>(chunk.constants.size()));
    for (const Value &v : chunk.constants)
        writeValue(out, v);

    writeU32(out, static_cast<uint32_t>(chunk.strings.size()));
    for (const std::string &s : chunk.strings)
        writeString(out, s);

    writeIndexVec(out, chunk.opcodeSlots);
    writeIndexVec(out, chunk.variableSlots);
    writeIndexVec(out, chunk.listSlots);

    writeU32(out, static_cast<uint32_t>(chunk.paramKinds.size()));
    for (BytecodeStackKind k : chunk.paramKinds)
        writeU8(out, static_cast<uint8_t>(k));
    writeIndexVec(out, chunk.paramNames);
    writeIndexVec(out, chunk.paramKindsStart);
    writeIndexVec(out, chunk.paramKindsCount);

    writeU32(out, static_cast<uint32_t>(chunk.procedures.size()));
    for (const BytecodeProcedure &p : chunk.procedures) {
        writeU32(out, p.procCodeIndex);
        writeU32(out, p.entryInstruction);
        writeU32(out, p.argCount);
        writeBool(out, p.runWithoutScreenRefresh);
        writeU32(out, p.argumentNamesStart);
        writeU32(out, p.argumentNamesCount);
    }

    writeU32(out, static_cast<uint32_t>(chunk.scripts.size()));
    for (const BytecodeScript &s : chunk.scripts) {
        writeU32(out, s.opcodeIndex);
        writeU32(out, s.entryInstruction);
        writeU32(out, s.blockOrdinal);
    }

    writeIndexVec(out, chunk.escapeBlockOrdinals);
    writeIndexVec(out, chunk.callSitePcs);
    writeIndexVec(out, chunk.callSiteDepths);
    writeIndexVec(out, chunk.escapeWriteStart);
    writeIndexVec(out, chunk.escapeWriteCount);
    writeIndexVec(out, chunk.escapeWrittenVariables);
}

bool readI32(std::istream &in, int32_t &v) {
    uint32_t raw;
    if (!readU32(in, raw)) return false;
    v = static_cast<int32_t>(raw);
    return true;
}
bool readStringVec(std::istream &in, std::vector<std::string> &v) {
    uint32_t count;
    if (!readU32(in, count) || count > (1u << 24)) return false;
    v.clear();
    v.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        std::string s;
        if (!readString(in, s)) return false;
        v.push_back(std::move(s));
    }
    return true;
}
template <class Values>
bool readValueVec(std::istream &in, Values &v) {
    uint32_t count;
    if (!readU32(in, count) || count > (1u << 26)) return false;
    v.clear();
    v.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        Value x;
        if (!readValue(in, x)) return false;
        v.push_back(std::move(x));
    }
    return true;
}

bool readChunk(std::istream &in, BytecodeChunk &chunk) {
    uint32_t count;

    if (!readU32(in, count)) return false;
    chunk.instructions.clear();
    chunk.instructions.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        uint8_t opRaw;
        uint32_t a, b;
        if (!readU8(in, opRaw) || !readU32(in, a) || !readU32(in, b)) return false;
        chunk.instructions.push_back(BytecodeInstruction{static_cast<BytecodeOp>(opRaw), a, b});
    }

    if (!readU32(in, count)) return false;
    chunk.numberConstants.clear();
    chunk.numberConstants.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        double d;
        if (!readDouble(in, d)) return false;
        chunk.numberConstants.push_back(d);
    }

    if (!readU32(in, count)) return false;
    chunk.stringConstants.clear();
    chunk.stringConstants.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        std::string s;
        if (!readString(in, s)) return false;
        chunk.stringConstants.push_back(std::move(s));
    }

    if (!readU32(in, count)) return false;
    chunk.boolConstants.clear();
    chunk.boolConstants.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        bool b;
        if (!readBool(in, b)) return false;
        chunk.boolConstants.push_back(b);
    }

    if (!readU32(in, count)) return false;
    chunk.colorConstants.clear();
    chunk.colorConstants.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        Color c;
        if (!readColor(in, c)) return false;
        chunk.colorConstants.push_back(c);
    }

    if (!readU32(in, count)) return false;
    chunk.constants.clear();
    chunk.constants.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        Value v;
        if (!readValue(in, v)) return false;
        chunk.constants.push_back(std::move(v));
    }

    if (!readU32(in, count)) return false;
    chunk.strings.clear();
    chunk.strings.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        std::string s;
        if (!readString(in, s)) return false;
        chunk.strings.push_back(std::move(s));
    }

    if (!readIndexVec(in, chunk.opcodeSlots)) return false;
    if (!readIndexVec(in, chunk.variableSlots)) return false;
    if (!readIndexVec(in, chunk.listSlots)) return false;

    if (!readU32(in, count)) return false;
    chunk.paramKinds.clear();
    chunk.paramKinds.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        uint8_t k;
        if (!readU8(in, k)) return false;
        chunk.paramKinds.push_back(static_cast<BytecodeStackKind>(k));
    }
    if (!readIndexVec(in, chunk.paramNames)) return false;
    if (!readIndexVec(in, chunk.paramKindsStart)) return false;
    if (!readIndexVec(in, chunk.paramKindsCount)) return false;

    if (!readU32(in, count)) return false;
    chunk.procedures.clear();
    chunk.procedures.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        BytecodeProcedure p;
        bool runWithoutScreenRefresh;
        if (!readU32(in, p.procCodeIndex) || !readU32(in, p.entryInstruction) || !readU32(in, p.argCount) ||
            !readBool(in, runWithoutScreenRefresh) || !readU32(in, p.argumentNamesStart) || !readU32(in, p.argumentNamesCount))
            return false;
        p.runWithoutScreenRefresh = runWithoutScreenRefresh;
        chunk.procedures.push_back(p);
    }

    if (!readU32(in, count)) return false;
    chunk.scripts.clear();
    chunk.scripts.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        BytecodeScript s;
        if (!readU32(in, s.opcodeIndex) || !readU32(in, s.entryInstruction) || !readU32(in, s.blockOrdinal)) return false;
        chunk.scripts.push_back(s);
    }

    if (!readIndexVec(in, chunk.escapeBlockOrdinals)) return false;
    if (!readIndexVec(in, chunk.callSitePcs) || !readIndexVec(in, chunk.callSiteDepths) || chunk.callSitePcs.size() != chunk.callSiteDepths.size()) return false;
    if (!readIndexVec(in, chunk.escapeWriteStart) || !readIndexVec(in, chunk.escapeWriteCount) || !readIndexVec(in, chunk.escapeWrittenVariables)) return false;
    if (chunk.escapeWriteStart.size() != chunk.escapeBlockOrdinals.size() || chunk.escapeWriteCount.size() != chunk.escapeBlockOrdinals.size()) return false;

    return true;
}

struct CachedSpriteEntry {
    std::string name;
    uint32_t blockOrdinalBase = 0;
    uint32_t blockCount = 0;
    BytecodeChunk chunk;
    std::string snapshot;
    bool consumed = false;
};

struct ProjectMeta {
    bool complete = false;
    std::string extensionsJson;
    std::vector<std::pair<std::string, std::string>> fonts;
    std::vector<Monitor> monitors;
};

void writeMonitor(std::ostream &out, const Monitor &m) {
    writeString(out, m.id);
    writeString(out, m.mode);
    writeString(out, m.opcode);
    writeU32(out, static_cast<uint32_t>(m.parameters.size()));
    for (const auto &[k, v] : m.parameters) {
        writeString(out, k);
        writeString(out, v);
    }
    writeString(out, m.spriteName);
    writeValue(out, m.value);
    writeI32(out, m.x);
    writeI32(out, m.y);
    writeI32(out, m.width);
    writeI32(out, m.height);
    writeBool(out, m.visible);
    writeDouble(out, m.sliderMin);
    writeDouble(out, m.sliderMax);
    writeBool(out, m.isDiscrete);
}

bool readMonitor(std::istream &in, Monitor &m) {
    uint32_t count;
    if (!readString(in, m.id) || !readString(in, m.mode) || !readString(in, m.opcode) || !readU32(in, count)) return false;
    for (uint32_t i = 0; i < count; i++) {
        std::string k, v;
        if (!readString(in, k) || !readString(in, v)) return false;
        m.parameters[k] = std::move(v);
    }
    int32_t x, y, w, h;
    if (!readString(in, m.spriteName) || !readValue(in, m.value) || !readI32(in, x) || !readI32(in, y) || !readI32(in, w) || !readI32(in, h)) return false;
    m.x = x;
    m.y = y;
    m.width = w;
    m.height = h;
    return readBool(in, m.visible) && readDouble(in, m.sliderMin) && readDouble(in, m.sliderMax) && readBool(in, m.isDiscrete);
}

enum class LoadStatus {
    Ok,
    Missing,
    TooNew,
    TooOld,
};

LoadStatus loadCacheStream(std::istream &in, std::vector<CachedSpriteEntry> &outEntries, ProjectMeta &outMeta, bool wantSnapshots) {
    char magic[4];
    if (!in.read(magic, 4) || std::memcmp(magic, cacheMagic, 4) != 0) return LoadStatus::Missing;

    uint16_t version;
    if (!readU16(in, version)) return LoadStatus::Missing;
    if (version > bytecodeCacheVersion) return LoadStatus::TooNew;
    if (version < bytecodeCacheVersion) return LoadStatus::TooOld;

    uint16_t spriteCount;
    if (!readU16(in, spriteCount)) return LoadStatus::Missing;

    ProjectMeta meta;
    if (!readBool(in, meta.complete) || !readString(in, meta.extensionsJson)) return LoadStatus::Missing;
    uint32_t metaCount;
    if (!readU32(in, metaCount) || metaCount > 4096) return LoadStatus::Missing;
    for (uint32_t i = 0; i < metaCount; i++) {
        std::string family, md5;
        if (!readString(in, family) || !readString(in, md5)) return LoadStatus::Missing;
        meta.fonts.emplace_back(std::move(family), std::move(md5));
    }
    if (!readU32(in, metaCount) || metaCount > (1u << 20)) return LoadStatus::Missing;
    for (uint32_t i = 0; i < metaCount; i++) {
        Monitor m;
        if (!readMonitor(in, m)) return LoadStatus::Missing;
        meta.monitors.push_back(std::move(m));
    }

    std::vector<CachedSpriteEntry> entries;
    entries.reserve(spriteCount);
    for (uint16_t i = 0; i < spriteCount; i++) {
        CachedSpriteEntry entry;
        if (!readString(in, entry.name)) return LoadStatus::Missing;
        if (!readU32(in, entry.blockOrdinalBase)) return LoadStatus::Missing;
        if (!readU32(in, entry.blockCount)) return LoadStatus::Missing;
        if (!readChunk(in, entry.chunk)) return LoadStatus::Missing;
        uint32_t snapshotSize;
        if (!readU32(in, snapshotSize)) return LoadStatus::Missing;
        if (wantSnapshots) {
            entry.snapshot.resize(snapshotSize);
            if (snapshotSize > 0 && !in.read(entry.snapshot.data(), static_cast<std::streamsize>(snapshotSize))) return LoadStatus::Missing;
        } else if (snapshotSize > 0) {
            in.seekg(static_cast<std::streamoff>(snapshotSize), std::ios::cur);
            if (!in) return LoadStatus::Missing;
        }
        entries.push_back(std::move(entry));
    }

    outEntries = std::move(entries);
    outMeta = std::move(meta);
    return LoadStatus::Ok;
}

LoadStatus loadCacheFile(const std::string &path, std::vector<CachedSpriteEntry> &outEntries, ProjectMeta &outMeta) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return LoadStatus::Missing;
    return loadCacheStream(in, outEntries, outMeta, false);
}

#ifdef USE_BUNDLE
LoadStatus loadCacheFromBundle(const std::string &bundlePath, std::vector<CachedSpriteEntry> &outEntries, ProjectMeta &outMeta) {
    auto project = Bundle::project();
    auto entry = project.find(bundlePath);
    if (!entry) return LoadStatus::Missing;

    std::vector<std::byte> bytes = project.load(*entry);
    std::string blob(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    std::istringstream in(blob, std::ios::binary);
    return loadCacheStream(in, outEntries, outMeta, false);
}
#endif

struct WrittenSprite {
    std::string name;
    uint32_t base;
    uint32_t blockCount;
    const BytecodeChunk *chunk;
    const std::string *snapshot;
};

bool saveCacheFile(const std::string &path, const std::vector<WrittenSprite> &sprites, const ProjectMeta &meta) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    out.write(cacheMagic, 4);
    writeU16(out, bytecodeCacheVersion);
    writeU16(out, static_cast<uint16_t>(sprites.size()));
    writeBool(out, meta.complete);
    writeString(out, meta.extensionsJson);
    writeU32(out, static_cast<uint32_t>(meta.fonts.size()));
    for (const auto &[family, md5] : meta.fonts) {
        writeString(out, family);
        writeString(out, md5);
    }
    writeU32(out, static_cast<uint32_t>(meta.monitors.size()));
    for (const Monitor &m : meta.monitors)
        writeMonitor(out, m);

    for (const WrittenSprite &sprite : sprites) {
        writeString(out, sprite.name);
        writeU32(out, sprite.base);
        writeU32(out, sprite.blockCount);
        writeChunk(out, *sprite.chunk);
        writeU32(out, static_cast<uint32_t>(sprite.snapshot->size()));
        out.write(sprite.snapshot->data(), static_cast<std::streamsize>(sprite.snapshot->size()));
    }
    return static_cast<bool>(out);
}

bool active_ = false;
bool writable_ = true;
bool dirty_ = false;
LoadStatus status_ = LoadStatus::Missing;
std::string cachePath_;
std::vector<CachedSpriteEntry> entries_;
ProjectMeta loadedMeta_ = (StringPool::ensureConstructed(), ProjectMeta{});

std::string extensionsJson_;
std::vector<std::pair<std::string, std::string>> fonts_;
std::string stageConfigText_;
size_t blocksSeen_ = 0, blocksKept_ = 0;

struct SpriteRecord {
    Sprite *sprite;
    uint32_t base;
    uint32_t count;
    std::string snapshot;
};
std::vector<SpriteRecord> records_;

constexpr uint8_t kBlockEnd = 1 << 0;
constexpr uint8_t kBlockShadow = 1 << 1;
constexpr uint8_t kBlockWarp = 1 << 2;
constexpr uint8_t kBlockReturn = 1 << 3;

bool isPrototypeHandler(const BlockFunc &func) {
    return func.type == Type::Value && static_cast<bool>(func.func.value);
}

std::string buildSnapshot(Sprite *sprite, uint32_t base, uint32_t end) {
    std::ostringstream out(std::ios::binary);

    writeString(out, sprite->name);
    writeBool(out, sprite->isStage);
    writeBool(out, sprite->draggable);
    writeBool(out, sprite->visible);
    writeI32(out, sprite->currentCostume);
    writeDouble(out, sprite->volume);
    writeDouble(out, sprite->xPosition);
    writeDouble(out, sprite->yPosition);
    writeDouble(out, sprite->size);
    writeDouble(out, sprite->rotation);
    writeI32(out, sprite->layer);
    writeU8(out, static_cast<uint8_t>(sprite->rotationStyle));
    writeBool(out, sprite->shouldDoSpriteClick);
    writeString(out, sprite->isStage ? stageConfigText_ : std::string());

    writeU32(out, static_cast<uint32_t>(sprite->variables.size()));
    for (const auto &[id, var] : sprite->variables) {
        writeString(out, var.id);
        writeString(out, var.name);
#ifdef ENABLE_CLOUDVARS
        writeBool(out, var.cloud);
#else
        writeBool(out, false);
#endif
        writeU8(out, static_cast<uint8_t>(var.value.index()));
        switch (var.value.index()) {
        case 0:
            writeValue(out, std::get<Value>(var.value));
            break;
        case 1:
            writeDouble(out, std::get<double>(var.value));
            break;
        case 2:
            writeString(out, *std::get<std::shared_ptr<const std::string>>(var.value));
            break;
        case 3:
            writeBool(out, std::get<bool>(var.value));
            break;
        }
    }
    writeU32(out, static_cast<uint32_t>(sprite->firstVariableIds.size()));
    for (const auto &[name, id] : sprite->firstVariableIds) {
        writeString(out, name);
        writeString(out, id);
    }

    writeU32(out, static_cast<uint32_t>(sprite->lists.size()));
    for (const auto &[id, list] : sprite->lists) {
        writeString(out, list.id);
        writeString(out, list.name);
        writeValueVec(out, list.items);
    }

    writeU32(out, static_cast<uint32_t>(sprite->sounds.size()));
    for (const Sound &sound : sprite->sounds) {
        writeString(out, sound.id);
        writeString(out, sound.name);
        writeString(out, sound.dataFormat);
        writeString(out, sound.fullName);
        writeI32(out, sound.sampleRate);
        writeI32(out, sound.sampleCount);
    }

    writeU32(out, static_cast<uint32_t>(sprite->costumes.size()));
    for (const Costume &costume : sprite->costumes) {
        writeString(out, costume.id);
        writeString(out, costume.name);
        writeString(out, costume.fullName);
        writeString(out, costume.dataFormat);
        writeI32(out, costume.bitmapResolution);
        writeBool(out, costume.isSVG);
        const bool halved = Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2;
        const double rawX = (halved && costume.rotationCenterX != -6767.6767) ? costume.rotationCenterX * 2 : costume.rotationCenterX;
        const double rawY = (halved && costume.rotationCenterY != -6767.6767) ? costume.rotationCenterY * 2 : costume.rotationCenterY;
        writeDouble(out, rawX);
        writeDouble(out, rawY);
    }

    writeU32(out, static_cast<uint32_t>(sprite->broadcasts.size()));
    for (const auto &[id, broadcast] : sprite->broadcasts) {
        writeString(out, broadcast.id);
        writeString(out, broadcast.name);
    }

    const BytecodeChunk *chunk = sprite->bytecode.get();
    std::unordered_set<uint32_t> compiledHats;
    if (chunk != nullptr)
        for (const BytecodeScript &script : chunk->scripts)
            compiledHats.insert(script.blockOrdinal);

    std::unordered_map<const Block *, bool> kept;
    std::vector<const Block *> order;
    std::unordered_set<const Block *> definitionsWithBody;

    std::vector<std::pair<Block *, bool>> pending;
    const auto visit = [&](Block *block, bool followNext) {
        if (block != nullptr) pending.emplace_back(block, followNext);
    };
    const auto drain = [&] {
        while (!pending.empty()) {
            auto [block, followNext] = pending.back();
            pending.pop_back();
            const auto it = kept.find(block);
            if (it != kept.end() && (it->second || !followNext)) continue;
            kept[block] = followNext;

            for (const auto &input : block->inputs)
                visit(input.second.block, true);
            if (followNext) visit(block->nextBlock, true);
            if (block->MyBlockDefinitionID != nullptr && definitionsWithBody.insert(block->MyBlockDefinitionID).second)
                visit(block->MyBlockDefinitionID->nextBlock, true);
        }
    };

    for (const auto &[opcode, hats] : sprite->hats)
        for (Block *hat : hats) {
            if (hat == nullptr) continue;
            visit(hat, chunk == nullptr || compiledHats.count(hat->bytecodeOrdinal) == 0);
        }
    if (chunk != nullptr)
        for (BytecodeIndex ordinal : chunk->escapeBlockOrdinals)
            if (ordinal < Scratch::blocks.size()) visit(Scratch::blocks[ordinal], true);
    if (chunk == nullptr)
        for (const auto &[proccode, definition] : sprite->customHatBlock)
            if (definition != nullptr && definitionsWithBody.insert(definition).second) visit(definition->nextBlock, true);
    drain();

    for (uint32_t ordinal = base; ordinal < end && ordinal < Scratch::blocks.size(); ordinal++)
        if (kept.count(Scratch::blocks[ordinal]) != 0) order.push_back(Scratch::blocks[ordinal]);

    blocksSeen_ += end - base;
    blocksKept_ += order.size();

    std::unordered_map<const Block *, int32_t> index;
    for (size_t i = 0; i < order.size(); i++)
        index[order[i]] = static_cast<int32_t>(i);
    const auto indexOf = [&](const Block *block) -> int32_t {
        if (block == nullptr) return -1;
        const auto it = index.find(block);
        return it == index.end() ? -1 : it->second;
    };

    std::vector<std::pair<std::string, Block *>> definitions;
    std::unordered_map<const Block *, int32_t> definitionIndex;
    for (const auto &[proccode, definition] : sprite->customHatBlock) {
        if (definition == nullptr) continue;
        definitionIndex[definition] = static_cast<int32_t>(definitions.size());
        definitions.emplace_back(proccode, definition);
    }

    writeU32(out, static_cast<uint32_t>(order.size()));
    for (const Block *block : order) {
        writeU32(out, block->bytecodeOrdinal);
        writeString(out, block->opcode);
        writeString(out, block->procedure().bytecodeCallOpcode);
        uint8_t flags = 0;
        if (block->isEndBlock) flags |= kBlockEnd;
        if (block->shadow) flags |= kBlockShadow;
        if (block->MyBlockWithoutScreenRefresh) flags |= kBlockWarp;
        if (block->hasReturnValue) flags |= kBlockReturn;
        writeU8(out, flags);
        writeI32(out, indexOf(block->nextBlock));
        const auto defIt = definitionIndex.find(block->MyBlockDefinitionID);
        writeI32(out, defIt == definitionIndex.end() ? -1 : defIt->second);
        writeStringVec(out, block->procedure().argumentIDs);

        writeU32(out, static_cast<uint32_t>(block->inputs.size()));
        for (const auto &[name, input] : block->inputs) {
            writeString(out, name);
            writeU8(out, static_cast<uint8_t>(input.inputType));
            writeBool(out, input.list);
            writeString(out, input.variableId);
            writeValue(out, input.value);
            writeI32(out, indexOf(input.block));
        }
        writeU32(out, static_cast<uint32_t>(block->fields.size()));
        for (const auto &[name, field] : block->fields) {
            writeString(out, name);
            writeString(out, field.value);
            writeString(out, field.id);
        }
    }

    writeU32(out, static_cast<uint32_t>(definitions.size()));
    for (const auto &[proccode, definition] : definitions) {
        writeString(out, proccode);
        writeBool(out, isPrototypeHandler(definition->blockFunction));
        writeBool(out, definition->MyBlockWithoutScreenRefresh);
        writeStringVec(out, definition->procedure().argumentIDs);
        writeStringVec(out, definition->procedure().argumentNames);
        writeValueVec(out, definition->procedure().argumentDefaults);
        writeI32(out, definitionsWithBody.count(definition) != 0 || chunk == nullptr ? indexOf(definition->nextBlock) : -1);
    }

    uint32_t hatGroups = 0;
    for (const auto &[opcode, hats] : sprite->hats)
        if (!hats.empty()) hatGroups++;
    writeU32(out, hatGroups);
    for (const auto &[opcode, hats] : sprite->hats) {
        if (hats.empty()) continue;
        writeString(out, opcode);
        writeU32(out, static_cast<uint32_t>(hats.size()));
        for (const Block *hat : hats)
            writeI32(out, indexOf(hat));
    }

    return out.str();
}

Sprite *loadSnapshot(const std::string &snapshot, BytecodeChunk &&chunk) {
    std::istringstream in(snapshot, std::ios::binary);
    auto sprite = std::make_unique<Sprite>();
    sprite->isClone = false;

    uint8_t u8;
    int32_t i32;
    std::string stageConfig;
    bool isStage, draggable, visible, shouldClick;
    double volume, x, y, size, rotation;
    if (!readString(in, sprite->name) || !readBool(in, isStage) || !readBool(in, draggable) || !readBool(in, visible) || !readI32(in, i32)) return nullptr;
    sprite->isStage = isStage;
    sprite->draggable = draggable;
    sprite->visible = visible;
    sprite->currentCostume = i32;
    if (!readDouble(in, volume) || !readDouble(in, x) || !readDouble(in, y) || !readDouble(in, size) || !readDouble(in, rotation)) return nullptr;
    sprite->volume = static_cast<float>(volume);
    sprite->xPosition = x;
    sprite->yPosition = y;
    sprite->size = size;
    sprite->rotation = rotation;
    if (!readI32(in, i32) || !readU8(in, u8) || !readBool(in, shouldClick) || !readString(in, stageConfig)) return nullptr;
    sprite->layer = i32;
    sprite->rotationStyle = static_cast<Sprite::RotationStyle>(u8);
    sprite->shouldDoSpriteClick = shouldClick;

    if (sprite->isStage) {
        Scratch::stageSprite = sprite.get();
        if (!stageConfig.empty()) {
            sejson::Mut wrapper = sejson::Mut::object();
            wrapper["comments"]["c"]["text"] = stageConfig;
            const sejson::Doc wrapperDoc = sejson::Doc::parse(wrapper.dump());
            Parser::loadAdvancedProjectSettingsSb3(wrapperDoc.root());
        } else {
            const sejson::Doc emptyDoc = sejson::Doc::parse("{\"comments\":{}}");
            Parser::loadAdvancedProjectSettingsSb3(emptyDoc.root());
        }
    }

    uint32_t count;
    if (!readU32(in, count)) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        Variable var;
        bool cloud;
        uint8_t kind;
        if (!readString(in, var.id) || !readString(in, var.name) || !readBool(in, cloud) || !readU8(in, kind)) return nullptr;
#ifdef ENABLE_CLOUDVARS
        var.cloud = cloud;
        Scratch::cloudProject = Scratch::cloudProject || cloud;
#endif
        switch (kind) {
        case 0: {
            Value v;
            if (!readValue(in, v)) return nullptr;
            var.value = std::move(v);
            break;
        }
        case 1: {
            double d;
            if (!readDouble(in, d)) return nullptr;
            var.value = d;
            break;
        }
        case 2: {
            std::string str;
            if (!readString(in, str)) return nullptr;
            var.value = std::make_shared<const std::string>(std::move(str));
            break;
        }
        case 3: {
            bool b;
            if (!readBool(in, b)) return nullptr;
            var.value = b;
            break;
        }
        default:
            return nullptr;
        }
        sprite->variables[var.id] = std::move(var);
    }

    if (!readU32(in, count)) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        std::string name, id;
        if (!readString(in, name) || !readString(in, id)) return nullptr;
        sprite->firstVariableIds.emplace(std::move(name), std::move(id));
    }

    if (!readU32(in, count)) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        List list;
        if (!readString(in, list.id) || !readString(in, list.name) || !readValueVec(in, list.items)) return nullptr;
        const std::string id = list.id;
        sprite->lists[id] = std::move(list);
    }

    if (!readU32(in, count)) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        Sound sound;
        int32_t rate, samples;
        if (!readString(in, sound.id) || !readString(in, sound.name) || !readString(in, sound.dataFormat) || !readString(in, sound.fullName) || !readI32(in, rate) || !readI32(in, samples)) return nullptr;
        sound.sampleRate = rate;
        sound.sampleCount = samples;
        sprite->sounds.push_back(std::move(sound));
    }

    if (!readU32(in, count)) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        Costume costume;
        int32_t resolution;
        double rawX, rawY;
        bool isSvg;
        if (!readString(in, costume.id) || !readString(in, costume.name) || !readString(in, costume.fullName) || !readString(in, costume.dataFormat) || !readI32(in, resolution) || !readBool(in, isSvg) || !readDouble(in, rawX) || !readDouble(in, rawY)) return nullptr;
        costume.bitmapResolution = resolution;
        costume.isSVG = isSvg;
        const bool halve = Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2;
        costume.rotationCenterX = (halve && rawX != -6767.6767) ? rawX / 2 : rawX;
        costume.rotationCenterY = (halve && rawY != -6767.6767) ? rawY / 2 : rawY;
        sprite->costumeNameIndex.mutate().emplace(costume.name, sprite->costumes.size());
        sprite->costumes.push_back(std::move(costume));
    }

    if (!readU32(in, count)) return nullptr;
    for (uint32_t i = 0; i < count; i++) {
        Broadcast broadcast;
        if (!readString(in, broadcast.id) || !readString(in, broadcast.name)) return nullptr;
        const std::string id = broadcast.id;
        sprite->broadcasts.mutate()[id] = std::move(broadcast);
    }

    auto &handlers = BlockExecutor::getHandlers();
    const auto handlerFor = [&](const std::string &name) -> const BlockFunc & {
        const auto it = handlers.find(name);
        return it != handlers.end() ? it->second : handlers["coreExample_exampleOpcode"];
    };

    struct PendingLinks {
        int32_t next, definition;
        std::vector<int32_t> inputBlocks;
    };

    const uint32_t blockBase = static_cast<uint32_t>(Scratch::blocks.size());
    uint32_t blockCount;
    if (!readU32(in, blockCount) || blockCount > (1u << 24)) return nullptr;
    std::vector<Block *> blocks;
    std::vector<PendingLinks> links(blockCount);
    std::unordered_map<uint32_t, uint32_t> remap;
    blocks.reserve(blockCount);
    for (uint32_t i = 0; i < blockCount; i++) {
        Block *block = new Block();
        Scratch::blocks.push_back(block);
        blocks.push_back(block);

        uint32_t originalOrdinal;
        uint8_t flags;
        std::string callOpcode;
        std::vector<std::string> argumentIDs;
        if (!readU32(in, originalOrdinal) || !readString(in, block->opcode) || !readString(in, callOpcode) || !readU8(in, flags) || !readI32(in, links[i].next) || !readI32(in, links[i].definition) || !readStringVec(in, argumentIDs)) return nullptr;
        if (!callOpcode.empty() || !argumentIDs.empty()) {
            BlockProcedureData &procedure = block->mutableProcedure();
            procedure.bytecodeCallOpcode = std::move(callOpcode);
            procedure.argumentIDs = std::move(argumentIDs);
        }
        block->bytecodeOrdinal = blockBase + i;
        remap[originalOrdinal] = block->bytecodeOrdinal;
        block->isEndBlock = (flags & kBlockEnd) != 0;
        block->shadow = (flags & kBlockShadow) != 0;
        block->MyBlockWithoutScreenRefresh = (flags & kBlockWarp) != 0;
        block->hasReturnValue = (flags & kBlockReturn) != 0;

        uint32_t inputCount;
        if (!readU32(in, inputCount) || inputCount > (1u << 20)) return nullptr;
        block->inputs.reserve(inputCount);
        block->inputMap.reserve(inputCount);
        for (uint32_t n = 0; n < inputCount; n++) {
            std::string name;
            uint8_t type;
            bool isList;
            ParsedInput input;
            int32_t inputBlock;
            if (!readString(in, name) || !readU8(in, type) || !readBool(in, isList) || !readString(in, input.variableId) || !readValue(in, input.value) || !readI32(in, inputBlock)) return nullptr;
            input.inputType = static_cast<ParsedInput::InputType>(type);
            input.list = isList;
            block->inputs.push_back({std::move(name), std::move(input)});
            block->inputMap[block->inputs.back().first] = &block->inputs.back().second;
            links[i].inputBlocks.push_back(inputBlock);
        }

        uint32_t fieldCount;
        if (!readU32(in, fieldCount) || fieldCount > (1u << 20)) return nullptr;
        block->fields.reserve(fieldCount);
        block->fieldMap.reserve(fieldCount);
        for (uint32_t n = 0; n < fieldCount; n++) {
            std::string name;
            ParsedField field;
            if (!readString(in, name) || !readString(in, field.value) || !readString(in, field.id)) return nullptr;
            block->fields.push_back({std::move(name), std::move(field)});
            block->fieldMap[block->fields.back().first] = &block->fields.back().second;
        }
    }

    uint32_t definitionCount;
    if (!readU32(in, definitionCount) || definitionCount > (1u << 20)) return nullptr;
    std::vector<Block *> definitions;
    std::vector<int32_t> definitionBodies;
    for (uint32_t i = 0; i < definitionCount; i++) {
        std::string proccode;
        bool isPrototype, warp;
        int32_t body;
        Block *definition = new Block();
        if (!readString(in, proccode) || !readBool(in, isPrototype) || !readBool(in, warp) || !readStringVec(in, definition->mutableProcedure().argumentIDs) || !readStringVec(in, definition->mutableProcedure().argumentNames) || !readValueVec(in, definition->mutableProcedure().argumentDefaults) || !readI32(in, body)) {
            delete definition;
            return nullptr;
        }
        definition->blockFunction = handlerFor(isPrototype ? "procedures_prototype" : "coreExample_exampleOpcode");
        definition->MyBlockWithoutScreenRefresh = warp;
        sprite->customHatBlock[proccode] = definition;
        definitions.push_back(definition);
        definitionBodies.push_back(body);
    }

    const auto blockAt = [&](int32_t i) -> Block * { return i >= 0 && static_cast<size_t>(i) < blocks.size() ? blocks[i] : nullptr; };
    for (uint32_t i = 0; i < blockCount; i++) {
        Block *block = blocks[i];
        block->nextBlock = blockAt(links[i].next);
        if (links[i].definition >= 0 && static_cast<size_t>(links[i].definition) < definitions.size()) block->MyBlockDefinitionID = definitions[links[i].definition];
        for (size_t n = 0; n < links[i].inputBlocks.size(); n++)
            block->inputs[n].second.block = blockAt(links[i].inputBlocks[n]);
    }
    for (size_t i = 0; i < definitions.size(); i++)
        definitions[i]->nextBlock = blockAt(definitionBodies[i]);

    for (Block *block : blocks) {
        if (!block->procedure().bytecodeCallOpcode.empty()) {
            block->blockFunction = handlerFor(block->procedure().bytecodeCallOpcode);
            continue;
        }
        block->blockFunction = handlerFor(block->opcode);
        if (block->opcode == "argument_reporter_boolean") {
            const std::string name = Scratch::getFieldValue(*block, "VALUE");
            if (name == "is Scratch Everywhere!?") block->blockFunction = handlerFor("SE_isScratchEverywhere");
            if (name == "is New 3DS?") block->blockFunction = handlerFor("SE_isNew3DS");
            if (name == "is DSi?") block->blockFunction = handlerFor("SE_isDSi");
            if (name == "is compiled?") block->blockFunction = handlerFor("SE_isCompiled");
        } else if (block->opcode == "argument_reporter_string_number") {
            const std::string name = Scratch::getFieldValue(*block, "VALUE");
            if (name == "Scratch Everywhere! platform") block->blockFunction = handlerFor("SE_platform");
            if (name == "Scratch Everywhere! controller") block->blockFunction = handlerFor("SE_controller");
            if (name == "\xE2\x80\x8B\xE2\x80\x8Breceived data\xE2\x80\x8B\xE2\x80\x8B") block->blockFunction = handlerFor("sceneManager_receivedData");
        }
    }

    uint32_t hatGroups;
    if (!readU32(in, hatGroups) || hatGroups > (1u << 20)) return nullptr;
    for (uint32_t i = 0; i < hatGroups; i++) {
        std::string opcode;
        uint32_t hatCount;
        if (!readString(in, opcode) || !readU32(in, hatCount)) return nullptr;
        for (uint32_t n = 0; n < hatCount; n++) {
            int32_t hat;
            if (!readI32(in, hat)) return nullptr;
            if (Block *block = blockAt(hat)) sprite->hats.mutate()[opcode].push_back(block);
        }
    }

    for (BytecodeIndex &ordinal : chunk.escapeBlockOrdinals) {
        const auto it = remap.find(ordinal);
        if (it == remap.end()) return nullptr;
        ordinal = it->second;
    }
    for (BytecodeScript &script : chunk.scripts) {
        const auto it = remap.find(script.blockOrdinal);
        if (it == remap.end()) return nullptr;
        script.blockOrdinal = it->second;
    }
    const bool hasBytecode = !chunk.instructions.empty() || !chunk.scripts.empty() || !chunk.procedures.empty();
    if (hasBytecode && !Parser::relinkBytecode(sprite.get(), std::move(chunk), blockBase, static_cast<uint32_t>(Scratch::blocks.size()))) return nullptr;

    Parser::clearSpriteBlockOpcodes(sprite.get());
    return sprite.release();
}

} // namespace

bool Parser::relinkBytecode(Sprite *sprite, BytecodeChunk &&chunkIn, uint32_t blockOrdinalBase, uint32_t blockOrdinalEnd) {
    auto chunk = std::make_unique<BytecodeChunk>(std::move(chunkIn));
    auto link = std::make_unique<BytecodeLinkTable>();

    auto &handlers = BlockExecutor::getHandlers();
    auto &positional = BlockExecutor::getPositionalHandlers();

    link->opcodes.reserve(chunk->opcodeSlots.size());
    link->positional.reserve(chunk->opcodeSlots.size());
    for (BytecodeIndex nameIdx : chunk->opcodeSlots) {
        if (nameIdx >= chunk->strings.size()) return false;
        const std::string &opcode = chunk->strings[nameIdx];
        auto hIt = handlers.find(opcode);
        auto pIt = positional.find(opcode);
        link->opcodes.push_back(hIt != handlers.end() ? &hIt->second : nullptr);
        link->positional.push_back(pIt != positional.end() ? pIt->second : BytecodePositionalFn{});
    }

    link->variables.reserve(chunk->variableSlots.size());
    for (BytecodeIndex nameIdx : chunk->variableSlots) {
        if (nameIdx >= chunk->strings.size()) return false;
        link->variables.push_back(BlockExecutor::getVariable(chunk->strings[nameIdx], sprite));
    }

    link->lists.reserve(chunk->listSlots.size());
    for (BytecodeIndex nameIdx : chunk->listSlots) {
        if (nameIdx >= chunk->strings.size()) return false;
        const std::string &listId = chunk->strings[nameIdx];
        List *list = nullptr;
        auto it = sprite->lists.find(listId);
        if (it != sprite->lists.end()) {
            list = &it->second;
        } else if (Scratch::stageSprite != nullptr) {
            auto globalIt = Scratch::stageSprite->lists.find(listId);
            if (globalIt != Scratch::stageSprite->lists.end()) list = &globalIt->second;
        }
        link->lists.push_back(list);
    }

    const auto resolveBlock = [&](BytecodeIndex ordinal) -> Block * {
        if (ordinal < blockOrdinalBase || ordinal >= blockOrdinalEnd) return nullptr;
        if (ordinal >= Scratch::blocks.size()) return nullptr;
        return Scratch::blocks[ordinal];
    };

    link->escapeBlocks.reserve(chunk->escapeBlockOrdinals.size());
    for (BytecodeIndex ordinal : chunk->escapeBlockOrdinals) {
        Block *block = resolveBlock(ordinal);
        if (block == nullptr) return false;
        link->escapeBlocks.push_back(block);
    }

    link->scriptBlocks.reserve(chunk->scripts.size());
    for (const BytecodeScript &script : chunk->scripts) {
        Block *block = resolveBlock(script.blockOrdinal);
        if (block == nullptr) return false;
        link->scriptBlocks.push_back(block);
    }

    sprite->bytecode = std::move(chunk);
    sprite->bytecodeLink = std::move(link);
    return true;
}

void BytecodeCache::noteExtensions(const sejson::Value &projectJson) {
    sejson::Mut meta = sejson::Mut::object();
    if (projectJson.contains("extensions")) meta["extensions"] = projectJson["extensions"];
    if (projectJson.contains("extensionURLs")) meta["extensionURLs"] = projectJson["extensionURLs"];
    if (projectJson.contains("extensionStorage")) meta["extensionStorage"] = projectJson["extensionStorage"];
    if (projectJson.contains("targets")) {
        for (const sejson::Value target : projectJson["targets"]) {
            if (!target.contains("extensionStorage")) continue;
            sejson::Mut stored = meta["targets"].push_object();
            stored["name"] = target["name"];
            stored["extensionStorage"] = target["extensionStorage"];
        }
    }
    extensionsJson_ = meta.dump();
}

void BytecodeCache::noteProjectFont(const std::string &family, const std::string &md5ext) {
    fonts_.emplace_back(family, md5ext);
}

void BytecodeCache::noteStageConfig(const std::string &twconfigCommentText) {
    stageConfigText_ = twconfigCommentText;
}

void BytecodeCache::captureSprite(Sprite *sprite, uint32_t blockOrdinalBase, uint32_t blockOrdinalEnd) {
    if (!active_) return;
    if (records_.empty() || records_.back().sprite != sprite) records_.push_back({sprite, blockOrdinalBase, 0, {}});
    records_.back().snapshot = buildSnapshot(sprite, blockOrdinalBase, blockOrdinalEnd);
}

void BytecodeCache::beginLoadSession() {
    active_ = Scratch::useBytecode && Scratch::projectType == ProjectType::UNZIPPED;
    writable_ = true;
    dirty_ = false;
    entries_.clear();
    records_.clear();
    stageConfigText_.clear();
    blocksSeen_ = blocksKept_ = 0;
    status_ = LoadStatus::Missing;
    if (!active_) return;

    if (Unzip::UnpackedInSD) {
        cachePath_ = Unzip::filePath + "bytecode.cache";
        status_ = loadCacheFile(cachePath_, entries_, loadedMeta_);
        return;
    }

    const std::string bakedPath = OS::getRomFSLocation() + "project/bytecode.cache";
#ifdef USE_BUNDLE
    status_ = loadCacheFromBundle(bakedPath, entries_, loadedMeta_);
#else
    status_ = loadCacheFile(bakedPath, entries_, loadedMeta_);
#endif
    if (status_ == LoadStatus::Ok) {
        writable_ = false;
        return;
    }

    auto potentialError = FileSystem::createDirectory(OS::getConfigFolderLocation());
    (void)potentialError;
    cachePath_ = OS::getConfigFolderLocation() + "bytecode.cache";
    status_ = loadCacheFile(cachePath_, entries_, loadedMeta_);
}

void BytecodeCache::processSprite(Sprite *sprite, uint32_t blockOrdinalBase, uint32_t blockOrdinalEnd) {
    if (!active_) {
        Parser::compileBytecode(sprite);
        return;
    }

    const bool bypassCache = Parser::spriteUsesExtensionBranchBlocks(sprite);

    bool usedCache = false;
    if (status_ == LoadStatus::Ok && !bypassCache) {
        const uint32_t count = blockOrdinalEnd - blockOrdinalBase;
        for (CachedSpriteEntry &entry : entries_) {
            if (entry.consumed || entry.name != sprite->name) continue;
            if (entry.blockOrdinalBase != blockOrdinalBase || entry.blockCount != count) continue;

            if (Parser::relinkBytecode(sprite, std::move(entry.chunk), blockOrdinalBase, blockOrdinalEnd)) {
                entry.consumed = true;
                usedCache = true;
            } else {
                Log::logWarning("Bytecode cache entry for sprite '" + sprite->name + "' failed to relink, recompiling.");
            }
            break;
        }
    }

    if (!usedCache) {
        Parser::compileBytecode(sprite);
        dirty_ = true;
    }

    records_.push_back({sprite, blockOrdinalBase, blockOrdinalEnd - blockOrdinalBase, {}});
}

void BytecodeCache::endLoadSession() {
    if (!active_) return;

    if (!writable_) {
        return;
    }

    if (status_ == LoadStatus::TooNew) {
        Scratch::bytecodeCacheTooNew = true;
        return;
    }

    const bool needsRewrite = dirty_ || status_ != LoadStatus::Ok;
    if (!needsRewrite) return;

    ProjectMeta meta;
    meta.extensionsJson = extensionsJson_;
    meta.fonts = fonts_;
    for (const auto &[id, monitor] : Render::monitors)
        meta.monitors.push_back(monitor);

    static const BytecodeChunk emptyChunk;
    std::vector<WrittenSprite> toWrite;
    toWrite.reserve(records_.size());
    meta.complete = true;
    for (const SpriteRecord &rec : records_) {
        if (rec.snapshot.empty()) meta.complete = false;
        toWrite.push_back({rec.sprite->name, rec.base, rec.count, rec.sprite->bytecode ? rec.sprite->bytecode.get() : &emptyChunk, &rec.snapshot});
    }

    if (!saveCacheFile(cachePath_, toWrite, meta)) {
        Log::logWarning("Failed to write bytecode cache: " + cachePath_);
    } else if (meta.complete) {
        Log::log("Wrote bytecode cache " + cachePath_ + " (keeps " + std::to_string(blocksKept_) + " of " + std::to_string(blocksSeen_) + " blocks).");
    }
}

bool BytecodeCache::isCompleteCache(std::istream &in) {
    in.clear();
    in.seekg(0, std::ios::beg);
    char magic[4] = {};
    uint16_t version = 0;
    const bool ok = in.read(magic, 4) && std::memcmp(magic, cacheMagic, 4) == 0 && readU16(in, version);
    in.clear();
    in.seekg(0, std::ios::beg);
    return ok && version == bytecodeCacheVersion;
}

bool BytecodeCache::isCompleteCacheFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    char magic[4] = {};
    uint16_t version = 0, spriteCount = 0;
    bool complete = false;
    return in.read(magic, 4) && std::memcmp(magic, cacheMagic, 4) == 0 && readU16(in, version) && version == bytecodeCacheVersion && readU16(in, spriteCount) && readBool(in, complete) && complete;
}

bool BytecodeCache::loadComplete(std::istream &in, bool &hasNativeExtensions) {
    in.clear();
    in.seekg(0, std::ios::beg);
    std::vector<CachedSpriteEntry> entries;
    ProjectMeta meta;
    const LoadStatus status = loadCacheStream(in, entries, meta, true);
    if (status == LoadStatus::TooNew) {
        Scratch::bytecodeCacheTooNew = true;
        Log::logCritical("This project was packaged by a newer version of Scratch Everywhere!.", false);
        return false;
    }
    if (status != LoadStatus::Ok || !meta.complete) {
        Log::logCritical("The project's bytecode cache is unreadable or from a different version; re-bake it with --unpack-to.", false);
        return false;
    }

    const sejson::Doc extensionsDoc = sejson::Doc::parse(meta.extensionsJson);
    const sejson::Doc emptyExtensions = sejson::Doc::parse("{}");
    hasNativeExtensions = Parser::loadExtensions(extensionsDoc ? extensionsDoc.root() : emptyExtensions.root());

    Image::clearProjectFonts();
    for (const auto &[family, md5ext] : meta.fonts)
        Image::registerProjectFont(family, md5ext);

    Parser::logParsing = false;
    Scratch::sprites.reserve(entries.size());
    for (CachedSpriteEntry &entry : entries) {
        Sprite *sprite = loadSnapshot(entry.snapshot, std::move(entry.chunk));
        if (sprite == nullptr) {
            Log::logCritical("Failed to rebuild sprite '" + entry.name + "' from the bytecode cache.", false);
            return false;
        }
        Scratch::sprites.push_back(sprite);
        if (sprite->isStage) Scratch::stageSprite = sprite;
    }

    Scratch::sortSprites();

    for (const Monitor &monitor : meta.monitors)
        Render::monitors.emplace(monitor.id, monitor);

    Unzip::setLoadingState(TranslationManager::getTranslation("ui.loading.sprites"));
    Input::applyControls(Unzip::filePath + ".json");
    Log::log("Loaded " + std::to_string(Scratch::sprites.size()) + " sprites from the bytecode cache.");
    return true;
}
