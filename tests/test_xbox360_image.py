#!/usr/bin/env python3
"""Host image ownership and upload-failure checks for the production Xbox 360 backend."""
from __future__ import annotations

import pathlib
import re
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def main() -> int:
    img_x360_src = (ROOT / "source/renderers/xbox360/image_xbox360.cpp").read_text(encoding="utf-8")

    with tempfile.TemporaryDirectory(prefix="se-xbox-texint-") as tmp:
        work = pathlib.Path(tmp)
        (work / "xsdk").mkdir()
        (work / "nonstd").mkdir()
        (work / "runtime").mkdir()

        (work / "nonstd/expected.hpp").write_text(
            """#pragma once
#include <utility>
namespace nonstd {
template <class E> struct unexpected { E err; };
template <class E> unexpected<E> make_unexpected(E e) { return {std::move(e)}; }
template <class T, class E> struct expected {
    bool ok = true; T val{}; E err{};
    expected() = default;
    expected(const T &v) : ok(true), val(v) {}
    expected(T &&v) : ok(true), val(std::move(v)) {}
    expected(unexpected<E> u) : ok(false), err(std::move(u.err)) {}
    bool has_value() const { return ok; }
    explicit operator bool() const { return ok; }
    T &value() { return val; }
    const E &error() const { return err; }
};
template <class E> struct expected<void, E> {
    bool ok = true; E err{};
    expected() = default;
    expected(unexpected<E> u) : ok(false), err(std::move(u.err)) {}
    bool has_value() const { return ok; }
    explicit operator bool() const { return ok; }
    const E &error() const { return err; }
};
}
""",
            encoding="utf-8",
        )
        (work / "se_export.hpp").write_text("#pragma once\n#define SE_EXPORT\n", encoding="utf-8")
        (work / "types.hpp").write_text("#pragma once\n#include <cstdint>\n#include <memory>\n", encoding="utf-8")
        (work / "zip_archive.hpp").write_text("#pragma once\nclass ZipArchive {};\n", encoding="utf-8")
        (work / "xsdk/gpu.h").write_text("#pragma once\n#include <cstdint>\n#include \"texture.h\"\n", encoding="utf-8")
        (work / "xsdk/shader.h").write_text("#pragma once\n", encoding="utf-8")
        (work / "xsdk/texture.h").write_text("#pragma once\n#include <cstdint>\nenum { XSDK_TEXTURE_MAX_SIZE = 8192 };\n", encoding="utf-8")
        (work / "textured_quad_xbox360.hpp").write_text(
            """#pragma once
#include <image.hpp>
#include <xsdk/texture.h>
#include <stdexcept>
class TexturedQuadXbox360 {
    int w_ = 0, h_ = 0;
  public:
    static inline bool failNextAlloc = false;
    static inline size_t liveQuads = 0;
    static inline size_t renderCalls = 0;
    TexturedQuadXbox360(const ImageData &d, int, int, bool = false) : w_(d.width), h_(d.height) {
        if (failNextAlloc) {
            failNextAlloc = false;
            throw std::runtime_error("Simulated Xenos OOM");
        }
        ++liveQuads;
    }
    void setSmooth(bool) {}
    ~TexturedQuadXbox360() { if (liveQuads > 0) --liveQuads; }
    void render(const ImageRenderParams &, int, int, int, int) { ++renderCalls; }
    void renderRegion(const ImageRenderParams &, float, float, int, int, float, float, float, float) {}
    size_t gpuTextureBytes() const { return size_t(w_) * size_t(h_) * 4; }
};
""",
            encoding="utf-8",
        )
        (work / "log.hpp").write_text(
            "#pragma once\n#include <string>\nnamespace Log { inline void log(const std::string &) {} inline void logWarning(const std::string &) {} inline void logError(const std::string &) {} }\n",
            encoding="utf-8",
        )
        (work / "renderer.hpp").write_text(
            """#pragma once
class Renderer { public: bool hasFrameBegan = true; };
namespace Render {
inline Renderer r;
inline Renderer *getGlobalRenderer() { return &r; }
inline int getWidth() { return 1280; }
inline int getHeight() { return 720; }
}
""",
            encoding="utf-8",
        )
        # Lightweight Image base implementation matching production Image behavior for unit check
        (work / "image_base_stub.cpp").write_text(
            """#include <image.hpp>
#include <cstdlib>
#include <cstring>
Image::~Image() { freePixels(); }
void Image::discardColorData() {
    if (!imgData.pixels || imgData.width <= 0 || imgData.height <= 0) return;
    if (!isOpaque) {
        alpha8.resize(size_t(imgData.width) * size_t(imgData.height));
        for (int y = 0; y < imgData.height; ++y) {
            const uint8_t *row = static_cast<const uint8_t *>(imgData.pixels) + size_t(y) * imgData.pitch;
            for (int x = 0; x < imgData.width; ++x)
                alpha8[size_t(y) * imgData.width + x] = row[x * 4 + 3];
        }
    }
    freePixels();
}
bool Image::ensureColorData() { return imgData.pixels != nullptr; }
nonstd::expected<void, std::string> Image::init(std::string p, bool, bool, float s) {
    reloadInfo.path = p; reloadInfo.valid = false;
    imgData.width = 64; imgData.height = 64; imgData.pitch = 64 * 4; imgData.scale = s;
    imgData.pixels = malloc(64 * 64 * 4);
    uint8_t *px = static_cast<uint8_t *>(imgData.pixels);
    for (int i = 0; i < 64 * 64; ++i) {
        px[i * 4 + 0] = 12; px[i * 4 + 1] = 34; px[i * 4 + 2] = 56; px[i * 4 + 3] = (i % 2) ? 255 : 0;
    }
    return {};
}
nonstd::expected<void, std::string> Image::init(std::string p, ZipArchive *, bool h, float s) {
    return init(p, true, h, s);
}
int Image::getWidth() { return imgData.width; }
int Image::getHeight() { return imgData.height; }
float Image::getExactWidth() { return float(imgData.width); }
float Image::getExactHeight() { return float(imgData.height); }
ImageData Image::getPixels(ImageSubrect) { return imgData; }
""",
            encoding="utf-8",
        )
        (work / "image_xbox360_src.cpp").write_text(img_x360_src, encoding="utf-8")

        (work / "driver.cpp").write_text(r'''#include <cassert>
#include <stdexcept>
#include "image_xbox360.hpp"
#include <renderer.hpp>
int main() {
    assert(TexturedQuadXbox360::liveQuads == 0);
    {
        Image_Xbox360 image("costume.png", true, false, 1.0f);
        assert(!image.error && image.ensureColorData());
        assert(TexturedQuadXbox360::liveQuads == 1);
        ImageRenderParams params;
        params.opacity = 255;
        image.render(params);
        assert(TexturedQuadXbox360::renderCalls == 1);
        Render::r.hasFrameBegan = false;
        bool rejected = false;
        try { image.render(params); } catch (const std::logic_error &) { rejected = true; }
        assert(rejected);
        Render::r.hasFrameBegan = true;
    }
    assert(TexturedQuadXbox360::liveQuads == 0);
    {
        TexturedQuadXbox360::failNextAlloc = true;
        Image_Xbox360 image("retry.png", true, false, 1.0f);
        assert(image.error && TexturedQuadXbox360::liveQuads == 0);
        ImageRenderParams params;
        params.opacity = 255;
        image.render(params);
        assert(TexturedQuadXbox360::liveQuads == 1);
    }
    assert(TexturedQuadXbox360::liveQuads == 0);
    uint8_t pixels[] = {1,2,3,255,4,5,6,0};
    ImageData data;
    data.width=2; data.height=1; data.pitch=8; data.scale=1;
    data.format=IMAGE_FORMAT_RGBA32; data.pixels=pixels;
    {
        Image_Xbox360 image(data);
        const auto copy=image.getPixels();
        assert(copy.pixels != pixels && static_cast<uint8_t*>(copy.pixels)[0] == 1);
        pixels[0]=99;
        assert(static_cast<uint8_t*>(copy.pixels)[0] == 1);
    }
    TexturedQuadXbox360::failNextAlloc = true;
    bool rejected=false;
    try { Image_Xbox360 image(data); } catch (const std::runtime_error &) { rejected=true; }
    assert(rejected && TexturedQuadXbox360::liveQuads == 0);
    return 0;
}
''', encoding="utf-8")
        subprocess.run(["c++", "-std=c++17", "-O2", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                        "-I", str(work), "-I", str(ROOT / "include/renderers/xbox360"), "-I", str(ROOT / "include"),
                        str(work / "image_base_stub.cpp"), str(work / "image_xbox360_src.cpp"), str(work / "driver.cpp"),
                        "-o", str(work / "test_image")], check=True)
        subprocess.run([str(work / "test_image")], check=True)
    print("PASS: Xbox 360 image ownership, frame guard, upload failure/retry and destruction")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
