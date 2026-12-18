#include "runtime/texture_manager.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>

namespace se {

namespace {
constexpr uint8_t rolePriorityRank(AssetRole role) {
    return static_cast<uint8_t>(role);
}

std::string trimAscii(const std::string &s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string lowerAscii(std::string s) {
    for (char &ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

bool parseBoolFlag(const std::string &val, bool &out) {
    const std::string v = lowerAscii(val);
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

const char *policyModeName(ResidencyPolicyMode mode) {
    switch (mode) {
    case ResidencyPolicyMode::Legacy: return "legacy";
    case ResidencyPolicyMode::LRU: return "lru";
    case ResidencyPolicyMode::Adaptive: return "adaptive";
    }
    return "legacy";
}

constexpr size_t kMaxConfiguredBudgetBytes = 512u * 1024u * 1024u;

bool parseStrictBudgetBytes(const std::string &val,
                            size_t unitBytes,
                            size_t maxBytes,
                            size_t &outBytes,
                            bool &wasClamped,
                            bool &wasInvalid) {
    wasClamped = false;
    wasInvalid = false;
    if (val.empty() || unitBytes == 0 || maxBytes == 0) {
        wasInvalid = true;
        return false;
    }
    const uint64_t maxUnits = static_cast<uint64_t>(maxBytes / unitBytes);
    uint64_t parsed = 0;
    for (unsigned char ch : val) {
        if (ch < '0' || ch > '9') {
            wasInvalid = true;
            return false;
        }
        const uint64_t digit = static_cast<uint64_t>(ch - '0');
        if (parsed > maxUnits) {
            wasClamped = true;
            continue;
        }
        if (parsed > (std::numeric_limits<uint64_t>::max() - digit) / 10u) {
            wasClamped = true;
            parsed = maxUnits + 1u;
            continue;
        }
        parsed = parsed * 10u + digit;
        if (parsed > maxUnits) {
            wasClamped = true;
        }
    }
    if (wasClamped) {
        outBytes = maxBytes;
        return true;
    }
    outBytes = static_cast<size_t>(parsed * static_cast<uint64_t>(unitBytes));
    return true;
}

class ScopedEvictionReason {
  public:
    ScopedEvictionReason(EvictionReason &slot, bool &active, EvictionReason next)
        : slot_(slot), active_(active), prev_(slot), prevActive_(active) {
        slot_ = next;
        active_ = true;
    }
    ~ScopedEvictionReason() {
        slot_ = prev_;
        active_ = prevActive_;
    }
    void set(EvictionReason next) { slot_ = next; }

  private:
    EvictionReason &slot_;
    bool &active_;
    EvictionReason prev_;
    bool prevActive_;
};
} // namespace

TextureManager &globalTextureManager() {
    static TextureManager mgr;
    return mgr;
}

void TextureManager::configure(const TextureManagerConfig &config) {
    config_ = config;
}

void TextureManager::setBackend(TextureBackend *backend) {
    backend_ = backend;
}

void TextureManager::clearBackend(TextureBackend *expected) {
    if (!expected || backend_ == expected) {
        backend_ = nullptr;
    }
}

ScopedTextureBackend::~ScopedTextureBackend() {
    detach();
}

void ScopedTextureBackend::attach(TextureBackend *backend) {
    if (backend_ == backend) return;
    detach();
    backend_ = backend;
    globalTextureManager().setBackend(backend_);
}

void ScopedTextureBackend::detach() {
    if (backend_) {
        globalTextureManager().clearBackend(backend_);
        backend_ = nullptr;
    }
}

bool TextureManager::applyDebugConfigText(const std::string &contents) {
    TextureManagerConfig next = config_;
    bool changed = false;
    std::istringstream iss(contents);
    std::string line;
    while (std::getline(iss, line)) {
        const size_t hashPos = line.find('#');
        if (hashPos != std::string::npos) line.resize(hashPos);
        const std::string clean = trimAscii(line);
        if (clean.empty()) continue;
        const size_t eq = clean.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = lowerAscii(trimAscii(clean.substr(0, eq)));
        const std::string val = trimAscii(clean.substr(eq + 1));

        if (key == "mode") {
            const std::string lv = lowerAscii(val);
            if (lv == "legacy") { next.policyMode = ResidencyPolicyMode::Legacy; changed = true; }
            else if (lv == "lru") { next.policyMode = ResidencyPolicyMode::LRU; changed = true; }
            else if (lv == "adaptive") { next.policyMode = ResidencyPolicyMode::Adaptive; changed = true; }
        } else if (key == "xbox") {
            changed |= parseBoolFlag(val, next.enableExperimentalXbox);
        } else if (key == "xbox360") {
            changed |= parseBoolFlag(val, next.enableExperimentalXbox360);
        } else if (key == "preload") {
            changed |= parseBoolFlag(val, next.enablePreload);
        } else if (key == "speculative_preload") {
            changed |= parseBoolFlag(val, next.enableSpeculativePreload);
        } else if (key == "compress") {
            changed |= parseBoolFlag(val, next.enableLosslessCompression);
        } else if (key == "gpu_budget_kb" || key == "gpu_budget_mb" ||
                   key == "cpu_budget_kb" || key == "cpu_budget_mb" ||
                   key == "cpu_comp_budget_kb" || key == "combined_budget_kb") {
            const size_t unit = (key == "gpu_budget_mb" || key == "cpu_budget_mb")
                                    ? (1024u * 1024u)
                                    : 1024u;
            size_t *target = nullptr;
            if (key == "gpu_budget_kb" || key == "gpu_budget_mb") target = &next.gpuBudgetBytes;
            else if (key == "cpu_budget_kb" || key == "cpu_budget_mb") target = &next.cpuDecodedBudgetBytes;
            else if (key == "cpu_comp_budget_kb") target = &next.cpuCompressedBudgetBytes;
            else target = &next.combinedBudgetBytes;

            size_t parsedBytes = *target;
            bool clamped = false;
            bool invalid = false;
            if (parseStrictBudgetBytes(val, unit, kMaxConfiguredBudgetBytes, parsedBytes, clamped, invalid)) {
                *target = parsedBytes;
                changed = true;
                if (clamped) ++telemetry_.clampedConfigEntries;
            } else if (invalid) {
                ++telemetry_.invalidConfigEntries;
            }
        } else if (key == "min_compress_kb") {
            next.minCompressBytes = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10)) * 1024u;
            changed = true;
        } else if (key == "min_compress_bytes") {
            next.minCompressBytes = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10));
            changed = true;
        } else if (key == "max_comp_temp_kb") {
            next.maxTempCompressionBytes = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10)) * 1024u;
            changed = true;
        } else if (key == "min_comp_access") {
            next.minCompressAccessCount = static_cast<uint64_t>(std::strtoull(val.c_str(), nullptr, 10));
            changed = true;
        } else if (key == "comp_skip_xbt") {
            changed |= parseBoolFlag(val, next.compressSkipFastXbt);
        } else if (key == "preload_items") {
            next.maxPreloadItemsPerStep = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10));
            changed = true;
        } else if (key == "preload_kb") {
            next.maxPreloadBytesPerStep = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10)) * 1024u;
            changed = true;
        } else if (key == "preload_fraction") {
            next.maxPreloadGpuFraction = std::clamp(std::strtod(val.c_str(), nullptr), 0.0, 1.0);
            changed = true;
        } else if (key == "max_scan") {
            next.maxEvictionScan = static_cast<size_t>(std::strtoull(val.c_str(), nullptr, 10));
            changed = true;
        } else if (key == "log_interval") {
            next.logIntervalFrames = static_cast<uint32_t>(std::strtoul(val.c_str(), nullptr, 10));
            changed = true;
        } else if (key == "half_life") {
            next.weights.recencyHalfLifeTicks = std::max<uint64_t>(1, std::strtoull(val.c_str(), nullptr, 10));
            changed = true;
        } else if (key == "idle_fade") {
            next.weights.idleFadeTicks = std::max(1.0, std::strtod(val.c_str(), nullptr));
            changed = true;
        } else if (key == "scene_decay") {
            next.weights.sceneTransitionDecay = std::clamp(std::strtod(val.c_str(), nullptr), 0.0, 1.0);
            changed = true;
        } else if (key == "w_recency") {
            next.weights.recency = std::strtod(val.c_str(), nullptr);
            changed = true;
        } else if (key == "w_freq") {
            next.weights.frequency = std::strtod(val.c_str(), nullptr);
            changed = true;
        } else if (key == "w_restore") {
            next.weights.restoreCost = std::strtod(val.c_str(), nullptr);
            changed = true;
        } else if (key == "w_importance") {
            next.weights.importance = std::strtod(val.c_str(), nullptr);
            changed = true;
        } else if (key == "w_locality") {
            next.weights.projectLocality = std::strtod(val.c_str(), nullptr);
            changed = true;
        } else if (key == "w_size") {
            next.weights.sizePenalty = std::strtod(val.c_str(), nullptr);
            changed = true;
        }
    }
    if (changed) config_ = next;
    return changed;
}

