#pragma once
#include "project_source.hpp"

class ScratchBoxSource : public ProjectSource {
  public:
    std::string id() const override { return "scratchbox"; }
    std::string name() const override { return "ScratchBox"; }
    std::vector<SortOption> sorts() const override;

    RemoteListResult list(const RemoteListRequest &request) override;
    std::optional<RemoteProject> lookup(const std::string &projectId) override;
    bool fetchThumbnail(const RemoteProject &project, int width, const std::atomic<bool> &cancel) override;
    InstallResult install(const RemoteProject &project, InstallProgress &progress) override;
};
