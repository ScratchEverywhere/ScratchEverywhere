#include "settings.hpp"
#include <ctime>
#include <filesystem.hpp>
#include <fstream>
#include <iterator>
#include <log.hpp>
#include <os.hpp>

static sejson::Mut readJson(std::istream &in) {
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return sejson::Mut::parse(text);
}

void SettingsManager::migrate() {
    auto potentialError = FileSystem::createDirectory(OS::getConfigFolderLocation());
    if (!potentialError.has_value()) {
        Log::logCritical("Could not make config directory: " + potentialError.error(), false);
        return;
    }

    if (OS::getScratchFolderLocation() != OS::getConfigFolderLocation() && FileSystem::fileExists(OS::getScratchFolderLocation() + "Settings.json")) {
        FileSystem::renameFile(OS::getScratchFolderLocation() + "Settings.json", OS::getConfigFolderLocation() + "Settings.json");
    }
}

sejson::Mut SettingsManager::getConfigSettings() {
    migrate();

    sejson::Mut json = sejson::Mut::object();

    std::ifstream file(OS::getConfigFolderLocation() + "Settings.json");
    if (!file.good()) {
#if defined(__XBOX__)
        Log::logWarning("Failed to open Config file: " + OS::getConfigFolderLocation() + "Settings.json, creating default.");
        saveConfigSettings(json);
#else
        Log::logWarning("Failed to open Config file: " + OS::getConfigFolderLocation() + "Settings.json");
#endif
        return json;
    }

    sejson::Mut parsed = readJson(file);
    file.close();
    if (parsed.is_discarded() || !parsed.is_object()) {
        Log::logWarning("Invalid Settings.json; using default settings.");
        return sejson::Mut::object();
    }
    return parsed;
}

void SettingsManager::saveConfigSettings(const sejson::Mut &json) {
    std::ofstream outFile(OS::getConfigFolderLocation() + "Settings.json");
    outFile << json.dump(4);
    outFile.close();
}

void SettingsManager::saveConfigChanges(const sejson::Mut &edited, const sejson::Mut &original) {
    sejson::Mut latest = getConfigSettings();
    const sejson::Doc editedDoc = sejson::Doc::parse(edited.dump());
    const sejson::Doc originalDoc = sejson::Doc::parse(original.dump());
    if (!editedDoc.root().is_object() || !originalDoc.root().is_object()) {
        saveConfigSettings(edited);
        return;
    }

    for (const auto &[key, value] : editedDoc.root().items()) {
        const sejson::Value before = originalDoc.root()[key];
        if (before.raw() == nullptr || before.dump() != value.dump()) latest[std::string(key)] = value;
    }
    for (const auto &[key, value] : originalDoc.root().items())
        if (editedDoc.root()[key].raw() == nullptr) latest.erase(key);

    saveConfigSettings(latest);
}

sejson::Mut SettingsManager::getProjectSettings(const std::string &projectName) {
    sejson::Mut json = sejson::Mut::object();

    std::ifstream file(OS::getScratchFolderLocation() + projectName + ".sb3.json");
    if (!file.good()) {
        Log::logWarning("Failed to open project config file: " + OS::getScratchFolderLocation() + projectName + ".sb3.json");
        if (!json.contains("settings")) json["settings"].set_object();
        return json;
    }

    sejson::Mut parsed = readJson(file);
    file.close();

    if (!parsed.is_object()) parsed = sejson::Mut::object();
    if (!parsed.contains("settings")) parsed["settings"].set_object();
    return parsed;
}

void SettingsManager::saveProjectSettings(const sejson::Mut &json, const std::string &projectName) {
    std::ofstream outFile(OS::getScratchFolderLocation() + projectName + ".sb3.json");
    outFile << json.dump(4);
    outFile.close();
}

sejson::Mut SettingsManager::getProjectDefaults() {
    sejson::Mut out = sejson::Mut::object();
    sejson::Mut config = getConfigSettings();
    if (config.contains("ProjectDefaults") && config["ProjectDefaults"].is_object()) out = config["ProjectDefaults"];
    return out;
}

void SettingsManager::saveProjectDefaults(const sejson::Mut &defaults) {
    sejson::Mut config = getConfigSettings();
    config["ProjectDefaults"] = defaults;
    saveConfigSettings(config);
}

std::vector<std::string> SettingsManager::getRecentProjects() {
    std::vector<std::string> out;
    std::ifstream file(OS::getConfigFolderLocation() + "Recent.json");
    if (!file.is_open()) return out;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const sejson::Doc doc = sejson::Doc::parse(text);
    if (!doc.root().is_array()) return out;
    for (const auto &r : doc.root())
        if (r.is_string()) out.push_back(r.get<std::string>());
    return out;
}

std::unordered_map<std::string, long> SettingsManager::getPlayedTimes() {
    std::unordered_map<std::string, long> out;
    std::ifstream file(OS::getConfigFolderLocation() + "Played.json");
    if (!file.is_open()) return out;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const sejson::Doc doc = sejson::Doc::parse(text);
    if (!doc.root().is_object()) return out;
    for (const auto &[key, value] : doc.root().items())
        if (value.is_number()) out[std::string(key)] = value.get<long>();
    return out;
}

static void savePlayedTimes(const std::unordered_map<std::string, long> &played) {
    sejson::Mut obj = sejson::Mut::object();
    for (const auto &[path, time] : played)
        obj[path] = time;
    std::ofstream outFile(OS::getConfigFolderLocation() + "Played.json");
    outFile << obj.dump(2);
}

std::string SettingsManager::getProjectSort() {
    const sejson::Mut json = getConfigSettings();
    return json.contains("ProjectSort") && json["ProjectSort"].is_string() ? json["ProjectSort"].get<std::string>() : "";
}

void SettingsManager::setProjectSort(const std::string &mode) {
    sejson::Mut json = getConfigSettings();
    json["ProjectSort"] = mode;
    saveConfigSettings(json);
}

void SettingsManager::renameRecentProject(const std::string &oldFile, const std::string &newFile) {
    auto played = getPlayedTimes();
    auto it = played.find(oldFile);
    if (it != played.end()) {
        played[newFile] = it->second;
        played.erase(it);
        savePlayedTimes(played);
    }
    std::vector<std::string> recent = getRecentProjects();
    bool changed = false;
    for (auto &r : recent) {
        if (r == oldFile) {
            r = newFile;
            changed = true;
        }
    }
    if (!changed) return;
    std::ofstream outFile(OS::getConfigFolderLocation() + "Recent.json");
    sejson::Mut arr = sejson::Mut::array();
    for (const auto &r : recent)
        arr.push_back(r);
    outFile << arr.dump(4);
}

void SettingsManager::addRecentProject(const std::string &projectFile) {
    auto played = getPlayedTimes();
    played[projectFile] = static_cast<long>(std::time(nullptr));
    savePlayedTimes(played);

    std::vector<std::string> recent = {projectFile};
    for (const auto &r : getRecentProjects())
        if (r != projectFile && recent.size() < 10) recent.push_back(r);
    std::ofstream outFile(OS::getConfigFolderLocation() + "Recent.json");
    sejson::Mut arr = sejson::Mut::array();
    for (const auto &r : recent)
        arr.push_back(r);
    outFile << arr.dump(4);
}
