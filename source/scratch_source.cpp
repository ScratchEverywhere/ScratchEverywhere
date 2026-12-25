#ifdef ENABLE_DOWNLOAD
#include "scratch_source.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <downloader.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <net/http.hpp>
#include <os.hpp>
#include <parallel_fetcher.hpp>
#include <se_json.hpp>
#include <settings.hpp>
#include <unordered_map>
#include <unordered_set>
#include <unzip.hpp>
#include <zip_writer.hpp>

namespace {

const std::string apiUrl = "https://api.scratch.mit.edu";
const std::string projectsUrl = "https://projects.scratch.mit.edu";
const std::string assetsUrl = "https://assets.scratch.mit.edu/internalapi/asset/";
const std::string thumbnailsUrl = "https://uploads.scratch.mit.edu/get_image/project/";

RemoteProject parseProject(const sejson::Value &entry) {
    RemoteProject project;
    project.source = "scratch";
    project.id = std::to_string(entry["id"].integer());
    project.name = sejson::sanitizeUtf8(entry["title"].str());
    project.description = sejson::sanitizeUtf8(entry["description"].str());
    project.author = sejson::sanitizeUtf8(entry["author"]["username"].str());
    project.updated = std::string(entry["history"]["modified"].str());
    project.likes = entry["stats"]["loves"].is_number() ? static_cast<int>(entry["stats"]["loves"].integer()) : -1;
    return project;
}

bool validAssetName(const std::string &name) {
    const size_t dot = name.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= name.size()) return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '_' || c == '-'; }) && name.find("..") == std::string::npos;
}

std::string assetName(const sejson::Value &asset) {
    std::string name(asset["md5ext"].str());
    if (name.empty()) name = std::string(asset["assetId"].str()) + "." + std::string(asset["dataFormat"].str());
    return name;
}

bool wantsUnpackedCopy() {
    sejson::Mut defaults = SettingsManager::getProjectDefaults();
    if (defaults.contains("unpack") && defaults["unpack"].is_boolean()) return defaults["unpack"].get<bool>();
    return Unzip::unpacksByDefault();
}

struct Asset {
    std::string remote;
    std::string entry;
};

struct Package {
    std::string extension = "sb3";
    std::string json;
    std::vector<Asset> assets;
};

bool packageSb3(const sejson::Value &root, std::string &&body, Package &package) {
    std::unordered_set<std::string> seen;
    for (const sejson::Value target : root["targets"]) {
        for (const char *kind : {"costumes", "sounds"}) {
            for (const sejson::Value asset : target[kind]) {
                const std::string name = assetName(asset);
                if (!validAssetName(name)) return false;
                if (seen.insert(name).second) package.assets.push_back({name, name});
            }
        }
    }
    package.json = std::move(body);
    return true;
}

bool packageSb2(const std::string &body, Package &package) {
    sejson::Mut root = sejson::Mut::parse(body);
    std::unordered_map<std::string, int> ids;
    bool valid = true;

    const auto assign = [&](sejson::Mut object, const char *nameKey, const char *idKey) {
        if (!object.contains(nameKey) || !object[nameKey].is_string()) return;
        const std::string name = object[nameKey].get<std::string>();
        if (name.empty()) return;
        if (!validAssetName(name)) {
            valid = false;
            return;
        }
        auto found = ids.find(name);
        if (found == ids.end()) {
            found = ids.emplace(name, static_cast<int>(ids.size())).first;
            package.assets.push_back({name, std::to_string(found->second) + name.substr(name.find_last_of('.'))});
        }
        object[idKey] = found->second;
    };
    const auto process = [&](sejson::Mut target) {
        if (target.contains("costumes") && target["costumes"].is_array()) {
            for (size_t i = 0; i < target["costumes"].size(); i++) {
                sejson::Mut costume = target["costumes"][i];
                assign(costume, "baseLayerMD5", "baseLayerID");
                assign(costume, "textLayerMD5", "textLayerID");
            }
        }
        if (target.contains("sounds") && target["sounds"].is_array()) {
            for (size_t i = 0; i < target["sounds"].size(); i++) {
                sejson::Mut sound = target["sounds"][i];
                assign(sound, "md5", "soundID");
            }
        }
    };

    process(root);
    if (root.contains("children") && root["children"].is_array()) {
        for (size_t i = 0; i < root["children"].size(); i++) {
            sejson::Mut child = root["children"][i];
            if (child.contains("objName")) process(child);
        }
    }

    package.extension = "sb2";
    package.json = root.dump();
    return valid;
}

} // namespace

