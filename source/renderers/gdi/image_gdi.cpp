#include "image_gdi.hpp"
#include "nonstd/expected.hpp"
#include "renderer_gdi.hpp"
#include <algorithm>
#include <cmath>
#include <pixel_snap.hpp>
#include <stdexcept>
#include <string>

void Image_GDI::render(ImageRenderParams &params) {
    this->render(params, renderer);
}

void Image_GDI::render(ImageRenderParams &params, HDC hDC) {
    POINT p[3];
    int i;
    float renderWidth = this->imgData.width / this->imgData.scale * params.scale * params.stretchX;
    float renderHeight = this->imgData.height / this->imgData.scale * params.scale * params.stretchY;
    float c = cos(params.rotation);
    float s = sin(params.rotation);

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

    p[0].x = px;
    p[0].y = py;
    p[1].x = px + renderWidth;
    p[1].y = py;
    p[2].x = px;
    p[2].y = py + renderHeight;

    for (i = 0; i < 3; i++) {
        float sx = px;
        float sy = py;
        int x;
        int y;

        if (params.centered) {
            p[i].x -= renderWidth / 2;
            p[i].y -= renderHeight / 2;

            if (params.flip) {
                p[i].x = sx + (renderWidth - (p[i].x - sx)) - renderWidth;
            }
        }

        x = p[i].x - sx;
        y = p[i].y - sy;
        p[i].x = x * c - y * s + sx;
        p[i].y = x * s + y * c + sy;
    }

    if (this->imgData.isCropped()) {
        const CropBounds crop = cropBounds();
        const POINT full[3] = {p[0], p[1], p[2]};
        const auto at = [&](float across, float down) -> POINT {
            return {std::lround(full[0].x + (full[1].x - full[0].x) * across + (full[2].x - full[0].x) * down),
                    std::lround(full[0].y + (full[1].y - full[0].y) * across + (full[2].y - full[0].y) * down)};
        };
        p[0] = at(crop.left, crop.top);
        p[1] = at(crop.right, crop.top);
        p[2] = at(crop.left, crop.bottom);
    }

    Image_GDI::PlgAlphaBlt(hDC, p, this->hDC, params.subrect ? params.subrect->x : 0, params.subrect ? params.subrect->y : 0, params.subrect ? params.subrect->w : this->imgData.storedWidth(), params.subrect ? params.subrect->h : this->imgData.storedHeight(), params.opacity * 255);

    this->freeTimer = this->maxFreeTimer;
}

void Image_GDI::renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered) {
    POINT p[3];
    int i;
    double wP[] = {padding, width - padding * 2, padding};
    double hP[] = {padding, height - padding * 2, padding};
    int x, y;
    double ySrc = 0, xSrc;
    double yIncr = yPos, xIncr;

    for (y = 0; y < 3; y++) {
        double h = padding;

        xIncr = xPos;
        xSrc = 0;

        if (y == 1) h = this->imgData.height - padding * 2;

        for (x = 0; x < 3; x++) {
            double w = padding;

            if (x == 1) w = this->imgData.width - padding * 2;

            p[0].x = xIncr;
            p[0].y = yIncr;
            p[1].x = xIncr + wP[x];
            p[1].y = yIncr;
            p[2].x = xIncr;
            p[2].y = yIncr + hP[y];

            for (i = 0; i < 3; i++) {
                if (centered) {
                    p[i].x -= width / 2;
                    p[i].y -= height / 2;
                }
            }

            Image_GDI::PlgAlphaBlt(renderer, p, this->hDC, xSrc, ySrc, w, h, 255);

            xIncr += wP[x];
            xSrc += w;
        }

        yIncr += hP[y];
        ySrc += h;
    }

    this->freeTimer = this->maxFreeTimer;
}

void *Image_GDI::getNativeTexture() {
    return this->hBitmap;
}

void Image_GDI::setInitialTexture() {
    int i;

    this->hDC = CreateCompatibleDC(renderer);
    this->hBitmap = Image_GDI::NewBitmap(renderer, this->imgData.storedWidth(), this->imgData.storedHeight(), &this->quad);
    for (i = 0; i < this->imgData.storedWidth() * this->imgData.storedHeight(); i++) {
        DWORD d = ((DWORD *)this->imgData.pixels)[i];
        int a = ((d >> 24) & 0xff);

        this->quad[i].rgbRed = ((d >> 0) & 0xff) * a / 255;
        this->quad[i].rgbGreen = ((d >> 8) & 0xff) * a / 255;
        this->quad[i].rgbBlue = ((d >> 16) & 0xff) * a / 255;
        this->quad[i].rgbReserved = a;
    }

    SelectObject(this->hDC, this->hBitmap);

    discardColorData();
}

