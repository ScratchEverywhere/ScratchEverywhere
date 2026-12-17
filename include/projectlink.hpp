#pragma once
#include <cstdint>
#include <optional>
#include <se_export.hpp>
#include <string>

enum class ProjectSource : uint8_t { ScratchBox,
                                     Scratch };

struct SE_EXPORT ProjectLink {
    ProjectSource source;
    std::string id;
};

namespace ProjectLinks {
SE_EXPORT std::optional<ProjectLink> parse(const std::string &text);
} // namespace ProjectLinks
