#include "settings.hpp"
#include <filesystem.hpp>
#include <fstream>
#include <log.hpp>
#include <os.hpp>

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

nlohmann::json SettingsManager::getConfigSettings() {
    migrate();

    nlohmann::json json = nlohmann::json::object();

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

    json = nlohmann::json::parse(file, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        Log::logWarning("Invalid Settings.json; using default settings.");
        return nlohmann::json::object();
    }
    file.close();
    return json;
}

void SettingsManager::saveConfigSettings(const nlohmann::json &json) {
    std::ofstream outFile(OS::getConfigFolderLocation() + "Settings.json");
    outFile << json.dump(4);
    outFile.close();
}

nlohmann::json SettingsManager::getProjectSettings(const std::string &projectName) {
    nlohmann::json json = nlohmann::json::object();

    std::ifstream file(OS::getScratchFolderLocation() + projectName + ".sb3.json");
    if (!file.good()) {
        Log::logWarning("Failed to open project config file: " + OS::getScratchFolderLocation() + projectName + ".sb3.json");
        if (!json.contains("settings")) json["settings"] = nlohmann::json::object();
        return json;
    }

    file >> json;
    file.close();

    if (!json.is_object()) json = nlohmann::json::object();
    if (!json.contains("settings")) json["settings"] = nlohmann::json::object();
    return json;
}

void SettingsManager::saveProjectSettings(const nlohmann::json &json, const std::string &projectName) {
    std::ofstream outFile(OS::getScratchFolderLocation() + projectName + ".sb3.json");
    outFile << json.dump(4);
    outFile.close();
}

std::vector<std::string> SettingsManager::getRecentProjects() {
    std::vector<std::string> out;
    std::ifstream file(OS::getConfigFolderLocation() + "Recent.json");
    if (!file.is_open()) return out;
    nlohmann::json json = nlohmann::json::parse(file, nullptr, false);
    if (!json.is_array()) return out;
    for (const auto &r : json)
        if (r.is_string()) out.push_back(r.get<std::string>());
    return out;
}

void SettingsManager::addRecentProject(const std::string &projectFile) {
    std::vector<std::string> recent = {projectFile};
    for (const auto &r : getRecentProjects())
        if (r != projectFile && recent.size() < 10) recent.push_back(r);
    std::ofstream outFile(OS::getConfigFolderLocation() + "Recent.json");
    outFile << nlohmann::json(recent).dump(4);
}
