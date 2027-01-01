#include "audio_coreaudio.hpp"
#include "audiostack.hpp"
#include <AudioToolbox/AudioToolbox.h>
#include <log.hpp>
#include <loudness.hpp>
#include <string>

#ifdef ENABLE_AUDIO

static constexpr int kBufferCount = 3;
static constexpr UInt32 kOutputFrames = 2048;

static AudioQueueRef outputQueue = nullptr;

static constexpr int MIC_RATE = 44100;
static constexpr UInt32 kMicFrames = 2048;
static LoudnessMeter micMeter(MIC_RATE);
static AudioQueueRef micQueue = nullptr;
static bool micTried = false;

static void outputCallback(void *, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    Mixer::requestSound(static_cast<short *>(buffer->mAudioData), static_cast<int>(kOutputFrames));
    buffer->mAudioDataByteSize = kOutputFrames * 2 * sizeof(short);
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr);
}

static void micCallback(void *, AudioQueueRef queue, AudioQueueBufferRef buffer, const AudioTimeStamp *, UInt32, const AudioStreamPacketDescription *) {
    micMeter.feed(static_cast<const int16_t *>(buffer->mAudioData), buffer->mAudioDataByteSize / sizeof(int16_t));
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr);
}

static AudioStreamBasicDescription pcm16Format(Float64 rate, UInt32 channels) {
    AudioStreamBasicDescription format = {};
    format.mSampleRate = rate;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
    format.mChannelsPerFrame = channels;
    format.mBitsPerChannel = 16;
    format.mBytesPerFrame = channels * sizeof(short);
    format.mFramesPerPacket = 1;
    format.mBytesPerPacket = format.mBytesPerFrame;
    return format;
}

#endif

SoundDevice_CoreAudio::SoundDevice_CoreAudio() {
#ifdef ENABLE_AUDIO
    const AudioStreamBasicDescription format = pcm16Format(Mixer::rate, 2);

    OSStatus status = AudioQueueNewOutput(&format, outputCallback, nullptr, nullptr, nullptr, 0, &outputQueue);
    if (status != noErr) {
        error = "Failed to create CoreAudio output queue: OSStatus " + std::to_string(status);
        outputQueue = nullptr;
        return;
    }

    for (int i = 0; i < kBufferCount; i++) {
        AudioQueueBufferRef buffer = nullptr;
        status = AudioQueueAllocateBuffer(outputQueue, kOutputFrames * format.mBytesPerFrame, &buffer);
        if (status != noErr) {
            error = "Failed to allocate CoreAudio buffer: OSStatus " + std::to_string(status);
            AudioQueueDispose(outputQueue, true);
            outputQueue = nullptr;
            return;
        }
        outputCallback(nullptr, outputQueue, buffer);
    }

    status = AudioQueueStart(outputQueue, nullptr);
    if (status != noErr) {
        error = "Failed to start CoreAudio output queue: OSStatus " + std::to_string(status);
        AudioQueueDispose(outputQueue, true);
        outputQueue = nullptr;
    }
    return;
#endif
    error = "Audio is not enabled.";
}

int SoundDevice_CoreAudio::getLoudness() {
#ifdef ENABLE_AUDIO
    if (!micTried) {
        micTried = true;

        const AudioStreamBasicDescription format = pcm16Format(MIC_RATE, 1);
        OSStatus status = AudioQueueNewInput(&format, micCallback, nullptr, nullptr, nullptr, 0, &micQueue);
        if (status == noErr) {
            for (int i = 0; i < kBufferCount; i++) {
                AudioQueueBufferRef buffer = nullptr;
                if (AudioQueueAllocateBuffer(micQueue, kMicFrames * format.mBytesPerFrame, &buffer) == noErr)
                    AudioQueueEnqueueBuffer(micQueue, buffer, 0, nullptr);
            }
            status = AudioQueueStart(micQueue, nullptr);
        }
        if (status != noErr) {
            Log::logWarning("Failed to init CoreAudio microphone: OSStatus " + std::to_string(status));
            if (micQueue) AudioQueueDispose(micQueue, true);
            micQueue = nullptr;
        }
    }
    if (micQueue) return micMeter.get();
#endif
    return -1;
}

SoundDevice_CoreAudio::~SoundDevice_CoreAudio() {
#ifdef ENABLE_AUDIO
    if (micQueue) {
        AudioQueueStop(micQueue, true);
        AudioQueueDispose(micQueue, true);
        micQueue = nullptr;
    }
    micTried = false;

    if (outputQueue) {
        AudioQueueStop(outputQueue, true);
        AudioQueueDispose(outputQueue, true);
        outputQueue = nullptr;
    }

    Mixer::cleanupAudio();
#endif
}
