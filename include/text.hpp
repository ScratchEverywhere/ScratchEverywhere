#pragma once
#include "font_atlas.hpp"
#include <cmath>
#include <memory>
#include <se_export.hpp>
#include <string>
#include <vector>

class SE_EXPORT Object {
  public:
    double x, y, globalX, globalY, layer;
    float scale = 1.0f;
    float rotation = 0.0;
};

class SE_EXPORT TextObject : public Object {
  protected:
    int color = 0xFFFFFFFF;
    std::string text;
    bool centerAligned = true;

  public:
    /**
     * A basic Text Object.
     * @param text String of text to be displayed.
     * @param positionX
     * @param positionY
     * @param fontPath Path of a .ttf font file, relative to the romfs root, without the extension
     */
    TextObject(std::string txt, double posX, double posY, std::string fontPath = "");
    virtual ~TextObject() = default;

    std::string wrap(int maxWidth);

    /**
     * Cleans up and frees every text currently in memory, as well as frees every font in memory.
     */
    static void cleanupText();

    /**
     * Set the color of the text.
     * @param clr Color value
     */
    virtual void setColor(int clr) { color = clr; }

    /**
     * Change the content of the text.
     * @param txt New text content
     */
    virtual void setText(std::string txt) = 0;

    /**
     * @return String of the currently displayed text.
     */
    virtual std::string getText() const { return text; }

    /**
     * Set the scale of the text
     * @param scl Scale factor
     */
    virtual void setScale(float scl) { scale = scl; }

    /**
     * Get the scale of the text
     * @return Current scale factor
     */
    virtual float getScale() const { return scale; }

    /**
     * Set text alignment
     * @param centered True for center alignment, false for left alignment
     */
    virtual void setCenterAligned(bool centered) { centerAligned = centered; }

    /**
     * Render the Text to the screen.
     * @param xPos X position to render at
     * @param yPos Y position to render at
     */
    virtual void render(int xPos, int yPos) = 0;

    /**
     * Gets the size of the text in pixels.
     * @return Vector containing width and height
     */
    virtual std::vector<float> getSize() = 0;

    virtual std::vector<float> getStringSize(const std::string &txt) = 0;

    virtual void setRenderer(void *renderer) {}
};

SE_EXPORT std::unique_ptr<TextObject> createTextObject(std::string txt, double posX, double posY, std::string fontPath = "");

class SE_EXPORT TextObjectBase : public TextObject {
  protected:
    std::shared_ptr<FontAtlas> fontAtlas;
    int fontBucket = 0;
    float nominalPixelSize;

    std::vector<std::vector<GlyphQuad>> layoutLines;
    float layoutWidth = 0;
    float layoutHeight = 0;

    float glyphScale = 1.0f;

    unsigned int layoutPackVersion = 0;

    TextObjectBase(std::string txt, double posX, double posY, std::string fontPath, float nominalPixelSize);
    ~TextObjectBase() override;

    bool loadFont(std::string fontPath);
    void relayout();

    FontGeneration &touchGeneration();

    virtual void uploadAtlas(FontGeneration &gen) = 0;

    struct BlockRotation {
        bool enabled;
        float c, s, px, py;
        void apply(float &x, float &y) const {
            if (!enabled) return;
            const float dx = x - px, dy = y - py;
            x = px + dx * c - dy * s;
            y = py + dx * s + dy * c;
        }
    };
    BlockRotation blockRotation(float drawX, float drawY) const {
        const float rad = rotation * 3.14159265358979f / 180.0f;
        return {rotation != 0.0f, std::cos(rad), std::sin(rad), drawX + layoutWidth / 2.0f, drawY + layoutHeight / 2.0f};
    }

  public:
    void setText(std::string txt) override;
    void setScale(float scl) override;
    std::vector<float> getSize() override;
    std::vector<float> getStringSize(const std::string &txt) override;

    static void cleanupText();
};
