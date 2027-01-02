#include "renderer.hpp"
#include "utf8.hpp"
#include <cstdio>
#include <log.hpp>
#include <os.hpp>
#include <string>
#include <text.hpp>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#elif defined(__ANDROID__)
#include <android/asset_manager.h>
extern AAssetManager *g_assetManager;
#endif

#ifdef RENDERER_XBOX360
#include <text_xbox360.hpp>
#endif

#ifdef RENDERER_CITRO2D
#include <renderers/citro2d/text_c2d.hpp>
#endif
#ifdef RENDERER_SDL2
#include <renderers/sdl2/text_sdl2.hpp>
#endif
#ifdef RENDERER_XBOX
#include <renderers/xbox/text_xbox.hpp>
#endif
#ifdef RENDERER_SDL3
#include <renderers/sdl3/text_sdl3.hpp>
#endif
#ifdef RENDERER_SDL1
#include <renderers/sdl1/text_sdl1.hpp>
#endif
#ifdef RENDERER_OPENGL
#include <renderers/opengl/text_gl.hpp>
#endif
#ifdef RENDERER_GL2D
#include <renderers/gl2d/text_gl2d.hpp>
#endif
#ifdef RENDERER_PLAYDATE
#include <renderers/playdate/text_playdate.hpp>
#endif
#ifdef RENDERER_OPENGL_CORE
#include <renderers/opengl_core/text_gl_core.hpp>
#endif
#ifdef RENDERER_GX2
#include <renderers/gx2/text_gx2.hpp>
#endif
#ifdef RENDERER_GDI
#include <renderers/gdi/text_gdi.hpp>
#endif
#if defined(RENDERER_D3D9)
#include <renderers/d3d9/text_d3d9.hpp>
#endif
#ifdef RENDERER_METAL
#include <renderers/metal/text_metal.hpp>
#endif
#ifdef RENDERER_HEADLESS
#include <renderers/headless/text_headless.hpp>
#endif
#ifdef RENDERER_FLATLAND
#include <renderers/flatland/text_flatland.hpp>
#endif

TextObject::TextObject(std::string txt, double posX, double posY, std::string fontPath) {
    x = posX;
    y = posY;
    text = txt;
}

std::unique_ptr<TextObject> createTextObject(std::string txt, double posX, double posY, std::string fontPath) {
    switch (Render::currentRenderer) {
#ifdef RENDERER_XBOX360
    case Renderers::Xbox360:
        return std::make_unique<TextObjectXbox360>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_CITRO2D
    case Renderers::Citro2D:
        return std::make_unique<TextObjectC2D>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_SDL2
    case Renderers::SDL2:
        return std::make_unique<TextObjectSDL2>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_XBOX
    case Renderers::Xbox:
        return std::make_unique<TextObjectXbox>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_SDL3
    case Renderers::SDL3:
        return std::make_unique<TextObjectSDL3>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_SDL1
    case Renderers::SDL1:
        return std::make_unique<TextObjectSDL1>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_OPENGL
    case Renderers::OpenGL:
        return std::make_unique<TextObjectGL>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_GL2D
    case Renderers::GL2D:
        return std::make_unique<TextObjectGL2D>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_PLAYDATE
    case Renderers::Playdate:
        return std::make_unique<TextObjectPlaydate>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_OPENGL_CORE
    case Renderers::OpenGLCore:
        return std::make_unique<TextObjectGLCore>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_GX2
    case Renderers::GX2:
        return std::make_unique<TextObjectGX2>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_GDI
    case Renderers::GDI:
        return std::make_unique<TextObjectGDI>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_D3D9
    case Renderers::D3D9:
        return std::make_unique<TextObjectD3D9>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_METAL
    case Renderers::Metal:
        return std::make_unique<TextObjectMetal>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_HEADLESS
    case Renderers::Headless:
        return std::make_unique<TextObjectHeadless>(txt, posX, posY, fontPath);
#endif
#ifdef RENDERER_FLATLAND
    case Renderers::Flatland:
        return std::make_unique<TextObjectFlatland>(txt, posX, posY, fontPath);
#endif
    default: {
        Log::logCritical("You forgot to add this renderer to createTextObject :grin: :grin:", true);
        return nullptr;
    }
    }
}

