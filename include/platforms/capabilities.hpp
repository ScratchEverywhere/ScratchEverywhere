#pragma once

#include <cstdint>
#include <se_export.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace Capabilities {

/// Compile-time vs runtime availability state for a platform capability.
enum class CapabilityState : uint8_t {
    Unsupported = 0, ///< Not compiled in, not implemented by active backend, or
                     ///< unknown key.
    CompiledUnavailable =
        1, ///< Compiled/implemented, but unavailable at runtime right now.
    Available =
        2, ///< Both supported in this build/backend and available at runtime.
};

struct SE_EXPORT CapabilityQuery {
    bool known = false;
    bool compiled = false;
    bool available = false;
    CapabilityState state = CapabilityState::Unsupported;
};

struct SE_EXPORT CapabilityInfo {
    const char *name;
    const char *domain;
    const char *description;
    CapabilityState state;
};

struct SE_EXPORT MetadataEntry {
    const char *key;
    std::string value;
};

/// Returns the canonical lowercase string ("available", "compiled_unavailable",
/// "unsupported").
SE_EXPORT const char *stateToString(CapabilityState state);

/// Returns true iff `name` matches a registered capability key.
SE_EXPORT bool isKnown(std::string_view name);

/// Queries compile-time support, runtime availability, and typed state for
/// `name`. Unknown keys deterministically return `{false, false, false,
/// State::Unsupported}`.
SE_EXPORT CapabilityQuery query(std::string_view name);

/// Convenience helpers matching query(name).
SE_EXPORT bool isCompiled(std::string_view name);
SE_EXPORT bool isAvailable(std::string_view name);

/// Reads informational runtime/build metadata (`""` for unknown keys).
SE_EXPORT std::string metadata(std::string_view key);

/// Enumerates all registered capabilities with their live evaluated states.
SE_EXPORT std::vector<CapabilityInfo> listAll();

/// Enumerates all registered metadata keys with their live values.
SE_EXPORT std::vector<MetadataEntry> listMetadata();

/// Formats a compact, stable `key=state;...` snapshot for structured logging.
SE_EXPORT std::string snapshot();

} // namespace Capabilities
