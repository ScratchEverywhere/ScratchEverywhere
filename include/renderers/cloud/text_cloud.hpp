#pragma once
#include <se_export.hpp>
#include <text.hpp>

/**
 * Text backend for the cloud node. Layout and measurement use the shared
 * FontAtlas machinery (so speech bubbles and monitors are sized exactly like
 * the other ports), but drawing is deferred to the client: render() appends a
 * text item to the current scene.
 */
class SE_EXPORT TextObjectCloud : public TextObjectBase {
  public:
    TextObjectCloud(std::string txt, double posX, double posY, std::string fontPath = "");
    ~TextObjectCloud() override;

    void render(int xPos, int yPos) override;

  protected:
    void uploadAtlas(FontGeneration &gen) override {}
};
