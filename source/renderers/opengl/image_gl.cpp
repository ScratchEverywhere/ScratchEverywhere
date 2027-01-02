#include "image_gl.hpp"
#include "nonstd/expected.hpp"
#include "renderer_gl.hpp"
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <math.hpp>
#include <os.hpp>
#include <pixel_snap.hpp>
#include <string>
#include <unordered_map>
#include <unzip.hpp>
#include <vector>

void Image_GL::render(ImageRenderParams &params) {

    float x = params.x;
    float y = params.y;
    double rotation = Math::radiansToDegrees(params.rotation);
    float scaleX = params.scale * params.stretchX;
    float scaleY = params.scale * params.stretchY;
    const float opacity = params.opacity;
    bool centered = params.centered;
    const bool flip = params.flip;
    const int brightness = params.brightness;
    const float renderWidth = params.subrect ? static_cast<float>(params.subrect->w) : getExactWidth();
    const float renderHeight = params.subrect ? static_cast<float>(params.subrect->h) : getExactHeight();

    glBindTexture(GL_TEXTURE_2D, textureID);

    glColor4f(1.0f, 1.0f, 1.0f, opacity);

    if (PixelSnap::unrotated(params.rotation) && renderWidth > 0 && renderHeight > 0) {
        const float w = renderWidth * std::abs(scaleX);
        const float h = renderHeight * std::abs(scaleY);
        float left, top, snappedW, snappedH;
        PixelSnap::span(centered ? x - w / 2.0f : x, w, left, snappedW);
        PixelSnap::span(centered ? y - h / 2.0f : y, h, top, snappedH, true);
        x = left;
        y = top;
        scaleX = snappedW / renderWidth;
        scaleY = snappedH / renderHeight;
        centered = false;
    }

    glPushMatrix();
    if (flip && !centered) {
        x += renderWidth * std::abs(scaleX);
    }
    glTranslatef(x, y, 0.0f);
    glRotatef(rotation, 0.0f, 0.0f, 1.0f);

    if (flip) scaleX = -std::abs(scaleX);
    glScalef(scaleX, scaleY, 1.0f);

    if (centered) {
        glTranslatef(-renderWidth / 2.0f, -renderHeight / 2.0f, 0.0f);
    }

    glBegin(GL_QUADS);

    if (params.subrect != nullptr) {
        const float texW = static_cast<float>(imgData.width);
        const float texH = static_cast<float>(imgData.height);

        const float u0 = params.subrect->x / texW;
        const float v0 = params.subrect->y / texH;
        const float u1 = (params.subrect->x + params.subrect->w) / texW;
        const float v1 = (params.subrect->y + params.subrect->h) / texH;

        glTexCoord2f(u0, v0);
        glVertex2f(0.0f, 0.0f);
        glTexCoord2f(u1, v0);
        glVertex2f(params.subrect->w, 0.0f);
        glTexCoord2f(u1, v1);
        glVertex2f(params.subrect->w, params.subrect->h);
        glTexCoord2f(u0, v1);
        glVertex2f(0.0f, params.subrect->h);
    } else {
        const CropBounds crop = cropBounds();
        const float left = crop.left * renderWidth, right = crop.right * renderWidth;
        const float top = crop.top * renderHeight, bottom = crop.bottom * renderHeight;

        glTexCoord2f(0.0f, 0.0f);
        glVertex2f(left, top);
        glTexCoord2f(1.0f, 0.0f);
        glVertex2f(right, top);
        glTexCoord2f(1.0f, 1.0f);
        glVertex2f(right, bottom);
        glTexCoord2f(0.0f, 1.0f);
        glVertex2f(left, bottom);
    }

    glEnd();

    glPopMatrix();

    freeTimer = maxFreeTimer;
}

