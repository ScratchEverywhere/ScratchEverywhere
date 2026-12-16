#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_SIMD
#include <audio/playdate/audio_convert.hpp>
#include <cstdio>
#include <cstring>
#include <dr_mp3.h>
#include <filesystem.hpp>
#include <log.hpp>
#include <timer.hpp>
#include <vector>

#ifdef ENABLE_AUDIO

namespace PlaydateAudio {

namespace {
constexpr char Ident[] = "Playdate AUD";
constexpr char Incomplete[] = "Playdate AUX";
constexpr int HeaderBytes = 16;
constexpr uint32_t MaxRate = 24000;
constexpr uint8_t Format16bitMono = 2;
constexpr size_t ReadFrames = 1152;
constexpr size_t OutputSamples = 8192;
} // namespace

std::string cachePath(const std::string &mp3Path) {
    const size_t dot = mp3Path.find_last_of('.');
    const size_t slash = mp3Path.find_last_of('/');
    const size_t base = dot != std::string::npos && (slash == std::string::npos || dot > slash) ? dot : mp3Path.size();
    return mp3Path.substr(0, base) + ".pda";
}

bool cacheValid(const std::string &pdaPath) {
    FILE *f = std::fopen(pdaPath.c_str(), "rb");
    if (!f) return false;
    char header[HeaderBytes] = {0};
    const bool ok = std::fread(header, 1, HeaderBytes, f) == HeaderBytes && std::memcmp(header, Ident, 12) == 0;
    std::fclose(f);
    return ok;
}

struct Converter::State {
    drmp3 mp3;
    bool opened = false;
    FILE *out = nullptr;
    std::string target;
    uint32_t factor = 1, outRate = 0;
    uint32_t accumulated = 0;
    int32_t sum = 0;
    uint64_t written = 0;
    std::vector<int16_t> pcm, output;

    ~State() { close(); }

    void close() {
        if (out) std::fclose(out);
        out = nullptr;
        if (opened) drmp3_uninit(&mp3);
        opened = false;
    }

    bool flush() {
        if (output.empty()) return true;
        const size_t bytes = output.size() * sizeof(int16_t);
        const bool ok = std::fwrite(output.data(), 1, bytes, out) == bytes;
        written += output.size();
        output.clear();
        return ok;
    }
};

Converter::Converter() = default;
Converter::~Converter() {
    if (state_ && state_->out) FileSystem::removeFile(state_->target + ".tmp");
}

bool Converter::begin(const std::string &mp3Path) {
    state_ = std::make_unique<State>();
    State &s = *state_;
    s.target = cachePath(mp3Path);
    if (!drmp3_init_file(&s.mp3, mp3Path.c_str(), nullptr)) return false;
    s.opened = true;
    if (s.mp3.channels == 0 || s.mp3.sampleRate == 0) return false;
    s.factor = (s.mp3.sampleRate + MaxRate - 1) / MaxRate;
    s.outRate = s.mp3.sampleRate / s.factor;
    s.out = std::fopen((s.target + ".tmp").c_str(), "wb");
    if (!s.out) return false;
    unsigned char header[HeaderBytes];
    std::memcpy(header, Incomplete, 12);
    header[12] = s.outRate & 0xff;
    header[13] = (s.outRate >> 8) & 0xff;
    header[14] = (s.outRate >> 16) & 0xff;
    header[15] = Format16bitMono;
    if (std::fwrite(header, 1, HeaderBytes, s.out) != HeaderBytes) return false;
    s.pcm.resize(ReadFrames * s.mp3.channels);
    s.output.reserve(OutputSamples);
    return true;
}

Converter::Status Converter::step(int budgetMs) {
    if (!state_ || !state_->out) return Status::Failed;
    State &s = *state_;
    Timer budget;
    const uint32_t channels = s.mp3.channels;
    while (true) {
        const drmp3_uint64 got = drmp3_read_pcm_frames_s16(&s.mp3, ReadFrames, s.pcm.data());
        for (drmp3_uint64 frame = 0; frame < got; frame++) {
            int32_t mixed = 0;
            for (uint32_t c = 0; c < channels; c++)
                mixed += s.pcm[frame * channels + c];
            s.sum += mixed / static_cast<int32_t>(channels);
            if (++s.accumulated == s.factor) {
                s.output.push_back(static_cast<int16_t>(s.sum / static_cast<int32_t>(s.factor)));
                s.sum = 0;
                s.accumulated = 0;
            }
        }
        if (s.output.size() >= OutputSamples - ReadFrames && !s.flush()) return Status::Failed;
        if (got == 0) break;
        if (budget.hasElapsed(budgetMs)) return Status::Working;
    }
    if (!s.flush()) return Status::Failed;

    std::fseek(s.out, 0, SEEK_SET);
    if (std::fwrite(Ident, 1, 12, s.out) != 12) return Status::Failed;
    std::fclose(s.out);
    s.out = nullptr;
    FileSystem::renameFile(s.target + ".tmp", s.target);
    return cacheValid(s.target) ? Status::Done : Status::Failed;
}

int Converter::seconds() const {
    if (!state_ || state_->outRate == 0) return 0;
    return static_cast<int>(state_->written / state_->outRate);
}

} // namespace PlaydateAudio

#endif
