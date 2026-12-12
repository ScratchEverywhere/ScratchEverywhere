#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

namespace sejson {

class Value;

namespace detail {
template <typename T>
struct always_false : std::false_type {};

inline size_t utf8SequenceLength(std::string_view in, size_t i) {
    const size_t n = in.size();
    const unsigned char c = static_cast<unsigned char>(in[i]);
    size_t len = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) len = 2;
    else if (c >= 0xE0 && c <= 0xEF) {
        len = 3;
        if (c == 0xE0) lo = 0xA0;
        if (c == 0xED) hi = 0x9F;
    } else if (c >= 0xF0 && c <= 0xF4) {
        len = 4;
        if (c == 0xF0) lo = 0x90;
        if (c == 0xF4) hi = 0x8F;
    } else return 0;
    if (i + len > n) return 0;
    for (size_t k = 1; k < len; k++) {
        const unsigned char cc = static_cast<unsigned char>(in[i + k]);
        if (k == 1 ? (cc < lo || cc > hi) : (cc & 0xC0) != 0x80) return 0;
    }
    return len;
}
} // namespace detail

inline std::string sanitizeUtf8(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        const size_t len = detail::utf8SequenceLength(in, i);
        if (len) {
            out.append(in.data() + i, len);
            i += len;
        } else {
            out += "\xEF\xBF\xBD";
            i++;
        }
    }
    return out;
}

class Value {
  public:
    class Iterator {
      public:
        Iterator() = default;
        Iterator(yyjson_val *v, size_t idx, size_t max) : cur_(v), idx_(idx), max_(max) {}
        Value operator*() const;
        Iterator &operator++() {
            if (++idx_ < max_) cur_ = unsafe_yyjson_get_next(cur_);
            return *this;
        }
        bool operator!=(const Iterator &o) const { return idx_ != o.idx_; }
        bool operator==(const Iterator &o) const { return idx_ == o.idx_; }

      private:
        yyjson_val *cur_ = nullptr;
        size_t idx_ = 0, max_ = 0;
    };

    struct Range {
        Iterator b, e;
        Iterator begin() const { return b; }
        Iterator end() const { return e; }
    };

    class ItemIterator {
      public:
        ItemIterator() = default;
        ItemIterator(yyjson_val *k, size_t idx, size_t max, bool array = false) : k_(k), idx_(idx), max_(max), arr_(array) {}
        std::pair<std::string_view, Value> operator*() const;
        ItemIterator &operator++() {
            if (++idx_ < max_) k_ = arr_ ? unsafe_yyjson_get_next(k_) : unsafe_yyjson_get_next(unsafe_yyjson_get_next(k_));
            return *this;
        }
        bool operator!=(const ItemIterator &o) const { return idx_ != o.idx_; }

      private:
        yyjson_val *k_ = nullptr;
        size_t idx_ = 0, max_ = 0;
        bool arr_ = false;
    };

    struct ItemRange {
        ItemIterator b, e;
        ItemIterator begin() const { return b; }
        ItemIterator end() const { return e; }
    };

    Value() = default;
    explicit Value(yyjson_val *v) : v_(v) {}

    yyjson_val *raw() const { return v_; }

    bool is_null() const { return !v_ || yyjson_is_null(v_); }
    bool is_object() const { return yyjson_is_obj(v_); }
    bool is_array() const { return yyjson_is_arr(v_); }
    bool is_string() const { return yyjson_is_str(v_); }
    bool is_boolean() const { return yyjson_is_bool(v_); }
    bool is_number() const { return yyjson_is_num(v_); }
    bool is_number_integer() const { return yyjson_is_int(v_); }
    bool is_number_float() const { return yyjson_is_real(v_); }
    bool is_structured() const { return is_object() || is_array(); }
    bool missing() const { return v_ == nullptr; }
    explicit operator bool() const { return v_ != nullptr; }

    size_t size() const {
        if (yyjson_is_arr(v_)) return yyjson_arr_size(v_);
        if (yyjson_is_obj(v_)) return yyjson_obj_size(v_);
        return v_ ? 1 : 0;
    }
    bool empty() const {
        if (is_structured()) return size() == 0;
        return is_null();
    }

    bool contains(std::string_view key) const { return yyjson_is_obj(v_) && yyjson_obj_getn(v_, key.data(), key.size()) != nullptr; }

