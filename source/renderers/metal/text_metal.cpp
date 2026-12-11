#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include "renderer_metal.hpp"
#include "text_metal.hpp"
#include <cmath>
#include <vector>

static constexpr float nominalFontSize = 33.3f;

static Renderer_Metal *metalRenderer() {
    if (Render::currentRenderer != Renderers::Metal) return nullptr;
    return static_cast<Renderer_Metal *>(Render::getGlobalRenderer());
}

TextObjectMetal::TextObjectMetal(std::string txt, double posX, double posY, std::string fontPath)
    : TextObjectBase(txt, posX, posY, fontPath, nominalFontSize) {
}

void TextObjectMetal::uploadAtlas(FontGeneration &gen) {
    gen.gpuBitsPerPixel = 8;
    Renderer_Metal *renderer = metalRenderer();
    if (!renderer || gen.atlasWidth <= 0 || gen.atlasHeight <= 0) return;

    auto *texture = static_cast<MTL::Texture *>(gen.backendHandle);
    if (texture && (static_cast<int>(texture->width()) != gen.atlasWidth || static_cast<int>(texture->height()) != gen.atlasHeight)) {
        texture->release();
        texture = nullptr;
        gen.backendHandle = nullptr;
    }

    if (!texture) {
        MTL::TextureDescriptor *descriptor = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatR8Unorm, gen.atlasWidth, gen.atlasHeight, false);
        descriptor->setUsage(MTL::TextureUsageShaderRead);
        texture = renderer->getDevice()->newTexture(descriptor);
        if (!texture) return;
        gen.backendHandle = texture;
        gen.destroyBackendHandle = [](void *handle) {
            static_cast<MTL::Texture *>(handle)->release();
        };
    }

    texture->replaceRegion(MTL::Region::Make2D(0, 0, gen.atlasWidth, gen.atlasHeight), 0, gen.pixels.data(), gen.atlasWidth);
    gen.dirty = false;
}

void TextObjectMetal::render(int xPos, int yPos) {
    if (!fontAtlas || !fontAtlas->isValid() || layoutLines.empty()) return;

    Renderer_Metal *renderer = metalRenderer();
    if (!renderer) return;

    FontGeneration &gen = touchGeneration();
    if (gen.dirty) uploadAtlas(gen);
    if (!gen.backendHandle) return;

    const float tint[4] = {
        ((color >> 24) & 0xFF) / 255.0f,
        ((color >> 16) & 0xFF) / 255.0f,
        ((color >> 8) & 0xFF) / 255.0f,
        (color & 0xFF) / 255.0f};

    float drawX = static_cast<float>(xPos);
    float drawY = static_cast<float>(yPos);
    if (centerAligned) {
        drawX -= layoutWidth / 2.0f;
        drawY -= layoutHeight / 2.0f;
    }

    const float lineHeight = (gen.ascent - gen.descent + gen.lineGap) * glyphScale;

    const float rotRad = rotation * 3.14159265358979f / 180.0f;
    const float rotC = std::cos(rotRad), rotS = std::sin(rotRad);
    const float pivotX = drawX + layoutWidth / 2.0f, pivotY = drawY + layoutHeight / 2.0f;
    auto rot = [&](float &px, float &py) {
        const float dx = px - pivotX, dy = py - pivotY;
        px = pivotX + dx * rotC - dy * rotS;
        py = pivotY + dx * rotS + dy * rotC;
    };

    std::vector<TexturedVertex> vertices;
    for (size_t li = 0; li < layoutLines.size(); ++li) {
        const auto &glyphs = layoutLines[li];
        const float lineY = drawY + static_cast<float>(li) * lineHeight + gen.ascent * glyphScale;

        for (const GlyphQuad &q : glyphs) {
            float ax = drawX + q.x0 * glyphScale, ay = lineY + q.y0 * glyphScale;
            float bx = drawX + q.x1 * glyphScale, by = ay;
            float cx = bx, cy = lineY + q.y1 * glyphScale;
            float dx = ax, dy = cy;
            if (rotation != 0.0f) {
                rot(ax, ay);
                rot(bx, by);
                rot(cx, cy);
                rot(dx, dy);
            }
            const TexturedVertex a{ax, ay, q.s0, q.t0}, b{bx, by, q.s1, q.t0}, c{cx, cy, q.s1, q.t1}, d{dx, dy, q.s0, q.t1};
            vertices.insert(vertices.end(), {a, b, c, a, c, d});
        }
    }

    renderer->drawGlyphs(static_cast<MTL::Texture *>(gen.backendHandle), vertices.data(), vertices.size(), tint);
}
