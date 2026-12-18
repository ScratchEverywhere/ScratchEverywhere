#pragma once

#include "runtime/costume_texture_backend.hpp"

namespace se {

/**
 * Original Xbox (NV2A / NXDK) hardware backend implementing `se::TextureBackend`.
 *
 * Preserves contiguous physical memory safety, deferred GPU retirement inside
 * `Renderer_Xbox::destroyTexture()`, DXT/swizzled formats, pen/collision safety pins,
 * and 64 MiB free-memory headroom queries without forced mid-frame GPU waits.
 */
class Nv2aTextureBackend final : public CostumeMapTextureBackend {
  public:
    const char *backendName() const override { return "nv2a"; }
    PlatformMemoryStatus queryPlatformMemory() const override;
    void onProjectUnload() override;
};

} // namespace se
