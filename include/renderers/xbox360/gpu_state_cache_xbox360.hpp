#ifndef GPU_STATE_CACHE_XBOX360_HPP
#define GPU_STATE_CACHE_XBOX360_HPP

#include "gpu_stats_xbox360.hpp"
#include <cstdint>
#include <cstring>
#include <xsdk/gpu.h>
#include <xsdk/shader.h>
#include <xsdk/texture.h>

/**
 * Conservative Xenos pipeline state cache tracking application requests vs
 * actual XSDK emissions.
 *
 * Ownership & invalidation contract:
 *  - Owned per renderer session via xbox360GpuStateCache() and cleared at
 *    Renderer_Xbox360 construction/destruction.
 *  - XSDK only caches shader pointers internally; blend, depth/stencil, raster,
 *    scissor, pixel constants, and texture fetch constants emit PM4 packets
 *    unconditionally, so deduplicating them here removes redundant ring traffic.
 *  - Explicit invalidation MUST be called when:
 *      * Frame swap / setup resets GPU state (invalidateAll)
 *      * Render target switches or resolves reset fixed/scissor state (invalidateTargetState)
 *      * xsdk_text_draw mutates shaders, fixed state, tex0, and c0 (invalidateAfterTextDraw)
 *      * Textures are freed, uploaded, or resolved into (invalidateTexture)
 */
class XenosStateCache {
  public:
    static constexpr uint32_t kTrackedPixelRegs = 32;

    void reset() { invalidateAll(); }

    void invalidateAll() {
        shadersValid_ = false;
        vs_ = nullptr;
        ps_ = nullptr;
        blendValid_ = false;
        depthValid_ = false;
        rasterValid_ = false;
        scissorValid_ = false;
        tex0Valid_ = false;
        tex0Ptr_ = nullptr;
        for (uint32_t i = 0; i < kTrackedPixelRegs; ++i)
            pixelRegValid_[i] = false;
    }

    void invalidateShaders() {
        shadersValid_ = false;
        vs_ = nullptr;
        ps_ = nullptr;
    }

    /**
     * XSDK put_target / resolves reset blend, depth/stencil, raster, and window
     * scissor, while preserving loaded shader pointers and pixel constants.
     */
    void invalidateTargetState() {
        blendValid_ = false;
        depthValid_ = false;
        rasterValid_ = false;
        scissorValid_ = false;
    }

    /**
     * xsdk_text_draw clobbers shaders, fixed state, texture slot 0, and c0
     * push constants, leaving shader literal registers c3..c27 untouched.
     */
    void invalidateAfterTextDraw() {
        invalidateShaders();
        invalidateTargetState();
        tex0Valid_ = false;
        tex0Ptr_ = nullptr;
        pixelRegValid_[0] = false;
    }

    void invalidateTexture(const XsdkTexture *tex) {
        if (!tex || tex == tex0Ptr_) {
            tex0Valid_ = false;
            tex0Ptr_ = nullptr;
        }
    }

    void invalidateTargetAndTexture(const XsdkTexture *tex) {
        invalidateTargetState();
        invalidateTexture(tex);
    }

    void invalidatePixelConstants() {
        for (uint32_t i = 0; i < kTrackedPixelRegs; ++i)
            pixelRegValid_[i] = false;
    }

    bool bindShaders(const XsdkShader *vs, const XsdkShader *ps) {
        auto &stats = xbox360GpuStats();
        ++stats.shaderRequests;
        if (shadersValid_ && vs_ == vs && ps_ == ps) {
            ++stats.shaderSkipped;
            return false;
        }
        xsdk_gpu_set_shaders(vs, ps);
        vs_ = vs;
        ps_ = ps;
        shadersValid_ = true;
        ++stats.shaderSwitches;
        return true;
    }

    template <typename BuiltShader>
    uint32_t uploadLiterals(const BuiltShader *shader) {
        if (!shader || shader->literal_count == 0 || !shader->literals) return 0;
        auto &stats = xbox360GpuStats();
        ++stats.literalRequests;
        stats.literalRegistersRequested += shader->literal_count;
        uint32_t sent = 0;
        uint32_t skipped = 0;
        for (uint32_t i = 0; i < shader->literal_count; ++i) {
            const auto &lit = shader->literals[i];
            if (shader->type == XSDK_SHADER_PIXEL && lit.reg < kTrackedPixelRegs) {
                if (pixelRegValid_[lit.reg] && std::memcmp(pixelRegs_[lit.reg], lit.values, 16) == 0) {
                    ++skipped;
                    continue;
                }
                xsdk_gpu_set_pixel_constants(lit.reg, lit.values, 1);
                std::memcpy(pixelRegs_[lit.reg], lit.values, 16);
                pixelRegValid_[lit.reg] = true;
                ++sent;
            } else if (shader->type == XSDK_SHADER_VERTEX) {
                xsdk_gpu_set_vertex_constants(lit.reg, lit.values, 1);
                ++sent;
            } else {
                xsdk_gpu_set_pixel_constants(lit.reg, lit.values, 1);
                ++sent;
            }
        }
        if (sent > 0) {
            ++stats.literalUploads;
            stats.literalRegisters += sent;
        } else {
            ++stats.literalSkipped;
        }
        stats.literalRegistersSkipped += skipped;
        return sent;
    }

