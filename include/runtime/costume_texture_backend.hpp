#pragma once

#include "runtime.hpp"
#include "runtime/texture_manager.hpp"

namespace se {

/**
 * Shared base adapter for Scratch costume-map-backed `TextureBackend` implementations
 * (NV2A and Xenos). Subclasses only provide platform memory telemetry and teardown hooks.
 */
class CostumeMapTextureBackend : public TextureBackend {
  public:
    size_t queryResidentBytes(const std::string &assetId) const override {
        auto it = Scratch::costumeImages.find(assetId);
        if (it == Scratch::costumeImages.end() || !it->second) return 0;
        return it->second->getGpuResidentBytes();
    }

    bool canReleaseGpuSafely(const std::string &assetId) const override {
        const auto *entry = globalTextureManager().findAsset(assetId);
        if (!entry) return false;
        if ((entry->pinMask & (TEXTURE_PIN_ACTIVE_DISPLAY |
                               TEXTURE_PIN_IN_FLIGHT_GPU |
                               TEXTURE_PIN_PEN_OR_COLLISION |
                               TEXTURE_PIN_SYSTEM)) != 0u) {
            return false;
        }
        return queryResidentBytes(assetId) > 0;
    }

    TextureBackendOpsResult releaseGpuResource(const std::string &assetId) override {
        TextureBackendOpsResult res{};
        if (!canReleaseGpuSafely(assetId)) {
            res.refusedUnsafe = true;
            return res;
        }
        auto it = Scratch::costumeImages.find(assetId);
        if (it == Scratch::costumeImages.end() || !it->second) {
            res.refusedUnsafe = true;
            return res;
        }
        const size_t before = it->second->getGpuResidentBytes();
        res.ok = it->second->releaseGpuResource();
        res.refusedUnsafe = !res.ok;
        res.bytesAffected = res.ok ? before : 0;
        return res;
    }

    TextureBackendOpsResult reclaimCpuResource(const std::string &assetId, bool allowCompression) override {
        TextureBackendOpsResult res{};
        const auto *entry = globalTextureManager().findAsset(assetId);
        if (entry && (entry->pinMask & TEXTURE_PIN_PEN_OR_COLLISION) != 0u) {
            res.refusedUnsafe = true;
            return res;
        }
        auto it = Scratch::costumeImages.find(assetId);
        if (it == Scratch::costumeImages.end() || !it->second) return res;
        const size_t rawBytes = entry ? entry->cpuDecodedBytes : 0;
        if (allowCompression && it->second->compressAndReleaseCpuPixels()) {
            res.ok = true;
            res.bytesAffected = rawBytes;
            return res;
        }
        if (it->second->canReloadColorData() || it->second->getGpuResidentBytes() > 0) {
            it->second->releaseCpuPixelsPreserveAlpha();
            res.ok = !it->second->getPixels().pixels;
            res.bytesAffected = res.ok ? rawBytes : 0;
        }
        return res;
    }

    TextureBackendOpsResult restoreGpuResource(const std::string &assetId) override {
        TextureBackendOpsResult res{};
        auto it = Scratch::costumeImages.find(assetId);
        if (it == Scratch::costumeImages.end() || !it->second) return res;
        res.ok = it->second->restoreGpuResource();
        if (res.ok) {
            res.bytesAffected = it->second->getGpuResidentBytes();
        }
        return res;
    }
};

} // namespace se
