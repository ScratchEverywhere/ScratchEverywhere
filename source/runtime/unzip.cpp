#include "unzip.hpp"
#include "input.hpp"
#include "os.hpp"
#include "parser.hpp"
#include "renderer.hpp"
#include "runtime.hpp"
#include "translation.hpp"
#include <algorithm>
#include <atomic>
#include <bytecode_cache.hpp>
#ifdef ENABLE_DOWNLOAD
#include <install_index.hpp>
#endif
#include <cctype>
#include <cstring>
#include <ctime>
#include <errno.h>
#include <extension_assets.hpp>
#include <filesystem.hpp>
#include <fstream>
#include <icon_snapshot.hpp>
#include <image.hpp>
#include <istream>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <menuManager.hpp>
#include <popupMenu.hpp>
#include <random>
#include <settings.hpp>
#include <sys/stat.h>
#include <sys/types.h>
#include <timer.hpp>
#include <vector>
#ifdef __PLAYDATE__
#include <audio/playdate/audio_convert.hpp>
#include <memory>
#endif

#ifdef RENDERER_XBOX
#include <renderers/xbox/image_xbox.hpp>
#endif
#ifdef __VFLASH__
#include <vflash/draw.h>
#include <vflash/loading.h>
#include <vflash/video.h>
static bool s_vflashLoadingActive = false;
static unsigned s_vflashLoadingProgress = 0;

// The V.Flash build has no menu to fall back to, so a disc without a project stops here.
[[noreturn]] static void showNoProjectScreen() {
    const auto drawCentered = [](vflash_framebuffer_t &fb, const std::string &text, int y, uint32_t rgb, int scale) {
        constexpr int glyphAdvance = 6;
        draw_text(&fb, (VFLASH_WIDTH - static_cast<int>(text.size()) * glyphAdvance * scale) / 2, y, text.c_str(), rgb, scale);
    };
    vflash_framebuffer_t fb;
    if (vflash_video_init(&fb)) {
        draw_clear(&fb, 0x00184A);
        drawCentered(fb, "No project on this disc", 100, 0xFFFFFF, 2);
        drawCentered(fb, "Set SE_VFLASH_PROJECT when building it", 128, 0x90B0D0, 1);
        vflash_video_present(&fb);
    }
    while (true) {
    }
}
#endif

#if defined(_WIN32) && !defined(__XBOX__)
#define NOMINMAX
#include <windows.h>
#elif !defined(__VFLASH__)
#include <dirent.h>
#endif

#if defined(ENABLE_LOADSCREEN) || defined(ENABLE_MENU)
#include <thread.hpp>
#endif

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#include <sstream>
#endif

SE_Mutex &unzipStateMutex() {
    static SE_Mutex mutex;
    return mutex;
}

UnzipShared<int> Unzip::projectOpened = 0;
static std::string s_loadingState;

void Unzip::setLoadingState(const std::string &state) {
    unzipStateMutex().lock();
    s_loadingState = state;
    unzipStateMutex().unlock();
#ifdef __VFLASH__
    if (s_vflashLoadingActive && vflash_video_tiled_address() == 0) {
        s_vflashLoadingProgress = std::min(60u, s_vflashLoadingProgress + 15u);
        vflash_loading_set_progress(s_vflashLoadingProgress);
        const char *label = state.c_str();
        if (state == "ui.loading.opening") label = "Opening project...";
        else if (state == "ui.loading.unzipping") label = "Unzipping project...";
        else if (state == "ui.loading.sprites") label = "Loading sprites...";
        else if (state == "ui.loading.images") label = "Loading images...";
        else if (state == "ui.loading.finish") label = "Ready";
        vflash_loading_set_status(label);
        vflash_loading_render();
    }
#endif
}

std::string Unzip::getLoadingState() {
    unzipStateMutex().lock();
    const std::string copy = s_loadingState;
    unzipStateMutex().unlock();
    return copy;
}

UnzipShared<bool> Unzip::threadFinished = false;
std::string Unzip::filePath = "";
std::unique_ptr<ZipArchive> Unzip::zipArchive;
Unzip::ZipBuffer Unzip::zipBuffer;
std::unique_ptr<ProjectLoader> Unzip::loader;
std::optional<ProjectFormat> Unzip::unpackedFormatHint;
ProjectFormat Unzip::currentFormat = ProjectFormat::SB3;
UnzipShared<bool> Unzip::UnpackedInSD = false;

std::string Unzip::getProjectName() {
    std::string path = filePath;
    while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
        path.pop_back();

    const size_t slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);

    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot != 0) {
        std::string extension = name.substr(dot);
        for (char &c : extension)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (extension == ".sb3" || extension == ".sb2" || extension == ".sb")
            name.erase(dot);
    }
    return name;
}

ProjectFormat Unzip::detectFormat(const std::string &path) {
    if (Unzip::unpackedFormatHint.has_value()) {
        ProjectFormat format = *Unzip::unpackedFormatHint;
        Unzip::unpackedFormatHint.reset();
        return format;
    }

    const auto hasExtension = [&](const std::string &ext) {
        return path.size() >= ext.size() && path.compare(path.size() - ext.size(), ext.size(), ext) == 0;
    };

    if (hasExtension(".sb2")) return ProjectFormat::SB2;
    if (hasExtension(".sb")) return ProjectFormat::SB1;
    return ProjectFormat::SB3;
}

