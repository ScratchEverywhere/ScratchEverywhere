#pragma once
#include <audio.hpp>
#include <se_export.hpp>

class SE_EXPORT SoundDevice_CoreAudio : public SoundDevice {
  public:
    SoundDevice_CoreAudio();
    ~SoundDevice_CoreAudio() override;

    int getLoudness() override;
};
