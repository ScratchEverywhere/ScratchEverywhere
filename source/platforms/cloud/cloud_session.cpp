#include <platforms/cloud/cloud_session.hpp>
#include <platforms/cloud/cloud_assets.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace Cloud {
namespace {

template <typename T>
void readNumber(const nlohmann::json &object, const char *key, T &out) {
    auto it = object.find(key);
    if (it == object.end() || it->is_null()) return;
    if (it->is_number()) out = static_cast<T>(it->get<double>());
}

bool readBool(const nlohmann::json &object, const char *key, bool fallback) {
    auto it = object.find(key);
    if (it == object.end() || !it->is_boolean()) return fallback;
    return it->get<bool>();
}

std::string readString(const nlohmann::json &object, const char *key, const std::string &fallback = {}) {
    auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

void readStringArray(const nlohmann::json &object, const char *key, std::vector<std::string> &out) {
    auto it = object.find(key);
    if (it == object.end() || !it->is_array()) return;
    out.clear();
    out.reserve(it->size());
    for (const auto &entry : *it) {
        if (entry.is_string()) out.push_back(entry.get<std::string>());
    }
}

} // namespace

Session &Session::get() {
    static Session instance;
    return instance;
}

bool Session::start(const Options &options) {
    if (started.exchange(true)) return true;

    opts = options;

    assetsPath = opts.sessionDir + "/assets";
    std::error_code ec;
    std::filesystem::create_directories(assetsPath, ec);
    if (ec) {
        std::fprintf(stderr, "[cloud] cannot create asset directory '%s': %s\n", assetsPath.c_str(), ec.message().c_str());
        started.store(false);
        return false;
    }

    writer = std::make_unique<FrameWriter>(opts.outFd);
    writer->start();

    if (opts.dumpProtocol) {
        dumpFile.open(opts.sessionDir + "/protocol.ndjson", std::ios::out | std::ios::trunc);
    }

    nlohmann::json hello = {
        {"type", "hello"},
        {"protocol", 1},
        {"name", "SE! Cloud"},
        {"pid", static_cast<int>(getpid())},
        {"session", opts.sessionDir},
        {"assets", "assets"},
    };
    send(hello);

    reader = std::make_unique<FrameReader>(opts.inFd);
    readerThread = std::thread([this]() { readerLoop(); });

    return true;
}

void Session::shutdown(int code, const std::string &reason) {
    if (!started.load(std::memory_order_relaxed)) return;

    requestStop(reason);

    if (writer) {
        nlohmann::json exitMessage = {{"type", "exit"}, {"code", code}};
        if (!reason.empty()) exitMessage["reason"] = reason;
        writer->sendJson(exitMessage);
        writer->stop(true);
    }

    if (readerThread.joinable()) {
        // The reader is blocked on stdin. If the process is exiting anyway we
        // simply detach; when stdin is still an open pipe the gateway closes it
        // on exit and the thread unwinds on its own.
        readerThread.detach();
    }
}

void Session::send(nlohmann::json message, bool replaceable) {
    if (opts.dumpProtocol) {
        std::lock_guard<std::mutex> lock(dumpMutex);
        if (dumpFile) dumpFile << message.dump() << '\n';
    }
    if (!writer) return;
    writer->sendJson(std::move(message), replaceable);
}

void Session::log(const std::string &level, const std::string &message) {
    send({{"type", "log"}, {"level", level}, {"message", message}});
}

void Session::sendAudio(const int16_t *samples, size_t frames, int rate, int channels) {
    if (!writer || samples == nullptr || frames == 0 || channels <= 0) return;

    const size_t bytes = frames * static_cast<size_t>(channels) * sizeof(int16_t);
    std::string payload;
    payload.reserve(8 + bytes);
    payload.push_back(static_cast<char>(rate & 0xff));
    payload.push_back(static_cast<char>((rate >> 8) & 0xff));
    payload.push_back(static_cast<char>((rate >> 16) & 0xff));
    payload.push_back(static_cast<char>((rate >> 24) & 0xff));
    payload.push_back(static_cast<char>(channels & 0xff));
    payload.push_back(static_cast<char>((channels >> 8) & 0xff));
    payload.push_back(0);
    payload.push_back(0);
    payload.append(reinterpret_cast<const char *>(samples), bytes);

    writer->sendBinary(kFrameAudio, std::move(payload), true);
}

std::string Session::registerTexture(const std::vector<uint8_t> &png, int width, int height, const std::string &name) {
    if (png.empty()) return {};
    nlohmann::json metadata = {
        {"kind", "texture"},
        {"width", width},
        {"height", height},
        {"name", name},
    };
    return registerAsset("texture", png, ".png", std::move(metadata));
}

std::string Session::registerSound(const std::vector<uint8_t> &wav, int rate, int channels, double duration, const std::string &name) {
    if (wav.empty()) return {};
    nlohmann::json metadata = {
        {"kind", "sound"},
        {"rate", rate},
        {"channels", channels},
        {"duration", duration},
        {"name", name},
    };
    return registerAsset("sound", wav, ".wav", std::move(metadata));
}

std::string Session::registerAsset(const std::string &kind, const std::vector<uint8_t> &bytes, const std::string &extension, nlohmann::json metadata) {
    if (bytes.empty()) return {};

    const std::string id = contentHash(bytes.data(), bytes.size());

    {
        std::lock_guard<std::mutex> lock(assetMutex);
        auto found = assetIds.find(id);
        if (found != assetIds.end()) return id;
    }

    const std::string fileName = id + extension;
    const std::string path = assetsPath + "/" + fileName;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "[cloud] failed to write asset %s\n", path.c_str());
            return {};
        }
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            std::fprintf(stderr, "[cloud] failed to finish writing asset %s\n", path.c_str());
            return {};
        }
    }

    metadata["type"] = "asset";
    metadata["id"] = id;
    metadata["kind"] = kind;
    metadata["file"] = "assets/" + fileName;
    metadata["size"] = bytes.size();

    {
        std::lock_guard<std::mutex> lock(assetMutex);
        if (assetIds.find(id) != assetIds.end()) return id;
        assetIds.emplace(id, fileName);
        assetRecords.push_back(metadata);
    }

    send(metadata);
    return id;
}

