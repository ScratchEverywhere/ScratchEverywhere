#include "image_d3d9.hpp"
#include "nonstd/expected.hpp"
#include "renderer_d3d9.hpp"
#include <algorithm>
#include <pixel_snap.hpp>
#include <stdexcept>
#include <string>

namespace {
void setSpriteConstants(float opacity, float brightness, float colorEffect, float fisheyeEffect, float whirlEffect,
                        float pixelateEffect, float mosaicEffect, float premult, float texW, float texH,
                        float cropLeft = 0.0f, float cropTop = 0.0f, float cropRight = 1.0f, float cropBottom = 1.0f) {
    FLOAT size[2] = {texW, texH};
    FLOAT crop[4] = {cropLeft, cropTop, cropRight, cropBottom};
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_opacity"), opacity);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_brightness"), brightness);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_color"), colorEffect);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_fisheye"), fisheyeEffect);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_whirl"), whirlEffect);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_pixelate"), pixelateEffect);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_mosaic"), mosaicEffect);
    ID3DXConstantTable_SetFloat(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_premult"), premult);
    ID3DXConstantTable_SetFloatArray(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_tex_size"), size, 2);
    ID3DXConstantTable_SetFloatArray(pPixelShaderConstantTable, pDev, ID3DXConstantTable_GetConstantByName(pPixelShaderConstantTable, nullptr, "u_crop"), crop, 4);
}

IDirect3DPixelShader9 *bindSpriteShader() {
    IDirect3DPixelShader9 *previous = nullptr;
    IDirect3DDevice9_GetPixelShader(pDev, &previous);
    IDirect3DDevice9_SetPixelShader(pDev, getSpritePixelShader());
    return previous;
}

void restoreShader(IDirect3DPixelShader9 *previous) {
    IDirect3DDevice9_SetPixelShader(pDev, previous);
    if (previous) IDirect3DPixelShader9_Release(previous);
}
} // namespace