bool TextureManager::loadDebugConfigFromFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    return applyDebugConfigText(ss.str());
}

std::string TextureManager::formatConfigSummary() const {
    char buf[320];
    const int decayPct = static_cast<int>(config_.weights.sceneTransitionDecay * 100.0 + 0.5);
    std::snprintf(buf, sizeof(buf),
                  "[TexMgr:config] mode=%s xbox=%d x360=%d gpuBudget=%zuKB cpuBudget=%zuKB compBudget=%zuKB combBudget=%zuKB minComp=%zuKB preload=%d(spec=%d) compress=%d halfLife=%llu sceneDecay=%d.%02d",
                  policyModeName(config_.policyMode),
                  config_.enableExperimentalXbox ? 1 : 0,
                  config_.enableExperimentalXbox360 ? 1 : 0,
                  config_.gpuBudgetBytes / 1024u,
                  config_.cpuDecodedBudgetBytes / 1024u,
                  config_.cpuCompressedBudgetBytes / 1024u,
                  config_.combinedBudgetBytes / 1024u,
                  config_.minCompressBytes / 1024u,
                  config_.enablePreload ? 1 : 0,
                  config_.enableSpeculativePreload ? 1 : 0,
                  config_.enableLosslessCompression ? 1 : 0,
                  static_cast<unsigned long long>(config_.weights.recencyHalfLifeTicks),
                  decayPct / 100,
                  decayPct % 100);
    return std::string(buf);
}

std::string TextureManager::formatTelemetryLine(const char *reason) const {
    char buf[512];
    const auto &t = telemetry_;
    std::snprintf(buf, sizeof(buf),
                  "[TexMgr:%s] mode=%s tick=%llu scene=%llu inv=%zu gpu=%zu/%zu(%zu) pin=%zu(%zu)/ev=%zu ov=%zu/%zu/%llu cpu=%zu/%zu(%zu) comp=%zu/%zu(%zu) hit=%llu miss=%llu up=%llu/%llu dec=%lluus prep=%lluus gpuUp=%lluus rwall=%lluus(n=%llu,f=%llu) evGpu=%llu/%llu evCpu=%llu pre=%llu/%llu/%llu/%llu/%llu z=%llu/%llu/%llu/%llu(%llu/%lluus) oom=%llu wait=%llu/%lluus budget=%zu evBy=%llu/%llu/%llu/%llu/%llu",
                  reason ? reason : "interval",
                  policyModeName(config_.policyMode),
                  static_cast<unsigned long long>(t.tick),
                  static_cast<unsigned long long>(t.sceneTransitions),
                  t.discoveredAssets,
                  t.gpuResidentBytes,
                  t.peakGpuResidentBytes,
                  t.gpuResidentCount,
                  t.pinnedGpuBytes,
                  t.pinnedGpuCount,
                  t.evictableGpuBytes,
                  t.peakTemporaryOvershootBytes,
                  t.peakPinnedOvercommitBytes,
                  static_cast<unsigned long long>(t.unexpectedBudgetViolationCount),
                  t.cpuDecodedBytes,
                  t.peakCpuDecodedBytes,
                  t.cpuDecodedCount,
                  t.cpuCompressedBytes,
                  t.peakCpuCompressedBytes,
                  t.cpuCompressedCount,
                  static_cast<unsigned long long>(t.cacheHits),
                  static_cast<unsigned long long>(t.cacheMisses),
                  static_cast<unsigned long long>(t.uploads),
                  static_cast<unsigned long long>(t.uploadedBytes),
                  static_cast<unsigned long long>(t.restoreDecodeUs),
                  static_cast<unsigned long long>(t.gpuUploadPrepUs),
                  static_cast<unsigned long long>(t.restoreUploadUs),
                  static_cast<unsigned long long>(t.totalRestoreWallUs),
                  static_cast<unsigned long long>(t.restoreCount),
                  static_cast<unsigned long long>(t.restoreFailures),
                  static_cast<unsigned long long>(t.evictionsGpu),
                  static_cast<unsigned long long>(t.evictionBytesGpu),
                  static_cast<unsigned long long>(t.evictionsCpu),
                  static_cast<unsigned long long>(t.preloadQueued),
                  static_cast<unsigned long long>(t.preloadExecuted),
                  static_cast<unsigned long long>(t.preloadHits),
                  static_cast<unsigned long long>(t.preloadWaste),
                  static_cast<unsigned long long>(t.preloadCancelled),
                  static_cast<unsigned long long>(t.compressSuccesses),
                  static_cast<unsigned long long>(t.compressAttempts),
                  static_cast<unsigned long long>(t.compressSkippedIncompressible),
                  static_cast<unsigned long long>(t.decompressCount),
                  static_cast<unsigned long long>(t.compressUs),
                  static_cast<unsigned long long>(t.decompressUs),
                  static_cast<unsigned long long>(t.allocationFailures),
                  static_cast<unsigned long long>(t.gpuWaits),
                  static_cast<unsigned long long>(t.gpuWaitUs),
                  config_.gpuBudgetBytes,
                  static_cast<unsigned long long>(t.evictionsGpuBudget),
                  static_cast<unsigned long long>(t.evictionsGpuCombined),
                  static_cast<unsigned long long>(t.evictionsGpuHeadroom),
                  static_cast<unsigned long long>(t.evictionsGpuReclaim),
                  static_cast<unsigned long long>(t.evictionsGpuLifecycle));
    return std::string(buf);
}

void TextureManager::onSceneTransition(const std::string &newBackdropAssetId) {
    ++telemetry_.sceneTransitions;
    const double decay = std::clamp(config_.weights.sceneTransitionDecay, 0.0, 1.0);
    for (auto &[id, entry] : entries_) {
        if (!newBackdropAssetId.empty() && id == newBackdropAssetId) {
            entry.sceneLocality = 1.0;
            entry.role = AssetRole::Backdrop;
            continue;
        }
        entry.sceneLocality *= decay;
        // Scale down accumulated frequency so past-scene hot assets can be displaced
        // cleanly by the new working set without dropping active pins.
        entry.accessCount = static_cast<uint64_t>(std::max(1.0, static_cast<double>(entry.accessCount) * decay));
        if (entry.role == AssetRole::Backdrop && id != newBackdropAssetId) {
            entry.role = AssetRole::SpriteAlternate;
        }
    }
    if (config_.enablePreload) {
        for (auto &req : preloadQueue_) {
            if (req.speculative && req.assetId != newBackdropAssetId) {
                req.cancelled = true;
                ++telemetry_.preloadCancelled;
            }
        }
        preloadQueue_.erase(
            std::remove_if(preloadQueue_.begin(), preloadQueue_.end(), [](const PreloadRequest &r) { return r.cancelled; }),
            preloadQueue_.end());
    }
}

void TextureManager::resetAll() {
    entries_.clear();
    residentOrder_.clear();
    preloadQueue_.clear();
    spriteLastCostumeIdx_.clear();
    compressedBackings_.clear();
    projectKey_.clear();
    scanCursor_ = 0;
    nextPreloadSeq_ = 1;
    const uint64_t nextGen = telemetry_.projectGeneration;
    telemetry_ = TextureManagerTelemetry{};
    telemetry_.projectGeneration = nextGen;
}

void TextureManager::beginProject(const std::string &projectKey) {
    endProject();
    projectKey_ = projectKey;
    ++telemetry_.projectGeneration;
}

