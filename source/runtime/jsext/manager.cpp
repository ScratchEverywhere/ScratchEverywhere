#include <extension_assets.hpp>
#include <jsext/manager.hpp>
#include <jsext/vm_host.hpp>
#include <utility>

#include <algorithm>
#include <atomic>
#include <blockExecutor.hpp>
#include <bytecode_executor.hpp>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem.hpp>
#include <fstream>
#include <input.hpp>
#include <js/context.hpp>
#include <log.hpp>
#include <map>
#include <memory>
#include <optional>
#include <os.hpp>
#include <parser/parser.hpp>
#include <se_json.hpp>
#include <settings.hpp>
#include <thread.hpp>
#include <timer.hpp>
#include <translation.hpp>
#include <unzip.hpp>
#ifdef ENABLE_CLOUDVARS
#include <net/websocket.hpp>
#include <thread.hpp>
#define SE_JS_HAS_WEBSOCKET 1
#endif
#ifdef ENABLE_DOWNLOAD
#include <net/http.hpp>
#include <thread.hpp>
#endif
#ifdef ENABLE_MENU
#include <popupMenu.hpp>
#endif
#include <renderer.hpp>
#include <runtime.hpp>
#include <sstream>
#include <translation.hpp>
#include <types.hpp>
#include <unordered_map>
#include <unordered_set>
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

#ifdef SE_JS_HAS_WEBSOCKET
struct WebSocketEvent {
    std::string kind; // open, message, error, close
    std::string data;
    bool binary = false;
    int code = 0;
};

struct WebSocketJob {
    uint64_t id = 0;
    std::string url;
    std::vector<std::string> protocols;
    std::atomic<bool> closeRequested{false};
    std::atomic<uint16_t> closeCode{1000};
    std::atomic<bool> finished{false};
    bool threadStarted = false;

    SE_Mutex mutex;
    std::deque<WebSocketEvent> events;
    WebSocket socket;
    SE_Thread thread;

    WebSocketJob() { mutex.init(); }

    void push(WebSocketEvent event) {
        mutex.lock();
        events.push_back(std::move(event));
        mutex.unlock();
    }
};
#endif

struct LoadedFile {
    std::string filename;
    int networkDecision = -1;
    std::vector<std::shared_ptr<FetchJob>> fetches;
#ifdef SE_JS_HAS_WEBSOCKET
    std::vector<std::shared_ptr<WebSocketJob>> sockets;
#endif
    js::Context context;

