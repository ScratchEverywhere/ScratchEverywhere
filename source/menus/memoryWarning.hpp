#pragma once
#include "nonstd/expected.hpp"
#include <memory_monitor.hpp>
#include <se_export.hpp>
#include <string>
#ifdef ENABLE_MENU
#include <ui/types.hpp>
#endif

namespace MemoryWarning {
SE_EXPORT nonstd::expected<void, std::string> prepare();

SE_EXPORT void languageChanged();

#ifdef ENABLE_MENU
SE_EXPORT UI::Color categoryColor(MemoryMonitor::Category category);
#endif

SE_EXPORT void refreshSettings();

SE_EXPORT void setShowFreeHeap(bool show);

/**
 * @return `true` if the user chose to stop the project.
 */
SE_EXPORT bool show();
} // namespace MemoryWarning