void TextureManager::endProject() {
    if (backend_) {
        backend_->onProjectUnload();
    }
    cancelAllPreloads();
    spriteLastCostumeIdx_.clear();
    compressedBackings_.clear();
    entries_.clear();
    residentOrder_.clear();
    projectKey_.clear();
    scanCursor_ = 0;
    telemetry_.discoveredAssets = 0;
    telemetry_.gpuResidentCount = 0;
    telemetry_.pinnedGpuCount = 0;
    telemetry_.cpuDecodedCount = 0;
    telemetry_.cpuCompressedCount = 0;
    telemetry_.cpuDecodedBytes = 0;
    telemetry_.cpuCompressedBytes = 0;
    telemetry_.gpuResidentBytes = 0;
    telemetry_.pinnedGpuBytes = 0;
    telemetry_.evictableGpuBytes = 0;
    telemetry_.combinedWorkingSetBytes = 0;
    telemetry_.temporaryOvershootBytes = 0;
    telemetry_.pinnedOvercommitBytes = 0;
    telemetry_.unexpectedBudgetViolationBytes = 0;
}

void TextureManager::advanceTick(uint64_t delta) {
    telemetry_.tick += delta;
}

void TextureManager::registerAsset(const std::string &assetId,
                                   const std::string &spriteName,
                                   AssetRole role,
                                   AssetFormatKind format,
                                   uint32_t costumeIndex,
                                   bool addRef) {
    if (assetId.empty() || !config_.instrumentationEnabled) return;
    auto [it, inserted] = entries_.try_emplace(assetId);
    TextureAssetEntry &e = it->second;
    if (inserted) {
        e.assetId = assetId;
        e.spriteName = spriteName;
        e.projectGeneration = telemetry_.projectGeneration;
        e.role = role;
        e.format = format;
        e.costumeIndex = costumeIndex;
        e.refCount = addRef ? 1u : 0u;
        ++telemetry_.discoveredAssets;
        return;
    }

    if (addRef) ++e.refCount;
    e.projectGeneration = telemetry_.projectGeneration;
    // Retain higher-priority role when an asset is shared across multiple sprites/costumes.
    if (rolePriorityRank(role) < rolePriorityRank(e.role)) {
        e.role = role;
        e.spriteName = spriteName;
    }
}

void TextureManager::unregisterAssetRef(const std::string &assetId) {
    auto it = entries_.find(assetId);
    if (it == entries_.end()) return;
    if (it->second.refCount > 0) --it->second.refCount;
    if (it->second.refCount == 0 && !it->second.hasGpuResident && !it->second.hasCpuDecoded && !it->second.hasCpuCompressed) {
        touchResidentList(assetId, false);
        entries_.erase(it);
        if (telemetry_.discoveredAssets > 0) --telemetry_.discoveredAssets;
    }
}

void TextureManager::setAssetRole(const std::string &assetId, AssetRole role) {
    auto it = entries_.find(assetId);
    if (it != entries_.end()) {
        it->second.role = role;
    }
}

void TextureManager::setAssetHasXbtCache(const std::string &assetId, bool hasXbt) {
    auto it = entries_.find(assetId);
    if (it != entries_.end()) {
        it->second.hasXbtCache = hasXbt;
    }
}

void TextureManager::setPinFlags(const std::string &assetId, uint32_t flags, bool enabled) {
    auto it = entries_.find(assetId);
    if (it == entries_.end()) return;
    if (enabled) it->second.pinMask |= flags;
    else it->second.pinMask &= ~flags;
    refreshPinAndBudgetMetrics();
}

void TextureManager::clearPinFlagsAll(uint32_t flags) {
    for (auto &[_, entry] : entries_) {
        entry.pinMask &= ~flags;
    }
    refreshPinAndBudgetMetrics();
}

void TextureManager::clearPinMask(const std::string &assetId) {
    auto it = entries_.find(assetId);
    if (it != entries_.end()) {
        it->second.pinMask = TEXTURE_PIN_NONE;
        refreshPinAndBudgetMetrics();
    }
}

void TextureManager::updateByteAccounting(const TextureAssetEntry &before, const TextureAssetEntry &after) {
    auto adjustCountAndBytes = [](bool wasPresent, bool isPresent, size_t oldBytes, size_t newBytes,
                                  size_t &count, size_t &totalBytes) {
        if (!wasPresent && isPresent) ++count;
        else if (wasPresent && !isPresent && count > 0) --count;
        if (newBytes >= oldBytes) totalBytes += (newBytes - oldBytes);
        else totalBytes -= std::min(totalBytes, oldBytes - newBytes);
    };

    adjustCountAndBytes(before.hasCpuDecoded, after.hasCpuDecoded, before.cpuDecodedBytes, after.cpuDecodedBytes,
                        telemetry_.cpuDecodedCount, telemetry_.cpuDecodedBytes);
    adjustCountAndBytes(before.hasCpuCompressed, after.hasCpuCompressed, before.cpuCompressedBytes, after.cpuCompressedBytes,
                        telemetry_.cpuCompressedCount, telemetry_.cpuCompressedBytes);
    adjustCountAndBytes(before.hasGpuResident, after.hasGpuResident, before.gpuResidentBytes, after.gpuResidentBytes,
                        telemetry_.gpuResidentCount, telemetry_.gpuResidentBytes);
    refreshPinAndBudgetMetrics();
    updatePeakMemory();
}

void TextureManager::refreshPinAndBudgetMetrics(const std::string &protectedAssetId, bool postEnforceCheck) {
    size_t pinnedBytes = 0;
    size_t pinnedCount = 0;
    size_t evictableNonProtected = 0;
    for (const auto &id : residentOrder_) {
        auto it = entries_.find(id);
        if (it == entries_.end()) continue;
        const auto &e = it->second;
        if (!e.hasGpuResident) continue;
        if (e.pinMask != TEXTURE_PIN_NONE || (backend_ && !backend_->canReleaseGpuSafely(id))) {
            pinnedBytes += e.gpuResidentBytes;
            ++pinnedCount;
        } else if (protectedAssetId.empty() || id != protectedAssetId) {
            evictableNonProtected += e.gpuResidentBytes;
        }
    }
    telemetry_.pinnedGpuBytes = pinnedBytes;
    telemetry_.pinnedGpuCount = pinnedCount;
    telemetry_.evictableGpuBytes =
        telemetry_.gpuResidentBytes > pinnedBytes ? (telemetry_.gpuResidentBytes - pinnedBytes) : 0;

    if (config_.gpuBudgetBytes > 0 && telemetry_.gpuResidentBytes > config_.gpuBudgetBytes) {
        telemetry_.pinnedOvercommitBytes =
            pinnedBytes > config_.gpuBudgetBytes ? (pinnedBytes - config_.gpuBudgetBytes) : 0;
        const size_t totalOver = telemetry_.gpuResidentBytes - config_.gpuBudgetBytes;
        telemetry_.temporaryOvershootBytes =
            totalOver > telemetry_.pinnedOvercommitBytes ? (totalOver - telemetry_.pinnedOvercommitBytes) : 0;
    } else {
        telemetry_.pinnedOvercommitBytes = 0;
        telemetry_.temporaryOvershootBytes = 0;
    }
    telemetry_.peakPinnedOvercommitBytes =
        std::max(telemetry_.peakPinnedOvercommitBytes, telemetry_.pinnedOvercommitBytes);
    telemetry_.peakTemporaryOvershootBytes =
        std::max(telemetry_.peakTemporaryOvershootBytes, telemetry_.temporaryOvershootBytes);

    if (postEnforceCheck) {
        if (config_.gpuBudgetBytes > 0 &&
            telemetry_.gpuResidentBytes > config_.gpuBudgetBytes &&
            evictableNonProtected > 0) {
            const size_t violation = std::min(evictableNonProtected, telemetry_.gpuResidentBytes - config_.gpuBudgetBytes);
            telemetry_.unexpectedBudgetViolationBytes = violation;
            ++telemetry_.unexpectedBudgetViolationCount;
        } else {
            telemetry_.unexpectedBudgetViolationBytes = 0;
        }
    }
}

void TextureManager::updatePeakMemory() {
    telemetry_.peakCpuDecodedBytes = std::max(telemetry_.peakCpuDecodedBytes, telemetry_.cpuDecodedBytes);
    telemetry_.peakCpuCompressedBytes = std::max(telemetry_.peakCpuCompressedBytes, telemetry_.cpuCompressedBytes);
    telemetry_.peakGpuResidentBytes = std::max(telemetry_.peakGpuResidentBytes, telemetry_.gpuResidentBytes);
    const size_t combined = telemetry_.cpuDecodedBytes + telemetry_.cpuCompressedBytes + telemetry_.gpuResidentBytes;
    telemetry_.combinedWorkingSetBytes = combined;
    telemetry_.peakCombinedBytes = std::max(telemetry_.peakCombinedBytes, combined);
}