    ~LoadedFile() {
        for (auto &job : fetches) {
            job->cancelled = true;
#ifdef ENABLE_DOWNLOAD
            if (job->threadStarted) job->thread.join();
#endif
        }
#ifdef SE_JS_HAS_WEBSOCKET
        for (auto &job : sockets) {
            job->closeRequested = true;
            if (job->threadStarted) job->thread.join();
        }
#endif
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

bool isYield(const js::Scalar &value) {
    const auto *s = std::get_if<std::string>(&value);
    return s && s->size() == 6 && (*s)[0] == '\0' && s->compare(1, 5, "yield") == 0;
}

bool parseBranch(const js::Scalar &value, int &branch, bool &isLoop) {
    const auto *s = std::get_if<std::string>(&value);
    static const std::string prefix = std::string(1, '\0') + "branch:";
    if (!s || s->compare(0, prefix.size(), prefix) != 0) return false;
    const size_t colon = s->find(':', prefix.size());
    if (colon == std::string::npos) return false;
    branch = std::atoi(s->c_str() + prefix.size());
    isLoop = s->compare(colon + 1, std::string::npos, "1") == 0;
    return branch >= 1;
}

bool isStop(const js::Scalar &value) {
    const auto *s = std::get_if<std::string>(&value);
    return s && s->size() == 5 && (*s)[0] == '\0' && s->compare(1, 4, "stop") == 0;
}

double blockIdOf(Block *block) {
    return static_cast<double>(reinterpret_cast<uintptr_t>(block));
}

double targetIdOf(Sprite *sprite) {
    return static_cast<double>(sprite ? jsext::vm::idFor(sprite) : -1);
}

void registerBlock(const std::weak_ptr<LoadedFile> &weakFile, int extensionIndex, const std::string &extensionId, const std::string &opcode, bool returnsValue) {
    BlockExecutor::getHandlers()[extensionId + "_" + opcode] = BlockFunc([weakFile, extensionIndex, extensionId, opcode, returnsValue](Block *block, ScriptThread *thread, Sprite *sprite, Value *outValue) -> BlockResult {
        auto file = weakFile.lock();
        if (!file) return BlockResult::CONTINUE;

        const std::string fullName = extensionId + "_" + opcode;
        nonstd::expected<js::Scalar, std::string> result = js::Scalar{};

        auto stateIt = thread->states.find(block);
        const bool resuming = stateIt != thread->states.end() && !stateIt->second->name.empty();

        if (resuming && stateIt->second->completedSteps == 1) {
            (void)file->context.runPendingJobs();
            result = file->context.call("__se.pollBlock", {stateIt->second->name});
        } else {
            js::ObjectArg args;
            if (!collectArguments(block, thread, sprite, args)) return BlockResult::REPEAT;

            const std::string key = resuming ? stateIt->second->name : std::to_string(nextBlockKey++);
            result = file->context.call("__se.runBlock", {static_cast<double>(extensionIndex), opcode, std::move(args), key, targetIdOf(sprite), static_cast<double>(thread->originId), blockIdOf(block)});
            (void)file->context.runPendingJobs();
            if (result.has_value() && isPending(*result)) {
                BlockState *state = thread->getState(block);
                state->name = key;
                state->completedSteps = 1;
                return BlockResult::REPEAT;
            }
            if (result.has_value() && isYield(*result)) {
                BlockState *state = thread->getState(block);
                state->name = key;
                state->completedSteps = 0;
                return thread->withoutScreenRefresh ? (thread->nextBlock = block, BlockResult::CONTINUE_IMMEDIATELY) : BlockResult::REPEAT;
            }
        }

        if (result.has_value() && isPending(*result)) return BlockResult::REPEAT;
        if (result.has_value() && isYield(*result)) {
            stateIt = thread->states.find(block);
            if (stateIt != thread->states.end()) stateIt->second->completedSteps = 0;
            return thread->withoutScreenRefresh ? (thread->nextBlock = block, BlockResult::CONTINUE_IMMEDIATELY) : BlockResult::REPEAT;
        }

        if (result.has_value() && isStop(*result)) {
            if (thread->states.count(block) != 0) thread->eraseState(block);
            return BlockResult::RETURN;
        }
        if (resuming) thread->eraseState(block);
        if (!result.has_value()) {
            Log::logError("Error running JS extension block '" + fullName + "': " + result.error());
            return BlockResult::CONTINUE;
        }
        if (returnsValue && outValue) *outValue = scalarToValue(*result);
        return BlockResult::CONTINUE;
    });
}

void registerBranchBlock(const std::weak_ptr<LoadedFile> &weakFile, int extensionIndex, const std::string &extensionId, const std::string &opcode, bool defaultIsLoop, int branchCount) {
    const std::string fullName = extensionId + "_" + opcode;
    Parser::getBranchBlocks()[fullName] = branchCount;

    BlockExecutor::getHandlers()[fullName] = BlockFunc([weakFile, extensionIndex, fullName, opcode, defaultIsLoop](Block *block, ScriptThread *thread, Sprite *sprite, Value *) -> BlockResult {
        auto file = weakFile.lock();
        if (!file) return BlockResult::CONTINUE;

        auto again = [&]() -> BlockResult {
            if (!thread->withoutScreenRefresh) return BlockResult::REPEAT;
            thread->nextBlock = block;
            return BlockResult::CONTINUE_IMMEDIATELY;
        };

        BlockState *state = thread->getState(block);
        auto finish = [&]() -> BlockResult {
            if (!state->name.empty()) (void)file->context.call("__se.endFrame", {state->name});
            thread->eraseState(block);
            return BlockResult::CONTINUE;
        };

        if (state->name.empty()) state->name = std::to_string(nextBlockKey++);
        const std::string key = state->name;

        if (state->completedSteps == 2) return finish();
        if (state->completedSteps == 3) {
            state->completedSteps = 0;
            return again();
        }

        nonstd::expected<js::Scalar, std::string> result = js::Scalar{};
        if (state->completedSteps == 1) {
            (void)file->context.runPendingJobs();
            result = file->context.call("__se.pollBranch", {key, defaultIsLoop});
        } else {
            js::ObjectArg args;
            if (!collectArguments(block, thread, sprite, args)) return BlockResult::REPEAT;
            result = file->context.call("__se.runBranch", {static_cast<double>(extensionIndex), opcode, std::move(args), key, targetIdOf(sprite), static_cast<double>(thread->originId), blockIdOf(block), defaultIsLoop});
            (void)file->context.runPendingJobs();
        }

        if (result.has_value() && isPending(*result)) {
            state->completedSteps = 1;
            return BlockResult::REPEAT;
        }
        state->completedSteps = 0;

        if (!result.has_value()) {
            Log::logError("Error running JS extension block '" + fullName + "': " + result.error());
            return finish();
        }
        if (isYield(*result)) return again();
        if (isStop(*result)) {
            (void)finish();
            return BlockResult::RETURN;
        }

        int branch = 0;
        bool isLoop = false;
        if (!parseBranch(*result, branch, isLoop)) return finish();

        const ParsedInput *input = Scratch::getInput(block, branch == 1 ? "SUBSTACK" : "SUBSTACK" + std::to_string(branch));
        Block *substack = input ? input->block : nullptr;
        if (!substack) return isLoop ? again() : finish();

        state->completedSteps = isLoop ? 3 : 2;
        thread->nextBlock = substack;
        return BlockResult::CONTINUE_IMMEDIATELY;
    });
}

struct HatInfo {
    std::weak_ptr<LoadedFile> file;
    int extensionIndex = 0;
    std::string opcode;
    std::string shortOpcode;
    bool isEvent = false;
    bool edge = true;
    bool restart = false;
};

std::unordered_map<std::string, HatInfo> &hatInfos() {
    static std::unordered_map<std::string, HatInfo> infos;
    return infos;
}

struct PendingHat {
    std::string key;
    Sprite *sprite = nullptr;
    std::string opcode;
};

std::unordered_map<Block *, bool> edgeValues;
std::unordered_map<Block *, PendingHat> pendingHats;

void registerHat(const std::weak_ptr<LoadedFile> &weakFile, int extensionIndex, const std::string &extensionId, const std::string &opcode, bool isEvent, bool edge, bool restart) {
    const std::string fullName = extensionId + "_" + opcode;
    BlockExecutor::getHandlers()[fullName] = BlockFunc([](Block *, ScriptThread *, Sprite *, Value *) -> BlockResult { return BlockResult::CONTINUE; });
    hatInfos()[fullName] = HatInfo{weakFile, extensionIndex, fullName, opcode, isEvent, edge, restart};
}

bool hatShouldStart(const HatInfo &info, Sprite *sprite, Block *hat) {
    if (info.isEvent) return true;
    auto file = info.file.lock();
    if (!file) return false;

    nonstd::expected<js::Scalar, std::string> result = js::Scalar{};
    auto pending = pendingHats.find(hat);
    if (pending != pendingHats.end()) {
        (void)file->context.runPendingJobs();
        result = file->context.call("__se.pollHat", {pending->second.key});
        if (result.has_value() && isPending(*result)) return false;
        pendingHats.erase(hat);
    } else {
        static ScriptThread conditionThread;
        js::ObjectArg args;
        const bool ready = collectArguments(hat, &conditionThread, sprite, args);
        Scratch::resetInput(hat);
        if (!ready) return false;

        const std::string key = std::to_string(nextBlockKey++);
        result = file->context.call("__se.runHat", {static_cast<double>(info.extensionIndex), info.shortOpcode, std::move(args), key, static_cast<double>(jsext::vm::idFor(sprite)), 0.0, blockIdOf(hat)});
        (void)file->context.runPendingJobs();
        if (result.has_value() && isPending(*result)) {
            pendingHats[hat] = PendingHat{key, sprite, info.opcode};
            return false;
        }
    }

    if (!result.has_value()) {
        Log::logError("Error running JS extension hat '" + info.opcode + "': " + result.error());
        return false;
    }
    const bool value = std::holds_alternative<bool>(*result) && std::get<bool>(*result);
    if (!info.edge) return value;

    auto previous = edgeValues.find(hat);
    const bool hadPrevious = previous != edgeValues.end();
    const bool wasTrue = hadPrevious && previous->second;
    edgeValues[hat] = value;
    return hadPrevious ? (!wasTrue && value) : value;
}

struct CoreHat {
    const char *opcode;
    bool restart;
};
constexpr CoreHat coreHats[] = {
    {"event_whenflagclicked", true},
    {"event_whenthisspriteclicked", true},
    {"event_whenstageclicked", true},
    {"event_whenbroadcastreceived", true},
    {"event_whenkeypressed", false},
    {"event_whenbackdropswitchesto", false},
    {"event_whengreaterthan", false},
    {"event_whentouchingobject", false},
};

std::string upperAscii(std::string text) {
    for (char &c : text)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}

bool hatFieldsMatch(Block *hat, const sejson::Value &wanted) {
    if (!wanted.is_object()) return true;
    for (const auto &[nameView, value] : wanted.items()) {
        const std::string name(nameView);
        const ParsedField *field = Scratch::getField(*hat, name);
        if (!field || upperAscii(field->value) != upperAscii(value.is_string() ? value.get<std::string>() : value.dump())) return false;
    }
    return true;
}

void pollHats() {
    if (hatInfos().empty()) return;

    for (const auto &[opcode, info] : hatInfos()) {
        if (!info.edge) continue;
        for (Sprite *sprite : std::vector<Sprite *>(Scratch::sprites)) {
            if (sprite->toDelete) continue;
            auto hats = sprite->hats.find(opcode);
            if (hats == sprite->hats.end()) continue;
            for (Block *hat : hats->second) {
                if (hatShouldStart(info, sprite, hat)) BlockExecutor::startHat(sprite, hat, info.restart);
            }
        }
    }

    for (auto it = pendingHats.begin(); it != pendingHats.end();) {
        Block *hat = it->first;
        const PendingHat pending = it->second;
        ++it;
        auto info = hatInfos().find(pending.opcode);
        if (info == hatInfos().end() || info->second.edge) continue;
        if (std::find(Scratch::sprites.begin(), Scratch::sprites.end(), pending.sprite) == Scratch::sprites.end()) {
            pendingHats.erase(hat);
            continue;
        }
        if (hatShouldStart(info->second, pending.sprite, hat)) BlockExecutor::startHat(pending.sprite, hat, info->second.restart);
    }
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

std::string projectKey() {
    return Unzip::filePath.empty() ? std::string("project") : Unzip::filePath;
}

int sessionNetworkDecision = -1;

bool networkAllowed(LoadedFile &file) {
    if (const char *forced = std::getenv("SE_JS_NETWORK")) return std::string(forced) == "allow";
    if (sessionNetworkDecision != -1) return sessionNetworkDecision == 1;

    sejson::Mut settings = SettingsManager::getConfigSettings();
    if (settings.contains("JsExtensionPermissions") && settings["JsExtensionPermissions"].is_object()) {
        const sejson::Mut entry = settings.find("JsExtensionPermissions").find(projectKey());
        if (entry.is_object() && entry.value("network", false)) {
            sessionNetworkDecision = 1;
            return true;
        }
    }

#ifdef ENABLE_MENU
    std::string text = TranslationManager::getProjectTranslation("ui.popup.jsNetwork");
    const size_t at = text.find("{name}");
    if (at != std::string::npos) text.replace(at, 6, file.filename);

    Log::log("Asking whether JavaScript extensions may use the network.");
    const int answer = Unzip::askAllowDeny(text);

    sessionNetworkDecision = answer >= 1 ? 1 : 0;
    if (answer == 2) {
        settings["JsExtensionPermissions"][projectKey()]["network"] = true;
        SettingsManager::saveConfigSettings(settings);
    }
    return sessionNetworkDecision == 1;
#else
    sessionNetworkDecision = 1;
    return true;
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

void startFetch(LoadedFile &file, uint64_t id, const std::string &method, const std::string &url, const sejson::Value &headers, const std::string &body) {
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

#ifdef SE_JS_HAS_WEBSOCKET
void webSocketThreadMain(void *arg) {
    auto *job = static_cast<WebSocketJob *>(arg);

    job->socket.onMessage([job](const std::string &message, bool binary) {
        WebSocketEvent event;
        event.kind = "message";
        event.data = message;
        event.binary = binary;
        job->push(std::move(event));
    });

    if (!job->socket.connect(job->url, job->protocols)) {
        job->push({"error", job->socket.error(), false, 0});
        job->push({"close", "", false, 1006});
        job->finished = true;
        return;
    }
    job->push({"open", "", false, 0});

    while (!job->closeRequested && job->socket.pump(50)) {
    }

    const bool received = job->socket.receivedClose();
    const bool clean = received || job->closeRequested || job->socket.error() == "Connection closed";
    if (!clean) job->push({"error", job->socket.error(), false, 0});
    const int code = received ? job->socket.closeCode() : clean ? static_cast<int>(job->closeCode.load())
                                                                : 1006;
    const std::string reason = received ? job->socket.closeReason() : std::string();
    job->socket.close(job->closeCode.load());
    job->push({"close", reason, false, code});
    job->finished = true;
}

void startWebSocket(LoadedFile &file, uint64_t id, const std::string &url, const sejson::Value &protocols) {
    auto job = std::make_shared<WebSocketJob>();
    job->id = id;
    job->url = url;
    for (const auto &protocol : protocols)
        if (protocol.is_string()) job->protocols.push_back(protocol.get<std::string>());
    file.sockets.push_back(job);

    if (!networkAllowed(file)) {
        job->push({"error", "Permission to use the network was denied.", false, 0});
        job->push({"close", "", false, 1006});
        job->finished = true;
        return;
    }
    job->threadStarted = job->thread.create(webSocketThreadMain, job.get(), 256 * 1024, 1, -2, "jsWebSocket");
    if (!job->threadStarted) {
        job->push({"error", "Could not start a network thread.", false, 0});
        job->push({"close", "", false, 1006});
        job->finished = true;
    }
}
#endif

struct GamepadSnapshot {
    bool connected = false;
    double buttons = 0;
    float axes[4] = {0, 0, 0, 0};
};

GamepadSnapshot readGamepad() {
    static constexpr std::pair<const char *, int> buttonBits[] = {
        {"A", 0}, {"B", 1}, {"X", 2}, {"Y", 3}, {"shoulderL", 4}, {"shoulderR", 5}, {"LT", 6}, {"RT", 7}, {"back", 8}, {"start", 9}, {"LeftStickPressed", 10}, {"RightStickPressed", 11}, {"dpadUp", 12}, {"dpadDown", 13}, {"dpadLeft", 14}, {"dpadRight", 15}};

    GamepadSnapshot snapshot;
    snapshot.connected = Input::hasConnectedGamepad();
    if (!snapshot.connected) return snapshot;

    uint32_t mask = 0;
    for (const auto &[name, bit] : buttonBits) {
        if (std::find(Input::inputButtons.begin(), Input::inputButtons.end(), name) != Input::inputButtons.end()) mask |= 1u << bit;
    }
    snapshot.buttons = mask;
    snapshot.axes[0] = Input::leftJoystick.first;
    snapshot.axes[1] = Input::leftJoystick.second;
    snapshot.axes[2] = Input::rightJoystick.first;
    snapshot.axes[3] = Input::rightJoystick.second;
    return snapshot;
}

std::string storagePath(const std::string &filename) {
    std::string safe = filename;
    for (char &c : safe)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') c = '_';
    return OS::getScratchFolderLocation() + "extension-data/" + safe + ".json";
}

struct ProjectStorage {
    std::string path;
    std::map<std::pair<std::string, std::string>, std::string> entries;
    bool keepFile = false;
};

ProjectStorage &projectStorage() {
    static ProjectStorage storage;
    return storage;
}

std::string projectStoragePath() {
    std::string name = Unzip::getProjectName();
    for (char &c : name)
        if (static_cast<unsigned char>(c) < 32 || std::string("/\\:*?\"<>|").find(c) != std::string::npos) c = '_';
    if (name.empty()) name = "project";
    return OS::getScratchFolderLocation() + "extension-data/projects/" + name + ".json";
}

constexpr const char *targetStorageKey = "@targets";

bool addProjectStorage(const std::string &target, const sejson::Value &extensions) {
    if (!extensions.is_object()) return false;
    bool added = false;
    for (const auto &[id, value] : extensions.items())
        added = projectStorage().entries.emplace(std::make_pair(target, std::string(id)), value.dump()).second || added;
    return added;
}

std::string projectStorageFile() {
    sejson::Mut object = sejson::Mut::object();
    for (const auto &[key, json] : projectStorage().entries) {
        const auto &[target, id] = key;
        const sejson::Doc value = sejson::Doc::parse(json);
        if (!value) continue;
        if (target.empty()) object[id] = value.root();
        else object[targetStorageKey][target][id] = value.root();
    }
    return object.dump(2);
}

std::string targetStorageJson(const std::string &target) {
    sejson::Mut object = sejson::Mut::object();
    for (const auto &[key, json] : projectStorage().entries) {
        if (key.first != target) continue;
        const sejson::Doc value = sejson::Doc::parse(json);
        if (value && !value.root().is_null()) object[key.second] = value.root();
    }
    return object.dump();
}

void saveProjectStorage() {
    const ProjectStorage &storage = projectStorage();
    if (storage.keepFile || storage.path.empty()) return;

    const auto directory = FileSystem::createDirectory(OS::getScratchFolderLocation() + "extension-data/projects/");
    if (!directory.has_value()) {
        Log::logError("Failed to create the extension storage directory: " + directory.error());
        return;
    }
    std::ofstream out(storage.path, std::ios::binary | std::ios::trunc);
    out << projectStorageFile();
    if (!out.good()) Log::logError("Failed to save extension storage to " + storage.path);
}

#ifdef ENABLE_MENU
WindowSE *urlWindow() {
    Renderer *renderer = Render::getGlobalRenderer();
    return renderer ? renderer->window : nullptr;
}

bool hasURLScheme(const std::string &url) {
    const size_t colon = url.find(':');
    if (colon < 2) return false;
    if (!std::isalpha(static_cast<unsigned char>(url[0]))) return false;
    for (size_t i = 1; i < colon; i++) {
        const unsigned char c = static_cast<unsigned char>(url[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return false;
    }
    return true;
}
#endif

} // namespace

static void pumpFile(const std::shared_ptr<LoadedFile> &file);

void jsext::loadProjectStorage(const sejson::Value &project) {
    ProjectStorage &storage = projectStorage();
    storage = ProjectStorage{};
    storage.path = projectStoragePath();

    if (const auto text = readTextFile(storage.path)) {
        const sejson::Doc local = sejson::Doc::parse(*text);
        if (local && local.root().is_object()) {
            for (const auto &[key, value] : local.root().items()) {
                if (key != targetStorageKey) storage.entries[{"", std::string(key)}] = value.dump();
                else if (value.is_object()) {
                    for (const auto &[target, extensions] : value.items())
                        addProjectStorage(std::string(target), extensions);
                }
            }
        } else {
            Log::logWarning("Extension storage file is not a JSON object, so it will be left alone: " + storage.path);
            storage.keepFile = true;
        }
    }

    bool added = addProjectStorage("", project["extensionStorage"]);
    for (const sejson::Value target : project["targets"])
        added = addProjectStorage(target.value("name", ""), target["extensionStorage"]) || added;
    if (added) saveProjectStorage();
}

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
        static Timer clock;
        return clock.getTimeMsDouble();
    });

    file->context.defineNative("__se.canOpenUrl", [](const std::vector<js::Scalar> &) -> js::Scalar {
#ifdef ENABLE_MENU
        const WindowSE *window = urlWindow();
        return window && window->canOpenURL();
#else
        return false;
#endif
    });
    file->context.defineNative("__se.openUrl", [](const std::vector<js::Scalar> &args) -> js::Scalar {
        const auto *rawUrl = args.empty() ? nullptr : std::get_if<std::string>(&args[0]);
        if (!rawUrl) return false;
        std::string url = *rawUrl;
        url.erase(0, url.find_first_not_of(" \t\r\n"));
        url.erase(url.find_last_not_of(" \t\r\n") + 1);
        if (url.empty()) return false;
#ifdef ENABLE_MENU
        WindowSE *window = urlWindow();
        if (!window || !window->canOpenURL() || !hasURLScheme(url)) return false;
        std::string shown = url;
        if (shown.size() > 256) shown = shown.substr(0, 253) + "...";
        std::string message = TranslationManager::getProjectTranslation("ui.popup.jsOpenUrl");
        const size_t at = message.find("{url}");
        if (at != std::string::npos) message.replace(at, 5, shown);
        if (Unzip::askAcceptOrCancel(message) != 1) return false;
        return window->openURL(url);
#else
        return false;
#endif
    });

    LoadedFile *rawFile = file.get();
    jsext::vm::registerNatives(file->context);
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
        const sejson::Doc headers = sejson::Doc::parse(str(3));
        startFetch(*rawFile, static_cast<uint64_t>(id), str(1), str(2), headers.root(), body);
        return std::monostate{};
    });
    file->context.defineNative("__se.fetchAbort", [rawFile](const std::vector<js::Scalar> &args) -> js::Scalar {
        const double id = !args.empty() && std::holds_alternative<double>(args[0]) ? std::get<double>(args[0]) : -1;
        for (auto &job : rawFile->fetches)
            if (static_cast<double>(job->id) == id) job->cancelled = true;
        return std::monostate{};
    });

#ifdef SE_JS_HAS_WEBSOCKET
    file->context.defineNative("__se.wsOpen", [rawFile](const std::vector<js::Scalar> &args) -> js::Scalar {
        if (args.size() < 3 || !std::holds_alternative<double>(args[0])) return std::monostate{};
        const auto *url = std::get_if<std::string>(&args[1]);
        const auto *protocols = std::get_if<std::string>(&args[2]);
        const sejson::Doc protocolList = sejson::Doc::parse(protocols ? *protocols : std::string("[]"));
        startWebSocket(*rawFile, static_cast<uint64_t>(std::get<double>(args[0])), url ? *url : std::string(), protocolList.root());
        return std::monostate{};
    });
    file->context.defineNative("__se.wsSend", [rawFile](const std::vector<js::Scalar> &args) -> js::Scalar {
        if (args.size() < 2 || !std::holds_alternative<double>(args[0])) return false;
        for (auto &job : rawFile->sockets) {
            if (static_cast<double>(job->id) != std::get<double>(args[0])) continue;
            if (const auto *text = std::get_if<std::string>(&args[1])) return job->socket.sendText(*text);
            if (const auto *bytes = std::get_if<js::Bytes>(&args[1])) return job->socket.sendBinary(std::string(bytes->data.begin(), bytes->data.end()));
        }
        return false;
    });
    file->context.defineNative("__se.wsClose", [rawFile](const std::vector<js::Scalar> &args) -> js::Scalar {
        if (args.empty() || !std::holds_alternative<double>(args[0])) return std::monostate{};
        const uint16_t code = args.size() > 1 && std::holds_alternative<double>(args[1]) ? static_cast<uint16_t>(std::get<double>(args[1])) : 1000;
        for (auto &job : rawFile->sockets) {
            if (static_cast<double>(job->id) != std::get<double>(args[0])) continue;
            job->closeCode = code;
            job->closeRequested = true;
        }
        return std::monostate{};
    });
#else
    file->context.defineNative("__se.wsOpen", [](const std::vector<js::Scalar> &) -> js::Scalar { return std::monostate{}; });
#endif
    file->context.defineNative("__se.hasWebSocket", [](const std::vector<js::Scalar> &) -> js::Scalar {
#ifdef SE_JS_HAS_WEBSOCKET
        return true;
#else
        return false;
#endif
    });
    file->context.defineNative("__se.projectStorageLoad", [](const std::vector<js::Scalar> &args) -> js::Scalar {
        const auto *target = args.empty() ? nullptr : std::get_if<std::string>(&args[0]);
        return targetStorageJson(target ? *target : std::string());
    });
    file->context.defineNative("__se.projectStorageSave", [](const std::vector<js::Scalar> &args) -> js::Scalar {
        const auto *json = args.empty() ? nullptr : std::get_if<std::string>(&args[0]);
        if (!json) return std::monostate{};
        const sejson::Doc changes = sejson::Doc::parse(*json);
        if (!changes || !changes.root().is_object()) return std::monostate{};
        for (const auto &[target, extensions] : changes.root().items())
            for (const auto &[id, value] : extensions.items())
                projectStorage().entries[{std::string(target), std::string(id)}] = value.dump();
        saveProjectStorage();
        return std::monostate{};
    });
    file->context.defineNative("__se.storageLoad", [filename](const std::vector<js::Scalar> &) -> js::Scalar {
        auto content = readTextFile(storagePath(filename));
        return content ? *content : std::string();
    });
    file->context.defineNative("__se.storageSave", [filename](const std::vector<js::Scalar> &args) -> js::Scalar {
        const auto *json = args.empty() ? nullptr : std::get_if<std::string>(&args[0]);
        if (!json) return false;
        (void)FileSystem::createDirectory(OS::getScratchFolderLocation() + "extension-data/");
        std::ofstream out(storagePath(filename), std::ios::binary | std::ios::trunc);
        out << *json;
        return out.good();
    });

    for (const char *name : {"web.js", "scratch.js", "vm.js"}) {
        const auto shim = readAsset(OS::getRomFSLocation() + "gfx/js/" + name);
        if (!shim) {
            Log::logError(std::string("Failed to find the JS extension shim (gfx/js/") + name + ").");
            return false;
        }
        if (auto r = file->context.eval(*shim, name); !r.has_value()) {
            Log::logError("Failed to initialize the JS extension environment: " + r.error());
            return false;
        }
    }
    if (auto r = file->context.eval(source, filename); !r.has_value()) {
        Log::logError("Error while running JS extension '" + filename + "': " + r.error());
        return false;
    }
    (void)file->context.runPendingJobs();

    auto collect = [&]() { return file->context.call("__se.collectInfo"); };
    auto infoJson = collect();
    auto isEmpty = [](const nonstd::expected<js::Scalar, std::string> &r) {
        if (!r.has_value() || !std::holds_alternative<std::string>(*r)) return false;
        return std::get<std::string>(*r) == "[]";
    };
    Timer waited;
    double lastActivityMs = 0;
    while (isEmpty(infoJson)) {
        const double nowMs = waited.getTimeMsDouble();
        bool busy = !file->fetches.empty();
#ifdef SE_JS_HAS_WEBSOCKET
        busy = busy || !file->sockets.empty();
#endif
        if (busy) lastActivityMs = nowMs;
        if (nowMs > 30000 || nowMs - lastActivityMs > 1000) break;
        SE_Thread::sleep(5);
        pumpFile(file);
        infoJson = collect();
    }
    if (!infoJson.has_value() || !std::holds_alternative<std::string>(*infoJson)) {
        Log::logError("JS extension '" + filename + "' failed to describe itself: " + (infoJson.has_value() ? std::string("getInfo() returned nothing") : infoJson.error()));
        return false;
    }

    const sejson::Doc infoDoc = sejson::Doc::parse(std::get<std::string>(*infoJson));
    const sejson::Value info = infoDoc.root();
    if (!info.is_array() || info.empty()) {
        Log::logError("JS extension '" + filename + "' did not register an extension.");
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
            else if (type == "conditional" || type == "loop") registerBranchBlock(weakFile, index, id, opcode, type == "loop", block.value("branchCount", 1));
            else if (type == "hat" || type == "event") registerHat(weakFile, index, id, opcode, type == "event", block.value("isEdgeActivated", true), block.value("shouldRestartExistingThreads", false));
            else if (type == "button" || type == "label" || type == "xml") continue;
            else Log::logWarning("JS extension '" + id + "': block type '" + type + "' (" + opcode + ") is not supported yet.");
        }
        Log::log("Loaded JS extension: " + id);
    }

