#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace se {

/**
 * Snapshot of platform physical/contiguous memory availability returned by a
 * TextureBackend without introducing implicit GPU stalls or header dependencies.
 */
struct PlatformMemoryStatus {
    bool valid = false;
    size_t totalPhysicalBytes = 0;
    size_t availableBytes = 0;
    size_t recommendedHeadroomBytes = 0;
};

/**
 * Result of a single hardware-backed residency operation (GPU release/restore
 * or CPU backing reclamation). Backends set `refusedUnsafe = true` cleanly when
 * releasing an asset would violate active binding, in-flight GPU, pen, or fence
 * invariants.
 */
struct TextureBackendOpsResult {
    bool ok = false;
    bool refusedUnsafe = false;
    size_t bytesAffected = 0;
    uint64_t prepUs = 0;
    uint64_t gpuUs = 0;
    uint64_t decodeUs = 0;
};

/**
 * Narrow hardware-abstraction contract consumed by `TextureManager` during
 * headroom checks, budget enforcement, preload steps, and project teardown.
 *
 * Ownership & Lifetime Contract:
 *  - `TextureManager` holds a non-owning pointer registered by the active renderer.
 *  - The owner MUST call `clearBackend(this)` (typically via `ScopedTextureBackend`)
 *    BEFORE destroying GPU pools, deferred-retirement lists, or renderer state.
 *  - Implementations MUST NOT perform per-draw virtual dispatch on the hot render path;
 *    draw frames only update lightweight pin masks.
 *  - Implementations MAY refuse any unsafe release by returning `canReleaseGpuSafely() == false`
 *    or `TextureBackendOpsResult{ok=false, refusedUnsafe=true}` without synchronizing the GPU.
 *  - On `onProjectUnload()`, backends MUST drop per-project transient caches while leaving
 *    already-retired GPU allocations safely attached to renderer fence cleanup.
 */
class TextureBackend {
  public:
    virtual ~TextureBackend() = default;

    virtual const char *backendName() const = 0;

    virtual PlatformMemoryStatus queryPlatformMemory() const = 0;

    virtual size_t queryResidentBytes(const std::string &assetId) const = 0;

    virtual bool canReleaseGpuSafely(const std::string &assetId) const = 0;

    virtual TextureBackendOpsResult releaseGpuResource(const std::string &assetId) = 0;

    virtual TextureBackendOpsResult reclaimCpuResource(const std::string &assetId, bool allowCompression) = 0;

    virtual TextureBackendOpsResult restoreGpuResource(const std::string &assetId) = 0;

    virtual void onProjectUnload() {}
};

/**
 * RAII helper binding a `TextureBackend` to a `TextureManager` safely across the
 * backend owner's lifetime so stale callbacks/pointers cannot outlive destruction.
 */
class ScopedTextureBackend {
  public:
    ScopedTextureBackend() = default;
    ~ScopedTextureBackend();

    ScopedTextureBackend(const ScopedTextureBackend &) = delete;
    ScopedTextureBackend &operator=(const ScopedTextureBackend &) = delete;

    void attach(TextureBackend *backend);
    void detach();

  private:
    TextureBackend *backend_ = nullptr;
};

} // namespace se
