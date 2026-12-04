#include "text_xbox.hpp"
#include "renderer_xbox.hpp"
#include "xgu.h"
#include <log.hpp>
#include <os.hpp>
#include <runtime.hpp>
#include <vector>

TextObjectXbox::TextObjectXbox(std::string txt, double posX, double posY, std::string fontPath)
    : TextObjectBase(txt, posX, posY, fontPath, 30.0f) {
    renderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
}

TextObjectXbox::~TextObjectXbox() = default;

void TextObjectXbox::uploadAtlas(FontGeneration &gen) {
    gen.gpuBitsPerPixel = 32;
    if (!renderer && Render::getGlobalRenderer()) {
        renderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!renderer || gen.pixels.empty() || !gen.packCtx.pack_info) return;

    NV2ATexture *oldTex = static_cast<NV2ATexture *>(gen.backendHandle);
    NV2ATexture *tex = nullptr;

    // On standard 64MB Xbox, prefer 16-bit A4R4G4B4 swizzled to conserve contiguous memory (half the size).
    // On enhanced 128MB consoles with plenty of RAM, try 32-bit first.
    const bool try32Bit = OS::isEnhancedPlatform();

    if (try32Bit) {
        tex = renderer->createTexture(gen.atlasWidth, gen.atlasHeight, XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED, true);
        if (!tex) {
            if (oldTex) {
                renderer->destroyTexture(oldTex);
                oldTex = nullptr;
                gen.backendHandle = nullptr;
            }
            Scratch::freeUnusedCostumeImages();
            tex = renderer->createTexture(gen.atlasWidth, gen.atlasHeight, XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED, true);
        }
        if (tex) {
            std::vector<uint8_t> rgba(static_cast<size_t>(gen.atlasWidth) * gen.atlasHeight * 4);
            for (size_t i = 0; i < gen.pixels.size(); ++i) {
                rgba[i * 4 + 0] = 255;
                rgba[i * 4 + 1] = 255;
                rgba[i * 4 + 2] = 255;
                rgba[i * 4 + 3] = gen.pixels[i];
            }
            renderer->updateTexture(tex, rgba.data(), gen.atlasWidth * 4);
        }
    }

    if (!tex) {
        // 16-bit A4R4G4B4 swizzled (512KB for 512x512, 128KB for 256x256)
        tex = renderer->createTexture(gen.atlasWidth, gen.atlasHeight, XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED, true);
        if (!tex) {
            if (oldTex) {
                renderer->destroyTexture(oldTex);
                oldTex = nullptr;
                gen.backendHandle = nullptr;
            }
            Scratch::freeUnusedCostumeImages();
            tex = renderer->createTexture(gen.atlasWidth, gen.atlasHeight, XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED, true);
        }
        if (tex) {
            std::vector<uint16_t> a4(static_cast<size_t>(gen.atlasWidth) * gen.atlasHeight);
            for (size_t i = 0; i < gen.pixels.size(); ++i) {
                uint16_t a = gen.pixels[i] >> 4;
                a4[i] = static_cast<uint16_t>((a << 12) | 0x0FFF);
            }
            renderer->updateTexture(tex, a4.data(), gen.atlasWidth * 2);
        }
    }

    if (!tex) {
        Log::logError("uploadAtlas: failed to create texture for bucket=" + std::to_string(gen.pixelSize) + " size=" + std::to_string(gen.atlasWidth) + "x" + std::to_string(gen.atlasHeight));
        // Failed to allocate; keep old texture (if any) and leave dirty so it retries later
        return;
    }

    if (oldTex) {
        renderer->destroyTexture(oldTex);
    }

    gen.backendHandle = tex;
    Renderer_Xbox *r = renderer;
    gen.destroyBackendHandle = [r](void *handle) {
        if (r && handle) {
            NV2ATexture *t = static_cast<NV2ATexture *>(handle);
            r->destroyTexture(t);
        }
    };
    gen.dirty = false;
}

