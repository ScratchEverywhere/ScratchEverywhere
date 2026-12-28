#include "text_sdl2.hpp"
#include <algorithm>
#include <cmath>
#include <renderer.hpp>
#include <renderer_sdl2.hpp>
#include <vector>

#if SDL_VERSION_ATLEAST(2, 0, 18)
#define SDL_HAS_GEOMETRY 1
#else
#define SDL_HAS_GEOMETRY 0
#endif

TextObjectSDL2::TextObjectSDL2(std::string txt, double posX, double posY, std::string fontPath)
    : TextObjectBase(txt, posX, posY, fontPath, 30.0f) {
    renderer = static_cast<Renderer_SDL2 *>(Render::getGlobalRenderer())->Sdlrenderer;
}

TextObjectSDL2::~TextObjectSDL2() = default;

void TextObjectSDL2::uploadAtlas(FontGeneration &gen) {
    gen.gpuBitsPerPixel = 32;
    if (!renderer) return;

    std::vector<uint8_t> rgba((size_t)gen.atlasWidth * (size_t)gen.atlasHeight * 4);
    for (size_t i = 0; i < gen.pixels.size(); ++i) {
        rgba[i * 4 + 0] = 255;
        rgba[i * 4 + 1] = 255;
        rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = gen.pixels[i];
    }

    SDL_Texture *tex = (SDL_Texture *)gen.backendHandle;
    int texW = 0;
    int texH = 0;
    if (tex && (SDL_QueryTexture(tex, nullptr, nullptr, &texW, &texH) != 0 ||
                texW != gen.atlasWidth || texH != gen.atlasHeight)) {
        SDL_DestroyTexture(tex);
        tex = nullptr;
        gen.backendHandle = nullptr;
    }

    if (!tex) {
        tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, gen.atlasWidth, gen.atlasHeight);
        if (tex) {
            SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        }
        gen.backendHandle = tex;
    }

    if (tex) {
        SDL_UpdateTexture(tex, nullptr, rgba.data(), gen.atlasWidth * 4);
    }

    gen.destroyBackendHandle = [](void *handle) {
        if (handle) SDL_DestroyTexture((SDL_Texture *)handle);
    };
    gen.dirty = false;
}

void TextObjectSDL2::render(int xPos, int yPos) {
    if (!renderer || !fontAtlas || !fontAtlas->isValid() || layoutLines.empty()) return;

    FontGeneration &gen = touchGeneration();
    if (gen.dirty) {
        uploadAtlas(gen);
    }
    if (!gen.backendHandle) return;

    SDL_Texture *tex = (SDL_Texture *)gen.backendHandle;

    SDL_Color col;
    col.r = (color >> 24) & 0xFF;
    col.g = (color >> 16) & 0xFF;
    col.b = (color >> 8) & 0xFF;
    col.a = color & 0xFF;

    float drawX = (float)xPos;
    float drawY = (float)yPos;
    if (centerAligned) {
        drawX -= layoutWidth / 2.0f;
        drawY -= layoutHeight / 2.0f;
    }

    const float renderScale = glyphScale;
    const float lineHeight = (gen.ascent - gen.descent + gen.lineGap) * renderScale;
    const BlockRotation rot = blockRotation(drawX, drawY);

    std::vector<SDL_Vertex> verts;
    std::vector<int> indices;

    for (size_t li = 0; li < layoutLines.size(); ++li) {
        const auto &glyphs = layoutLines[li];
        if (glyphs.empty()) continue;

        float lineX = drawX;
        float lineY = drawY + (float)li * lineHeight + gen.ascent * renderScale;

        for (const GlyphQuad &q : glyphs) {
            float qx0 = lineX + q.x0 * renderScale;
            float qy0 = lineY + q.y0 * renderScale;
            float qx1 = lineX + q.x1 * renderScale;
            float qy1 = lineY + q.y1 * renderScale;

            int base = (int)verts.size();
            float ax = qx0, ay = qy0, bx = qx1, by = qy0, cx = qx1, cy = qy1, dx = qx0, dy = qy1;
            rot.apply(ax, ay);
            rot.apply(bx, by);
            rot.apply(cx, cy);
            rot.apply(dx, dy);
            verts.push_back({{ax, ay}, col, {q.s0, q.t0}});
            verts.push_back({{bx, by}, col, {q.s1, q.t0}});
            verts.push_back({{cx, cy}, col, {q.s1, q.t1}});
            verts.push_back({{dx, dy}, col, {q.s0, q.t1}});

            indices.insert(indices.end(), {base, base + 1, base + 2, base + 2, base + 3, base});
        }
    }

    if (!verts.empty()) {
#if SDL_HAS_GEOMETRY
        SDL_RenderGeometry(renderer, tex, verts.data(), (int)verts.size(), indices.data(), (int)indices.size());
#else
        SDL_SetTextureColorMod(tex, col.r, col.g, col.b);
        SDL_SetTextureAlphaMod(tex, col.a);

        for (size_t li = 0; li < layoutLines.size(); ++li) {
            const auto &glyphs = layoutLines[li];
            if (glyphs.empty()) continue;

            float lineX = drawX;
            float lineY = drawY + (float)li * lineHeight + gen.ascent * glyphScale;

            for (const GlyphQuad &q : glyphs) {
                SDL_Rect src;
                src.x = (int)(q.s0 * gen.atlasWidth);
                src.y = (int)(q.t0 * gen.atlasHeight);
                src.w = (int)((q.s1 - q.s0) * gen.atlasWidth);
                src.h = (int)((q.t1 - q.t0) * gen.atlasHeight);

                SDL_Rect dst;
                dst.x = (int)(lineX + q.x0 * glyphScale);
                dst.y = (int)(lineY + q.y0 * glyphScale);
                dst.w = (int)((q.x1 - q.x0) * glyphScale);
                dst.h = (int)((q.y1 - q.y0) * glyphScale);

                SDL_RenderCopy(renderer, tex, &src, &dst);
            }
        }
#endif
    }
}
