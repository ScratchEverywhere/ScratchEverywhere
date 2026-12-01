#include <jsext/manager.hpp>

#include <atomic>
#include <blockExecutor.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem.hpp>
#include <fstream>
#include <js/context.hpp>
#include <log.hpp>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <os.hpp>
#include <parser/parser.hpp>
#include <settings.hpp>
#include <translation.hpp>
#ifdef ENABLE_DOWNLOAD
#include <net/http.hpp>
#include <thread.hpp>
#endif
#ifdef ENABLE_MENU
#include <popupMenu.hpp>
#endif
#include <runtime.hpp>
#include <sstream>
#include <translation.hpp>
#include <types.hpp>
#include <vector>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif

namespace {

struct FetchJob {
    uint64_t id = 0;
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;

    std::atomic<bool> finished{false};
    std::atomic<bool> cancelled{false};
    bool threadStarted = false;

    bool ok = false;
    int status = 0;
    std::string finalUrl;
    std::map<std::string, std::string> responseHeaders;
    std::string error;
    std::string responseBody;
#ifdef ENABLE_DOWNLOAD
    SE_Thread thread;
#endif
};

struct LoadedFile {
    std::string filename;
    int networkDecision = -1;
    std::vector<std::shared_ptr<FetchJob>> fetches;
    js::Context context;

