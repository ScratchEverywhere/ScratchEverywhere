#pragma once
#include "project_source.hpp"

class ScratchBoxSource : public ProjectSource {
  public:
    std::string id() const override { return "scratchbox"; }
    std::string name() const override { return "ScratchBox"; }
    std::string projectUrl(const std::string &projectId) const override;
    std::vector<SortOption> sorts() const override;

    RemoteListResult list(const RemoteListRequest &request, NetContext &net) override;
    std::optional<RemoteProject> lookup(const std::string &projectId, NetContext &net) override;
    bool fetchThumbnail(const RemoteProject &project, int width, NetContext &net) override;
    InstallResult install(const RemoteProject &project, InstallProgress &progress) override;
};
