#include "math.hpp"
#include "log.hpp"
#include "lower_case_table.hpp"
#include "nonstd/expected.hpp"
#include "renderer.hpp"
#include <algorithm>
#include <cerrno>
#include <cfloat>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iterator>
#include <limits>
#include <math.h>
#include <memory>
#include <os.hpp>
#include <random>
#include <se_json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#ifdef RENDERER_CITRO2D
#include <citro2d.h>
#endif
#ifdef RENDERER_GL2D
#include <nds.h>
#endif

int Math::color(int r, int g, int b, int a) {
    r = std::clamp(r, 0, 255);
    g = std::clamp(g, 0, 255);
    b = std::clamp(b, 0, 255);
    a = std::clamp(a, 0, 255);

    switch (Render::currentRenderer) {
#ifdef RENDERER_GL2D
    case Renderers::GL2D: {
        int r5 = r >> 3;
        int g5 = g >> 3;
        int b5 = b >> 3;
        return RGB15(r5, g5, b5);
    }
#endif
#ifdef RENDERER_CITRO2D
    case Renderers::Citro2D: {
        return C2D_Color32(r, g, b, a);
    }
#endif
    case Renderers::SDL1:
    case Renderers::SDL2:
    case Renderers::VFlash:
    case Renderers::SDL3:
    case Renderers::GX2:
    case Renderers::Xbox:
    case Renderers::Xbox360:
    case Renderers::OpenGL:
    case Renderers::OpenGLCore:
    case Renderers::GDI:
    case Renderers::D3D9:
    case Renderers::Metal:
    case Renderers::Playdate:
        return (r << 24) |
               (g << 16) |
               (b << 8) |
               a;
    case Renderers::Headless:
    case Renderers::Flatland:
        break;
    default: {
        Log::logCritical("Looks like someone forgot to add their new renderer to Math::color... :grin:", true);
        break;
    }
    }
    return 0;
}

namespace {
std::pair<uint32_t, size_t> decodeUtf8At(std::string_view str, size_t pos) {
    unsigned char c0 = static_cast<unsigned char>(str[pos]);
    if (c0 < 0x80) return {c0, 1};
    size_t len;
    uint32_t cp;
    if ((c0 & 0xE0) == 0xC0) {
        len = 2;
        cp = c0 & 0x1F;
    } else if ((c0 & 0xF0) == 0xE0) {
        len = 3;
        cp = c0 & 0x0F;
    } else if ((c0 & 0xF8) == 0xF0) {
        len = 4;
        cp = c0 & 0x07;
    } else return {c0, 1};
    if (pos + len > str.size()) return {c0, 1};
    for (size_t i = 1; i < len; i++) {
        unsigned char c = static_cast<unsigned char>(str[pos + i]);
        if ((c & 0xC0) != 0x80) return {c0, 1};
        cp = (cp << 6) | (c & 0x3F);
    }
    return {cp, len};
}

bool isJsWhitespaceCodepoint(uint32_t cp) {
    switch (cp) {
    case 0x09:
    case 0x0A:
    case 0x0B:
    case 0x0C:
    case 0x0D:
    case 0x20:
    case 0xA0:
    case 0x1680:
    case 0x2000:
    case 0x2001:
    case 0x2002:
    case 0x2003:
    case 0x2004:
    case 0x2005:
    case 0x2006:
    case 0x2007:
    case 0x2008:
    case 0x2009:
    case 0x200A:
    case 0x2028:
    case 0x2029:
    case 0x202F:
    case 0x205F:
    case 0x3000:
    case 0xFEFF:
        return true;
    default:
        return false;
    }
}
} // namespace