std::string Unzip::resolveZipProjectPath(const std::string &baseNoExt, ProjectFormat &format) {
    if (FileSystem::fileExists(baseNoExt + ".sb3")) {
        format = ProjectFormat::SB3;
        return baseNoExt + ".sb3";
    }
    if (FileSystem::fileExists(baseNoExt + ".sb2")) {
        format = ProjectFormat::SB2;
        return baseNoExt + ".sb2";
    }
    if (FileSystem::fileExists(baseNoExt + ".sb")) {
        format = ProjectFormat::SB1;
        return baseNoExt + ".sb";
    }
    format = ProjectFormat::SB3;
    return "";
}

int Unzip::openFile(std::istream *&file, ProjectFormat format) {
    Log::log("Unzipping " + Unzip::filePath);

    // load Scratch project into memory
    Log::log("Loading SB3 into memory...");
    std::string embeddedFilename = "project.sb3";
    std::string unzippedPath = "project/project.json";

    embeddedFilename = OS::getRomFSLocation() + embeddedFilename;
    unzippedPath = OS::getRomFSLocation() + unzippedPath;

#ifdef USE_BUNDLE
    auto project = Bundle::project();
#endif

    // Unzipped Project in romfs:/
    const std::string cachePath = OS::getRomFSLocation() + "project/bytecode.cache";
#ifdef USE_BUNDLE
    if (auto entry = project.find(unzippedPath)) {
        file = new std::istringstream(project.load_text(*entry));
    } else if (auto cacheEntry = project.find(cachePath)) {
        file = new std::istringstream(project.load_text(*cacheEntry), std::ios::in | std::ios::binary);
    }
#else
    file = new std::ifstream(unzippedPath, std::ios::binary | std::ios::ate);
    if (!*file) {
        delete file;
        file = new std::ifstream(cachePath, std::ios::binary | std::ios::ate);
    }
#endif
    Scratch::projectType = ProjectType::UNZIPPED;
    if (file != nullptr) {
        if (*file) return 1;
        else {
            delete file;
            file = nullptr;
        }
    }
    // .sb3 Project in romfs:/
    Log::logWarning("No unzipped project, trying embedded.");
    Scratch::projectType = ProjectType::EMBEDDED;
#ifdef USE_BUNDLE
    if (auto entry = project.find(embeddedFilename)) {
        file = new std::istringstream(project.load_text(*entry));
        file->seekg(0, std::ios::end);
    }
#else
    file = new std::ifstream(embeddedFilename, std::ios::binary | std::ios::ate);
#endif
    if (file != nullptr) {
        if (*file) {
            Unzip::filePath = embeddedFilename;
            return 1;
        } else {
            delete file;
            file = nullptr;
        }
    }
    Scratch::projectType = ProjectType::UNEMBEDDED;
    if (filePath.empty()) return -1;

    // SD card Project
    Log::logWarning("No embedded SB3 project, loading SD card project.");

    if (format == ProjectFormat::SB1) {
        Log::log(".sb project in SD card");
        file = new std::ifstream(filePath, std::ios::binary | std::ios::ate);
        if (file == nullptr || !(*file)) {
            Log::logCritical("Couldnt find Scratch project file: " + filePath + " jinkies.", true);
            return 0;
        }
        return 1;
    }

    if (filePath.size() >= 4 && (filePath.compare(filePath.size() - 4, 4, ".sb3") == 0 || filePath.compare(filePath.size() - 4, 4, ".sb2") == 0)) {
        Log::log("Normal packed project in SD card");
        file = new std::ifstream(filePath, std::ios::binary | std::ios::ate);
        if (file == nullptr || !(*file)) {
            Log::logCritical("Couldnt find Scratch project file: " + filePath + " jinkies.", true);
            return 0;
        }

        return 1;
    }
    Scratch::projectType = ProjectType::UNZIPPED;
    Log::log("Unpacked project in SD card");
    // check if Unpacked Project.
    const std::string jsonFile = filePath + "/project.json";
    const std::string cacheFile = filePath + "/bytecode.cache";
    bool preferCache = false;
    if (BytecodeCache::isCompleteCacheFile(cacheFile)) {
        struct stat cacheStat, jsonStat;
        if (stat(cacheFile.c_str(), &cacheStat) == 0) preferCache = stat(jsonFile.c_str(), &jsonStat) != 0 || cacheStat.st_mtime >= jsonStat.st_mtime;
    }
    file = new std::ifstream(preferCache ? cacheFile : jsonFile, std::ios::binary | std::ios::ate);
    if (file == nullptr || !(*file)) {
        delete file;
        file = new std::ifstream(preferCache ? jsonFile : cacheFile, std::ios::binary | std::ios::ate);
    }
    if (file == nullptr || !(*file)) {
        Log::logCritical("Couldnt open unpacked Scratch project: " + filePath, true);
        return 0;
    }
    filePath = filePath + "/";
    UnpackedInSD = true;

    return 1;
}

void projectLoaderThread(void *data) {
    Unzip::openScratchProject(NULL);
}

void loadInitialImages() {
    Unzip::setLoadingState(TranslationManager::getTranslation("ui.loading.images"));
#ifdef __VFLASH__
    const size_t totalSprites = Scratch::sprites.size();
    size_t spriteIdx = 0;
#endif
    for (auto &currentSprite : Scratch::sprites) {
        Scratch::loadCurrentCostumeImage(currentSprite);
#ifdef __VFLASH__
        spriteIdx++;
        if (s_vflashLoadingActive && vflash_video_tiled_address() == 0 && (spriteIdx % 4 == 0 || spriteIdx == totalSprites)) {
            vflash_loading_set_progress(60u + static_cast<unsigned>((spriteIdx * 35u) / totalSprites));
            vflash_loading_render();
        }
#endif
    }
}

