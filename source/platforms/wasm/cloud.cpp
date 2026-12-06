#ifdef ENABLE_CLOUDVARS

#include <net/cloud.hpp>

#include <atomic>
#include <deque>
#include <emscripten/websocket.h>
#include <log.hpp>
#include <se_json.hpp>
#include <timer.hpp>
#include <utility>
#include <vector>

namespace net_detail {

struct CloudState {
    std::string url, projectId, username, userAgent, authToken;
    std::string protocols;

    EMSCRIPTEN_WEBSOCKET_T socket = 0;
    SE_Mutex mutex;
    std::deque<std::string> structural;
    std::vector<std::pair<std::string, std::string>> pending;
    std::deque<std::pair<std::string, std::string>> incoming;
    CloudProvider::VariableHandler handler;
    Timer sinceLastSend;

    std::atomic<bool> connected{false};
};

} // namespace net_detail

using net_detail::CloudState;

namespace {

std::string message(const CloudState &s, const char *method, const std::string *name = nullptr, const std::string *value = nullptr, const std::string *newName = nullptr) {
    sejson::Mut msg = sejson::Mut::object();
    msg["method"] = method;
    msg["user"] = s.username;
    msg["project_id"] = s.projectId;
    if (name && !name->empty()) msg["name"] = *name;
    if (newName && !newName->empty()) msg["new_name"] = *newName;
    if (value) msg["value"] = *value;
    return msg.dump() + "\n";
}

void handleIncoming(CloudState &s, const char *data, size_t len) {
    std::string payload(data, len);
    size_t start = 0;
    while (start < payload.size()) {
        size_t end = payload.find('\n', start);
        if (end == std::string::npos) end = payload.size();
        std::string line = payload.substr(start, end - start);
        start = end + 1;
        if (line.empty()) continue;

        const sejson::Doc doc = sejson::Doc::parse(line);
        const sejson::Value json = doc.root();
        if (!json.is_object() || json.value("method", "") != "set" || !json.contains("name") || !json["name"].is_string()) continue;

        const sejson::Value v = json["value"];
        std::string value = v.is_string() ? v.get<std::string>() : v.dump();

        s.mutex.lock();
        s.incoming.emplace_back(json["name"].get<std::string>(), std::move(value));
        s.mutex.unlock();
    }
}

bool sendText(CloudState &s, const std::string &text) {
    if (!s.socket || !s.connected.load()) return false;
    return emscripten_websocket_send_utf8_text(s.socket, text.c_str()) == EMSCRIPTEN_RESULT_SUCCESS;
}

EM_BOOL onOpen(int, const EmscriptenWebSocketOpenEvent *, void *userData) {
    auto *s = static_cast<CloudState *>(userData);
    s->connected = true;
    Log::log("CloudProvider: connected to " + s->url);
    sendText(*s, message(*s, "handshake"));
    s->sinceLastSend.start();
    return EM_TRUE;
}

EM_BOOL onMessage(int, const EmscriptenWebSocketMessageEvent *event, void *userData) {
    if (event->isText && event->data && event->numBytes > 0)
        handleIncoming(*static_cast<CloudState *>(userData), reinterpret_cast<const char *>(event->data), event->numBytes);
    return EM_TRUE;
}

EM_BOOL onError(int, const EmscriptenWebSocketErrorEvent *, void *userData) {
    auto *s = static_cast<CloudState *>(userData);
    s->connected = false;
    Log::logWarning("CloudProvider: connection failed");
    return EM_TRUE;
}

EM_BOOL onClose(int, const EmscriptenWebSocketCloseEvent *, void *userData) {
    auto *s = static_cast<CloudState *>(userData);
    const bool wasConnected = s->connected.exchange(false);
    EMSCRIPTEN_WEBSOCKET_T socket = s->socket;
    s->socket = 0;
    if (socket) emscripten_websocket_delete(socket);
    if (wasConnected) Log::logWarning("CloudProvider: disconnected");
    return EM_TRUE;
}

} // namespace

