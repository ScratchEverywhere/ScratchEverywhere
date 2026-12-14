#pragma once
extern "C" {
#include <pd_api.h>
}

extern "C" PlaydateAPI *se_pd;

namespace Playdate {
constexpr int ScreenWidth = LCD_COLUMNS;
constexpr int ScreenHeight = LCD_ROWS;
} // namespace Playdate
