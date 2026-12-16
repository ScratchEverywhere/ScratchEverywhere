#pragma once
#include "menuManager.hpp"
#include <functional>
#include <string>

namespace ProjectTile {
void build(UI::Builder &b, const std::string &label, const std::string &icon, std::function<void()> onClick);
} // namespace ProjectTile