void TextObjectXbox::render(int xPos, int yPos) {
    if (!renderer && Render::getGlobalRenderer()) {
        renderer = static_cast<Renderer_Xbox *>(Render::getGlobalRenderer());
    }
    if (!renderer || !fontAtlas || !fontAtlas->isValid() || layoutLines.empty()) {
        return;
    }

    FontGeneration &gen = touchGeneration();
    if (gen.dirty) uploadAtlas(gen);
    if (!gen.backendHandle) {
        return;
    }

    NV2ATexture *tex = static_cast<NV2ATexture *>(gen.backendHandle);

    uint8_t cr = static_cast<uint8_t>((color >> 24) & 0xFF);
    uint8_t cg = static_cast<uint8_t>((color >> 16) & 0xFF);
    uint8_t cb = static_cast<uint8_t>((color >> 8) & 0xFF);
    uint8_t ca = static_cast<uint8_t>(color & 0xFF);

    float drawX = static_cast<float>(xPos);
    float drawY = static_cast<float>(yPos);
    if (centerAligned) {
        drawX -= layoutWidth / 2.0f;
        drawY -= layoutHeight / 2.0f;
    }

    const float lineHeight = (gen.ascent - gen.descent + gen.lineGap) * glyphScale;
    const BlockRotation rot = blockRotation(drawX, drawY);

#if defined(__XBOX__)
    size_t totalGlyphs = 0;
    for (const auto &glyphs : layoutLines)
        totalGlyphs += glyphs.size();
    if (totalGlyphs == 0) return;

    size_t totalVerts = totalGlyphs * 6;
    NV2AVertex *dstVerts = renderer->beginDirectVertices(totalVerts);
    if (!dstVerts) return;

    const bool penActive = Renderer_Xbox::isPenTargetActive();
    const float sx = Renderer_Xbox::getViewportScaleX();
    const float sy = Renderer_Xbox::getViewportScaleY();
    const float ox = Renderer_Xbox::getViewportOffsetX();
    const float oy = Renderer_Xbox::getViewportOffsetY();
    const bool applyViewport = !penActive && (sx != 1.0f || sy != 1.0f || ox != 0.0f || oy != 0.0f);

    size_t vertIndex = 0;
    for (size_t li = 0; li < layoutLines.size(); ++li) {
        const auto &glyphs = layoutLines[li];
        if (glyphs.empty()) continue;

        float lineX = drawX;
        float lineY = drawY + static_cast<float>(li) * lineHeight + gen.ascent * glyphScale;

        for (const GlyphQuad &q : glyphs) {
            float qx0 = lineX + q.x0 * glyphScale;
            float qy0 = lineY + q.y0 * glyphScale;
            float qx1 = lineX + q.x1 * glyphScale;
            float qy1 = lineY + q.y1 * glyphScale;

            // corners: a=TL, b=TR, c=BR, d=BL (rotated around the text block centre when tilted)
            float ax = qx0, ay = qy0, bx = qx1, by = qy0, cx = qx1, cy = qy1, dx = qx0, dy = qy1;
            rot.apply(ax, ay);
            rot.apply(bx, by);
            rot.apply(cx, cy);
            rot.apply(dx, dy);

            if (applyViewport) {
                ax = ax * sx + ox;
                ay = ay * sy + oy;
                bx = bx * sx + ox;
                by = by * sy + oy;
                cx = cx * sx + ox;
                cy = cy * sy + oy;
                dx = dx * sx + ox;
                dy = dy * sy + oy;
            }

            // Normalized UV coordinates for the atlas
            float u0 = q.s0 * tex->uScale;
            float v0 = q.t0 * tex->vScale;
            float u1 = q.s1 * tex->uScale;
            float v1 = q.t1 * tex->vScale;

            NV2AVertex v_tl = {{ax, ay}, {cr, cg, cb, ca}, {u0, v0}};
            NV2AVertex v_tr = {{bx, by}, {cr, cg, cb, ca}, {u1, v0}};
            NV2AVertex v_br = {{cx, cy}, {cr, cg, cb, ca}, {u1, v1}};
            NV2AVertex v_bl = {{dx, dy}, {cr, cg, cb, ca}, {u0, v1}};

            dstVerts[vertIndex++] = v_tl;
            dstVerts[vertIndex++] = v_tr;
            dstVerts[vertIndex++] = v_br;

            dstVerts[vertIndex++] = v_tl;
            dstVerts[vertIndex++] = v_br;
            dstVerts[vertIndex++] = v_bl;
        }
    }

    if (vertIndex > 0) {
        renderer->bindTexture(tex, true);
        renderer->setBlendMode(NV2ABlendMode::Blend);
        renderer->endDirectVertices(vertIndex);
    }
#else
    std::vector<NV2AVertex> verts;

    for (size_t li = 0; li < layoutLines.size(); ++li) {
        const auto &glyphs = layoutLines[li];
        if (glyphs.empty()) continue;

        float lineX = drawX;
        float lineY = drawY + static_cast<float>(li) * lineHeight + gen.ascent * glyphScale;

        for (const GlyphQuad &q : glyphs) {
            float qx0 = lineX + q.x0 * glyphScale;
            float qy0 = lineY + q.y0 * glyphScale;
            float qx1 = lineX + q.x1 * glyphScale;
            float qy1 = lineY + q.y1 * glyphScale;

            // Normalized UV coordinates for the atlas
            float u0 = q.s0 * tex->uScale;
            float v0 = q.t0 * tex->vScale;
            float u1 = q.s1 * tex->uScale;
            float v1 = q.t1 * tex->vScale;

            float ax = qx0, ay = qy0, bx = qx1, by = qy0, cx = qx1, cy = qy1, dx = qx0, dy = qy1;
            rot.apply(ax, ay);
            rot.apply(bx, by);
            rot.apply(cx, cy);
            rot.apply(dx, dy);

            NV2AVertex v_tl = {{ax, ay}, {cr, cg, cb, ca}, {u0, v0}};
            NV2AVertex v_tr = {{bx, by}, {cr, cg, cb, ca}, {u1, v0}};
            NV2AVertex v_br = {{cx, cy}, {cr, cg, cb, ca}, {u1, v1}};
            NV2AVertex v_bl = {{dx, dy}, {cr, cg, cb, ca}, {u0, v1}};

            // Triangle 1: TL, TR, BR
            verts.push_back(v_tl);
            verts.push_back(v_tr);
            verts.push_back(v_br);

            // Triangle 2: TL, BR, BL
            verts.push_back(v_tl);
            verts.push_back(v_br);
            verts.push_back(v_bl);
        }
    }

    if (!verts.empty()) {
        renderer->bindTexture(tex, true);
        renderer->setBlendMode(NV2ABlendMode::Blend);
        renderer->drawTriangles(verts.data(), verts.size());
    }
#endif
}
