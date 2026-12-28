#pragma once
#include <optional>
#include <se_export.hpp>
#include <string>

struct SE_EXPORT ProjectLink {
    std::string source;
    std::string id;
};

namespace ProjectLinks {
SE_EXPORT std::optional<ProjectLink> parse(const std::string &text);
} // namespace ProjectLinks