void TextureManager::touchResidentList(const std::string &assetId, bool resident) {
    auto it = entries_.find(assetId);
    const bool alreadyListed = (it != entries_.end()) ? it->second.inResidentList : false;
    if (resident == alreadyListed) return;

    if (resident) {
        residentOrder_.push_back(assetId);
        if (it != entries_.end()) it->second.inResidentList = true;
        return;
    }

    auto pos = std::find(residentOrder_.begin(), residentOrder_.end(), assetId);
    if (pos != residentOrder_.end()) {
        const size_t removedIdx = static_cast<size_t>(pos - residentOrder_.begin());
        residentOrder_.erase(pos);
        if (scanCursor_ > removedIdx && scanCursor_ > 0) --scanCursor_;
        if (scanCursor_ >= residentOrder_.size()) scanCursor_ = 0;
    }
    if (it != entries_.end()) it->second.inResidentList = false;
}

void TextureManager::recordDecode(const std::string &assetId,
                                  uint32_t width,
                                  uint32_t height,
                                  float scale,
                                  size_t cpuBytes,
                                  uint64_t durationUs,
                                  bool isRestore) {
    if (assetId.empty() || !config_.instrumentationEnabled) return;
    auto &e = entries_[assetId];
    if (e.assetId.empty()) {
        e.assetId = assetId;
        e.projectGeneration = telemetry_.projectGeneration;
        ++telemetry_.discoveredAssets;
    }
    const TextureAssetEntry before = e;
    e.width = width;
    e.height = height;
    e.scale = scale;
    e.hasCpuDecoded = (cpuBytes > 0);
    e.cpuDecodedBytes = cpuBytes;
    ++e.decodeCount;
    if (e.estimatedDecodeUs == 0.0) e.estimatedDecodeUs = static_cast<double>(durationUs);
    else e.estimatedDecodeUs = 0.7 * e.estimatedDecodeUs + 0.3 * static_cast<double>(durationUs);
    if (isRestore) ++e.cpuRestoreCount;

    ++telemetry_.decodes;
    telemetry_.decodeUs += durationUs;
    if (isRestore) telemetry_.restoreDecodeUs += durationUs;
    updateByteAccounting(before, e);
    touchResidentList(assetId, e.hasGpuResident || e.hasCpuDecoded);
}

void TextureManager::recordGpuUpload(const std::string &assetId, size_t gpuBytes, uint64_t uploadUs, uint64_t prepUs, bool isRestore) {
    if (assetId.empty() || !config_.instrumentationEnabled) return;
    auto &e = entries_[assetId];
    if (e.assetId.empty()) {
        e.assetId = assetId;
        e.projectGeneration = telemetry_.projectGeneration;
        ++telemetry_.discoveredAssets;
    }
    const TextureAssetEntry before = e;
    e.hasGpuResident = (gpuBytes > 0);
    e.gpuResidentBytes = gpuBytes;
    ++e.uploadCount;
    e.lastAccessTick = telemetry_.tick;
    if (e.estimatedUploadPrepUs == 0.0) e.estimatedUploadPrepUs = static_cast<double>(prepUs);
    else e.estimatedUploadPrepUs = 0.7 * e.estimatedUploadPrepUs + 0.3 * static_cast<double>(prepUs);
    if (e.estimatedUploadUs == 0.0) e.estimatedUploadUs = static_cast<double>(uploadUs);
    else e.estimatedUploadUs = 0.7 * e.estimatedUploadUs + 0.3 * static_cast<double>(uploadUs);
    if (isRestore || e.evictCount > 0) ++e.gpuRestoreCount;

    ++telemetry_.uploads;
    telemetry_.uploadedBytes += gpuBytes;
    telemetry_.gpuUploadPrepUs += prepUs;
    telemetry_.uploadUs += uploadUs;
    if (isRestore) telemetry_.restoreUploadUs += uploadUs;
    updateByteAccounting(before, e);
    touchResidentList(assetId, e.hasGpuResident || e.hasCpuDecoded);
}

void TextureManager::recordRestoreEvent(const std::string &assetId, RestorePathKind path, bool success, uint64_t wallUs) {
    if (!config_.instrumentationEnabled) return;
    TextureAssetEntry *e = assetId.empty() ? nullptr : findMutableAsset(assetId);
    if (!success) {
        ++telemetry_.restoreFailures;
        if (e) ++e->restoreFailureCount;
        return;
    }
    ++telemetry_.restoreCount;
    telemetry_.totalRestoreWallUs += wallUs;
    telemetry_.restoreLatencyUs = telemetry_.totalRestoreWallUs;
    switch (path) {
    case RestorePathKind::GpuFromCpuPixels: ++telemetry_.gpuOnlyRestores; break;
    case RestorePathKind::CompressedBacking: ++telemetry_.compressedRestores; break;
    case RestorePathKind::SvgReraster: ++telemetry_.svgRestores; break;
    case RestorePathKind::XbtCache: ++telemetry_.xbtRestores; break;
    case RestorePathKind::SourceDecode: ++telemetry_.sourceReloadRestores; break;
    case RestorePathKind::Initial: break;
    }
    if (e) {
        e->lastRestoreSource = path;
        if (e->estimatedRestoreUs == 0.0) e->estimatedRestoreUs = static_cast<double>(wallUs);
        else e->estimatedRestoreUs = 0.7 * e->estimatedRestoreUs + 0.3 * static_cast<double>(wallUs);
        if (path == RestorePathKind::XbtCache) {
            e->hasXbtCache = true;
            if (e->estimatedXbtRestoreUs == 0.0) e->estimatedXbtRestoreUs = static_cast<double>(wallUs);
            else e->estimatedXbtRestoreUs = 0.7 * e->estimatedXbtRestoreUs + 0.3 * static_cast<double>(wallUs);
        }
    }
}

void TextureManager::recordAccess(const std::string &assetId, bool isResidentHit) {
    if (assetId.empty() || !config_.instrumentationEnabled) return;
    auto it = entries_.find(assetId);
    if (it == entries_.end()) {
        registerAsset(assetId, "", AssetRole::SpriteAlternate, AssetFormatKind::Raster, 0, false);
        it = entries_.find(assetId);
    }
    TextureAssetEntry &e = it->second;
    if (e.accessCount > 0 && telemetry_.tick >= e.lastAccessTick) {
        const double delta = static_cast<double>(telemetry_.tick - e.lastAccessTick);
        e.emaUseInterval = (e.emaUseInterval == 0.0) ? delta : (0.75 * e.emaUseInterval + 0.25 * delta);
    }
    ++e.accessCount;
    e.lastAccessTick = telemetry_.tick;
    e.sceneLocality = 1.0;
    if (isResidentHit) {
        ++telemetry_.cacheHits;
        if (e.preloaded && !e.preloadConsumed) {
            e.preloadConsumed = true;
            ++telemetry_.preloadHits;
        }
    } else {
        ++telemetry_.cacheMisses;
    }
}

void TextureManager::recordGpuEviction(const std::string &assetId, EvictionReason reason) {
    auto it = entries_.find(assetId);
    if (it == entries_.end()) return;
    const TextureAssetEntry before = it->second;
    if (!before.hasGpuResident) return;
    it->second.hasGpuResident = false;
    it->second.gpuResidentBytes = 0;
    ++it->second.evictCount;
    if (it->second.preloaded && !it->second.preloadConsumed) {
        it->second.preloadConsumed = true;
        ++telemetry_.preloadWaste;
    }
    ++telemetry_.evictionsGpu;
    telemetry_.evictionBytesGpu += before.gpuResidentBytes;
    const EvictionReason effective = hasActiveEvictionReason_ ? activeEvictionReason_ : reason;
    switch (effective) {
    case EvictionReason::BudgetPressure: ++telemetry_.evictionsGpuBudget; break;
    case EvictionReason::CombinedPressure: ++telemetry_.evictionsGpuCombined; break;
    case EvictionReason::HeadroomPressure: ++telemetry_.evictionsGpuHeadroom; break;
    case EvictionReason::AllocationReclaim: ++telemetry_.evictionsGpuReclaim; break;
    case EvictionReason::Lifecycle: ++telemetry_.evictionsGpuLifecycle; break;
    }
    updateByteAccounting(before, it->second);
    touchResidentList(assetId, it->second.hasGpuResident || it->second.hasCpuDecoded);
}

