#ifdef ENABLE_DOWNLOAD
#include "install_index.hpp"
#include <algorithm>
#include <filesystem.hpp>
#include <fstream>
#include <log.hpp>
#include <os.hpp>
#include <se_json.hpp>

namespace {

std::string indexPath() { return OS::getScratchFolderLocation() + "assets/downloads.json"; }

std::vector<InstalledEntry> readAll() {
    std::vector<InstalledEntry> out;
    std::ifstream file(indexPath(), std::ios::binary);
    if (!file.is_open()) return out;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const sejson::Doc doc = sejson::Doc::parse(text);
    if (!doc.root().is_object() || !doc.root()["items"].is_array()) return out;
    for (const sejson::Value item : doc.root()["items"]) {
        InstalledEntry entry;
        entry.source = std::string(item["source"].str());
        entry.id = std::string(item["id"].str());
        entry.path = std::string(item["path"].str());
        entry.updated = std::string(item["updated"].str());
        entry.remoteUpdated = std::string(item["remoteUpdated"].str());
        entry.checkedAt = std::string(item["checkedAt"].str());
        if (!entry.source.empty() && !entry.id.empty() && !entry.path.empty()) out.push_back(std::move(entry));
    }
    return out;
}

void writeAll(const std::vector<InstalledEntry> &all) {
    sejson::Mut items = sejson::Mut::array();
    for (const auto &item : all) {
        sejson::Mut obj = sejson::Mut::object();
        obj["source"] = item.source;
        obj["id"] = item.id;
        obj["path"] = item.path;
        obj["updated"] = item.updated;
        obj["remoteUpdated"] = item.remoteUpdated;
        obj["checkedAt"] = item.checkedAt;
        items.push_back(obj);
    }
    sejson::Mut root = sejson::Mut::object();
    root["items"] = items;

    const auto made = FileSystem::createDirectory(OS::getScratchFolderLocation() + "assets/");
    (void)made;
    const std::string path = indexPath();
    {
        std::ofstream out(path + ".part", std::ios::binary);
        if (!out.good()) {
            Log::logWarning("Could not write download index: " + path);
            return;
        }
        out << root.dump(2);
    }
    FileSystem::renameFile(path + ".part", path);
}

} // namespace

std::vector<InstalledEntry> InstallIndex::load() {
    std::vector<InstalledEntry> out;
    for (auto &entry : readAll())
        if (FileSystem::fileExists(OS::getScratchFolderLocation() + entry.path)) out.push_back(std::move(entry));
    return out;
}

std::optional<InstalledEntry> InstallIndex::find(const std::string &source, const std::string &id) {
    for (auto &entry : load())
        if (entry.source == source && entry.id == id) return entry;
    return std::nullopt;
}

void InstallIndex::record(const InstalledEntry &entry) {
    std::vector<InstalledEntry> all = readAll();
    bool replaced = false;
    for (auto &existing : all) {
        if (existing.source == entry.source && existing.id == entry.id) {
            existing = entry;
            replaced = true;
        }
    }
    if (!replaced) all.push_back(entry);
    writeAll(all);
}

void InstallIndex::recordRemote(const std::string &source, const std::string &id, const std::string &remoteUpdated, const std::string &checkedAt) {
    std::vector<InstalledEntry> all = readAll();
    for (auto &entry : all) {
        if (entry.source == source && entry.id == id) {
            entry.remoteUpdated = remoteUpdated;
            entry.checkedAt = checkedAt;
        }
    }
    writeAll(all);
}

void InstallIndex::rename(const std::string &oldPath, const std::string &newPath) {
    std::vector<InstalledEntry> all = readAll();
    bool changed = false;
    for (auto &entry : all) {
        if (entry.path == oldPath) {
            entry.path = newPath;
            changed = true;
        }
    }
    if (changed) writeAll(all);
}

void InstallIndex::remove(const std::string &path) {
    std::vector<InstalledEntry> all = readAll();
    const size_t before = all.size();
    all.erase(std::remove_if(all.begin(), all.end(), [&](const InstalledEntry &entry) { return entry.path == path; }), all.end());
    if (all.size() != before) writeAll(all);
}

std::optional<InstalledEntry> InstallIndex::findByPath(const std::string &path) {
    for (auto &entry : load())
        if (entry.path == path) return entry;
    return std::nullopt;
}

bool InstallIndex::isNewer(const std::string &remoteUpdated, const std::string &installedUpdated) {
    return !remoteUpdated.empty() && !installedUpdated.empty() && remoteUpdated > installedUpdated;
}

bool InstallIndex::outdated(const InstalledEntry &entry) {
    return isNewer(entry.remoteUpdated, entry.updated);
}
#endif