std::string ScratchSource::projectUrl(const std::string &projectId) const {
    return "https://scratch.mit.edu/projects/" + projectId + "/";
}

std::vector<SortOption> ScratchSource::sorts() const {
    return {{"popular", "ui.sort.popular"}, {"trending", "ui.sort.trending"}, {"recent", "ui.sort.newest"}};
}

RemoteListResult ScratchSource::list(const RemoteListRequest &request, NetContext &net) {
    RemoteListResult result;

    std::string url = apiUrl;
    url += request.query.empty() ? "/explore/projects?q=*" : "/search/projects?q=" + urlEncode(request.query);
    url += "&mode=" + (request.sort.empty() ? "popular" : request.sort);
    url += "&language=en&limit=" + std::to_string(request.pageSize + 1) + "&offset=" + std::to_string((request.page - 1) * request.pageSize);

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
        if (project.id != "0" && !project.name.empty()) result.items.push_back(std::move(project));
    }

    result.hasMore = static_cast<int>(result.items.size()) > request.pageSize;
    if (result.hasMore) result.items.resize(request.pageSize);
    result.ok = true;
    return result;
}

std::optional<RemoteProject> ScratchSource::lookup(const std::string &projectId, NetContext &net) {
    std::string body;
    HttpResponse response;
    HttpOptions options;
    options.cancelled = net.cancelled;
    if (!net.session.get(apiUrl + "/projects/" + urlEncode(projectId), body, response, options)) return std::nullopt;
    const sejson::Doc doc = sejson::Doc::parse(body);
    if (!doc.root().is_object()) return std::nullopt;
    RemoteProject project = parseProject(doc.root());
    if (project.id == "0" || project.name.empty()) return std::nullopt;
    return project;
}

bool ScratchSource::fetchThumbnail(const RemoteProject &project, int width, NetContext &net) {
    const std::string path = ProjectSources::thumbnailPath(project, width);
    if (FileSystem::fileExists(path)) return true;
    const auto made = FileSystem::createDirectory(FileSystem::parentPath(path) + "/");
    (void)made;
    std::string error;
    bool cancelled = false;
    const std::string size = width >= 300 ? "480x360" : "144x108";
    return ProjectSources::downloadToFile(net, thumbnailsUrl + project.id + "_" + size + ".png", path, nullptr, error, cancelled, "image/png");
}

