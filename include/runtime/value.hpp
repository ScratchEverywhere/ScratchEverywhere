#pragma once
#include "color.hpp"
#include "compiler_hints.hpp"
#include "conversions.hpp"
#include "math.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <new>
#include <se_export.hpp>
#include <se_json.hpp>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

class SE_EXPORT StringPool {
  private:
    struct Entry {
        std::string data;
        uint32_t refCount = 0;
        bool pinned = false;

        enum class Utf16State : uint8_t { NOT_BUILT,
                                          ASCII,
                                          INDEXED };
        Utf16State utf16State = Utf16State::NOT_BUILT;
        bool letterRead = false;

        enum class NumericState : uint8_t { NOT_COMPUTED,
                                            NUMERIC,
                                            NOT_NUMERIC };
        NumericState numericState = NumericState::NOT_COMPUTED;
        bool hasDot = false;

        enum class CanonicalState : uint8_t { NOT_COMPUTED,
                                              CANONICAL,
                                              TEXT };
        CanonicalState canonicalState = CanonicalState::NOT_COMPUTED;

        bool deduped = false;

        uint32_t textKey = 0;
        uint32_t letterCount = 0;
        const char *letters = nullptr;
        std::vector<uint32_t> utf16Offsets;
        double numericValue = 0.0;
        size_t hash = 0;
    };

    static constexpr size_t dedupMaxLength = 32;

    struct Key {
        std::string_view sv;
        size_t hash;
    };
    struct KeyHash {
        size_t operator()(const Key &k) const noexcept { return k.hash; }
    };
    struct KeyEqual {
        bool operator()(const Key &a, const Key &b) const noexcept {
            return a.hash == b.hash && a.sv.size() == b.sv.size() && (a.sv.data() == b.sv.data() || a.sv == b.sv);
        }
    };

    static void ensureUtf16(Entry &entry);
    static void computeNumeric(Entry &entry);

    class EntryStore {
      public:
        static constexpr size_t chunkBits = 9;
        static constexpr size_t chunkSize = size_t{1} << chunkBits;
        EntryStore() { push_back(Entry{"", 1}); }
        EntryStore(const EntryStore &) = delete;
        EntryStore &operator=(const EntryStore &) = delete;
        Entry &operator[](size_t i) { return chunks_[i >> chunkBits][i & (chunkSize - 1)]; }
        size_t size() const { return size_; }
        void push_back(Entry &&e) {
            const size_t chunk = size_ >> chunkBits;
            if (chunk >= chunks_.size()) chunks_.emplace_back(new Entry[chunkSize]);
            directory_ = chunks_.data();
            chunks_[chunk][size_ & (chunkSize - 1)] = std::move(e);
            ++size_;
        }
        const void *directoryAddress() const { return &directory_; }
        /// Adds one chunk's memory to bytes and moves on to the next. Returns whether any are left.
        bool memoryBytes(size_t &nextChunk, size_t &bytes) const {
            if (nextChunk == 0) bytes += chunks_.capacity() * sizeof(chunks_[0]) + chunks_.size() * chunkSize * sizeof(Entry);
            const size_t end = std::min(size_, (nextChunk + 1) << chunkBits);
            for (size_t i = nextChunk << chunkBits; i < end; ++i) {
                const Entry &e = chunks_[i >> chunkBits][i & (chunkSize - 1)];
                const char *object = reinterpret_cast<const char *>(&e.data);
                const bool inlineText = e.data.data() >= object && e.data.data() < object + sizeof(e.data);
                if (!inlineText) bytes += e.data.capacity() + 1;
                bytes += e.utf16Offsets.capacity() * sizeof(uint32_t);
            }
            ++nextChunk;
            return end < size_;
        }

        void clear() {
            for (size_t i = 0; i < size_; ++i)
                (*this)[i] = Entry{};
            size_ = 0;
        }

      private:
        std::vector<std::unique_ptr<Entry[]>> chunks_;
        static_assert(sizeof(std::unique_ptr<Entry[]>) == sizeof(Entry *));
        const void *directory_ = nullptr;
        size_t size_ = 0;
    };
    static EntryStore &storageRef();
    static std::unordered_map<Key, uint32_t, KeyHash, KeyEqual> &lookupRef();
    static std::vector<uint32_t> &freeListRef();
    static std::array<uint32_t, 128> &asciiIdsRef();

