#include "parser.hpp"
#include "types.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem.hpp>
#include <fstream>
#include <iomanip>
#include <log.hpp>
#include <memory>
#include <os.hpp>
#include <runtime.hpp>
#include <settings.hpp>
#include <unordered_map>
#include <unzip.hpp>
#if defined(__WIIU__) && defined(ENABLE_CLOUDVARS)
#include <whb/sdcard.h>
#endif

#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#ifdef ENABLE_CUSTOM_EXTENSIONS
#include <extensions/interface.hpp>
#include <extensions/meta.hpp>
#endif
#ifdef ENABLE_NATIVE_EXTENSIONS
#include <dlfcn.h>
#endif

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif

#ifdef ENABLE_CLOUDVARS
#include <ctime>
#include <net/cloud.hpp>
#include <random>
#include <sstream>
#include <version_config.h>

const uint64_t FNV_PRIME_64 = 1099511628211ULL;
const uint64_t FNV_OFFSET_BASIS_64 = 14695981039346656037ULL;

std::string Scratch::cloudUsername;
bool Scratch::cloudProject = false;

std::unique_ptr<CloudProvider> cloudConnection = nullptr;
#endif

#ifdef ENABLE_CLOUDVARS
void Parser::initCloud() {
    Log::log("initCloud: Starting cloud variable initialization");

    if (!OS::initWifi()) {
        Log::logWarning("initCloud: Network initialization failed, cannot connect to cloud variables.");
        return;
    }

    const std::string usernameFilename = OS::getScratchFolderLocation() + "cloud-username.txt";

    std::ifstream fileStream(usernameFilename.c_str());
    if (!fileStream.good()) {
        Log::log("initCloud: Generating new cloud username");
        std::random_device rd;
        std::ostringstream usernameStream;
        usernameStream << "player" << std::setw(7) << std::setfill('0') << rd() % 10000000;
        Scratch::cloudUsername = usernameStream.str();
        std::ofstream usernameFile;
        usernameFile.open(usernameFilename);
        if (usernameFile.good()) {
            usernameFile << Scratch::cloudUsername;
            usernameFile.close();
            Log::log("initCloud: Saved username to " + usernameFilename);
        } else {
            Log::logWarning("initCloud: Failed to open " + usernameFilename + " for writing");
        }
    } else {
        fileStream >> Scratch::cloudUsername;
    }
    fileStream.close();
    Log::log("initCloud: Cloud username is: " + Scratch::cloudUsername);

    std::string cloudProjectId;
    const sejson::Mut savedId = Unzip::getProjectFileSetting("cloudProjectId");
    if (savedId.is_string()) {
        const std::string value = savedId.get<std::string>();
        if (!value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); })) cloudProjectId = value;
        else Log::logWarning("initCloud: Ignoring invalid cloudProjectId setting.");
    }

    if (cloudProjectId.empty()) {
        uint64_t assetHash = FNV_OFFSET_BASIS_64;
        for (const auto &sprite : Scratch::sprites) {
            const auto mix = [&](const std::string &assetId) {
                for (char c : assetId) {
                    assetHash ^= static_cast<uint64_t>(static_cast<unsigned char>(c));
                    assetHash *= FNV_PRIME_64;
                }
            };
            for (const auto &costume : sprite->costumes)
                mix(costume.id);
            for (const auto &sound : sprite->sounds)
                mix(sound.id);
        }

        std::ostringstream hashId;
        hashId << "ScratchEverywhere/hash-" << std::hex << std::setw(16) << std::setfill('0') << assetHash;
        cloudProjectId = hashId.str();
    }
    const std::string cloudURL = SettingsManager::getConfigSettings().value("CloudVariableServer", "wss://clouddata.turbowarp.org/");

    Log::log("initCloud: Creating CloudProvider with URL " + cloudURL + " and project ID " + cloudProjectId);
    cloudConnection = std::make_unique<CloudProvider>(cloudURL, cloudProjectId, Scratch::cloudUsername, "ScratchEverywhere/" SE_VERSION_STRING " contact@grady.link");
    cloudConnection->onVariableUpdate([](const std::string &name, const std::string &value) {
        BlockExecutor::handleCloudVariableChange(name, value);
    });

    Log::log("initCloud: Connecting to cloud variables with id: " + cloudProjectId);
    cloudConnection->start();
}

void Parser::updateCloud() {
    if (cloudConnection) cloudConnection->drainUpdates();
}

