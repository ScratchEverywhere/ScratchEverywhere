#include "zip_project_loader.hpp"
#include <cstdio>
#include <cstdlib>
#include <istream>
#include <log.hpp>
#ifdef SE_JIT
#include <bytecode_jit.hpp>
#endif
#include "bytecode_cache.hpp"
#include <parser.hpp>
#include <runtime.hpp>
#include <settings.hpp>
#include <unzip.hpp>
#include <zip_archive.hpp>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#include <vector>
#endif

#if defined(__XBOX__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <windows.h>
#endif

namespace {
#if defined(__XBOX__)
// Reads a whole file straight into `dst` in large chunks.
// std::ifstream goes through the C stdio layer and its small buffer, which turns a 30+ MB read into
// tens of thousands of tiny kernel reads. Large direct reads let the file system stream the data.
bool readFileDirect(const std::string &path, char *dst, size_t size) {
    HANDLE handle = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;

    constexpr size_t CHUNK_SIZE = 1024 * 1024;
    size_t done = 0;
    while (done < size) {
        const DWORD want = static_cast<DWORD>(std::min(CHUNK_SIZE, size - done));
        DWORD got = 0;
        if (!ReadFile(handle, dst + done, want, &got, nullptr) || got == 0) break;
        done += got;
    }
    CloseHandle(handle);
    return done == size;
}
#endif

#ifdef __XBOX__
static constexpr size_t MAX_ITEMS = 100000;
#else
static constexpr size_t MAX_ITEMS = 10000;
#endif

#if defined(__XBOX__) || defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE) || defined(__3DS__)
static std::string truncateLargeJsonLists(const std::string &raw) {
    std::string result;
    result.reserve(raw.size());
    size_t pos = 0;
    const std::string marker = "\",";

    while (pos < raw.size()) {
        size_t idx = raw.find(marker, pos);
        if (idx == std::string::npos) {
            result.append(raw, pos, raw.size() - pos);
            break;
        }

        size_t arr_start = idx + marker.size();
        while (arr_start < raw.size() && (raw[arr_start] == ' ' || raw[arr_start] == '\t' ||
                                          raw[arr_start] == '\r' || raw[arr_start] == '\n')) {
            arr_start++;
        }

        if (arr_start >= raw.size() || raw[arr_start] != '[') {
            result.append(raw, pos, (idx + marker.size()) - pos);
            pos = idx + marker.size();
            continue;
        }

        result.append(raw, pos, (arr_start + 1) - pos);

        size_t cur = arr_start + 1;
        int depth = 1;
        bool in_str = false;
        bool esc = false;
        size_t items_count = 0;
        size_t trunc_pos = std::string::npos;

        while (cur < raw.size() && depth > 0) {
            char ch = raw[cur];
            if (esc) {
                esc = false;
                cur++;
                continue;
            }
            if (ch == '\\') {
                esc = true;
                cur++;
                continue;
            }
            if (ch == '"') {
                in_str = !in_str;
                cur++;
                continue;
            }
            if (!in_str) {
                if (ch == '[') {
                    depth++;
                } else if (ch == ']') {
                    depth--;
                    if (depth == 0) break;
                } else if (ch == ',' && depth == 1) {
                    items_count++;
                    if (items_count == MAX_ITEMS) {
                        trunc_pos = cur;
                    }
                }
            }
            cur++;
        }

        if (trunc_pos != std::string::npos) {
            result.append(raw, arr_start + 1, trunc_pos - (arr_start + 1));
            result.push_back(']');
            pos = cur + 1;
        } else {
            result.append(raw, arr_start + 1, (cur + 1) - (arr_start + 1));
            pos = cur + 1;
        }
    }

    return result;
}
#endif

static std::vector<std::vector<std::string>> scanBlockOrder(const std::string &text) {
    std::vector<std::vector<std::string>> orders;
    std::vector<char> open;
    std::string rootKey, targetKey;
    const size_t size = text.size();
    for (size_t i = 0; i < size; i++) {
        const char c = text[i];
        if (c == '"') {
            const size_t start = i + 1;
            size_t j = start;
            bool escaped = false;
            while (j < size && text[j] != '"') {
                if (text[j] == '\\') {
                    escaped = true;
                    j++;
                }
                j++;
            }
            size_t after = j + 1;
            while (after < size && (text[after] == ' ' || text[after] == '\n' || text[after] == '\t' || text[after] == '\r'))
                after++;
            if (after < size && text[after] == ':' && !open.empty() && open.back() == '{') {
                const size_t depth = open.size();
                if (depth == 1 || depth == 3 || depth == 4) {
                    std::string key = text.substr(start, j - start);
                    if (escaped) {
                        const nlohmann::json parsed = nlohmann::json::parse("\"" + key + "\"", nullptr, false);
                        if (parsed.is_string()) key = parsed.get<std::string>();
                    }
                    if (depth == 1) rootKey = key;
                    else if (rootKey == "targets") {
                        if (depth == 3) targetKey = key;
                        else if (targetKey == "blocks" && !orders.empty()) orders.back().push_back(std::move(key));
                    }
                }
            }
            i = j;
        } else if (c == '{' || c == '[') {
            open.push_back(c);
            if (c == '{' && open.size() == 3 && rootKey == "targets") {
                orders.emplace_back();
                targetKey.clear();
            }
        } else if (c == '}' || c == ']') {
            if (!open.empty()) open.pop_back();
        }
    }
    return orders;
}

static nlohmann::json parseKeepingBlockOrder(const std::string &text) {
    nlohmann::json json = nlohmann::json::parse(text);
    std::vector<std::vector<std::string>> orders = scanBlockOrder(text);
    if (json.is_object() && json.contains("targets") && json["targets"].is_array() && json["targets"].size() == orders.size()) {
        for (size_t i = 0; i < orders.size(); i++)
            json["targets"][i]["_blockOrder"] = std::move(orders[i]);
    }
    return json;
}

static nlohmann::json parseProjectJson(const std::string &rawJson) {
#if defined(__XBOX__) || defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE) || defined(__3DS__)
#if defined(__XBOX__)
    // Lists contain authored game data (Appel's maps have 6400 cells). Silently
    // cutting them to 1000 entries changes the game rather than saving it.
    if (rawJson.find("Infinity") == std::string::npos) {
        Log::log("Parsing full project JSON: " + std::to_string(rawJson.size()) + " bytes");
        auto parsed = parseKeepingBlockOrder(rawJson);
        Log::log("Full project JSON parsed.");
        return parsed;
    }
    std::string sanitized = rawJson;
#else
    std::string sanitized = truncateLargeJsonLists(rawJson);
    if (sanitized.size() != rawJson.size()) {
        Log::log("Preprocessed project.json: truncated lists from " + std::to_string(rawJson.size()) +
                 " to " + std::to_string(sanitized.size()) + " bytes");
    }
#endif
    size_t inf_pos;
    while ((inf_pos = sanitized.find("Infinity")) != std::string::npos) {
        sanitized.replace(inf_pos, 8, "1e9");
    }
    return parseKeepingBlockOrder(sanitized);
#else
    return parseKeepingBlockOrder(rawJson);
#endif
}
} // namespace

