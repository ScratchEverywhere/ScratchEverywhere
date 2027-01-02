#pragma once
#include <optional>
#include <se_export.hpp>
#include <types.hpp>

// note: this is in priority order, so keep that in mind.
// also make sure the order is the same between AudioBackends and AudioBackendNames
enum class SE_EXPORT AudioBackends : uint8_t {
    Libpulse,
    WinMM,
    CoreAudio,
    N3DS,
    NDS,
    WiiU,
    XboxAudio,
    Xbox360,
    SDL3,
    SDL2,
    VFlash,
    SDL1,
    Libretro,
    Headless,
    Disabled,
    Flatland,
    Playdate,
    _default,
};

constexpr std::array AudioBackendNames = {
    "Libpulse",
    "Windows Native (WinMM)",
    "CoreAudio",
    "3DS",
    "NDS",
    "Wii U",
    "Xbox",
    "Xbox 360",
    "SDL3",
    "SDL2",
    "V.Flash",
    "SDL1",
    "Libretro",
    "Headless",
    "Disabled",
    "Flatland",
    "Playdate"};

struct AudioBackendInfo {
    uint8_t id;
    std::string name;
};

class SE_EXPORT SoundDevice {
  public:
    SoundDevice() {}
    virtual ~SoundDevice() = default;

    /**
     * Set if an error occurs in the constructor.
     */
    std::optional<std::string> error;

    virtual int getLoudness() { return -1; }

    virtual size_t secondaryMemoryBytes() const { return 0; }
};

extern SoundDevice *globalSoundDevice;

class SE_EXPORT SoundPlayer {
  public:
    static AudioBackends currentSoundBackend;

    static const std::vector<std::string> getAvailableAudioBackends();

    // TODO: remove and use SoundDevice exclusively
    static bool init();
    static void deinit();

    static int getLoudness();
};
