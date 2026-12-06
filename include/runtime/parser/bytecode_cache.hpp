#pragma once
#include <cstdint>
#include <iosfwd>
#include <nlohmann/json.hpp>
#include <se_export.hpp>
#include <string>

class Sprite;

namespace BytecodeCache {

SE_EXPORT void beginLoadSession();

SE_EXPORT void processSprite(Sprite *sprite, uint32_t blockOrdinalBase, uint32_t blockOrdinalEnd);

SE_EXPORT void endLoadSession();

SE_EXPORT void noteExtensions(const nlohmann::json &projectJson);
SE_EXPORT void noteProjectFont(const std::string &family, const std::string &md5ext);
SE_EXPORT void noteStageConfig(const std::string &twconfigCommentText);

SE_EXPORT void captureSprite(Sprite *sprite, uint32_t blockOrdinalBase, uint32_t blockOrdinalEnd);

SE_EXPORT bool isCompleteCache(std::istream &in);
SE_EXPORT bool isCompleteCacheFile(const std::string &path);
SE_EXPORT bool loadComplete(std::istream &in, bool &hasNativeExtensions);

} // namespace BytecodeCache