    loadedFiles().push_back(std::move(file));
    return true;
}

namespace {

std::string percentDecode(const std::string &text) {
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '%' && i + 2 < text.size() + 0 && std::isxdigit(static_cast<unsigned char>(text[i + 1])) && std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
            out += static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string base64Decode(const std::string &text) {
    std::string out;
    int buffer = 0;
    int bits = 0;
    for (const char c : text) {
        int value;
        if (c >= 'A' && c <= 'Z') value = c - 'A';
        else if (c >= 'a' && c <= 'z') value = c - 'a' + 26;
        else if (c >= '0' && c <= '9') value = c - '0' + 52;
        else if (c == '+' || c == '-') value = 62;
        else if (c == '/' || c == '_') value = 63;
        else continue;
        buffer = (buffer << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((buffer >> bits) & 0xFF);
        }
    }
    return out;
}

std::optional<std::string> decodeDataUrl(const std::string &url) {
    const size_t comma = url.find(',');
    if (url.compare(0, 5, "data:") != 0 || comma == std::string::npos) return std::nullopt;
    const std::string header = url.substr(5, comma - 5);
    const std::string payload = url.substr(comma + 1);
    if (header.size() >= 7 && header.compare(header.size() - 7, 7, ";base64") == 0) return base64Decode(percentDecode(payload));
    return percentDecode(payload);
}

std::string displayNameForUrl(const std::string &url) {
    std::string name = url;
    const size_t scheme = name.find("://");
    if (scheme != std::string::npos) name = name.substr(scheme + 3);
    const size_t query = name.find_first_of("?#");
    if (query != std::string::npos) name = name.substr(0, query);
    return name;
}

std::string cachePathForUrl(const std::string &url) {
    uint64_t hash = 1469598103934665603ull;
    for (const unsigned char c : url) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return OS::getScratchFolderLocation() + "extensions/cache/" + hex + ".js";
}

std::unordered_set<std::string> &approvedUrls() {
    static std::unordered_set<std::string> urls;
    return urls;
}

bool remoteLoadAllowed(const std::string &url) {
    if (const char *forced = std::getenv("SE_JS_REMOTE")) return std::string(forced) == "allow";
    return approvedUrls().count(url) > 0;
}

std::string hostOfUrl(const std::string &url) {
    std::string host = displayNameForUrl(url);
    const size_t slash = host.find('/');
    return slash == std::string::npos ? host : host.substr(0, slash);
}

#ifdef ENABLE_DOWNLOAD
// Projects often take a dozen extensions from one host. When it can't be reached, each one would
// otherwise sit through the full connection timeout, so stop asking after two failures in a row.
class HostBackoff {
    static constexpr unsigned maxFailures = 2;
    static constexpr uint64_t retryMs = 60000;
    std::string host;
    unsigned failures = 0;
    Timer lastFailure;

  public:
    bool shouldSkip(const std::string &name) {
        return name == host && failures >= maxFailures && lastFailure.getTimeMs() < retryMs;
    }
    void record(const std::string &name, bool reached) {
        if (reached || name != host) failures = 0;
        host = name;
        if (reached) return;
        ++failures;
        lastFailure.start();
    }
};
#endif

} // namespace

bool jsext::loadFromUrl(const std::string &extensionId, const std::string &url) {
    if (url.compare(0, 5, "data:") == 0) {
        const auto source = decodeDataUrl(url);
        if (!source) {
            Log::logWarning("Extension '" + extensionId + "' has a malformed data: URL.");
            return false;
        }
        return loadSource(*source, extensionId + ".js");
    }

    if (url.compare(0, 8, "https://") != 0 && url.compare(0, 7, "http://") != 0) {
        Log::logWarning("Extension '" + extensionId + "' has an unsupported URL: " + url);
        return false;
    }

    const std::string cachePath = cachePathForUrl(url);
    if (!remoteLoadAllowed(url)) {
        Log::logWarning("Not loading extension '" + extensionId + "' from " + url + " (not allowed).");
        return false;
    }

    std::optional<std::string> source;
#ifdef ENABLE_DOWNLOAD
    {
        std::string body;
        HttpResponse response;
        HttpOptions options;
        options.timeoutMs = 20000;
        static HostBackoff backoff;
        const std::string host = hostOfUrl(url);
        const bool skip = backoff.shouldSkip(host);
        const bool received = !skip && Http::get(url, body, response, options);
        if (skip) response.error = host + " is not responding, skipped";
        else backoff.record(host, response.status != 0);
        if (received && response.status >= 200 && response.status < 300 && !body.empty()) {
            source = std::move(body);
            const auto err = FileSystem::createDirectory(OS::getScratchFolderLocation() + "extensions/cache/");
            if (!err.has_value()) {
                Log::logError("Failed to create JS ext cache directory: " + err.error());
                return false;
            }
            std::ofstream out(cachePath, std::ios::binary | std::ios::trunc);
            out << *source;
        } else {
            Log::logWarning("Could not download extension '" + extensionId + "' from " + url + (response.error.empty() ? "" : ": " + response.error));
        }
    }
#endif
    if (!source) {
        source = readTextFile(cachePath);
        if (source) Log::log("Using the cached copy of extension '" + extensionId + "'.");
    }
    if (!source) return false;

    return loadSource(*source, displayNameForUrl(url));
}

static std::optional<std::string> readLocalSource(const std::string &extensionId) {
    const std::string relative = "extensions/" + extensionId + ".js";
    std::optional<std::string> source = readAsset(OS::getRomFSLocation() + relative);
    if (!source) source = readTextFile(OS::getScratchFolderLocation() + relative);
    return source;
}

bool jsext::existsLocally(const std::string &extensionId) {
    return readLocalSource(extensionId).has_value();
}

bool jsext::approveRemoteUrls(const std::vector<std::string> &urls) {
    if (const char *forced = std::getenv("SE_JS_REMOTE")) return std::string(forced) == "allow";

    sejson::Mut settings = SettingsManager::getConfigSettings();
    std::unordered_set<std::string> remembered;
    if (settings.contains("JsExtensionPermissions") && settings["JsExtensionPermissions"].is_object()) {
        const sejson::Mut entry = settings.find("JsExtensionPermissions").find(projectKey());
        sejson::Mut remote = entry.find("remote");
        if (entry.is_object() && remote.is_array())
            for (size_t i = 0; i < remote.size(); i++) {
                const sejson::Mut url = remote[i];
                if (url.is_string()) remembered.insert(url.get<std::string>());
            }
    }

    std::vector<std::string> pending;
    for (const std::string &url : urls) {
        if (remembered.count(url)) approvedUrls().insert(url);
        else if (!approvedUrls().count(url)) pending.push_back(url);
    }
    if (pending.empty()) return true;

#ifdef ENABLE_MENU
    if (Render::currentRenderer == Renderers::Headless) return false;
    std::vector<std::string> hosts;
    for (const std::string &url : pending) {
        const std::string host = hostOfUrl(url);
        if (std::find(hosts.begin(), hosts.end(), host) == hosts.end()) hosts.push_back(host);
    }
    std::string hostList;
    for (size_t i = 0; i < hosts.size() && i < 3; i++)
        hostList += (i ? ", " : "") + hosts[i];
    if (hosts.size() > 3) hostList += " +" + std::to_string(hosts.size() - 3);

    std::string text = TranslationManager::getProjectTranslation("ui.popup.jsRemote");
    for (const auto &[key, value] : {std::pair<std::string, std::string>{"{count}", std::to_string(pending.size())}, {"{hosts}", hostList}}) {
        const size_t at = text.find(key);
        if (at != std::string::npos) text.replace(at, key.size(), value);
    }

    Log::log("Asking whether to download " + std::to_string(pending.size()) + " JavaScript extension(s).");
    const int answer = Unzip::askAllowDeny(text);

    if (answer < 1) return false;
    for (const std::string &url : pending)
        approvedUrls().insert(url);
    if (answer == 2) {
        for (const std::string &url : pending)
            remembered.insert(url);
        sejson::Mut remote = settings["JsExtensionPermissions"][projectKey()]["remote"].set_array();
        for (const std::string &url : remembered)
            remote.push_back(url);
        SettingsManager::saveConfigSettings(settings);
    }
    return true;
#else
    for (const std::string &url : pending)
        approvedUrls().insert(url);
    return true;
#endif
}

bool jsext::loadById(const std::string &extensionId) {
    const std::optional<std::string> source = readLocalSource(extensionId);
    if (!source) return false;

    return loadSource(*source, extensionId + ".js");
}

static void pumpFile(const std::shared_ptr<LoadedFile> &file) {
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

        sejson::Mut headers = sejson::Mut::object();
        for (const auto &[name, value] : job->responseHeaders)
            headers[name] = value;
        js::Bytes body;
        body.data.assign(job->responseBody.begin(), job->responseBody.end());
        const std::string error = job->ok ? std::string() : job->error;
        auto r = file->context.call("__se.fetchDone", {static_cast<double>(job->id), static_cast<double>(job->status), job->finalUrl, headers.dump(), std::move(body), error});
        if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
    }

#ifdef SE_JS_HAS_WEBSOCKET
    for (size_t i = 0; i < file->sockets.size();) {
        auto job = file->sockets[i];
        job->mutex.lock();
        std::deque<WebSocketEvent> events;
        events.swap(job->events);
        job->mutex.unlock();

        for (auto &event : events) {
            js::Arg payload = std::monostate{};
            if (event.kind == "message") payload = event.binary ? js::Arg(js::Bytes{std::vector<uint8_t>(event.data.begin(), event.data.end())}) : js::Arg(event.data);
            else if (event.kind == "error" || event.kind == "close") payload = event.data;
            auto r = file->context.call("__se.wsEvent", {static_cast<double>(job->id), event.kind, std::move(payload), static_cast<double>(event.code)});
            if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
        }

        job->mutex.lock();
        const bool drained = job->events.empty();
        job->mutex.unlock();
        if (job->finished && drained) {
            if (job->threadStarted) job->thread.join();
            job->threadStarted = false;
            file->sockets.erase(file->sockets.begin() + i);
        } else {
            i++;
        }
    }
#endif
    const GamepadSnapshot pad = readGamepad();
    auto r = file->context.call("__se.tick", {pad.connected, pad.buttons, static_cast<double>(pad.axes[0]), static_cast<double>(pad.axes[1]), static_cast<double>(pad.axes[2]), static_cast<double>(pad.axes[3])});
    if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
    (void)file->context.runPendingJobs();
}