    Value operator[](std::string_view key) const { return Value(yyjson_is_obj(v_) ? yyjson_obj_getn(v_, key.data(), key.size()) : nullptr); }
    Value operator[](const char *key) const { return (*this)[std::string_view(key)]; }
    Value operator[](const std::string &key) const { return (*this)[std::string_view(key)]; }
    Value operator[](size_t idx) const { return Value(yyjson_is_arr(v_) ? yyjson_arr_get(v_, idx) : nullptr); }
    Value operator[](int idx) const { return idx < 0 ? Value() : (*this)[static_cast<size_t>(idx)]; }
    Value at(std::string_view key) const { return (*this)[key]; }
    Value at(size_t idx) const { return (*this)[idx]; }

    operator std::string() const { return std::string(str()); }

    std::string_view str() const { return yyjson_is_str(v_) ? std::string_view(yyjson_get_str(v_), yyjson_get_len(v_)) : std::string_view(); }

    double number(double fallback = 0.0) const { return yyjson_is_num(v_) ? yyjson_get_num(v_) : fallback; }
    int64_t integer(int64_t fallback = 0) const {
        if (yyjson_is_sint(v_)) return yyjson_get_sint(v_);
        if (yyjson_is_uint(v_)) return static_cast<int64_t>(yyjson_get_uint(v_));
        if (yyjson_is_real(v_)) return static_cast<int64_t>(yyjson_get_real(v_));
        return fallback;
    }
    bool boolean(bool fallback = false) const { return yyjson_is_bool(v_) ? yyjson_get_bool(v_) : fallback; }

    template <typename T>
    T get() const {
        if constexpr (std::is_same_v<T, std::string>) return std::string(str());
        else if constexpr (std::is_same_v<T, std::string_view>) return str();
        else if constexpr (std::is_same_v<T, bool>) return boolean();
        else if constexpr (std::is_integral_v<T>) return static_cast<T>(integer());
        else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(number());
        else static_assert(detail::always_false<T>::value, "json::Value::get<T>: unsupported type");
    }

    template <typename T>
    T value(std::string_view key, const T &fallback) const {
        const Value v = (*this)[key];
        if (!v) return fallback;
        if constexpr (std::is_same_v<T, std::string>) return v.is_string() ? v.get<std::string>() : fallback;
        else if constexpr (std::is_same_v<T, bool>) return v.is_boolean() ? v.get<bool>() : fallback;
        else return v.is_number() ? v.get<T>() : fallback;
    }
    std::string value(std::string_view key, const char *fallback) const { return value<std::string>(key, std::string(fallback)); }

    Iterator begin() const { return Iterator(yyjson_is_arr(v_) ? yyjson_arr_get_first(v_) : nullptr, 0, yyjson_is_arr(v_) ? yyjson_arr_size(v_) : 0); }
    Iterator end() const {
        const size_t n = yyjson_is_arr(v_) ? yyjson_arr_size(v_) : 0;
        return Iterator(nullptr, n, n);
    }

    ItemRange items() const {
        const bool arr = yyjson_is_arr(v_);
        const size_t n = arr ? yyjson_arr_size(v_) : yyjson_is_obj(v_) ? yyjson_obj_size(v_)
                                                                       : 0;
        return {ItemIterator(n ? unsafe_yyjson_get_first(v_) : nullptr, 0, n, arr), ItemIterator(nullptr, n, n, arr)};
    }

    std::vector<std::string> strings() const {
        std::vector<std::string> out;
        out.reserve(size());
        for (const Value e : *this)
            if (e.is_string()) out.emplace_back(e.str());
        return out;
    }

    std::string dump(int indent = 0) const;

  private:
    yyjson_val *v_ = nullptr;
};

inline Value Value::Iterator::operator*() const { return Value(cur_); }
inline std::pair<std::string_view, Value> Value::ItemIterator::operator*() const {
    if (arr_) return {std::string_view(), Value(k_)};
    return {std::string_view(yyjson_get_str(k_), yyjson_get_len(k_)), Value(unsafe_yyjson_get_next(k_))};
}

class Index {
  public:
    Index() = default;
    explicit Index(const Value &object) : object_(object) {
        map_.reserve(object.size());
        for (const auto &[key, value] : object.items())
            map_.emplace(key, value);
    }
    bool contains(std::string_view key) const { return map_.find(key) != map_.end(); }
    Value operator[](std::string_view key) const {
        const auto it = map_.find(key);
        return it == map_.end() ? Value() : it->second;
    }
    Value operator[](const std::string &key) const { return (*this)[std::string_view(key)]; }
    Value operator[](const char *key) const { return (*this)[std::string_view(key)]; }
    size_t size() const { return map_.size(); }
    bool empty() const { return map_.empty(); }
    const Value &object() const { return object_; }

  private:
    Value object_;
    std::unordered_map<std::string_view, Value> map_;
};