void TextureManager::recordCpuEviction(const std::string &assetId) {
    auto it = entries_.find(assetId);
    if (it == entries_.end()) return;
    const TextureAssetEntry before = it->second;
    if (!before.hasCpuDecoded) return;
    it->second.hasCpuDecoded = false;
    it->second.cpuDecodedBytes = 0;
    ++telemetry_.evictionsCpu;
    telemetry_.evictionBytesCpu += before.cpuDecodedBytes;
    updateByteAccounting(before, it->second);
    touchResidentList(assetId, it->second.hasGpuResident || it->second.hasCpuDecoded);
}

void TextureManager::recordAllocationFailure() {
    ++telemetry_.allocationFailures;
}

void TextureManager::recordGpuWait(uint64_t waitUs) {
    ++telemetry_.gpuWaits;
    telemetry_.gpuWaitUs += waitUs;
}

void TextureManager::recordGpuWaits(uint64_t waitCount, uint64_t waitUs) {
    telemetry_.gpuWaits += waitCount;
    telemetry_.gpuWaitUs += waitUs;
}

void TextureManager::recordCompression(const std::string &assetId, size_t compressedBytes, uint64_t durationUs, size_t peakTempBytes) {
    auto it = entries_.find(assetId);
    if (it == entries_.end()) return;
    const TextureAssetEntry before = it->second;
    it->second.compressedAttempted = true;
    it->second.incompressible = false;
    it->second.hasCpuCompressed = (compressedBytes > 0);
    it->second.cpuCompressedBytes = compressedBytes;
    ++it->second.compressCount;

    ++telemetry_.compressAttempts;
    ++telemetry_.compressSuccesses;
    telemetry_.compressUs += durationUs;
    telemetry_.peakTempCompressionBytes = std::max(telemetry_.peakTempCompressionBytes, peakTempBytes);
    updateByteAccounting(before, it->second);
}

void TextureManager::recordCompressionRejected(const std::string &assetId, uint64_t durationUs, size_t peakTempBytes) {
    auto it = entries_.find(assetId);
    if (it != entries_.end()) {
        it->second.compressedAttempted = true;
        it->second.incompressible = true;
    }
    ++telemetry_.compressAttempts;
    ++telemetry_.compressSkippedIncompressible;
    telemetry_.compressUs += durationUs;
    telemetry_.peakTempCompressionBytes = std::max(telemetry_.peakTempCompressionBytes, peakTempBytes);
}

void TextureManager::recordDecompression(const std::string &assetId, size_t restoredBytes, uint64_t durationUs) {
    auto it = entries_.find(assetId);
    if (it != entries_.end()) {
        const TextureAssetEntry before = it->second;
        it->second.hasCpuDecoded = (restoredBytes > 0);
        it->second.cpuDecodedBytes = restoredBytes;
        ++it->second.decompressCount;
        if (it->second.estimatedDecompressUs == 0.0) it->second.estimatedDecompressUs = static_cast<double>(durationUs);
        else it->second.estimatedDecompressUs = 0.7 * it->second.estimatedDecompressUs + 0.3 * static_cast<double>(durationUs);
        // Flag assets whose decompression repeatedly underperforms an alternative decode/XBT restore path,
        // and retire their compressed backing so future restores fall back cleanly to the faster path.
        bool retireSlowBacking = false;
        if (it->second.decompressCount >= 2) {
            const double altUs = (it->second.hasXbtCache && it->second.estimatedXbtRestoreUs > 0.0)
                                     ? it->second.estimatedXbtRestoreUs
                                     : it->second.estimatedDecodeUs;
            if (altUs > 0.0 && it->second.estimatedDecompressUs > altUs * config_.compressDecompressSlowdownMargin) {
                it->second.slowDecompress = true;
                if (it->second.hasCpuCompressed) {
                    compressedBackings_.erase(assetId);
                    it->second.hasCpuCompressed = false;
                    it->second.cpuCompressedBytes = 0;
                    retireSlowBacking = true;
                }
            }
        }
        (void)retireSlowBacking;
        updateByteAccounting(before, it->second);
        touchResidentList(assetId, it->second.hasGpuResident || it->second.hasCpuDecoded);
    }
    ++telemetry_.decompressCount;
    telemetry_.decompressUs += durationUs;
}

double TextureManager::computeRetainScore(const TextureAssetEntry &entry) const {
    auto log2Safe = [](double v) -> double {
        // NXDK PDCLib's log2() triggers assert(0); compute via std::log * (1/ln(2)).
        constexpr double kInvLn2 = 1.44269504088896340736;
        return (v > 0.0) ? (std::log(v) * kInvLn2) : 0.0;
    };
    const uint64_t age = telemetry_.tick >= entry.lastAccessTick ? (telemetry_.tick - entry.lastAccessTick) : 0;
    const double halfLife = static_cast<double>(std::max<uint64_t>(1, config_.weights.recencyHalfLifeTicks));
    const double recencyTerm = 1.0 / (1.0 + static_cast<double>(age) / halfLife);
    // Conservative fallback during cold start or when telemetry metadata is absent: rely strictly on recency + size.
    const double stageSumUs = entry.estimatedDecodeUs + entry.estimatedUploadPrepUs + entry.estimatedUploadUs;
    const double restoreUs = std::max(entry.estimatedRestoreUs, stageSumUs);
    if (telemetry_.tick < 4 && restoreUs <= 0.0 && entry.accessCount <= 1 && entry.role == AssetRole::SpriteAlternate) {
        return config_.weights.recency * recencyTerm;
    }
    // Idle fade prevents dead expensive/high-frequency assets from starving a new tight working set.
    const double idleScale = 1.0 / (1.0 + static_cast<double>(age) / std::max(1.0, config_.weights.idleFadeTicks));
    const double freqTerm = (log2Safe(1.0 + static_cast<double>(entry.accessCount)) / 8.0) * idleScale;
    const double restoreCostTerm = (log2Safe(1.0 + restoreUs / 100.0) / 8.0) * idleScale;
    const size_t roleIdx = std::min<size_t>(static_cast<size_t>(entry.role), 4);
    const double baseRole = config_.weights.roleImportance[roleIdx];
    const double importanceTerm = (entry.role == AssetRole::System) ? baseRole : (baseRole * entry.sceneLocality * idleScale);
    const double localityTerm = (entry.projectGeneration == telemetry_.projectGeneration) ? (entry.sceneLocality * idleScale) : 0.0;
    const size_t bytes = std::max(entry.gpuResidentBytes, entry.cpuDecodedBytes);
    const double sizePenaltyTerm = log2Safe(1.0 + static_cast<double>(bytes) / 4096.0) / 10.0;

    return config_.weights.recency * recencyTerm +
           config_.weights.frequency * freqTerm +
           config_.weights.restoreCost * restoreCostTerm +
           config_.weights.importance * importanceTerm +
           config_.weights.projectLocality * localityTerm -
           config_.weights.sizePenalty * sizePenaltyTerm;
}

bool TextureManager::selectEvictionCandidate(bool forGpu,
                                             EvictionDecision &outDecision,
                                             const std::string &protectedAssetId,
                                             const std::unordered_set<std::string> *skipIds) const {
    if (residentOrder_.empty()) return false;

    const size_t total = residentOrder_.size();
    const size_t limit = (config_.maxEvictionScan == 0 || config_.maxEvictionScan >= total) ? total : config_.maxEvictionScan;
    if (scanCursor_ >= total) scanCursor_ = 0;

    bool found = false;
    double bestScore = std::numeric_limits<double>::max();
    uint64_t bestTick = std::numeric_limits<uint64_t>::max();
    std::string bestId;
    size_t bestGpuBytes = 0;
    size_t bestCpuBytes = 0;

    size_t inspected = 0;
    for (size_t offset = 0; offset < total && inspected < limit; ++offset) {
        const size_t idx = (scanCursor_ + offset) % total;
        const std::string &id = residentOrder_[idx];
        if (!protectedAssetId.empty() && id == protectedAssetId) continue;
        if (skipIds && skipIds->count(id) != 0) continue;

        auto it = entries_.find(id);
        if (it == entries_.end()) continue;
        const TextureAssetEntry &e = it->second;
        if (e.pinMask != TEXTURE_PIN_NONE) continue;
        if (forGpu && !e.hasGpuResident) continue;
        if (!forGpu && !e.hasCpuDecoded) continue;

        ++inspected;
        const double score = (config_.policyMode == ResidencyPolicyMode::LRU)
                                 ? static_cast<double>(e.lastAccessTick)
                                 : computeRetainScore(e);

        const bool isLower = !found ||
                             (score < bestScore - 1e-12) ||
                             (std::abs(score - bestScore) <= 1e-12 &&
                              (e.lastAccessTick < bestTick || (e.lastAccessTick == bestTick && id < bestId)));
        if (isLower) {
            found = true;
            bestScore = score;
            bestTick = e.lastAccessTick;
            bestId = id;
            bestGpuBytes = e.gpuResidentBytes;
            bestCpuBytes = e.cpuDecodedBytes;
        }
    }

    if (total > 0) {
        scanCursor_ = (scanCursor_ + limit) % total;
    }
    if (!found) return false;

    outDecision.assetId = bestId;
    outDecision.retainScore = bestScore;
    outDecision.gpuBytes = bestGpuBytes;
    outDecision.cpuBytes = bestCpuBytes;
    return true;
}

