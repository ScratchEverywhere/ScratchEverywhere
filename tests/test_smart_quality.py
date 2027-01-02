#!/usr/bin/env python3
"""Check how the "Smart" texture quality picks a level from free memory."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = '''#include <cassert>
#include <runtime/smart_quality.hpp>
using namespace SmartQuality;
constexpr size_t MiB = 1024 * 1024;
int main() {
    const LowMark ratio{0.85f, 0}, floor{0.85f, 4 * MiB};
#ifdef __XBOX__
    // 64 MiB console, 512x512 image: 2 MiB at High, 1 MiB at Medium, over an 8 MiB reserve.
    const auto level = [&](size_t available) { return pick(512, 512, {available, 64 * MiB}, ratio, Low); };
    assert(level(18 * MiB) == High);
    assert(level(18 * MiB - 1) == Medium);
    assert(level(9 * MiB) == Medium);
    assert(level(9 * MiB - 1) == Low);
#else
    // The reserve is capped, however much memory a PC has.
    const size_t pc = size_t(16384) * MiB;
    assert(pick(2048, 2048, {200 * MiB, pc}, ratio, Medium) == High);
    assert(pick(2048, 2048, {150 * MiB, pc}, ratio, Medium) == Medium);
    assert(pick(64, 64, {150 * MiB, pc}, ratio, Medium) == High); // small images keep full quality for longer

    // Platforms with a fixed floor use that, and the fuller of two pools decides.
    assert(pick(512, 512, {30 * MiB, 64 * MiB}, {}, floor, Medium) == High);
    assert(pick(512, 512, {30 * MiB, 64 * MiB}, {6 * MiB, 32 * MiB}, floor, Medium) == Medium);

    // With nothing free, it stops at the lowest level the renderer gains from.
    for (Level lowest : {Low, Medium, High})
        assert(pick(512, 512, {0, 64 * MiB}, floor, lowest) == lowest);
#endif
}
'''

with tempfile.TemporaryDirectory(prefix="smart-quality-") as directory:
    work = pathlib.Path(directory)
    (work / "test.cpp").write_text(SOURCE)
    for flags in ([], ["-D__XBOX__"]):
        subprocess.run(["c++", "-std=c++17", *flags, f"-I{ROOT / 'include'}",
                        str(work / "test.cpp"), "-o", str(work / "test")], check=True)
        subprocess.run([str(work / "test")], check=True)
print("PASS: Smart quality follows free memory and stays within what the renderer supports")
