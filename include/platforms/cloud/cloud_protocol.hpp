#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

namespace Cloud {

constexpr uint32_t kMaxFramePayload = 16 * 1024 * 1024;
constexpr uint8_t kFrameJson = 1;
constexpr uint8_t kFrameBinary = 2;
constexpr uint8_t kFrameAudio = 3;

// Keep the writer queue short. Beyond this depth the gateway is not keeping
// up, so real-time frames (audio, scenes) are dropped instead of adding
// latency. Control messages are never dropped.
constexpr size_t kMaxRealtimeBacklog = 8;

/**
 * Length-prefixed frame writer: [u32 little-endian payload length][u8 type][payload].
 *
 * Writes happen on a dedicated thread so the runtime never blocks on a slow
 * gateway pipe. Scene updates are replaceable: if one is still queued when a
 * newer one arrives, the stale frame is dropped instead of queueing latency.
 */
class FrameWriter {
  public:
    explicit FrameWriter(int fd);
    ~FrameWriter();

    void start();
    void stop(bool flush);

    void sendJson(nlohmann::json message, bool replaceable = false);
    /**
     * Queues a raw frame with an explicit type byte. `realtime` frames are
     * dropped when the writer already has a backlog, which keeps audio and
     * scene updates from ever building latency.
     */
    void sendBinary(uint8_t type, std::string payload, bool realtime);
    bool failed() const { return writeFailed.load(std::memory_order_relaxed); }

  private:
    struct Frame {
        std::string payload;
        bool replaceable;
        bool realtime;
    };

    void run();
    bool writeAll(const std::string &frame);

    int fd;
    std::thread thread;
    std::mutex mutex;
    std::condition_variable queueChanged;
    std::deque<Frame> queue;
    std::atomic<bool> running{false};
    std::atomic<bool> stopping{false};
    std::atomic<bool> writeFailed{false};
    bool stopFlush = false;
};

/**
 * Blocking frame reader used by the session input thread. Frames that are not
 * JSON are skipped so future binary messages cannot desynchronize the stream.
 */
class FrameReader {
  public:
    explicit FrameReader(int fd);

    // Returns false on EOF or a malformed/oversized frame.
    bool readJson(nlohmann::json &out);

  private:
    int fd;

    bool readExact(void *destination, size_t length);
};

} // namespace Cloud