#ifdef ENABLE_MENU
namespace {
SE_Mutex &promptMutex() {
    static SE_Mutex mutex;
    return mutex;
}
std::string promptText;
std::atomic<int> promptState{0};
std::atomic<int> promptType{static_cast<int>(PopupType::AllowDenyRemember)};
std::atomic<int> promptAnswer{0};
std::atomic<bool> mainThreadServesPrompts{false};

int showPopup(PopupType type, const std::string &message) {
    const MenuId previous = MenuManager::currentMenu;
    const bool couldChangeTabs = MenuManager::canChangeTabs;

    MenuManager::unloadMenu(MenuId::PopupMenu);
    auto created = std::make_unique<PopupMenu>(type, message);
    PopupMenu *popup = created.get();
    MenuManager::loadedMenus[MenuId::PopupMenu] = std::move(created);
    MenuManager::changeMenu(MenuId::PopupMenu);

    while (Render::appShouldRun() && popup->accepted == -1) {
        Render::beginFrame(1, 0, 0, 0);
        Input::getInput();
        MenuManager::render();
        Render::endFrame();
    }

    const int answer = popup->accepted;

    MenuManager::canChangeTabs = couldChangeTabs;
    MenuManager::changeMenu(previous);
    MenuManager::unloadMenu(MenuId::PopupMenu);
    return answer == -1 ? 0 : answer;
}

int askPopup(PopupType type, const std::string &text) {
    if (Render::currentRenderer == Renderers::Headless) return 0;
    if (!mainThreadServesPrompts.load()) return showPopup(type, text);

    promptMutex().lock();
    promptText = text;
    promptType = static_cast<int>(type);
    promptMutex().unlock();
    promptState = 1;
    while (promptState.load() != 2)
        SE_Thread::sleep(10);
    const int answer = promptAnswer.load();
    promptState = 0;
    return answer;
}

void servePrompt() {
    if (promptState.load() != 1) return;
    promptMutex().lock();
    const std::string text = promptText;
    const PopupType type = static_cast<PopupType>(promptType.load());
    promptMutex().unlock();
    promptAnswer = showPopup(type, text);
    promptState = 2;
}
} // namespace
#endif

int Unzip::askAllowDeny(const std::string &text) {
#ifdef ENABLE_MENU
    return askPopup(PopupType::AllowDenyRemember, text);
#else
    (void)text;
    return 0;
#endif
}

int Unzip::askAcceptOrCancel(const std::string &text) {
#ifdef ENABLE_MENU
    return askPopup(PopupType::AcceptOrCancel, text);
#else
    (void)text;
    return 0;
#endif
}

#ifdef __PLAYDATE__
namespace {
enum class LoadStage { Open,
                       Images,
                       Music,
                       Finish };
LoadStage loadStage = LoadStage::Open;
size_t nextImageSprite = 0;
constexpr int StepBudgetMs = 1500;
#ifdef ENABLE_AUDIO
bool audioListed = false;
std::vector<std::string> audioToConvert;
std::unique_ptr<PlaydateAudio::Converter> audioConverter;
#endif
} // namespace

static Timer stagedLoadTimer;

void Unzip::beginStagedLoad() {
    stagedLoadTimer.start();
    Unzip::threadFinished = false;
    Unzip::projectOpened = 0;
    loadStage = LoadStage::Open;
    nextImageSprite = 0;
#ifdef ENABLE_AUDIO
    audioListed = false;
    audioToConvert.clear();
    audioConverter.reset();
#endif
}

Unzip::LoadStep Unzip::stepStagedLoad() {
    switch (loadStage) {
    case LoadStage::Open:
        openScratchProject(nullptr);
        if (projectOpened != 1) return LoadStep::Failed;
        Log::log("Project opened after " + std::to_string(static_cast<int>(stagedLoadTimer.getTimeMs())) + " ms");
        setLoadingState(TranslationManager::getTranslation("ui.loading.images"));
        loadStage = LoadStage::Images;
        return LoadStep::Working;
    case LoadStage::Images: {
        Timer budget;
        while (nextImageSprite < Scratch::sprites.size()) {
            Scratch::loadCurrentCostumeImage(Scratch::sprites[nextImageSprite++]);
            if (budget.hasElapsed(StepBudgetMs)) return LoadStep::Working;
        }
        Log::log("Images loaded after " + std::to_string(static_cast<int>(stagedLoadTimer.getTimeMs())) + " ms");
        loadStage = LoadStage::Music;
        return LoadStep::Working;
    }
    case LoadStage::Music: {
#ifdef ENABLE_AUDIO
        if (!audioListed) {
            audioListed = true;
            if (Unzip::UnpackedInSD) {
                const auto files = FileSystem::listDirectory(Unzip::filePath);
                if (files.has_value()) {
                    for (const std::string &name : *files) {
                        if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".mp3") != 0) continue;
                        const std::string path = Unzip::filePath + name;
                        if (!PlaydateAudio::cacheValid(PlaydateAudio::cachePath(path))) audioToConvert.push_back(path);
                    }
                }
            }
        }
        if (!audioConverter && !audioToConvert.empty()) {
            const std::string path = audioToConvert.back();
            audioToConvert.pop_back();
            audioConverter = std::make_unique<PlaydateAudio::Converter>();
            Log::log("Converting audio " + path);
            if (!audioConverter->begin(path)) {
                Log::logWarning("Could not convert audio " + path);
                audioConverter.reset();
            }
            return LoadStep::Working;
        }
        if (audioConverter) {
            const auto status = audioConverter->step(StepBudgetMs);
            if (status == PlaydateAudio::Converter::Status::Working) {
                setLoadingState(TranslationManager::getTranslation("ui.loading.audio") + " " + std::to_string(audioConverter->seconds()) + " s");
                return LoadStep::Working;
            }
            if (status == PlaydateAudio::Converter::Status::Failed) Log::logWarning("Could not convert audio");
            else Log::log("Audio converted after " + std::to_string(static_cast<int>(stagedLoadTimer.getTimeMs())) + " ms");
            audioConverter.reset();
            return LoadStep::Working;
        }
#endif
        loadStage = LoadStage::Finish;
        return LoadStep::Working;
    }
    case LoadStage::Finish:
        MenuManager::changeMenu(MenuId::Ingame);
        UI::Theme::loadIngameFonts();
        Log::log("Project loaded in " + std::to_string(static_cast<int>(stagedLoadTimer.getTimeMs())) + " ms");
        return LoadStep::Done;
    }
    return LoadStep::Failed;
}
#endif