void jsext::update() {
    static unsigned frameCounter = 0;
    if (!loadedFiles().empty() && ++frameCounter % 30 == 0) {
        sejson::Mut live = sejson::Mut::array();
        for (ScriptThread *t : BlockExecutor::threads)
            if (!t->finished) live.push_back(t->originId ? t->originId : t->id);
        for (BytecodeThread *t : BytecodeExecutor::threads)
            if (!t->finished) live.push_back(t->id);
        const std::string liveJson = live.dump();
        for (const auto &file : loadedFiles()) {
            auto r = file->context.call("__se.sweepThreads", {liveJson});
            if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
        }
    }
    jsext::vm::pruneHandles();
    jsext::vm::runDeferred();
    jsext::emit("BEFORE_EXECUTE");
    pollHats();

    for (const auto &file : loadedFiles())
        pumpFile(file);
}

void jsext::emit(const std::string &event) {
    if (event == "PROJECT_START") edgeValues.clear();
    for (const auto &file : loadedFiles()) {
        auto r = file->context.call("__se.vmEmit", {event});
        if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
        (void)file->context.runPendingJobs();
    }
}

std::string jsext::startHats(const std::string &opcode, const std::string &fieldsJson, int targetId) {
    auto jsHat = hatInfos().find(opcode);
    const CoreHat *core = nullptr;
    if (jsHat == hatInfos().end()) {
        for (const CoreHat &candidate : coreHats)
            if (opcode == candidate.opcode) core = &candidate;
        if (!core) return "null";
    }
    const bool restart = jsHat != hatInfos().end() ? jsHat->second.restart : core->restart;
    const sejson::Doc wantedDoc = sejson::Doc::parse(fieldsJson.empty() ? std::string("{}") : fieldsJson);
    const sejson::Value wanted = wantedDoc.root();
    Sprite *only = targetId >= 0 ? jsext::vm::spriteFor(targetId) : nullptr;

    std::vector<std::pair<Sprite *, Block *>> toStart;
    for (Sprite *sprite : std::vector<Sprite *>(Scratch::sprites)) {
        if (sprite->toDelete || (only && sprite != only)) continue;
        auto hats = sprite->hats.find(opcode);
        if (hats == sprite->hats.end()) continue;
        for (Block *hat : hats->second) {
            if (!hatFieldsMatch(hat, wanted)) continue;
            if (jsHat != hatInfos().end() && !hatShouldStart(jsHat->second, sprite, hat)) continue;
            toStart.emplace_back(sprite, hat);
        }
    }

    sejson::Mut started = sejson::Mut::array();
    for (auto &[sprite, hat] : toStart) {
        if (const uint64_t id = BlockExecutor::startHat(sprite, hat, restart)) started.push_back(id);
    }
    return started.dump();
}