CloudProvider::CloudProvider(const std::string &url, const std::string &projectId, const std::string &username,
                             const std::string &userAgent, const std::string &authToken)
    : state(std::make_shared<CloudState>()) {
    state->url = url;
    state->projectId = projectId;
    state->username = username;
    state->userAgent = userAgent;
    state->authToken = authToken;
    if (!authToken.empty()) state->protocols = "bearer!" + authToken;
    state->mutex.init();
}

CloudProvider::~CloudProvider() {
    stop();
}

void CloudProvider::onVariableUpdate(VariableHandler handler) {
    state->mutex.lock();
    state->handler = std::move(handler);
    state->mutex.unlock();
}

void CloudProvider::start() {
    if (started) return;
    if (!emscripten_websocket_is_supported()) {
        Log::logWarning("CloudProvider: WebSockets are not supported");
        return;
    }

    EmscriptenWebSocketCreateAttributes attributes;
    emscripten_websocket_init_create_attributes(&attributes);
    attributes.url = state->url.c_str();
    attributes.protocols = state->protocols.empty() ? nullptr : state->protocols.c_str();
    attributes.createOnMainThread = true;

    state->socket = emscripten_websocket_new(&attributes);
    if (state->socket <= 0) {
        state->socket = 0;
        Log::logWarning("CloudProvider: connection failed");
        return;
    }

    emscripten_websocket_set_onopen_callback(state->socket, state.get(), onOpen);
    emscripten_websocket_set_onmessage_callback(state->socket, state.get(), onMessage);
    emscripten_websocket_set_onerror_callback(state->socket, state.get(), onError);
    emscripten_websocket_set_onclose_callback(state->socket, state.get(), onClose);
    Log::log("CloudProvider: connecting to " + state->url);
    started = true;
}

void CloudProvider::stop() {
    if (!started && !state->socket) return;
    state->connected = false;
    if (state->socket) {
        EMSCRIPTEN_WEBSOCKET_T socket = state->socket;
        state->socket = 0;
        emscripten_websocket_close(socket, 1000, "close");
        emscripten_websocket_delete(socket);
    }
    started = false;
}

void CloudProvider::updateVariable(const std::string &name, const std::string &value) {
    if (!state->connected.load()) return;
    state->mutex.lock();
    bool merged = false;
    for (auto &entry : state->pending) {
        if (entry.first == name) {
            entry.second = value;
            merged = true;
            break;
        }
    }
    if (!merged) state->pending.emplace_back(name, value);
    state->mutex.unlock();
}

void CloudProvider::createVariable(const std::string &name, const std::string &value) {
    std::string msg = message(*state, "create", &name, &value);
    state->mutex.lock();
    state->structural.push_back(std::move(msg));
    state->mutex.unlock();
}

void CloudProvider::renameVariable(const std::string &oldName, const std::string &newName) {
    std::string msg = message(*state, "rename", &oldName, nullptr, &newName);
    state->mutex.lock();
    state->structural.push_back(std::move(msg));
    state->mutex.unlock();
}

void CloudProvider::deleteVariable(const std::string &name) {
    std::string msg = message(*state, "delete", &name);
    state->mutex.lock();
    state->structural.push_back(std::move(msg));
    state->mutex.unlock();
}

void CloudProvider::drainUpdates() {
    if (state->connected.load() && state->sinceLastSend.hasElapsedAndRestart(100)) {
        std::string out;
        state->mutex.lock();
        if (!state->structural.empty()) {
            out = std::move(state->structural.front());
            state->structural.pop_front();
        } else if (!state->pending.empty()) {
            out = message(*state, "set", &state->pending.front().first, &state->pending.front().second);
            state->pending.erase(state->pending.begin());
        }
        state->mutex.unlock();
        if (!out.empty()) sendText(*state, out);
    }

    std::deque<std::pair<std::string, std::string>> updates;
    VariableHandler handler;
    state->mutex.lock();
    updates.swap(state->incoming);
    handler = state->handler;
    state->mutex.unlock();

    if (!handler) return;
    for (const auto &update : updates)
        handler(update.first, update.second);
}

bool CloudProvider::isConnected() const {
    return state->connected.load();
}

#endif