bool Unzip::load() {
    Unzip::threadFinished = false;
    Unzip::projectOpened = 0;

#if defined(ENABLE_LOADSCREEN) && defined(ENABLE_MENU)

    SE_Thread projectThread;
    constexpr size_t loaderStackSize = 0x40000;
    mainThreadServesPrompts = true;
    if (projectThread.create(projectLoaderThread, nullptr, loaderStackSize, 0, -1, "ProjectLoader")) {
        MenuManager::changeMenu(MenuId::LoadingMenu);
        while (!Unzip::threadFinished) {
            servePrompt();
            Render::beginFrame(1, 0, 0, 0);
            MenuManager::render();
            Render::endFrame();
        }

        MenuManager::toUnload = MenuId::LoadingMenu;
        projectThread.join();
        mainThreadServesPrompts = false;

        if (Unzip::projectOpened != 1) {
            return false;
        }
        MemoryMonitor::logStats("before loadInitialImages");
        loadInitialImages();
        MemoryMonitor::logStats("after loadInitialImages");
    } else {
        mainThreadServesPrompts = false;
        Unzip::openScratchProject(nullptr);
        if (Unzip::projectOpened != 1) {
            return false;
        }
        MemoryMonitor::logStats("before loadInitialImages");
        loadInitialImages();
        MemoryMonitor::logStats("after loadInitialImages");
    }

#else
    // Non-threaded loading fallback
#ifdef __VFLASH__
    if (vflash_video_tiled_address() == 0) {
        vflash_loading_config_t cfg = {
            "ScratchEverywhere!",
            "V.Flash Port",
            "Loading Scratch Project",
            nullptr};
        s_vflashLoadingProgress = 5u;
        vflash_loading_init_ex(&cfg);
        s_vflashLoadingActive = true;
    }
#endif
    Unzip::openScratchProject(nullptr);
    if (Unzip::projectOpened != 1) {
#ifdef __VFLASH__
        if (s_vflashLoadingActive && vflash_video_tiled_address() == 0) {
            vflash_loading_finish();
            s_vflashLoadingActive = false;
        }
        if (Unzip::projectOpened == -3) showNoProjectScreen();
#endif
        return false;
    }
    loadInitialImages();
#ifdef __VFLASH__
    if (s_vflashLoadingActive && vflash_video_tiled_address() == 0) {
        vflash_loading_finish();
        s_vflashLoadingActive = false;
    }
#endif
#endif

#ifdef __3DS__
    Render::beginFrame(0, 0, 0, 0);
    Render::beginFrame(1, 0, 0, 0);
    Render::endFrame(false);
#endif
    MenuManager::changeMenu(MenuId::Ingame);
    UI::Theme::loadIngameFonts();
    return true;
}

void Unzip::openScratchProject(void *arg) {
    setLoadingState(TranslationManager::getTranslation("ui.loading.opening"));
    Unzip::UnpackedInSD = false;
    std::istream *file = nullptr;

    ProjectFormat format = Unzip::detectFormat(Unzip::filePath);
    Unzip::currentFormat = format;

    int isFileOpen = openFile(file, format);
    if (isFileOpen == 0) {
        Log::logCritical("Failed to open Scratch project.", true);
        Unzip::projectOpened = -1;
        Unzip::threadFinished = true;
        return;
    } else if (isFileOpen == -1) {
        Log::log("Main Menu activated.");
        Unzip::projectOpened = -3;
        Unzip::threadFinished = true;
        return;
    }

    setLoadingState(TranslationManager::getTranslation("ui.loading.unzipping"));
    Unzip::loader = createProjectLoader(format);
    Log::log("Project loader created; reading archive...");
    MemoryMonitor::logStats("before loader->load");
    bool loaded = Unzip::loader->load(file);
    delete file;
    file = nullptr;
    MemoryMonitor::logStats("after loader->load");
    if (!loaded) {
        Log::logCritical("Failed to load Scratch project.", false);
        Unzip::projectOpened = -2;
        Unzip::threadFinished = true;
        return;
    }

#ifdef RENDERER_XBOX
    if (Render::currentRenderer == Renderers::Xbox) {
        Log::log("Precaching project textures...");
        Image_Xbox::precacheProjectTextures();
        Log::log("Project texture precache finished.");
        MemoryMonitor::logStats("after precacheProjectTextures");
    }
#endif

    Unzip::projectOpened = 1;
    Unzip::threadFinished = true;
    return;
}

