#!/usr/bin/env python3
"""Host contract tests for TextureBackend, SE_SMART_TEXTURES CMake options, and lifecycle safety."""
from __future__ import annotations

import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

CPP_CONTRACT_TEST = r"""
#include "runtime/texture_manager.hpp"

#include <cassert>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace se;

namespace {

struct FakeGpuTexture {
    std::string assetId;
    size_t bytes = 0;
    bool inFlight = false;
    bool gpuResident = false;
    bool cpuResident = false;
    int releaseCalls = 0;
};

class FakeTextureBackend final : public TextureBackend {
  public:
    PlatformMemoryStatus memStatus{true, 64u * 1024u * 1024u, 28u * 1024u * 1024u, 8u * 1024u * 1024u};
    std::unordered_map<std::string, FakeGpuTexture> assets;
    std::vector<std::string> deferredRetirementQueue;
    std::unordered_set<std::string> unsafeToReleaseIds;
    bool failNextRestore = false;
    int unloadCalls = 0;
    bool destroyedFlag = false;

    ~FakeTextureBackend() override { destroyedFlag = true; }

    const char *backendName() const override { return "fake-test"; }
    PlatformMemoryStatus queryPlatformMemory() const override { return memStatus; }

    size_t queryResidentBytes(const std::string &assetId) const override {
        auto it = assets.find(assetId);
        return (it != assets.end() && it->second.gpuResident) ? it->second.bytes : 0;
    }

    bool canReleaseGpuSafely(const std::string &assetId) const override {
        auto it = assets.find(assetId);
        if (it == assets.end() || !it->second.gpuResident) return false;
        if (it->second.inFlight) return false;
        if (unsafeToReleaseIds.count(assetId) != 0) return false;
        return true;
    }

    TextureBackendOpsResult releaseGpuResource(const std::string &assetId) override {
        TextureBackendOpsResult res{};
        if (!canReleaseGpuSafely(assetId)) {
            res.refusedUnsafe = true;
            return res;
        }
        auto &t = assets[assetId];
        // No double release
        assert(t.gpuResident);
        t.gpuResident = false;
        ++t.releaseCalls;
        deferredRetirementQueue.push_back(assetId);
        res.ok = true;
        res.bytesAffected = t.bytes;
        return res;
    }

    TextureBackendOpsResult reclaimCpuResource(const std::string &assetId, bool) override {
        TextureBackendOpsResult res{};
        auto it = assets.find(assetId);
        if (it == assets.end() || !it->second.cpuResident) return res;
        it->second.cpuResident = false;
        res.ok = true;
        res.bytesAffected = it->second.bytes;
        return res;
    }

    TextureBackendOpsResult restoreGpuResource(const std::string &assetId) override {
        TextureBackendOpsResult res{};
        auto it = assets.find(assetId);
        if (it == assets.end() || failNextRestore) {
            failNextRestore = false;
            return res;
        }
        it->second.gpuResident = true;
        res.ok = true;
        res.bytesAffected = it->second.bytes;
        return res;
    }

    void onProjectUnload() override {
        ++unloadCalls;
        // Deferred retirement queue safely outlives project map clear until next sync!
    }
};

void testOwnershipScopeAndNoStaleBackend() {
    auto &mgr = globalTextureManager();
    mgr.resetAll();
    {
        FakeTextureBackend backend;
        ScopedTextureBackend scope;
        scope.attach(&backend);
        assert(mgr.backend() == &backend);

        TextureManagerConfig cfg;
        cfg.policyMode = ResidencyPolicyMode::Adaptive;
        cfg.gpuBudgetBytes = 64 * 1024;
        mgr.configure(cfg);
        mgr.beginProject("scope-proj");

        backend.assets["a.png"] = {"a.png", 48 * 1024, false, true, true, 0};
        mgr.registerAsset("a.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0);
        mgr.recordDecode("a.png", 64, 64, 1.0f, 48 * 1024, 200);
        mgr.recordGpuUpload("a.png", 48 * 1024, 100);

        backend.assets["b.png"] = {"b.png", 48 * 1024, false, true, true, 0};
        mgr.registerAsset("b.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 1);
        mgr.advanceTick();
        mgr.recordDecode("b.png", 64, 64, 1.0f, 48 * 1024, 200);
        mgr.recordGpuUpload("b.png", 48 * 1024, 100);

        // Enforce via backend detaches old unpinned a.png onto deferred retirement queue cleanly
        const size_t ev = mgr.enforceBackendBudgets("b.png");
        assert(ev == 1);
        assert(!backend.assets["a.png"].gpuResident);
        assert(backend.assets["a.png"].releaseCalls == 1);
        assert(backend.deferredRetirementQueue.size() == 1);
        assert(mgr.telemetry().gpuResidentBytes == 48 * 1024);

        // Second sweep must never double-release already evicted resource
        assert(mgr.enforceBackendBudgets("b.png") == 0);
        assert(backend.assets["a.png"].releaseCalls == 1);

        // Project unload notifies backend & preserves deferred retirement queue
        cfg.enablePreload = true;
        cfg.enableSpeculativePreload = true;
        mgr.configure(cfg);
        mgr.enqueuePreload("c.png", PreloadPriorityTier::LikelyNextSequential, "S", 32 * 1024, true);
        assert(mgr.pendingPreloadCount() == 1);
        const int unloadsBefore = backend.unloadCalls;
        mgr.endProject();
        assert(backend.unloadCalls == unloadsBefore + 1);
        assert(mgr.pendingPreloadCount() == 0);
        assert(backend.deferredRetirementQueue.size() == 1);
    }
    // Scope destruction cleanly detached backend; mgr must not retain dangling pointer
    assert(mgr.backend() == nullptr);
    assert(mgr.enforceBackendBudgets("") == 0);
}

void testUnsafeRefusalAndFailureInvariants() {
    TextureManager mgr;
    FakeTextureBackend backend;
    mgr.setBackend(&backend);

    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.gpuBudgetBytes = 64 * 1024;
    mgr.configure(cfg);
    mgr.beginProject("refusal-proj");

    backend.assets["inflight.png"] = {"inflight.png", 48 * 1024, true, true, false, 0};
    backend.assets["safe.png"] = {"safe.png", 48 * 1024, false, true, false, 0};
    mgr.registerAsset("inflight.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0);
    mgr.recordGpuUpload("inflight.png", 48 * 1024, 100);
    mgr.advanceTick();
    mgr.registerAsset("safe.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 1);
    mgr.recordGpuUpload("safe.png", 48 * 1024, 100);

    // Budget exceeded (96 > 64 KiB). inflight.png has lowest tick/score (older),
    // MUST refuse cleanly and evict safe.png instead or stop cleanly without hanging.
    backend.unsafeToReleaseIds.insert("inflight.png");
    const size_t ev = mgr.enforceBackendBudgets("");
    assert(ev == 1);
    assert(backend.assets["inflight.png"].gpuResident);
    assert(!backend.assets["safe.png"].gpuResident);
    assert(mgr.telemetry().backendReleaseRefusals >= 1);
    assert(mgr.telemetry().gpuResidentBytes == 48 * 1024);

    // Failed backend restoration leaves accounting intact and records failure cleanly
    backend.failNextRestore = true;
    const auto restored = backend.restoreGpuResource("safe.png");
    assert(!restored.ok);
    mgr.recordAllocationFailure();
    mgr.recordRestoreEvent("safe.png", RestorePathKind::SourceDecode, false, 250);
    assert(mgr.telemetry().allocationFailures == 1);
    assert(mgr.telemetry().restoreFailures == 1);
    assert(mgr.telemetry().gpuResidentBytes == 48 * 1024);

    // Low platform physical headroom triggers safe unpinned reclaim
    backend.assets["safe.png"].gpuResident = true;
    mgr.recordGpuUpload("safe.png", 48 * 1024, 50);
    backend.memStatus.availableBytes = 4u * 1024u * 1024u; // below 8 MiB headroom
    cfg.gpuBudgetBytes = 512 * 1024;
    mgr.configure(cfg);
    backend.unsafeToReleaseIds.clear();
    backend.assets["inflight.png"].inFlight = false;
    const size_t hEv = mgr.enforceBackendBudgets("");
    assert(hEv >= 1);
    assert(mgr.telemetry().headroomFallbacks == 1);

    mgr.clearBackend(&backend);
}

void testLegacyRuntimeAndHopperPreloadGuard() {
    TextureManager mgr;
    FakeTextureBackend backend;
    mgr.setBackend(&backend);

    // 1. Runtime Legacy mode under SE_SMART_TEXTURES=ON never evicts via backend
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Legacy;
    cfg.gpuBudgetBytes = 1024;
    mgr.configure(cfg);
    mgr.beginProject("legacy-runtime");
    backend.assets["keep.png"] = {"keep.png", 64 * 1024, false, true, false, 0};
    mgr.registerAsset("keep.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0);
    mgr.recordGpuUpload("keep.png", 64 * 1024, 100);
    assert(mgr.enforceBackendBudgets("") == 0);
    assert(backend.assets["keep.png"].gpuResident);

    // 2. Hopper regression guard: unknown-size speculative preload is suppressed when
    // pinned residency already meets/exceeds gpuBudgetBytes
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.gpuBudgetBytes = 128 * 1024;
    cfg.enablePreload = true;
    cfg.enableSpeculativePreload = true;
    cfg.maxPreloadGpuFraction = 0.60;
    mgr.configure(cfg);
    mgr.beginProject("hopper-guard");

    mgr.registerAsset("pin.png", "Hero", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 0);
    mgr.recordGpuUpload("pin.png", 160 * 1024, 100);
    mgr.setPinFlags("pin.png", TEXTURE_PIN_ACTIVE_DISPLAY, true);

    mgr.registerAsset("next_alt.png", "Hero", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 1);
    mgr.enqueuePreload("next_alt.png", PreloadPriorityTier::LikelyNextSequential, "Hero", 0, true);
    int loaderCalls = 0;
    const size_t loaded = mgr.runPreloadStep([&](const PreloadRequest &) {
        ++loaderCalls;
        return true;
    });
    assert(loaded == 0 && loaderCalls == 0);
    mgr.clearBackend(&backend);
}

} // namespace

int main() {
    testOwnershipScopeAndNoStaleBackend();
    testUnsafeRefusalAndFailureInvariants();
    testLegacyRuntimeAndHopperPreloadGuard();
    std::printf("PASS: TextureBackend contract, ownership/refusal invariants, Legacy mode, and Hopper preload guard\n");
    return 0;
}
"""


