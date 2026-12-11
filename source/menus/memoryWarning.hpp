#pragma once
#include <se_export.hpp>

namespace MemoryWarning {
SE_EXPORT bool prepare();

SE_EXPORT void languageChanged();

SE_EXPORT void refreshSettings();

SE_EXPORT void setShowFreeHeap(bool show);

/**
 * @return `true` if the user chose to stop the project.
 */
SE_EXPORT bool show();
} // namespace MemoryWarning