  public:
    static uint32_t getOrInsert(std::string_view str);
    static void addRef(uint32_t id);
    static void release(uint32_t id);
    static const std::string &get(uint32_t id);

    static size_t utf16Length(uint32_t id);
    static int32_t letterAt(uint32_t id, double index, std::string &out);
    static const char *letters(uint32_t id, uint32_t &count);
    static uint32_t knownTextKey(uint32_t id);
    static std::string utf16CharAt(uint32_t id, size_t index);
    static uint32_t utf16CharId(uint32_t id, size_t index);

    static bool isAscii(uint32_t id);
    static bool isNumeric(uint32_t id, bool &hasDot);
    static double toNumber(uint32_t id);
    static bool canonicalNumber(uint32_t id, double &out);
    /// Math::textKey of the text
    static uint32_t textKey(uint32_t id);
    struct KeyLayout {
        const void *directory;
        size_t chunkBits, entrySize, key, letters, letterCount;
    };
    static KeyLayout keyLayout();
    static void resetAll();

    static size_t memoryBytes();
    /// Counts one part of the pool per call, starting with nextChunk = 0. Returns whether any are left.
    static bool memoryBytes(size_t &nextChunk, size_t &bytes);

    static void ensureConstructed();
};

struct StringPoolGuard {
    StringPoolGuard() { StringPool::ensureConstructed(); }
};
inline StringPoolGuard stringPoolGuard;

struct SE_EXPORT Undefined {};

class SE_EXPORT ColorPool {
  public:
    static uint32_t intern(const Color &color);
    static const Color &get(uint32_t id);
};

class SE_EXPORT Value {
  public:
    enum class ValueType : uint8_t {
        UNDEFINED,
        BOOLEAN,
        NUMBER,
        STRING_ID,
        COLOR
    };

    using Tag = ValueType;

  private:
    Tag tag;
    mutable uint8_t flags = 0;

    static constexpr uint8_t FLAG_NUMERIC_COMPUTED = 1 << 0;
    static constexpr uint8_t FLAG_IS_NUMERIC = 1 << 1;
    static constexpr uint8_t FLAG_HAS_DOT = 1 << 2;
    static constexpr uint8_t FLAG_STRING_TYPED = 1 << 3;

    union alignas(8) Storage {
        double d;
        uint32_t stringId;
        bool b;
        uint32_t colorId;

        Storage() {}
        ~Storage() {}
    } storage;

    SE_FORCEINLINE void destroyActive() {
        if (tag == Tag::STRING_ID && storage.stringId != 0) {
            StringPool::release(storage.stringId);
        }
    }

    SE_FORCEINLINE void constructFrom(const Value &other) {
        switch (other.tag) {
        case Tag::STRING_ID:
            storage.stringId = other.storage.stringId;
            StringPool::addRef(storage.stringId);
            break;
        case Tag::NUMBER:
            storage.d = other.storage.d;
            break;
        case Tag::BOOLEAN:
            storage.b = other.storage.b;
            break;
        case Tag::COLOR:
            storage.colorId = other.storage.colorId;
            break;
        case Tag::UNDEFINED:
            break;
        }
    }

    SE_FORCEINLINE void constructFrom(Value &&other) {
        switch (other.tag) {
        case Tag::STRING_ID:
            storage.stringId = other.storage.stringId;
            other.storage.stringId = 0;
            break;
        case Tag::NUMBER:
            storage.d = other.storage.d;
            break;
        case Tag::BOOLEAN:
            storage.b = other.storage.b;
            break;
        case Tag::COLOR:
            storage.colorId = other.storage.colorId;
            break;
        case Tag::UNDEFINED:
            break;
        }
    }

    std::string_view asStringView(std::string &scratch) const;
    bool equalsSlow(const Value &other) const;

  public:
    Value() : tag(Tag::STRING_ID), flags(0) {
        storage.stringId = 0;
    }

    explicit Value(int val);
    explicit Value(double val);
    explicit Value(std::string_view val);
    explicit Value(std::string val);
    explicit Value(std::shared_ptr<const std::string> val);
    explicit Value(bool val);
    explicit Value(Color val);
    explicit Value(Undefined val);