class Doc {
  public:
    Doc() = default;
    Doc(Doc &&o) noexcept : doc_(std::exchange(o.doc_, nullptr)) {}
    Doc &operator=(Doc &&o) noexcept {
        if (this != &o) {
            reset();
            doc_ = std::exchange(o.doc_, nullptr);
        }
        return *this;
    }
    Doc(const Doc &) = delete;
    Doc &operator=(const Doc &) = delete;
    ~Doc() { reset(); }

    static Doc parse(const char *data, size_t len, yyjson_read_flag flags = YYJSON_READ_ALLOW_INF_AND_NAN) {
        Doc d;
        if (data) d.doc_ = yyjson_read(data, len, flags);
        return d;
    }
    static Doc parse(std::string_view text, yyjson_read_flag flags = YYJSON_READ_ALLOW_INF_AND_NAN) { return parse(text.data(), text.size(), flags); }
    static Doc parseFile(const std::string &path, yyjson_read_flag flags = YYJSON_READ_ALLOW_INF_AND_NAN) {
        Doc d;
        d.doc_ = yyjson_read_file(path.c_str(), flags, nullptr, nullptr);
        return d;
    }

    explicit operator bool() const { return doc_ != nullptr; }
    bool valid() const { return doc_ != nullptr; }
    Value root() const { return Value(doc_ ? yyjson_doc_get_root(doc_) : nullptr); }
    Value operator*() const { return root(); }

  private:
    void reset() {
        if (doc_) yyjson_doc_free(doc_);
        doc_ = nullptr;
    }
    yyjson_doc *doc_ = nullptr;
};

class Init {
  public:
    template <typename T, std::enable_if_t<std::is_arithmetic_v<T>, int> = 0>
    Init(T n) {
        if constexpr (std::is_same_v<T, bool>) v_ = n;
        else if constexpr (std::is_floating_point_v<T>) v_ = static_cast<double>(n);
        else if constexpr (std::is_signed_v<T>) v_ = static_cast<int64_t>(n);
        else v_ = static_cast<uint64_t>(n);
    }
    Init(const char *s) : v_(std::string(s)) {}
    Init(const std::string &s) : v_(s) {}
    Init(std::string_view s) : v_(std::string(s)) {}
    const std::variant<bool, int64_t, uint64_t, double, std::string> &value() const { return v_; }

  private:
    std::variant<bool, int64_t, uint64_t, double, std::string> v_;
};

using InitList = std::initializer_list<std::pair<std::string_view, Init>>;

class Mut {
  public:
    Mut() : doc_(newDoc()), v_(yyjson_mut_null(doc_.get())) { yyjson_mut_doc_set_root(doc_.get(), v_); }

    static Mut object(InitList members) {
        Mut m = object();
        m.set(members);
        return m;
    }
    static Mut object() {
        Mut m(newDoc());
        m.v_ = yyjson_mut_obj(m.doc_.get());
        yyjson_mut_doc_set_root(m.doc_.get(), m.v_);
        return m;
    }
    static Mut array() {
        Mut m(newDoc());
        m.v_ = yyjson_mut_arr(m.doc_.get());
        yyjson_mut_doc_set_root(m.doc_.get(), m.v_);
        return m;
    }
    static Mut fromString(std::string_view s) {
        Mut m(newDoc());
        m.v_ = newString(m.doc_.get(), s);
        yyjson_mut_doc_set_root(m.doc_.get(), m.v_);
        return m;
    }
    static Mut from(const Value &src) {
        Mut m(newDoc());
        m.v_ = src ? yyjson_val_mut_copy(m.doc_.get(), src.raw()) : yyjson_mut_null(m.doc_.get());
        yyjson_mut_doc_set_root(m.doc_.get(), m.v_);
        return m;
    }
    static Mut parse(std::string_view text) {
        Doc d = Doc::parse(text);
        Mut m = d ? from(d.root()) : Mut();
        m.discarded_ = !d;
        return m;
    }
    static Mut parseFile(const std::string &path) {
        Doc d = Doc::parseFile(path);
        Mut m = d ? from(d.root()) : Mut();
        m.discarded_ = !d;
        return m;
    }

    Mut clone() const {
        Mut m(newDoc());
        m.v_ = yyjson_mut_val_mut_copy(m.doc_.get(), v_);
        yyjson_mut_doc_set_root(m.doc_.get(), m.v_);
        return m;
    }

    bool is_discarded() const { return discarded_; }

