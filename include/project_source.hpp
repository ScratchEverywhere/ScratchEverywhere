#pragma once
#include <atomic>
#include <optional>
#include <se_export.hpp>
#include <string>
#include <vector>

struct SE_EXPORT SortOption {
    std::string id;
    std::string label;
};

struct SE_EXPORT RemoteProject {
    std::string source;
    std::string id;
    std::string name;
    std::string description;
    std::string author;
    std::string updated;
    std::string fileType = "sb3";
    int likes = -1;
};

struct SE_EXPORT RemoteListRequest {
    std::string source;
    std::string query;
    std::string sort;
    int page = 1;
    int pageSize = 12;
};

struct SE_EXPORT RemoteListResult {
    bool ok = false;
    std::string error;
    std::vector<RemoteProject> items;
    bool hasMore = false;
};

struct SE_EXPORT InstallProgress {
    std::atomic<long> done{0};
    std::atomic<long> total{0};
    std::atomic<bool> countsItems{false};
    std::atomic<bool> cancel{false};
};

struct SE_EXPORT InstallResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    std::string projectPath;
};

class SE_EXPORT ProjectSource {
  public:
    virtual ~ProjectSource() = default;

    virtual std::string id() const = 0;
    virtual std::string name() const = 0;
    virtual std::vector<SortOption> sorts() const = 0;

    virtual RemoteListResult list(const RemoteListRequest &request) = 0;
    virtual std::optional<RemoteProject> lookup(const std::string &projectId) = 0;
    virtual bool fetchThumbnail(const RemoteProject &project, int width, const std::atomic<bool> &cancel) = 0;
    virtual InstallResult install(const RemoteProject &project, InstallProgress &progress) = 0;
};

namespace ProjectSources {
SE_EXPORT const std::vector<ProjectSource *> &all();
SE_EXPORT ProjectSource *find(const std::string &id);

SE_EXPORT int cardThumbWidth();
SE_EXPORT std::string thumbnailPath(const RemoteProject &project, int width);
SE_EXPORT std::string safeFileName(const std::string &name);
SE_EXPORT std::string pickBaseName(const RemoteProject &project, const std::string &extension);
SE_EXPORT bool downloadToFile(const std::string &url, const std::string &path, const std::atomic<bool> *cancel, std::atomic<long> *done, std::atomic<long> *total, std::string &error, bool &cancelled, const std::string &requiredType = "");
} // namespace ProjectSources