std::vector<std::string> Unzip::getProjectFiles(const std::string &directory) {
    struct stat dirStat;

    if (stat(directory.c_str(), &dirStat) != 0) {
        Log::logWarning("Directory does not exist! " + directory);
        auto potentialError = FileSystem::createDirectory(directory);
        if (!potentialError.has_value()) Log::logWarning("Failed to create directory, " + directory + ", " + potentialError.error());
        return {};
    }

    if (!(dirStat.st_mode & S_IFDIR)) {
        Log::logWarning("Path is not a directory! " + directory);
        return {};
    }

    auto projectFiles = FileSystem::listDirectory(directory);
    if (!projectFiles.has_value()) {
        Log::logCritical("Error while reading project files: " + projectFiles.error(), true);
        return {};
    }

    projectFiles.value().erase(std::remove_if(projectFiles.value().begin(), projectFiles.value().end(), [](const std::string &file) {
                                   const auto hasExtension = [&](const std::string &ext) {
                                       return file.size() >= ext.size() && file.compare(file.size() - ext.size(), ext.size(), ext) == 0;
                                   };
                                   const auto hasPrefix = [&](const std::string &pre) -> bool {
                                       return file.size() >= pre.size() && file.compare(0, pre.size(), pre) == 0;
                                   };
                                   return hasPrefix("._") || (!hasExtension(".sb3") && !hasExtension(".sb2") && !hasExtension(".sb"));
                               }),
                               projectFiles.value().end());

    std::sort(projectFiles.value().begin(), projectFiles.value().end(), [](const std::string &a, const std::string &b) {
        return std::lexicographical_compare(
            a.begin(), a.end(),
            b.begin(), b.end(),
            [](char x, char y) { return std::tolower(x) < std::tolower(y); });
    });

    return projectFiles.value();
}

bool Unzip::isReservedFolderName(const std::string &name) {
    return name == "cache" || name == "savestates" || name == "extensions" || name == "assets" || name == "project";
}

std::string Unzip::sanitizeGroupName(const std::string &name) {
    std::string out;
    for (char c : name) {
        if (static_cast<unsigned char>(c) < 32 || std::strchr("/\\:*?\"<>|", c)) continue;
        out += c;
    }
    const auto isTrim = [](char c) { return c == ' ' || c == '.'; };
    while (!out.empty() && isTrim(out.back()))
        out.pop_back();
    size_t start = 0;
    while (start < out.size() && isTrim(out[start]))
        start++;
    out = out.substr(start);
    if (isReservedFolderName(out)) return "";
    return out;
}

static constexpr const char *iconExtensions[] = {
#ifdef ENABLE_BITMAP
    "png",
    "jpg",
    "jpeg",
    "bmp",
    "gif",
    "tga",
#endif
#ifdef ENABLE_SVG
    "svg",
#endif
};

static bool isIconExtension(const std::string &extension) {
    for (const char *supported : iconExtensions)
        if (extension == supported) return true;
    return false;
}

static std::string cachedIconStem(const std::string &projectPath) {
    return Unzip::unpackedFolderFor(projectPath) + ".icon.";
}

std::string Unzip::findExternalIcon(const std::string &projectPath) {
    const size_t dot = projectPath.find_last_of('.');
    const std::string stem = OS::getScratchFolderLocation() + (dot == std::string::npos || dot < projectPath.find_last_of('/') + 1 ? projectPath : projectPath.substr(0, dot));
    for (const char *extension : iconExtensions) {
        const std::string candidate = stem + "." + extension;
        if (FileSystem::fileExists(candidate)) return candidate;
    }
    return "";
}

std::string Unzip::findCachedIcon(const std::string &projectPath) {
    const std::string stem = cachedIconStem(projectPath);
    for (const char *extension : iconExtensions) {
        const std::string candidate = stem + extension;
        if (FileSystem::fileExists(candidate)) return candidate;
    }
    return "";
}

std::string Unzip::findProjectIcon(const std::string &projectPath) {
#if defined(__NDS__)
    return "";
#endif
    const std::string external = findExternalIcon(projectPath);
    return external.empty() ? findCachedIcon(projectPath) : external;
}

void Unzip::clearCachedIcon(const std::string &projectPath) {
    const std::string stem = cachedIconStem(projectPath);
    for (const char *extension : iconExtensions)
        FileSystem::removeFile(stem + extension);
}

