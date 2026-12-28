#pragma once
#include "nonstd/expected.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <input.hpp>
#include <math.hpp>
#include <optional>
#include <runtime.hpp>
#include <se_export.hpp>
#include <speech_manager.hpp>
#include <text.hpp>
#include <types.hpp>
#include <unordered_map>
#include <utility>
#include <vector>
#include <window.hpp>

namespace Render {
struct Point2f {
    float x;
    float y;
};

inline const std::vector<std::pair<double, double>> &penCircleUnitTable(unsigned int segments) {
    static std::unordered_map<unsigned int, std::vector<std::pair<double, double>>> tables;
    auto it = tables.find(segments);
    if (it != tables.end()) return it->second;
    std::vector<std::pair<double, double>> table;
    table.reserve(segments + 1);
    const double angleStep = 2.0 * M_PI / segments;
    for (unsigned int i = 0; i <= segments; ++i) {
        const double angle = i * angleStep;
        table.emplace_back(std::cos(angle), std::sin(angle));
    }
    return tables.emplace(segments, std::move(table)).first->second;
}

inline unsigned int penCapSegments(double radiusPixels, double base, double penSize) {
    if (radiusPixels <= 1.5) return 4;
    if (radiusPixels <= 4.0) return 6;
    return std::max(base, base * (penSize / 150.0));
}
} // namespace Render

// note: this is in priority order, so keep that in mind.
// also make sure the order is the same between Renderers and RendererNames
enum class SE_EXPORT Renderers : uint8_t {
    Metal,
    D3D9,
    OpenGLCore,
    OpenGL,
    Xbox,
    GX2,
    SDL3,
    SDL2,
    VFlash,
    Citro2D,
    GL2D,
    SDL1,
    GDI,
    Xbox360,
    Playdate,
    Headless,
    Flatland,
    _count,
};

constexpr std::array RendererNames = {
    "Metal",
    "Direct3D 9",
    "OpenGL Core",
    "OpenGL Legacy",
    "Xbox",
    "GX2",
    "SDL3",
    "SDL2",
    "V.Flash",
    "Citro2D",
    "GL2D",
    "SDL1",
    "GDI",
    "Xbox 360",
    "Playdate",
    "Headless",
    "Flatland"};

struct RendererInfo {
    uint8_t id;
    std::string name;
};

struct SE_EXPORT CornerRadii {
    int topLeft = 0;
    int topRight = 0;
    int bottomRight = 0;
    int bottomLeft = 0;

    static constexpr CornerRadii all(int r) { return {r, r, r, r}; }
    static constexpr CornerRadii top(int r) { return {r, r, 0, 0}; }
    static constexpr CornerRadii bottom(int r) { return {0, 0, r, r}; }
    static constexpr CornerRadii left(int r) { return {r, 0, 0, r}; }
    static constexpr CornerRadii right(int r) { return {0, r, r, 0}; }

    constexpr bool isZero() const {
        return topLeft <= 0 && topRight <= 0 && bottomRight <= 0 && bottomLeft <= 0;
    }

    constexpr bool isUniform() const {
        return topLeft == topRight && topLeft == bottomRight && topLeft == bottomLeft;
    }
};

class SE_EXPORT Renderer {
  private:
  public:
    WindowSE *window = nullptr;
    SpeechManager *speechManager = nullptr;

    /**
     * Set if an error occurs in the constructor.
     */
    std::optional<std::string> error;

    bool hasFrameBegan = false;

    Renderer();
    virtual ~Renderer() = default;

    virtual bool initPen() = 0;

    virtual void setRenderTarget(void *renderTarget, int width, int height) = 0;
    virtual void clearRenderTarget() = 0;

    virtual bool createSpeechManager() = 0;
    virtual SpeechManager *getSpeechManager() = 0;
    virtual void destroySpeechManager() = 0;

