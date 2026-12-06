#include "seasonal.hpp"
#include <cstdlib>
#include <ctime>
#include <settings.hpp>
#include <string>

bool Seasonal::isChristmas() {
    if (const char *forced = std::getenv("SE_SEASON")) return std::string(forced) == "christmas";

    const nlohmann::json settings = SettingsManager::getConfigSettings();
    if (settings.contains("SeasonalFeatures") && settings["SeasonalFeatures"].is_boolean() && !settings["SeasonalFeatures"].get<bool>()) return false;

    static int cachedMonth = -1;
    if (cachedMonth < 0) {
        const std::time_t now = std::time(nullptr);
        const std::tm *local = std::localtime(&now);
        cachedMonth = local != nullptr ? local->tm_mon : 0;
    }
    return cachedMonth == 11;
}
