#include "news.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <downloader.hpp>
#include <filesystem.hpp>
#include <log.hpp>
#include <map>
#include <os.hpp>
#include <se_json.hpp>
#include <set>
#include <version_config.h>

namespace {

std::vector<News::Item> loaded;
int updateIndex = -1;

std::map<int, News::Post> posts;
std::set<int> failedPosts;
int selectedPost = 0;

#ifdef ENABLE_DOWNLOAD
std::vector<int> pendingPosts;
std::set<int> requestedPosts;
std::string postUrl(int id) { return "https://scratchbox.dev/api/news/" + std::to_string(id); }
std::string postFile(int id) { return OS::getScratchFolderLocation() + "assets/news_" + std::to_string(id) + ".json"; }

#endif

#ifdef ENABLE_DOWNLOAD
const std::string newsUrl = "https://scratchbox.dev/api/news?ps=20";
bool downloadStarted = false;
bool refreshedOnce = false;

std::string cacheFile() { return OS::getScratchFolderLocation() + "assets/news.json"; }
#endif

constexpr int stableStage = 3;

std::vector<int> parseVersion(const std::string &text, bool exact) {
    const auto isDigit = [&](size_t i) { return i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])); };
    size_t i = 0;
    const auto readNumber = [&] {
        int n = 0;
        while (isDigit(i))
            n = n * 10 + (text[i++] - '0');
        return n;
    };

    if (!exact) {
        while (i < text.size() && !isDigit(i))
            i++;
    } else if (!text.empty() && text[0] == 'v') i++;

    std::vector<int> parts;
    while (isDigit(i)) {
        parts.push_back(readNumber());
        if (i < text.size() && text[i] == '.' && isDigit(i + 1)) i++;
        else break;
    }
    if (parts.empty()) return parts;
    parts.resize(3);

    int stage = stableStage, number = 0;
    if (exact && i < text.size()) {
        if (text[i++] != '-') return {};
        const char *const stages[] = {"alpha", "beta", "rc"};
        for (int s = 0; s < stableStage && stage == stableStage; s++) {
            const std::string name = stages[s];
            if (text.compare(i, name.size(), name) != 0) continue;
            stage = s;
            i += name.size();
        }
        if (stage == stableStage) return {};
        if (i < text.size() && text[i] == '.') i++;
        number = readNumber();
        if (i != text.size()) return {};
    }
    parts.push_back(stage);
    parts.push_back(number);
    return parts;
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
    const bool runningPrerelease = sizeof(SE_VERSION_PRERELEASE) > 1;
    std::string current = std::to_string(SE_VERSION_MAJOR) + "." + std::to_string(SE_VERSION_MINOR) + "." + std::to_string(SE_VERSION_PATCH);
    if (runningPrerelease) current += "-" SE_VERSION_PRERELEASE;
    std::vector<int> newestVersion = parseVersion(current, true);
    for (const sejson::Value entry : doc.root()) {
        News::Item item;
        item.id = static_cast<int>(entry["id"].integer());
        item.title = sejson::sanitizeUtf8(entry["title"].str());
        if (item.title.empty()) continue;
        item.summary = sejson::sanitizeUtf8(entry["summary"].str());
        item.date = std::string(entry["createdAt"].str().substr(0, 10));

        bool update = false, prerelease = false;
        for (const sejson::Value tag : entry["tags"]) {
            if (tag.str() == "Update") update = true;
            if (tag.str() == "Pre-Release") prerelease = true;
        }
        item.isUpdate = update;

        if (item.isUpdate) {
            std::string tag = releaseTag(std::string(entry["githubUrl"].str()));
            std::vector<int> version;
            if (!tag.empty()) version = parseVersion(tag, true);
            else if (!prerelease) version = parseVersion(item.title, false);

            item.isPrerelease = prerelease || (!version.empty() && version[3] != stableStage);
            if (prerelease && !version.empty() && version[3] == stableStage) version.clear();

            if (!version.empty()) {
                if (!tag.empty()) item.version = tag.substr(tag[0] == 'v' ? 1 : 0);
                else item.version = std::to_string(version[0]) + "." + std::to_string(version[1]) + (version[2] ? "." + std::to_string(version[2]) : "");
            }

            if ((runningPrerelease || !item.isPrerelease) && version > newestVersion) {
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

std::string stripInline(std::string line) {
    for (size_t i = 0; (i = line.find('[', i)) != std::string::npos;) {
        const size_t close = line.find("](", i);
        const size_t end = close == std::string::npos ? close : line.find(')', close);
        if (end == std::string::npos) {
            i++;
            continue;
        }
        line = line.substr(0, i) + line.substr(i + 1, close - i - 1) + line.substr(end + 1);
    }
    for (const char *mark : {"**", "__", "`"}) {
        const std::string m = mark;
        for (size_t i = 0; (i = line.find(m, i)) != std::string::npos;)
            line.erase(i, m.size());
    }
    return line;
}

std::vector<News::Block> parseMarkdown(const std::string &markdown) {
    std::vector<News::Block> blocks;
    size_t start = 0;
    while (start <= markdown.size()) {
        size_t end = markdown.find('\n', start);
        if (end == std::string::npos) end = markdown.size();
        std::string line = markdown.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        const size_t indent = line.find_first_not_of(' ');
        if (indent == std::string::npos) continue;
        line = line.substr(indent);

        News::Block block;
        if (line[0] == '#') {
            const size_t text = line.find_first_not_of("# ");
            block.heading = true;
            block.text = text == std::string::npos ? "" : line.substr(text);
        } else if ((line[0] == '-' || line[0] == '*') && line.size() > 1 && line[1] == ' ') {
            block.indent = static_cast<int>(std::min<size_t>(indent / 2, 4));
            block.text = "\xE2\x80\xA2 " + line.substr(2);
        } else {
            block.text = line;
        }
        block.text = stripInline(block.text);
        if (!block.text.empty()) blocks.push_back(std::move(block));
    }
    return blocks;
}

bool loadPost(int id, const std::string &path) {
    sejson::Doc doc = sejson::Doc::parseFile(path);
    if (!doc || !doc.root().is_object() || !doc.root().contains("content")) return false;
    const sejson::Value root = doc.root();

    News::Post post;
    post.title = sejson::sanitizeUtf8(root["title"].str());
    post.date = std::string(root["createdAt"].str().substr(0, 10));
    post.author = sejson::sanitizeUtf8(root["by"]["name"].str());
    post.blocks = parseMarkdown(sejson::sanitizeUtf8(root["content"].str()));
    posts[id] = std::move(post);
    return true;
}

} // namespace

void News::select(int id) { selectedPost = id; }

int News::selected() { return selectedPost; }

const News::Post *News::post(int id) {
#ifdef ENABLE_DOWNLOAD
    if (!posts.count(id) && !failedPosts.count(id)) {
        const std::string file = postFile(id);
        if (FileSystem::fileExists(file)) loadPost(id, file);
        if (!requestedPosts.count(id) && DownloadManager::init()) {
            requestedPosts.insert(id);
            pendingPosts.push_back(id);
            DownloadManager::addDownload(postUrl(id), file + ".part");
        }
    }
#endif
    const auto it = posts.find(id);
    return it == posts.end() ? nullptr : &it->second;
}

bool News::postFailed(int id) { return failedPosts.count(id) && !posts.count(id); }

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
    bool changed = false;
    for (size_t i = 0; i < pendingPosts.size();) {
        const int id = pendingPosts[i];
        const auto done = DownloadManager::getDownloaded(postUrl(id));
        if (!done) {
            i++;
            continue;
        }
        DownloadManager::removeFromMemory(postUrl(id));
        pendingPosts.erase(pendingPosts.begin() + i);

        const std::string file = postFile(id);
        if (done->success && loadPost(id, file + ".part")) {
            FileSystem::renameFile(file + ".part", file);
            failedPosts.erase(id);
        } else {
            std::remove((file + ".part").c_str());
            failedPosts.insert(id);
        }
        changed = true;
    }
    if (!downloadStarted) return changed;
    const auto item = DownloadManager::getDownloaded(newsUrl);
    if (!item) return changed;

    downloadStarted = false;
    DownloadManager::removeFromMemory(newsUrl);
    const std::string file = cacheFile();
    if (!item->success) {
        Log::log("News unavailable: " + item->error);
        std::remove((file + ".part").c_str());
        return changed;
    }
    if (!load(file + ".part")) {
        Log::logWarning("News response was not valid");
        std::remove((file + ".part").c_str());
        return changed;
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