void jsext::emitTargetCreated(Sprite *target, Sprite *source) {
    if (loadedFiles().empty()) return;
    const double id = static_cast<double>(jsext::vm::idFor(target));
    const double sourceId = source ? static_cast<double>(jsext::vm::idFor(source)) : -1.0;
    for (const auto &file : loadedFiles()) {
        auto r = file->context.call("__se.vmTargetCreated", {id, sourceId});
        if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
        (void)file->context.runPendingJobs();
    }
}

void jsext::emitTargetRemoved(Sprite *target) {
    if (loadedFiles().empty()) return;
    const double id = static_cast<double>(jsext::vm::idFor(target));
    for (const auto &file : loadedFiles()) {
        auto r = file->context.call("__se.vmTargetRemoved", {id});
        if (!r.has_value()) Log::logError("[" + file->filename + "] " + r.error());
    }
}

bool jsext::active() {
    return !loadedFiles().empty();
}

void jsext::cleanup() {
    jsext::emit("RUNTIME_DISPOSED");
    jsext::vm::reset();
    hatInfos().clear();
    edgeValues.clear();
    pendingHats.clear();
    for (const auto &file : loadedFiles())
        (void)file->context.call("__se.flush");
    loadedFiles().clear();
    projectStorage() = ProjectStorage{};
    ExtensionAssets::clear();
}
