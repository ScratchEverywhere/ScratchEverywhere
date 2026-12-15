#pragma once
#include "nonstd/expected.hpp"
#include <audio.hpp>
#include <se_export.hpp>

class SE_EXPORT SoundDevice_Playdate : public SoundDevice {
  public:
    SoundDevice_Playdate();
    ~SoundDevice_Playdate() override;
};
