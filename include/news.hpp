#pragma once
#include <se_export.hpp>
#include <string>
#include <vector>

namespace News {

struct SE_EXPORT Item {
    int id = 0;
    std::string title;
    std::string summary;
    std::string date;
    std::string version;
    bool isUpdate = false;
    bool isPrerelease = false;
};

SE_EXPORT void refresh();
SE_EXPORT bool tick();
SE_EXPORT const std::vector<Item> &items();
SE_EXPORT const Item *availableUpdate();

struct SE_EXPORT Block {
    std::string text;
    bool heading = false;
    int indent = 0;
};

struct SE_EXPORT Post {
    std::string title;
    std::string date;
    std::string author;
    std::vector<Block> blocks;
};

SE_EXPORT void select(int id);
SE_EXPORT int selected();
SE_EXPORT const Post *post(int id);
SE_EXPORT bool postFailed(int id);

} // namespace News