    bool is_null() const { return yyjson_mut_is_null(v_); }
    bool is_object() const { return yyjson_mut_is_obj(v_); }
    bool is_array() const { return yyjson_mut_is_arr(v_); }
    bool is_string() const { return yyjson_mut_is_str(v_); }
    bool is_boolean() const { return yyjson_mut_is_bool(v_); }
    bool is_number() const { return yyjson_mut_is_num(v_); }
    bool is_number_integer() const { return yyjson_mut_is_int(v_); }
    bool is_number_float() const { return yyjson_mut_is_real(v_); }

    size_t size() const {
        if (is_array()) return yyjson_mut_arr_size(v_);
        if (is_object()) return yyjson_mut_obj_size(v_);
        return is_null() ? 0 : 1;
    }
    bool empty() const { return size() == 0; }

    bool contains(std::string_view key) const { return is_object() && yyjson_mut_obj_getn(v_, key.data(), key.size()) != nullptr; }

    Mut find(std::string_view key) const { return Mut(doc_, is_object() ? yyjson_mut_obj_getn(v_, key.data(), key.size()) : nullptr); }
    bool missing() const { return v_ == nullptr; }

    Mut operator[](std::string_view key) {
        if (is_null()) become(yyjson_mut_obj(doc_.get()));
        if (!is_object()) return Mut(doc_, yyjson_mut_null(doc_.get()));
        yyjson_mut_val *found = yyjson_mut_obj_getn(v_, key.data(), key.size());
        if (!found) {
            yyjson_mut_val *k = newString(doc_.get(), key);
            found = yyjson_mut_null(doc_.get());
            yyjson_mut_obj_add(v_, k, found);
        }
        return Mut(doc_, found);
    }
    Mut operator[](const char *key) { return (*this)[std::string_view(key)]; }
    Mut operator[](const std::string &key) { return (*this)[std::string_view(key)]; }
    Mut operator[](size_t idx) {
        if (!is_array()) return Mut(doc_, yyjson_mut_null(doc_.get()));
        yyjson_mut_val *e = yyjson_mut_arr_get(v_, idx);
        return Mut(doc_, e ? e : yyjson_mut_null(doc_.get()));
    }
    Mut operator[](std::string_view key) const { return find(key); }
    Mut operator[](const char *key) const { return find(key); }
    Mut operator[](const std::string &key) const { return find(key); }

    Mut &operator=(bool b) { return assign(yyjson_mut_bool(doc_.get(), b)); }
    Mut &operator=(const char *s) { return assign(newString(doc_.get(), s)); }
    Mut &operator=(const std::string &s) { return assign(newString(doc_.get(), s)); }
    Mut &operator=(std::string_view s) { return assign(newString(doc_.get(), s)); }
    template <typename T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
    Mut &operator=(T n) {
        if constexpr (std::is_floating_point_v<T>) return assign(std::isfinite(n) ? yyjson_mut_real(doc_.get(), static_cast<double>(n)) : yyjson_mut_null(doc_.get()));
        else if constexpr (std::is_signed_v<T>) return assign(yyjson_mut_sint(doc_.get(), static_cast<int64_t>(n)));
        else return assign(yyjson_mut_uint(doc_.get(), static_cast<uint64_t>(n)));
    }
    Mut &operator=(const Mut &other) {
        if (this == &other) return *this;
        if (!doc_) {
            doc_ = other.doc_;
            v_ = other.v_;
            return *this;
        }
        if (other.doc_ == doc_ && other.v_ == v_) return *this;
        return assign(yyjson_mut_val_mut_copy(doc_.get(), other.v_));
    }
    Mut(const Mut &) = default;
    Mut(Mut &&) = default;
    Mut &operator=(const Value &src) { return assign(src ? yyjson_val_mut_copy(doc_.get(), src.raw()) : yyjson_mut_null(doc_.get())); }

    template <typename T>
    void push_back(const T &item) {
        if (is_null()) become(yyjson_mut_arr(doc_.get()));
        if (!is_array()) return;
        Mut tmp(doc_, yyjson_mut_null(doc_.get()));
        tmp = item;
        yyjson_mut_arr_append(v_, tmp.v_);
    }
    void set(InitList members) {
        for (const auto &[key, init] : members) {
            Mut slot = (*this)[key];
            std::visit([&slot](const auto &v) { slot = v; }, init.value());
        }
    }
    Mut push_object(InitList members) {
        Mut o = push_object();
        o.set(members);
        return o;
    }
    Mut push_object() {
        if (is_null()) become(yyjson_mut_arr(doc_.get()));
        yyjson_mut_val *o = yyjson_mut_obj(doc_.get());
        if (is_array()) yyjson_mut_arr_append(v_, o);
        return Mut(doc_, o);
    }
    Mut push_array() {
        if (is_null()) become(yyjson_mut_arr(doc_.get()));
        yyjson_mut_val *o = yyjson_mut_arr(doc_.get());
        if (is_array()) yyjson_mut_arr_append(v_, o);
        return Mut(doc_, o);
    }
    Mut &set_object() { return assign(yyjson_mut_obj(doc_.get())); }
    Mut &set_array() { return assign(yyjson_mut_arr(doc_.get())); }
    void erase(std::string_view key) {
        if (is_object()) yyjson_mut_obj_remove_keyn(v_, key.data(), key.size());
    }