ZipProjectLoader::ZipProjectLoader(ProjectFormat format) : format(format) {}

bool ZipProjectLoader::load(std::istream *file) {
    nlohmann::json project_json;

    const bool completeCache = Scratch::projectType == ProjectType::UNZIPPED && BytecodeCache::isCompleteCache(*file);

    if (completeCache) {
    } else if (Scratch::projectType != ProjectType::UNZIPPED) {
        auto setting = Unzip::getSetting("sb3InRam");
        bool keepInRam;
        if (setting.is_null()) {
#if defined(__NDS__) || defined(__PSP__) || defined(GAMECUBE)
            keepInRam = false;
#else
            keepInRam = true;
#endif
        } else {
            keepInRam = setting.get<bool>();
        }

#if defined(__XBOX__)
        // Embedded projects have no backing file on disk and must always be kept in RAM.
        if (Scratch::projectType == ProjectType::EMBEDDED) {
            keepInRam = true;
        }

        // Keeping the archive in RAM only makes sense when it fits comfortably. Larger projects fall back
        // to the file-backed archive instead of exhausting the heap.
        std::streamoff xboxProjectSize = 0;
        file->clear();
        file->seekg(0, std::ios::end);
        xboxProjectSize = file->tellg();
        file->clear();
        file->seekg(0, std::ios::beg);

        if (keepInRam && Scratch::projectType != ProjectType::EMBEDDED) {
            const std::streamoff budget = OS::isEnhancedPlatform() ? 24 * 1024 * 1024 : 6 * 1024 * 1024;
            if (xboxProjectSize <= 0 || xboxProjectSize > budget) {
                Log::logWarning("sb3InRam disabled: project is " + std::to_string(xboxProjectSize / 1024) +
                                " KB, over the " + std::to_string(budget / 1024) + " KB in-RAM budget.");
                keepInRam = false;
            }
        }
#endif

        if (keepInRam) {
            Scratch::sb3InRam = true;

            // read the file
#if defined(__XBOX__)
            const size_t size = static_cast<size_t>(xboxProjectSize);
            const DWORD readStart = GetTickCount();

            // With Unzip::ZipBuffer's default-init allocator, this allocates without zero-filling.
            // Do NOT use reserve() + insert(): insert() fills the new elements with its value, which
            // overwrites whatever was read into the spare capacity. Hence the need for DefaultInitAllocator.
            Unzip::zipBuffer.resize(size);

            bool readOk = false;
            if (Scratch::projectType != ProjectType::EMBEDDED && !Unzip::filePath.empty()) {
                readOk = readFileDirect(Unzip::filePath, Unzip::zipBuffer.data(), size);
            }
            if (!readOk) {
                // Fallback (embedded projects, or the direct read failed): read through the stream.
                file->clear();
                file->seekg(0, std::ios::beg);
                file->read(Unzip::zipBuffer.data(), static_cast<std::streamsize>(size));
                readOk = static_cast<size_t>(file->gcount()) == size;
                file->clear();
            }
            if (!readOk) {
                Log::logCritical("Failed to read project zip buffer into memory.", false);
                Unzip::zipBuffer.clear();
                Unzip::zipBuffer.shrink_to_fit();
                return false;
            }
            Log::log("Project zip read into RAM: " + std::to_string(size / 1024) + " KB in " +
                     std::to_string(GetTickCount() - readStart) + " ms");

            // Open ZIP file.
            // the archive keeps a pointer into zipBuffer,
            // which must stay alive and unmodified.
            Unzip::zipArchive = createZipArchive();
            if (!Unzip::zipArchive->openMemory(Unzip::zipBuffer.data(), Unzip::zipBuffer.size())) {
                Log::logCritical("Failed to open project zip buffer memory archive.", false);
                Unzip::zipArchive.reset();
                Unzip::zipBuffer.clear();
                Unzip::zipBuffer.shrink_to_fit();
                return false;
            }

            // extract project.json
            size_t json_size;
            void *json_data = Unzip::zipArchive->extractToHeap("project.json", &json_size);
            if (!json_data) {
                Log::logCritical("Failed to extract project.json from zip memory archive.", false);
                return false;
            }

            project_json = parseProjectJson(std::string(static_cast<const char *>(json_data), json_size));
            Unzip::zipArchive->freeHeap(json_data);
            Log::log("Project JSON parsed from in-RAM archive.");
#else
            std::streamsize size = file->tellg();
            file->seekg(0, std::ios::beg);
            Unzip::zipBuffer.resize(size);
            if (!file->read(Unzip::zipBuffer.data(), size)) {
                return false;
            }

            // open ZIP file
            Unzip::zipArchive = createZipArchive();
            if (!Unzip::zipArchive->openMemory(Unzip::zipBuffer.data(), Unzip::zipBuffer.size())) {
                Unzip::zipArchive.reset();
                return false;
            }

            // extract project.json
            size_t json_size;
            void *json_data = Unzip::zipArchive->extractToHeap("project.json", &json_size);
            if (!json_data) {
                return false;
            }

            project_json = parseProjectJson(std::string(static_cast<const char *>(json_data), json_size));
            Unzip::zipArchive->freeHeap(json_data);
#endif

        } else {
            Scratch::sb3InRam = false;

#if defined(__XBOX__)
            Unzip::zipBuffer.clear();
            Unzip::zipBuffer.shrink_to_fit();

            Unzip::zipArchive = createZipArchive();
            bool opened = false;
            if (Scratch::projectType != ProjectType::EMBEDDED && !Unzip::filePath.empty()) {
                opened = Unzip::zipArchive->openFile(Unzip::filePath);
            }
            if (!opened) {
                file->clear();
                file->seekg(0, std::ios::end);
                uint64_t file_size = file->tellg();
                file->clear();
                file->seekg(0, std::ios::beg);
                Unzip::zipBuffer.resize(file_size);
                file->read(Unzip::zipBuffer.data(), static_cast<std::streamsize>(file_size));
                opened = (static_cast<size_t>(file->gcount()) == file_size) &&
                         Unzip::zipArchive->openMemory(Unzip::zipBuffer.data(), Unzip::zipBuffer.size());
            }

            if (!opened) {
                Log::logCritical("Failed to initialize project zip reader.", false);
                Unzip::zipArchive.reset();
                return false;
            }

            size_t json_size;
            void *json_data = Unzip::zipArchive->extractToHeap("project.json", &json_size);
            if (!json_data) {
                Log::logCritical("Failed to extract project.json", false);
                return false;
            }

            project_json = parseProjectJson(std::string(static_cast<const char *>(json_data), json_size));
            Unzip::zipArchive->freeHeap(json_data);
#else
            file->seekg(0, std::ios::end);
            uint64_t file_size = file->tellg();
            file->seekg(0, std::ios::beg);

            auto archive = createZipArchive();
            if (!archive->openStream(file, file_size)) {
                Log::logCritical("Failed to initialize project zip reader from stream.", false);
                return false;
            }

            size_t json_size;
            void *json_data = archive->extractToHeap("project.json", &json_size);
            if (!json_data) {
                Log::logCritical("Failed to extract project.json", false);
                return false;
            }

            project_json = parseProjectJson(std::string(static_cast<const char *>(json_data), json_size));
            archive->freeHeap(json_data);
#endif
        }
    } else {
#if defined(__XBOX__)
        file->clear();
#endif
        file->seekg(0, std::ios::beg);

        // get file size
        file->seekg(0, std::ios::end);
        std::streamsize size = file->tellg();
#if defined(__XBOX__)
        file->clear();
#endif
        file->seekg(0, std::ios::beg);

        // put file into string
        std::string json_content;
        json_content.reserve(size);
        json_content.assign(std::istreambuf_iterator<char>(*file),
                            std::istreambuf_iterator<char>());

        project_json = parseProjectJson(json_content);
    }

    if (!completeCache && project_json.empty()) {
        Log::logCritical("Project.json is empty.", false);
        return false;
    }

    const auto runtimeSetting = Unzip::getSetting("runtime");
    const auto useBytecodeSetting = Unzip::getSetting("useBytecode");
    Scratch::useJit = false;
    if (runtimeSetting.is_string()) {
        const std::string runtime = runtimeSetting.get<std::string>();
        Scratch::useBytecode = runtime != "interpreter";
        Scratch::useJit = runtime == "jit";
    } else if (useBytecodeSetting.is_null()) {
#if defined(__NDS__) || defined(GAMECUBE) || defined(__PSP__)
        Scratch::useBytecode = false;
#else
        Scratch::useBytecode = true;
#ifdef SE_JIT
        Scratch::useJit = true;
#endif
#endif
    } else {
        Scratch::useBytecode = useBytecodeSetting.get<bool>();
#ifdef SE_JIT
        Scratch::useJit = Scratch::useBytecode;
#endif
    }

    {
        const char *active = Scratch::useBytecode ? "bytecode VM" : "interpreter";
        std::string note;
#ifdef SE_JIT
        if (Scratch::useBytecode) {
            if (BytecodeJit::enabled()) {
                active = "bytecode VM + JIT";
            } else if (Scratch::useJit) {
                note = " (JIT requested but unavailable)";
            }
        } else if (Scratch::useJit) {
            note = " (JIT requested but unavailable)";
        }
#else
        if (Scratch::useJit) note = " (JIT requested but this build has no JIT)";
#endif
        Log::log(std::string("Runtime: ") + active + note);
#if defined(__XBOX__)
        Log::log(std::string("[runtime select] setting='") +
                 (runtimeSetting.is_string() ? runtimeSetting.get<std::string>() : "(none)") +
                 "' useBytecode=" + (Scratch::useBytecode ? "true" : "false") +
                 " useJit=" + (Scratch::useJit ? "true" : "false")
#ifdef SE_JIT
                 + " jitEnabled=" + (BytecodeJit::enabled() ? "true" : "false")
#endif
        );
#endif
    }

    if (completeCache) {
        if (!Scratch::useBytecode) {
            Log::logCritical("This project only has a bytecode cache, but the bytecode runtime is turned off for it.", false);
            return false;
        }
        Log::log("Loading project from its bytecode cache...");
        bool hasNative = false;
        if (!BytecodeCache::loadComplete(*file, hasNative)) return false;
        Scratch::hasNativeExtensions = hasNative;
        Log::log("Project sprites loaded.");
        return true;
    }

    Log::log("Loading project extensions and sprites...");
    BytecodeCache::noteExtensions(project_json);
    Scratch::hasNativeExtensions = Parser::loadExtensions(project_json);
    Parser::loadSprites(project_json, format);
    Log::log("Project sprites loaded.");
    project_json.clear();
    return true;
}