std::string TextObject::wrap(int maxWidth) {
    const std::string text = getText();
    if (text.empty()) {
        return text;
    }

    std::string result;
    std::string currentLine;
    std::string currentWord;

    const auto breakLongLine = [&] {
        while (getStringSize(currentLine)[0] > maxWidth) {
            std::vector<size_t> boundaries;
            for (size_t i = 1; i < currentLine.size(); i++)
                if ((static_cast<unsigned char>(currentLine[i]) & 0xC0) != 0x80) boundaries.push_back(i);
            if (boundaries.empty()) return;

            size_t lo = 0, hi = boundaries.size() - 1;
            while (lo < hi) {
                const size_t mid = (lo + hi + 1) / 2;
                if (getStringSize(currentLine.substr(0, boundaries[mid]))[0] <= maxWidth) lo = mid;
                else hi = mid - 1;
            }
            size_t cut = getStringSize(currentLine.substr(0, boundaries[lo]))[0] <= maxWidth ? boundaries[lo] : boundaries[0];
            for (size_t i = cut; i > cut / 2 && i > 0; i--) {
                if (std::string(".-_/").find(currentLine[i - 1]) != std::string::npos) {
                    cut = i;
                    break;
                }
            }
            result += currentLine.substr(0, cut) + "\n";
            currentLine = currentLine.substr(cut);
        }
    };

    const auto addWord = [&] {
        const std::string line = currentLine.empty() ? currentWord : currentLine + " " + currentWord;

        if (getStringSize(line)[0] <= maxWidth) {
            currentLine = line;
        } else {
            if (!currentLine.empty()) {
                result += currentLine + "\n";
            }
            currentLine = currentWord;
            breakLongLine();
        }
        currentWord.clear();
    };

    for (char c : text) {
        if (c == '\n') {
            if (!currentWord.empty()) {
                currentLine += currentWord;
                currentWord.clear();
            }
            if (!currentLine.empty()) {
                result += currentLine + "\n";
                currentLine.clear();
            } else {
                result += "\n";
            }
        } else if (c == ' ') {
            if (!currentWord.empty()) addWord();
        } else {
            currentWord += c;
        }
    }

    if (!currentWord.empty()) addWord();

    if (!currentLine.empty()) {
        result += currentLine;
    }

    return result;
}

void TextObject::cleanupText() {
    if (Render::currentRenderer != Renderers::Headless && Render::currentRenderer != Renderers::Flatland)
        TextObjectBase::cleanupText();
}

