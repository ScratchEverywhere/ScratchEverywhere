#pragma once
#include "nonstd/expected.hpp"
#include <nlohmann/json.hpp>
#include <renderer.hpp>
#include <se_export.hpp>
#include <string>
#include <vector>

/**
 * Headless renderer that turns the runtime's draw calls into a semantic scene
 * description streamed to the gateway:
 *
 *   background fill, sprite quads (content-addressed texture ids), pen layer,
 *   speech bubbles, monitors.
 *
 * Rendering itself happens on the client. This backend never touches a GPU.
 * Coordinates are stage pixels with a top-left origin, because getWidth() and
 * getHeight() report the project dimensions.
 */
class SE_EXPORT Renderer_Cloud : public Renderer {
  public:
    Renderer_Cloud();
    ~Renderer_Cloud() override;

    bool initPen() override;

    void setRenderTarget(void *renderTarget, int width, int height) override;
    void clearRenderTarget() override;

    bool createSpeechManager() override;
    SpeechManager *getSpeechManager() override;
    void destroySpeechManager() override;

    void beginFrame(int screen, int colorR, int colorG, int colorB) override;
    void endFrame(bool shouldFlush = true) override;

    int getWidth() override;
    int getHeight() override;
    float getPixelDensity() override;

    void renderSprites() override;
    void renderPenLayer() override;

    void drawBox(int w, int h, int x, int y, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;
    void drawRoundedBox(int w, int h, int x, int y, int radius, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) override;

    bool appShouldRun() override;

    void penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) override;
    void penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) override;
    void penDotFast(Sprite *sprite) override;
    void penDotAccurate(Sprite *sprite) override;
    void penStamp(Sprite *sprite) override;
    void penClear() override;

    // --- scene building hooks used by Image_Cloud / TextObjectCloud
    void pushItem(nlohmann::json item);
    bool isBuildingScene() const { return buildingScene; }

    /// Re-emits every pen operation from scratch (used after a client resync).
    void replayPen();

  private:
    void emitScene();
    void sendPenDelta();
    void appendPen(nlohmann::json op, bool reset = false);

    std::vector<nlohmann::json> items;
    std::vector<nlohmann::json> penOps;
    size_t penSentCount = 0;
    bool penDeltaPending = false;
    bool penNeedsFullReplay = false;

    uint8_t backgroundR = 255;
    uint8_t backgroundG = 255;
    uint8_t backgroundB = 255;
    int screenWidth = 480;
    int screenHeight = 360;
    uint64_t sequence = 0;
    bool buildingScene = false;
    static constexpr size_t maxPenOps = 400000;
};
