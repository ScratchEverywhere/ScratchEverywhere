#include "blockExecutor.hpp"
#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#include "bytecode_executor.hpp"
#include "collision.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <input.hpp>
#include <limits>
#include <log.hpp>
#include <renderer.hpp>
#include <speech_manager.hpp>
#include <utility>

std::pair<float, float> Scratch::screenToScratchCoords(float screenX, float screenY, int windowWidth, int windowHeight) {
    if ((Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GX2) && Render::renderMode == Render::BOTH_SCREENS) {
        // 3DS/Wii U res with both screens combined
        windowWidth = 400;
        windowHeight = 480;
    }

    float screenAspect = static_cast<float>(windowWidth) / windowHeight;
    float projectAspect = static_cast<float>(Scratch::projectWidth) / Scratch::projectHeight;

    float scratchX, scratchY;

    if (screenAspect > projectAspect) {
        // Vertical black bars
        float scale = static_cast<float>(windowHeight) / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (windowWidth - scaledProjectWidth) / 2.0f;

        // Remove bar offset and scale to project space
        float adjustedX = screenX - barWidth;
        scratchX = (adjustedX / scaledProjectWidth) * Scratch::projectWidth - (Scratch::projectWidth / 2.0f);
        scratchY = (Scratch::projectHeight / 2.0f) - (screenY / windowHeight) * Scratch::projectHeight;

    } else if (screenAspect < projectAspect) {
        // Horizontal black bars
        float scale = static_cast<float>(windowWidth) / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (windowHeight - scaledProjectHeight) / 2.0f;

        // Remove bar offset and scale to project space
        float adjustedY = screenY - barHeight;
        scratchX = (screenX / windowWidth) * Scratch::projectWidth - (Scratch::projectWidth / 2.0f);
        scratchY = (Scratch::projectHeight / 2.0f) - (adjustedY / scaledProjectHeight) * Scratch::projectHeight;

    } else {
        // no black bars..
        float scale = static_cast<float>(windowWidth) / Scratch::projectWidth;
        scratchX = (screenX / scale) - (Scratch::projectWidth / 2.0f);
        scratchY = (Scratch::projectHeight / 2.0f) - (screenY / scale);
        if ((Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GX2) && Render::renderMode == Render::BOTH_SCREENS) {
            scratchY -= 120;
        }
    }

    return std::make_pair(scratchX, scratchY);
}

void Scratch::cleanupSprites() {
    SpeechManager *speechManager = Render::getSpeechManager();
    for (Sprite *sprite : Scratch::sprites) {
        if (sprite) {
            if (speechManager) {
                speechManager->clearSpeech(sprite);
            }
            delete sprite;
        }
    }
    Scratch::sprites.clear();
    Scratch::spritesEpoch++;
}

bool Scratch::isColliding(const std::string &collisionType, Sprite *currentSprite, Sprite *targetSprite, const std::string &targetName) {
    if (collisionType == "mouse") {
        if (accurateCollision) return collision::pointInSprite(currentSprite, Input::mousePointer.x, Input::mousePointer.y);
        else return collision::pointInSpriteFast(currentSprite, Input::mousePointer.x, Input::mousePointer.y);
    } else if (collisionType == "edge") {
        if (accurateCollision) return collision::spriteOnEdge(currentSprite);
        else return collision::spriteOnEdgeFast(currentSprite);
    } else if (collisionType == "sprite") {
        if (targetSprite == nullptr && !targetName.empty()) {
            for (Sprite *sprite : sprites) {
                if (sprite->name == targetName && sprite->visible) {
                    targetSprite = sprite;
                    break;
                }
            }
        }

        if (targetSprite == nullptr || !targetSprite->visible || !currentSprite->visible) {
            return false;
        }

        if (accurateCollision) return collision::spriteInSprite(currentSprite, targetSprite);
        else return collision::spriteInSpriteFast(currentSprite, targetSprite);
    } else {
        Log::logWarning("Invalid collision type " + collisionType);
        return false;
    }
}

void Scratch::gotoXY(Sprite *sprite, double x, double y) {
    if (sprite->isStage) return;

    const double oldX = sprite->xPosition;
    const double oldY = sprite->yPosition;
    if (Scratch::fencing) fenceSpriteWithinBounds(sprite, x, y);
    sprite->xPosition = x;
    sprite->yPosition = y;

    if (sprite->penData.down && (oldX != sprite->xPosition || oldY != sprite->yPosition)) {
        if (accuratePen) Render::penMoveAccurate(oldX, oldY, sprite->xPosition, sprite->yPosition, sprite);
        else Render::penMoveFast(oldX, oldY, sprite->xPosition, sprite->yPosition, sprite);
    }
    if (sprite->visible) Scratch::forceRedraw = true;
}

