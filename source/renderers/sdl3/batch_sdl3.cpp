#include "batch_sdl3.hpp"
#include <replay.hpp>
#include <vector>

namespace {
SDL_Renderer *gRenderer = nullptr;
std::vector<SDL_Vertex> gVerts;
std::vector<int> gIndices;
SDL_Texture *gTexture = nullptr;
SDL_BlendMode gBlend = SDL_BLENDMODE_BLEND;
SDL_Texture *gTarget = nullptr;
} // namespace

void SDL3Batch::init(SDL_Renderer *renderer) {
    gRenderer = renderer;
    gVerts.clear();
    gIndices.clear();
    gVerts.reserve(maxVertices);
    gIndices.reserve(maxIndices);
    gTexture = nullptr;
    gTarget = nullptr;
    gBlend = SDL_BLENDMODE_BLEND;
}

void SDL3Batch::shutdown() {
    flush();
    gVerts.clear();
    gVerts.shrink_to_fit();
    gIndices.clear();
    gIndices.shrink_to_fit();
    gRenderer = nullptr;
    gTexture = nullptr;
    gTarget = nullptr;
}

void SDL3Batch::setTarget(SDL_Texture *target) {
    if (target == gTarget) return;
    flush();
    gTarget = target;
}

SDL_Texture *SDL3Batch::getTarget() {
    return gTarget;
}

void SDL3Batch::bindTarget() {
    flush();
    if (gRenderer && SDL_GetRenderTarget(gRenderer) != gTarget) SDL_SetRenderTarget(gRenderer, gTarget);
}

void SDL3Batch::flush() {
    if (gIndices.empty() || !gRenderer) return;

    Replay::DrawScope drawTime;
    if (SDL_GetRenderTarget(gRenderer) != gTarget) SDL_SetRenderTarget(gRenderer, gTarget);
    if (gTexture) SDL_SetTextureBlendMode(gTexture, gBlend);
    else SDL_SetRenderDrawBlendMode(gRenderer, gBlend);

    SDL_RenderGeometry(gRenderer, gTexture, gVerts.data(), static_cast<int>(gVerts.size()),
                       gIndices.data(), static_cast<int>(gIndices.size()));

    gVerts.clear();
    gIndices.clear();
}

void SDL3Batch::flushIfUsing(SDL_Texture *texture) {
    if (!texture || gIndices.empty()) return;
    if (gTexture == texture || gTarget == texture) flush();
}

void SDL3Batch::textureDestroyed(SDL_Texture *texture) {
    if (!texture) return;
    flushIfUsing(texture);
    if (gTexture == texture) gTexture = nullptr;
    if (gTarget == texture) gTarget = nullptr;
}

void SDL3Batch::clear(SDL_Texture *target, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    if (!gRenderer) return;
    if (target == gTarget) {
        gVerts.clear();
        gIndices.clear();
    } else {
        flush();
    }
    SDL_SetRenderTarget(gRenderer, target);
    SDL_SetRenderDrawColor(gRenderer, r, g, b, a);
    SDL_RenderClear(gRenderer);
}

void SDL3Batch::prepare(SDL_Texture *texture, SDL_BlendMode blend, int vertexCount, int indexCount) {
    if (!gIndices.empty() && (texture != gTexture || blend != gBlend)) flush();
    if (static_cast<int>(gVerts.size()) + vertexCount > maxVertices ||
        static_cast<int>(gIndices.size()) + indexCount > maxIndices) flush();
    gTexture = texture;
    gBlend = blend;
}

void SDL3Batch::addQuad(SDL_Texture *texture, SDL_BlendMode blend,
                        const SDL_FPoint pos[4], const SDL_FPoint uv[4], SDL_FColor color) {
    prepare(texture, blend, 4, 6);
    const int base = static_cast<int>(gVerts.size());
    for (int i = 0; i < 4; ++i)
        gVerts.push_back({pos[i], color, uv[i]});
    gIndices.insert(gIndices.end(), {base, base + 1, base + 2, base + 2, base + 3, base});
}

void SDL3Batch::addRect(SDL_Texture *texture, SDL_BlendMode blend,
                        const SDL_FRect &dst, const SDL_FRect &uv, SDL_FColor color) {
    const SDL_FPoint pos[4] = {{dst.x, dst.y}, {dst.x + dst.w, dst.y}, {dst.x + dst.w, dst.y + dst.h}, {dst.x, dst.y + dst.h}};
    const SDL_FPoint tex[4] = {{uv.x, uv.y}, {uv.x + uv.w, uv.y}, {uv.x + uv.w, uv.y + uv.h}, {uv.x, uv.y + uv.h}};
    addQuad(texture, blend, pos, tex, color);
}

void SDL3Batch::addFilledRect(const SDL_FRect &dst, SDL_FColor color, SDL_BlendMode blend) {
    addRect(nullptr, blend, dst, {0.0f, 0.0f, 0.0f, 0.0f}, color);
}

void SDL3Batch::addTriangle(SDL_Texture *texture, SDL_BlendMode blend,
                            const SDL_Vertex &a, const SDL_Vertex &b, const SDL_Vertex &c) {
    prepare(texture, blend, 3, 3);
    const int base = static_cast<int>(gVerts.size());
    gVerts.push_back(a);
    gVerts.push_back(b);
    gVerts.push_back(c);
    gIndices.insert(gIndices.end(), {base, base + 1, base + 2});
}