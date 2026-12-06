#include "text_metal.hpp"

static constexpr float nominalFontSize = 33.3f;

TextObjectMetal::TextObjectMetal(std::string txt, double posX, double posY, std::string fontPath)
    : TextObjectBase(txt, posX, posY, fontPath, nominalFontSize) {
}

void TextObjectMetal::uploadAtlas(FontGeneration &gen) {
    gen.dirty = false;
}

void TextObjectMetal::render(int xPos, int yPos) {
}