InstallResult ScratchSource::install(const RemoteProject &project, InstallProgress &progress) {
    InstallResult result;
    progress.setCountsItems(true);

    std::string body;
    HttpResponse response;
    Http::Session session;
    NetContext net{session, [&progress] { return progress.cancelled(); }};
    HttpOptions options;
    options.cancelled = net.cancelled;

    if (!session.get(apiUrl + "/projects/" + urlEncode(project.id), body, response, options)) {
        result.error = response.error;
        return result;
    }
    const sejson::Doc details = sejson::Doc::parse(body);
    const std::string token(details.root()["project_token"].str());
    if (token.empty()) {
        result.error = "No project token for " + project.id;
        return result;
    }

    body.clear();
    if (!session.get(projectsUrl + "/" + urlEncode(project.id) + "?token=" + urlEncode(token), body, response, options)) {
        result.error = response.error;
        return result;
    }
    const sejson::Doc projectJson = sejson::Doc::parse(body);
    Package package;
    bool packaged = false;
    if (projectJson.root().is_object() && projectJson.root()["targets"].is_array()) {
        packaged = packageSb3(projectJson.root(), std::move(body), package);
    } else if (projectJson.root().is_object() && projectJson.root().contains("objName")) {
        packaged = packageSb2(body, package);
    } else {
        result.error = "Project " + project.id + " has an unknown format";
        return result;
    }
    if (!packaged) {
        result.error = "Invalid asset name in project " + project.id;
        return result;
    }
    progress.setTotal(static_cast<long>(package.assets.size()) + 1);

    const std::string root = OS::getScratchFolderLocation();
    const std::string base = ProjectSources::pickBaseName(project, package.extension);
    const std::string relative = base + "." + package.extension;
    const std::string destination = root + relative;
    const std::string part = destination + ".part";
    const bool keepUnpacked = package.extension == "sb3" && wantsUnpackedCopy();
    const std::string folder = Unzip::unpackedFolderFor(relative);

    ZipWriter zip;
    FILE *copy = nullptr;
    const auto discard = [&] {
        if (copy) std::fclose(copy);
        copy = nullptr;
        zip.abort();
        std::remove(part.c_str());
        if (keepUnpacked) Unzip::deleteProjectFolder(folder);
    };
    const auto fail = [&](const std::string &error) {
        discard();
        result.error = error;
        return result;
    };

    if (!zip.open(part)) return fail("Could not write " + part);
    if (keepUnpacked) {
        Unzip::deleteProjectFolder(folder);
        const auto made = FileSystem::createDirectory(folder + "/");
        if (!made.has_value()) return fail(made.error());
        if (FILE *marker = std::fopen((folder + "/.unpacking").c_str(), "wb")) std::fclose(marker);
    }

    const auto openCopy = [&](const std::string &name) {
        copy = keepUnpacked ? std::fopen((folder + "/" + name).c_str(), "wb") : nullptr;
        return !keepUnpacked || copy != nullptr;
    };
    const auto closeCopy = [&] {
        const bool ok = !copy || std::fclose(copy) == 0;
        copy = nullptr;
        return ok;
    };

    if (!openCopy("project.json") || (copy && std::fwrite(package.json.data(), 1, package.json.size(), copy) != package.json.size()) || !closeCopy() || !zip.addEntry("project.json", package.json.data(), package.json.size())) return fail("Could not write project.json");
    progress.setDone(1);

    const size_t threads = ParallelFetcher::defaultThreads();
    if (threads > 1) {
        std::vector<std::string> urls;
        for (const Asset &asset : package.assets)
            urls.push_back(assetsUrl + asset.remote + "/get/");
        ParallelFetcher fetcher(std::move(urls), threads, [&progress] { return progress.cancelled(); });

        for (size_t fetched = 0; fetched < package.assets.size(); fetched++) {
            FetchResult item;
            if (!fetcher.next(item) || progress.cancelled()) {
                discard();
                result.cancelled = true;
                return result;
            }
            const Asset &asset = package.assets[item.index];
            if (!item.ok) return fail("Could not download " + asset.remote + ": " + item.error);
            if (!openCopy(asset.entry) || (copy && std::fwrite(item.data.data(), 1, item.data.size(), copy) != item.data.size()) || !closeCopy() || !zip.addEntry(asset.entry, item.data.data(), item.data.size())) return fail("Could not write " + asset.entry);
            progress.addDone(1);
        }
    } else {
        for (const Asset &asset : package.assets) {
            if (progress.cancelled()) {
                discard();
                result.cancelled = true;
                return result;
            }
            if (!zip.beginEntry(asset.entry) || !openCopy(asset.entry)) return fail("Could not write " + asset.entry);

            bool writeFailed = false;
            HttpResponse assetResponse;
            const bool ok = session.get(assetsUrl + asset.remote + "/get/", [&](const uint8_t *data, size_t len) {
                if (progress.cancelled()) return false;
                if (!zip.write(data, len) || (copy && std::fwrite(data, 1, len, copy) != len)) {
                    writeFailed = true;
                    return false;
                }
                return true; }, assetResponse, options);

            if (progress.cancelled()) {
                discard();
                result.cancelled = true;
                return result;
            }
            if (!ok || writeFailed || !closeCopy() || !zip.endEntry()) return fail(writeFailed ? "Could not write " + asset.entry : "Could not download " + asset.remote + ": " + assetResponse.error);
            progress.addDone(1);
        }
    }

    if (!zip.finish()) return fail("Could not finish " + part);
    FileSystem::renameFile(part, destination);
    if (!FileSystem::fileExists(destination)) return fail("Could not save " + destination);
    if (keepUnpacked) FileSystem::removeFile(folder + "/.unpacking");

#ifdef ENABLE_BITMAP
    std::string iconError;
    bool iconCancelled = false;
    if (!ProjectSources::downloadToFile(net, thumbnailsUrl + project.id + "_144x108.png", root + base + ".png", nullptr, iconError, iconCancelled, "image/png"))
        Log::logWarning("Could not download icon for " + project.name + ": " + iconError);
#endif

    sejson::Mut settings = SettingsManager::getProjectSettings(base);
    settings["cloudProjectId"] = project.id;
    SettingsManager::saveProjectSettings(settings, base);

    result.ok = true;
    result.projectPath = relative;
    return result;
}
#endif
