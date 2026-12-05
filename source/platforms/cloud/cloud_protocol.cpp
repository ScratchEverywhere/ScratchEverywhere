#include <platforms/cloud/cloud_protocol.hpp>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unistd.h>

namespace Cloud {
namespace {

void putLength(std::string &frame, uint32_t length) {
    frame.push_back(static_cast<char>(length & 0xff));
    frame.push_back(static_cast<char>((length >> 8) & 0xff));
    frame.push_back(static_cast<char>((length >> 16) & 0xff));
    frame.push_back(static_cast<char>((length >> 24) & 0xff));
}

} // namespace

FrameWriter::FrameWriter(int fd) : fd(fd) {}

FrameWriter::~FrameWriter() {
    stop(true);
}

void FrameWriter::start() {
    if (running.exchange(true)) return;
    thread = std::thread([this]() { run(); });
}

void FrameWriter::sendJson(nlohmann::json message, bool replaceable) {
    std::string payload = message.dump();
    if (payload.size() > kMaxFramePayload) {
        std::fprintf(stderr, "[cloud] dropping oversized message (%zu bytes)\n", payload.size());
        return;
    }

    std::string frame;
    frame.reserve(payload.size() + 5);
    putLength(frame, static_cast<uint32_t>(payload.size()));
    frame.push_back(static_cast<char>(kFrameJson));
    frame.append(payload);

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (stopping.load(std::memory_order_relaxed)) return;

        if (replaceable) {
            for (auto it = queue.rbegin(); it != queue.rend(); ++it) {
                if (it->replaceable) {
                    it->payload = std::move(frame);
                    queueChanged.notify_one();
                    return;
                }
            }
        }
        queue.push_back({std::move(frame), replaceable, false});
    }
    queueChanged.notify_one();
}

void FrameWriter::sendBinary(uint8_t type, std::string payload, bool realtime) {
    if (payload.size() > kMaxFramePayload) {
        std::fprintf(stderr, "[cloud] dropping oversized binary frame (%zu bytes)\n", payload.size());
        return;
    }

    std::string frame;
    frame.reserve(payload.size() + 5);
    putLength(frame, static_cast<uint32_t>(payload.size()));
    frame.push_back(static_cast<char>(type));
    frame.append(payload);

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (stopping.load(std::memory_order_relaxed)) return;
        if (realtime && queue.size() >= kMaxRealtimeBacklog) return;
        queue.push_back({std::move(frame), false, realtime});
    }
    queueChanged.notify_one();
}

void FrameWriter::stop(bool flush) {
    if (!running.load(std::memory_order_relaxed)) return;
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopping.store(true, std::memory_order_relaxed);
        stopFlush = flush;
        if (!flush) queue.clear();
    }
    queueChanged.notify_all();
    if (thread.joinable()) thread.join();
    running.store(false, std::memory_order_relaxed);
}

bool FrameWriter::writeAll(const std::string &frame) {
    size_t offset = 0;
    while (offset < frame.size()) {
        const ssize_t written = ::write(fd, frame.data() + offset, frame.size() - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            writeFailed.store(true, std::memory_order_relaxed);
            return false;
        }
        offset += static_cast<size_t>(written);
    }
    return true;
}

void FrameWriter::run() {
    std::unique_lock<std::mutex> lock(mutex);
    while (true) {
        queueChanged.wait(lock, [this]() {
            return !queue.empty() || stopping.load(std::memory_order_relaxed);
        });

        const bool stoppingNow = stopping.load(std::memory_order_relaxed);
        if (queue.empty() && stoppingNow) break;
        if (queue.empty()) continue;

        Frame frame = std::move(queue.front());
        queue.pop_front();
        lock.unlock();

        if (!writeAll(frame.payload)) break;

        lock.lock();
        if (stoppingNow && queue.empty() && !stopFlush) break;
    }
}

FrameReader::FrameReader(int fd) : fd(fd) {}

bool FrameReader::readExact(void *destination, size_t length) {
    auto *bytes = static_cast<uint8_t *>(destination);
    size_t offset = 0;
    while (offset < length) {
        const ssize_t readBytes = ::read(fd, bytes + offset, length - offset);
        if (readBytes == 0) return false;
        if (readBytes < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        offset += static_cast<size_t>(readBytes);
    }
    return true;
}

bool FrameReader::readJson(nlohmann::json &out) {
    while (true) {
        uint8_t header[5];
        if (!readExact(header, sizeof(header))) return false;

        const uint32_t length = static_cast<uint32_t>(header[0]) |
                                (static_cast<uint32_t>(header[1]) << 8) |
                                (static_cast<uint32_t>(header[2]) << 16) |
                                (static_cast<uint32_t>(header[3]) << 24);
        const uint8_t type = header[4];

        if (length > kMaxFramePayload) return false;

        std::string payload(length, '\0');
        if (length > 0 && !readExact(payload.data(), length)) return false;

        if (type != kFrameJson) continue;

        out = nlohmann::json::parse(payload, nullptr, false);
        if (out.is_discarded() || !out.is_object()) continue;
        return true;
    }
}

} // namespace Cloud
