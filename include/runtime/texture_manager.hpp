#pragma once

#include "runtime/texture_backend.hpp"
#include "runtime/texture_compression.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace se {

enum class ResidencyPolicyMode {
    Legacy,
    LRU,
    Adaptive,
};

enum class AssetRole : uint8_t {
    Backdrop = 0,
    VisibleSpriteCurrent = 1,
    HiddenSpriteCurrent = 2,
    SpriteAlternate = 3,
    System = 4,
};

enum class AssetFormatKind : uint8_t {
    Raster = 0,
    SVG = 1,
    NativeTarget = 2,
};

enum class RestorePathKind : uint8_t {
    Initial = 0,
    GpuFromCpuPixels = 1,
    CompressedBacking = 2,
    SvgReraster = 3,
    XbtCache = 4,
    SourceDecode = 5,
};

enum class EvictionReason : uint8_t {
    Lifecycle = 0,
    BudgetPressure = 1,
    CombinedPressure = 2,
    HeadroomPressure = 3,
    AllocationReclaim = 4,
};

enum TexturePinFlags : uint32_t {
    TEXTURE_PIN_NONE = 0u,
    TEXTURE_PIN_ACTIVE_DISPLAY = 1u << 0,
    TEXTURE_PIN_IN_FLIGHT_GPU = 1u << 1,
    TEXTURE_PIN_PEN_OR_COLLISION = 1u << 2,
    TEXTURE_PIN_SYSTEM = 1u << 3,
};

struct ScoringWeights {
    double recency = 1.0;
    double frequency = 0.6;
    double restoreCost = 0.5;
    double importance = 0.8;
    double projectLocality = 0.4;
    double sizePenalty = 0.35;
    uint64_t recencyHalfLifeTicks = 60;
    double idleFadeTicks = 45.0;
    double sceneTransitionDecay = 0.25;
    double roleImportance[5] = {
        1.00, // Backdrop
        0.85, // VisibleSpriteCurrent
        0.20, // HiddenSpriteCurrent
        0.35, // SpriteAlternate
        1.00, // System
    };
};

struct TextureManagerConfig {
    bool instrumentationEnabled = true;
    ResidencyPolicyMode policyMode = ResidencyPolicyMode::Legacy;
    bool enableExperimentalXbox = false;
    bool enableExperimentalXbox360 = false;

    size_t gpuBudgetBytes = 0;           // 0 = unbounded unless platform preset applied
    size_t cpuDecodedBudgetBytes = 0;    // 0 = unbounded unless configured
    size_t cpuCompressedBudgetBytes = 0; // 0 = unbounded
    size_t combinedBudgetBytes = 0;      // Unified physical memory budget (0 = unbounded)
    size_t maxEvictionScan = 32;         // 0 = exact full scan; >0 = bounded window scan

    // Selective preload controls (Phase C)
    bool enablePreload = false;
    bool enableSpeculativePreload = false;
    size_t maxPreloadItemsPerStep = 2;
    size_t maxPreloadBytesPerStep = 512u * 1024u;
    double maxPreloadGpuFraction = 0.60;

    // Lossless backing compression & selective eligibility controls (Sprint 2)
    bool enableLosslessCompression = false;
    size_t minCompressBytes = 64u * 1024u;
    size_t maxTempCompressionBytes = 4u * 1024u * 1024u;
    double maxCompressedRatio = 0.85; // Reject compressed backing >= 85% of raw size
    uint64_t minCompressAccessCount = 2;
    bool compressSkipFastXbt = true;
    double compressDecompressSlowdownMargin = 1.15;
    double cpuPressureTriggerRatio = 0.75;

    // Telemetry interval (Phase 2): log [TexMgr] every N frames (0 disables)
    uint32_t logIntervalFrames = 300;

    ScoringWeights weights{};
};

struct TextureAssetEntry {
    std::string assetId;
    std::string spriteName;
    uint64_t projectGeneration = 0;
    AssetRole role = AssetRole::SpriteAlternate;
    AssetFormatKind format = AssetFormatKind::Raster;

    uint32_t width = 0;
    uint32_t height = 0;
    float scale = 1.0f;

    uint32_t refCount = 0;
    uint32_t costumeIndex = 0;
    uint32_t pinMask = TEXTURE_PIN_NONE;

    bool hasCpuDecoded = false;
    bool hasCpuCompressed = false;
    bool hasGpuResident = false;

