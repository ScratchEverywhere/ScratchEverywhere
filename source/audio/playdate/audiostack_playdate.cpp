#define DR_WAV_IMPLEMENTATION
#include "audiostack.hpp"
#include "os.hpp"
#include "runtime.hpp"
#include "unzip.hpp"
#include <algorithm>
#include <audio/playdate/audio_convert.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <log.hpp>
#include <playdate.hpp>
#include <unordered_set>
#include <vector>

#ifdef ENABLE_AUDIO

namespace {
constexpr size_t SampleCacheLimit = 2 * 1024 * 1024;

struct CachedSample {
    AudioSample *sample = nullptr;
    size_t bytes = 0;
    int users = 0;
    uint32_t lastUsed = 0;
};
std::unordered_map<std::string, CachedSample> sampleCache;
size_t sampleCacheBytes = 0;
uint32_t sampleClock = 0;

void evictSamples() {
    while (sampleCacheBytes > SampleCacheLimit) {
        auto victim = sampleCache.end();
        for (auto it = sampleCache.begin(); it != sampleCache.end(); ++it)
            if (it->second.users == 0 && (victim == sampleCache.end() || it->second.lastUsed < victim->second.lastUsed)) victim = it;
        if (victim == sampleCache.end()) return;
        se_pd->sound->sample->freeSample(victim->second.sample);
        sampleCacheBytes -= victim->second.bytes;
        sampleCache.erase(victim);
    }
}

AudioSample *borrowSample(const std::string &key) {
    const auto found = sampleCache.find(key);
    if (found == sampleCache.end()) return nullptr;
    found->second.users++;
    found->second.lastUsed = ++sampleClock;
    return found->second.sample;
}

void storeSample(const std::string &key, AudioSample *sample) {
    uint8_t *data;
    SoundFormat format;
    uint32_t rate, length = 0;
    se_pd->sound->sample->getData(sample, &data, &format, &rate, &length);
    CachedSample &entry = sampleCache[key];
    entry.sample = sample;
    entry.bytes = length;
    entry.users = 1;
    entry.lastUsed = ++sampleClock;
    sampleCacheBytes += length;
    evictSamples();
}

void returnSample(const std::string &key) {
    const auto found = sampleCache.find(key);
    if (found == sampleCache.end()) return;
    if (found->second.users > 0) found->second.users--;
    evictSamples();
}

AudioSample *decodeWav(const unsigned char *data, size_t size) {
    unsigned int channels = 0, rate = 0;
    drwav_uint64 frames = 0;
    int16_t *pcm = drwav_open_memory_and_read_pcm_frames_s16(data, size, &channels, &rate, &frames, nullptr);
    if (!pcm) return nullptr;
    AudioSample *sample = nullptr;
    if ((channels == 1 || channels == 2) && frames > 0) {
        const size_t bytes = static_cast<size_t>(frames) * channels * sizeof(int16_t);
        uint8_t *copy = static_cast<uint8_t *>(se_pd->system->realloc(nullptr, bytes));
        if (copy) {
            std::memcpy(copy, pcm, bytes);
            sample = se_pd->sound->sample->newSampleFromData(copy, channels == 1 ? kSound16bitMono : kSound16bitStereo, rate, static_cast<int>(bytes), 1);
            if (!sample) se_pd->system->realloc(copy, 0);
        }
    }
    drwav_free(pcm, nullptr);
    return sample;
}

using Format = SoundStream::Format;

Format detectFormat(const unsigned char *header, size_t size) {
    if (size >= 4 && std::memcmp(header, "RIFF", 4) == 0) return Format::WAV;
    if (size >= 3 && std::memcmp(header, "ID3", 3) == 0) return Format::MP3;
    if (size >= 2 && header[0] == 0xff && (header[1] & 0xe0) == 0xe0) return Format::MP3;
    if (size >= 4 && std::memcmp(header, "OggS", 4) == 0) return Format::Ogg;
    return Format::Unknown;
}

float playbackSpeed = 1.0f;
std::unordered_set<std::string> failedSoundLoads;
} // namespace