void Unzip::cacheProjectIcon() {
#if defined(__NDS__)
    return;
#endif
    const std::string root = OS::getScratchFolderLocation();
    std::string path = filePath;
    while (!path.empty() && path.back() == '/')
        path.pop_back();
    if (path.compare(0, root.size(), root) != 0) return;

    const std::string cacheRoot = root + "cache/";
    std::string projectPath;
    if (path.compare(0, cacheRoot.size(), cacheRoot) == 0) {
        projectPath = path.substr(cacheRoot.size()) + ".sb3";
    } else {
        projectPath = path.substr(root.size());
    }

    if (!findProjectIcon(projectPath).empty()) return;

    const Costume *costume = nullptr;
    for (const Sprite *sprite : Scratch::sprites) {
        if (!sprite->isClone && !sprite->isStage && sprite->name == "_icon" && !sprite->costumes.empty()) {
            costume = &sprite->costumes.front();
            break;
        }
    }
    if (!costume && Scratch::stageSprite) {
        for (const Costume &candidate : Scratch::stageSprite->costumes) {
            if (candidate.name == "_icon") {
                costume = &candidate;
                break;
            }
        }
    }
    const auto saveCostume = [&] {
        if (!costume) return false;

        std::string extension = costume->dataFormat;
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
        if (!isIconExtension(extension)) return false;

        size_t size = 0;
        void *data = getFileInSB3(costume->fullName, &size);
        if (!data) return false;

        const std::string target = cachedIconStem(projectPath) + extension;
        if (const std::string parent = FileSystem::parentPath(target); !parent.empty()) {
            const auto err = FileSystem::createDirectory(parent);
            if (!err.has_value()) {
                Log::logError("Failed to create directory when caching project icon: " + err.error());
                return false;
            }
        }
        std::ofstream out(target, std::ios::binary);
        const bool saved = static_cast<bool>(out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size)));
        std::free(data);
        if (saved) Log::log("Cached project icon: " + target);
        return saved;
    };
    if (saveCostume()) return;

#if defined(ENABLE_BITMAP) && !defined(__NDS__)
    const std::string target = cachedIconStem(projectPath) + "png";
    if (const std::string parent = FileSystem::parentPath(target); !parent.empty()) {
        const auto err = FileSystem::createDirectory(parent);
        if (!err.has_value()) {
            Log::logError("Failed to create directory when taking project snapshot: " + err.error());
            return;
        }
    }
    if (IconSnapshot::save(target)) Log::log("Cached project icon from its first frame: " + target);
#endif
}

bool Unzip::moveProject(const std::string &oldPath, const std::string &newPath, std::string &error) {
    if (oldPath == newPath) return true;
    const std::string root = OS::getScratchFolderLocation();

    if (FileSystem::fileExists(root + newPath)) {
        error = "exists";
        return false;
    }

    const std::string newParent = FileSystem::parentPath(root + newPath);
    if (!newParent.empty()) {
        auto created = FileSystem::createDirectory(newParent);
        if (!created.has_value()) {
            error = created.error();
            return false;
        }
    }

    FileSystem::renameFile(root + oldPath, root + newPath);
    if (!FileSystem::fileExists(root + newPath) || FileSystem::fileExists(root + oldPath)) {
        error = "failed";
        return false;
    }
#ifdef ENABLE_DOWNLOAD
    InstallIndex::rename(oldPath, newPath);
#endif

    const auto settingsFor = [&](const std::string &path) {
        return root + (path.size() >= 4 ? path.substr(0, path.size() - 4) : path) + ".sb3.json";
    };
    if (FileSystem::fileExists(settingsFor(oldPath))) FileSystem::renameFile(settingsFor(oldPath), settingsFor(newPath));

    const std::string icon = findExternalIcon(oldPath);
    if (!icon.empty()) {
        const size_t dot = newPath.find_last_of('.');
        const std::string newStem = dot == std::string::npos ? newPath : newPath.substr(0, dot);
        FileSystem::renameFile(icon, root + newStem + icon.substr(icon.find_last_of('.')));
    }

    const std::string cachedIcon = findCachedIcon(oldPath);
    if (!cachedIcon.empty()) {
        const std::string target = cachedIconStem(newPath) + cachedIcon.substr(cachedIcon.find_last_of('.') + 1);
        if (const std::string parent = FileSystem::parentPath(target); !parent.empty()) {
            const auto err = FileSystem::createDirectory(parent);
            if (!err.has_value()) {
                Log::logError("Failed to create directory when taking project snapshot: " + err.error());
                return false;
            }
        }
        FileSystem::renameFile(cachedIcon, target);
    }

    const std::string oldUnpacked = unpackedFolderFor(oldPath);
    if (FileSystem::fileExists(oldUnpacked)) {
        const std::string newUnpacked = unpackedFolderFor(newPath);
        const std::string parent = FileSystem::parentPath(newUnpacked);
        if (!parent.empty()) {
            const auto err = FileSystem::createDirectory(parent);
            if (!err.has_value()) {
                Log::logError("Failed to create directory when taking project snapshot: " + err.error());
                return false;
            }
        }
        FileSystem::renameFile(oldUnpacked, newUnpacked);
    }

    SettingsManager::renameRecentProject(oldPath, newPath);
    return true;
}

bool Unzip::deleteProject(const std::string &projectPath) {
    const std::string root = OS::getScratchFolderLocation();

    FileSystem::removeFile(root + projectPath);
    if (FileSystem::fileExists(root + projectPath)) return false;

#ifdef ENABLE_DOWNLOAD
    InstallIndex::remove(projectPath);
#endif
    SettingsManager::removeRecentProject(projectPath);

    const std::string stem = projectPath.substr(0, projectPath.find_last_of('.'));
    for (const char *extension : {".sb3", ".sb2", ".sb"})
        if (FileSystem::fileExists(root + stem + extension)) return true;

    FileSystem::removeFile(root + stem + ".sb3.json");
    for (std::string icon = findExternalIcon(projectPath); !icon.empty(); icon = findExternalIcon(projectPath)) {
        FileSystem::removeFile(icon);
        if (FileSystem::fileExists(icon)) break;
    }
    clearCachedIcon(projectPath);

    const std::string unpacked = unpackedFolderFor(projectPath);
    const bool unsafe = unpacked.empty() || unpacked.back() == '/' || unpacked == root + "cache/savestates";
    if (!unsafe && FileSystem::isDirectory(unpacked)) deleteProjectFolder(unpacked);
    return true;
}

