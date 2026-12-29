#!/usr/bin/env python3
"""Compiles costume_ranking.hpp and checks which costume images are given up first."""

import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = """#include <cassert>
#include <runtime/costume_ranking.hpp>
using namespace CostumeRanking;
int main() {
    const size_t KiB = 1024;
    // bytes, idle frames, uses, slow to reload, hidden
    const Candidate base{256 * KiB, 100, 1, false, false};
    const auto first = [&](Candidate a, Candidate b) { return dropsBefore(a, b) && !dropsBefore(b, a); };

    assert(first({256 * KiB, 500, 1, false, false}, base)); // idle for longer
    assert(first({900 * KiB, 100, 1, false, false}, base)); // bigger
    assert(first(base, {256 * KiB, 100, 20, false, false})); // an animation keeps coming back to it
    assert(first(base, {256 * KiB, 100, 1, true, false}));   // slower to get back

    // A costume used often long ago counts for no more than any other.
    assert(first({256 * KiB, 5000, 1000, false, false}, base));

    // What a hidden sprite wears always outlives what nobody wears.
    assert(first({1 * KiB, 0, 1000, true, false}, {4096 * KiB, 9000, 0, false, true}));

    // Nothing overflows, and equal images don't come before each other.
    assert(first({size_t(1) << 31, 0xFFFFFFFFu, 0, false, false}, base));
    assert(!dropsBefore(base, base));
}
"""

with tempfile.TemporaryDirectory() as directory:
    work = pathlib.Path(directory)
    (work / "test.cpp").write_text(SOURCE)
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{ROOT / 'include'}",
                    str(work / "test.cpp"), "-o", str(work / "test")], check=True)
    subprocess.run([str(work / "test")], check=True)

print("PASS: unused costume images are dropped in order of how little they would be missed")
