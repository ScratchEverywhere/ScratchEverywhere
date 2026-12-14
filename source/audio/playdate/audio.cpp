#include <audio_playdate.hpp>
#include <audiostack.hpp>

SoundDevice_Playdate::SoundDevice_Playdate() {}
SoundDevice_Playdate::~SoundDevice_Playdate() {
#ifdef ENABLE_AUDIO
    Mixer::cleanupAudio();
#endif
}