nonstd::expected<double, std::string> Math::parseNumber(std::string_view str) {
    // Trim whitespace
    while (!str.empty()) {
        auto [cp, len] = decodeUtf8At(str, 0);
        if (!isJsWhitespaceCodepoint(cp)) break;
        str.remove_prefix(len);
    }
    while (!str.empty()) {
        size_t start = str.size() - 1;
        while (start > 0 && (static_cast<unsigned char>(str[start]) & 0xC0) == 0x80)
            start--;
        auto [cp, len] = decodeUtf8At(str, start);
        if (start + len != str.size() || !isJsWhitespaceCodepoint(cp)) break;
        str.remove_suffix(len);
    }

    if (str.empty()) return nonstd::make_unexpected("Invalid Argument");

    if (str == "Infinity" || str == "+Infinity") {
        return std::numeric_limits<double>::infinity();
    } else if (str == "-Infinity") {
        return -std::numeric_limits<double>::infinity();
    }

    {
        const char *data = str.data();
        const size_t length = str.size();
        const auto load = [data](size_t at) {
            uint64_t word;
            std::memcpy(&word, data + at, sizeof word);
            return word;
        };
        const auto eightDigits = [](uint64_t word) {
            return (word & 0xF0F0F0F0F0F0F0F0ULL) == 0x3030303030303030ULL && ((word + 0x0606060606060606ULL) & 0xF0F0F0F0F0F0F0F0ULL) == 0x3030303030303030ULL;
        };
        size_t first = 0;
        while (first + 8 <= length && load(first) == 0x3030303030303030ULL)
            first += 8;
        while (first < length && data[first] == '0')
            first++;
        size_t end = first;
        while (end + 8 <= length && eightDigits(load(end)))
            end += 8;
        while (end < length && static_cast<unsigned>(static_cast<unsigned char>(data[end]) - '0') <= 9u)
            end++;
        if (end == length) {
            const size_t significant = length - first;
            if (significant == 0) return 0.0;
            if (significant <= 19) {
                uint64_t value = 0;
                for (size_t i = first; i < length; i++)
                    value = value * 10 + static_cast<uint64_t>(data[i] - '0');
                return static_cast<double>(value);
            }
            if (significant >= 310) return std::numeric_limits<double>::infinity();
#if defined(__cpp_lib_to_chars) && (__cpp_lib_to_chars >= 201611L)
            uint64_t leading = 0;
            for (size_t i = first; i < first + 19; i++)
                leading = leading * 10 + static_cast<uint64_t>(data[i] - '0');
            const auto scaled = [exponent = significant - 19](uint64_t digits, double &out) {
                char text[32];
                char *at = std::to_chars(text, text + sizeof text, digits).ptr;
                *at++ = 'e';
                at = std::to_chars(at, text + sizeof text, exponent).ptr;
                return std::from_chars(text, at, out).ec == std::errc();
            };
            double below, above;
            if (scaled(leading, below) && scaled(leading + 1, above) && below == above) return below;
#endif
        } else {
            const char next = data[end];
            const bool sign = end == 0 && (next == '+' || next == '-');
            const bool prefix = end == 1 && data[0] == '0' && (next == 'x' || next == 'X' || next == 'b' || next == 'B' || next == 'o' || next == 'O');
            if (next != '.' && next != 'e' && next != 'E' && !sign && !prefix) return nonstd::make_unexpected("Invalid Argument");
        }
    }

    uint8_t base = 0;
    if (str.size() >= 2 && str[0] == '0') {
        char second = str[1];
        if (second == 'x' || second == 'X') base = 16;
        else if (second == 'b' || second == 'B') base = 2;
        else if (second == 'o' || second == 'O') base = 8;
        if (base != 0) str.remove_prefix(2);
    }

    if (base != 0) {
        if (str.empty()) return nonstd::make_unexpected("Invalid Argument");
        double conversion = 0;
        for (char c : str) {
            int digit;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else return nonstd::make_unexpected("Invalid Argument");

            if (digit >= base) return nonstd::make_unexpected("Invalid Argument");
            conversion = conversion * base + digit;
        }
        return conversion;
    }

    size_t e_pos = std::string_view::npos;
    for (size_t i = 0; i < str.size(); i++) {
        if (str[i] == 'x' || str[i] == 'X') return nonstd::make_unexpected("Invalid Argument");
        if (e_pos == std::string_view::npos && (str[i] == 'e' || str[i] == 'E')) e_pos = i;
    }
    if (e_pos != std::string_view::npos) {
        if (str.find('.', e_pos + 1) != std::string_view::npos) {
            return nonstd::make_unexpected("Invalid Argument");
        }
    }

    if (!str.empty() && str.front() == '+') {
        str.remove_prefix(1);
        if (str.empty()) return nonstd::make_unexpected("Invalid Argument");
        if (str.front() != '.' && !(str.front() >= '0' && str.front() <= '9')) {
            return nonstd::make_unexpected("Invalid Argument");
        }
    }

    double conversion = 0;

#if defined(__cpp_lib_to_chars) && (__cpp_lib_to_chars >= 201611L)
    auto [ptr, ec] = std::from_chars(str.data(), str.data() + str.size(), conversion);

    if (ec == std::errc::invalid_argument || ptr != str.data() + str.size()) {
        return nonstd::make_unexpected("Invalid Argument");
    }

    if (ec == std::errc::result_out_of_range) {
        conversion = std::strtod(std::string(str).c_str(), nullptr);
    } else if (std::isinf(conversion) || std::isnan(conversion)) {
        return nonstd::make_unexpected("Invalid Argument");
    }
#else
    const std::string text(str);
    char *endptr = nullptr;
    errno = 0;
    conversion = std::strtod(text.c_str(), &endptr);

    if (endptr != text.c_str() + text.size()) {
        return nonstd::make_unexpected("Invalid Argument");
    }
    if ((std::isinf(conversion) || std::isnan(conversion)) && errno != ERANGE) {
        return nonstd::make_unexpected("Invalid Argument");
    }
#endif

    return conversion;
}

