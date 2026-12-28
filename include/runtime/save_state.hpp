#pragma once

#include <cstdint>
#include <se_export.hpp>
#include <string>
#include <vector>

namespace RuntimeSaveState {

enum class Result : uint8_t {
    Ok,
    MissingProject,
    IoError,
    Corrupt,
    UnsupportedVersion,
    ProjectMismatch,
    InvalidRuntime,
};

struct SE_EXPORT Metadata {
    uint16_t formatMajor = 0;
    uint16_t formatMinor = 0;
    uint16_t saveVersion = 0;
    uint32_t flags = 0;
    uint64_t timestamp = 0;
    uint64_t projectFingerprint = 0;
    uint64_t projectContentHash = 0;
    bool contentHashKnown = false;
    bool contentMatches = false;
    bool projectMissing = false;
    std::string projectReference;
    std::string platform;
    std::string runtimeBuild;
    std::string displayName;
    uint32_t slot = 0;
    std::string savePath;
    std::string thumbnailPath;
};

SE_EXPORT Result createSnapshot(std::string &outBytes);
SE_EXPORT Result save(const std::string &path);
SE_EXPORT Result restoreSnapshot(const std::string &bytes);
SE_EXPORT Result load(const std::string &path);
SE_EXPORT Result inspect(const std::string &bytes, Metadata &metadata);
SE_EXPORT std::string slotPath(uint32_t slot);
SE_EXPORT std::string thumbnailPath(uint32_t slot);
SE_EXPORT std::string projectSaveDirectory();
SE_EXPORT uint32_t nextAvailableSlot();
SE_EXPORT bool deleteSlot(uint32_t slot);
SE_EXPORT bool renameSlot(uint32_t slot, const std::string &name);
SE_EXPORT std::vector<Metadata> listAllSlots();
SE_EXPORT bool deleteSaveFile(const std::string &path);
SE_EXPORT bool saveFileIsLoadable(const std::string &path);
SE_EXPORT std::vector<Metadata> listSlots();

// In-memory snapshot aliases for embedders and tests.
SE_EXPORT Result saveSnapshot(std::string &outBytes);
SE_EXPORT Result loadSnapshot(const std::string &bytes);

SE_EXPORT uint64_t projectFingerprint();
SE_EXPORT uint64_t projectContentHash(); // 0 if the project can't be read
} // namespace RuntimeSaveState
