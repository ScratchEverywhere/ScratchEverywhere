#include "renderer_playdate.hpp"
#include "window.hpp"
#include <playdate.hpp>

Renderer_Playdate::Renderer_Playdate() {
    window = createWindow(Playdate::ScreenWidth, Playdate::ScreenHeight, "Scratch Everywhere!", WindowingBackends::Playdate);
}

Renderer_Playdate::~Renderer_Playdate() = default;

bool Renderer_Playdate::initPen() {
    return true;
}

void Renderer_Playdate::setRenderTarget(void *renderTarget, int width, int height) {
}

void Renderer_Playdate::clearRenderTarget() {
}

bool Renderer_Playdate::createSpeechManager() {
    return true;
}

SpeechManager *Renderer_Playdate::getSpeechManager() {
    return nullptr;
}

void Renderer_Playdate::destroySpeechManager() {
}

void Renderer_Playdate::beginFrame(int screen, int colorR, int colorG, int colorB) {
    hasFrameBegan = true;
}

void Renderer_Playdate::endFrame(bool shouldFlush) {
    hasFrameBegan = false;
    Playdate::displayDirty = true;
}

int Renderer_Playdate::getWidth() {
    return Playdate::ScreenWidth;
}

int Renderer_Playdate::getHeight() {
    return Playdate::ScreenHeight;
}

float Renderer_Playdate::getPixelDensity() {
    return 1.0f;
}

void Renderer_Playdate::renderSprites() {
}

void Renderer_Playdate::renderPenLayer() {
}

void Renderer_Playdate::drawBox(int w, int h, int x, int y, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
}

void Renderer_Playdate::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii, uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
}

void Renderer_Playdate::setClip(int x, int y, int w, int h) {
}

void Renderer_Playdate::clearClip() {
}

bool Renderer_Playdate::appShouldRun() {
    return true;
}

void Renderer_Playdate::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
}

void Renderer_Playdate::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
}

void Renderer_Playdate::penDotFast(Sprite *sprite) {
}

void Renderer_Playdate::penDotAccurate(Sprite *sprite) {
}

void Renderer_Playdate::penStamp(Sprite *sprite) {
}

void Renderer_Playdate::penClear() {
}