void Parser::cleanupCloud() {
    if (cloudConnection) {
        Log::log("cleanupCloud: Disconnecting and cleaning up CloudProvider");
        cloudConnection->stop();
        cloudConnection.reset();
    }
    Scratch::cloudProject = false;
}
#endif

std::unordered_map<std::string, std::string> &Parser::getShadowBlocks() {
    static std::unordered_map<std::string, std::string> shadowBlocks;
    return shadowBlocks;
}

std::unordered_map<std::string, int> &Parser::getBranchBlocks() {
    static std::unordered_map<std::string, int> branchBlocks;
    return branchBlocks;
}

void Parser::loadUsernameFromSettings() {
    Scratch::customUsername = "Player";
    Scratch::useCustomUsername = false;

    sejson::Mut j = SettingsManager::getConfigSettings();

    if (j.contains("EnableUsername") && j["EnableUsername"].is_boolean()) {
        Scratch::useCustomUsername = j["EnableUsername"].get<bool>();
    }

    if (j.contains("Username") && j["Username"].is_string()) {
        bool hasNonSpace = false;
        for (char c : j["Username"].get<std::string>()) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                hasNonSpace = true;
            } else if (!std::isspace(static_cast<unsigned char>(c))) {
                break;
            }
        }
        if (hasNonSpace) Scratch::customUsername = j["Username"].get<std::string>();
        else Scratch::customUsername = "Player";
    }
}

bool Parser::logParsing = false;

void Parser::log(const std::string &message) {
    if (Parser::logParsing) {
        Log::log(message);
    }
}

void Parser::loadSprites(const sejson::Value &json, ProjectFormat format) {
    switch (format) {
    case ProjectFormat::SB3:
        loadSpritesSb3(json);
        return;
    case ProjectFormat::SB2:
        loadSpritesSb2(json);
        return;
    case ProjectFormat::SB1:
        Log::logCritical("Parser::loadSprites() called with ProjectFormat::SB1; SB1 projects must be handled by their own ProjectLoader, not Parser.", false);
        return;
    }
}

static constexpr std::array<std::string_view, 13> builtInExtensions = {"music", "pen", "videoSensing", "text2speech", "translate", "makeymakey", "microbit", "ev3", "boost", "wedo2", "goDirect", "coreExtensions", "nishiowoDectalk"};