struct SoundStream::PlaydateVoice {
    FilePlayer *file = nullptr;
    SamplePlayer *sample = nullptr;
    std::string sampleKey;
    unsigned char *mp3Data = nullptr;
    size_t mp3Size = 0;
    size_t mp3Position = 0;
    volatile bool finished = false;
    int polls = 0;
};

namespace {
void onFinished(SoundSource *, void *userdata) {
    static_cast<SoundStream::PlaydateVoice *>(userdata)->finished = true;
}

int readMp3(uint8_t *data, int bytes, void *userdata) {
    auto *voice = static_cast<SoundStream::PlaydateVoice *>(userdata);
    const size_t count = std::min<size_t>(bytes, voice->mp3Size - voice->mp3Position);
    std::memcpy(data, voice->mp3Data + voice->mp3Position, count);
    voice->mp3Position += count;
    return static_cast<int>(count);
}
} // namespace

SoundConfig::SoundConfig() {
    this->volume = 100;
    this->pan = 0;
    this->pitch = 1;
}

void SoundStream::clearFileCache() {
    for (auto it = sampleCache.begin(); it != sampleCache.end();) {
        if (it->second.users == 0) {
            se_pd->sound->sample->freeSample(it->second.sample);
            sampleCacheBytes -= it->second.bytes;
            it = sampleCache.erase(it);
        } else {
            ++it;
        }
    }
}

double SoundStream::positionSeconds() const {
    if (!voice) return 0.0;
    if (voice->file) return se_pd->sound->fileplayer->getOffset(voice->file);
    if (voice->sample) return se_pd->sound->sampleplayer->getOffset(voice->sample);
    return 0.0;
}

int SoundStream::read(float *, int) { return 0; }

void SoundStream::applyConfig() {
    if (!voice) return;
    const float volume = playbackSpeed > 0 ? config.volume / 100.0f : 0.0f;
    const float pan = std::clamp(config.pan / 100.0f, -1.0f, 1.0f);
    const float left = volume * (pan <= 0 ? 1.0f : 1.0f - pan);
    const float right = volume * (pan >= 0 ? 1.0f : 1.0f + pan);
    const float pitch = std::clamp(config.pitch, 0.125f, 8.0f);
    if (voice->file) {
        se_pd->sound->fileplayer->setVolume(voice->file, left, right);
        se_pd->sound->fileplayer->setRate(voice->file, pitch);
    } else if (voice->sample) {
        se_pd->sound->sampleplayer->setVolume(voice->sample, left, right);
        se_pd->sound->sampleplayer->setRate(voice->sample, pitch);
    }
}

void SoundStream::applyPause() {
    if (!voice) return;
    const bool pause = userPaused || paused;
    if (voice->file) {
        if (pause) se_pd->sound->fileplayer->pause(voice->file);
        else se_pd->sound->fileplayer->play(voice->file, 1);
    } else if (voice->sample) {
        se_pd->sound->sampleplayer->setPaused(voice->sample, pause ? 1 : 0);
    }
}

void SoundStream::halt() {
    if (!voice) return;
    if (voice->file) se_pd->sound->fileplayer->stop(voice->file);
    else if (voice->sample) se_pd->sound->sampleplayer->stop(voice->sample);
}

void SoundStream::refresh() {
    if (paused || userPaused || !voice) return;
    voice->polls++;
    bool playing = true;
    if (voice->file) playing = se_pd->sound->fileplayer->isPlaying(voice->file) != 0;
    else if (voice->sample) playing = se_pd->sound->sampleplayer->isPlaying(voice->sample) != 0;
    if (voice->finished || (!playing && voice->polls > 3)) paused = true;
}