    std::string_view str() const { return is_string() ? std::string_view(yyjson_mut_get_str(v_), yyjson_mut_get_len(v_)) : std::string_view(); }
    template <typename T>
    T get() const {
        if constexpr (std::is_same_v<T, std::string>) return std::string(str());
        else if constexpr (std::is_same_v<T, std::string_view>) return str();
        else if constexpr (std::is_same_v<T, bool>) return yyjson_mut_is_bool(v_) ? yyjson_mut_get_bool(v_) : false;
        else if constexpr (std::is_integral_v<T>) return static_cast<T>(yyjson_mut_is_real(v_) ? static_cast<int64_t>(yyjson_mut_get_real(v_)) : yyjson_mut_is_uint(v_) ? static_cast<int64_t>(yyjson_mut_get_uint(v_))
                                                                                                                                             : yyjson_mut_is_sint(v_)   ? yyjson_mut_get_sint(v_)
                                                                                                                                                                        : 0);
        else if constexpr (std::is_floating_point_v<T>) return static_cast<T>(yyjson_mut_is_num(v_) ? yyjson_mut_get_num(v_) : 0.0);
        else static_assert(detail::always_false<T>::value, "sejson::Mut::get<T>: unsupported type");
    }
    template <typename T>
    T value(std::string_view key, const T &fallback) const {
        const Mut v = find(key);
        if (v.missing()) return fallback;
        if constexpr (std::is_same_v<T, std::string>) return v.is_string() ? v.get<std::string>() : fallback;
        else if constexpr (std::is_same_v<T, bool>) return v.is_boolean() ? v.get<bool>() : fallback;
        else return v.is_number() ? v.get<T>() : fallback;
    }
    std::string value(std::string_view key, const char *fallback) const { return value<std::string>(key, std::string(fallback)); }

    std::string dump(int indent = 0) const;

  private:
    Mut(std::shared_ptr<yyjson_mut_doc> d) : doc_(std::move(d)) {}
    Mut(std::shared_ptr<yyjson_mut_doc> d, yyjson_mut_val *v) : doc_(std::move(d)), v_(v) {}
    static yyjson_mut_val *newString(yyjson_mut_doc *doc, std::string_view s) {
        for (size_t i = 0; i < s.size();) {
            const size_t len = detail::utf8SequenceLength(s, i);
            if (!len) {
                const std::string clean = sanitizeUtf8(s);
                return yyjson_mut_strncpy(doc, clean.data(), clean.size());
            }
            i += len;
        }
        return yyjson_mut_strncpy(doc, s.data(), s.size());
    }
    static std::shared_ptr<yyjson_mut_doc> newDoc() { return std::shared_ptr<yyjson_mut_doc>(yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free); }

    Mut &assign(yyjson_mut_val *fresh) {
        if (!v_) return *this;
        yyjson_mut_val *next = v_->next;
        *v_ = *fresh;
        v_->next = next;
        return *this;
    }
    void become(yyjson_mut_val *fresh) { assign(fresh); }

    std::shared_ptr<yyjson_mut_doc> doc_;
    yyjson_mut_val *v_ = nullptr;
    bool discarded_ = false;
};

inline yyjson_write_flag writeFlags(int indent) {
    if (indent <= 0) return YYJSON_WRITE_ALLOW_INF_AND_NAN;
    return (indent == 2 ? YYJSON_WRITE_PRETTY_TWO_SPACES : YYJSON_WRITE_PRETTY) | YYJSON_WRITE_ALLOW_INF_AND_NAN;
}

inline std::string Value::dump(int indent) const {
    if (!v_) return "null";
    size_t len = 0;
    char *s = yyjson_val_write(v_, writeFlags(indent), &len);
    if (!s) return "null";
    std::string out(s, len);
    free(s);
    return out;
}

inline std::string Mut::dump(int indent) const {
    size_t len = 0;
    char *s = yyjson_mut_val_write(v_, writeFlags(indent), &len);
    if (!s) return "null";
    std::string out(s, len);
    free(s);
    return out;
}

} // namespace sejson