    ~LoadedFile() {
        for (auto &job : fetches) {
            job->cancelled = true;
#ifdef ENABLE_DOWNLOAD
            if (job->threadStarted) job->thread.join();
#endif
        }
    }
};

std::vector<std::shared_ptr<LoadedFile>> &loadedFiles() {
    static std::vector<std::shared_ptr<LoadedFile>> files;
    return files;
}

js::Scalar valueToScalar(const Value &value) {
    if (value.isUndefined()) return std::monostate{};
    if (value.isBoolean()) return value.asBoolean();
    if (value.isDouble() && !value.isStringTyped()) return value.asDouble();
    return value.asString();
}

Value scalarToValue(const js::Scalar &scalar) {
    if (const auto *b = std::get_if<bool>(&scalar)) return Value(*b);
    if (const auto *d = std::get_if<double>(&scalar)) return Value(*d);
    if (const auto *s = std::get_if<std::string>(&scalar)) return Value(*s);
    return Value(std::string());
}

bool collectArguments(Block *block, ScriptThread *thread, Sprite *sprite, js::ObjectArg &args) {
    for (const auto &input : block->inputs) {
        if (input.first.compare(0, 8, "SUBSTACK") == 0) continue;

        Value value;
        if (!Scratch::getInputValue(block, input.first, thread, sprite, value)) return false;
        args.emplace_back(input.first, valueToScalar(value));
    }
    for (const auto &field : block->fields)
        args.emplace_back(field.first, js::Scalar(field.second.value));
    return true;
}

uint64_t nextBlockKey = 1;

bool isPending(const js::Scalar &value) {
    const auto *s = std::get_if<std::string>(&value);
    return s && s->size() == 8 && (*s)[0] == '\0' && s->compare(1, 7, "pending") == 0;
}

void registerBlock(const std::weak_ptr<LoadedFile> &weakFile, int extensionIndex, const std::string &extensionId, const std::string &opcode, bool returnsValue) {
    BlockExecutor::getHandlers()[extensionId + "_" + opcode] = BlockFunc([weakFile, extensionIndex, extensionId, opcode, returnsValue](Block *block, ScriptThread *thread, Sprite *sprite, Value *outValue) -> BlockResult {
        auto file = weakFile.lock();
        if (!file) return BlockResult::CONTINUE;

        const std::string fullName = extensionId + "_" + opcode;
        nonstd::expected<js::Scalar, std::string> result = js::Scalar{};

        auto stateIt = thread->states.find(block);
        const bool resuming = stateIt != thread->states.end() && !stateIt->second->name.empty();

        if (resuming) {
            (void)file->context.runPendingJobs();
            result = file->context.call("__se.pollBlock", {stateIt->second->name});
        } else {
            js::ObjectArg args;
            if (!collectArguments(block, thread, sprite, args)) return BlockResult::REPEAT;

            const std::string key = std::to_string(nextBlockKey++);
            result = file->context.call("__se.runBlock", {static_cast<double>(extensionIndex), opcode, std::move(args), key});
            (void)file->context.runPendingJobs();
            if (result.has_value() && isPending(*result)) {
                thread->getState(block)->name = key;
                return BlockResult::REPEAT;
            }
        }

        if (result.has_value() && isPending(*result)) return BlockResult::REPEAT;

        if (resuming) thread->eraseState(block);
        if (!result.has_value()) {
            Log::logError("Error running JS extension block '" + fullName + "': " + result.error());
            return BlockResult::CONTINUE;
        }
        if (returnsValue && outValue) *outValue = scalarToValue(*result);
        return BlockResult::CONTINUE;
    });
}

std::optional<std::string> readTextFile(const std::string &path) {
    if (!FileSystem::fileExists(path)) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::optional<std::string> readAsset(const std::string &path) {
#ifdef USE_BUNDLE
    auto assets = Bundle::assets();
    auto found = assets.find(path);
    if (!found) return std::nullopt;
    return assets.load_text(found.value());
#else
    return readTextFile(path);
#endif
}

bool networkAllowed(LoadedFile &file) {
    if (const char *forced = std::getenv("SE_JS_NETWORK")) return std::string(forced) == "allow";
    if (file.networkDecision != -1) return file.networkDecision == 1;

    nlohmann::json settings = SettingsManager::getConfigSettings();
    if (settings.contains("JsExtensionPermissions") && settings["JsExtensionPermissions"].is_object()) {
        const auto &entry = settings["JsExtensionPermissions"].value(file.filename, nlohmann::json::object());
        if (entry.is_object() && entry.value("network", false)) {
            file.networkDecision = 1;
            return true;
        }
    }

#ifdef ENABLE_MENU
    std::string text = TranslationManager::getTranslation("ui.popup.jsNetwork");
    const size_t at = text.find("{name}");
    if (at != std::string::npos) text.replace(at, 6, file.filename);

    PopupMenu *popup = new PopupMenu(PopupType::ALLOW_DENY_REMEMBER, text);
    MenuManager::changeMenu(popup);
    while (Render::appShouldRun() && popup->accepted == -1) {
        MenuManager::render();
    }
    const int answer = popup->accepted;
    popup->cleanup();

    file.networkDecision = answer >= 1 ? 1 : 0;
    if (answer == 2) {
        settings["JsExtensionPermissions"][file.filename]["network"] = true;
        SettingsManager::saveConfigSettings(settings);
    }
    return file.networkDecision == 1;
#else
    file.networkDecision = 0;
    return false;
#endif
}

#ifdef ENABLE_DOWNLOAD
void fetchThreadMain(void *arg) {
    auto *job = static_cast<FetchJob *>(arg);

    HttpOptions options;
    options.method = job->method;
    options.body = job->body;
    options.headers = job->headers;
    options.acceptErrorStatus = true;

    HttpResponse response;
    job->ok = Http::get(
        job->url, [job](const uint8_t *data, size_t len) {
            if (job->cancelled) return false;
            job->responseBody.append(reinterpret_cast<const char *>(data), len);
            return true;
        },
        response, options);
    job->status = response.status;
    job->finalUrl = response.finalUrl;
    job->responseHeaders = response.headers;
    job->error = response.error;
    job->finished = true;
}
#endif

void startFetch(LoadedFile &file, uint64_t id, const std::string &method, const std::string &url, const nlohmann::json &headers, const std::string &body) {
    auto job = std::make_shared<FetchJob>();
    job->id = id;
    job->method = method;
    job->url = url;
    job->body = body;
    for (const auto &header : headers)
        if (header.is_array() && header.size() == 2) job->headers.emplace_back(header[0].get<std::string>(), header[1].get<std::string>());
    file.fetches.push_back(job);

#ifdef ENABLE_DOWNLOAD
    if (!networkAllowed(file)) {
        job->error = "Permission to use the network was denied.";
        job->finished = true;
        return;
    }
    job->threadStarted = job->thread.create(fetchThreadMain, job.get(), 256 * 1024, 1, -2, "jsFetch");
    if (!job->threadStarted) {
        job->error = "Could not start a network thread.";
        job->finished = true;
    }
#else
    job->error = "Network support is not available in this build.";
    job->finished = true;
#endif
}

} // namespace

bool jsext::loadSource(const std::string &source, const std::string &filename) {
    auto file = std::make_shared<LoadedFile>();
    file->filename = filename;

    file->context.defineNative("__se.log", [filename](const std::vector<js::Scalar> &args) -> js::Scalar {
        const std::string level = args.size() > 0 && std::holds_alternative<std::string>(args[0]) ? std::get<std::string>(args[0]) : "log";
        const std::string text = args.size() > 1 && std::holds_alternative<std::string>(args[1]) ? std::get<std::string>(args[1]) : "";
        const std::string message = "[" + filename + "] " + text;
        if (level == "error") Log::logError(message);
        else if (level == "warn") Log::logWarning(message);
        else Log::log(message);
        return std::monostate{};
    });

    file->context.defineNative("__se.locale", [](const std::vector<js::Scalar> &) -> js::Scalar {
        std::string locale = TranslationManager::getLoadedLanguage().key;
        for (char &c : locale)
            if (c == '_') c = '-';
        return locale.empty() ? std::string("en") : locale;
    });

    file->context.defineNative("__se.now", [](const std::vector<js::Scalar> &) -> js::Scalar {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    });

    LoadedFile *rawFile = file.get();
    file->context.defineNative("__se.utf8Encode", [](const std::vector<js::Scalar> &args) -> js::Scalar {
        const auto *text = args.empty() ? nullptr : std::get_if<std::string>(&args[0]);
        js::Bytes out;
        if (text) out.data.assign(text->begin(), text->end());
        return out;
    });
    file->context.defineNative("__se.utf8Decode", [](const std::vector<js::Scalar> &args) -> js::Scalar {
        const auto *bytes = args.empty() ? nullptr : std::get_if<js::Bytes>(&args[0]);
        return bytes ? std::string(bytes->data.begin(), bytes->data.end()) : std::string();
    });
    file->context.defineNative("__se.fetchStart", [rawFile](const std::vector<js::Scalar> &args) -> js::Scalar {
        if (args.size() < 4) return std::monostate{};
        auto str = [&](size_t i) { const auto *v = i < args.size() ? std::get_if<std::string>(&args[i]) : nullptr; return v ? *v : std::string(); };
        std::string body;
        if (args.size() > 4) {
            if (const auto *bytes = std::get_if<js::Bytes>(&args[4])) body.assign(bytes->data.begin(), bytes->data.end());
        }
        const double id = std::holds_alternative<double>(args[0]) ? std::get<double>(args[0]) : 0;
        startFetch(*rawFile, static_cast<uint64_t>(id), str(1), str(2), nlohmann::json::parse(str(3), nullptr, false), body);
        return std::monostate{};
    });
    file->context.defineNative("__se.fetchAbort", [rawFile](const std::vector<js::Scalar> &args) -> js::Scalar {
        const double id = !args.empty() && std::holds_alternative<double>(args[0]) ? std::get<double>(args[0]) : -1;
        for (auto &job : rawFile->fetches)
            if (static_cast<double>(job->id) == id) job->cancelled = true;
        return std::monostate{};
    });

    for (const char *name : {"web.js", "scratch.js"}) {
        const auto shim = readAsset(OS::getRomFSLocation() + "gfx/js/" + name);
        if (!shim) {
            Log::logCritical(std::string("Failed to find the JS extension shim (gfx/js/") + name + ").", false);
            return false;
        }
        if (auto r = file->context.eval(*shim, name); !r.has_value()) {
            Log::logCritical("Failed to initialize the JS extension environment: " + r.error(), false);
            return false;
        }
    }
    if (auto r = file->context.eval(source, filename); !r.has_value()) {
        Log::logCritical("Error while running JS extension '" + filename + "': " + r.error(), false);
        return false;
    }
    (void)file->context.runPendingJobs();

    auto infoJson = file->context.call("__se.collectInfo");
    if (!infoJson.has_value() || !std::holds_alternative<std::string>(*infoJson)) {
        Log::logCritical("JS extension '" + filename + "' failed to describe itself: " + (infoJson.has_value() ? std::string("getInfo() returned nothing") : infoJson.error()), false);
        return false;
    }

    nlohmann::json info = nlohmann::json::parse(std::get<std::string>(*infoJson), nullptr, false);
    if (!info.is_array() || info.empty()) {
        Log::logCritical("JS extension '" + filename + "' did not register an extension.", false);
        return false;
    }

    std::weak_ptr<LoadedFile> weakFile = file;
    for (const auto &extension : info) {
        const std::string id = extension.value("id", "");
        const int index = extension.value("index", 0);
        for (const auto &menu : extension["menus"])
            Parser::getShadowBlocks()[id + "_menu_" + menu.get<std::string>()] = menu.get<std::string>();

        for (const auto &block : extension["blocks"]) {
            const std::string opcode = block.value("opcode", "");
            const std::string type = block.value("blockType", "command");
            if (type == "command") registerBlock(weakFile, index, id, opcode, false);
            else if (type == "reporter" || type == "Boolean") registerBlock(weakFile, index, id, opcode, true);
            else if (type == "button" || type == "label" || type == "xml") continue;
            else Log::logWarning("JS extension '" + id + "': block type '" + type + "' (" + opcode + ") is not supported yet.");
        }
        Log::log("Loaded JS extension: " + id);
    }

    loadedFiles().push_back(std::move(file));
    return true;
}

bool jsext::loadById(const std::string &extensionId) {
    const std::string relative = "extensions/" + extensionId + ".js";

    std::optional<std::string> source = readAsset(OS::getRomFSLocation() + relative);
    if (!source) source = readTextFile(OS::getScratchFolderLocation() + relative);
    if (!source) return false;

    return loadSource(*source, extensionId + ".js");
}

void jsext::update() {
    for (const auto &file : loadedFiles()) {
        for (size_t i = 0; i < file->fetches.size();) {
            auto job = file->fetches[i];
            if (!job->finished) {
                i++;
                continue;
            }
#ifdef ENABLE_DOWNLOAD
            if (job->threadStarted) job->thread.join();
            job->threadStarted = false;
#endif
            file->fetches.erase(file->fetches.begin() + i);

            nlohmann::json headers = nlohmann::json::object();
            for (const auto &[name, value] : job->responseHeaders)
                headers[name] = value;
            js::Bytes body;
            body.data.assign(job->responseBody.begin(), job->responseBody.end());
            const std::string error = job->ok ? std::string() : job->error;
            auto r = file->context.call("__se.fetchDone", {static_cast<double>(job->id), static_cast<double>(job->status), job->finalUrl, headers.dump(), std::move(body), error});
            if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
        }

        auto r = file->context.call("__se.tick");
        if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
        (void)file->context.runPendingJobs();
    }
}

bool jsext::active() {
    return !loadedFiles().empty();
}

void jsext::cleanup() {
    loadedFiles().clear();
}