void Scratch::fenceSpriteWithinBounds(Sprite *sprite, double &x, double &y) {
    if (std::abs(x) < Scratch::projectWidth * 0.3 && std::abs(y) < Scratch::projectHeight * 0.3)
        return;

    if (sprite->spriteWidth == 0 || sprite->spriteHeight == 0) loadCurrentCostumeImage(sprite);

    const collision::AABB bounds = collision::getFenceBounds(sprite);
    constexpr double fenceWidth = 15.0;

    const double width = bounds.right - bounds.left;
    const double height = bounds.top - bounds.bottom;
    const double inset = std::floor(std::min(width, height) * 0.5);

    const double sx = (Scratch::projectWidth * 0.5) - std::min(fenceWidth, inset);
    const double sy = (Scratch::projectHeight * 0.5) - std::min(fenceWidth, inset);

    const double dx = x - sprite->xPosition;
    const double dy = y - sprite->yPosition;

    if (bounds.right + dx < -sx) {
        x = std::ceil(sprite->xPosition - (sx + bounds.right));
    } else if (bounds.left + dx > sx) {
        x = std::floor(sprite->xPosition + (sx - bounds.left));
    }

    if (bounds.top + dy < -sy) {
        y = std::ceil(sprite->yPosition - (sy + bounds.top));
    } else if (bounds.bottom + dy > sy) {
        y = std::floor(sprite->yPosition + (sy - bounds.bottom));
    }
}

void Scratch::setDirection(Sprite *sprite, double direction) {
    if (sprite->isStage) return;
    if (direction == std::numeric_limits<double>::infinity() || direction == -std::numeric_limits<double>::infinity() || std::isnan(direction)) {
        return;
    }

    sprite->rotation = direction - floor((direction + 179) / 360) * 360;
    if (sprite->visible) Scratch::forceRedraw = true;
}

void Scratch::setStageSize(int width, int height) {
    width = std::clamp(width, 1, 4096);
    height = std::clamp(height, 1, 4096);
    if (width == projectWidth && height == projectHeight) return;
    projectWidth = width;
    projectHeight = height;
    Render::cleanupPen();
    Render::initPen();
    Render::setRenderScale();
    for (Sprite *sprite : sprites)
        sprite->renderInfo.forceUpdate = true;
    forceRedraw = true;
}

void Scratch::setFramerate(int fps) {
    fps = std::clamp(fps, 0, 250);
    if (fps == 0) fps = Render::currentRenderer == Renderers::SDL2 ? 255 : 60;
    FPS = fps;
}

void Scratch::setHighQualityPen(bool enabled) {
    if (hqpen == enabled) return;
    hqpen = enabled;
    Render::cleanupPen();
    Render::initPen();
    Render::setRenderScale();
    for (Sprite *sprite : sprites)
        sprite->renderInfo.forceUpdate = true;
    forceRedraw = true;
}

void Scratch::setSize(Sprite *sprite, double requestedPercent) {
    if (sprite->isStage) return;

    if (!Scratch::fencing) {
        sprite->size = requestedPercent;
        if (Scratch::highQualitySvgs)
            Render::resizeSVGs(sprite);
        return;
    }

    double minScale;
    double maxScale;
    if (sprite->spriteWidth < 1 || sprite->spriteHeight < 1) {
        minScale = 0.01;
        maxScale = 18.0;
    } else {
        const Costume &costume = sprite->costumes[sprite->currentCostume];
        const double exactWidth = sprite->spriteWidthExact;
        const double exactHeight = sprite->spriteHeightExact;
#ifdef __XBOX__
        const bool isHalved = Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2;
        const double sprWidth = isHalved ? exactWidth : exactWidth / costume.bitmapResolution;
        const double sprHeight = isHalved ? exactHeight : exactHeight / costume.bitmapResolution;
#else
        const double sprWidth = exactWidth / costume.bitmapResolution;
        const double sprHeight = exactHeight / costume.bitmapResolution;
#endif
        minScale = std::min(1.0, std::max(5.0 / sprWidth, 5.0 / sprHeight));
        maxScale = std::min((1.5 * Scratch::projectWidth) / sprWidth, (1.5 * Scratch::projectHeight) / sprHeight);
    }

    sprite->size = std::clamp(requestedPercent / 100.0, minScale, maxScale) * 100.0;
    if (Scratch::highQualitySvgs)
        Render::resizeSVGs(sprite);
    if (sprite->visible) Scratch::forceRedraw = true;
}