bool Math::isNumber(const std::string &str) {
    return parseNumber(str).has_value();
}

namespace {
void encodeUtf8(uint32_t cp, std::string &out) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

uint32_t lowerCaseFromTable(const LowerCaseTable::Range *begin, const LowerCaseTable::Range *end, uint32_t unit) {
    const auto *range = std::lower_bound(begin, end, unit, [](const LowerCaseTable::Range &r, uint32_t value) { return r.last < value; });
    if (range == end || unit < range->first || (unit - range->first) % range->step != 0) return unit;
    return (unit + range->offset) & 0xFFFF;
}

int caseClass(uint32_t cp) {
    if (cp >= 0x4000) return 0;
    const auto *next = std::upper_bound(std::begin(LowerCaseTable::caseClasses), std::end(LowerCaseTable::caseClasses), cp << 2 | 3);
    return next == std::begin(LowerCaseTable::caseClasses) ? 0 : next[-1] & 3;
}

bool isFinalSigma(std::string_view str, size_t pos, size_t len) {
    int before = 0;
    for (size_t at = pos; at > 0 && before != 1;) {
        at--;
        while (at > 0 && (static_cast<unsigned char>(str[at]) & 0xC0) == 0x80)
            at--;
        before = caseClass(decodeUtf8At(str, at).first);
        if (before == 0) return false;
    }
    if (before != 1) return false;
    for (size_t at = pos + len; at < str.size();) {
        const auto [cp, size] = decodeUtf8At(str, at);
        const int after = caseClass(cp);
        if (after != 2) return after == 0;
        at += size;
    }
    return true;
}

int lowerCaseCodepoint(std::string_view str, size_t pos, uint32_t cp, size_t len, uint32_t out[2]) {
    out[0] = cp;
    if (cp < 0x80) {
        if (cp >= 'A' && cp <= 'Z') out[0] = cp + 0x20;
    } else if (len == 1 || (cp >= 0x2D00 && cp < 0xA640)) {
    } else if (cp == 0x0130) { // LATIN CAPITAL LETTER I WITH DOT ABOVE -> "i" + COMBINING DOT ABOVE
        out[0] = 'i';
        out[1] = 0x0307;
        return 2;
    } else if (cp == 0x03A3) { // GREEK CAPITAL LETTER SIGMA
        out[0] = isFinalSigma(str, pos, len) ? 0x03C2 : 0x03C3;
    } else if (cp < 0x10000) {
        out[0] = lowerCaseFromTable(std::begin(LowerCaseTable::basic), std::end(LowerCaseTable::basic), cp);
    } else if (cp < 0x20000) {
        out[0] = 0x10000 | lowerCaseFromTable(std::begin(LowerCaseTable::supplementary), std::end(LowerCaseTable::supplementary), cp & 0xFFFF);
    }
    return 1;
}
} // namespace

