#pragma once
#include <se_export.hpp>
#include <se_json.hpp>

#include <string>
#include <vector>

class Sprite;

namespace jsext {

SE_EXPORT void loadProjectStorage(const sejson::Value &fromProject);

SE_EXPORT bool loadById(const std::string &extensionId);

SE_EXPORT bool existsLocally(const std::string &extensionId);

SE_EXPORT bool approveRemoteUrls(const std::vector<std::string> &urls);

SE_EXPORT bool loadFromUrl(const std::string &extensionId, const std::string &url);

SE_EXPORT bool loadSource(const std::string &source, const std::string &filename);

SE_EXPORT void update();

SE_EXPORT void emit(const std::string &event);

SE_EXPORT std::string startHats(const std::string &opcode, const std::string &fieldsJson, int targetId);

SE_EXPORT void emitTargetCreated(Sprite *target, Sprite *source);

SE_EXPORT void emitTargetRemoved(Sprite *target);

SE_EXPORT bool active();

SE_EXPORT void cleanup();

} // namespace jsext
