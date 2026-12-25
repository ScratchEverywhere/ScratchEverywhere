#pragma once
#include <cmath>
#include <cstdint>
#include <memory>
#include <nonstd/expected.hpp>
#include <ryu/d2s.h>
#include <se_export.hpp>
#include <string>
#include <vector>
#ifdef __PSP__
#include <pspmath.h>
#endif
#ifndef M_PI
#define M_PI 3.1415926535897932
#endif

namespace Math {

SE_EXPORT bool isNumber(const std::string &str);
SE_EXPORT nonstd::expected<double, std::string> parseNumber(std::string_view str);

SE_EXPORT size_t utf16Length(std::string_view str);
SE_EXPORT std::string utf16CharAt(std::string_view str, size_t utf16Index);
SE_EXPORT std::vector<uint32_t> utf16Index(std::string_view str);
SE_EXPORT size_t utf16Length(const std::shared_ptr<const std::string> &str);
SE_EXPORT std::string utf16CharAt(const std::shared_ptr<const std::string> &str, size_t utf16Index);

SE_EXPORT std::string toLowerCaseJs(std::string_view str);
SE_EXPORT bool containsCaseInsensitive(std::string_view haystack, std::string_view needle);

SE_EXPORT bool caseInsensitiveEqual(std::string_view a, std::string_view b);
SE_EXPORT bool caseInsensitiveLess(std::string_view a, std::string_view b);

SE_EXPORT std::string toString(double number);

SE_EXPORT int color(int r, int g, int b, int a);

SE_EXPORT double jsRound(double value);

SE_EXPORT double roundTrig(double value);
SE_EXPORT double scratchTan(double degrees);

SE_EXPORT double degreesToRadians(double degrees);

SE_EXPORT double radiansToDegrees(double radians);

SE_EXPORT int16_t radiansToAngle16(float radians);

SE_EXPORT std::string generateRandomString(int length);

SE_EXPORT std::string removeQuotations(std::string value);

inline void sinCos(float radians, float &s, float &c) {
#ifdef __PSP__
    vfpu_sincos(radians, &s, &c);
#else
    s = std::sin(radians);
    c = std::cos(radians);
#endif
}

#if defined(__XBOX__)
constexpr uint32_t fnv1a_hash(const char *str, size_t len) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < len; ++i) {
        hash ^= static_cast<uint8_t>(str[i]);
        hash *= 16777619u;
    }
    return hash;
}

constexpr uint32_t fnv1a_hash(std::string_view sv) {
    return fnv1a_hash(sv.data(), sv.size());
}

constexpr uint32_t fnv1a_hash_case_insensitive(const char *str, size_t len) {
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < len; ++i) {
        uint8_t c = static_cast<uint8_t>(str[i]);
        if (c >= 'A' && c <= 'Z') c += ('a' - 'A');
        hash ^= c;
        hash *= 16777619u;
    }
    return hash;
}

constexpr uint32_t fnv1a_hash_case_insensitive(std::string_view sv) {
    return fnv1a_hash_case_insensitive(sv.data(), sv.size());
}
#endif

SE_EXPORT const uint32_t next_pow2(uint32_t n);
}; // namespace Math