void Image_D3D9::render(ImageRenderParams &params) {
    TEXVERTEX v[4];
    int i;
    float renderWidth = this->imgData.width / this->imgData.scale * params.scale * params.stretchX;
    float renderHeight = this->imgData.height / this->imgData.scale * params.scale * params.stretchY;
    float c = cos(params.rotation);
    float s = sin(params.rotation);
    const float opacity = params.opacity;
    const int brightness = params.brightness;
    const float colorEffect = params.colorEffect;
    const float fisheyeEffect = params.fisheyeEffect;
    const float whirlEffect = params.whirlEffect;
    const float pixelateEffect = params.pixelateEffect;
    const float mosaicEffect = params.mosaicEffect;

    if (this->pTex == nullptr) return;

    IDirect3DPixelShader9 *previousShader = nullptr;
    const bool needsShader = premultiplied || imgData.isCropped();
    const CropBounds crop = cropBounds();
    if (needsShader) previousShader = bindSpriteShader();
    setSpriteConstants(opacity, (float)brightness, colorEffect, fisheyeEffect, whirlEffect, pixelateEffect, mosaicEffect,
                       premultiplied ? 1.0f : 0.0f, (float)this->getWidth(), (float)this->getHeight(),
                       crop.left, crop.top, crop.right, crop.bottom);

    float px = params.x;
    float py = params.y;
    if (PixelSnap::unrotated(params.rotation)) {
        float left, top, snappedW, snappedH;
        PixelSnap::span(params.centered ? px - renderWidth / 2 : px, renderWidth, left, snappedW);
        PixelSnap::span(params.centered ? py - renderHeight / 2 : py, renderHeight, top, snappedH, true);
        renderWidth = snappedW;
        renderHeight = snappedH;
        px = params.centered ? left + snappedW / 2 : left;
        py = params.centered ? top + snappedH / 2 : top;
    }

    v[0].x = px;
    v[0].y = py;
    v[0].z = 0;
    v[0].rhw = 1;
    v[0].color = 0xffffffff;
    v[0].tu = 0;
    v[0].tv = 0;

    v[1].x = px + renderWidth;
    v[1].y = py;
    v[1].z = 0;
    v[1].rhw = 1;
    v[1].color = 0xffffffff;
    v[1].tu = 1;
    v[1].tv = 0;

    v[2].x = px + renderWidth;
    v[2].y = py + renderHeight;
    v[2].z = 0;
    v[2].rhw = 1;
    v[2].color = 0xffffffff;
    v[2].tu = 1;
    v[2].tv = 1;

    v[3].x = px;
    v[3].y = py + renderHeight;
    v[3].z = 0;
    v[3].rhw = 1;
    v[3].color = 0xffffffff;
    v[3].tu = 0;
    v[3].tv = 1;

    for (i = 0; i < 4; i++) {
        float sx = px - 0.5;
        float sy = py - 0.5;
        int x;
        int y;

        v[i].x -= 0.5;
        v[i].y -= 0.5;

        if (params.centered) {
            v[i].x -= renderWidth / 2;
            v[i].y -= renderHeight / 2;

            if (params.flip) {
                v[i].x = sx + (renderWidth - (v[i].x - sx)) - renderWidth;
            }
        }

        x = v[i].x - sx;
        y = v[i].y - sy;
        v[i].x = x * c - y * s + sx;
        v[i].y = x * s + y * c + sy;
    }

    IDirect3DDevice9_SetTexture(pDev, 0, this->pTex);
    IDirect3DDevice9_SetFVF(pDev, FVF_TEXVERTEX);
    if (smoothScaling) {
        IDirect3DDevice9_SetSamplerState(pDev, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        IDirect3DDevice9_SetSamplerState(pDev, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        if (mipmapped) IDirect3DDevice9_SetSamplerState(pDev, 0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    }
    IDirect3DDevice9_DrawPrimitiveUP(pDev, D3DPT_TRIANGLEFAN, 2, v, sizeof(TEXVERTEX));
    if (smoothScaling) {
        IDirect3DDevice9_SetSamplerState(pDev, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        IDirect3DDevice9_SetSamplerState(pDev, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        if (mipmapped) IDirect3DDevice9_SetSamplerState(pDev, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    }
    IDirect3DDevice9_SetTexture(pDev, 0, nullptr);
    if (needsShader) restoreShader(previousShader);

    this->freeTimer = this->maxFreeTimer;
}

void Image_D3D9::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    int i;
    double wP[] = {padding, width - padding * 2, padding};
    double hP[] = {padding, height - padding * 2, padding};
    int x, y;
    double ySrc = 0, xSrc;
    double yIncr = yPos, xIncr;
    TEXVERTEX v[4];

    if (this->pTex == nullptr) return;

    IDirect3DPixelShader9 *previousShader = nullptr;
    if (premultiplied) {
        previousShader = bindSpriteShader();
        setSpriteConstants(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, (float)this->getWidth(), (float)this->getHeight());
    }

    v[0].z = v[1].z = v[2].z = v[3].z = 0;
    v[0].rhw = v[1].rhw = v[2].rhw = v[3].rhw = 1;
    v[0].color = v[1].color = v[2].color = v[3].color = 0xffffffff;

    for (y = 0; y < 3; y++) {
        double h = padding;

        xIncr = xPos;
        xSrc = 0;

        if (y == 1) h = this->imgData.height - padding * 2;

        for (x = 0; x < 3; x++) {
            double w = padding;

            if (x == 1) w = this->imgData.width - padding * 2;

            v[0].x = xIncr;
            v[0].y = yIncr;
            v[0].tu = xSrc;
            v[0].tv = ySrc;

            v[1].x = xIncr + wP[x];
            v[1].y = yIncr;
            v[1].tu = xSrc + w;
            v[1].tv = ySrc;

            v[2].x = xIncr + wP[x];
            v[2].y = yIncr + hP[y];
            v[2].tu = xSrc + w;
            v[2].tv = ySrc + h;

            v[3].x = xIncr;
            v[3].y = yIncr + hP[y];
            v[3].tu = xSrc;
            v[3].tv = ySrc + h;

            for (i = 0; i < 4; i++) {
                v[i].x -= 0.5;
                v[i].y -= 0.5;

                if (centered) {
                    v[i].x -= width / 2;
                    v[i].y -= height / 2;
                }

                v[i].tu /= this->imgData.width;
                v[i].tv /= this->imgData.height;
            }

            IDirect3DDevice9_SetTexture(pDev, 0, this->pTex);
            IDirect3DDevice9_SetFVF(pDev, FVF_TEXVERTEX);
            IDirect3DDevice9_DrawPrimitiveUP(pDev, D3DPT_TRIANGLEFAN, 2, v, sizeof(TEXVERTEX));
            IDirect3DDevice9_SetTexture(pDev, 0, nullptr);

            xIncr += wP[x];
            xSrc += w;
        }

        yIncr += hP[y];
        ySrc += h;
    }

    if (premultiplied) restoreShader(previousShader);
    this->freeTimer = this->maxFreeTimer;
}

void *Image_D3D9::getNativeTexture() {
    return nullptr;
}

void Image_D3D9::setInitialTexture() {
    if (this->imgData.width <= 0 || this->imgData.height <= 0 || !this->imgData.pixels) {
        return;
    }

    D3DFORMAT d3dFormat = D3DFMT_A8R8G8B8;
    if (this->imgData.format == ImageFormat::RGBA4) {
        d3dFormat = D3DFMT_A4R4G4B4;
    } else if (this->imgData.format == ImageFormat::RGB565) {
        d3dFormat = D3DFMT_R5G6B5;
    }

    premultiplied = this->imgData.format == ImageFormat::RGBA8 && !isOpaque;
    mipmapped = false;
    HRESULT hr = E_FAIL;
    if (isSVGImage && this->imgData.format == ImageFormat::RGBA8) {
        hr = IDirect3DDevice9_CreateTexture(
            pDev, this->imgData.storedWidth(), this->imgData.storedHeight(), 0, D3DUSAGE_AUTOGENMIPMAP,
            d3dFormat, D3DPOOL_MANAGED, &this->pTex, nullptr);
        mipmapped = SUCCEEDED(hr) && this->pTex;
    }
    if (!mipmapped) {
        hr = IDirect3DDevice9_CreateTexture(
            pDev, this->imgData.storedWidth(), this->imgData.storedHeight(), 1, 0,
            d3dFormat, D3DPOOL_MANAGED, &this->pTex, nullptr);
    }
    if (FAILED(hr) || !this->pTex) {
        this->pTex = nullptr;
        error = "Failed to create D3D9 texture";
        return;
    }

    D3DLOCKED_RECT locked;
    if (FAILED(IDirect3DTexture9_LockRect(this->pTex, 0, &locked, nullptr, 0))) {
        IDirect3DTexture9_Release(this->pTex);
        this->pTex = nullptr;
        error = "Failed to lock D3D9 texture";
        return;
    }

    const uint8_t *srcBase = static_cast<const uint8_t *>(this->imgData.pixels);
    uint8_t *dstBase = static_cast<uint8_t *>(locked.pBits);
    const int storedWidth = this->imgData.storedWidth();
    const size_t defaultSrcPitch = static_cast<size_t>(storedWidth) *
                                   (this->imgData.format == ImageFormat::RGBA8 ? 4 : 2);
    const size_t srcPitch = this->imgData.pitch > 0 ? static_cast<size_t>(this->imgData.pitch) : defaultSrcPitch;

    for (int y = 0; y < this->imgData.storedHeight(); y++) {
        const uint8_t *srcRow = srcBase + static_cast<size_t>(y) * srcPitch;
        uint8_t *dstRow = dstBase + static_cast<size_t>(y) * static_cast<size_t>(locked.Pitch);

        if (this->imgData.format == ImageFormat::RGBA4) {
            const uint16_t *src16 = reinterpret_cast<const uint16_t *>(srcRow);
            uint16_t *dst16 = reinterpret_cast<uint16_t *>(dstRow);
            for (int x = 0; x < storedWidth; x++) {
                const uint16_t px = src16[x];
                dst16[x] = static_cast<uint16_t>(((px & 0x000F) << 12) | (px >> 4));
            }
        } else if (this->imgData.format == ImageFormat::RGB565) {
            std::memcpy(dstRow, srcRow, static_cast<size_t>(storedWidth) * sizeof(uint16_t));
        } else {
            for (int x = 0; x < storedWidth; x++) {
                if (premultiplied) {
                    const uint32_t a = srcRow[x * 4 + 3];
                    dstRow[x * 4 + 0] = static_cast<uint8_t>((srcRow[x * 4 + 2] * a + 127) / 255);
                    dstRow[x * 4 + 1] = static_cast<uint8_t>((srcRow[x * 4 + 1] * a + 127) / 255);
                    dstRow[x * 4 + 2] = static_cast<uint8_t>((srcRow[x * 4 + 0] * a + 127) / 255);
                    dstRow[x * 4 + 3] = static_cast<uint8_t>(a);
                } else {
                    dstRow[x * 4 + 0] = srcRow[x * 4 + 2];
                    dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                    dstRow[x * 4 + 2] = srcRow[x * 4 + 0];
                    dstRow[x * 4 + 3] = srcRow[x * 4 + 3];
                }
            }
        }
    }

    IDirect3DTexture9_UnlockRect(this->pTex, 0);
    discardColorData();
}

nonstd::expected<void, std::string> Image_D3D9::refreshTexture() {
    if (this->pTex != nullptr) {
        IDirect3DTexture9_Release(this->pTex);
        this->pTex = nullptr;
    }
    this->setInitialTexture();

    return {};
}

Image_D3D9::Image_D3D9(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {32767, 32767};
    cropAlignment = 64;

    this->pTex = nullptr;

    const auto initResult = this->initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    this->setInitialTexture();
}

Image_D3D9::Image_D3D9(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {32767, 32767};
    cropAlignment = 64;

    this->pTex = nullptr;

    const auto initResult = this->initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    this->setInitialTexture();
}

Image_D3D9::~Image_D3D9() {
    if (this->pTex == nullptr) return;
    IDirect3DDevice9_Release(this->pTex);
}