namespace {
bool isAsciiOnly(std::string_view s) {
    unsigned char acc = 0;
    for (unsigned char c : s)
        acc |= c;
    return (acc & 0x80) == 0;
}

constexpr unsigned char asciiLowerChar(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}
} // namespace

std::string Math::toLowerCaseJs(std::string_view str) {
    if (isAsciiOnly(str)) {
        std::string result(str);
        for (char &c : result)
            c = static_cast<char>(asciiLowerChar(static_cast<unsigned char>(c)));
        return result;
    }

    std::string result;
    result.reserve(str.size());
    for (size_t pos = 0; pos < str.size();) {
        const auto [cp, len] = decodeUtf8At(str, pos);
        if (len == 1 && cp >= 0x80) {
            result += str[pos];
        } else {
            uint32_t out[2];
            const int n = lowerCaseCodepoint(str, pos, cp, len, out);
            for (int j = 0; j < n; j++)
                encodeUtf8(out[j], result);
        }
        pos += len;
    }
    return result;
}

namespace {
class LowerCaseCursor {
  public:
    explicit LowerCaseCursor(std::string_view s) : str(s) {}

    bool next(uint32_t &cp) {
        if (pendingIndex < pendingCount) {
            cp = pending[pendingIndex++];
            return true;
        }
        if (pos >= str.size()) return false;

        auto [curCp, len] = decodeUtf8At(str, pos);
        if (len == 1 && curCp >= 0x80) {
            pending[0] = curCp;
            pendingCount = 1;
        } else {
            pendingCount = lowerCaseCodepoint(str, pos, curCp, len, pending);
            if (pendingCount == 1 && pending[0] >= 0x10000) {
                uint32_t astral = pending[0] - 0x10000;
                pending[0] = 0xD800 + (astral >> 10);
                pending[1] = 0xDC00 + (astral & 0x3FF);
                pendingCount = 2;
            }
        }
        pendingIndex = 1;
        pos += len;
        cp = pending[0];
        return true;
    }

  private:
    std::string_view str;
    size_t pos = 0;
    uint32_t pending[2] = {0, 0};
    int pendingCount = 0;
    int pendingIndex = 0;
};
} // namespace

namespace {
constexpr unsigned char asciiLower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}
} // namespace

bool Math::caseInsensitiveEqual(std::string_view a, std::string_view b) {
    {
        const size_t n = std::min(a.size(), b.size());
        size_t i = 0;
        for (; i < n; i++) {
            const unsigned char x = static_cast<unsigned char>(a[i]), y = static_cast<unsigned char>(b[i]);
            if ((x | y) & 0x80) break;
            if (x != y && asciiLower(x) != asciiLower(y)) return false;
        }
        if (i == n) return a.size() == b.size();
    }

    LowerCaseCursor ca(a), cb(b);
    uint32_t cpA, cpB;
    for (;;) {
        bool hasA = ca.next(cpA);
        bool hasB = cb.next(cpB);
        if (hasA != hasB) return false;
        if (!hasA) return true;
        if (cpA != cpB) return false;
    }
}

uint32_t Math::foldedKey(std::string_view str) {
    constexpr size_t limit = 32;
    uint32_t hash = 2166136261u, packed = 0, first = 0;
    size_t count = 0;
    bool exact = true;
    const auto add = [&](uint32_t unit) {
        if (count == 0) first = unit;
        if (count < 4 && unit != 0 && unit < 0x80) packed |= unit << (7 * count);
        else exact = false;
        hash = (hash ^ unit) * 16777619u;
        count++;
    };
    bool ascii = true;
    for (size_t i = 0; i < str.size() && i < limit; i++) {
        const unsigned char c = static_cast<unsigned char>(str[i]);
        if (c >= 0x80) {
            ascii = false;
            break;
        }
        add(asciiLower(c));
    }
    if (!ascii) {
        hash = 2166136261u;
        packed = 0;
        count = 0;
        exact = true;
        LowerCaseCursor cursor(str);
        for (uint32_t unit; count < limit && cursor.next(unit);)
            add(unit);
    }
    const uint32_t flags = keyText | (first > '9' ? keyAfterNumbers : 0);
    if (exact) return (packed << 4) | flags | keyExact;
    return ((hash ^ (hash >> 15)) << 4) | flags;
}

