#!/usr/bin/env python3
"""Host tests and benchmarks for Phase D lossless CPU backing compression."""
from __future__ import annotations

import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

CPP_TEST = r"""
#include "runtime/texture_compression.hpp"
#include "runtime/texture_manager.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace se;

namespace {

std::vector<uint8_t> makeCartoonSprite(uint32_t w, uint32_t h, uint32_t pitch) {
    std::vector<uint8_t> buf(static_cast<size_t>(h) * pitch, 0xA5); // padded guard bytes
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t *row = buf.data() + static_cast<size_t>(y) * pitch;
        for (uint32_t x = 0; x < w; ++x) {
            if (x < w / 4 || x >= (3 * w) / 4 || y < h / 4 || y >= (3 * h) / 4) {
                row[x * 4 + 0] = 0;
                row[x * 4 + 1] = 0;
                row[x * 4 + 2] = 0;
                row[x * 4 + 3] = 0;
            } else {
                row[x * 4 + 0] = 255;
                row[x * 4 + 1] = 171;
                row[x * 4 + 2] = 25;
                row[x * 4 + 3] = 255;
            }
        }
    }
    return buf;
}

std::vector<uint8_t> makePatternedSprite(uint32_t w, uint32_t h) {
    // Repeating horizontal strips of subtle shading (where byte LZ77 beats 4-byte pixel RLE)
    std::vector<uint8_t> buf(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t shade = static_cast<uint8_t>((x * 7 + (y % 4) * 19) & 0xFF);
            const size_t idx = (static_cast<size_t>(y) * w + x) * 4;
            buf[idx + 0] = shade;
            buf[idx + 1] = static_cast<uint8_t>(shade ^ 0x15);
            buf[idx + 2] = static_cast<uint8_t>(255 - shade);
            buf[idx + 3] = 255;
        }
    }
    return buf;
}

std::vector<uint8_t> makeIncompressibleNoise(uint32_t w, uint32_t h) {
    std::vector<uint8_t> buf(static_cast<size_t>(w) * h * 4);
    uint32_t s = 0x12345678u;
    for (size_t i = 0; i < buf.size(); ++i) {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        buf[i] = static_cast<uint8_t>(s & 0xFFu);
    }
    return buf;
}

bool rowsEqual(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, uint32_t w, uint32_t h, uint32_t pitch) {
    for (uint32_t y = 0; y < h; ++y) {
        if (std::memcmp(a.data() + static_cast<size_t>(y) * pitch,
                        b.data() + static_cast<size_t>(y) * pitch,
                        static_cast<size_t>(w) * 4) != 0) {
            return false;
        }
    }
    return true;
}

} // namespace

int main() {
    // 1. Padded cartoon/SVG sprite exact lossless round trip (RLE path)
    {
        const uint32_t w = 256, h = 256, pitch = 256 * 4 + 16;
        const auto raw = makeCartoonSprite(w, h, pitch);
        CompressedTextureBlob blob;
        const auto cm = compressRgba32Lossless(raw.data(), w, h, pitch, 0.85, blob);
        assert(cm.accepted && !cm.rejectedIncompressible);
        assert(blob.codec == LosslessCodec::RleRgba32);
        assert(cm.compressedBytes * 10 < cm.rawBytes); // >10x ratio on cartoon Scratch sprite

        std::vector<uint8_t> restored;
        const auto dm = decompressRgba32Lossless(blob, restored);
        assert(dm.ok);
        assert(rowsEqual(raw, restored, w, h, pitch));
        std::printf("BENCH_CARTOON_256: raw=%zu comp=%zu ratio=%.2fx compUs=%llu decompUs=%llu peakTemp=%zu\n",
                    cm.rawBytes, cm.compressedBytes,
                    double(cm.rawBytes) / double(cm.compressedBytes),
                    static_cast<unsigned long long>(cm.durationUs),
                    static_cast<unsigned long long>(dm.durationUs),
                    cm.peakTempBytes);
    }

    // 2. Patterned sprite (LZ byte path)
    {
        const uint32_t w = 128, h = 128, pitch = w * 4;
        const auto raw = makePatternedSprite(w, h);
        CompressedTextureBlob blob;
        const auto cm = compressRgba32Lossless(raw.data(), w, h, pitch, 0.85, blob);
        assert(cm.accepted);
        assert(blob.codec == LosslessCodec::LzByte);
        std::vector<uint8_t> restored;
        const auto dm = decompressRgba32Lossless(blob, restored);
        assert(dm.ok && restored == raw);
        std::printf("BENCH_PATTERN_128: raw=%zu comp=%zu ratio=%.2fx compUs=%llu decompUs=%llu peakTemp=%zu\n",
                    cm.rawBytes, cm.compressedBytes,
                    double(cm.rawBytes) / double(cm.compressedBytes),
                    static_cast<unsigned long long>(cm.durationUs),
                    static_cast<unsigned long long>(dm.durationUs),
                    cm.peakTempBytes);
    }

    // 3. Incompressible noise rejected & flagged so TextureManager never re-attempts
    {
        const uint32_t w = 96, h = 96, pitch = w * 4;
        const auto noise = makeIncompressibleNoise(w, h);
        TextureManager mgr;
        TextureManagerConfig cfg;
        cfg.policyMode = ResidencyPolicyMode::Adaptive;
        cfg.enableLosslessCompression = true;
        cfg.minCompressBytes = 4096;
        cfg.minCompressAccessCount = 1;
        mgr.configure(cfg);
        mgr.beginProject("comp-test");
        mgr.registerAsset("noise.png", "Backdrop", AssetRole::Backdrop, AssetFormatKind::Raster);
        mgr.recordDecode("noise.png", w, h, 1.0f, noise.size(), 100);
        mgr.recordAccess("noise.png", true);

        assert(!mgr.compressAssetBacking("noise.png", noise.data(), w, h, pitch));
        assert(mgr.telemetry().compressAttempts == 1);
        assert(mgr.telemetry().compressSkippedIncompressible == 1);
        assert(!mgr.hasCompressedBacking("noise.png"));
        // Second call must bail immediately without re-attempting compression
        assert(!mgr.compressAssetBacking("noise.png", noise.data(), w, h, pitch));
        assert(mgr.telemetry().compressAttempts == 1);

        // Compressible sprite restore cycle
        const auto cartoon = makeCartoonSprite(128, 128, 128 * 4);
        mgr.registerAsset("cat.svg", "Cat", AssetRole::VisibleSpriteCurrent, AssetFormatKind::SVG);
        mgr.recordDecode("cat.svg", 128, 128, 1.0f, cartoon.size(), 900);
        assert(mgr.compressAssetBacking("cat.svg", cartoon.data(), 128, 128, 128 * 4));
        assert(mgr.hasCompressedBacking("cat.svg"));
        assert(mgr.telemetry().cpuCompressedBytes < cartoon.size() / 4);
        mgr.recordCpuEviction("cat.svg"); // release raw CPU bytes while preserving lossless compressed backing
        assert(mgr.telemetry().cpuDecodedBytes == noise.size());

        std::vector<uint8_t> restored;
        assert(mgr.restoreAssetBacking("cat.svg", restored));
        assert(restored == cartoon);
        assert(mgr.telemetry().decompressCount == 1);
    }

    std::printf("PASS: Lossless CPU backing compression round-trips, incompressible bailout, and benchmarks\n");
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="se-texcomp-") as tmp:
        work = pathlib.Path(tmp)
        driver = work / "driver.cpp"
        driver.write_text(CPP_TEST, encoding="utf-8")
        exe = work / "test_texcomp"
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O2",
                "-Wall",
                "-Wextra",
                "-I",
                str(ROOT / "include"),
                str(ROOT / "source/runtime/texture_compression.cpp"),
                str(ROOT / "source/runtime/texture_manager.cpp"),
                str(driver),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