bool SoundStream::start(SoundStream::Format format, const std::string &filePath, unsigned char *memory, size_t memorySize, double startSeconds) {
    voice = new PlaydateVoice;
    const auto *sound = se_pd->sound;

    if (format == Format::WAV) {
        const std::string key = filePath.empty() ? "mem:" + name : filePath;
        AudioSample *sample = borrowSample(key);
        if (!sample) {
            if (!filePath.empty()) sample = sound->sample->load(filePath.c_str());
            if (sample) {
                storeSample(key, sample);
            } else {
                std::vector<unsigned char> loaded;
                const unsigned char *data = memory;
                size_t size = memorySize;
                if (!data) {
                    FILE *f = std::fopen(filePath.c_str(), "rb");
                    if (!f) {
                        error = "Could not open audio file: " + filePath;
                        return false;
                    }
                    std::fseek(f, 0, SEEK_END);
                    loaded.resize(static_cast<size_t>(std::ftell(f)));
                    std::fseek(f, 0, SEEK_SET);
                    if (std::fread(loaded.data(), 1, loaded.size(), f) != loaded.size()) loaded.clear();
                    std::fclose(f);
                    data = loaded.data();
                    size = loaded.size();
                }
                sample = size ? decodeWav(data, size) : nullptr;
                if (!sample) {
                    error = "Failed to load WAV file: " + (filePath.empty() ? name : filePath);
                    return false;
                }
                storeSample(key, sample);
            }
        }
        voice->sampleKey = key;
        voice->sample = sound->sampleplayer->newPlayer();
        if (!voice->sample) {
            error = "Out of audio players.";
            return false;
        }
        sound->sampleplayer->setSample(voice->sample, sample);
        sound->sampleplayer->setFinishCallback(voice->sample, onFinished, voice);
        if (startSeconds > 0) sound->sampleplayer->setOffset(voice->sample, static_cast<float>(startSeconds));
        applyConfig();
        sound->sampleplayer->play(voice->sample, 1, std::clamp(config.pitch, 0.125f, 8.0f));
        return true;
    }

    // MP3
    voice->file = sound->fileplayer->newPlayer();
    if (!voice->file) {
        error = "Out of audio players.";
        return false;
    }
    if (memory) {
        voice->mp3Data = memory;
        voice->mp3Size = memorySize;
        sound->fileplayer->setMP3StreamSource(voice->file, readMp3, voice, 0.5f);
    } else {
        const std::string converted = PlaydateAudio::cachePath(filePath);
        const bool usable = PlaydateAudio::cacheValid(converted) && sound->fileplayer->loadIntoPlayer(voice->file, converted.c_str());
        if (!usable && !sound->fileplayer->loadIntoPlayer(voice->file, filePath.c_str())) {
            error = "Failed to load MP3 file: " + filePath;
            return false;
        }
    }
    sound->fileplayer->setFinishCallback(voice->file, onFinished, voice);
    if (startSeconds > 0) sound->fileplayer->setOffset(voice->file, static_cast<float>(startSeconds));
    applyConfig();
    sound->fileplayer->play(voice->file, 1);
    return true;
}

void SoundStream::commonInit() {
    paused = false;
    auto e = Mixer::configs.find(this->name);
    if (e != Mixer::configs.end()) this->config = e->second;
}

nonstd::expected<void, std::string> SoundStream::init(std::string path, bool cached, bool on_disk) {
    const bool isSystemAsset = path.rfind("gfx/", 0) == 0;
    std::string prefix;
    if (isSystemAsset) {
        prefix = OS::getRomFSLocation();
    } else {
        if (!cached && !Unzip::UnpackedInSD && !on_disk) prefix = OS::getRomFSLocation();
        else if (Unzip::UnpackedInSD && !on_disk) prefix = Unzip::filePath;

        if (!on_disk && !Unzip::UnpackedInSD && (!Unzip::filePath.empty() || Scratch::projectType == ProjectType::UNZIPPED))
            prefix += "project/";
    }
    const std::string fullAudioPath = prefix + path;

    this->name = path;
    commonInit();

    FILE *f = std::fopen(fullAudioPath.c_str(), "rb");
    if (!f) return nonstd::make_unexpected("Could not open audio file: " + fullAudioPath);
    unsigned char header[4] = {0};
    const size_t got = std::fread(header, 1, 4, f);
    std::fclose(f);

    const Format format = detectFormat(header, got);
    if (format == Format::Ogg) return nonstd::make_unexpected("Ogg Vorbis isn't supported on Playdate: " + fullAudioPath);
    if (format == Format::Unknown) return nonstd::make_unexpected("Unknown audio format: " + fullAudioPath);

    if (!start(format, fullAudioPath, nullptr, 0, pendingStartSeconds)) return nonstd::make_unexpected(error.value_or("Failed to start sound."));
    Mixer::registerStream(path, this);
    return {};
}

