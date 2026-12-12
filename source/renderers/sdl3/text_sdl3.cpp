#include "text_sdl3.hpp"
#include "batch_sdl3.hpp"
#include <renderer.hpp>
#include <renderer_sdl3.hpp>
#include <vector>

TextObjectSDL3::TextObjectSDL3(std::string txt, double posX, double posY, std::string fontPath)
    : TextObjectBase(txt, posX, posY, fontPath, 30.0f) {
    renderer = static_cast<Renderer_SDL3 *>(Render::getGlobalRenderer())->Sdlrenderer;
}

TextObjectSDL3::~TextObjectSDL3() = default;

void TextObjectSDL3::uploadAtlas(FontGeneration &gen) {
    gen.gpuBitsPerPixel = 32;
    if (!renderer && Render::getGlobalRenderer()) {
        renderer = static_cast<Renderer_SDL3 *>(Render::getGlobalRenderer())->Sdlrenderer;
    }
    if (!renderer) return;

    std::vector<uint8_t> rgba((size_t)gen.atlasWidth * (size_t)gen.atlasHeight * 4);
    for (size_t i = 0; i < gen.pixels.size(); ++i) {
        rgba[i * 4 + 0] = 255;
        rgba[i * 4 + 1] = 255;
        rgba[i * 4 + 2] = 255;
        rgba[i * 4 + 3] = gen.pixels[i];
    }

    if (gen.backendHandle) {
        SDL3Batch::textureDestroyed((SDL_Texture *)gen.backendHandle);
        SDL_DestroyTexture((SDL_Texture *)gen.backendHandle);
        gen.backendHandle = nullptr;
    }

    SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, gen.atlasWidth, gen.atlasHeight);
    if (tex) {
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_UpdateTexture(tex, nullptr, rgba.data(), gen.atlasWidth * 4);
    }

    gen.backendHandle = tex;
    gen.destroyBackendHandle = [](void *handle) {
        SDL3Batch::textureDestroyed((SDL_Texture *)handle);
        SDL_DestroyTexture((SDL_Texture *)handle);
    };
    gen.dirty = false;
}

void TextObjectSDL3::render(int xPos, int yPos) {
    if (!renderer && Render::getGlobalRenderer()) {
        renderer = static_cast<Renderer_SDL3 *>(Render::getGlobalRenderer())->Sdlrenderer;
    }
    if (!renderer || !fontAtlas || !fontAtlas->isValid() || layoutLines.empty()) return;

    FontGeneration &gen = touchGeneration();
    if (gen.dirty) uploadAtlas(gen);
    if (!gen.backendHandle) return;

    SDL_Texture *tex = (SDL_Texture *)gen.backendHandle;

    const SDL_FColor col = {
        ((color >> 24) & 0xFF) / 255.0f,
        ((color >> 16) & 0xFF) / 255.0f,
        ((color >> 8) & 0xFF) / 255.0f,
        (color & 0xFF) / 255.0f};

    float drawX = (float)xPos;
    float drawY = (float)yPos;
    if (centerAligned) {
        drawX -= layoutWidth / 2.0f;
        drawY -= layoutHeight / 2.0f;
    }

    const float lineHeight = (gen.ascent - gen.descent + gen.lineGap) * glyphScale;
    const BlockRotation rot = blockRotation(drawX, drawY);

    for (size_t li = 0; li < layoutLines.size(); ++li) {
        const auto &glyphs = layoutLines[li];
        if (glyphs.empty()) continue;

        const float lineX = drawX;
        const float lineY = drawY + (float)li * lineHeight + gen.ascent * glyphScale;

        for (const GlyphQuad &q : glyphs) {
            const float qx0 = lineX + q.x0 * glyphScale;
            const float qy0 = lineY + q.y0 * glyphScale;
            const float qx1 = lineX + q.x1 * glyphScale;
            const float qy1 = lineY + q.y1 * glyphScale;

            SDL_FPoint pos[4] = {{qx0, qy0}, {qx1, qy0}, {qx1, qy1}, {qx0, qy1}};
            for (SDL_FPoint &p : pos)
                rot.apply(p.x, p.y);
            const SDL_FPoint uv[4] = {{q.s0, q.t0}, {q.s1, q.t0}, {q.s1, q.t1}, {q.s0, q.t1}};

            SDL3Batch::addQuad(tex, SDL_BLENDMODE_BLEND, pos, uv, col);
        }
    }
}