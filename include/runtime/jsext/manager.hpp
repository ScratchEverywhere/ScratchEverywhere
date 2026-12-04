#pragma once
#include <se_export.hpp>

#include <string>

class Sprite;

namespace jsext {

SE_EXPORT bool loadById(const std::string &extensionId);

SE_EXPORT bool loadSource(const std::string &source, const std::string &filename);

SE_EXPORT void update();

SE_EXPORT void emit(const std::string &event);

SE_EXPORT std::string startHats(const std::string &opcode, const std::string &fieldsJson, int targetId);

SE_EXPORT void emitTargetCreated(Sprite *target, Sprite *source);

SE_EXPORT void emitTargetRemoved(Sprite *target);

SE_EXPORT bool active();

SE_EXPORT void cleanup();

} // namespace jsext