    size_t cpuDecodedBytes = 0;
    size_t cpuCompressedBytes = 0;
    size_t gpuResidentBytes = 0;

    uint64_t accessCount = 0;
    uint64_t lastAccessTick = 0;
    double emaUseInterval = 0.0;

    double estimatedDecodeUs = 0.0;
    double estimatedDecompressUs = 0.0;
    double estimatedUploadPrepUs = 0.0;
    double estimatedUploadUs = 0.0;
    double estimatedXbtRestoreUs = 0.0;
    double estimatedRestoreUs = 0.0;

    RestorePathKind lastRestoreSource = RestorePathKind::Initial;
    uint32_t decodeCount = 0;
    uint32_t uploadCount = 0;
    uint32_t evictCount = 0;
    uint32_t gpuRestoreCount = 0;
    uint32_t cpuRestoreCount = 0;
    uint32_t restoreFailureCount = 0;

    bool hasXbtCache = false;
    bool compressedAttempted = false;
    bool incompressible = false;
    bool slowDecompress = false;
    double lastCompressedRatio = 1.0;
    uint32_t compressCount = 0;
    uint32_t decompressCount = 0;

    bool preloaded = false;
    bool preloadConsumed = false;
    bool seqPredictionBoost = false;
    bool inResidentList = false;
    double sceneLocality = 1.0;
};

struct TextureManagerTelemetry {
    uint64_t tick = 0;
    uint64_t projectGeneration = 0;

    size_t discoveredAssets = 0;
    size_t gpuResidentCount = 0;
    size_t pinnedGpuCount = 0;
    size_t cpuDecodedCount = 0;
    size_t cpuCompressedCount = 0;

    size_t cpuDecodedBytes = 0;
    size_t peakCpuDecodedBytes = 0;
    size_t cpuCompressedBytes = 0;
    size_t peakCpuCompressedBytes = 0;
    size_t gpuResidentBytes = 0;
    size_t pinnedGpuBytes = 0;
    size_t evictableGpuBytes = 0;
    size_t peakGpuResidentBytes = 0;
    size_t combinedWorkingSetBytes = 0;
    size_t peakCombinedBytes = 0;

    // Budget enforcement & overcommit telemetry (Sprint 2)
    size_t temporaryOvershootBytes = 0;
    size_t peakTemporaryOvershootBytes = 0;
    size_t pinnedOvercommitBytes = 0;
    size_t peakPinnedOvercommitBytes = 0;
    size_t unexpectedBudgetViolationBytes = 0;
    uint64_t unexpectedBudgetViolationCount = 0;

    uint64_t cacheHits = 0;
    uint64_t cacheMisses = 0;
    uint64_t uploads = 0;
    uint64_t uploadedBytes = 0;
    uint64_t decodes = 0;
    uint64_t decodeUs = 0;
    uint64_t restoreDecodeUs = 0;
    uint64_t gpuUploadPrepUs = 0;
    uint64_t uploadUs = 0;
    uint64_t restoreUploadUs = 0;
    uint64_t restoreCount = 0;
    uint64_t restoreFailures = 0;
    uint64_t gpuOnlyRestores = 0;
    uint64_t compressedRestores = 0;
    uint64_t svgRestores = 0;
    uint64_t xbtRestores = 0;
    uint64_t sourceReloadRestores = 0;
    uint64_t totalRestoreWallUs = 0;
    uint64_t restoreLatencyUs = 0;

    uint64_t evictionsGpu = 0;
    uint64_t evictionsCpu = 0;
    uint64_t evictionBytesGpu = 0;
    uint64_t evictionBytesCpu = 0;
    uint64_t evictionsGpuBudget = 0;
    uint64_t evictionsGpuCombined = 0;
    uint64_t evictionsGpuHeadroom = 0;
    uint64_t evictionsGpuReclaim = 0;
    uint64_t evictionsGpuLifecycle = 0;
    uint64_t invalidConfigEntries = 0;
    uint64_t clampedConfigEntries = 0;
    uint64_t allocationFailures = 0;
    uint64_t backendReleaseRefusals = 0;
    uint64_t backendRestoreRefusals = 0;
    uint64_t headroomFallbacks = 0;
    uint64_t gpuWaits = 0;
    uint64_t gpuWaitUs = 0;