    struct Layout {
        size_t size, tag, flags, number;
        uint8_t numberTag, stringTag, stringTypedFlag, booleanTag;
        uint8_t numericComputedFlag, numericFlag;
    };
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#endif
    static Layout layout() {
        return {sizeof(Value), offsetof(Value, tag), offsetof(Value, flags), offsetof(Value, storage),
                static_cast<uint8_t>(Tag::NUMBER), static_cast<uint8_t>(Tag::STRING_ID), FLAG_STRING_TYPED,
                static_cast<uint8_t>(Tag::BOOLEAN), FLAG_NUMERIC_COMPUTED, FLAG_IS_NUMERIC};
    }
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

    static Value stringTypedNumber(double d) {
        Value v(d);
        v.flags = FLAG_STRING_TYPED;
        return v;
    }

    SE_FORCEINLINE void compactText() {
        double number;
        if (tag != Tag::STRING_ID || storage.stringId == 0 || !StringPool::canonicalNumber(storage.stringId, number)) return;
        *this = stringTypedNumber(number);
    }

    Value(const Value &other) : tag(other.tag), flags(other.flags) {
        constructFrom(other);
    }

    Value(Value &&other) noexcept : tag(other.tag), flags(other.flags) {
        constructFrom(std::move(other));
        other.tag = Tag::STRING_ID;
        other.storage.stringId = 0;
        other.flags = 0;
    }

    Value &operator=(const Value &other);
    Value &operator=(Value &&other) noexcept;

    ~Value() { destroyActive(); }

    inline Tag getTag() const { return tag; }
    inline uint32_t stringId() const { return tag == Tag::STRING_ID ? storage.stringId : 0; }

    inline std::string_view asStringView() const {
        assert(tag == Tag::STRING_ID && "asStringView() is only valid for STRING_ID values");
        return StringPool::get(storage.stringId);
    }

    // type checks
    inline bool isDouble() const {
        return tag == Tag::NUMBER;
    }
    inline bool isString() const {
        return tag == Tag::STRING_ID;
    }
    inline bool isRealNumber() const {
        return tag == Tag::NUMBER && (flags & FLAG_STRING_TYPED) == 0;
    }
    inline bool isStringTyped() const {
        return tag == Tag::STRING_ID || (tag == Tag::NUMBER && (flags & FLAG_STRING_TYPED) != 0);
    }
    inline bool isBoolean() const {
        return tag == Tag::BOOLEAN;
    }
    inline bool isColor() const {
        return tag == Tag::COLOR;
    }
    inline bool isUndefined() const {
        return tag == Tag::UNDEFINED;
    }
    bool isNumeric() const;
    bool numericKnown() const { return (flags & FLAG_NUMERIC_COMPUTED) != 0; }
    bool numericFast() const { return numericKnown() ? (flags & FLAG_IS_NUMERIC) != 0 : isNumeric(); }
    bool plainNumber(double &out) const;
    static bool compareStrings(int kind, std::string_view a, std::string_view b);
    inline bool isNaN() const {
        return isDouble() && std::isnan(storage.d);
    }

    SE_FORCEINLINE void setNumber(double d) {
        destroyActive();
        tag = Tag::NUMBER;
        flags = 0;
        storage.d = d;
    }

    SE_FORCEINLINE double numberRaw() const {
        return tag == Tag::NUMBER ? storage.d : asDouble();
    }

    SE_FORCEINLINE double asDouble() const {
        switch (tag) {
        case Tag::NUMBER:
            return Conversions::numberToNumber(storage.d);
        case Tag::STRING_ID:
            return StringPool::toNumber(storage.stringId);
        case Tag::COLOR:
            return Conversions::colorToNumber(ColorPool::get(storage.colorId));
        case Tag::BOOLEAN:
            return Conversions::boolToNumber(storage.b);
        case Tag::UNDEFINED:
            break;
        }
        return 0.0;
    }

    SE_FORCEINLINE std::string asString() const {
        switch (tag) {
        case Tag::NUMBER:
            return Conversions::numberToString(storage.d);
        case Tag::STRING_ID:
            return StringPool::get(storage.stringId);
        case Tag::BOOLEAN:
            return Conversions::boolToString(storage.b);
        case Tag::UNDEFINED:
            return "undefined";
        case Tag::COLOR:
            return Conversions::colorToString(ColorPool::get(storage.colorId));
        }
        return "";
    }

    SE_FORCEINLINE bool asBoolean() const {
        switch (tag) {
        case Tag::BOOLEAN:
            return storage.b;
        case Tag::NUMBER:
            return Conversions::numberToBool(storage.d);
        case Tag::STRING_ID:
            return Conversions::stringToBool(StringPool::get(storage.stringId));
        case Tag::COLOR:
            return Conversions::colorToBool(ColorPool::get(storage.colorId));
        case Tag::UNDEFINED:
            break;
        }
        return false;
    }