void *ZipProjectLoader::getAsset(const std::string &name, size_t *outSize) {
    if (Unzip::UnpackedInSD) {
        const std::string path = Unzip::filePath + name;
        FILE *file = std::fopen(path.c_str(), "rb");
        if (!file) {
            Log::logWarning("Asset not found on disk: " + path);
            return nullptr;
        }
        std::fseek(file, 0, SEEK_END);
        const long size = std::ftell(file);
        std::fseek(file, 0, SEEK_SET);
        if (size < 0) {
            std::fclose(file);
            return nullptr;
        }
        void *data = std::malloc(static_cast<size_t>(size));
        if (!data) {
            std::fclose(file);
            return nullptr;
        }
        const size_t read = std::fread(data, 1, static_cast<size_t>(size), file);
        std::fclose(file);
        if (read != static_cast<size_t>(size)) {
            std::free(data);
            return nullptr;
        }
        if (outSize != nullptr) *outSize = static_cast<size_t>(size);
        return data;
    }

#if defined(__XBOX__)
    // Reuse the active global archive to fetch assets efficiently on Xbox
    if (Unzip::zipArchive) {
        size_t size = 0;
        void *data = Unzip::zipArchive->extractToHeap(name, &size);

        if (!data) {
            // If the file is missing from the active archive, return nullptr immediately.
            // Do not fall through to the non-Xbox disk routine, which will fail and spam the log.
            return nullptr;
        }

        if (outSize != nullptr) *outSize = size;
        return data;
    }
#endif

    auto archive = createZipArchive();
    bool initSuccess = false;

#ifdef USE_BUNDLE
    std::vector<std::byte> projectBuffer;
    if (Scratch::projectType == ProjectType::EMBEDDED) {
        auto projectBundle = Bundle::project();
        auto entry = projectBundle.find(Unzip::filePath);
        if (entry) {
            projectBuffer = projectBundle.load(*entry);
            initSuccess = archive->openMemory(projectBuffer.data(), projectBuffer.size());
        }
    } else {
#endif
        initSuccess = archive->openFile(Unzip::filePath);
#ifdef USE_BUNDLE
    }
#endif
    if (!initSuccess) {
        Log::logWarning("Failed to open project archive: " + Unzip::filePath);
        return nullptr;
    }

    size_t size = 0;
    void *data = archive->extractToHeap(name, &size);
    if (!data) {
        Log::logWarning("File not found in project archive: " + name);
        return nullptr;
    }

    if (outSize != nullptr) {
        *outSize = size;
    }

    return data;
}