nonstd::expected<void, std::string> SoundStream::init(ZipArchive *zip, std::string path) {
    size_t size = 0;
    unsigned char *data = nullptr;
    if (zip != nullptr) data = static_cast<unsigned char *>(zip->extractToHeap(path, &size));
    else data = static_cast<unsigned char *>(Unzip::getFileInSB3(path, &size));
    if (!data) return nonstd::make_unexpected("Audio not found in zip");

    this->name = path;
    commonInit();

    const Format format = detectFormat(data, size);
    if (format != Format::WAV && format != Format::MP3) {
        std::free(data);
        return nonstd::make_unexpected(format == Format::Ogg ? "Ogg Vorbis isn't supported on Playdate: " + path : "Unknown audio format: " + path);
    }

    if (!start(format, "", data, size, 0.0)) {
        std::free(data);
        return nonstd::make_unexpected(error.value_or("Failed to start sound."));
    }
    if (format == Format::WAV) std::free(data);
    Mixer::registerStream(path, this);
    return {};
}

SoundStream::SoundStream(std::string path, bool cached, bool on_disk, double startSeconds) {
    this->pendingStartSeconds = startSeconds;
    auto potentialError = init(path, cached, on_disk);
    if (!potentialError.has_value()) error = potentialError.error();
}

SoundStream::SoundStream(ZipArchive *zip, std::string path) {
    auto potentialError = init(zip, path);
    if (!potentialError.has_value()) error = potentialError.error();
}

SoundStream::SoundStream(std::string name, int (*callback)(SoundStream *strm, float *iwave, int length), int channels, int rate) {
    this->name = name;
    this->channels = channels;
    this->rate = rate;
    this->type = SoundStreamStream;
    this->callback = callback;
    error = "Generated audio streams aren't supported on Playdate.";
}

SoundStream::~SoundStream() {
    if (!voice) return;
    if (voice->file) {
        se_pd->sound->fileplayer->stop(voice->file);
        se_pd->sound->fileplayer->freePlayer(voice->file);
    }
    if (voice->sample) {
        se_pd->sound->sampleplayer->stop(voice->sample);
        se_pd->sound->sampleplayer->freePlayer(voice->sample);
    }
    if (!voice->sampleKey.empty()) returnSample(voice->sampleKey);
    if (voice->mp3Data) std::free(voice->mp3Data);
    delete voice;
    voice = nullptr;
}

std::unordered_map<std::string, SoundStream *> Mixer::streams;
std::unordered_map<std::string, SoundConfig> Mixer::configs;
SE_Mutex Mixer::mutex;
void *Mixer::sf2_buffer = nullptr;
int Mixer::sf2_seq = 0;
std::unordered_map<int, float> Mixer::notes;
bool Mixer::musicInitialized = false;
std::atomic<bool> Mixer::musicPaused{false};

bool Mixer::hasLoadFailed(const std::string &name) { return failedSoundLoads.count(name) != 0; }
void Mixer::rememberLoadFailure(const std::string &name) { failedSoundLoads.insert(name); }

size_t Mixer::memoryBytes() {
    size_t bytes = sampleCacheBytes;
    for (const auto &[name, stream] : streams)
        if (stream && stream->voice) bytes += stream->voice->mp3Size;
    return bytes;
}

void Mixer::initMusic() {}
void Mixer::requestSound(short *output, int frames) {
    if (output && frames > 0) std::memset(output, 0, static_cast<size_t>(frames) * 2 * sizeof(short));
}

void Mixer::registerStream(const std::string &name, SoundStream *stream) {
    if (!stream) return;
    const auto existing = streams.find(name);
    if (existing != streams.end() && existing->second != stream) {
        SoundStream *replaced = existing->second;
        streams.erase(existing);
        delete replaced;
    }
    streams[name] = stream;
}