def run_cmake_check(tmp: pathlib.Path, name: str, args: list[str], expect_ok: bool = True) -> subprocess.CompletedProcess[str]:
    bdir = tmp / name
    proc = subprocess.run(
        ["cmake", "-S", str(ROOT), "-B", str(bdir), *args],
        text=True,
        capture_output=True,
    )
    if expect_ok and proc.returncode != 0:
        raise AssertionError(f"CMake case {name} failed unexpectedly:\n{proc.stdout}\n{proc.stderr}")
    if not expect_ok and proc.returncode == 0:
        raise AssertionError(f"CMake case {name} succeeded unexpectedly when failure was expected")
    return proc


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="se-tex-contract-") as tmp_str:
        tmp = pathlib.Path(tmp_str)
        driver = tmp / "contract_driver.cpp"
        driver.write_text(CPP_CONTRACT_TEST, encoding="utf-8")
        exe = tmp / "test_contract"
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

        # CMake configuration tests (fast CMake option + source-exclusion validation!)
        # 1. Host headless with SE_SMART_TEXTURES=OFF (default) and ON
        base_flags = [
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
            "-DSE_PLATFORM=pc",
            "-DSE_RENDERER=headless",
            "-DSE_WINDOWING=headless",
            "-DSE_AUDIO=OFF",
            "-DSE_DOWNLOAD=OFF",
            "-DSE_CLOUDVARS=OFF",
            "-DSE_JIT=OFF",
        ]
        run_cmake_check(tmp, "headless-default-off", base_flags)
        cache_off = (tmp / "headless-default-off/CMakeCache.txt").read_text(encoding="utf-8")
        cc_off = (tmp / "headless-default-off/compile_commands.json").read_text(encoding="utf-8")
        assert "SE_SMART_TEXTURES:BOOL=OFF" in cache_off
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG:BOOL=ON" not in cache_off
        assert "texture_manager.cpp" not in cc_off
        assert "texture_compression.cpp" not in cc_off
        assert "SE_SMART_TEXTURES" not in cc_off

        run_cmake_check(tmp, "headless-smart-on", base_flags + ["-DSE_SMART_TEXTURES=ON"])
        cache_on = (tmp / "headless-smart-on/CMakeCache.txt").read_text(encoding="utf-8")
        cc_on = (tmp / "headless-smart-on/compile_commands.json").read_text(encoding="utf-8")
        assert "SE_SMART_TEXTURES:BOOL=ON" in cache_on
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG:BOOL=OFF" in cache_on
        assert "texture_manager.cpp" in cc_on
        assert "texture_compression.cpp" in cc_on
        assert "SE_SMART_TEXTURES=1" in cc_on
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG" not in cc_on

        # 2. Legacy debug flag without SE_SMART_TEXTURES=ON keeps debug config OFF, and ON+ON enables it
        gate = run_cmake_check(
            tmp,
            "legacy-dbg-gate",
            base_flags + ["-DSE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG=ON"],
        )
        cache_gate = (tmp / "legacy-dbg-gate/CMakeCache.txt").read_text(encoding="utf-8")
        cc_gate = (tmp / "legacy-dbg-gate/compile_commands.json").read_text(encoding="utf-8")
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG:BOOL=ON" not in cache_gate
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG" not in cc_gate
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG requires SE_SMART_TEXTURES=ON" in (gate.stderr + gate.stdout)

        run_cmake_check(
            tmp,
            "smart-plus-dbg",
            base_flags + ["-DSE_SMART_TEXTURES=ON", "-DSE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG=ON"],
        )
        cc_dbg = (tmp / "smart-plus-dbg/compile_commands.json").read_text(encoding="utf-8")
        assert "SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG=1" in cc_dbg

        # 3. Unsupported backend with SE_SMART_TEXTURES=ON rejects cleanly
        bad = run_cmake_check(
            tmp,
            "unsupported-backend",
            ["-DSE_PLATFORM=pc", "-DSE_RENDERER=opengl", "-DSE_WINDOWING=sdl2", "-DSE_AUDIO=OFF", "-DSE_DOWNLOAD=OFF", "-DSE_CLOUDVARS=OFF", "-DSE_JIT=OFF", "-DSE_SMART_TEXTURES=ON"],
            expect_ok=False,
        )
        assert "SE_SMART_TEXTURES=ON is not supported" in (bad.stderr + bad.stdout)

        print("PASS: CMake SE_SMART_TEXTURES option matrix (default OFF, ON supported, legacy gate, unsupported backend rejection)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
