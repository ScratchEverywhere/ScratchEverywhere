#pragma once
#include <se_export.hpp>

namespace MemoryWarning {
SE_EXPORT bool prepare();

SE_EXPORT void languageChanged();

/**
 * @return `true` if the user chose to stop the project.
 */
SE_EXPORT bool show();
} // namespace MemoryWarning
