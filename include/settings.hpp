#pragma once
#include <se_export.hpp>
#include <se_json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace SettingsManager {

SE_EXPORT sejson::Mut getConfigSettings();
SE_EXPORT void saveConfigSettings(const sejson::Mut &json);
SE_EXPORT void saveConfigChanges(const sejson::Mut &edited, const sejson::Mut &original);

SE_EXPORT std::vector<std::string> getRecentProjects();
SE_EXPORT void addRecentProject(const std::string &projectFile);
SE_EXPORT std::unordered_map<std::string, long> getPlayedTimes();
SE_EXPORT std::string getProjectSort();
SE_EXPORT void setProjectSort(const std::string &mode);
SE_EXPORT void renameRecentProject(const std::string &oldFile, const std::string &newFile);
SE_EXPORT void removeRecentProject(const std::string &projectFile);

SE_EXPORT sejson::Mut getProjectSettings(const std::string &projectName);
SE_EXPORT void saveProjectSettings(const sejson::Mut &json, const std::string &projectName);

SE_EXPORT sejson::Mut getProjectDefaults();
SE_EXPORT void saveProjectDefaults(const sejson::Mut &defaults);

}; // namespace SettingsManager
