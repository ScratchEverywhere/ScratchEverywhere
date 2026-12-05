#include "text_cloud.hpp"
#include "renderer_cloud.hpp"
#include <renderer.hpp>

TextObjectCloud::TextObjectCloud(std::string txt, double posX, double posY, std::string fontPath)
    : TextObjectBase(txt, posX, posY, fontPath, 30.0f) {
}

TextObjectCloud::~TextObjectCloud() = default;

void TextObjectCloud::render(int xPos, int yPos) {
    Renderer_Cloud *renderer = static_cast<Renderer_Cloud *>(Render::getGlobalRenderer());
    if (renderer == nullptr || !renderer->isBuildingScene()) return;
    if (text.empty()) return;

    const uint8_t r = static_cast<uint8_t>((color >> 24) & 0xFF);
    const uint8_t g = static_cast<uint8_t>((color >> 16) & 0xFF);
    const uint8_t b = static_cast<uint8_t>((color >> 8) & 0xFF);
    const uint8_t a = static_cast<uint8_t>(color & 0xFF);

    renderer->pushItem({
        {"t", "text"},
        {"x", xPos},
        {"y", yPos},
        {"text", text},
        {"size", nominalPixelSize * scale},
        {"color", nlohmann::json::array({r, g, b, a})},
        {"align", centerAligned ? "center" : "left"},
        {"w", layoutWidth},
        {"h", layoutHeight},
    });
}