static std::vector<unsigned char> readFontFile(const std::string &fullPath) {
#ifdef USE_BUNDLE
    const auto assets = Bundle::assets();
    auto entry = assets.find(fullPath);
    if (!entry) {
        Log::logError("Failed to open font file: " + fullPath);
        return {};
    }
    std::vector<unsigned char> buffer(entry->size());
    bundle_read_all(&entry->raw(), buffer.data(), buffer.size());
    return buffer;
#elif defined(__ANDROID__)
    AAsset *asset = AAssetManager_open(g_assetManager, fullPath.c_str(), AASSET_MODE_BUFFER);
    if (!asset) {
        Log::logError("Failed to open font file: " + fullPath);
        return {};
    }
    std::vector<unsigned char> buffer(AAsset_getLength(asset));
    AAsset_read(asset, buffer.data(), buffer.size());
    AAsset_close(asset);
    return buffer;
#else
    FILE *f = fopen(fullPath.c_str(), "rb");
    if (!f) {
        Log::logError("Failed to open font file: " + fullPath);
        return {};
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> buffer((size_t)size);
    if (fread(buffer.data(), 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        Log::logError("Failed to read font file: " + fullPath);
        return {};
    }
    fclose(f);
    return buffer;
#endif
}

static std::vector<std::string> splitByNewlines(const std::string &text) {
    std::vector<std::string> lines;
    std::string current;
    for (char c : text) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    lines.push_back(current);
    return lines;
}

TextObjectBase::TextObjectBase(std::string txt, double posX, double posY, std::string fontPath, float nominalSize)
    : TextObject(txt, posX, posY, fontPath), nominalPixelSize(nominalSize) {
    if (loadFont(fontPath)) {
        relayout();
    }
}

TextObjectBase::~TextObjectBase() = default;

bool TextObjectBase::loadFont(std::string fontPath) {
    if (fontPath.empty()) fontPath = "gfx/ingame/fonts/NotoSans-Medium";
    std::string fullPath = OS::getRomFSLocation() + fontPath + ".ttf";

    fontAtlas = FontManager::acquire(fullPath);
    if (!fontAtlas->isValid()) {
        auto buffer = readFontFile(fullPath);
        if (buffer.empty()) {
            if (fontPath != "gfx/ingame/fonts/NotoSans-Medium") {
                // Fallback to default font
                return loadFont("gfx/ingame/fonts/NotoSans-Medium");
            }
            return false;
        }
        if (!fontAtlas->loadFromMemory(std::move(buffer))) return false;
    }
    return true;
}

void TextObjectBase::relayout() {
    layoutLines.clear();
    layoutWidth = 0;
    layoutHeight = 0;
    glyphScale = 1.0f;

    if (!fontAtlas || !fontAtlas->isValid()) return;

    std::vector<std::string> rawLines = splitByNewlines(text);

    std::vector<std::vector<uint32_t>> codepointLines;
    codepointLines.reserve(rawLines.size());
    std::vector<uint32_t> allCodepoints;
    for (const auto &line : rawLines) {
        auto cps = utf8::decode(line);
        allCodepoints.insert(allCodepoints.end(), cps.begin(), cps.end());
        codepointLines.push_back(std::move(cps));
    }

    float requestedPixelSize = nominalPixelSize * scale;
    if (requestedPixelSize < 1.0f) requestedPixelSize = 1.0f;

    fontBucket = fontAtlas->pickBucket(requestedPixelSize, fontBucket);
    FontGeneration &gen = fontAtlas->ensureGeneration(fontBucket, allCodepoints);

    glyphScale = requestedPixelSize / (float)gen.pixelSize;
    const float lineHeightPx = gen.ascent - gen.descent + gen.lineGap;

    layoutLines.reserve(codepointLines.size());
    float maxWidth = 0;

    for (const auto &cps : codepointLines) {
        std::vector<GlyphQuad> glyphs;
        glyphs.reserve(cps.size());
        float penX = 0, penY = 0;

        for (uint32_t cp : cps) {
            GlyphQuad q;
            fontAtlas->getGlyphQuad(gen, cp, penX, penY, q);
            if (q.valid) glyphs.push_back(q);
        }

        if (penX > maxWidth) maxWidth = penX;
        layoutLines.push_back(std::move(glyphs));
    }

    layoutWidth = maxWidth * glyphScale;
    layoutHeight = lineHeightPx * (float)codepointLines.size() * glyphScale;
    layoutPackVersion = gen.packVersion;
}

FontGeneration &TextObjectBase::touchGeneration() {
    static const std::vector<uint32_t> empty;
    FontGeneration &gen = fontAtlas->ensureGeneration(fontBucket, empty);
    if (gen.packVersion != layoutPackVersion || (gen.retryPending && gen.retryFrames == 0)) {
        relayout();
        return fontAtlas->ensureGeneration(fontBucket, empty);
    }
    return gen;
}

void TextObjectBase::setText(std::string txt) {
    if (text == txt) return;
    text = txt;
    relayout();
}

void TextObjectBase::setScale(float scl) {
    if (scale == scl) return;
    scale = scl;
    relayout();
}

std::vector<float> TextObjectBase::getSize() {
    return {layoutWidth, layoutHeight};
}

std::vector<float> TextObjectBase::getStringSize(const std::string &txt) {
    const std::string oldText = text;
    text = txt;
    relayout();
    std::vector<float> size = getSize();
    text = oldText;
    relayout();
    return size;
}

void TextObjectBase::cleanupText() {
    FontManager::cleanup();
}