Sprite *Scratch::createClone(Sprite *original) {
    if (Scratch::cloneCount >= Scratch::maxClones) return nullptr;
    if (!original || original->isStage) return nullptr;
    static uint64_t spawnCounter = 0;
    Sprite *spriteToClone = new Sprite();
    spriteToClone->spawnOrder = ++spawnCounter;
    spriteToClone->name = original->name;
    spriteToClone->isStage = false;
    spriteToClone->draggable = original->draggable;
    spriteToClone->visible = original->visible;
    spriteToClone->isClone = true;
    spriteToClone->toDelete = false;
    spriteToClone->shouldDoSpriteClick = original->shouldDoSpriteClick;
    spriteToClone->currentCostume = original->currentCostume;
    spriteToClone->xPosition = original->xPosition;
    spriteToClone->yPosition = original->yPosition;
    spriteToClone->size = original->size;
    spriteToClone->stretchX = original->stretchX;
    spriteToClone->stretchY = original->stretchY;
    spriteToClone->rotation = original->rotation;
    spriteToClone->layer = original->layer;
    spriteToClone->rotationStyle = original->rotationStyle;
    spriteToClone->spriteWidth = original->spriteWidth;
    spriteToClone->spriteHeight = original->spriteHeight;
    spriteToClone->spriteWidthExact = original->spriteWidthExact;
    spriteToClone->spriteHeightExact = original->spriteHeightExact;
    spriteToClone->instrument = original->instrument;
    spriteToClone->ghostEffect = original->ghostEffect;
    spriteToClone->brightnessEffect = original->brightnessEffect;
    spriteToClone->colorEffect = original->colorEffect;
    spriteToClone->fisheyeEffect = original->fisheyeEffect;
    spriteToClone->whirlEffect = original->whirlEffect;
    spriteToClone->pixelateEffect = original->pixelateEffect;
    spriteToClone->mosaicEffect = original->mosaicEffect;
    spriteToClone->pitch = original->pitch;
    spriteToClone->pan = original->pan;
    spriteToClone->penData = original->penData;
    spriteToClone->textToSpeechData = original->textToSpeechData;
    spriteToClone->variables = original->variables;
    spriteToClone->lists = original->lists;
    spriteToClone->sounds = original->sounds;
    spriteToClone->costumes = original->costumes;
    spriteToClone->costumeNameIndex = original->costumeNameIndex;
    spriteToClone->broadcasts = original->broadcasts;
    spriteToClone->renderInfo.forceUpdate = true;
    spriteToClone->hats = original->hats;

    Sprite *trueOriginal = original->isClone ? original->cloneOriginal : original;
    spriteToClone->cloneOriginal = trueOriginal;
    BytecodeExecutor::buildCloneLinkTable(spriteToClone, trueOriginal);
#ifdef ENABLE_CACHING
    BlockExecutor::linkPointers(spriteToClone);
#endif

    int sourceIndex = (Scratch::sprites.size() - 1) - original->layer;
    if (sourceIndex < 0) sourceIndex = 0;
    if (sourceIndex >= (int)Scratch::sprites.size()) sourceIndex = Scratch::sprites.size() - 1;

    auto it = Scratch::sprites.insert(Scratch::sprites.begin() + sourceIndex + 1, spriteToClone);

    for (size_t i = 0; i < sourceIndex + 1; i++) {
        Scratch::sprites[i]->layer = (Scratch::sprites.size() - 1) - i;
    }
    BlockExecutor::sortSprites = true;

#ifdef ENABLE_JS_EXTENSIONS
    jsext::emitTargetCreated(spriteToClone, original);
#endif
    BlockExecutor::runAllBlocksByOpcodeInSprite("control_start_as_clone", spriteToClone);
    Scratch::cloneCount++;
    return spriteToClone;
}

void Scratch::deleteClone(Sprite *clone) {
    if (!clone || !clone->isClone || clone->toDelete) return;
    clone->toDelete = true;
    BlockExecutor::spritesPendingDelete = true;
    for (ScriptThread *t : BlockExecutor::threads) {
        if (t->sprite == clone) t->finished = true;
    }
    for (BytecodeThread *t : BytecodeExecutor::threads) {
        if (t->sprite == clone) t->finished = true;
    }
    Scratch::cloneCount--;
}

void Scratch::deleteSprite(Sprite *sprite) {
    if (!sprite || sprite->isStage) return;
    if (sprite->isClone) {
        deleteClone(sprite);
        return;
    }

    for (Sprite *other : std::vector<Sprite *>(Scratch::sprites)) {
        if (other->isClone && other->cloneOriginal == sprite) deleteClone(other);
    }
    if (sprite->toDelete) return;
    sprite->toDelete = true;
    BlockExecutor::spritesPendingDelete = true;
    for (ScriptThread *t : BlockExecutor::threads) {
        if (t->sprite == sprite) t->finished = true;
    }
    for (BytecodeThread *t : BytecodeExecutor::threads) {
        if (t->sprite == sprite) t->finished = true;
    }
    if (Input::draggingSprite == sprite) Input::draggingSprite = nullptr;
}

void Scratch::sortSprites() {
    std::sort(sprites.begin(), sprites.end(),
              [](const Sprite *a, const Sprite *b) {
                  if (a->isStage && !b->isStage) return false;
                  if (!a->isStage && b->isStage) return true;
                  return a->layer > b->layer;
              });

    unsigned int currentLayer = sprites.size() - 1;
    for (auto *sprite : sprites)
        sprite->layer = currentLayer--;
}
