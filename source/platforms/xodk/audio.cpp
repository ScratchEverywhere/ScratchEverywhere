#include <atomic>
#include <audio/xbox/audio_xbox.hpp>
#include <audiostack.hpp>
#include <chrono>
#include <cstring>
#include <thread.hpp>
#include <thread>
#include <xodk.hpp>
namespace apu = xodk::audio::apu;
namespace mem = xodk::runtime::memory;
namespace {
apu::Voice voice{};
apu::Buffer buffers[2]{};
void *memory[2]{};
std::atomic<bool> running{false};
std::atomic<unsigned> completed{0};
SE_Thread worker;
bool initialized = false, created = false;
constexpr unsigned frames = 2048, bytes = frames * 2 * sizeof(int16_t);
void callback(apu::Voice *, void *) { completed.fetch_add(1, std::memory_order_release); }
void cleanup() {
    running = false;
    worker.join();
    if (created) {
        apu::SetBufferCallback(voice, nullptr, nullptr);
        (void)apu::StopVoice(voice);
        apu::DestroyVoice(voice);
        created = false;
    }
    if (initialized) {
        apu::Shutdown();
        initialized = false;
    }
    for (auto &p : memory) {
        mem::FreeContiguous(p);
        p = nullptr;
    }
}
} // namespace
SoundDevice_XboxAudio::SoundDevice_XboxAudio() {
    if (apu::Initialize() != apu::Result::SUCCESS) {
        error = "XODK APU initialization failed";
        return;
    }
    initialized = true;
    if (apu::CreateVoice(voice, {static_cast<uint32_t>(Mixer::rate), 2, 2, apu::Codec::PCM, apu::VoiceType::STREAM_2D}) != apu::Result::SUCCESS) {
        error = "XODK voice creation failed";
        cleanup();
        return;
    }
    created = true;
    for (unsigned i = 0; i < 2; ++i) {
        memory[i] = mem::AllocateContiguous(bytes, mem::CacheMode::WRITE_COMBINED);
        if (!memory[i]) {
            error = "XODK audio allocation failed";
            cleanup();
            return;
        }
        std::memset(memory[i], 0, bytes);
        buffers[i] = {memory[i], bytes};
        if (apu::QueueBuffer(voice, buffers[i]) != apu::Result::SUCCESS) {
            error = "XODK audio queue failed";
            cleanup();
            return;
        }
    }
    completed = 0;
    apu::SetBufferCallback(voice, callback, nullptr);
    running = true;
    if (!worker.create([](void *) {
            unsigned next = 0;
            while (running.load(std::memory_order_acquire)) {
                if (completed.load(std::memory_order_acquire) == 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                completed.fetch_sub(1, std::memory_order_acq_rel);
                Mixer::requestSound(static_cast<short *>(memory[next]), frames);
                __asm__ volatile("sfence" ::: "memory");
                if (apu::QueueBuffer(voice, buffers[next]) != apu::Result::SUCCESS) {
                    running = false;
                    break;
                }
                if (apu::GetVoiceState(voice) != apu::VoiceState::PLAYING) (void)apu::StartVoice(voice);
                next = (next + 1) % 2;
            }
        },
                       nullptr, 64 * 1024, 999, -2, "audio")) {
        error = "XODK audio worker creation failed";
        cleanup();
        return;
    }
    if (apu::StartVoice(voice) != apu::Result::SUCCESS) {
        error = "XODK audio start failed";
        cleanup();
    }
}
SoundDevice_XboxAudio::~SoundDevice_XboxAudio() {
    cleanup();
    Mixer::cleanupAudio();
}