void Session::resendAssets() {
    std::vector<nlohmann::json> records;
    {
        std::lock_guard<std::mutex> lock(assetMutex);
        records = assetRecords;
    }
    for (const auto &record : records) send(record);
}

InputSnapshot Session::takeInput() {
    std::lock_guard<std::mutex> lock(inputMutex);
    InputSnapshot snapshot = input;
    input.scroll = 0;
    return snapshot;
}

void Session::applyControl() {
    if (controlGreenFlag.exchange(false, std::memory_order_relaxed)) {
        if (greenFlagHandler) greenFlagHandler();
    }
    if (controlStopAll.exchange(false, std::memory_order_relaxed)) {
        if (stopAllHandler) stopAllHandler();
    }
    if (controlResync.exchange(false, std::memory_order_relaxed)) {
        resendAssets();
        if (resyncHandler) resyncHandler();
    }
}

std::string Session::stopReason() const {
    std::lock_guard<std::mutex> lock(stopMutex);
    return stopReasonText;
}

void Session::requestStop(const std::string &reason) {
    {
        std::lock_guard<std::mutex> lock(stopMutex);
        if (stopRequested.load(std::memory_order_relaxed)) return;
        stopReasonText = reason;
    }
    stopRequested.store(true, std::memory_order_relaxed);
    askChanged.notify_all();
}

std::string Session::ask(const std::string &hint) {
    if (stopRequested.load(std::memory_order_relaxed)) return {};

    const int id = nextAskId.fetch_add(1, std::memory_order_relaxed);
    send({{"type", "ask"}, {"id", id}, {"hint", hint}});

    std::unique_lock<std::mutex> lock(askMutex);
    const bool answered = askChanged.wait_for(lock, std::chrono::seconds(300), [&]() {
        return answers.find(id) != answers.end() || stopRequested.load(std::memory_order_relaxed);
    });
    if (!answered || stopRequested.load(std::memory_order_relaxed)) {
        answers.erase(id);
        return {};
    }

    std::string answer = answers[id];
    answers.erase(id);
    return answer;
}

void Session::handleMessage(const nlohmann::json &message) {
    const std::string type = readString(message, "type");
    if (type == "input") {
        std::lock_guard<std::mutex> lock(inputMutex);
        readStringArray(message, "keys", input.keys);
        readStringArray(message, "buttons", input.buttons);
        readNumber(message, "x", input.mouseX);
        readNumber(message, "y", input.mouseY);
        input.mouseDown = readBool(message, "down", input.mouseDown);
        readNumber(message, "button", input.mouseButton);
        int scroll = 0;
        readNumber(message, "scroll", scroll);
        input.scroll += scroll;
        readNumber(message, "lx", input.joyLeftX);
        readNumber(message, "ly", input.joyLeftY);
        readNumber(message, "rx", input.joyRightX);
        readNumber(message, "ry", input.joyRightY);
        return;
    }

    if (type == "answer") {
        int id = 0;
        readNumber(message, "id", id);
        const std::string text = readString(message, "text");
        {
            std::lock_guard<std::mutex> lock(askMutex);
            answers[id] = text;
        }
        askChanged.notify_all();
        return;
    }

    if (type == "control") {
        const std::string action = readString(message, "action");
        if (action == "greenflag") {
            controlGreenFlag.store(true, std::memory_order_relaxed);
        } else if (action == "stopall" || action == "stop") {
            controlStopAll.store(true, std::memory_order_relaxed);
        } else if (action == "resync") {
            controlResync.store(true, std::memory_order_relaxed);
        }
        return;
    }

    if (type == "ping") {
        nlohmann::json pong = {{"type", "pong"}};
        auto it = message.find("t");
        if (it != message.end()) pong["t"] = *it;
        send(pong);
        return;
    }

    if (type == "shutdown") {
        requestStop(readString(message, "reason", "gateway requested shutdown"));
        return;
    }
}

void Session::readerLoop() {
    nlohmann::json message;
    while (reader && reader->readJson(message)) {
        handleMessage(message);
    }
    requestStop("gateway closed the connection");
}

} // namespace Cloud
