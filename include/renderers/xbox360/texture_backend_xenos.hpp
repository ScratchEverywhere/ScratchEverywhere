#pragma once

#include "runtime/costume_texture_backend.hpp"

namespace se {

/**
 * Xbox 360 (Xenos / XSDK) hardware backend implementing `se::TextureBackend`.
 *
 * Preserves existing XSDK resource ownership, synchronous fence-safe destruction,
 * Stage 3 state caching and invalidation boundaries, pen rendering, and shaders.
 * Does NOT introduce speculative deferred Xenos retirement.
 */
class XenosTextureBackend final : public CostumeMapTextureBackend {
  public:
    const char *backendName() const override { return "xenos"; }
    PlatformMemoryStatus queryPlatformMemory() const override;
    void onProjectUnload() override;
};

} // namespace se
