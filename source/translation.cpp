#include "translation.hpp"
#include "os.hpp"
#include "settings.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <random>
#include <se_json.hpp>
#include <seasonal.hpp>
#include <sstream>
#include <time.hpp>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#elif defined(__ANDROID__)
#include <android/asset_manager.h>
extern AAssetManager *g_assetManager;
#endif

static constexpr const char *defaultLanguage = "en_us";

static std::vector<sejson::Doc> translationChain;
static std::vector<std::string> splashTexts;
static TranslationManager::LanguageInfo loadedLanguage;

static bool readAsset(const std::string &path, std::string &out) {
#ifdef USE_BUNDLE
    auto assets = Bundle::assets();
    auto found = assets.find(path);
    if (!found) return false;
    out = assets.load_text(found.value());
    return true;
#elif defined(__ANDROID__)
    AAsset *asset = AAssetManager_open(g_assetManager, path.c_str(), AASSET_MODE_BUFFER);
    if (!asset) return false;
    size_t length = AAsset_getLength(asset);
    out.resize(length);
    AAsset_read(asset, out.data(), length);
    AAsset_close(asset);
    return true;
#else
    std::ifstream file(path);
    if (!file.is_open()) return false;
    std::stringstream buffer;
    buffer << file.rdbuf();
    out = buffer.str();
    return true;
#endif
}

const TranslationManager::LanguageInfo &TranslationManager::getLoadedLanguage() {
    return loadedLanguage;
}

const std::vector<TranslationManager::LanguageInfo> TranslationManager::getLanguages() {
    std::vector<LanguageInfo> ret;

    std::string text;
    if (!readAsset(OS::getRomFSLocation() + "gfx/translations/languages.json", text)) return ret;
    const sejson::Doc doc = sejson::Doc::parse(text);
    if (!doc.root().is_object()) return ret;

    for (const auto &[keyView, value] : doc.root().items()) {
        const std::string key(keyView);
        LanguageInfo info{static_cast<unsigned int>(ret.size()), key, key, {}};
        if (value.is_string()) {
            info.name = value.get<std::string>();
        } else if (value.is_object()) {
            info.name = value.value("name", key);
            if (value.contains("fallbacks") && value["fallbacks"].is_array()) {
                for (const auto &fallback : value["fallbacks"]) {
                    if (fallback.is_string()) info.fallbacks.push_back(fallback.get<std::string>());
                }
            }
        }
        ret.push_back(std::move(info));
    }

    return ret;
}

void TranslationManager::loadLanguage(std::string language) {
    if (language == "") language = SettingsManager::getConfigSettings().value("Language", defaultLanguage);

    const auto languages = getLanguages();
    auto findLanguage = [&languages](const std::string &key) {
        return std::find_if(languages.begin(), languages.end(), [&key](const LanguageInfo &info) { return info.key == key; });
    };

    auto it = findLanguage(language);
    if (it == languages.end()) it = findLanguage(defaultLanguage);
    if (it != languages.end()) loadedLanguage = *it;
    else loadedLanguage = {0, language, language, {}};

    std::vector<std::string> order;
    auto visit = [&order](const std::string &key) {
        if (std::find(order.begin(), order.end(), key) == order.end()) order.push_back(key);
    };
    visit(loadedLanguage.key);
    for (size_t i = 0; i < order.size(); i++) {
        auto info = findLanguage(order[i]);
        if (info == languages.end()) continue;
        for (const auto &fallback : info->fallbacks)
            visit(fallback);
    }
    visit(defaultLanguage);

    translationChain.clear();
    splashTexts.clear();

    for (const auto &key : order) {
        const std::string base = OS::getRomFSLocation() + "gfx/translations/" + key;
        std::string text;

        if (readAsset(base + ".json", text)) {
            sejson::Doc doc = sejson::Doc::parse(text);
            if (doc.root().is_object()) translationChain.push_back(std::move(doc));
        }

        if (splashTexts.empty() && readAsset(base + ".splashes.txt", text)) {
            std::istringstream stream(text);
            std::string line;
            while (std::getline(stream, line)) {
                if (!line.empty()) splashTexts.push_back(line);
            }
        }
    }
}

const std::string TranslationManager::getTranslation(const std::string &translationKey) {
    for (const auto &keys : translationChain) {
        const sejson::Value v = keys.root()[translationKey];
        if (v.is_string() && !v.str().empty()) return std::string(v.str());
    }
    return translationKey;
}

const std::string TranslationManager::getProjectTranslation(const std::string &translationKey) {
    std::string text = getTranslation(translationKey);
    const size_t at = text.find("{project}");
    if (at != std::string::npos) {
        std::string name = Unzip::getProjectName();
        if (name.empty()) name = getTranslation("ui.popup.thisProject");
        text.replace(at, 9, name);
    }
    return text;
}

const std::string TranslationManager::getSplashText() {
    constexpr const char *fallback = "Everywhere!";

    if (splashTexts.empty()) {
        return fallback;
    }

    static std::mt19937 rng(static_cast<unsigned int>(TimeSE::getUnixSeconds()));
    std::uniform_int_distribution<size_t> dist(0, splashTexts.size() - 1);

    std::string splash = splashTexts[dist(rng)];

    if (Seasonal::isChristmas() && std::uniform_int_distribution<int>(0, 9)(rng) == 0) {
        splash = getTranslation("splash.christmas");
    }

    // Replace {PlatformName} and {UserName} placeholders with actual values
    const std::string platformPlaceholder = "{PlatformName}";
    const std::string platform = OS::getPlatform();

    const std::string usernamePlaceholder = "{UserName}";
    std::string username = OS::getUsername();
    sejson::Mut json = SettingsManager::getConfigSettings();
    if (json.contains("EnableUsername") && json["EnableUsername"].is_boolean() && json["EnableUsername"].get<bool>()) {
        if (json.contains("Username") && json["Username"].is_string()) {
            std::string customUsername = json["Username"].get<std::string>();
            if (!customUsername.empty()) {
                username = customUsername;
            }
        }
    }

    size_t pos = 0;

    while ((pos = splash.find(platformPlaceholder, pos)) != std::string::npos) {
        splash.replace(pos, platformPlaceholder.size(), platform);
        pos += platform.size(); // move past replacement
    }

    pos = 0;
    while ((pos = splash.find(usernamePlaceholder, pos)) != std::string::npos) {
        splash.replace(pos, usernamePlaceholder.size(), username);
        pos += username.size(); // move past replacement
    }

    return splash;
}