void Mixer::drainRetiredStreams() {
    for (auto it = streams.begin(); it != streams.end();) {
        SoundStream *stream = it->second;
        stream->refresh();
        if (stream->paused && stream->auto_clean) {
            it = streams.erase(it);
            delete stream;
        } else {
            ++it;
        }
    }
}

void Mixer::cleanupAudio() {
    failedSoundLoads.clear();
    std::vector<SoundStream *> pending;
    for (auto &entry : streams)
        pending.push_back(entry.second);
    streams.clear();
    notes.clear();
    for (SoundStream *stream : pending)
        delete stream;
    SoundStream::clearFileCache();
}

void Mixer::stopSound(std::string name) {
    drainRetiredStreams();
    const auto e = streams.find(name);
    if (e == streams.end()) return;
    e->second->halt();
    e->second->paused = true;
}

void Mixer::setAllStreamsPaused(bool paused) {
    musicPaused.store(paused, std::memory_order_relaxed);
    for (auto &entry : streams) {
        if (!entry.second) continue;
        entry.second->userPaused = paused;
        entry.second->applyPause();
    }
}

bool Mixer::isSoundPlaying(std::string name) {
    const auto e = streams.find(name);
    if (e == streams.end()) return false;
    e->second->refresh();
    return !e->second->paused;
}

void Mixer::setPlaybackSpeed(float speed) {
    playbackSpeed = speed;
    for (auto &entry : streams)
        if (entry.second) entry.second->applyConfig();
}

void Mixer::setPitch(const SharedVector<Sound> &sounds, float value) {
    for (const Sound &sound : sounds)
        setPitch(sound.fullName, value);
}

void Mixer::setPan(const SharedVector<Sound> &sounds, float value) {
    for (const Sound &sound : sounds)
        setPan(sound.fullName, value);
}

void Mixer::setSoundVolume(const SharedVector<Sound> &sounds, float value) {
    for (const Sound &sound : sounds)
        setSoundVolume(sound.fullName, value);
}

void Mixer::setPitch(std::string name, float pitch) {
    pitch = std::pow(2.0f, pitch / 120.0f);
    SoundConfig config;
    const auto saved = configs.find(name);
    if (saved != configs.end()) config = saved->second;
    config.pitch = pitch;
    configs[name] = config;

    const auto e = streams.find(name);
    if (e == streams.end()) return;
    e->second->config.pitch = pitch;
    e->second->applyConfig();
}

void Mixer::setPan(std::string name, float pan) {
    SoundConfig config;
    const auto saved = configs.find(name);
    if (saved != configs.end()) config = saved->second;
    config.pan = pan;
    configs[name] = config;

    const auto e = streams.find(name);
    if (e == streams.end()) return;
    e->second->config.pan = pan;
    e->second->applyConfig();
}

void Mixer::setSoundVolume(std::string name, float volume) {
    SoundConfig config;
    const auto saved = configs.find(name);
    if (saved != configs.end()) config = saved->second;
    config.volume = volume;
    configs[name] = config;

    const auto e = streams.find(name);
    if (e == streams.end()) return;
    e->second->config.volume = volume;
    e->second->applyConfig();
}

float Mixer::getSoundVolume(std::string name) {
    const auto e = streams.find(name);
    return e == streams.end() ? 0.0f : e->second->config.volume;
}

double Mixer::getSoundPosition(std::string name) {
    const auto e = streams.find(name);
    return e == streams.end() ? 0.0 : e->second->positionSeconds();
}

void Mixer::setAutoClean(std::string name, bool toggle) {
    const auto e = streams.find(name);
    if (e != streams.end()) e->second->auto_clean = toggle;
}

float Mixer::beatsToSec(float v) {
    return v / (Scratch::tempo / 60.0);
}

int Mixer::note(int, int, float, float) { return -1; }
int Mixer::drum(int, float, float) { return -1; }
bool Mixer::isInstrumentPlaying(int) { return false; }

#endif