uint32_t Math::textKey(std::string_view str) {
    const uint32_t key = foldedKey(str);
    if (str.empty()) return key;
    const unsigned char c = static_cast<unsigned char>(str.front());
    const bool mayBeNumber = (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.' || c == 'I' || c >= 0x80 || c <= ' ';
    return mayBeNumber && parseNumber(str).has_value() ? key | keyNumeric : key;
}

bool Math::caseInsensitiveLess(std::string_view a, std::string_view b) {
    {
        const size_t n = std::min(a.size(), b.size());
        size_t i = 0;
        for (; i < n; i++) {
            const unsigned char x = static_cast<unsigned char>(a[i]), y = static_cast<unsigned char>(b[i]);
            if ((x | y) & 0x80) break;
            const unsigned char lx = asciiLower(x), ly = asciiLower(y);
            if (lx != ly) return lx < ly;
        }
        if (i == n) return a.size() < b.size();
    }

    LowerCaseCursor ca(a), cb(b);
    uint32_t cpA, cpB;
    for (;;) {
        bool hasA = ca.next(cpA);
        bool hasB = cb.next(cpB);
        if (!hasA || !hasB) return !hasA && hasB;
        if (cpA != cpB) return cpA < cpB;
    }
}

namespace {
size_t utf16UnitByteLen(std::string_view str, size_t pos) {
    unsigned char c0 = static_cast<unsigned char>(str[pos]);
    auto isContinuation = [&](size_t i) {
        return i < str.size() && (static_cast<unsigned char>(str[i]) & 0xC0) == 0x80;
    };
    if (c0 < 0x80) return 1;
    if ((c0 & 0xE0) == 0xC0 && isContinuation(pos + 1)) return 2;
    if ((c0 & 0xF0) == 0xE0 && isContinuation(pos + 1) && isContinuation(pos + 2)) return 3;
    return (pos + 1 < str.size()) ? 2 : 1;
}
} // namespace

size_t Math::utf16Length(std::string_view str) {
    size_t units = 0;
    size_t pos = 0;
    while (pos < str.size()) {
        pos += utf16UnitByteLen(str, pos);
        units++;
    }
    return units;
}

std::string Math::utf16UnitAt(std::string_view str, size_t pos, size_t length) {
    size_t lead = std::string_view::npos;
    if (pos + 3 < str.size() && (str[pos] & 0xF8) == 0xF0) lead = pos;
    else if (pos >= 2 && pos + 1 < str.size() && (str[pos] & 0xC0) == 0x80 && (str[pos - 2] & 0xF8) == 0xF0) lead = pos - 2;
    if (lead == std::string_view::npos) return std::string(str.substr(pos, length));

    const uint32_t astral = decodeUtf8At(str, lead).first - 0x10000;
    const uint32_t unit = lead == pos ? 0xD800 + (astral >> 10) : 0xDC00 + (astral & 0x3FF);
    return {static_cast<char>(0xE0 | (unit >> 12)), static_cast<char>(0x80 | ((unit >> 6) & 0x3F)), static_cast<char>(0x80 | (unit & 0x3F))};
}

std::string Math::utf16CharAt(std::string_view str, size_t index) {
    size_t unit = 0;
    size_t pos = 0;
    while (pos < str.size()) {
        size_t len = utf16UnitByteLen(str, pos);
        if (unit == index) return utf16UnitAt(str, pos, len);
        unit++;
        pos += len;
    }
    return "";
}

std::vector<uint32_t> Math::utf16Index(std::string_view str) {
    std::vector<uint32_t> offsets;
    size_t pos = 0;
    while (pos < str.size()) {
        offsets.push_back(static_cast<uint32_t>(pos));
        pos += utf16UnitByteLen(str, pos);
    }
    offsets.push_back(static_cast<uint32_t>(pos));
    return offsets;
}

namespace {
constexpr size_t utf16IndexCacheLimit = 256;
std::unordered_map<std::shared_ptr<const std::string>, std::vector<uint32_t>> utf16IndexCache;

const std::vector<uint32_t> &getOrBuildUtf16Index(const std::shared_ptr<const std::string> &str) {
    auto it = utf16IndexCache.find(str);
    if (it != utf16IndexCache.end()) return it->second;

    std::vector<uint32_t> offsets;
    size_t pos = 0;
    while (pos < str->size()) {
        offsets.push_back(static_cast<uint32_t>(pos));
        pos += utf16UnitByteLen(*str, pos);
    }
    offsets.push_back(static_cast<uint32_t>(pos));

    if (utf16IndexCache.size() >= utf16IndexCacheLimit) utf16IndexCache.clear();
    return utf16IndexCache.emplace(str, std::move(offsets)).first->second;
}
} // namespace

size_t Math::utf16Length(const std::shared_ptr<const std::string> &str) {
    if (!str) return 0;
    const std::vector<uint32_t> &offsets = getOrBuildUtf16Index(str);
    return offsets.empty() ? 0 : offsets.size() - 1;
}

std::string Math::utf16CharAt(const std::shared_ptr<const std::string> &str, size_t utf16Index) {
    if (!str) return "";
    const std::vector<uint32_t> &offsets = getOrBuildUtf16Index(str);
    if (offsets.empty() || utf16Index + 1 >= offsets.size()) return "";
    return utf16UnitAt(*str, offsets[utf16Index], offsets[utf16Index + 1] - offsets[utf16Index]);
}

namespace {
char *writeUnsigned(char *out, uint64_t value) {
    char digits[20];
    int count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (count > 0)
        *out++ = digits[--count];
    return out;
}

bool formatShortDecimal(double number, char *out, size_t &length) {
    const double magnitude = std::fabs(number);
    if (!(magnitude >= 1e-4 && magnitude < 1e9)) return false;
    static const double scale[5] = {1.0, 10.0, 100.0, 1000.0, 10000.0};
    static const uint64_t integerScale[5] = {1, 10, 100, 1000, 10000};
    for (int places = 1; places < 5; places++) {
        const double scaled = std::nearbyint(magnitude * scale[places]);
        if (scaled / scale[places] != magnitude) continue;
        const uint64_t digits = static_cast<uint64_t>(scaled);
        char *p = out;
        if (number < 0) *p++ = '-';
        p = writeUnsigned(p, digits / integerScale[places]);
        *p++ = '.';
        uint64_t fraction = digits % integerScale[places];
        for (int i = places - 1; i >= 0; i--) {
            p[i] = static_cast<char>('0' + fraction % 10);
            fraction /= 10;
        }
        p += places;
        length = static_cast<size_t>(p - out);
        return true;
    }
    return false;
}
} // namespace

std::string Math::toString(double number) {
    if (std::isnan(number)) return "NaN";
    if (std::isinf(number)) return std::signbit(number) ? "-Infinity" : "Infinity";
    if (number == 0) return "0";
    char buffer[32];
    if (std::fabs(number) < 1e15) {
        const int64_t whole = static_cast<int64_t>(number);
        if (static_cast<double>(whole) == number) {
            char *end = buffer;
            if (whole < 0) *end++ = '-';
            end = writeUnsigned(end, static_cast<uint64_t>(whole < 0 ? -whole : whole));
            return std::string(buffer, end);
        }
    }
    size_t shortLength;
    if (formatShortDecimal(number, buffer, shortLength)) return std::string(buffer, shortLength);
    const int length = d2s_buffered_n(number, buffer);
    return std::string(buffer, static_cast<size_t>(length));
}

std::optional<double> Math::canonicalNumber(std::string_view text) {
    constexpr size_t longest = 25;
    const size_t start = !text.empty() && text[0] == '-' ? 1 : 0;
    if (text.size() <= start || text.size() > longest || text[start] < '0' || text[start] > '9') return std::nullopt;
    if (text[start] == '0' && text.size() > start + 1 && text[start + 1] != '.') return std::nullopt;

    uint64_t digits = 0;
    int count = 0, decimals = 0;
    bool dot = false;
    for (const char c : text.substr(start)) {
        if (c == '.' && !dot) {
            dot = true;
            continue;
        }
        if (c < '0' || c > '9') return std::nullopt;
        count++;
        if (count <= 15) digits = digits * 10 + static_cast<uint64_t>(c - '0');
        if (dot) decimals++;
    }
    if (dot && (decimals == 0 || text.back() == '0')) return std::nullopt;
    if (digits == 0 && count == 1 && start == 1) return std::nullopt;

    const bool plainDivision = FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1;
    if (count <= 15 && (decimals == 0 || (plainDivision && (decimals <= 6 || digits >= 1000000000u)))) {
        static constexpr double powers[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
        const double value = decimals == 0 ? static_cast<double>(digits) : static_cast<double>(digits) / powers[decimals];
        return start == 1 ? -value : value;
    }

    const auto parsed = Math::parseNumber(text);
    if (!parsed.has_value() || !std::isfinite(*parsed) || Math::toString(*parsed) != text) return std::nullopt;
    return *parsed;
}

double Math::jsRound(double value) {
    if (!std::isfinite(value)) return value;
    const double floored = std::floor(value);
    return (value - floored >= 0.5) ? floored + 1 : floored;
}

size_t Math::wrapIndex(double index, size_t count) {
    if (count == 0 || !std::isfinite(index)) return 0;
    const double range = static_cast<double>(count);
    double wrapped = index - std::floor(index / range) * range;
    if (!(wrapped >= 0 && wrapped < range)) {
        wrapped = std::fmod(index, range);
        if (wrapped < 0) wrapped += range;
    }
    return static_cast<size_t>(wrapped);
}

double Math::roundTrig(double value) {
    if (value == 0.0) return 0.0;
    const double magnitude = std::fabs(value);
    const double scaled = magnitude * 1e10;
    if (!(scaled < 4503599627370496.0)) return value;
    double digits = std::floor(scaled);
    const double half = (scaled - digits) - 0.5;
    digits += static_cast<double>(half > 0.0);
    if (half == 0.0 && std::fma(magnitude, 1e10, -scaled) >= 0.0) digits += 1;
    return std::copysign(digits / 1e10, value);
}

namespace {
struct SineTable {
    double values[450];
    SineTable() {
        for (int i = 0; i < 450; i++)
            values[i] = std::sin(i * (M_PI / 180));
    }
} const sineTable;

bool withinFastTrig(double degrees) { return std::fabs(degrees) <= 3600.0; }

void fastSineCosine(double degrees, double &sine, double &cosine) {
    const int whole = static_cast<int>(degrees);
    const double x = (degrees - whole) * (M_PI / 180), square = x * x;
    int index = whole % 360;
    if (index < 0) index += 360;
    const double s = sineTable.values[index], c = sineTable.values[index + 90];
    const double dc = square * (-1.0 / 2 + square * (1.0 / 24 - square * (1.0 / 720)));
    const double ds = x + x * square * (-1.0 / 6 + square * (1.0 / 120 - square * (1.0 / 5040)));
    sine = s + (s * dc + c * ds);
    cosine = c + (c * dc - s * ds);
}

bool roundFastTrig(double value, double &rounded) {
    const double scaled = std::fabs(value) * 1e10;
    const double digits = static_cast<double>(static_cast<int64_t>(scaled + 0.5));
    if (digits == 0.0 || !(std::fabs(scaled - digits) < 0.499)) return false;
    rounded = std::copysign(digits / 1e10, value);
    return true;
}
} // namespace

double Math::scratchSin(double degrees) {
    double sine, cosine, rounded;
    if (withinFastTrig(degrees)) {
        fastSineCosine(degrees, sine, cosine);
        if (roundFastTrig(sine, rounded)) return rounded;
    }
    return roundTrig(std::sin(degreesToRadians(degrees)));
}

double Math::scratchCos(double degrees) {
    double sine, cosine, rounded;
    if (withinFastTrig(degrees)) {
        fastSineCosine(degrees, sine, cosine);
        if (roundFastTrig(cosine, rounded)) return rounded;
    }
    return roundTrig(std::cos(degreesToRadians(degrees)));
}

void Math::scratchSinCos(double degrees, double &sine, double &cosine) {
    if (withinFastTrig(degrees)) {
        double s, c;
        fastSineCosine(degrees, s, c);
        if (roundFastTrig(s, sine) && roundFastTrig(c, cosine)) return;
    }
    sine = scratchSin(degrees);
    cosine = scratchCos(degrees);
}

double Math::scratchTan(double degrees) {
    double sine, cosine, rounded;
    if (withinFastTrig(degrees)) {
        fastSineCosine(degrees, sine, cosine);
        if (std::fabs(cosine) > 0.25 && roundFastTrig(sine / cosine, rounded)) return rounded;
    }
    const double angle = std::fmod(degrees, 360.0);
    if (angle == 90.0 || angle == -270.0) return std::numeric_limits<double>::infinity();
    if (angle == -90.0 || angle == 270.0) return -std::numeric_limits<double>::infinity();
    return roundTrig(std::tan(degreesToRadians(angle)));
}

double Math::degreesToRadians(double degrees) {
    return degrees * M_PI / 180.0;
}

double Math::radiansToDegrees(double radians) {
    return radians * 180.0 / M_PI;
}

int16_t Math::radiansToAngle16(float radians) {
    return (int16_t)(radians * (32768.0f / (2.0f * M_PI)));
}

std::string Math::generateRandomString(int length) {
    const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz1234567890-=[];',./_+{}|:<>?~`";
    std::string result;

    static std::mt19937 generator(static_cast<unsigned int>(std::time(nullptr)));
    std::uniform_int_distribution<> distribution(0, chars.size() - 1);

    for (int i = 0; i < length; i++) {
        result += chars[distribution(generator)];
    }

    return result;
}

std::string Math::removeQuotations(std::string value) {
    const sejson::Doc parsed = sejson::Doc::parse(value);
    if (parsed.root().is_string()) return parsed.root().get<std::string>();
    return value;
}

const uint32_t Math::next_pow2(uint32_t n) {
    n--;
    n |= n >> 1;
    n |= n >> 2;
    n |= n >> 4;
    n |= n >> 8;
    n |= n >> 16;
    n++;
    return n;
}

bool Math::containsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;

    if (isAsciiOnly(haystack) && isAsciiOnly(needle)) {
        if (needle.size() > haystack.size()) return false;
        const unsigned char first = asciiLowerChar(static_cast<unsigned char>(needle[0]));
        const unsigned char firstUpper = (first >= 'a' && first <= 'z') ? static_cast<unsigned char>(first - ('a' - 'A')) : first;
        const char *const begin = haystack.data();
        const size_t last = haystack.size() - needle.size();
        const char *nextLower = static_cast<const char *>(std::memchr(begin, first, last + 1));
        const char *nextUpper = firstUpper != first ? static_cast<const char *>(std::memchr(begin, firstUpper, last + 1)) : nullptr;
        for (;;) {
            const char *candidate = nextLower;
            if (nextUpper != nullptr && (candidate == nullptr || nextUpper < candidate)) candidate = nextUpper;
            if (candidate == nullptr) return false;
            size_t j = 1;
            while (j < needle.size() && asciiLowerChar(static_cast<unsigned char>(candidate[j])) == asciiLowerChar(static_cast<unsigned char>(needle[j])))
                j++;
            if (j == needle.size()) return true;
            const size_t from = static_cast<size_t>(candidate - begin) + 1;
            if (from > last) return false;
            const size_t remaining = last + 1 - from;
            if (candidate == nextLower) nextLower = static_cast<const char *>(std::memchr(begin + from, first, remaining));
            else nextUpper = static_cast<const char *>(std::memchr(begin + from, firstUpper, remaining));
        }
    }

    if (needle.find('\xED') != std::string_view::npos) {
        const auto units = [](std::string_view text) {
            std::u16string out;
            LowerCaseCursor cursor(text);
            uint32_t unit;
            while (cursor.next(unit))
                out += static_cast<char16_t>(unit);
            return out;
        };
        return units(haystack).find(units(needle)) != std::u16string::npos;
    }

    return toLowerCaseJs(haystack).find(toLowerCaseJs(needle)) != std::string::npos;
}