size_t TextureManager::enforceBudgets(const EvictGpuFn &evictGpu, const EvictCpuFn &evictCpu, const std::string &protectedAssetId) {
    if (config_.policyMode == ResidencyPolicyMode::Legacy) return 0;

    size_t evictedCount = 0;
    ScopedEvictionReason reasonScope(activeEvictionReason_, hasActiveEvictionReason_, EvictionReason::BudgetPressure);
    while (config_.gpuBudgetBytes > 0 && telemetry_.gpuResidentBytes > config_.gpuBudgetBytes && evictGpu) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(true, decision, protectedAssetId)) break;
        auto it = entries_.find(decision.assetId);
        if (it == entries_.end()) break;
        const size_t beforeGpu = telemetry_.gpuResidentBytes;
        evictGpu(decision.assetId, it->second);
        recordGpuEviction(decision.assetId);
        ++evictedCount;
        // Guard against a no-op callback stalling the loop forever.
        if (telemetry_.gpuResidentBytes >= beforeGpu) break;
    }

    while (config_.cpuDecodedBudgetBytes > 0 && telemetry_.cpuDecodedBytes > config_.cpuDecodedBudgetBytes && evictCpu) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(false, decision, protectedAssetId)) break;
        auto it = entries_.find(decision.assetId);
        if (it == entries_.end()) break;
        const size_t beforeCpu = telemetry_.cpuDecodedBytes;
        evictCpu(decision.assetId, it->second);
        recordCpuEviction(decision.assetId);
        ++evictedCount;
        if (telemetry_.cpuDecodedBytes >= beforeCpu) break;
    }

    // Unified-memory pressure enforcement (Original Xbox): compressed CPU backing counts
    // against total physical RAM alongside GPU allocations and uncompressed CPU surfaces.
    reasonScope.set(EvictionReason::CombinedPressure);
    while (config_.combinedBudgetBytes > 0 &&
           (telemetry_.gpuResidentBytes + telemetry_.cpuDecodedBytes + telemetry_.cpuCompressedBytes) > config_.combinedBudgetBytes) {
        bool progressed = false;
        EvictionDecision decision;
        if (evictCpu && selectEvictionCandidate(false, decision, protectedAssetId)) {
            if (auto it = entries_.find(decision.assetId); it != entries_.end()) {
                const size_t beforeComb = telemetry_.combinedWorkingSetBytes;
                evictCpu(decision.assetId, it->second);
                recordCpuEviction(decision.assetId);
                ++evictedCount;
                progressed = telemetry_.combinedWorkingSetBytes < beforeComb;
            }
        }
        if (!progressed && evictGpu && selectEvictionCandidate(true, decision, protectedAssetId)) {
            if (auto it = entries_.find(decision.assetId); it != entries_.end()) {
                const size_t beforeGpu = telemetry_.gpuResidentBytes;
                evictGpu(decision.assetId, it->second);
                recordGpuEviction(decision.assetId);
                ++evictedCount;
                progressed = telemetry_.gpuResidentBytes < beforeGpu;
            }
        }
        if (!progressed && !compressedBackings_.empty()) {
            // Reclaim oldest unpinned compressed backing if combined unified RAM still exceeds cap.
            std::string victim;
            uint64_t oldestTick = std::numeric_limits<uint64_t>::max();
            for (const auto &[id, _] : compressedBackings_) {
                if (!protectedAssetId.empty() && id == protectedAssetId) continue;
                const auto ent = entries_.find(id);
                if (ent != entries_.end() && ent->second.pinMask != TEXTURE_PIN_NONE) continue;
                const uint64_t tk = (ent != entries_.end()) ? ent->second.lastAccessTick : 0;
                if (victim.empty() || tk < oldestTick || (tk == oldestTick && id < victim)) {
                    victim = id;
                    oldestTick = tk;
                }
            }
            if (!victim.empty()) {
                eraseCompressedBacking(victim);
                ++evictedCount;
                progressed = true;
            }
        }
        if (!progressed) break;
    }

    refreshPinAndBudgetMetrics(protectedAssetId, true);
    return evictedCount;
}

size_t TextureManager::ensureGpuHeadroom(size_t upcomingBytes, const EvictGpuFn &evictGpu, const std::string &protectedAssetId) {
    if (config_.policyMode == ResidencyPolicyMode::Legacy || config_.gpuBudgetBytes == 0 || !evictGpu) return 0;
    ScopedEvictionReason reasonScope(activeEvictionReason_, hasActiveEvictionReason_, EvictionReason::BudgetPressure);
    size_t evictedCount = 0;
    while (telemetry_.gpuResidentBytes + upcomingBytes > config_.gpuBudgetBytes) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(true, decision, protectedAssetId)) break;
        auto it = entries_.find(decision.assetId);
        if (it == entries_.end()) break;
        evictGpu(decision.assetId, it->second);
        recordGpuEviction(decision.assetId);
        ++evictedCount;
    }
    return evictedCount;
}

bool TextureManager::reclaimGpuForAllocation(size_t neededBytes, const EvictGpuFn &evictGpu, const std::string &protectedAssetId) {
    if (config_.policyMode == ResidencyPolicyMode::Legacy || !evictGpu) return false;
    ScopedEvictionReason reasonScope(activeEvictionReason_, hasActiveEvictionReason_, EvictionReason::AllocationReclaim);
    size_t freed = 0;
    while (freed < neededBytes) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(true, decision, protectedAssetId)) break;
        auto it = entries_.find(decision.assetId);
        if (it == entries_.end()) break;
        const size_t bytesBefore = it->second.gpuResidentBytes;
        evictGpu(decision.assetId, it->second);
        recordGpuEviction(decision.assetId);
        freed += bytesBefore;
    }
    return freed >= neededBytes;
}

