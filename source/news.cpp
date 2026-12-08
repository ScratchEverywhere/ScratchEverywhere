#include "news.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <downloader.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <os.hpp>
#include <se_json.hpp>
#include <version_config.h>

namespace {

std::vector<News::Item> loaded;
int updateIndex = -1;

#ifdef ENABLE_DOWNLOAD
const std::string newsUrl = "https://scratchbox.dev/api/news?ps=20";
bool downloadStarted = false;
bool refreshedOnce = false;

std::string cacheFile() { return OS::getScratchFolderLocation() + "assets/news.json"; }
#endif

std::vector<int> parseVersion(const std::string &text) {
    std::vector<int> parts;
    size_t i = 0;
    while (i < text.size() && !std::isdigit(static_cast<unsigned char>(text[i]))) i++;
    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
        int n = 0;
        while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) n = n * 10 + (text[i++] - '0');
        parts.push_back(n);
        if (i + 1 < text.size() && text[i] == '.' && std::isdigit(static_cast<unsigned char>(text[i + 1]))) i++;
        else break;
    }
    return parts;
}

bool isNewer(const std::vector<int> &a, const std::vector<int> &b) {
    if (a.empty()) return false;
    for (size_t i = 0; i < std::max(a.size(), b.size()); i++) {
        const int x = i < a.size() ? a[i] : 0;
        const int y = i < b.size() ? b[i] : 0;
        if (x != y) return x > y;
    }
    return false;
}

std::string releaseTag(const std::string &githubUrl) {
    const size_t slash = githubUrl.find_last_of('/');
    return slash == std::string::npos ? std::string() : githubUrl.substr(slash + 1);
}

bool load(const std::string &path) {
    sejson::Doc doc = sejson::Doc::parseFile(path);
    if (!doc || !doc.root().is_array()) return false;

    std::vector<News::Item> parsed;
    int newest = -1;
    std::vector<int> newestVersion = {SE_VERSION_MAJOR, SE_VERSION_MINOR, SE_VERSION_PATCH};
    for (const sejson::Value entry : doc.root()) {
        News::Item item;
        item.title = sejson::sanitizeUtf8(entry["title"].str());
        if (item.title.empty()) continue;
        item.summary = sejson::sanitizeUtf8(entry["summary"].str());
        item.date = std::string(entry["createdAt"].str().substr(0, 10));

        bool update = false, prerelease = false;
        for (const sejson::Value tag : entry["tags"]) {
            if (tag.str() == "Update") update = true;
            if (tag.str() == "Pre-Release") prerelease = true;
        }
        item.isUpdate = update && !prerelease;

        if (item.isUpdate) {
            const std::string tag = releaseTag(std::string(entry["githubUrl"].str()));
            const bool stableTag = !tag.empty() && tag.find_first_not_of("0123456789.v") == std::string::npos;
            std::vector<int> version;
            if (stableTag) version = parseVersion(tag);
            else if (tag.empty()) version = parseVersion(item.title);
            for (size_t i = 0; i < version.size(); i++) item.version += (i ? "." : "") + std::to_string(version[i]);
            if (isNewer(version, newestVersion)) {
                newest = static_cast<int>(parsed.size());
                newestVersion = version;
            }
        }
        parsed.push_back(std::move(item));
    }

    loaded = std::move(parsed);
    updateIndex = newest;
    return true;
}

} // namespace

void News::refresh() {
#ifdef ENABLE_DOWNLOAD
    if (refreshedOnce) return;
    refreshedOnce = true;

    const std::string file = cacheFile();
    if (FileSystem::fileExists(file)) load(file);

    if (!DownloadManager::init()) return;
    downloadStarted = true;
    DownloadManager::addDownload(newsUrl, file + ".part");
#endif
}

bool News::tick() {
#ifdef ENABLE_DOWNLOAD
    if (!downloadStarted) return false;
    const auto item = DownloadManager::getDownloaded(newsUrl);
    if (!item) return false;

    downloadStarted = false;
    DownloadManager::removeFromMemory(newsUrl);
    const std::string file = cacheFile();
    if (!item->success) {
        Log::log("News unavailable: " + item->error);
        std::remove((file + ".part").c_str());
        return false;
    }
    if (!load(file + ".part")) {
        Log::logWarning("News response was not valid");
        std::remove((file + ".part").c_str());
        return false;
    }
    FileSystem::renameFile(file + ".part", file);
    return true;
#else
    return false;
#endif
}

const std::vector<News::Item> &News::items() { return loaded; }

const News::Item *News::availableUpdate() {
    return updateIndex >= 0 ? &loaded[updateIndex] : nullptr;
}
