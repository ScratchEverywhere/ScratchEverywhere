#include "renderer_cloud.hpp"
#include "image_cloud.hpp"
#include <algorithm>
#include <cmath>
#include <color.hpp>
#include <log.hpp>
#include <math.hpp>
#include <platforms/cloud/cloud_session.hpp>
#include <platforms/os.hpp>
#include <runtime.hpp>
#include <speech_manager.hpp>
#include <unzip.hpp>
#include <window.hpp>

namespace {

nlohmann::json colorArray(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return nlohmann::json::array({r, g, b, a});
}

nlohmann::json penColor(const Sprite *sprite) {
    const ColorRGBA rgba = CSBT2RGBA(sprite->penData.color);
    const uint8_t alpha = static_cast<uint8_t>(std::clamp((100.0f - sprite->penData.color.transparency) / 100.0f * 255.0f, 0.0f, 255.0f));
    return colorArray(static_cast<uint8_t>(std::clamp(rgba.r, 0.0f, 255.0f)),
                      static_cast<uint8_t>(std::clamp(rgba.g, 0.0f, 255.0f)),
                      static_cast<uint8_t>(std::clamp(rgba.b, 0.0f, 255.0f)),
                      alpha);
}

Image_Cloud *findCostumeImage(Sprite *sprite) {
    const Costume &costume = sprite->costumes[sprite->currentCostume];
    auto found = Scratch::costumeImages.find(costume.fullName);
    if (found == Scratch::costumeImages.end() || !found->second) return nullptr;
    return static_cast<Image_Cloud *>(found->second.get());
}

} // namespace

Renderer_Cloud::Renderer_Cloud() {
    window = createWindow(0, 0, "", WindowingBackends::Cloud);
    Cloud::Session::get().setResyncHandler([this]() { replayPen(); });
}

Renderer_Cloud::~Renderer_Cloud() {
    if (window != nullptr) {
        window->cleanup();
        delete window;
        window = nullptr;
    }
    destroySpeechManager();
}

bool Renderer_Cloud::initPen() {
    return true;
}

void Renderer_Cloud::setRenderTarget(void *renderTarget, int width, int height) {}

void Renderer_Cloud::clearRenderTarget() {}

bool Renderer_Cloud::createSpeechManager() {
    if (speechManager != nullptr) return true;
    speechManager = new SpeechManager();
    return true;
}

SpeechManager *Renderer_Cloud::getSpeechManager() {
    return speechManager;
}

void Renderer_Cloud::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

void Renderer_Cloud::beginFrame(int screen, int colorR, int colorG, int colorB) {
    hasFrameBegan = true;
    backgroundR = static_cast<uint8_t>(colorR);
    backgroundG = static_cast<uint8_t>(colorG);
    backgroundB = static_cast<uint8_t>(colorB);
}

void Renderer_Cloud::endFrame(bool shouldFlush) {
    hasFrameBegan = false;
}

int Renderer_Cloud::getWidth() {
    return Scratch::projectWidth;
}

int Renderer_Cloud::getHeight() {
    return Scratch::projectHeight;
}

float Renderer_Cloud::getPixelDensity() {
    return 1.0f;
}

void Renderer_Cloud::pushItem(nlohmann::json item) {
    if (!buildingScene) return;
    items.push_back(std::move(item));
}

void Renderer_Cloud::renderSprites() {
    items.clear();
    buildingScene = true;

    screenWidth = Scratch::projectWidth;
    screenHeight = Scratch::projectHeight;
    backgroundR = backgroundG = backgroundB = 255;

    int layer = 0;
    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *sprite = *it;
        if (sprite == nullptr || sprite->costumes.empty()) continue;

        const Costume &costume = sprite->costumes[sprite->currentCostume];
        Render::calculateRenderPosition(sprite, costume.isSVG);

        if (sprite->isStage) {
            // The pen layer sits directly above the stage backdrop and below
            // every sprite. Emit the backdrop first, then the marker that tells
            // the client where to composite it.
            if (sprite->visible && sprite->ghostEffect < 100.0f) {
                Image_Cloud *backdrop = findCostumeImage(sprite);
                if (backdrop != nullptr && !backdrop->assetId().empty()) {
                    const auto &info = sprite->renderInfo;
                    pushItem({
                        {"t", "img"},
                        {"id", backdrop->assetId()},
                        {"x", info.renderX},
                        {"y", info.renderY},
                        {"w", backdrop->getExactWidth() * info.renderScaleY},
                        {"h", backdrop->getExactHeight() * info.renderScaleY},
                        {"rot", Math::radiansToDegrees(info.renderRotation)},
                        {"centered", true},
                        {"layer", ++layer},
                    });
                }
            }
            renderPenLayer();
            continue;
        }

        if (!sprite->visible || sprite->ghostEffect >= 100.0f) continue;

        Image_Cloud *image = findCostumeImage(sprite);
        if (image == nullptr || image->assetId().empty()) continue;

        const auto &info = sprite->renderInfo;
        const bool flip = sprite->rotationStyle == Sprite::LEFT_RIGHT && sprite->rotation < 0;

        nlohmann::json item = {
            {"t", "img"},
            {"id", image->assetId()},
            {"x", info.renderX},
            {"y", info.renderY},
            {"w", image->getExactWidth() * info.renderScaleY},
            {"h", image->getExactHeight() * info.renderScaleY},
            {"rot", Math::radiansToDegrees(info.renderRotation)},
            {"centered", true},
            {"flip", flip},
            {"opacity", 1.0f - std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f},
            {"bright", sprite->brightnessEffect},
            {"color", sprite->colorEffect},
            {"fisheye", sprite->fisheyeEffect},
            {"whirl", sprite->whirlEffect},
            {"pixelate", sprite->pixelateEffect},
            {"mosaic", sprite->mosaicEffect},
            {"layer", ++layer},
        };
        pushItem(std::move(item));
    }

    if (speechManager != nullptr) speechManager->render();
    Render::renderMonitors();

    buildingScene = false;

    sendPenDelta();
    emitScene();
}

