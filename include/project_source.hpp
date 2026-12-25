#pragma once
#include <functional>
#include <optional>
#include <se_export.hpp>
#include <string>
#include <thread.hpp>
#include <vector>

namespace Http {
class Session;
}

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

class SE_EXPORT InstallProgress {
  public:
    InstallProgress() { mutex.init(); }
    InstallProgress(const InstallProgress &) = delete;
    InstallProgress &operator=(const InstallProgress &) = delete;

    long done() const { return read(doneCount); }
    long total() const { return read(totalCount); }
    bool countsItems() const { return read(itemsUnit); }
    bool cancelled() const { return read(cancelRequested); }

    void setDone(long value) { write(doneCount, value); }
    void addDone(long value) { write(doneCount, doneCount + value); }
    void setTotal(long value) { write(totalCount, value); }
    void setCountsItems(bool value) { write(itemsUnit, value); }
    void requestCancel() { write(cancelRequested, true); }
    void reset() {
        mutex.lock();
        doneCount = totalCount = 0;
        itemsUnit = cancelRequested = false;
        mutex.unlock();
    }

  private:
    template <typename T>
    T read(const T &field) const {
        mutex.lock();
        const T copy = field;
        mutex.unlock();
        return copy;
    }
    template <typename T>
    void write(T &field, T value) {
        mutex.lock();
        field = value;
        mutex.unlock();
    }

    mutable SE_Mutex mutex;
    long doneCount = 0;
    long totalCount = 0;
    bool itemsUnit = false;
    bool cancelRequested = false;
};

struct SE_EXPORT InstallResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    std::string projectPath;
};

struct SE_EXPORT NetContext {
    Http::Session &session;
    std::function<bool()> cancelled;
};

class SE_EXPORT ProjectSource {
  public:
    virtual ~ProjectSource() = default;

    virtual std::string id() const = 0;
    virtual std::string name() const = 0;
    virtual std::string projectUrl(const std::string &projectId) const = 0;
    virtual std::vector<SortOption> sorts() const = 0;

    virtual RemoteListResult list(const RemoteListRequest &request, NetContext &net) = 0;
    virtual std::optional<RemoteProject> lookup(const std::string &projectId, NetContext &net) = 0;
    virtual bool fetchThumbnail(const RemoteProject &project, int width, NetContext &net) = 0;
    virtual InstallResult install(const RemoteProject &project, InstallProgress &progress) = 0;
};

namespace ProjectSources {
SE_EXPORT const std::vector<ProjectSource *> &all();
SE_EXPORT ProjectSource *find(const std::string &id);

SE_EXPORT int cardThumbWidth();
SE_EXPORT std::string thumbnailPath(const RemoteProject &project, int width);
SE_EXPORT std::string safeFileName(const std::string &name);
SE_EXPORT std::string pickBaseName(const RemoteProject &project, const std::string &extension);
SE_EXPORT bool downloadToFile(NetContext &net, const std::string &url, const std::string &path, InstallProgress *progress, std::string &error, bool &cancelled, const std::string &requiredType = "");
} // namespace ProjectSources
