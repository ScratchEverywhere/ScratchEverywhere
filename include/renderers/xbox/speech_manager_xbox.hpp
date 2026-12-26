#pragma once
#include "speech_manager.hpp"
#include <se_export.hpp>

class SE_EXPORT SpeechManagerXbox : public SpeechManager {
  public:
    SpeechManagerXbox();
    ~SpeechManagerXbox() override;
};