    SE_FORCEINLINE Color asColor() const {
        if (tag == Tag::STRING_ID) return Conversions::stringToColor(StringPool::get(storage.stringId));
        return Conversions::numberToColor(asDouble());
    }

    SE_FORCEINLINE ColorRGBA asRGB() const {
        if (tag == Tag::STRING_ID) return Conversions::stringToRGB(StringPool::get(storage.stringId));
        return Conversions::numberToRGB(asDouble());
    }

    template <typename T>
    SE_FORCEINLINE T get() const {
        if constexpr (std::is_same_v<T, double>) {
            SE_LIKELY_IF(isDouble()) {
                const double d = storage.d;
                SE_UNLIKELY_IF(std::isnan(d)) {
                    return 0.0;
                }
                return d;
            }
            return asDouble();
        } else if constexpr (std::is_same_v<T, float>) {
            SE_LIKELY_IF(isDouble()) {
                const double d = storage.d;
                SE_UNLIKELY_IF(std::isnan(d)) {
                    return 0.0;
                }
                return static_cast<float>(d);
            }
            return static_cast<float>(asDouble());
        } else if constexpr (std::is_same_v<T, int>) {
            SE_LIKELY_IF(isDouble()) {
                const double d = storage.d;
                SE_UNLIKELY_IF(std::isnan(d)) {
                    return 0;
                }
                return static_cast<int>(d);
            }
            return static_cast<int>(asDouble());
        } else if constexpr (std::is_same_v<T, bool>) {
            SE_LIKELY_IF(isBoolean()) {
                return storage.b;
            }
            return asBoolean();
        } else if constexpr (std::is_same_v<T, std::string>) {
            SE_LIKELY_IF(isString()) {
                return StringPool::get(storage.stringId);
            }
            return asString();
        } else if constexpr (std::is_same_v<T, Color>) {
            return asColor();
        } else {
            static_assert(!sizeof(T), "Value::get<T>() has no implementation for this T");
        }
    }

    size_t utf16Length() const;
    std::string utf16CharAt(size_t index) const;
    Value utf16CharAtValue(size_t index) const;

    SE_FORCEINLINE const std::string *tryGetStringRef() const {
        if (isString()) return &StringPool::get(storage.stringId);
        return nullptr;
    }

    SE_FORCEINLINE std::shared_ptr<const std::string> getStringPtr() const {
        if (isString()) return std::make_shared<std::string>(StringPool::get(storage.stringId));
        return std::make_shared<std::string>(asString());
    }

    SE_FORCEINLINE Value operator+(const Value &other) const {
        return Value(get<double>() + other.get<double>());
    }

    SE_FORCEINLINE Value operator-(const Value &other) const {
        return Value(get<double>() - other.get<double>());
    }

    SE_FORCEINLINE Value operator*(const Value &other) const {
        return Value(get<double>() * other.get<double>());
    }

    SE_FORCEINLINE Value operator/(const Value &other) const {
        const double a = isNumeric() ? get<double>() : 0.0;
        const double b = other.isNumeric() ? other.get<double>() : 0.0;
        return Value(a / b);
    }

    // Comparison operators
    SE_FORCEINLINE bool operator==(const Value &other) const {
        SE_LIKELY_IF(tag == Tag::NUMBER && other.tag == Tag::NUMBER && !std::isnan(storage.d) && !std::isnan(other.storage.d)) {
            return storage.d == other.storage.d;
        }
        return equalsSlow(other);
    }
    bool operator<(const Value &other) const;
    bool operator>(const Value &other) const;

    inline bool strictEquals(const Value &other) const {
        if (tag != other.tag) return false;
        switch (tag) {
        case Tag::NUMBER:
            return (isNaN() && other.isNaN()) || storage.d == other.storage.d;
        case Tag::STRING_ID:
            return storage.stringId == other.storage.stringId;
        case Tag::BOOLEAN:
            return storage.b == other.storage.b;
        case Tag::COLOR:
            return storage.colorId == other.storage.colorId || ColorPool::get(storage.colorId) == ColorPool::get(other.storage.colorId);
        case Tag::UNDEFINED:
            return true;
        }
        return false;
    }

    // Used exclusively by the random block
    bool isScratchInt() const;

    static Value fromJson(const sejson::Value &jsonVal);
};
