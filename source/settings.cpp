#include "settings.hpp"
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

void SettingsManager::renameRecentProject(const std::string &oldFile, const std::string &newFile) {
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
    for (const auto &r : recent) arr.push_back(r);
    outFile << arr.dump(4);
}

void SettingsManager::addRecentProject(const std::string &projectFile) {
    std::vector<std::string> recent = {projectFile};
    for (const auto &r : getRecentProjects())
        if (r != projectFile && recent.size() < 10) recent.push_back(r);
    std::ofstream outFile(OS::getConfigFolderLocation() + "Recent.json");
    sejson::Mut arr = sejson::Mut::array();
    for (const auto &r : recent) arr.push_back(r);
    outFile << arr.dump(4);
}