size_t TextureManager::enforceBackendBudgets(const std::string &protectedAssetId) {
    if (!backend_ || config_.policyMode == ResidencyPolicyMode::Legacy) return 0;

    std::unordered_set<std::string> refusedGpu;
    std::unordered_set<std::string> refusedCpu;
    auto tryBackendGpuEvict = [&](const std::string &assetId) -> bool {
        if (!backend_->canReleaseGpuSafely(assetId)) {
            ++telemetry_.backendReleaseRefusals;
            refusedGpu.insert(assetId);
            return false;
        }
        const auto res = backend_->releaseGpuResource(assetId);
        if (!res.ok) {
            if (res.refusedUnsafe) ++telemetry_.backendReleaseRefusals;
            refusedGpu.insert(assetId);
            return false;
        }
        recordGpuEviction(assetId);
        return true;
    };
    auto tryBackendCpuReclaim = [&](const std::string &assetId) -> bool {
        const auto res = backend_->reclaimCpuResource(assetId, config_.enableLosslessCompression);
        if (!res.ok) {
            refusedCpu.insert(assetId);
            return false;
        }
        recordCpuEviction(assetId);
        return true;
    };

    size_t evictedCount = 0;
    ScopedEvictionReason reasonScope(activeEvictionReason_, hasActiveEvictionReason_, EvictionReason::BudgetPressure);
    while (config_.gpuBudgetBytes > 0 && telemetry_.gpuResidentBytes > config_.gpuBudgetBytes) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(true, decision, protectedAssetId, &refusedGpu)) break;
        if (tryBackendGpuEvict(decision.assetId)) ++evictedCount;
    }

    while (config_.cpuDecodedBudgetBytes > 0 && telemetry_.cpuDecodedBytes > config_.cpuDecodedBudgetBytes) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(false, decision, protectedAssetId, &refusedCpu)) break;
        if (tryBackendCpuReclaim(decision.assetId)) ++evictedCount;
    }

    reasonScope.set(EvictionReason::CombinedPressure);
    while (config_.combinedBudgetBytes > 0 &&
           (telemetry_.gpuResidentBytes + telemetry_.cpuDecodedBytes + telemetry_.cpuCompressedBytes) > config_.combinedBudgetBytes) {
        bool progressed = false;
        EvictionDecision decision;
        if (selectEvictionCandidate(false, decision, protectedAssetId, &refusedCpu)) {
            if (tryBackendCpuReclaim(decision.assetId)) {
                ++evictedCount;
                progressed = true;
            }
        }
        if (!progressed && selectEvictionCandidate(true, decision, protectedAssetId, &refusedGpu)) {
            if (tryBackendGpuEvict(decision.assetId)) {
                ++evictedCount;
                progressed = true;
            }
        }
        if (!progressed && !compressedBackings_.empty()) {
            std::string victim;
            uint64_t oldestTick = std::numeric_limits<uint64_t>::max();
            for (const auto &[id, _] : compressedBackings_) {
                if (!protectedAssetId.empty() && id == protectedAssetId) continue;
                const auto ent = entries_.find(id);
                if (ent != entries_.end() && ent->second.pinMask != TEXTURE_PIN_NONE) continue;
                const uint64_t tk = (ent != entries_.end()) ? ent->second.lastAccessTick : 0;
                if (victim.empty() || tk < oldestTick || (tk == oldestTick && id < victim)) {
                    victim = id;
                    oldestTick = tk;
                }
            }
            if (!victim.empty()) {
                eraseCompressedBacking(victim);
                ++evictedCount;
                progressed = true;
            }
        }
        if (!progressed) break;
    }

    // Platform headroom safety valve (reclaims evictable unpinned headroom without blocking GPU sync)
    reasonScope.set(EvictionReason::HeadroomPressure);
    const PlatformMemoryStatus mem = backend_->queryPlatformMemory();
    if (mem.valid && mem.recommendedHeadroomBytes > 0 && mem.availableBytes < mem.recommendedHeadroomBytes) {
        size_t reclaimTarget = mem.recommendedHeadroomBytes - mem.availableBytes;
        size_t reclaimed = 0;
        bool triggered = false;
        while (reclaimed < reclaimTarget) {
            EvictionDecision decision;
            if (!selectEvictionCandidate(true, decision, protectedAssetId, &refusedGpu)) break;
            const size_t freed = std::max<size_t>(decision.gpuBytes, 1);
            if (!tryBackendGpuEvict(decision.assetId)) continue;
            if (!triggered) {
                ++telemetry_.headroomFallbacks;
                triggered = true;
            }
            reclaimed += freed;
            ++evictedCount;
        }
    }

    refreshPinAndBudgetMetrics(protectedAssetId, true);
    return evictedCount;
}

size_t TextureManager::ensureBackendGpuHeadroom(size_t upcomingBytes, const std::string &protectedAssetId) {
    if (!backend_ || config_.policyMode == ResidencyPolicyMode::Legacy || config_.gpuBudgetBytes == 0) return 0;
    ScopedEvictionReason reasonScope(activeEvictionReason_, hasActiveEvictionReason_, EvictionReason::BudgetPressure);
    std::unordered_set<std::string> refusedGpu;
    size_t evictedCount = 0;
    while (telemetry_.gpuResidentBytes + upcomingBytes > config_.gpuBudgetBytes) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(true, decision, protectedAssetId, &refusedGpu)) break;
        if (!backend_->canReleaseGpuSafely(decision.assetId)) {
            ++telemetry_.backendReleaseRefusals;
            refusedGpu.insert(decision.assetId);
            continue;
        }
        const auto res = backend_->releaseGpuResource(decision.assetId);
        if (!res.ok) {
            if (res.refusedUnsafe) ++telemetry_.backendReleaseRefusals;
            refusedGpu.insert(decision.assetId);
            continue;
        }
        recordGpuEviction(decision.assetId);
        ++evictedCount;
    }
    return evictedCount;
}

bool TextureManager::reclaimBackendGpuForAllocation(size_t neededBytes, const std::string &protectedAssetId) {
    if (!backend_ || config_.policyMode == ResidencyPolicyMode::Legacy) return false;
    ScopedEvictionReason reasonScope(activeEvictionReason_, hasActiveEvictionReason_, EvictionReason::AllocationReclaim);
    std::unordered_set<std::string> refusedGpu;
    size_t freed = 0;
    while (freed < neededBytes) {
        EvictionDecision decision;
        if (!selectEvictionCandidate(true, decision, protectedAssetId, &refusedGpu)) break;
        const size_t candidateBytes = decision.gpuBytes;
        if (!backend_->canReleaseGpuSafely(decision.assetId)) {
            ++telemetry_.backendReleaseRefusals;
            refusedGpu.insert(decision.assetId);
            continue;
        }
        const auto res = backend_->releaseGpuResource(decision.assetId);
        if (!res.ok) {
            if (res.refusedUnsafe) ++telemetry_.backendReleaseRefusals;
            refusedGpu.insert(decision.assetId);
            continue;
        }
        recordGpuEviction(decision.assetId);
        freed += res.bytesAffected > 0 ? res.bytesAffected : candidateBytes;
    }
    return freed >= neededBytes;
}

void TextureManager::enqueuePreload(const std::string &assetId,
                                    PreloadPriorityTier tier,
                                    const std::string &spriteName,
                                    size_t estimatedBytes,
                                    bool speculative) {
    if (!config_.enablePreload || assetId.empty()) return;
    if (speculative && !config_.enableSpeculativePreload) return;

    auto it = entries_.find(assetId);
    if (it != entries_.end() && it->second.hasGpuResident) return;

    // Runtime frequency promotion: heavily accessed alternates outrank cold speculative guesses.
    if (it != entries_.end() && it->second.accessCount >= 4 &&
        static_cast<uint8_t>(tier) > static_cast<uint8_t>(PreloadPriorityTier::HotObserved)) {
        tier = PreloadPriorityTier::HotObserved;
    }

    for (auto &existing : preloadQueue_) {
        if (!existing.cancelled && existing.assetId == assetId) {
            if (static_cast<uint8_t>(tier) < static_cast<uint8_t>(existing.tier)) {
                existing.tier = tier;
                existing.speculative = speculative;
                if (!spriteName.empty()) existing.spriteName = spriteName;
            }
            return;
        }
    }

    PreloadRequest req;
    req.assetId = assetId;
    req.spriteName = spriteName;
    req.tier = tier;
    req.estimatedBytes = estimatedBytes;
    req.sequenceId = nextPreloadSeq_++;
    req.speculative = speculative;
    req.cancelled = false;
    preloadQueue_.push_back(std::move(req));
    ++telemetry_.preloadQueued;
}

void TextureManager::scheduleSequentialLookahead(const std::string &spriteName,
                                                 const std::vector<std::string> &costumeIds,
                                                 uint32_t currentIdx) {
    if (!config_.enablePreload || !config_.enableSpeculativePreload || costumeIds.size() <= 1) return;
    if (currentIdx >= costumeIds.size()) return;

    const auto prevIt = spriteLastCostumeIdx_.find(spriteName);
    const bool hasPrev = (prevIt != spriteLastCostumeIdx_.end());
    const bool isSequential = !hasPrev || (((prevIt->second + 1u) % costumeIds.size()) == currentIdx);
    spriteLastCostumeIdx_[spriteName] = currentIdx;

    if (!isSequential) {
        // Runtime observed non-sequential jump: cancel stale speculative predictions for this sprite.
        cancelPreloadsForSprite(spriteName);
        return;
    }

    const uint32_t nextIdx = (currentIdx + 1u) % static_cast<uint32_t>(costumeIds.size());
    const std::string &nextAsset = costumeIds[nextIdx];
    auto entryIt = entries_.find(nextAsset);
    const size_t estBytes = (entryIt != entries_.end() && entryIt->second.width > 0)
                                ? static_cast<size_t>(entryIt->second.width) * entryIt->second.height * 4
                                : 0;
    enqueuePreload(nextAsset, PreloadPriorityTier::LikelyNextSequential, spriteName, estBytes, true);
}

size_t TextureManager::cancelPreloadsForSprite(const std::string &spriteName) {
    size_t cancelled = 0;
    for (auto &req : preloadQueue_) {
        if (!req.cancelled && req.spriteName == spriteName) {
            req.cancelled = true;
            ++cancelled;
            ++telemetry_.preloadCancelled;
        }
    }
    preloadQueue_.erase(
        std::remove_if(preloadQueue_.begin(), preloadQueue_.end(), [](const PreloadRequest &r) { return r.cancelled; }),
        preloadQueue_.end());
    return cancelled;
}