bool Parser::loadExtensions(const sejson::Value &json) {
    bool hasNativeExts = false;
#if defined(ENABLE_NATIVE_EXTENSIONS) || defined(ENABLE_CUSTOM_EXTENSIONS) || defined(ENABLE_JS_EXTENSIONS)
    const std::string folder = OS::getScratchFolderLocation() + "extensions/";

#ifdef __APPLE__
    constexpr const char *libraryExtension = ".dylib";
#else
    constexpr const char *libraryExtension = ".so";
#endif
    if (!json.contains("extensions")) return false;
#ifdef ENABLE_JS_EXTENSIONS
    jsext::loadProjectStorage(json["extensionStorage"]);
    if (json.contains("extensionURLs") && json["extensionURLs"].is_object()) {
        std::vector<std::string> remoteUrls;
        for (const sejson::Value targetValue : json["extensions"]) {
            const std::string targetID = targetValue.get<std::string>();
            if (std::find(builtInExtensions.begin(), builtInExtensions.end(), targetID) != builtInExtensions.end()) continue;
            if (!json["extensionURLs"].contains(targetID) || !json["extensionURLs"][targetID].is_string() || jsext::existsLocally(targetID)) continue;
            const std::string url = json["extensionURLs"][targetID].get<std::string>();
            if (url.compare(0, 8, "https://") == 0 || url.compare(0, 7, "http://") == 0) remoteUrls.push_back(url);
        }
        if (!remoteUrls.empty()) jsext::approveRemoteUrls(remoteUrls);
    }
#endif
    for (const sejson::Value targetValue : json["extensions"]) {
        const std::string targetID = targetValue.get<std::string>();
        if (std::find(builtInExtensions.begin(), builtInExtensions.end(), targetID) != builtInExtensions.end()) continue;

#ifdef ENABLE_NATIVE_EXTENSIONS
        const std::string &nativePath = folder + targetID + libraryExtension;
        if (FileSystem::fileExists(nativePath)) {
            void *extensionHandle = dlopen(nativePath.c_str(), RTLD_NOW | RTLD_GLOBAL);
            if (!extensionHandle) {
                Log::logCritical("Failed to load native extension, '" + targetID + "', dlerror: " + dlerror(), false);
            } else {
                Log::log("Loaded native extension: " + targetID);
                hasNativeExts = true;
            }
            continue;
        }
#endif
#ifdef ENABLE_JS_EXTENSIONS
        if (jsext::loadById(targetID)) continue;
        if (json.contains("extensionURLs") && json["extensionURLs"].is_object() && json["extensionURLs"].contains(targetID) && json["extensionURLs"][targetID].is_string()) {
            if (jsext::loadFromUrl(targetID, json["extensionURLs"][targetID].get<std::string>())) continue;
        }
#endif
#ifdef ENABLE_CUSTOM_EXTENSIONS
        std::unique_ptr<extensions::Extension> loadedExt = nullptr;
        std::ifstream in;

        const auto &tryPath = [&](std::string path) {
            in.open(path, std::ios::binary | std::ios::in);
            auto result = extensions::parseMetadata(in);
            if (result.has_value() && result.value()->id == targetID) {
                loadedExt = std::move(result.value());
            } else {
                if (!result.has_value()) Log::logWarning("Error while loading extension metadata: " + result.error());
                in.close();
                in.clear();
            }
        };

        const std::string romFSPath = OS::getRomFSLocation() + "extensions/" + targetID + ".see";
#ifdef USE_BUNDLE
        bool fromBundle = false;

#ifdef __XBOX__
        // Try unpacked project folder first (from scratch location) on Xbox
        const std::string scratchExtensionsPath = OS::getScratchFolderLocation() + "project/extensions/" + targetID + ".see";
        if (Scratch::projectType == ProjectType::UNZIPPED && FileSystem::fileExists(scratchExtensionsPath)) {
            std::ifstream luaFileStream(scratchExtensionsPath, std::ios::binary | std::ios::in);
            extensions::parseMetadata(luaFileStream);
        }
#endif
        // Try ROMFS bundle path
        std::unique_ptr<bundle::istream> bundleStream = nullptr;
        auto assets = Bundle::assets();
        if (auto entry = assets.find(romFSPath)) {
            bundleStream = std::make_unique<bundle::istream>(assets.open(*entry));
            auto result = extensions::parseMetadata(*bundleStream);
            if (result.has_value() && result.value()->id == targetID) {
                loadedExt = std::move(result.value());
                fromBundle = true;
            } else if (!result.has_value()) {
                Log::logWarning("Error while loading extension metadata: " + result.error());
            }
        }
#else
        if (FileSystem::fileExists(romFSPath)) {
            tryPath(romFSPath);
        }
#endif

        const std::string luaPath = folder + targetID + ".see";
        if (FileSystem::fileExists(luaPath) && !loadedExt) {
            tryPath(luaPath);
        }

        if (!loadedExt) {
            const auto &scanDirectory = [&](std::string path) {
                auto files = FileSystem::listDirectory(path);
                if (files.has_value()) {
                    for (const auto &file : files.value()) {
                        if (file.size() < 4) continue;
                        if (file.compare(file.size() - 4, 4, ".see") != 0) continue;

                        in.open(path + "/" + file, std::ios::binary | std::ios::in);
                        auto result = extensions::parseMetadata(in);

                        if (result.has_value() && result.value()->id == targetID) {
                            loadedExt = std::move(result.value());
                            break;
                        }
                        if (!result.has_value()) Log::logWarning("Error while loading extension metadata: " + result.error());
                        in.close();
                        in.clear();
                    }
                }
            };

#if !defined(USE_BUNDLE) // I'm lazy, someone else can add this in the future.
            scanDirectory(OS::getRomFSLocation() + "extensions");
#endif
            if (!loadedExt) {
                scanDirectory(folder);
            }
        }

        if (loadedExt) {
#ifdef USE_BUNDLE
            if (fromBundle) {
                extensions::loadLua(loadedExt.get(), *bundleStream);
            } else
#endif
            {
                extensions::loadLua(loadedExt.get(), in);
            }
            Scratch::extensions.push_back(std::move(loadedExt));
            if (in.is_open()) in.close();
            Log::log("Successfully loaded Lua extension: " + targetID);
            continue;
        }

        if (in.is_open()) in.close();
        Log::logError("Failed to find extension: " + targetID);
#endif
    }

#ifdef ENABLE_CUSTOM_EXTENSIONS
    extensions::registerHandlers();
#endif
#endif
    return hasNativeExts;
}