    /**
     * Begins a drawing frame.
     * @param screen [3DS] which screen to begin drawing on. 0 = top, 1 = bottom.
     * @param colorR red 0-255
     * @param colorG green 0-255
     * @param colorB blue 0-255
     */
    virtual void beginFrame(int screen, int colorR, int colorG, int colorB) = 0;

    /**
     * Stops drawing.
     * @param shouldFlush determines whether or not images can get freed as the frame ends.
     */
    virtual void endFrame(bool shouldFlush = true) = 0;

    std::function<void()> overlayRedraw;

    virtual int getWidth() = 0;
    virtual int getHeight() = 0;
    virtual float getPixelDensity() = 0;

    virtual void setClip(int x, int y, int w, int h) = 0;
    virtual void clearClip() = 0;

    virtual void renderSprites() = 0;
    virtual void setLoadingStageBackdrop(bool loading) { (void)loading; }
    virtual void renderPenLayer() = 0;

    virtual void drawBox(int w, int h, int x, int y, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) = 0;
    virtual void drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) = 0;
    virtual void setEdgeSmoothing(bool enabled) {}
    virtual void drawRotatedBox(int w, int h, int x, int y, float angleDeg, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
    }
    void drawRoundedBox(int w, int h, int x, int y, int radius, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255) {
        drawRoundedBox(w, h, x, y, CornerRadii::all(radius), colorR, colorG, colorB, colorA);
    }

    virtual bool appShouldRun() = 0;

    virtual void penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) = 0;
    virtual void penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) = 0;
    virtual void penDotFast(Sprite *sprite) = 0;
    virtual void penDotAccurate(Sprite *sprite) = 0;
    virtual void penStamp(Sprite *sprite) = 0;
    virtual void penClear() = 0;
    virtual void cleanupPen() {}

    // Optional color-sensing readback. RGB is premultiplied by alpha, as stored
    // in the pen render target. Prepare once for a query, then sample its pixels.
    virtual void preparePenColorQuery(float minX, float minY, float maxX, float maxY) {}
    virtual bool samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) { return false; }

    virtual size_t penColorBytes() const { return 0; }
    virtual void releasePenColor() {}
    int penColorIdleFrames = 0;
};

extern Renderer *globalRenderer;

// namespace with legacy stuff because I'm too lazy to change the API too much

