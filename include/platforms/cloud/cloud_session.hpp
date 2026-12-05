#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <platforms/cloud/cloud_options.hpp>
#include <platforms/cloud/cloud_protocol.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace Cloud {

/**
 * A full input snapshot sent by the gateway. Keys/buttons are Scratch names
 * ("a", "space", "up arrow", "A", ...). Mouse coordinates are in project-stage
 * pixels with a top-left origin.
 */
struct InputSnapshot {
    std::vector<std::string> keys;
    std::vector<std::string> buttons;
    double mouseX = 240.0;
    double mouseY = 180.0;
    bool mouseDown = false;
    int mouseButton = 0; // 0 = left, 1 = middle, 2 = right
    int scroll = 0;
    float joyLeftX = 0.0f;
    float joyLeftY = 0.0f;
    float joyRightX = 0.0f;
    float joyRightY = 0.0f;
};

/**
 * Per-instance session bridge. Owns the stdout protocol writer, the stdin
 * reader thread, the asset cache on disk, and the input mailbox. All messages
 * exchanged with the gateway are JSON frames (see docs/cloud-protocol.md).
 */
class Session {
  public:
    static Session &get();

    bool start(const Options &options);
    void shutdown(int code, const std::string &reason);

    const Options &options() const { return opts; }
    const std::string &assetsDir() const { return assetsPath; }

    // --- outbound (gateway-safe, thread-safe)
    void send(nlohmann::json message, bool replaceable = false);
    void sendScene(nlohmann::json message) { send(std::move(message), true); }
    void sendBinary(uint8_t type, std::string payload, bool realtime) {
        if (writer) writer->sendBinary(type, std::move(payload), realtime);
    }
    void log(const std::string &level, const std::string &message);

    // Interleaved 16-bit PCM, forwarded verbatim to clients as a binary frame.
    void sendAudio(const int16_t *samples, size_t frames, int rate, int channels);

    // --- assets
    std::string registerTexture(const std::vector<uint8_t> &png, int width, int height, const std::string &name);
    std::string registerSound(const std::vector<uint8_t> &wav, int rate, int channels, double duration, const std::string &name);

    // --- input / control mailbox (reader thread -> main thread)
    InputSnapshot takeInput();
    void applyControl();

    void setGreenFlagHandler(std::function<void()> handler) { greenFlagHandler = std::move(handler); }
    void setStopAllHandler(std::function<void()> handler) { stopAllHandler = std::move(handler); }

    bool shouldStop() const { return stopRequested.load(std::memory_order_relaxed); }
    std::string stopReason() const;
    void requestStop(const std::string &reason);

    // Prompt text through the client (the `ask and wait` block). Blocks the
    // runtime thread until the gateway answers or the session stops.
    std::string ask(const std::string &hint);

    // --- resync support
    void setResyncHandler(std::function<void()> handler) { resyncHandler = std::move(handler); }
    void resendAssets();

  private:
    Session() = default;

    void readerLoop();
    void handleMessage(const nlohmann::json &message);
    std::string registerAsset(const std::string &kind, const std::vector<uint8_t> &bytes, const std::string &extension, nlohmann::json metadata);

    Options opts;
    std::string assetsPath;

    std::unique_ptr<FrameWriter> writer;
    std::unique_ptr<FrameReader> reader;
    std::thread readerThread;
    std::atomic<bool> started{false};

    std::atomic<bool> stopRequested{false};
    mutable std::mutex stopMutex;
    std::string stopReasonText;

    // Reader updates this mailbox; the runtime consumes it once per frame.
    std::mutex inputMutex;
    InputSnapshot input;

    std::atomic<bool> controlGreenFlag{false};
    std::atomic<bool> controlStopAll{false};
    std::atomic<bool> controlResync{false};

    std::mutex assetMutex;
    std::unordered_map<std::string, std::string> assetIds;
    std::vector<nlohmann::json> assetRecords;

    std::mutex askMutex;
    std::condition_variable askChanged;
    std::unordered_map<int, std::string> answers;
    std::atomic<int> nextAskId{1};

    std::mutex dumpMutex;
    std::ofstream dumpFile;

    std::function<void()> resyncHandler;
    std::function<void()> greenFlagHandler;
    std::function<void()> stopAllHandler;
};

} // namespace Cloud