bool Unzip::looksLikeUnpackedProject(const std::string &directory) {
    return FileSystem::fileExists(directory + "/project.json") || FileSystem::fileExists(directory + "/bytecode.cache");
}

void Unzip::migrateLegacyUnpacked() {
    const std::string root = OS::getScratchFolderLocation();
    const auto entries = FileSystem::listDirectory(root);
    if (!entries.has_value()) return;

    std::vector<std::string> migrated;
    for (const auto &name : entries.value()) {
        if (name.empty() || name[0] == '.' || isReservedFolderName(name)) continue;
        if (!FileSystem::isDirectory(root + name) || !looksLikeUnpackedProject(root + name)) continue;

        bool hasSource = false;
        for (const char *ext : {".sb3", ".sb2", ".sb"})
            if (FileSystem::fileExists(root + name + ext)) hasSource = true;
        if (!hasSource) {
            Log::logWarning("Unpacked project '" + name + "' has no project file next to it, leaving it alone.");
            continue;
        }

        const std::string target = unpackedFolderFor(name + ".sb3");
        if (!FileSystem::fileExists(target)) {
            const auto err = FileSystem::createDirectory(FileSystem::parentPath(target) + "/");
            if (!err.has_value()) {
                Log::logError("Failed to create directory when taking project snapshot: " + err.error());
                return;
            }
            FileSystem::renameFile(root + name, target);
            if (FileSystem::fileExists(root + name)) {
                Log::logWarning("Could not move unpacked project '" + name + "' into the cache.");
                continue;
            }
            Log::log("Moved legacy unpacked project '" + name + "' into the cache.");
        }
        migrated.push_back(name);
    }
    if (migrated.empty()) return;

    const std::string listPath = root + "UnpackedGames.json";
    std::ifstream in(listPath);
    if (!in.is_open()) return;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const sejson::Doc doc = sejson::Doc::parse(text);
    if (!doc.root().is_object() || !doc.root()["items"].is_array()) return;

    sejson::Mut items = sejson::Mut::array();
    bool changed = false;
    for (const auto &item : doc.root()["items"]) {
        const std::string itemName = item["name"].is_string() ? item["name"].get<std::string>() : "";
        if (std::find(migrated.begin(), migrated.end(), itemName) != migrated.end()) {
            changed = true;
            continue;
        }
        items.push_back(item);
    }
    if (!changed) return;
    sejson::Mut out = sejson::Mut::object();
    out["items"] = items;
    std::ofstream outFile(listPath);
    outFile << out.dump(2);
}

std::vector<std::string> Unzip::getProjectFolders(const std::string &directory) {
    auto entries = FileSystem::listDirectory(directory);
    if (!entries.has_value()) return {};

    std::vector<std::string> folders;
    for (const auto &name : entries.value()) {
        if (name.empty() || name[0] == '.' || isReservedFolderName(name)) continue;
        if (FileSystem::isDirectory(directory + name) && !looksLikeUnpackedProject(directory + name)) folders.push_back(name);
    }

    std::sort(folders.begin(), folders.end(), [](const std::string &a, const std::string &b) {
        return std::lexicographical_compare(
            a.begin(), a.end(),
            b.begin(), b.end(),
            [](char x, char y) { return std::tolower(x) < std::tolower(y); });
    });
    return folders;
}

void *Unzip::getFileInSB3(const std::string &fileName, size_t *outSize) {
    if (void *extra = ExtensionAssets::copyToHeap(fileName, outSize)) return extra;
    if (!Unzip::loader) return nullptr;
    return Unzip::loader->getAsset(fileName, outSize);
}

bool Unzip::extractProject(const std::string &zipPath, const std::string &destFolder,
                           const std::function<bool(size_t done, size_t total)> &progress) {
    auto zip = createZipArchive();
    if (!zip->openFile(zipPath)) {
        Log::logCritical("Failed to open zip: " + zipPath, true);
        return false;
    }

    auto potentialError = FileSystem::createDirectory(destFolder + "/");
    if (!potentialError.has_value()) {
        Log::logError(potentialError.error());
        return false;
    }

    bool hadError = false;
    bool aborted = false;
    bool walked = zip->extractAll([&](const std::string &filename) -> std::string {
        if (filename.find('/') != std::string::npos || filename.find('\\') != std::string::npos)
            return "";

        return destFolder + "/" + filename; },
                                  [&](size_t done, size_t total) {
                                      if (progress && !progress(done, total)) {
                                          aborted = true;
                                          return false;
                                      }
                                      return true;
                                  });

    if (!walked || hadError) {
        if (!aborted) Log::logCritical("Failed to extract zip: " + zipPath, false);
        return false;
    }

    return true;
}

