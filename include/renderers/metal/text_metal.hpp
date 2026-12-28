#pragma once
#include <se_export.hpp>
#include <text.hpp>

class SE_EXPORT TextObjectMetal : public TextObjectBase {
  protected:
    void uploadAtlas(FontGeneration &gen) override;

  public:
    TextObjectMetal(std::string txt, double posX, double posY, std::string fontPath = "");
    ~TextObjectMetal() override = default;

    void render(int xPos, int yPos) override;
};
