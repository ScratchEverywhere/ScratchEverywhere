#pragma once
#include <se_export.hpp>
#include <string>
#include <vector>

namespace News {

struct SE_EXPORT Item {
    std::string title;
    std::string summary;
    std::string date;
    std::string version;
    bool isUpdate = false;
};

SE_EXPORT void refresh();
SE_EXPORT bool tick();
SE_EXPORT const std::vector<Item> &items();
SE_EXPORT const Item *availableUpdate();

} // namespace News
