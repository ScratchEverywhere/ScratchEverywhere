#include "image_gl_core.hpp"
#include "nonstd/expected.hpp"
#include "renderer_gl_core.hpp"
#include <cmath>
#include <math.hpp>
#include <os.hpp>
#include <pixel_snap.hpp>
#include <renderer.hpp>
#include <string>
#include <unzip.hpp>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

extern GLuint spriteProgram;
extern GLuint quadVAO;

static void buildModelMatrix(float out[16],
                             float tx, float ty,
                             float sx, float sy,
                             float rotRad,
                             float pivotX, float pivotY) {
    float c = std::cos(rotRad);
    float s = std::sin(rotRad);

    out[0] = c * sx;
    out[1] = s * sx;
    out[2] = 0.0f;
    out[3] = 0.0f;

    out[4] = -s * sy;
    out[5] = c * sy;
    out[6] = 0.0f;
    out[7] = 0.0f;

    out[8] = 0.0f;
    out[9] = 0.0f;
    out[10] = 1.0f;
    out[11] = 0.0f;

    out[12] = tx - (c * sx * pivotX - s * sy * pivotY);
    out[13] = ty - (s * sx * pivotX + c * sy * pivotY);
    out[14] = 0.0f;
    out[15] = 1.0f;
}

static void buildOrthoLocal(float out[16], float l, float r, float b, float t) {
    for (int i = 0; i < 16; ++i)
        out[i] = 0.0f;
    out[0] = 2.0f / (r - l);
    out[5] = 2.0f / (t - b);
    out[10] = -1.0f;
    out[12] = -(r + l) / (r - l);
    out[13] = -(t + b) / (t - b);
    out[15] = 1.0f;
}

static void drawScratchQuad(const float (&verts)[16]) {
    static GLuint vao = 0, vbo = 0, ebo = 0;
    if (!vao) {
        static const GLuint idx[] = {0, 1, 2, 2, 3, 0};
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glGenBuffers(1, &ebo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 16, nullptr, GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
    } else {
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * 16, verts);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void Image_GLCore::render(ImageRenderParams &params) {
    float x = params.x;
    float y = params.y;
    const bool centered = params.centered;
    const bool flip = params.flip;
    const float opacity = params.opacity;
    const int brightness = params.brightness;
    const float rotation = params.rotation;

    const float colorEffect = params.colorEffect;
    const float fisheyeEffect = params.fisheyeEffect;
    const float whirlEffect = params.whirlEffect;
    const float pixelateEffect = params.pixelateEffect;
    const float mosaicEffect = params.mosaicEffect;

    const float scaleX = (flip ? -std::abs(params.scale) : std::abs(params.scale)) * params.stretchX;
    const float scaleY = params.scale * params.stretchY;

    float renderWidth, renderHeight;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;

    if (params.subrect) {
        renderWidth = params.subrect->w;
        renderHeight = params.subrect->h;
        float tw = (float)imgData.width;
        float th = (float)imgData.height;
        u0 = params.subrect->x / tw;
        v0 = params.subrect->y / th;
        u1 = (params.subrect->x + params.subrect->w) / tw;
        v1 = (params.subrect->y + params.subrect->h) / th;
    } else {
        renderWidth = getExactWidth();
        renderHeight = getExactHeight();
    }

    float pivotX = centered ? 0.5f : 0.0f;
    float pivotY = centered ? 0.5f : 0.0f;

    float drawW = renderWidth * scaleX;
    float drawH = renderHeight * scaleY;

    if (PixelSnap::unrotated(rotation) && renderWidth > 0 && renderHeight > 0) {
        const float absW = std::abs(drawW);
        const float absH = std::abs(drawH);
        const float leftEdge = centered ? x - absW / 2.0f : (drawW < 0 ? x - absW : x);
        const float topEdge = centered ? y - absH / 2.0f : (drawH < 0 ? y - absH : y);
        float left, top, snappedW, snappedH;
        PixelSnap::span(leftEdge, absW, left, snappedW);
        PixelSnap::span(topEdge, absH, top, snappedH, true);
        x = centered ? left + snappedW / 2.0f : (drawW < 0 ? left + snappedW : left);
        y = centered ? top + snappedH / 2.0f : (drawH < 0 ? top + snappedH : top);
        drawW = drawW < 0 ? -snappedW : snappedW;
        drawH = drawH < 0 ? -snappedH : snappedH;
    }

    float model[16];
    buildModelMatrix(model,
                     x, y,
                     drawW,
                     drawH,
                     rotation,
                     pivotX, pivotY);

    float proj[16];
    {
        GLint vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        buildOrthoLocal(proj, 0.0f, (float)vp[2], (float)vp[3], 0.0f);
    }

    glUseProgram(spriteProgram);
    const SpriteUniforms &su = getSpriteUniforms();

    glUniformMatrix4fv(su.projection, 1, GL_FALSE, proj);
    glUniformMatrix4fv(su.model, 1, GL_FALSE, model);

    glUniform1f(su.opacity, opacity);
    glUniform1f(su.brightness, (float)brightness);
    glUniform1f(su.color, colorEffect);
    glUniform1f(su.fisheye, fisheyeEffect);
    glUniform1f(su.whirl, whirlEffect);
    glUniform1f(su.pixelate, pixelateEffect);
    glUniform1f(su.mosaic, mosaicEffect);
    glUniform2f(su.texSize, getWidth(), getHeight());
    glUniform1f(su.premult, premultiplied ? 1.0f : 0.0f);
    const CropBounds crop = cropBounds();
    glUniform4f(su.crop, crop.left, crop.top, crop.right, crop.bottom);

    if (params.subrect) {
        float verts[] = {
            0.0f,
            0.0f,
            u0,
            v0,
            1.0f,
            0.0f,
            u1,
            v0,
            1.0f,
            1.0f,
            u1,
            v1,
            0.0f,
            1.0f,
            u0,
            v1,
        };
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textureID);
        if (params.blend) {
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glDisable(GL_BLEND);
        }

        drawScratchQuad(verts);
    } else {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textureID);
        if (params.blend) {
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glDisable(GL_BLEND);
        }

        glBindVertexArray(quadVAO);
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
        glBindVertexArray(0);
    }

    freeTimer = maxFreeTimer;
}

