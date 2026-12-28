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

// Plain, worker-owned counters are readable in gdb without atomic pretty printers.
struct XodkAudioDiagnostics {
    volatile unsigned mixedBuffers = 0;
    volatile unsigned recoveries = 0;
    volatile unsigned playbackFrame = 0;
    volatile unsigned nextChunk = 1;
};
XodkAudioDiagnostics se_xodk_audio;

namespace {
apu::Voice voice{};
apu::Buffer buffer{};
void *memory = nullptr;
std::atomic<bool> running{false};
SE_Thread worker;
bool initialized = false, created = false;
constexpr unsigned frames = 1024, frameBytes = 2 * sizeof(int16_t);
constexpr unsigned chunks = 4, chunkBytes = frames * frameBytes, ringBytes = chunks * chunkBytes;
constexpr auto serviceBudget = std::chrono::microseconds(1000000ull * (chunks - 2) * frames / Mixer::rate);

unsigned playingChunk() {
    // Pinned v0.1.3 returns hardware sample frames here, despite its header's
    // "bytes" comment. This matches the bundled SDL audio driver's PlayingChunk.
    const unsigned frame = apu::GetPlaybackOffset(voice);
    se_xodk_audio.playbackFrame = frame;
    return (frame / frames) % chunks;
}
unsigned chunksAhead(unsigned next, unsigned playing) { return (next + chunks - playing) % chunks; }
void recover(unsigned playing) {
    // Follow the SDK's ring recovery: silence stale PCM and restart just ahead
    // of the playback cursor, rather than replaying old chunks or changing pitch.
    std::memset(memory, 0, ringBytes);
    __asm__ volatile("sfence" ::: "memory");
    se_xodk_audio.nextChunk = (playing + 1) % chunks;
    se_xodk_audio.recoveries = se_xodk_audio.recoveries + 1;
    const unsigned count = se_xodk_audio.recoveries;
    if (count <= 4 || (count & (count - 1)) == 0)
        xodk::debug::output::Print("<WARN> Audio ring underrun: %u; stale samples silenced\n", count);
}
void pump(void *) {
    short samples[frames * 2];
    auto observed = std::chrono::steady_clock::now();
    while (running.load(std::memory_order_acquire)) {
        auto now = std::chrono::steady_clock::now();
        unsigned playing = playingChunk();
        // After losing the two-chunk write-ahead window, the modulo cursor alone
        // cannot distinguish valid queued PCM from chunks already played.
        if (now - observed >= serviceBudget || chunksAhead(se_xodk_audio.nextChunk, playing) == 0)
            recover(playing);
        observed = now;
        if (chunksAhead(se_xodk_audio.nextChunk, playing) > chunks - 2) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        Mixer::requestSound(samples, frames);
        if (!running.load(std::memory_order_acquire)) break;
        // Mixing can block on a decoder or mixer lock. Recheck the cursor before
        // committing; never publish new PCM into the chunk currently being played.
        now = std::chrono::steady_clock::now();
        playing = playingChunk();
        const unsigned ahead = chunksAhead(se_xodk_audio.nextChunk, playing);
        if (now - observed >= serviceBudget || ahead == 0 || ahead > chunks - 2)
            recover(playing);
        observed = now;
        const unsigned next = se_xodk_audio.nextChunk;
        std::memcpy(static_cast<unsigned char *>(memory) + next * chunkBytes, samples, chunkBytes);
        __asm__ volatile("sfence" ::: "memory");
        se_xodk_audio.nextChunk = (next + 1) % chunks;
        se_xodk_audio.mixedBuffers = se_xodk_audio.mixedBuffers + 1;
    }
}
void cleanup() {
    running = false;
    worker.join();
    if (created) {
        (void)apu::StopVoice(voice);
        apu::DestroyVoice(voice);
        created = false;
    }
    if (initialized) {
        apu::Shutdown();
        initialized = false;
    }
    mem::FreeContiguous(memory);
    memory = nullptr;
}
} // namespace
SoundDevice_XboxAudio::SoundDevice_XboxAudio() {
    se_xodk_audio = {};
    if (apu::Initialize() != apu::Result::SUCCESS) {
        error = "XODK APU initialization failed";
        return;
    }
    initialized = true;
    if (apu::CreateVoice(voice, {static_cast<uint32_t>(Mixer::rate), 2, 2, apu::Codec::PCM, apu::VoiceType::STATIC_2D}) != apu::Result::SUCCESS) {
        error = "XODK voice creation failed";
        cleanup();
        return;
    }
    created = true;
    memory = mem::AllocateContiguous(ringBytes, mem::CacheMode::WRITE_COMBINED);
    if (!memory) {
        error = "XODK audio allocation failed";
        cleanup();
        return;
    }
    std::memset(memory, 0, ringBytes);
    __asm__ volatile("sfence" ::: "memory");
    buffer = {memory, ringBytes};
    if (apu::SubmitBuffer(voice, buffer) != apu::Result::SUCCESS || apu::SetLooping(voice, true) != apu::Result::SUCCESS) {
        error = "XODK audio ring setup failed";
        cleanup();
        return;
    }
    if (apu::StartVoice(voice) != apu::Result::SUCCESS) {
        error = "XODK audio start failed";
        cleanup();
        return;
    }
    running = true;
    if (!worker.create(pump, nullptr, 64 * 1024, 999, -2, "audio")) {
        error = "XODK audio worker creation failed";
        cleanup();
    }
}
SoundDevice_XboxAudio::~SoundDevice_XboxAudio() {
    cleanup();
    Mixer::cleanupAudio();
}
