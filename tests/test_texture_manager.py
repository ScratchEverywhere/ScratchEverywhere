#!/usr/bin/env python3
"""Host unit tests and deterministic policy benchmarks for TextureManager (Phases A & B)."""
from __future__ import annotations

import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

CPP_TEST = r"""
#include "runtime/texture_manager.hpp"

#include <cassert>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

using namespace se;

namespace {

struct SimResult {
    uint64_t hits = 0;
    uint64_t misses = 0;
    uint64_t evictions = 0;
    uint64_t uploadedBytes = 0;
    uint64_t restoreCostUs = 0;
};

struct SimAsset {
    std::string id;
    AssetRole role;
    size_t bytes;
    uint64_t restoreUs;
};

SimResult runWorkload(ResidencyPolicyMode mode,
                      size_t budgetBytes,
                      const std::vector<SimAsset> &catalog,
                      const std::vector<size_t> &sequence,
                      int sceneBreakStep = -1,
                      size_t sceneNewBackdropIdx = 0) {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = mode;
    cfg.gpuBudgetBytes = budgetBytes;
    cfg.maxEvictionScan = 0; // exact scoring for deterministic comparison
    mgr.configure(cfg);
    mgr.beginProject("sim-proj");

    for (size_t i = 0; i < catalog.size(); ++i) {
        mgr.registerAsset(catalog[i].id, "sprite", catalog[i].role, AssetFormatKind::Raster, static_cast<uint32_t>(i));
    }

    std::unordered_map<std::string, bool> gpuResident;
    auto evictGpu = [&](const std::string &id, TextureAssetEntry &) {
        gpuResident[id] = false;
    };

    uint64_t totalRestoreUs = 0;
    for (int step = 0; step < static_cast<int>(sequence.size()); ++step) {
        if (sceneBreakStep >= 0 && step == sceneBreakStep) {
            mgr.onSceneTransition(catalog[sceneNewBackdropIdx].id);
        }
        const size_t idx = sequence[static_cast<size_t>(step)];
        mgr.advanceTick();
        const auto &a = catalog[idx];
        const bool hit = gpuResident[a.id];
        mgr.recordAccess(a.id, hit);
        if (!hit) {
            totalRestoreUs += a.restoreUs;
            mgr.ensureGpuHeadroom(a.bytes, evictGpu, a.id);
            mgr.recordDecode(a.id, 64, 64, 1.0f, a.bytes, a.restoreUs / 2);
            mgr.recordGpuUpload(a.id, a.bytes, a.restoreUs / 2);
            gpuResident[a.id] = true;
            mgr.enforceBudgets(evictGpu, nullptr, a.id);
        }
    }

    const auto &t = mgr.telemetry();
    return {t.cacheHits, t.cacheMisses, t.evictionsGpu, t.uploadedBytes, totalRestoreUs};
}

void testInventoryPinsAndDuplicates() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.gpuBudgetBytes = 200 * 1024;
    mgr.configure(cfg);

    mgr.beginProject("projA");
    mgr.registerAsset("shared.png", "SpriteA", AssetRole::HiddenSpriteCurrent, AssetFormatKind::Raster, 0, true);
    mgr.registerAsset("shared.png", "Stage", AssetRole::Backdrop, AssetFormatKind::Raster, 1, true);
    mgr.registerAsset("cold.png", "SpriteB", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0, true);

    const auto *shared = mgr.findAsset("shared.png");
    assert(shared != nullptr);
    assert(shared->refCount == 2);
    assert(shared->role == AssetRole::Backdrop); // Higher-priority role kept

    mgr.recordDecode("shared.png", 128, 128, 1.0f, 100 * 1024, 800);
    mgr.recordGpuUpload("shared.png", 120 * 1024, 400);
    mgr.setPinFlags("shared.png", TEXTURE_PIN_ACTIVE_DISPLAY, true);

    mgr.advanceTick(10);
    mgr.recordDecode("cold.png", 128, 128, 1.0f, 100 * 1024, 500);
    mgr.recordGpuUpload("cold.png", 120 * 1024, 300);

    // Budget exceeded (240 KiB > 200 KiB): only unpinned cold.png can be evicted.
    size_t evicted = mgr.enforceBudgets([](const std::string &id, TextureAssetEntry &) {
        assert(id == "cold.png");
    });
    assert(evicted == 1);
    assert(mgr.telemetry().gpuResidentBytes == 120 * 1024);
    assert(mgr.telemetry().gpuResidentCount == 1);
    assert(mgr.telemetry().peakGpuResidentBytes == 240 * 1024);

    // When all remaining resident assets are pinned, budget enforcement returns 0 cleanly without deadlock.
    assert(mgr.enforceBudgets([](const std::string &, TextureAssetEntry &) { assert(false); }) == 0);
    assert(!mgr.reclaimGpuForAllocation(64 * 1024, [](const std::string &, TextureAssetEntry &) { assert(false); }));

    // Project transition resets active inventory & resident bytes cleanly while preserving peak telemetry.
    const size_t peakBefore = mgr.telemetry().peakGpuResidentBytes;
    mgr.beginProject("projB");
    assert(mgr.findAsset("shared.png") == nullptr);
    assert(mgr.telemetry().gpuResidentBytes == 0);
    assert(mgr.telemetry().discoveredAssets == 0);
    assert(mgr.telemetry().peakGpuResidentBytes == peakBefore);

    // Duplicate unref cleanup check
    mgr.registerAsset("dup.png", "S1", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 0, true);
    mgr.registerAsset("dup.png", "S2", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 0, true);
    mgr.unregisterAssetRef("dup.png");
    assert(mgr.findAsset("dup.png") != nullptr);
    mgr.unregisterAssetRef("dup.png");
    assert(mgr.findAsset("dup.png") == nullptr);
}

void testLegacyModeNeverEvicts() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Legacy;
    cfg.gpuBudgetBytes = 1024;
    mgr.configure(cfg);
    mgr.beginProject("legacy");
    mgr.recordDecode("a.png", 32, 32, 1.0f, 4096, 100);
    mgr.recordGpuUpload("a.png", 4096, 50);
    size_t ev = mgr.enforceBudgets([](const std::string &, TextureAssetEntry &) { assert(false); });
    assert(ev == 0);
    assert(mgr.telemetry().gpuResidentBytes == 4096);
}

void testBoundedScanAndLargeProject() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.gpuBudgetBytes = 500 * 1024;
    cfg.maxEvictionScan = 16;
    mgr.configure(cfg);
    mgr.beginProject("large-project");

    for (int i = 0; i < 400; ++i) {
        const std::string id = "costume_" + std::to_string(i) + ".svg";
        mgr.registerAsset(id, "Hero", AssetRole::SpriteAlternate, AssetFormatKind::SVG, static_cast<uint32_t>(i));
        mgr.advanceTick();
        mgr.recordAccess(id, false);
        mgr.recordDecode(id, 64, 64, 1.0f, 16 * 1024, 400);
        mgr.recordGpuUpload(id, 16 * 1024, 150);
        mgr.enforceBudgets([](const std::string &, TextureAssetEntry &) {}, nullptr, id);
    }
    assert(mgr.telemetry().gpuResidentBytes <= cfg.gpuBudgetBytes);
    assert(mgr.telemetry().evictionsGpu >= 368);
}

void testBenchmarksAdaptiveVsLru() {
    // Benchmark 1 (Adaptive advantage): repeated hot costume + expensive backdrop vs cold streaming sprites
    std::vector<SimAsset> cat1{
        {"backdrop.svg", AssetRole::Backdrop, 100 * 1024, 5000},
        {"hero_idle.png", AssetRole::VisibleSpriteCurrent, 50 * 1024, 1200},
        {"hero_run1.png", AssetRole::SpriteAlternate, 50 * 1024, 1200},
        {"cold1.png", AssetRole::HiddenSpriteCurrent, 100 * 1024, 200},
        {"cold2.png", AssetRole::HiddenSpriteCurrent, 100 * 1024, 200},
        {"cold3.png", AssetRole::HiddenSpriteCurrent, 100 * 1024, 200},
    };
    std::vector<size_t> seq1;
    for (int cycle = 0; cycle < 15; ++cycle) {
        for (int k = 0; k < 4; ++k) {
            seq1.push_back(0); // backdrop
            seq1.push_back(1); // hero_idle
            seq1.push_back(2); // hero_run1
        }
        // Cold scan pushes out hot/backdrop under pure LRU!
        seq1.push_back(3 + (cycle % 3));
        seq1.push_back(3 + ((cycle + 1) % 3));
    }
    const auto lru1 = runWorkload(ResidencyPolicyMode::LRU, 220 * 1024, cat1, seq1);
    const auto adp1 = runWorkload(ResidencyPolicyMode::Adaptive, 220 * 1024, cat1, seq1);
    std::printf("BENCH1 (Mixed Hot+Backdrop+ColdScan): LRU(hits=%llu misses=%llu restoreUs=%llu) Adaptive(hits=%llu misses=%llu restoreUs=%llu)\n",
                static_cast<unsigned long long>(lru1.hits), static_cast<unsigned long long>(lru1.misses), static_cast<unsigned long long>(lru1.restoreCostUs),
                static_cast<unsigned long long>(adp1.hits), static_cast<unsigned long long>(adp1.misses), static_cast<unsigned long long>(adp1.restoreCostUs));
    assert(adp1.hits > lru1.hits);
    assert(adp1.restoreCostUs < lru1.restoreCostUs);

    // Benchmark 2A (PhaseShift WITH explicit scene transition signal at step 12):
    // Corrected Adaptive decays stale intro weights and matches LRU's tight-loop retention!
    std::vector<SimAsset> cat2{
        {"intro_expensive_1.svg", AssetRole::Backdrop, 90 * 1024, 40000},
        {"intro_expensive_2.svg", AssetRole::Backdrop, 90 * 1024, 40000},
        {"loop_a.png", AssetRole::SpriteAlternate, 60 * 1024, 150},
        {"loop_b.png", AssetRole::SpriteAlternate, 60 * 1024, 150},
        {"loop_c.png", AssetRole::SpriteAlternate, 60 * 1024, 150},
    };
    std::vector<size_t> seq2;
    for (int i = 0; i < 6; ++i) {
        seq2.push_back(0);
        seq2.push_back(1);
    }
    for (int i = 0; i < 40; ++i) {
        seq2.push_back(2);
        seq2.push_back(3);
        seq2.push_back(4);
    }
    const auto lru2 = runWorkload(ResidencyPolicyMode::LRU, 180 * 1024, cat2, seq2);
    const auto adp2Scene = runWorkload(ResidencyPolicyMode::Adaptive, 180 * 1024, cat2, seq2, 12, 2);
    const auto adp2Idle = runWorkload(ResidencyPolicyMode::Adaptive, 180 * 1024, cat2, seq2);
    std::printf("BENCH2 (PhaseShift Intro->Loop): LRU(hits=%llu misses=%llu) Adaptive+SceneDecay(hits=%llu misses=%llu) Adaptive+IdleFadeOnly(hits=%llu misses=%llu)\n",
                static_cast<unsigned long long>(lru2.hits), static_cast<unsigned long long>(lru2.misses),
                static_cast<unsigned long long>(adp2Scene.hits), static_cast<unsigned long long>(adp2Scene.misses),
                static_cast<unsigned long long>(adp2Idle.hits), static_cast<unsigned long long>(adp2Idle.misses));
    assert(adp2Scene.hits >= 120 && adp2Scene.misses <= 12);
    assert(adp2Idle.hits > 10 && adp2Idle.hits >= 60); // Idle fade self-corrects even without backdrop switch!

    // Benchmark 3: Working-set expansion -> contraction without scene break
    std::vector<SimAsset> cat3{
        {"bg.png", AssetRole::Backdrop, 64 * 1024, 2500},
        {"a.png", AssetRole::VisibleSpriteCurrent, 32 * 1024, 300},
        {"b.png", AssetRole::VisibleSpriteCurrent, 32 * 1024, 300},
        {"c.png", AssetRole::SpriteAlternate, 64 * 1024, 300},
        {"d.png", AssetRole::SpriteAlternate, 64 * 1024, 300},
        {"e.png", AssetRole::SpriteAlternate, 64 * 1024, 300},
    };
    std::vector<size_t> seq3;
    for (int i = 0; i < 20; ++i) { seq3.push_back(0); seq3.push_back(1); seq3.push_back(2); }
    for (int i = 0; i < 6; ++i)  { seq3.push_back(3); seq3.push_back(4); seq3.push_back(5); }
    for (int i = 0; i < 20; ++i) { seq3.push_back(0); seq3.push_back(1); seq3.push_back(2); }
    const auto lru3 = runWorkload(ResidencyPolicyMode::LRU, 128 * 1024, cat3, seq3);
    const auto adp3 = runWorkload(ResidencyPolicyMode::Adaptive, 128 * 1024, cat3, seq3);
    std::printf("BENCH3 (Expand/Contract): LRU(hits=%llu restoreUs=%llu) Adaptive(hits=%llu restoreUs=%llu)\n",
                static_cast<unsigned long long>(lru3.hits), static_cast<unsigned long long>(lru3.restoreCostUs),
                static_cast<unsigned long long>(adp3.hits), static_cast<unsigned long long>(adp3.restoreCostUs));
    assert(adp3.hits >= lru3.hits);

    // Benchmark 4: Repeated 2-costume toggle (fits in budget; neither evicts)
    std::vector<SimAsset> cat4{
        {"walk1.png", AssetRole::VisibleSpriteCurrent, 64 * 1024, 500},
        {"walk2.png", AssetRole::VisibleSpriteCurrent, 64 * 1024, 500},
    };
    std::vector<size_t> seq4;
    for (int i = 0; i < 50; ++i) { seq4.push_back(0); seq4.push_back(1); }
    const auto adp4 = runWorkload(ResidencyPolicyMode::Adaptive, 160 * 1024, cat4, seq4);
    assert(adp4.hits == 98 && adp4.misses == 2 && adp4.evictions == 0);

    // Benchmark 5: N+1 capacity overflow ring (5 equal sprites in 4-slot budget)
    std::vector<SimAsset> cat5;
    for (int i = 0; i < 5; ++i) cat5.push_back({"ring_" + std::to_string(i), AssetRole::SpriteAlternate, 50 * 1024, 300});
    std::vector<size_t> seq5;
    for (int r = 0; r < 10; ++r) for (size_t i = 0; i < 5; ++i) seq5.push_back(i);
    const auto lru5 = runWorkload(ResidencyPolicyMode::LRU, 200 * 1024, cat5, seq5);
    const auto adp5 = runWorkload(ResidencyPolicyMode::Adaptive, 200 * 1024, cat5, seq5);
    std::printf("BENCH5 (N+1 Ring): LRU(hits=%llu misses=%llu) Adaptive(hits=%llu misses=%llu)\n",
                static_cast<unsigned long long>(lru5.hits), static_cast<unsigned long long>(lru5.misses),
                static_cast<unsigned long long>(adp5.hits), static_cast<unsigned long long>(adp5.misses));
    assert(adp5.hits >= lru5.hits);
}

void testDebugConfigAndTelemetryFormatting() {
    TextureManager mgr;
    const std::string cfgText =
        "# XEMU validation profile\n"
        "mode=adaptive\n"
        "xbox=1\n"
        "preload=1\n"
        "speculative_preload=0\n"
        "compress=1\n"
        "gpu_budget_kb=16384\n"
        "cpu_budget_kb=8192\n"
        "cpu_comp_budget_kb=4096\n"
        "half_life=60\n"
        "scene_decay=0.20\n"
        "log_interval=150\n";
    assert(mgr.applyDebugConfigText(cfgText));
    const auto &c = mgr.config();
    assert(c.policyMode == ResidencyPolicyMode::Adaptive);
    assert(c.enableExperimentalXbox && !c.enableExperimentalXbox360);
    assert(c.enablePreload && !c.enableSpeculativePreload && c.enableLosslessCompression);
    assert(c.gpuBudgetBytes == 16384u * 1024u);
    assert(c.cpuDecodedBudgetBytes == 8192u * 1024u);
    assert(c.cpuCompressedBudgetBytes == 4096u * 1024u);
    assert(c.logIntervalFrames == 150u);
    assert(c.weights.recencyHalfLifeTicks == 60u);

    const std::string cfgLine = mgr.formatConfigSummary();
    assert(cfgLine.find("[TexMgr:config] mode=adaptive xbox=1 x360=0") != std::string::npos);

    mgr.beginProject("fmt-proj");
    mgr.recordDecode("a.png", 32, 32, 1.0f, 4096, 100);
    mgr.recordGpuUpload("a.png", 4096, 50);
    mgr.recordGpuWait(250);
    const std::string statLine = mgr.formatTelemetryLine("interval");
    assert(statLine.find("[TexMgr:interval] mode=adaptive") != std::string::npos);
    assert(statLine.find("gpu=4096/4096(1)") != std::string::npos);
    assert(statLine.find("wait=1/250us") != std::string::npos);
}

void testSelectivePreloadAndCancellation() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.gpuBudgetBytes = 500 * 1024;
    cfg.enablePreload = true;
    cfg.enableSpeculativePreload = true;
    cfg.maxPreloadItemsPerStep = 2;
    cfg.maxPreloadBytesPerStep = 256 * 1024;
    cfg.maxPreloadGpuFraction = 0.60; // max 300 KiB preloaded
    mgr.configure(cfg);
    mgr.beginProject("preload-proj");

    mgr.registerAsset("bg1.png", "Stage", AssetRole::Backdrop, AssetFormatKind::Raster, 0);
    mgr.registerAsset("hero_0.png", "Hero", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 0);
    mgr.registerAsset("hero_1.png", "Hero", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 1);
    mgr.registerAsset("hero_2.png", "Hero", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 2);
    mgr.registerAsset("extra.png", "Extra", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0);

    // Enqueue out of priority order
    mgr.enqueuePreload("extra.png", PreloadPriorityTier::RemainingAsset, "Extra", 64 * 1024, false);
    mgr.enqueuePreload("hero_1.png", PreloadPriorityTier::LikelyNextSequential, "Hero", 64 * 1024, true);
    mgr.enqueuePreload("hero_0.png", PreloadPriorityTier::VisibleCurrentCostume, "Hero", 64 * 1024, false);
    mgr.enqueuePreload("bg1.png", PreloadPriorityTier::CurrentBackdrop, "Stage", 64 * 1024, false);
    assert(mgr.pendingPreloadCount() == 4);

    std::vector<std::string> loadedOrder;
    auto loader = [&](const PreloadRequest &req) {
        loadedOrder.push_back(req.assetId);
        mgr.recordDecode(req.assetId, 128, 128, 1.0f, req.estimatedBytes, 200);
        mgr.recordGpuUpload(req.assetId, req.estimatedBytes, 100);
        return true;
    };

    // Step 1 must load CurrentBackdrop then VisibleCurrentCostume (bounded to 2 items!)
    assert(mgr.runPreloadStep(loader) == 2);
    assert(loadedOrder.size() == 2);
    assert(loadedOrder[0] == "bg1.png");
    assert(loadedOrder[1] == "hero_0.png");

    // Preload hit recorded when asset actually accessed later
    mgr.recordAccess("bg1.png", true);
    assert(mgr.telemetry().preloadHits == 1);

    // Runtime observes non-sequential costume jump on Hero (0 -> 2): cancels hero_1 speculative preload!
    std::vector<std::string> heroCostumes{"hero_0.png", "hero_1.png", "hero_2.png"};
    mgr.scheduleSequentialLookahead("Hero", heroCostumes, 0);
    mgr.scheduleSequentialLookahead("Hero", heroCostumes, 2);
    assert(mgr.telemetry().preloadCancelled >= 1);

    // Speculative disabled stops lookahead enqueueing
    cfg.enableSpeculativePreload = false;
    mgr.configure(cfg);
    const uint64_t qBefore = mgr.telemetry().preloadQueued;
    mgr.scheduleSequentialLookahead("Hero", heroCostumes, 0);
    assert(mgr.telemetry().preloadQueued == qBefore);
}

void testRestoreTelemetryAccounting() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.enableLosslessCompression = true;
    cfg.gpuBudgetBytes = 512 * 1024;
    mgr.configure(cfg);
    mgr.beginProject("restore-accounting");

    // 1. Initial decode/upload must NOT count as restoration
    mgr.registerAsset("sprite.png", "Hero", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 0);
    mgr.recordDecode("sprite.png", 128, 128, 1.0f, 65536, 1200, false);
    mgr.recordGpuUpload("sprite.png", 65536, 400, 150, false);
    assert(mgr.telemetry().decodes == 1);
    assert(mgr.telemetry().decodeUs == 1200);
    assert(mgr.telemetry().restoreDecodeUs == 0);
    assert(mgr.telemetry().gpuUploadPrepUs == 150);
    assert(mgr.telemetry().uploadUs == 400);
    assert(mgr.telemetry().restoreCount == 0);
    assert(mgr.telemetry().totalRestoreWallUs == 0);
    const auto *sEntry = mgr.findAsset("sprite.png");
    assert(sEntry && sEntry->estimatedDecodeUs == 1200.0 && sEntry->estimatedUploadPrepUs == 150.0 && sEntry->estimatedUploadUs == 400.0);

    // 2. GPU-only eviction & restoration from resident CPU pixels
    mgr.recordGpuEviction("sprite.png");
    mgr.recordGpuUpload("sprite.png", 65536, 300, 100, true);
    mgr.recordRestoreEvent("sprite.png", RestorePathKind::GpuFromCpuPixels, true, 420);
    assert(mgr.telemetry().gpuOnlyRestores == 1);
    assert(mgr.telemetry().restoreCount == 1);
    assert(mgr.telemetry().totalRestoreWallUs == 420);
    assert(mgr.telemetry().restoreUploadUs == 300);
    assert(mgr.telemetry().gpuUploadPrepUs == 250);
    assert(mgr.telemetry().decompressUs == 0);

    // 3. Compressed CPU backing restoration: decompressUs & uploadUs must NOT double-count into totalRestoreWallUs
    mgr.recordGpuEviction("sprite.png");
    mgr.recordCpuEviction("sprite.png");
    mgr.recordDecompression("sprite.png", 65536, 800);
    mgr.recordGpuUpload("sprite.png", 65536, 250, 50, true);
    mgr.recordRestoreEvent("sprite.png", RestorePathKind::CompressedBacking, true, 1120);
    assert(mgr.telemetry().compressedRestores == 1);
    assert(mgr.telemetry().decompressUs == 800);
    assert(mgr.telemetry().restoreDecodeUs == 0); // NOT counted as source decode!
    assert(mgr.telemetry().totalRestoreWallUs == 420 + 1120); // exact sum of wall events, zero overlap

    // 4. SVG rerasterization restore
    mgr.registerAsset("hero.svg", "Hero", AssetRole::SpriteAlternate, AssetFormatKind::SVG, 1);
    mgr.recordDecode("hero.svg", 256, 256, 1.0f, 262144, 6500, true);
    mgr.recordGpuUpload("hero.svg", 131072, 900, 200, true);
    mgr.recordRestoreEvent("hero.svg", RestorePathKind::SvgReraster, true, 7700);
    assert(mgr.telemetry().svgRestores == 1);
    assert(mgr.telemetry().restoreDecodeUs == 6500);
    assert(mgr.telemetry().totalRestoreWallUs == 420 + 1120 + 7700);

    // 5. XBT disk cache restoration
    mgr.registerAsset("bg.png", "Stage", AssetRole::Backdrop, AssetFormatKind::Raster, 0);
    mgr.recordGpuUpload("bg.png", 131072, 220, 480, true);
    mgr.recordRestoreEvent("bg.png", RestorePathKind::XbtCache, true, 730);
    assert(mgr.telemetry().xbtRestores == 1);
    assert(mgr.findAsset("bg.png")->hasXbtCache);

    // 6. Failed restoration & 7. Repeated restoration
    const uint64_t wallBeforeFail = mgr.telemetry().totalRestoreWallUs;
    mgr.recordAllocationFailure();
    mgr.recordRestoreEvent("bg.png", RestorePathKind::XbtCache, false, 5000);
    assert(mgr.telemetry().restoreFailures == 1);
    assert(mgr.telemetry().totalRestoreWallUs == wallBeforeFail);

    mgr.recordGpuEviction("sprite.png");
    mgr.recordGpuUpload("sprite.png", 65536, 200, 80, true);
    mgr.recordRestoreEvent("sprite.png", RestorePathKind::GpuFromCpuPixels, true, 300);
    assert(mgr.telemetry().gpuOnlyRestores == 2);
    assert(mgr.telemetry().totalRestoreWallUs == wallBeforeFail + 300);
}

void testSelectiveCompressionPolicy() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.enableLosslessCompression = true;
    mgr.configure(cfg);
    assert(cfg.minCompressBytes == 64u * 1024u); // conservative 64 KiB default
    mgr.beginProject("selective-comp");

    // Cartoon compressible 128x128 RGBA = 65536 bytes (exact 64 KiB threshold)
    std::vector<uint8_t> cartoon(128u * 128u * 4u, 0);
    for (size_t i = 0; i < 128u * 128u; ++i) {
        cartoon[i * 4 + 0] = 40;
        cartoon[i * 4 + 1] = 120;
        cartoon[i * 4 + 2] = 200;
        cartoon[i * 4 + 3] = 255;
    }

    // 1. Small texture (< 64 KiB) skipped
    mgr.registerAsset("tiny.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0);
    assert(!mgr.compressAssetBacking("tiny.png", cartoon.data(), 64, 64, 256));
    assert(mgr.telemetry().compressSkippedSmall == 1);

    // 2. Low-reuse cold raster asset skipped when accessCount < minCompressAccessCount and low CPU pressure
    mgr.registerAsset("cold.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 1);
    mgr.recordDecode("cold.png", 128, 128, 1.0f, cartoon.size(), 500);
    assert(!mgr.compressAssetBacking("cold.png", cartoon.data(), 128, 128, 512));
    assert(mgr.telemetry().compressSkippedCold == 1);

    // 3. Reused hot asset passes eligibility & compresses cleanly
    mgr.recordAccess("cold.png", false);
    mgr.recordAccess("cold.png", true);
    assert(mgr.compressAssetBacking("cold.png", cartoon.data(), 128, 128, 512));
    assert(mgr.telemetry().compressSuccesses == 1);
    assert(mgr.findAsset("cold.png")->lastCompressedRatio < 0.2);

    // 4. Fast XBT alternative skipped
    mgr.registerAsset("xbt.png", "S", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 2);
    mgr.recordDecode("xbt.png", 128, 128, 1.0f, cartoon.size(), 400);
    mgr.recordAccess("xbt.png", true);
    mgr.recordAccess("xbt.png", true);
    mgr.setAssetHasXbtCache("xbt.png", true);
    assert(!mgr.compressAssetBacking("xbt.png", cartoon.data(), 128, 128, 512));
    assert(mgr.telemetry().compressSkippedFastAlt == 1);

    // 5. Slow decompression feedback: if 2 decompresses exceed alternative decode time, mark slowDecompress & skip
    mgr.registerAsset("slowdec.png", "S", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 3);
    mgr.recordDecode("slowdec.png", 128, 128, 1.0f, cartoon.size(), 500);
    mgr.recordAccess("slowdec.png", true);
    mgr.recordAccess("slowdec.png", true);
    assert(mgr.compressAssetBacking("slowdec.png", cartoon.data(), 128, 128, 512));
    mgr.recordDecompression("slowdec.png", cartoon.size(), 3000);
    mgr.recordDecompression("slowdec.png", cartoon.size(), 3000);
    assert(mgr.findAsset("slowdec.png")->slowDecompress);
    assert(!mgr.hasCompressedBacking("slowdec.png")); // auto-retired on second slow decompress!
    assert(!mgr.compressAssetBacking("slowdec.png", cartoon.data(), 128, 128, 512));
    assert(mgr.telemetry().compressSkippedSlowDecomp == 1);

    // 6. Excessive temporary scratch budget skip
    cfg.maxTempCompressionBytes = 32 * 1024;
    mgr.configure(cfg);
    mgr.registerAsset("bigtmp.png", "S", AssetRole::VisibleSpriteCurrent, AssetFormatKind::Raster, 4);
    mgr.recordAccess("bigtmp.png", true);
    mgr.recordAccess("bigtmp.png", true);
    assert(!mgr.compressAssetBacking("bigtmp.png", cartoon.data(), 128, 128, 512));
    assert(mgr.telemetry().compressSkippedTempBudget == 1);
}

void testBudgetInvariantsAndUnifiedMemory() {
    TextureManager mgr;
    TextureManagerConfig cfg;
    cfg.policyMode = ResidencyPolicyMode::Adaptive;
    cfg.gpuBudgetBytes = 100 * 1024;
    cfg.cpuDecodedBudgetBytes = 100 * 1024;
    cfg.combinedBudgetBytes = 180 * 1024;
    cfg.enableLosslessCompression = true;
    cfg.minCompressBytes = 4096;
    cfg.minCompressAccessCount = 1;
    mgr.configure(cfg);
    mgr.beginProject("invariants");

    std::unordered_map<std::string, bool> gpuRes, cpuRes;
    auto evGpu = [&](const std::string &id, TextureAssetEntry &) { gpuRes[id] = false; };
    auto evCpu = [&](const std::string &id, TextureAssetEntry &) { cpuRes[id] = false; };

    // A. Budget smaller than one required pinned texture -> pinned overcommit recorded, 0 unexpected violations
    mgr.registerAsset("huge_bg.png", "Stage", AssetRole::Backdrop, AssetFormatKind::Raster, 0);
    mgr.recordDecode("huge_bg.png", 256, 256, 1.0f, 80 * 1024, 500);
    mgr.recordGpuUpload("huge_bg.png", 140 * 1024, 300);
    mgr.setPinFlags("huge_bg.png", TEXTURE_PIN_ACTIVE_DISPLAY, true);
    gpuRes["huge_bg.png"] = true; cpuRes["huge_bg.png"] = true;
    mgr.enforceBudgets(evGpu, evCpu, "huge_bg.png");
    assert(gpuRes["huge_bg.png"]);
    assert(mgr.telemetry().pinnedGpuBytes == 140 * 1024);
    assert(mgr.telemetry().pinnedOvercommitBytes == 40 * 1024);
    assert(mgr.telemetry().unexpectedBudgetViolationCount == 0);

    // B. Pen & in-flight pins protect textures cleanly alongside unpinned temporary overshoot
    mgr.registerAsset("pen.png", "Pen", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0);
    mgr.recordDecode("pen.png", 64, 64, 1.0f, 32 * 1024, 200);
    mgr.recordGpuUpload("pen.png", 32 * 1024, 100);
    mgr.setPinFlags("pen.png", TEXTURE_PIN_PEN_OR_COLLISION, true);
    gpuRes["pen.png"] = true; cpuRes["pen.png"] = true;

    mgr.registerAsset("oversized_temp.png", "Temp", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 1);
    mgr.recordDecode("oversized_temp.png", 256, 256, 1.0f, 128 * 1024, 200);
    mgr.recordGpuUpload("oversized_temp.png", 128 * 1024, 100);
    gpuRes["oversized_temp.png"] = true; cpuRes["oversized_temp.png"] = true;
    assert(mgr.telemetry().temporaryOvershootBytes > 0);
    mgr.enforceBudgets(evGpu, evCpu, "");
    assert(!gpuRes["oversized_temp.png"]); // evicted unpinned oversized item
    assert(!cpuRes["oversized_temp.png"]);
    assert(gpuRes["pen.png"]);             // pen-pinned survived!
    assert(mgr.telemetry().unexpectedBudgetViolationCount == 0);

    // C. Clear pins & test unified combinedBudgetBytes reclaims compressed backings too
    mgr.clearPinFlagsAll(TEXTURE_PIN_PEN_OR_COLLISION | TEXTURE_PIN_ACTIVE_DISPLAY);
    std::vector<uint8_t> slab(64u * 64u * 4u, 7);
    mgr.registerAsset("comp_victim.png", "S", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 2);
    mgr.recordAccess("comp_victim.png", true);
    assert(mgr.compressAssetBacking("comp_victim.png", slab.data(), 64, 64, 256));
    mgr.enforceBudgets(evGpu, evCpu, "");
    assert(mgr.telemetry().combinedWorkingSetBytes <= cfg.combinedBudgetBytes || mgr.telemetry().pinnedGpuBytes > 0);
}

void testExpandedWorkloadSimulations() {
    // BENCH6: Sequential Animation (16 frames, 12-slot budget -> no thrash regressions)
    std::vector<SimAsset> catSeq;
    for (int i = 0; i < 16; ++i) catSeq.push_back({"anim_" + std::to_string(i), AssetRole::SpriteAlternate, 32 * 1024, 600});
    std::vector<size_t> seqAnim;
    for (int loop = 0; loop < 8; ++loop) for (size_t i = 0; i < 16; ++i) seqAnim.push_back(i);
    const auto lruSeq = runWorkload(ResidencyPolicyMode::LRU, 12 * 32 * 1024, catSeq, seqAnim);
    const auto adpSeq = runWorkload(ResidencyPolicyMode::Adaptive, 12 * 32 * 1024, catSeq, seqAnim);
    assert(adpSeq.hits >= lruSeq.hits);

    // BENCH7: Random Costume Selection (deterministic LCG with 40% hot bias across 20 costumes)
    std::vector<SimAsset> catRand;
    for (int i = 0; i < 20; ++i) catRand.push_back({"rand_" + std::to_string(i), i < 4 ? AssetRole::VisibleSpriteCurrent : AssetRole::SpriteAlternate, 32 * 1024, 400});
    std::vector<size_t> seqRand;
    uint32_t rng = 0x12345678u;
    for (int step = 0; step < 300; ++step) {
        rng = rng * 1664525u + 1013904223u;
        const size_t bucket = (rng >> 24) % 10;
        seqRand.push_back(bucket < 6 ? ((rng >> 16) % 4) : (4 + ((rng >> 8) % 16)));
    }
    const auto lruRand = runWorkload(ResidencyPolicyMode::LRU, 8 * 32 * 1024, catRand, seqRand);
    const auto adpRand = runWorkload(ResidencyPolicyMode::Adaptive, 8 * 32 * 1024, catRand, seqRand);
    std::printf("BENCH7 (Skewed Random 20 Costumes): LRU(hits=%llu) Adaptive(hits=%llu)\n",
                static_cast<unsigned long long>(lruRand.hits), static_cast<unsigned long long>(adpRand.hits));
    assert(adpRand.hits > lruRand.hits);

    // BENCH8: Long-lived Visible + Temporary Hidden Sprites + Large SVGs
    std::vector<SimAsset> catSvg{
        {"big_hero.svg", AssetRole::VisibleSpriteCurrent, 128 * 1024, 25000},
        {"big_hud.svg", AssetRole::Backdrop, 128 * 1024, 20000},
        {"tmp_hide_1.png", AssetRole::HiddenSpriteCurrent, 64 * 1024, 200},
        {"tmp_hide_2.png", AssetRole::HiddenSpriteCurrent, 64 * 1024, 200},
        {"tmp_hide_3.png", AssetRole::HiddenSpriteCurrent, 64 * 1024, 200},
    };
    std::vector<size_t> seqSvg;
    for (int i = 0; i < 20; ++i) {
        seqSvg.push_back(0); seqSvg.push_back(1);
        seqSvg.push_back(2 + (i % 3));
    }
    const auto lruSvg = runWorkload(ResidencyPolicyMode::LRU, 280 * 1024, catSvg, seqSvg);
    const auto adpSvg = runWorkload(ResidencyPolicyMode::Adaptive, 280 * 1024, catSvg, seqSvg);
    std::printf("BENCH8 (Large SVGs + Temp Hidden): LRU(restoreUs=%llu) Adaptive(restoreUs=%llu)\n",
                static_cast<unsigned long long>(lruSvg.restoreCostUs), static_cast<unsigned long long>(adpSvg.restoreCostUs));
    assert(adpSvg.restoreCostUs <= lruSvg.restoreCostUs);
}

} // namespace

int main() {
    testInventoryPinsAndDuplicates();
    testLegacyModeNeverEvicts();
    testBoundedScanAndLargeProject();
    testBenchmarksAdaptiveVsLru();
    testExpandedWorkloadSimulations();
    testSelectivePreloadAndCancellation();
    testRestoreTelemetryAccounting();
    testSelectiveCompressionPolicy();
    testBudgetInvariantsAndUnifiedMemory();
    testDebugConfigAndTelemetryFormatting();
    std::printf("PASS: TextureManager Sprint 2 accounting, selective compression, budget invariants, and expanded benchmarks\n");
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="se-texmgr-ab-") as tmp:
        work = pathlib.Path(tmp)
        driver = work / "driver.cpp"
        driver.write_text(CPP_TEST, encoding="utf-8")
        exe = work / "test_texmgr"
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