void Image_GLCore::renderNineslice(double xPos, double yPos,
                                   double width, double height,
                                   double padding, bool centered) {
    float destX = (float)xPos;
    float destY = (float)yPos;
    if (centered) {
        destX -= (float)width / 2.0f;
        destY -= (float)height / 2.0f;
    }

    float imgW = (float)getWidth();
    float imgH = (float)getHeight();
    float p = (float)padding;
    float w = (float)width;
    float h = (float)height;

    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    float proj[16];
    buildOrthoLocal(proj, 0.0f, (float)vp[2], (float)vp[3], 0.0f);

    float model[16] = {};
    model[0] = model[5] = model[10] = model[15] = 1.0f;

    glUseProgram(spriteProgram);
    const SpriteUniforms &su = getSpriteUniforms();
    glUniformMatrix4fv(su.projection, 1, GL_FALSE, proj);
    glUniformMatrix4fv(su.model, 1, GL_FALSE, model);
    glUniform1f(su.opacity, 1.0f);
    glUniform1f(su.brightness, 0.0f);
    glUniform1f(su.color, 0.0f);
    glUniform1f(su.fisheye, 0.0f);
    glUniform1f(su.whirl, 0.0f);
    glUniform1f(su.pixelate, 0.0f);
    glUniform1f(su.mosaic, 0.0f);
    glUniform2f(su.texSize, imgW, imgH);
    glUniform1f(su.premult, premultiplied ? 1.0f : 0.0f);
    glUniform4f(su.crop, 0.0f, 0.0f, 1.0f, 1.0f);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textureID);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    auto drawSlice = [&](float sx, float sy, float sw, float sh,
                         float dx, float dy, float dw, float dh) {
        float u0 = sx / imgW, v0 = sy / imgH;
        float u1 = (sx + sw) / imgW, v1 = (sy + sh) / imgH;

        float verts[] = {
            dx,
            dy,
            u0,
            v0,
            dx + dw,
            dy,
            u1,
            v0,
            dx + dw,
            dy + dh,
            u1,
            v1,
            dx,
            dy + dh,
            u0,
            v1,
        };
        drawScratchQuad(verts);
    };

    drawSlice(0, 0, p, p, destX, destY, p, p);
    drawSlice(p, 0, imgW - p * 2, p, destX + p, destY, w - p * 2, p);
    drawSlice(imgW - p, 0, p, p, destX + w - p, destY, p, p);

    drawSlice(0, p, p, imgH - p * 2, destX, destY + p, p, h - p * 2);
    drawSlice(p, p, imgW - p * 2, imgH - p * 2, destX + p, destY + p, w - p * 2, h - p * 2);
    drawSlice(imgW - p, p, p, imgH - p * 2, destX + w - p, destY + p, p, h - p * 2);

    drawSlice(0, imgH - p, p, p, destX, destY + h - p, p, p);
    drawSlice(p, imgH - p, imgW - p * 2, p, destX + p, destY + h - p, w - p * 2, p);
    drawSlice(imgW - p, imgH - p, p, p, destX + w - p, destY + h - p, p, p);

    freeTimer = maxFreeTimer;
}