    uint64_t compressAttempts = 0;
    uint64_t compressSuccesses = 0;
    uint64_t compressSkippedIncompressible = 0;
    uint64_t compressSkippedSmall = 0;
    uint64_t compressSkippedCold = 0;
    uint64_t compressSkippedFastAlt = 0;
    uint64_t compressSkippedSlowDecomp = 0;
    uint64_t compressSkippedTempBudget = 0;
    uint64_t decompressCount = 0;
    uint64_t compressUs = 0;
    uint64_t decompressUs = 0;
    size_t peakTempCompressionBytes = 0;

    uint64_t preloadQueued = 0;
    uint64_t preloadExecuted = 0;
    uint64_t preloadCancelled = 0;
    uint64_t preloadHits = 0;
    uint64_t preloadWaste = 0;
    uint64_t sceneTransitions = 0;
};

struct EvictionDecision {
    std::string assetId;
    double retainScore = 0.0;
    size_t gpuBytes = 0;
    size_t cpuBytes = 0;
};

enum class PreloadPriorityTier : uint8_t {
    CurrentBackdrop = 0,
    VisibleCurrentCostume = 1,
    HotObserved = 2,
    LikelyNextSequential = 3,
    RemainingAsset = 4,
};

struct PreloadRequest {
    std::string assetId;
    std::string spriteName;
    PreloadPriorityTier tier = PreloadPriorityTier::RemainingAsset;
    size_t estimatedBytes = 0;
    uint64_t sequenceId = 0;
    bool speculative = false;
    bool cancelled = false;
};

/**
 * Shared platform-independent inventory, telemetry, and eviction policy manager
 * for Scratch costumes and backdrops across Xbox NV2A and Xbox 360 Xenos.
 */
class TextureManager {
  public:
    using EvictGpuFn = std::function<void(const std::string &assetId, TextureAssetEntry &entry)>;
    using EvictCpuFn = std::function<void(const std::string &assetId, TextureAssetEntry &entry)>;
    using PreloadLoaderFn = std::function<bool(const PreloadRequest &request)>;

    void configure(const TextureManagerConfig &config);
    const TextureManagerConfig &config() const { return config_; }
    void setBackend(TextureBackend *backend);
    void clearBackend(TextureBackend *expected = nullptr);
    TextureBackend *backend() const { return backend_; }
    bool applyDebugConfigText(const std::string &contents);
    bool loadDebugConfigFromFile(const std::string &path);
    std::string formatConfigSummary() const;
    std::string formatTelemetryLine(const char *reason = "interval") const;

    void resetAll();
    void beginProject(const std::string &projectKey);
    void endProject();
    void onSceneTransition(const std::string &newBackdropAssetId = "");
    void advanceTick(uint64_t delta = 1);

    void registerAsset(const std::string &assetId,
                       const std::string &spriteName,
                       AssetRole role,
                       AssetFormatKind format,
                       uint32_t costumeIndex = 0,
                       bool addRef = true);
    void unregisterAssetRef(const std::string &assetId);
    void setAssetRole(const std::string &assetId, AssetRole role);
    void setAssetHasXbtCache(const std::string &assetId, bool hasXbt);
    void setPinFlags(const std::string &assetId, uint32_t flags, bool enabled);
    void clearPinFlagsAll(uint32_t flags);
    void clearPinMask(const std::string &assetId);

    void recordDecode(const std::string &assetId, uint32_t width, uint32_t height, float scale, size_t cpuBytes, uint64_t durationUs, bool isRestore = false);
    void recordGpuUpload(const std::string &assetId, size_t gpuBytes, uint64_t uploadUs, uint64_t prepUs = 0, bool isRestore = false);
    void recordRestoreEvent(const std::string &assetId, RestorePathKind path, bool success, uint64_t wallUs);
    void recordAccess(const std::string &assetId, bool isResidentHit);
    void recordGpuEviction(const std::string &assetId, EvictionReason reason = EvictionReason::Lifecycle);
    void recordCpuEviction(const std::string &assetId);
    void recordAllocationFailure();
    void recordGpuWait(uint64_t waitUs);
    void recordGpuWaits(uint64_t waitCount, uint64_t waitUs);

    void recordCompression(const std::string &assetId, size_t compressedBytes, uint64_t durationUs, size_t peakTempBytes);
    void recordCompressionRejected(const std::string &assetId, uint64_t durationUs, size_t peakTempBytes);
    void recordDecompression(const std::string &assetId, size_t restoredBytes, uint64_t durationUs);

