#pragma once
#include <se_export.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <nonstd/expected.hpp>
#include <string>
#include <utility>
#include <variant>
#include <vector>

struct JSRuntime;
struct JSContext;

namespace js {

struct ContextImpl;

struct Bytes {
    std::vector<uint8_t> data;
};

using Scalar = std::variant<std::monostate, bool, double, std::string, Bytes>;

using ObjectArg = std::vector<std::pair<std::string, Scalar>>;

using Arg = std::variant<std::monostate, bool, double, std::string, Bytes, ObjectArg>;

using NativeFn = std::function<Scalar(const std::vector<Scalar> &)>;

struct ContextLimits {
#if defined(GAMECUBE)
    size_t memoryBytes = 2 * 1024 * 1024;
#elif defined(__3DS__) || defined(WII) || defined(__XBOX__)
    size_t memoryBytes = 4 * 1024 * 1024;
#elif defined(VITA)
    size_t memoryBytes = 8 * 1024 * 1024;
#else
    size_t memoryBytes = 16 * 1024 * 1024;
#endif
#if defined(_WIN32)
    size_t stackBytes = 640 * 1024;
#elif defined(__linux__) || defined(__APPLE__)
    size_t stackBytes = 4 * 1024 * 1024;
#else
    size_t stackBytes = 256 * 1024;
#endif
    unsigned maxRunTimeMs = 2000; // for infinite loops
};

class SE_EXPORT Context {
  public:
    explicit Context(const ContextLimits &limits = {});
    ~Context();
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;

    nonstd::expected<std::string, std::string> eval(const std::string &source, const std::string &filename = "<eval>");

    void defineNative(const std::string &path, NativeFn fn);

    nonstd::expected<Scalar, std::string> call(const std::string &path, const std::vector<Arg> &args = {});

    nonstd::expected<int, std::string> runPendingJobs();

    size_t memoryUsed() const;

  private:
    ContextImpl *impl;
};

} // namespace js