namespace Render {
struct VirtualCursor {
    bool visible = false;
    int x = 0;
    int y = 0;
    int outer = 7;
    int inner = 5;
};
SE_EXPORT void updateVsync();
SE_EXPORT double penAlignOffset(const Sprite *sprite);

/**
 * How many bytes of the pen layer may stay in main memory for color sensing. 0 while memory is low.
 */
SE_EXPORT size_t penColorBudget();

/**
 * Frees the copy of the pen layer once color sensing has not used it for a while. Call once per frame.
 */
SE_EXPORT void freeUnusedPenColor();
SE_EXPORT VirtualCursor getVirtualCursor(float screenWidth, float screenHeight);
SE_EXPORT void renderVirtualCursor();

extern Renderers currentRenderer;
extern float renderScale;

// bool hasFrameBegan = false;

enum RenderModes {
    TOP_SCREEN_ONLY,
    BOTTOM_SCREEN_ONLY,
    BOTH_SCREENS
};

extern RenderModes renderMode;
extern std::unordered_map<std::string, Monitor> monitors;

const std::vector<std::string> getAvailableRenderers();
Renderer *getGlobalRenderer();

// --- global renderer functions
// TODO: remove these functions and use Render::getGlobalRenderer() instead

/**
 * Returns whether or not enough time has passed to advance a frame.
 * @return True if we should go to the next frame, False otherwise.
 */
bool checkFramerate();

/**
 * Fills a sprite's `renderInfo` with information on where to render on screen.
 * @param sprite the sprite to calculate.
 * @param isSVG if the sprite's current costume is a Vector image.
 */
void calculateRenderPosition(Sprite *sprite, const bool isSVG);

/**
 * Sets the sprite rendering scale, based on the aspect ratio of the project and the window's dimension.
 * This should be called every time either the project or the window changes resolution.
 */
void setRenderScale();

/**
 * Resizes every SVG costume that is currently loaded.
 */
void resizeSVGs();

/**
 * Resizes every SVG costume in a given that is currently loaded.
 */
void resizeSVGs(Sprite *sprite);

/**
 * Force updates every sprite's position on screen. Should be called when window size changes.
 */
void forceUpdateSpritePosition();

/**
 * Gets a variable value as a string for display
 */
std::string getVariableValueString(Value value);

/**
 * Gets a list value as a string for display
 */
std::string getListValueString(Value value);

/**
 * Gets the color for a monitor value background based on opcode
 */
ColorRGBA getMonitorValueColor(const std::string &opcode);

/**
 * Renders touch-only on-screen controls over the game frame.
 */
void renderTouchControls();

// --- renderer specific render functions

bool init();

bool initPen();

void deInit();

void setRenderTarget(void *renderTarget, int width, int height);
void clearRenderTarget();

/**
 * Creates a global speech manager instance.
 */
bool createSpeechManager();

/**
 * Returns the speech manager instance.
 */
SpeechManager *getSpeechManager();

/**
 * Destroys the global speech manager instance.
 */
void destroySpeechManager();

/**
 * Begins a drawing frame.
 * @param screen [3DS] which screen to begin drawing on. 0 = top, 1 = bottom.
 * @param colorR red 0-255
 * @param colorG green 0-255
 * @param colorB blue 0-255
 */
void beginFrame(int screen, int colorR, int colorG, int colorB);

/**
 * Stops drawing.
 * @param shouldFlush determines whether or not images can get freed as the frame ends.
 */
void endFrame(bool shouldFlush = true);

/**
 * gets the screen Width.
 */
int getWidth();
/**
 * gets the screen Height.
 */
int getHeight();

/**
 * Gets the physical width of the display the window is shown on.
 * Falls back to the window width when the backend cannot query it.
 */
int getScreenWidth();
/**
 * Gets the physical height of the display the window is shown on.
 * Falls back to the window height when the backend cannot query it.
 */
int getScreenHeight();

/**
 * Sets the window title.
 */
void setWindowTitle(const std::string &title);

/**
 * Gets the current display's pixel density (e.g. 1.0, 2.0, etc)
 */
float getPixelDensity();

/**
 * Renders every sprite to the screen.
 */
void renderSprites();

/**
 * Renders the pen layer
 */
void renderPenLayer();

/**
 * Draws a simple box to the screen.
 */
void drawBox(int w, int h, int x, int y, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255);
void drawRoundedBox(int w, int h, int x, int y, int radius, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255);
void drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR = 0, uint8_t colorG = 0, uint8_t colorB = 0, uint8_t colorA = 255);
std::vector<Point2f> roundedBoxOutline(int w, int h, int x, int y, const CornerRadii &radii, int cornerSegments = 4);

void setClip(int x, int y, int w, int h);
void clearClip();

/**
 * Returns whether or not the app should be running.
 * If `false`, the app should close.
 */
bool appShouldRun();

/**
 * Called whenever the pen is down and a sprite moves (so a line should be drawn.)
 */
void penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite);

/**
 * Called whenever the pen is down and a sprite moves (so a line should be drawn.)
 */
void penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite);

/**
 * Called on pen down to place a singular dot at the position of the sprite.
 */
void penDotFast(Sprite *sprite);

/**
 * Called on pen down to place a singular dot at the position of the sprite.
 */
void penDotAccurate(Sprite *sprite);

/**
 * Called whenever the stamp block is used to place a copy of the sprite onto the pen canvas.
 */
void penStamp(Sprite *sprite);

/**
 * Called when the pen canvas needs to be cleared.
 */
void penClear();

/**
 * Cleans up the pen.
 */
void cleanupPen();
} // namespace Render