    double computeRetainScore(const TextureAssetEntry &entry) const;
    bool selectEvictionCandidate(bool forGpu,
                                 EvictionDecision &outDecision,
                                 const std::string &protectedAssetId = "",
                                 const std::unordered_set<std::string> *skipIds = nullptr) const;

    /**
     * Enforces configured GPU/CPU decoded budgets by evicting lowest-scoring
     * unpinned assets up to scan limit. No-op when policyMode == Legacy.
     */
    size_t enforceBudgets(const EvictGpuFn &evictGpu, const EvictCpuFn &evictCpu = nullptr, const std::string &protectedAssetId = "");

    /**
     * Evicts lowest-scoring unpinned GPU assets before an upcoming allocation so
     * gpuResidentBytes + upcomingBytes stays within gpuBudgetBytes (if configured).
     */
    size_t ensureGpuHeadroom(size_t upcomingBytes, const EvictGpuFn &evictGpu, const std::string &protectedAssetId = "");

    /**
     * Reclaims at least `neededBytes` from GPU residency (for hard allocation failure retry)
     * when policyMode != Legacy. Returns true if enough bytes were reclaimed.
     */
    bool reclaimGpuForAllocation(size_t neededBytes, const EvictGpuFn &evictGpu, const std::string &protectedAssetId = "");

    /**
     * Backend-driven budget, headroom, and OOM reclamation entry points delegating
     * hardware operations through the narrow `TextureBackend` contract while
     * honoring unsafe-release refusals and avoiding stale callbacks.
     */
    size_t enforceBackendBudgets(const std::string &protectedAssetId = "");
    size_t ensureBackendGpuHeadroom(size_t upcomingBytes, const std::string &protectedAssetId = "");
    bool reclaimBackendGpuForAllocation(size_t neededBytes, const std::string &protectedAssetId = "");

    // Phase C: Project-aware bounded selective preloading
    void enqueuePreload(const std::string &assetId,
                        PreloadPriorityTier tier,
                        const std::string &spriteName,
                        size_t estimatedBytes = 0,
                        bool speculative = false);
    void scheduleSequentialLookahead(const std::string &spriteName,
                                     const std::vector<std::string> &costumeIds,
                                     uint32_t currentIdx);
    size_t cancelPreloadsForSprite(const std::string &spriteName);
    size_t cancelAllPreloads();
    size_t pendingPreloadCount() const;
    size_t runPreloadStep(const PreloadLoaderFn &loader);

    // Phase D / Sprint 2: Selective quality-first lossless CPU backing compression
    bool isCompressionEligible(const std::string &assetId, size_t rawBytes, uint64_t *outEstimatedTempBytes = nullptr);
    bool compressAssetBacking(const std::string &assetId, const void *pixels, uint32_t width, uint32_t height, uint32_t pitch);
    bool restoreAssetBacking(const std::string &assetId, std::vector<uint8_t> &outPixels);
    bool hasCompressedBacking(const std::string &assetId) const;
    void eraseCompressedBacking(const std::string &assetId);

    const TextureAssetEntry *findAsset(const std::string &assetId) const;
    TextureAssetEntry *findMutableAsset(const std::string &assetId);
    const TextureManagerTelemetry &telemetry() const { return telemetry_; }
    const std::string &projectKey() const { return projectKey_; }

  private:
    void updateByteAccounting(const TextureAssetEntry &before, const TextureAssetEntry &after);
    void updatePeakMemory();
    void refreshPinAndBudgetMetrics(const std::string &protectedAssetId = "", bool postEnforceCheck = false);
    void touchResidentList(const std::string &assetId, bool resident);

    TextureManagerConfig config_{};
    TextureManagerTelemetry telemetry_{};
    TextureBackend *backend_ = nullptr;
    EvictionReason activeEvictionReason_ = EvictionReason::Lifecycle;
    bool hasActiveEvictionReason_ = false;
    std::string projectKey_;
    std::unordered_map<std::string, TextureAssetEntry> entries_;
    std::vector<std::string> residentOrder_;
    mutable size_t scanCursor_ = 0;

    std::vector<PreloadRequest> preloadQueue_;
    uint64_t nextPreloadSeq_ = 1;
    std::unordered_map<std::string, uint32_t> spriteLastCostumeIdx_;
    std::unordered_map<std::string, CompressedTextureBlob> compressedBackings_;
};

TextureManager &globalTextureManager();

} // namespace se