#ifdef __PLAYDATE__
Unzip::ExtractStatus Unzip::extractProjectStep(const std::string &zipPath, const std::string &destFolder, size_t &nextFile, size_t &totalFiles,
                                               int budgetMs, const std::function<bool()> &cancelled) {
    auto zip = createZipArchive();
    if (!zip->openFile(zipPath)) {
        Log::logError("Failed to open zip: " + zipPath);
        return ExtractStatus::Failed;
    }

    auto potentialError = FileSystem::createDirectory(destFolder + "/");
    if (!potentialError.has_value()) {
        Log::logError(potentialError.error());
        return ExtractStatus::Failed;
    }

    size_t current = 0;
    bool paused = false, cancel = false;
    Timer budget;
    const bool walked = zip->extractAll([&](const std::string &filename) -> std::string {
        if (current < nextFile) return "";
        if (filename.find('/') != std::string::npos || filename.find('\\') != std::string::npos) return "";
        return destFolder + "/" + filename; },
                                        [&](size_t done, size_t total) {
                                            current = done;
                                            totalFiles = total;
                                            if (done > nextFile) nextFile = done;
                                            if (cancelled && cancelled()) {
                                                cancel = true;
                                                return false;
                                            }
                                            if (done < total && done > 0 && budget.hasElapsed(budgetMs)) {
                                                paused = true;
                                                return false;
                                            }
                                            return true;
                                        });

    if (walked) return ExtractStatus::Done;
    if (cancel) return ExtractStatus::Cancelled;
    if (paused) return ExtractStatus::Working;
    Log::logError("Failed to extract zip: " + zipPath);
    return ExtractStatus::Failed;
}
#endif

bool Unzip::unpacksByDefault() {
    // TODO: maybe add more platforms?
#if defined(__PC__) || defined(__SWITCH__) || defined(__WIIU__) || defined(__PS4__) || defined(__PLAYDATE__)
    return true;
#else
    return false;
#endif
}

std::string Unzip::unpackedFolderFor(const std::string &projectPath) {
    std::string name = projectPath.size() >= 4 ? projectPath.substr(0, projectPath.size() - 4) : projectPath;
    while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
        name.pop_back();
    return OS::getScratchFolderLocation() + "cache/" + name;
}

bool Unzip::deleteProjectFolder(const std::string &directory) {
#if !defined(__XBOX__)
    struct stat st;
    if (stat(directory.c_str(), &st) != 0) {
        const int error = errno;
        if (error == ENOENT) {
            // Let the UI remove stale UnpackedGames.json entries as well.
            Log::log("Unpacked project folder already absent: " + directory);
            return true;
        }
        Log::logWarning("Failed to inspect project folder: " + directory + ", " + std::to_string(error));
        return false;
    }

    if (!(st.st_mode & S_IFDIR)) {
        Log::logWarning("Path is not a directory: " + directory);
        return false;
    }
#endif

    auto potentialError = FileSystem::removeDirectory(directory);
    if (!potentialError.has_value()) {
        Log::logCritical(std::string("Failed to delete folder: ") + potentialError.error(), false);
        return false;
    }

    return true;
}

sejson::Mut Unzip::getSetting(const std::string &settingName) {
    sejson::Mut own = getProjectFileSetting(settingName);
    if (!own.is_null()) return own;

    const sejson::Mut defaults = SettingsManager::getProjectDefaults();
    if (defaults.contains(settingName)) return defaults[settingName];
    return sejson::Mut();
}

sejson::Mut Unzip::getProjectFileSetting(const std::string &settingName) {
    std::string folderPath = filePath + ".json";
    std::string embeddedFilePath = "project.sb3.json";
    std::string content;

    if (UnpackedInSD) {
        std::string folder = filePath;
        while (!folder.empty() && folder.back() == '/')
            folder.pop_back();
        const std::string name = folder.substr(folder.find_last_of('/') + 1);
        std::ifstream file(folder + ".sb3.json");
        const std::string cacheRoot = OS::getScratchFolderLocation() + "cache/";
        if (!file.is_open() && folder.compare(0, cacheRoot.size(), cacheRoot) == 0)
            file.open(OS::getScratchFolderLocation() + folder.substr(cacheRoot.size()) + ".sb3.json");
        if (!file.is_open()) file.open(OS::getScratchFolderLocation() + name + ".sb3.json");
        if (!file.is_open()) {
            Log::logWarning("Project settings file not found for unpacked project: " + folder);
            return sejson::Mut();
        }
        content.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }
#ifndef ENABLE_MENU
    else {
#ifdef USE_BUNDLE
        auto project = Bundle::project();
        auto entry = project.find(embeddedFilePath);
        if (!entry) {
            Log::logWarning("Project settings file not found: romfs:/" + embeddedFilePath);
            return sejson::Mut();
        }

        content = project.load_text(*entry);
#else
        std::ifstream file(OS::getRomFSLocation() + embeddedFilePath);
        if (!file.is_open()) {
            Log::logWarning("Project settings file not found in RomFS: " + OS::getRomFSLocation() + embeddedFilePath);
            return sejson::Mut();
        }
        content.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        file.close();
#endif
    }
#else
    else {
        Log::log(folderPath);
        std::ifstream file(folderPath);
        if (!file.is_open()) {
            Log::logWarning("Project settings file not found: " + folderPath);
            return sejson::Mut();
        }
        content.assign((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        file.close();
    }
#endif

    const sejson::Doc doc = sejson::Doc::parse(content);

    if (!doc) {
        Log::logCritical("Failed to parse JSON file: Syntax error.", false);
        return sejson::Mut();
    }

    if (doc.root().contains(settingName)) {
        return sejson::Mut::from(doc.root()[settingName]);
    }

    return sejson::Mut();
}