size_t TextureManager::cancelAllPreloads() {
    size_t cancelled = 0;
    for (const auto &req : preloadQueue_) {
        if (!req.cancelled) {
            ++cancelled;
            ++telemetry_.preloadCancelled;
        }
    }
    preloadQueue_.clear();
    return cancelled;
}

size_t TextureManager::pendingPreloadCount() const {
    return preloadQueue_.size();
}

size_t TextureManager::runPreloadStep(const PreloadLoaderFn &loader) {
    if (!config_.enablePreload || config_.policyMode == ResidencyPolicyMode::Legacy || !loader || preloadQueue_.empty()) {
        return 0;
    }

    std::stable_sort(preloadQueue_.begin(), preloadQueue_.end(), [](const PreloadRequest &a, const PreloadRequest &b) {
        if (a.tier != b.tier) return static_cast<uint8_t>(a.tier) < static_cast<uint8_t>(b.tier);
        return a.sequenceId < b.sequenceId;
    });

    const size_t preloadMemCeiling =
        config_.gpuBudgetBytes > 0
            ? static_cast<size_t>(static_cast<double>(config_.gpuBudgetBytes) * std::clamp(config_.maxPreloadGpuFraction, 0.0, 1.0))
            : std::numeric_limits<size_t>::max();

    size_t executed = 0;
    size_t stepBytes = 0;
    size_t cursor = 0;

    while (cursor < preloadQueue_.size() && executed < config_.maxPreloadItemsPerStep) {
        const PreloadRequest req = preloadQueue_[cursor];
        if (req.cancelled) {
            ++cursor;
            continue;
        }
        auto it = entries_.find(req.assetId);
        if (it != entries_.end() && it->second.hasGpuResident) {
            ++cursor;
            continue;
        }
        if (config_.gpuBudgetBytes > 0 && req.speculative && telemetry_.gpuResidentBytes >= preloadMemCeiling) {
            break;
        }
        if (req.estimatedBytes > 0 && telemetry_.gpuResidentBytes + req.estimatedBytes > preloadMemCeiling) {
            break;
        }
        if (req.estimatedBytes > 0 && executed > 0 && stepBytes + req.estimatedBytes > config_.maxPreloadBytesPerStep) {
            break;
        }

        const bool ok = loader(req);
        ++cursor;
        if (ok) {
            ++executed;
            stepBytes += std::max<size_t>(req.estimatedBytes, 1);
            if (auto loadedIt = entries_.find(req.assetId); loadedIt != entries_.end()) {
                loadedIt->second.preloaded = true;
                loadedIt->second.preloadConsumed = false;
            }
            ++telemetry_.preloadExecuted;
        }
    }

    if (cursor > 0) {
        preloadQueue_.erase(preloadQueue_.begin(), preloadQueue_.begin() + static_cast<std::ptrdiff_t>(cursor));
    }
    return executed;
}

bool TextureManager::isCompressionEligible(const std::string &assetId, size_t rawBytes, uint64_t *outEstimatedTempBytes) {
    if (!config_.enableLosslessCompression || assetId.empty() || rawBytes == 0) return false;
    if (rawBytes < config_.minCompressBytes) {
        ++telemetry_.compressSkippedSmall;
        return false;
    }

    auto it = entries_.find(assetId);
    if (it != entries_.end()) {
        const auto &e = it->second;
        if (e.hasCpuCompressed) return true;
        if (e.incompressible) {
            ++telemetry_.compressSkippedIncompressible;
            return false;
        }
        if (e.slowDecompress) {
            ++telemetry_.compressSkippedSlowDecomp;
            return false;
        }
        if (config_.compressSkipFastXbt && e.hasXbtCache && e.format == AssetFormatKind::Raster) {
            const bool hasSlowDecompHist = (e.estimatedXbtRestoreUs > 0.0 && e.estimatedDecompressUs > e.estimatedXbtRestoreUs * config_.compressDecompressSlowdownMargin);
            if (hasSlowDecompHist || e.estimatedDecodeUs <= 2000.0) {
                ++telemetry_.compressSkippedFastAlt;
                return false;
            }
        }
        const bool highCpuPressure =
            (config_.cpuDecodedBudgetBytes > 0) &&
            (telemetry_.cpuDecodedBytes >= static_cast<size_t>(static_cast<double>(config_.cpuDecodedBudgetBytes) * config_.cpuPressureTriggerRatio));
        const bool expensiveSvg = (e.format == AssetFormatKind::SVG && e.estimatedDecodeUs >= 2000.0);
        if (e.accessCount < config_.minCompressAccessCount &&
            e.role == AssetRole::SpriteAlternate &&
            !expensiveSvg &&
            !highCpuPressure) {
            ++telemetry_.compressSkippedCold;
            return false;
        }
    }

    // LzByte/RleRgba32 temporary staging peaks near ~1x raw input buffer.
    const uint64_t estTemp = static_cast<uint64_t>(rawBytes);
    if (outEstimatedTempBytes) *outEstimatedTempBytes = estTemp;
    if (config_.maxTempCompressionBytes > 0 && estTemp > config_.maxTempCompressionBytes) {
        ++telemetry_.compressSkippedTempBudget;
        return false;
    }
    return true;
}

bool TextureManager::compressAssetBacking(const std::string &assetId,
                                          const void *pixels,
                                          uint32_t width,
                                          uint32_t height,
                                          uint32_t pitch) {
    if (!config_.enableLosslessCompression || assetId.empty() || !pixels || width == 0 || height == 0) {
        return false;
    }
    const size_t rawBytes = static_cast<size_t>(width) * height * 4;
    if (!isCompressionEligible(assetId, rawBytes)) return false;

    auto it = entries_.find(assetId);
    if (it != entries_.end() && it->second.hasCpuCompressed) {
        return true;
    }

    CompressedTextureBlob blob;
    const CompressionMetrics m = compressRgba32Lossless(pixels, width, height, pitch, config_.maxCompressedRatio, blob);
    if (!m.accepted) {
        recordCompressionRejected(assetId, m.durationUs, m.peakTempBytes);
        return false;
    }
    if (config_.cpuCompressedBudgetBytes > 0 &&
        telemetry_.cpuCompressedBytes + blob.payload.size() > config_.cpuCompressedBudgetBytes) {
        ++telemetry_.compressAttempts;
        ++telemetry_.compressSkippedTempBudget;
        telemetry_.compressUs += m.durationUs;
        telemetry_.peakTempCompressionBytes = std::max(telemetry_.peakTempCompressionBytes, m.peakTempBytes);
        return false;
    }

    if (it != entries_.end()) {
        it->second.lastCompressedRatio = static_cast<double>(blob.payload.size()) / static_cast<double>(rawBytes);
    }
    compressedBackings_[assetId] = std::move(blob);
    recordCompression(assetId, compressedBackings_[assetId].payload.size(), m.durationUs, m.peakTempBytes);
    return true;
}

bool TextureManager::restoreAssetBacking(const std::string &assetId, std::vector<uint8_t> &outPixels) {
    auto it = compressedBackings_.find(assetId);
    if (it == compressedBackings_.end()) return false;
    const DecompressionMetrics m = decompressRgba32Lossless(it->second, outPixels);
    if (!m.ok) return false;
    recordDecompression(assetId, m.restoredBytes, m.durationUs);
    return true;
}

bool TextureManager::hasCompressedBacking(const std::string &assetId) const {
    return compressedBackings_.find(assetId) != compressedBackings_.end();
}

void TextureManager::eraseCompressedBacking(const std::string &assetId) {
    auto it = compressedBackings_.find(assetId);
    if (it == compressedBackings_.end()) return;
    compressedBackings_.erase(it);
    if (auto ent = entries_.find(assetId); ent != entries_.end()) {
        const TextureAssetEntry before = ent->second;
        ent->second.hasCpuCompressed = false;
        ent->second.cpuCompressedBytes = 0;
        updateByteAccounting(before, ent->second);
    }
}

const TextureAssetEntry *TextureManager::findAsset(const std::string &assetId) const {
    auto it = entries_.find(assetId);
    return it == entries_.end() ? nullptr : &it->second;
}

TextureAssetEntry *TextureManager::findMutableAsset(const std::string &assetId) {
    auto it = entries_.find(assetId);
    return it == entries_.end() ? nullptr : &it->second;
}

} // namespace se