void Image_GL::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    glBindTexture(GL_TEXTURE_2D, textureID);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);

    float destX = (float)xPos;
    float destY = (float)yPos;

    if (centered) {
        destX -= (float)width / 2.0f;
        destY -= (float)height / 2.0f;
    }

    float imgW = (float)imgData.width;
    float imgH = (float)imgData.height;
    float p = (float)padding;
    float w = (float)width;
    float h = (float)height;

    glBegin(GL_QUADS);

    auto drawSubRect = [&](float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh) {
        float u0 = sx / imgW;
        float v0 = sy / imgH;
        float u1 = (sx + sw) / imgW;
        float v1 = (sy + sh) / imgH;
        glTexCoord2f(u0, v0);
        glVertex2f(dx, dy);
        glTexCoord2f(u1, v0);
        glVertex2f(dx + dw, dy);
        glTexCoord2f(u1, v1);
        glVertex2f(dx + dw, dy + dh);
        glTexCoord2f(u0, v1);
        glVertex2f(dx, dy + dh);
    };

    // Top-left
    drawSubRect(0, 0, p, p, destX, destY, p, p);
    // Top
    drawSubRect(p, 0, imgW - p * 2, p, destX + p, destY, w - p * 2, p);
    // Top-right
    drawSubRect(imgW - p, 0, p, p, destX + w - p, destY, p, p);

    // Left
    drawSubRect(0, p, p, imgH - p * 2, destX, destY + p, p, h - p * 2);
    // Center
    drawSubRect(p, p, imgW - p * 2, imgH - p * 2, destX + p, destY + p, w - p * 2, h - p * 2);
    // Right
    drawSubRect(imgW - p, p, p, imgH - p * 2, destX + w - p, destY + p, p, h - p * 2);

    // Bottom-left
    drawSubRect(0, imgH - p, p, p, destX, destY + h - p, p, p);
    // Bottom
    drawSubRect(p, imgH - p, imgW - p * 2, p, destX + p, destY + h - p, w - p * 2, p);
    // Bottom-right
    drawSubRect(imgW - p, imgH - p, p, p, destX + w - p, destY + h - p, p, p);

    glEnd();
    freeTimer = maxFreeTimer;
}

void *Image_GL::getNativeTexture() {
    return reinterpret_cast<void *>(static_cast<uintptr_t>(textureID));
}

void Image_GL::setInitialTexture() {
    GLenum internalFormat = GL_RGBA8;
    GLenum format = GL_RGBA;
    GLenum type = GL_UNSIGNED_BYTE;

    if (imgData.format == ImageFormat::RGBA4) {
        internalFormat = GL_RGBA4;
        format = GL_RGBA;
        type = GL_UNSIGNED_SHORT_4_4_4_4;
    } else if (imgData.format == ImageFormat::RGB565) {
        internalFormat = GL_RGB5;
        format = GL_RGB;
        type = GL_UNSIGNED_SHORT_5_6_5;
    }

    glGenTextures(1, &textureID);
    glBindTexture(GL_TEXTURE_2D, textureID);
    const bool mipmapped = isSVGImage;
    const GLint magFilter = smoothScaling ? GL_LINEAR : GL_NEAREST;
    const GLint minFilter = mipmapped ? GL_LINEAR_MIPMAP_LINEAR : magFilter;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#ifndef GL_GENERATE_MIPMAP
#define GL_GENERATE_MIPMAP 0x8191
#endif
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, mipmapped ? GL_TRUE : GL_FALSE);

    glPixelStorei(GL_UNPACK_ALIGNMENT, (type == GL_UNSIGNED_BYTE) ? 4 : 2);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, imgData.storedWidth(), imgData.storedHeight(), 0, format, type, imgData.pixels);
    if (type != GL_UNSIGNED_BYTE) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    discardColorData();
}

nonstd::expected<void, std::string> Image_GL::refreshTexture() {
    glDeleteTextures(1, &textureID);
    setInitialTexture();

    return {};
}

Image_GL::Image_GL(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    GLint glMaxTextureSize;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glMaxTextureSize);
    maxTextureSize = {glMaxTextureSize, glMaxTextureSize};
    cropAlignment = 64;

    const auto initResult = initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    setInitialTexture();
}

Image_GL::Image_GL(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    GLint glMaxTextureSize;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glMaxTextureSize);
    maxTextureSize = {glMaxTextureSize, glMaxTextureSize};
    cropAlignment = 64;

    const auto initResult = initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    setInitialTexture();
}

Image_GL::~Image_GL() {
    glDeleteTextures(1, &textureID);
}
