#include "speech_manager_metal.hpp"

SpeechManagerMetal::SpeechManagerMetal() = default;

SpeechManagerMetal::~SpeechManagerMetal() {
    cleanup();
}
