#include "text_xbox.hpp"
#include "renderer_xbox.hpp"
#include "xgu.h"
#include "swizzle.h"
#include <new>
#ifdef XODK
#include <xodk/debug/output.hpp>
#endif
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

    static bool reportedFailure = false;
#ifdef XODK
    try {
#endif
        // Keep cached text alive until a completely initialized replacement exists.
        // On 64 MiB consoles the original 16-bit format remains the default.
        const auto allocate = [&](uint32_t format) {
            auto *candidate = renderer->createTexture(gen.atlasWidth, gen.atlasHeight, format, true);
            if (!candidate) {
                Scratch::freeUnusedCostumeImages();
                candidate = renderer->createTexture(gen.atlasWidth, gen.atlasHeight, format, true);
            }
            return candidate;
        };
        if (OS::isEnhancedPlatform()) tex = allocate(XGU_TEXTURE_FORMAT_A8B8G8R8_SWIZZLED);
        if (!tex) tex = allocate(XGU_TEXTURE_FORMAT_A4R4G4B4_SWIZZLED);
        if (tex) {
            // Fresh storage has no GPU readers. Avoid both the full-size conversion
            // vector and updateTexture's staging buffer, preserving the same pixels.
            if (swizzle_font_alpha(gen.pixels.data(), gen.atlasWidth, gen.atlasHeight,
                                   tex->data, tex->dataWidth, tex->dataHeight, tex->bytesPerPixel)) {
                renderer->commitTextureUpload(tex);
                Renderer_Xbox *r = renderer;
                // Install ownership before publishing; an allocation failure here
                // must leave the previous texture and its callback intact.
                std::function<void(void *)> destroy = [r](void *handle) {
                    if (r && handle) {
                        auto *t = static_cast<NV2ATexture *>(handle);
                        r->destroyTexture(t);
                    }
                };
                if (oldTex) renderer->destroyTexture(oldTex);
                gen.destroyBackendHandle.swap(destroy);
                gen.backendHandle = tex;
                gen.dirty = false;
                reportedFailure = false;
                return;
            }
            renderer->destroyTexture(tex);
        }
#ifdef XODK
    } catch (const std::bad_alloc &) {
        if (tex) renderer->destroyTexture(tex);
    }
#endif
    // Leave dirty set so this upload retries when memory becomes available.
    if (!reportedFailure) {
        reportedFailure = true;
#ifdef XODK
        xodk::debug::output::Print("<WARN> Font atlas upload: out of memory; retaining cached text and retrying\n");
#else
        Log::logWarning("Font atlas upload failed; retaining cached text and retrying");
#endif
    }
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
    // An old texture from before atlas growth has incompatible UV coordinates.
    // Preserve it for ownership/cleanup, but do not render it with the new layout.
    auto *uploaded = static_cast<NV2ATexture *>(gen.backendHandle);
    if (!uploaded || uploaded->texWidth != gen.atlasWidth || uploaded->texHeight != gen.atlasHeight) {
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
