#pragma once
#include <optional>
#include <se_export.hpp>
#include <string>
#include <vector>

struct SE_EXPORT InstalledEntry {
    std::string source;
    std::string id;
    std::string path;
    std::string updated;
};

namespace InstallIndex {
SE_EXPORT std::vector<InstalledEntry> load();
SE_EXPORT std::optional<InstalledEntry> find(const std::string &source, const std::string &id);
SE_EXPORT void record(const InstalledEntry &entry);
} // namespace InstallIndex
