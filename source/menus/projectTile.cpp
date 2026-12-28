#include "projectTile.hpp"
#include <image.hpp>

#if defined(__PLAYDATE__)
static const std::string defaultIcon = "gfx/menu/default-icon.png";
#elif defined(ENABLE_SVG) && !defined(__NDS__)
static const std::string defaultIcon = "gfx/menu/default-icon.svg";
#else
static const std::string defaultIcon;
#endif

void ProjectTile::build(UI::Builder &b, const std::string &label, const std::string &icon, std::function<void()> onClick) {
    constexpr int tileWidth = 300, tilePadding = 8, iconColumn = 64, iconMinSize = 40, iconGap = 8;
    const std::string iconPath = icon.empty() ? defaultIcon : externalImagePath(icon);
    const bool hasIcon = !iconPath.empty();

    b.element({.flags = UI::Flag::Focusable,
               .w = UI::Size::fixed(tileWidth),
               .h = UI::Size::fit(),
               .minH = static_cast<uint16_t>(hasIcon ? iconMinSize + 2 * tilePadding : 0),
               .childDirection = hasIcon ? UI::ChildDir::LeftRight : UI::ChildDir::UpDown,
               .childGap = iconGap,
               .padding = UI::Padding::axis(tilePadding, hasIcon ? tilePadding : 12),
               .hAlign = hasIcon ? UI::Align::Start : UI::Align::Center,
               .vAlign = UI::Align::Center,
               .color = UI::Theme::palette.card,
               .style = UI::StyleId::ProjectButton,
               .onClick = std::move(onClick)},
              [&] {
                  if (!hasIcon) {
                      b.text({.text = label, .fontId = 1, .color = UI::Theme::palette.textOnCard, .hAlign = UI::Align::Center});
                      return;
                  }
                  b.element({.w = UI::Size::square(), .h = UI::Size::grow(), .maxW = iconColumn, .vAlign = UI::Align::Center}, [&] {
                      b.image({.imagePath = iconPath, .fitSize = iconColumn, .fitBox = true});
                  });
                  b.element({.w = UI::Size::fixed(tileWidth - 2 * tilePadding - iconColumn - iconGap)}, [&] {
                      b.text({.text = label, .fontId = 1, .color = UI::Theme::palette.textOnCard});
                  });
              });
}
