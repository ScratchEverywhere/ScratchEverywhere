#!/usr/bin/env python3
"""Host integration test compiling production Image_Xbox360 + TextureManager + Compression."""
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

        (work / "driver.cpp").write_text(
            """#include <cassert>
#include <cstdio>
#include <memory>
#include "image_xbox360.hpp"
#include "runtime/texture_manager.hpp"

int main() {
    auto &mgr = se::globalTextureManager();
    mgr.resetAll();
    mgr.beginProject("x360-int");

    // 1. Default Legacy mode: releaseGpuResource & compressAndReleaseCpuPixels must be strict no-ops.
    Image_Xbox360 legacyImg("costume_legacy.png", true, false, 1.0f);
    assert(!legacyImg.error.has_value());
    assert(!legacyImg.releaseGpuResource());
    assert(!legacyImg.compressAndReleaseCpuPixels());
    assert(TexturedQuadXbox360::liveQuads == 1);

    // 2. Opt-in Xbox 360 Adaptive + Lossless compression lifecycle
    se::TextureManagerConfig cfg;
    cfg.policyMode = se::ResidencyPolicyMode::Adaptive;
    cfg.enableExperimentalXbox360 = true;
    cfg.enableLosslessCompression = true;
    cfg.gpuBudgetBytes = 64 * 1024;
    mgr.configure(cfg);

    {
        // Default 64 KiB minCompressBytes skips 16 KiB texture cleanly
        Image_Xbox360 smallImg("small_icon.png", true, false, 1.0f);
        assert(!smallImg.error.has_value());
        assert(mgr.telemetry().restoreCount == 0);
        assert(mgr.telemetry().totalRestoreWallUs == 0);
        assert(!smallImg.compressAndReleaseCpuPixels());
        assert(mgr.telemetry().compressSkippedSmall == 1);

        // Configure 4 KiB threshold to test full compressed lifecycle on 64x64 test image
        cfg.minCompressBytes = 4096;
        cfg.minCompressAccessCount = 1;
        mgr.configure(cfg);

        Image_Xbox360 img("hero_cartoon.png", true, false, 1.0f);
        assert(!img.error.has_value());
        assert(img.getGpuResidentBytes() == 64 * 64 * 4);
        assert(mgr.telemetry().gpuResidentBytes >= 16384);

        // GPU eviction releases TexturedQuad while keeping CPU pixels
        assert(img.releaseGpuResource());
        assert(img.getGpuResidentBytes() == 0);
        assert(TexturedQuadXbox360::liveQuads == 2); // legacyImg + smallImg remain

        // Lossless CPU compression frees raw pixels while preserving alpha8 and exact RGB restoration
        mgr.recordAccess("hero_cartoon.png", true);
        assert(img.compressAndReleaseCpuPixels());
        assert(!img.getPixels().pixels);
        assert(img.hasAlphaData());
        assert(img.getAlphaAt(0, 0) == 0 && img.getAlphaAt(1, 0) == 255);
        assert(mgr.hasCompressedBacking("hero_cartoon.png"));
        assert(mgr.telemetry().compressSuccesses == 1);

        // Color sensing / ensureColorData restores exact RGBA pixels losslessly
        assert(img.ensureColorData());
        uint8_t r = 0, g = 0, b = 0;
        img.getColorAt(3, 4, r, g, b);
        assert(r == 12 && g == 34 && b == 56);
        assert(mgr.telemetry().decompressCount == 1);
        assert(mgr.telemetry().totalRestoreWallUs == 0); // pure CPU color-sense did not forge GPU restore wall time

        // Re-evicting already-evicted GPU resource returns false cleanly (idempotent)
        assert(!img.releaseGpuResource());

        // Rendering after GPU eviction transparently restores GPU resource & logs non-overlapping restore telemetry
        ImageRenderParams p{};
        img.render(p);
        assert(img.getGpuResidentBytes() == 64 * 64 * 4);
        assert(TexturedQuadXbox360::renderCalls == 1);
        assert(mgr.telemetry().gpuOnlyRestores == 1);
        assert(mgr.telemetry().restoreDecodeUs == 0);

        // Evict GPU + compress again -> render restores via CompressedBacking without adding restoreDecodeUs!
        assert(img.releaseGpuResource());
        assert(img.compressAndReleaseCpuPixels());
        const uint64_t decUsBefore = mgr.telemetry().decodeUs;
        img.render(p);
        assert(mgr.telemetry().compressedRestores == 1);
        assert(mgr.telemetry().decompressCount == 2);
        assert(mgr.telemetry().decodeUs == decUsBefore); // no fake decode recorded

        // Simulated allocation failure updates allocationFailures & restoreFailures without inflating restoreCount
        const uint64_t okRestoresBeforeFail = mgr.telemetry().restoreCount;
        assert(img.releaseGpuResource());
        TexturedQuadXbox360::failNextAlloc = true;
        assert(!img.restoreGpuResource());
        assert(mgr.telemetry().allocationFailures == 1);
        assert(mgr.telemetry().restoreFailures == 1);
        assert(mgr.telemetry().restoreCount == okRestoresBeforeFail);
        assert(img.getGpuResidentBytes() == 0);
    }

    mgr.endProject();
    assert(TexturedQuadXbox360::liveQuads == 1);
    std::printf("PASS: Production Image_Xbox360 + TextureManager + Lossless Backing integration verified\\n");
    return 0;
}
""",
            encoding="utf-8",
        )

        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O2",
                "-DSE_SMART_TEXTURES=1",
                "-I",
                str(work),
                "-I",
                str(ROOT / "include/renderers/xbox360"),
                "-I",
                str(ROOT / "include"),
                str(work / "image_base_stub.cpp"),
                str(work / "image_xbox360_src.cpp"),
                str(ROOT / "source/runtime/texture_compression.cpp"),
                str(ROOT / "source/runtime/texture_manager.cpp"),
                str(work / "driver.cpp"),
                "-o",
                str(work / "test_texint"),
            ],
            check=True,
        )
        subprocess.run([str(work / "test_texint")], check=True)

        # Verify SE_SMART_TEXTURES=OFF compiles Image_Xbox360 cleanly without TextureManager
        (work / "driver_off.cpp").write_text(
            """#include <cassert>
#include "image_xbox360.hpp"
int main() {
    Image_Xbox360 img("legacy_off.png", true, false, 1.0f);
    assert(!img.error.has_value());
    assert(!img.releaseGpuResource());
    assert(!img.compressAndReleaseCpuPixels());
    assert(img.getGpuResidentBytes() == 64 * 64 * 4);
    assert(img.ensureColorData());
    return 0;
}
""",
            encoding="utf-8",
        )
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O2",
                "-I",
                str(work),
                "-I",
                str(ROOT / "include/renderers/xbox360"),
                "-I",
                str(ROOT / "include"),
                str(work / "image_base_stub.cpp"),
                str(work / "image_xbox360_src.cpp"),
                str(work / "driver_off.cpp"),
                "-o",
                str(work / "test_texint_off"),
            ],
            check=True,
        )
        subprocess.run([str(work / "test_texint_off")], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