void *Image_GLCore::getNativeTexture() {
    return reinterpret_cast<void *>(static_cast<uintptr_t>(textureID));
}

void Image_GLCore::setInitialTexture() {
    GLenum internalFormat = GL_RGBA8;
    GLenum format = GL_RGBA;
    GLenum type = GL_UNSIGNED_BYTE;

    if (imgData.format == ImageFormat::RGBA4) {
        internalFormat = GL_RGBA4;
        format = GL_RGBA;
        type = GL_UNSIGNED_SHORT_4_4_4_4;
    } else if (imgData.format == ImageFormat::RGB565) {
        internalFormat = GL_RGB565;
        format = GL_RGB;
        type = GL_UNSIGNED_SHORT_5_6_5;
    }

    glGenTextures(1, &textureID);
    glBindTexture(GL_TEXTURE_2D, textureID);

    // smoothScaling is on for vector costumes by default; those are also mipmapped, for when they're drawn smaller
    // than they were rasterized (SVGs are only ever re-rasterized larger)
    const bool mipmapped = isSVGImage;
    const GLint magFilter = smoothScaling ? GL_LINEAR : GL_NEAREST;
    const GLint minFilter = mipmapped ? GL_LINEAR_MIPMAP_LINEAR : magFilter;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glPixelStorei(GL_UNPACK_ALIGNMENT, (type == GL_UNSIGNED_BYTE) ? 4 : 2);
    const void *uploadPixels = imgData.pixels;
    std::vector<uint8_t> premultPixels;
    premultiplied = false;
    if (imgData.format == ImageFormat::RGBA8 && imgData.pixels && !isOpaque) {
        const size_t count = static_cast<size_t>(imgData.storedWidth()) * imgData.storedHeight();
        premultPixels.resize(count * 4);
        const uint8_t *src = static_cast<const uint8_t *>(imgData.pixels);
        for (size_t p = 0; p < count; ++p) {
            const uint32_t a = src[p * 4 + 3];
            premultPixels[p * 4 + 0] = static_cast<uint8_t>((src[p * 4 + 0] * a + 127) / 255);
            premultPixels[p * 4 + 1] = static_cast<uint8_t>((src[p * 4 + 1] * a + 127) / 255);
            premultPixels[p * 4 + 2] = static_cast<uint8_t>((src[p * 4 + 2] * a + 127) / 255);
            premultPixels[p * 4 + 3] = static_cast<uint8_t>(a);
        }
        uploadPixels = premultPixels.data();
        premultiplied = true;
    }
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat,
                 imgData.storedWidth(), imgData.storedHeight(),
                 0, format, type, uploadPixels);
    if (type != GL_UNSIGNED_BYTE) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    if (mipmapped) glGenerateMipmap(GL_TEXTURE_2D);
    discardColorData();
}

bool Image_GLCore::setSmooth(bool on) {
    smoothScaling = on;
    if (!textureID) return true;
    const GLint filter = on ? GL_LINEAR : GL_NEAREST;
    glBindTexture(GL_TEXTURE_2D, textureID);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    return true;
}

nonstd::expected<void, std::string> Image_GLCore::refreshTexture() {
    glDeleteTextures(1, &textureID);
    setInitialTexture();
    return {};
}

Image_GLCore::Image_GLCore(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    GLint glMaxTextureSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glMaxTextureSize);
    maxTextureSize = {(unsigned)glMaxTextureSize, (unsigned)glMaxTextureSize};
    cropAlignment = 64;

    const auto result = initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!result.has_value()) {
        error = result.error();
        return;
    }
    setInitialTexture();
}

Image_GLCore::Image_GLCore(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    GLint glMaxTextureSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glMaxTextureSize);
    maxTextureSize = {(unsigned)glMaxTextureSize, (unsigned)glMaxTextureSize};
    cropAlignment = 64;

    const auto result = initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!result.has_value()) {
        error = result.error();
        return;
    }
    setInitialTexture();
}

Image_GLCore::~Image_GLCore() {
    glDeleteTextures(1, &textureID);
}
