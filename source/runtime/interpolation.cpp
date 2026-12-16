#include "interpolation.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <renderer.hpp>
#include <runtime.hpp>
#include <timer.hpp>
#include <vector>
#include <window.hpp>

namespace Interpolation {

namespace {

constexpr double PI = 3.14159265358979323846;

struct Borrowed {
    Sprite *sprite;
    double x, y, rotation, size;
    float ghost;
};

bool active = false;
bool captured = false;

double refreshRate = 0.0;
Timer refreshPoll(true, true);
bool refreshPolled = false;

Timer clock(true, true);
Timer stepClock(true, true);
Timer drawClock(true, true);
double nextStep = 0.0;

std::vector<Borrowed> borrowed;

double displayInterval() {
    return refreshRate > 0.0 ? 1000.0 / refreshRate : 1000.0 / 60.0;
}

double stepInterval() {
    return 1000.0 / std::max(1, Scratch::FPS);
}

void renderedDirectionAndScale(double rotation, double size, Sprite::RotationStyle style, double &direction, double &scaleX, double &scaleY) {
    direction = style == Sprite::ALL_AROUND ? rotation : 90.0;
    scaleX = style == Sprite::LEFT_RIGHT && rotation < 0 ? -size : size;
    scaleY = size;
}

double approximateExtent(const Sprite *sprite) {
    double resolution = 1.0;
    if (sprite->currentCostume >= 0 && static_cast<size_t>(sprite->currentCostume) < sprite->costumes.size()) {
        const int bitmapResolution = sprite->costumes[sprite->currentCostume].bitmapResolution;
        if (bitmapResolution > 0) resolution = bitmapResolution;
    }
    const double scale = sprite->size / 100.0 / resolution;
    const double width = (sprite->spriteWidthExact > 0.0f ? sprite->spriteWidthExact : sprite->spriteWidth) * scale * std::abs(sprite->stretchX) / 100.0;
    const double height = (sprite->spriteHeightExact > 0.0f ? sprite->spriteHeightExact : sprite->spriteHeight) * scale * std::abs(sprite->stretchY) / 100.0;
    return width + height;
}

} // namespace

void refresh() {
    const bool wanted = Scratch::interpolation && !Scratch::turbo;
    bool now = false;
    if (wanted) {
        WindowSE *window = Render::getGlobalRenderer() ? Render::getGlobalRenderer()->window : nullptr;
        if (window && window->getVsync()) {
            if (!refreshPolled || refreshPoll.hasElapsed(1000)) {
                refreshRate = window->getRefreshRate();
                refreshPoll.start();
                refreshPolled = true;
            }
            now = refreshRate > Scratch::FPS + 1.0;
        }
    }
    if (now == active) return;
    active = now;
    if (!active) {
        captured = false;
        for (Sprite *sprite : Scratch::sprites)
            sprite->interpolation.reset();
    } else {
        nextStep = clock.getTimeMsDouble();
    }
    Render::setRenderScale();
}

bool enabled() {
    return active;
}

void reset() {
    active = false;
    captured = false;
    refreshPolled = false;
    borrowed.clear();
    clock.start();
    stepClock.start();
    drawClock.start();
    nextStep = 0.0;
}

bool stepDue() {
    const double now = clock.getTimeMsDouble();
    if (now < nextStep) return false;
    const double interval = stepInterval();
    nextStep += interval;
    if (now - nextStep > interval) nextStep = now + interval;
    return true;
}

void beginStep() {
    captured = true;
    for (Sprite *sprite : Scratch::sprites) {
        if (!sprite->visible || sprite->isStage) {
            sprite->interpolation.reset();
            continue;
        }
        if (!sprite->interpolation) sprite->interpolation = std::make_unique<SpriteInterpolationState>();
        SpriteInterpolationState &state = *sprite->interpolation;
        state.costume = sprite->currentCostume;
        state.x = sprite->xPosition;
        state.y = sprite->yPosition;
        state.rotation = sprite->rotation;
        state.size = sprite->size;
        state.ghost = sprite->ghostEffect;
    }
}

void endStep() {
    stepClock.start();
}

bool extraFrameDue() {
    if (!active || !captured) return false;
    const double interval = displayInterval();
    if (nextStep - clock.getTimeMsDouble() <= interval * 0.5) return false;
    return drawClock.getTimeMsDouble() >= interval * 0.5;
}

double msUntilWake() {
    if (!active) return -1.0;
    const double untilStep = nextStep - clock.getTimeMsDouble();
    const double untilFrame = displayInterval() - drawClock.getTimeMsDouble();
    return std::max(0.0, std::min(untilStep, untilFrame));
}

void apply() {
    drawClock.start();
    if (!active || !captured) return;

    const double time = std::clamp(stepClock.getTimeMsDouble() / stepInterval(), 0.0, 1.0);

    borrowed.clear();
    for (Sprite *sprite : Scratch::sprites) {
        if (!sprite->interpolation || !sprite->visible) continue;
        const SpriteInterpolationState &from = *sprite->interpolation;

        Borrowed saved = {sprite, sprite->xPosition, sprite->yPosition, sprite->rotation, sprite->size, sprite->ghostEffect};
        bool changed = false;

        const double xDistance = sprite->xPosition - from.x;
        const double yDistance = sprite->yPosition - from.y;
        if (std::abs(xDistance) > 0.1 || std::abs(yDistance) > 0.1) {
            const double tolerance = std::min(240.0, std::max(50.0, 1.5 * approximateExtent(sprite)));
            if (std::sqrt(xDistance * xDistance + yDistance * yDistance) < tolerance) {
                sprite->xPosition = from.x + xDistance * time;
                sprite->yPosition = from.y + yDistance * time;
                changed = true;
            }
        }

        const float ghostChange = saved.ghost - from.ghost;
        if (ghostChange != 0.0f && std::abs(ghostChange) < 25.0f) {
            sprite->ghostEffect = from.ghost + ghostChange * static_cast<float>(time);
            changed = true;
        }

        if (from.costume == sprite->currentCostume) {
            double fromDirection, fromScaleX, fromScaleY, toDirection, toScaleX, toScaleY;
            renderedDirectionAndScale(from.rotation, from.size, sprite->rotationStyle, fromDirection, fromScaleX, fromScaleY);
            renderedDirectionAndScale(saved.rotation, saved.size, sprite->rotationStyle, toDirection, toScaleX, toScaleY);

            if (toDirection != fromDirection && (std::fmod(toDirection, 90.0) != 0.0 || std::fmod(fromDirection, 90.0) != 0.0)) {
                const double to = toDirection * PI / 180.0;
                const double start = fromDirection * PI / 180.0;
                sprite->rotation = std::atan2(std::sin(to) * time + std::sin(start) * (1.0 - time),
                                              std::cos(to) * time + std::cos(start) * (1.0 - time)) *
                                   180.0 / PI;
                changed = true;
            }

            if ((toScaleX != fromScaleX || toScaleY != fromScaleY) &&
                (toScaleX < 0) == (fromScaleX < 0) && std::abs(toScaleX - fromScaleX) < 100.0 && std::abs(toScaleY - fromScaleY) < 100.0) {
                sprite->size = from.size + (saved.size - from.size) * time;
                changed = true;
            }
        }

        if (changed) borrowed.push_back(saved);
    }
}

void restore() {
    for (const Borrowed &saved : borrowed) {
        saved.sprite->xPosition = saved.x;
        saved.sprite->yPosition = saved.y;
        saved.sprite->rotation = saved.rotation;
        saved.sprite->size = saved.size;
        saved.sprite->ghostEffect = saved.ghost;
    }
    borrowed.clear();
}

} // namespace Interpolation