    bool uploadPixelPush(uint32_t firstReg, const float *values, uint32_t count) {
        if (!values || count == 0) return false;
        auto &stats = xbox360GpuStats();
        ++stats.constantRequests;
        stats.constantRegistersRequested += count;
        if (firstReg + count <= kTrackedPixelRegs) {
            bool allMatch = true;
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t reg = firstReg + i;
                if (!pixelRegValid_[reg] || std::memcmp(pixelRegs_[reg], values + i * 4, 16) != 0) {
                    allMatch = false;
                    break;
                }
            }
            if (allMatch) {
                ++stats.constantSkipped;
                stats.constantRegistersSkipped += count;
                return false;
            }
        }
        xsdk_gpu_set_pixel_constants(firstReg, values, count);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t reg = firstReg + i;
            if (reg < kTrackedPixelRegs) {
                std::memcpy(pixelRegs_[reg], values + i * 4, 16);
                pixelRegValid_[reg] = true;
            }
        }
        ++stats.constantUploads;
        stats.constantRegisters += count;
        return true;
    }

    bool bindBlend(const XsdkBlendState *state) {
        return bindFixedState(blendValid_, blend_, state, xsdk_gpu_set_blend);
    }

    bool bindDepthStencil(const XsdkDepthStencilState *state) {
        return bindFixedState(depthValid_, depth_, state, xsdk_gpu_set_depth_stencil);
    }

    bool bindRaster(const XsdkRasterState *state) {
        return bindFixedState(rasterValid_, raster_, state, xsdk_gpu_set_raster);
    }

    bool bindScissor(int x, int y, int width, int height) {
        auto &stats = xbox360GpuStats();
        ++stats.stateRequests;
        if (scissorValid_ && scissorX_ == x && scissorY_ == y && scissorW_ == width && scissorH_ == height) {
            ++stats.stateSkipped;
            return false;
        }
        xsdk_gpu_set_scissor(uint32_t(x), uint32_t(y), uint32_t(width), uint32_t(height));
        scissorX_ = x;
        scissorY_ = y;
        scissorW_ = width;
        scissorH_ = height;
        scissorValid_ = true;
        ++stats.stateChanges;
        return true;
    }

    bool bindTexture0(const XsdkTexture *tex, const XsdkSamplerState *sampler) {
        auto &stats = xbox360GpuStats();
        ++stats.textureRequests;
        // Compare only the descriptor words XSDK emits, never ABI struct padding.
        if (tex0Valid_ && tex && sampler && tex == tex0Ptr_ &&
            std::memcmp(tex0Val_.fetch, tex->fetch, sizeof(tex->fetch)) == 0 &&
            std::memcmp(sampler0Val_.fetch, sampler->fetch, sizeof(sampler->fetch)) == 0) {
            ++stats.textureSkipped;
            return false;
        }
        xsdk_gpu_set_texture(0, tex, sampler);
        if (tex && sampler) {
            tex0Ptr_ = tex;
            tex0Val_ = *tex;
            sampler0Val_ = *sampler;
            tex0Valid_ = true;
        } else {
            tex0Ptr_ = nullptr;
            tex0Valid_ = false;
        }
        ++stats.textureBindings;
        return true;
    }

  private:
    template <typename StateT, typename Setter>
    bool bindFixedState(bool &valid, StateT &cached, const StateT *incoming, Setter setter) {
        auto &stats = xbox360GpuStats();
        ++stats.stateRequests;
        if (valid && incoming && std::memcmp(&cached, incoming, sizeof(*incoming)) == 0) {
            ++stats.stateSkipped;
            return false;
        }
        setter(incoming);
        if (incoming) {
            cached = *incoming;
            valid = true;
        } else {
            valid = false;
        }
        ++stats.stateChanges;
        return true;
    }

    bool shadersValid_ = false;
    const XsdkShader *vs_ = nullptr;
    const XsdkShader *ps_ = nullptr;

    bool blendValid_ = false;
    XsdkBlendState blend_{};
    bool depthValid_ = false;
    XsdkDepthStencilState depth_{};
    bool rasterValid_ = false;
    XsdkRasterState raster_{};

    bool scissorValid_ = false;
    int scissorX_ = 0;
    int scissorY_ = 0;
    int scissorW_ = 0;
    int scissorH_ = 0;

    bool tex0Valid_ = false;
    const XsdkTexture *tex0Ptr_ = nullptr;
    XsdkTexture tex0Val_{};
    XsdkSamplerState sampler0Val_{};

    bool pixelRegValid_[kTrackedPixelRegs]{};
    float pixelRegs_[kTrackedPixelRegs][4]{};
};

inline XenosStateCache &xbox360GpuStateCache() {
    static XenosStateCache cache;
    return cache;
}

#endif
