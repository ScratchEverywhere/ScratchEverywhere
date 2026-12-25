#ifdef ENABLE_DOWNLOAD
#include "scratchbox_source.hpp"
#include <downloader.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <net/http.hpp>
#include <os.hpp>
#include <se_json.hpp>
#include <settings.hpp>

namespace {

std::string baseUrl() {
    sejson::Mut config = SettingsManager::getConfigSettings();
    std::string url = "https://scratchbox.dev";
    if (config.contains("ScratchBoxServer") && config["ScratchBoxServer"].is_string()) {
        const std::string custom = config["ScratchBoxServer"].get<std::string>();
        if (!custom.empty()) url = custom;
    }
    while (!url.empty() && url.back() == '/')
        url.pop_back();
    return url;
}

RemoteProject parseProject(const sejson::Value &entry) {
    RemoteProject project;
    project.source = "scratchbox";
    project.id = std::string(entry["id"].str());
    project.name = sejson::sanitizeUtf8(entry["name"].str());
    project.description = sejson::sanitizeUtf8(entry["description"].str());
    project.author = sejson::sanitizeUtf8(entry["user"].str());
    project.updated = std::string(entry["lastUpdated"].str());
    const std::string fileType(entry["fileType"].str());
    if (!fileType.empty()) project.fileType = fileType;
    project.likes = entry["likes"].is_number() ? static_cast<int>(entry["likes"].integer()) : -1;
    return project;
}

std::string extensionFor(const RemoteProject &project) {
    return project.fileType == "sb2" || project.fileType == "sb" ? project.fileType : "sb3";
}

} // namespace

std::string ScratchBoxSource::projectUrl(const std::string &projectId) const {
    return baseUrl() + "/project/" + projectId;
}

std::vector<SortOption> ScratchBoxSource::sorts() const {
    return {{"trending", "ui.sort.trending"}, {"newest", "ui.sort.newest"}, {"likes", "ui.sort.mostLiked"}};
}

RemoteListResult ScratchBoxSource::list(const RemoteListRequest &request, NetContext &net) {
    RemoteListResult result;

    std::string url = baseUrl();
    if (request.query.empty()) {
        url += "/api/projects?sort=" + (request.sort.empty() ? "trending" : request.sort);
    } else {
        url += "/api/search?q=" + urlEncode(request.query);
        if (request.sort == "newest" || request.sort == "likes") url += "&sort=" + request.sort;
    }
    url += "&p=" + std::to_string(request.page) + "&ps=" + std::to_string(request.pageSize);

    std::string body;
    HttpResponse response;
    HttpOptions options;
    options.cancelled = net.cancelled;
    if (!net.session.get(url, body, response, options)) {
        result.error = response.error;
        return result;
    }

    const sejson::Doc doc = sejson::Doc::parse(body);
    if (!doc.root().is_array()) {
        result.error = "Unexpected response";
        return result;
    }
    for (const sejson::Value entry : doc.root()) {
        RemoteProject project = parseProject(entry);
        if (!project.id.empty() && !project.name.empty()) result.items.push_back(std::move(project));
    }

    const auto more = response.headers.find("x-has-more");
    result.hasMore = more != response.headers.end() && more->second == "true";
    result.ok = true;
    return result;
}

std::optional<RemoteProject> ScratchBoxSource::lookup(const std::string &projectId, NetContext &net) {
    std::string body;
    HttpResponse response;
    HttpOptions options;
    options.cancelled = net.cancelled;
    if (!net.session.get(baseUrl() + "/api/project/" + urlEncode(projectId), body, response, options)) return std::nullopt;
    const sejson::Doc doc = sejson::Doc::parse(body);
    if (!doc.root().is_object()) return std::nullopt;
    RemoteProject project = parseProject(doc.root());
    if (project.id.empty() || project.name.empty()) return std::nullopt;
    return project;
}

bool ScratchBoxSource::fetchThumbnail(const RemoteProject &project, int width, NetContext &net) {
    const std::string path = ProjectSources::thumbnailPath(project, width);
    if (FileSystem::fileExists(path)) return true;
    const auto made = FileSystem::createDirectory(FileSystem::parentPath(path) + "/");
    (void)made;
    std::string error;
    bool cancelled = false;
    return ProjectSources::downloadToFile(net, baseUrl() + "/api/project/" + project.id + "/assets/4x3?w=" + std::to_string(width), path, nullptr, error, cancelled);
}

InstallResult ScratchBoxSource::install(const RemoteProject &project, InstallProgress &progress) {
    InstallResult result;
    const std::string root = OS::getScratchFolderLocation();
    const std::string extension = extensionFor(project);
    const std::string base = ProjectSources::pickBaseName(project, extension);
    const std::string relative = base + "." + extension;

    Http::Session session;
    NetContext net{session, [&progress] { return progress.cancelled(); }};

    std::string error;
    if (!ProjectSources::downloadToFile(net, baseUrl() + "/api/project/" + project.id + "/download", root + relative, &progress, error, result.cancelled)) {
        result.error = error;
        return result;
    }

#ifdef ENABLE_BITMAP
    std::string iconError;
    bool iconCancelled = false;
    if (!ProjectSources::downloadToFile(net, baseUrl() + "/api/project/" + project.id + "/assets/1x1?w=128", root + base + ".png", nullptr, iconError, iconCancelled))
        Log::logWarning("Could not download icon for " + project.name + ": " + iconError);
#endif

    result.ok = true;
    result.projectPath = relative;
    return result;
}
#endif
