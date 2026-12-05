#include "audio_cloud.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <chrono>
#include <cstdint>
#include <platforms/cloud/cloud_session.hpp>

SoundDevice_Cloud::SoundDevice_Cloud() {
#ifdef ENABLE_AUDIO
    running = true;
    thread = std::thread([this]() { run(); });
#endif
}

SoundDevice_Cloud::~SoundDevice_Cloud() {
#ifdef ENABLE_AUDIO
    running = false;
    if (thread.joinable()) thread.join();
    Mixer::cleanupAudio();
#endif
}

void SoundDevice_Cloud::run() {
#ifdef ENABLE_AUDIO
    using clock = std::chrono::steady_clock;
    constexpr int maxPumpFrames = Mixer::rate / 4;
    constexpr int chunkFrames = Mixer::rate / 50;

    buffer.resize(static_cast<size_t>(maxPumpFrames) * 2);

    auto last = clock::now();
    double owed = 0.0;

    while (running.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));

        const auto now = clock::now();
        owed += std::chrono::duration<double>(now - last).count() * Mixer::rate;
        last = now;

        int due = static_cast<int>(owed);
        owed -= due;
        if (due > maxPumpFrames) due = maxPumpFrames;

        while (due > 0) {
            const int frames = std::min(due, chunkFrames);
            std::fill(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(frames) * 2, 0);
            Mixer::requestSound(buffer.data(), frames);
            Cloud::Session::get().sendAudio(reinterpret_cast<const int16_t *>(buffer.data()),
                                            static_cast<size_t>(frames), static_cast<int>(Mixer::rate), 2);
            due -= frames;
        }
    }
#endif
}
