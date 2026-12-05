#pragma once
#include "nonstd/expected.hpp"
#include <atomic>
#include <audio.hpp>
#include <se_export.hpp>
#include <thread>
#include <vector>

/**
 * Audio backend for the cloud node. It pumps the existing software mixer at
 * real time and forwards the mixed stereo PCM to the gateway, which relays it
 * to clients as a binary frame. Clients therefore need no decoders and hear
 * exactly what the runtime mixed (sounds, music, pitch, pan, volume).
 */
class SE_EXPORT SoundDevice_Cloud : public SoundDevice {
  public:
    SoundDevice_Cloud();
    ~SoundDevice_Cloud() override;

  private:
    void run();

    std::thread thread;
    std::atomic<bool> running{false};
    std::vector<short> buffer;
};