nonstd::expected<void, std::string> Image_GDI::refreshTexture() {
    DeleteObject(this->hBitmap);
    DeleteDC(this->hDC);
    this->setInitialTexture();

    return {};
}

Image_GDI::Image_GDI(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {32767, 32767};
    cropAlignment = 8;

    const auto initResult = this->initCached(filePath, zip, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    this->setInitialTexture();
}

Image_GDI::Image_GDI(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) {
    maxTextureSize = {32767, 32767};
    cropAlignment = 8;

    const auto initResult = this->initCached(filePath, fromScratchProject, bitmapHalfQuality, scale);
    if (!initResult.has_value()) {
        error = initResult.error();
        return;
    }

    this->setInitialTexture();
}

Image_GDI::~Image_GDI() {
    DeleteObject(this->hBitmap);
    DeleteDC(this->hDC);
}

HBITMAP Image_GDI::NewBitmap(HDC src, int width, int height, RGBQUAD **quad) {
    BITMAPINFOHEADER bmih;

    bmih.biSize = sizeof(bmih);
    bmih.biWidth = width;
    bmih.biHeight = -(LONG)height;
    bmih.biPlanes = 1;
    bmih.biBitCount = 32;
    bmih.biCompression = BI_RGB;
    bmih.biSizeImage = 0;
    bmih.biXPelsPerMeter = 0;
    bmih.biYPelsPerMeter = 0;
    bmih.biClrUsed = 0;
    bmih.biClrImportant = 0;

    return CreateDIBSection(src, (BITMAPINFO *)&bmih, DIB_RGB_COLORS, (void **)quad, NULL, (DWORD)0);
}

void Image_GDI::PlgAlphaBlt(HDC dest, POINT *p, HDC src, int x, int y, int cx, int cy, int opacity) {
    POINT p3 = {p[1].x + p[2].x - p[0].x, p[1].y + p[2].y - p[0].y};
    int xDest = std::min(std::min(std::min(p[0].x, p[1].x), p[2].x), p3.x);
    int yDest = std::min(std::min(std::min(p[0].y, p[1].y), p[2].y), p3.y);
    int xMax = std::max(std::max(std::max(p[0].x, p[1].x), p[2].x), p3.x);
    int yMax = std::max(std::max(std::max(p[0].y, p[1].y), p[2].y), p3.y);
    int cxDest = xMax - xDest;
    int cyDest = yMax - yDest;
    HDC hDC = CreateCompatibleDC(src);
    HBITMAP hBitmap = CreateCompatibleBitmap(src, cxDest, cyDest);
    POINT ps[3];
    int i;
    BLENDFUNCTION bf;
    BITMAPINFOHEADER bmih;
    BITMAP bm;

    GetObject(hBitmap, sizeof(bm), &bm);

    if (bm.bmBitsPixel * bm.bmPlanes != 32) {
        RGBQUAD *quad;

        DeleteObject(hBitmap);
        hBitmap = Image_GDI::NewBitmap(renderer, cxDest, cyDest, &quad);
    }

    SelectObject(hDC, hBitmap);

    for (i = 0; i < 3; i++) {
        ps[i].x = p[i].x - xDest;
        ps[i].y = p[i].y - yDest;
    }

    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = opacity;
    bf.AlphaFormat = AC_SRC_ALPHA;

    PatBlt(hDC, 0, 0, cxDest, cyDest, BLACKNESS);

#if 0
    if (p3.x == p[1].x && p3.y == p[2].y) {
        StretchBlt(hDC, 0, 0, cxDest, cyDest, src, x, y, cx, cy, SRCCOPY);
    } else {
        PlgBlt(hDC, ps, src, x, y, cx, cy, nullptr, 0, 0);
    }
#else
    PlgBlt(hDC, ps, src, x, y, cx, cy, nullptr, 0, 0);
#endif
    GdiAlphaBlend(dest, xDest, yDest, cxDest, cyDest, hDC, 0, 0, cxDest, cyDest, bf);
    // StretchBlt(dest, xDest, yDest, cxDest, cyDest, hDC, 0, 0, cxDest, cyDest, SRCCOPY);

    DeleteObject(hBitmap);
    DeleteDC(hDC);
}
