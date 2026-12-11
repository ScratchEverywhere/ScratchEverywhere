#pragma once
#include <se_export.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ExtensionAssets {

SE_EXPORT void add(const std::string &name, std::vector<uint8_t> bytes);

SE_EXPORT const std::vector<uint8_t> *find(const std::string &name);

SE_EXPORT void *copyToHeap(const std::string &name, size_t *outSize);

SE_EXPORT bool empty();
SE_EXPORT void clear();

SE_EXPORT void forgetArchive();

} // namespace ExtensionAssets