void Renderer_Cloud::renderPenLayer() {
    pushItem({{"t", "pen"}});
}

void Renderer_Cloud::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    pushItem({
        {"t", "rect"},
        {"x", x},
        {"y", y},
        {"w", w},
        {"h", h},
        {"color", colorArray(colorR, colorG, colorB, colorA)},
    });
}

void Renderer_Cloud::drawRoundedBox(int w, int h, int x, int y, int radius, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    pushItem({
        {"t", "rect"},
        {"x", x},
        {"y", y},
        {"w", w},
        {"h", h},
        {"radius", radius},
        {"color", colorArray(colorR, colorG, colorB, colorA)},
    });
}

bool Renderer_Cloud::appShouldRun() {
    return !OS::toExit && !Cloud::Session::get().shouldStop();
}

void Renderer_Cloud::emitScene() {
    nlohmann::json scene = {
        {"type", "scene"},
        {"seq", sequence++},
        {"w", screenWidth},
        {"h", screenHeight},
        {"bg", nlohmann::json::array({backgroundR, backgroundG, backgroundB})},
        {"items", items},
    };
    Cloud::Session::get().sendScene(std::move(scene));
}

void Renderer_Cloud::appendPen(nlohmann::json op, bool reset) {
    if (reset) {
        penOps.clear();
        Cloud::Session::get().send({{"type", "pen"}, {"reset", true}, {"ops", nlohmann::json::array()}});
    }

    if (penOps.size() >= maxPenOps) {
        // Keep the most recent strokes; ask clients to rebuild from this point.
        const size_t keep = maxPenOps / 2;
        penOps.erase(penOps.begin(), penOps.begin() + static_cast<std::ptrdiff_t>(penOps.size() - keep));
        penSentCount = std::min(penSentCount, penOps.size());
        penNeedsFullReplay = true;
    }

    penOps.push_back(std::move(op));
    penDeltaPending = true;
}

void Renderer_Cloud::sendPenDelta() {
    if (penNeedsFullReplay) {
        penNeedsFullReplay = false;
        replayPen();
        return;
    }
    if (!penDeltaPending) return;
    penDeltaPending = false;

    // Deltas are flushed at scene time so a burst of pen moves becomes one
    // message instead of one frame per block.
    if (penSentCount > penOps.size()) penSentCount = 0;
    nlohmann::json ops = nlohmann::json::array();
    for (size_t i = penSentCount; i < penOps.size(); ++i) ops.push_back(penOps[i]);
    penSentCount = penOps.size();
    Cloud::Session::get().send({{"type", "pen"}, {"ops", std::move(ops)}});
}

void Renderer_Cloud::replayPen() {
    nlohmann::json ops = nlohmann::json::array();
    for (const auto &op : penOps) ops.push_back(op);
    penSentCount = penOps.size();
    penDeltaPending = false;
    Cloud::Session::get().send({{"type", "pen"}, {"reset", true}, {"ops", std::move(ops)}});
}

void Renderer_Cloud::penClear() {
    penOps.clear();
    penSentCount = 0;
    penDeltaPending = false;
    penNeedsFullReplay = false;
    Cloud::Session::get().send({{"type", "pen"}, {"reset", true}, {"ops", nlohmann::json::array()}});
}

void Renderer_Cloud::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penMoveAccurate(x1, y1, x2, y2, sprite);
}

void Renderer_Cloud::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    if (sprite == nullptr) return;
    appendPen({
        {"k", "line"},
        {"x1", x1},
        {"y1", y1},
        {"x2", x2},
        {"y2", y2},
        {"size", sprite->penData.size},
        {"color", penColor(sprite)},
    });
}

void Renderer_Cloud::penDotFast(Sprite *sprite) {
    penDotAccurate(sprite);
}

void Renderer_Cloud::penDotAccurate(Sprite *sprite) {
    if (sprite == nullptr) return;
    appendPen({
        {"k", "dot"},
        {"x", sprite->xPosition},
        {"y", sprite->yPosition},
        {"size", sprite->penData.size},
        {"color", penColor(sprite)},
    });
}

void Renderer_Cloud::penStamp(Sprite *sprite) {
    if (sprite == nullptr || sprite->costumes.empty()) return;
    Image_Cloud *image = findCostumeImage(sprite);
    if (image == nullptr || image->assetId().empty()) return;

    const bool flip = sprite->rotationStyle == Sprite::LEFT_RIGHT && sprite->rotation < 0;
    const float rotation = sprite->rotationStyle == Sprite::ALL_AROUND ? Math::degreesToRadians(sprite->rotation - 90) : 0.0f;
    const Costume &costume = sprite->costumes[sprite->currentCostume];
    float scale = (static_cast<float>(sprite->size) * 0.01f) / std::max(1, costume.bitmapResolution);
    if (Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2) scale *= 2.0f;

    appendPen({
        {"k", "stamp"},
        {"id", image->assetId()},
        {"x", sprite->xPosition},
        {"y", sprite->yPosition},
        {"w", image->getExactWidth() * scale},
        {"h", image->getExactHeight() * scale},
        {"rot", Math::radiansToDegrees(rotation)},
        {"flip", flip},
        {"opacity", 1.0f - std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f},
        {"bright", sprite->brightnessEffect},
        {"color", sprite->colorEffect},
    });
}
