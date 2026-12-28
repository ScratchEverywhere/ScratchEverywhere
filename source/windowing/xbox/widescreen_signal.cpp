// Kept apart from the rest of the backend: the kernel header's types and macros clash with compat.hpp's.
#include "widescreen_signal.hpp"

#include <cstdint>
#include <xodk/console/kernel.h>
#include <xodk/graphics/video.hpp>

namespace {
constexpr uint32_t AV_MODE_HD_OR_VGA = 0x80000000;
constexpr uint32_t AV_MODE_WIDESCREEN = 0x10000000;
constexpr ULONG FORMAT_A8R8G8B8 = 0x12;
constexpr ULONG ENCODER_FLICKER_FILTER = 11;
constexpr ULONG ENCODER_SOFTEN_FILTER = 14;
constexpr uintptr_t PHYSICAL_ADDRESS_MASK = 0x7FFFFFFF;
} // namespace

void signalWidescreenToTV() {
    namespace video = xodk::graphics::video;
    const uint32_t avMode = video::GetAvMode();
    const video::VideoMode mode = video::GetMode();
    const uint8_t *framebuffer = video::GetFramebuffer();
    if (avMode == 0 || (avMode & AV_MODE_HD_OR_VGA) != 0 || mode.bitsPerPixel != 32 || framebuffer == nullptr) return;

    // XODK's SetMode has no widescreen modes, so the same mode is set again with the kernel's widescreen bit.
    void *registers = reinterpret_cast<void *>(0xFD000000);
    video::SetOutputEnabled(false);
    ULONG step = 0;
    do {
        step = AvSetDisplayMode(registers, step, avMode | AV_MODE_WIDESCREEN, FORMAT_A8R8G8B8, mode.width * 4,
                                reinterpret_cast<uintptr_t>(framebuffer) & PHYSICAL_ADDRESS_MASK);
    } while (step != 0);
    // The filters SetMode chose for interlaced output; a mode change may reset them.
    AvSendTVEncoderOption(registers, ENCODER_FLICKER_FILTER, 5, nullptr);
    AvSendTVEncoderOption(registers, ENCODER_SOFTEN_FILTER, 0, nullptr);
    video::SetOutputEnabled(true);
}
