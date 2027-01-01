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
    std::string remoteUpdated;
    std::string checkedAt;
};

namespace InstallIndex {
SE_EXPORT std::vector<InstalledEntry> load();
SE_EXPORT std::optional<InstalledEntry> find(const std::string &source, const std::string &id);
SE_EXPORT std::optional<InstalledEntry> findByPath(const std::string &path);
SE_EXPORT void record(const InstalledEntry &entry);
SE_EXPORT void recordRemote(const std::string &source, const std::string &id, const std::string &remoteUpdated, const std::string &checkedAt);
SE_EXPORT void rename(const std::string &oldPath, const std::string &newPath);
SE_EXPORT void remove(const std::string &path);
SE_EXPORT bool isNewer(const std::string &remoteUpdated, const std::string &installedUpdated);
SE_EXPORT bool outdated(const InstalledEntry &entry);
} // namespace InstallIndex
