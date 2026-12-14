#pragma once
#include <playdate.hpp>
#include <se_export.hpp>
#include <text.hpp>

class SE_EXPORT TextObjectPlaydate : public TextObject {
  public:
    TextObjectPlaydate(std::string txt, double posX, double posY, std::string fontPath = "");
    ~TextObjectPlaydate() override;

    void setText(std::string txt) override;
    void render(int xPos, int yPos) override;
    std::vector<float> getSize() override;
    std::vector<float> getStringSize(const std::string &txt) override;

    static void cleanupText();

  private:
    LCDFont *font = nullptr;

    LCDBitmap *cache = nullptr;
    std::string cachedText;
    int cachedColor = 0;
    int cachedFactor = 0;

    int factor() const;
    int lineHeight() const;
    int textWidth(const std::string &txt) const;
    void measure(const std::string &txt, int &width, int &height) const;
    void drawLines(int x, int y, bool white) const;
    void freeCache();
};
