#include "blockExecutor.hpp"
#include <runtime/unzip.hpp>
#include <unordered_set>
#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#include "bytecode_executor.hpp"
#include "collision.hpp"
#include "interpolation.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <input.hpp>
#include <limits>
#include <log.hpp>
#include <memory>
#include <renderer.hpp>
#include <speech_manager.hpp>
#include <timer.hpp>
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
    stopProjectMemoryCount();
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
    for (Sprite *sprite : BlockExecutor::deletedSprites)
        delete sprite;
    BlockExecutor::deletedSprites.clear();
    Scratch::spritesEpoch++;
}

bool Scratch::isColliding(const std::string &collisionType, Sprite *currentSprite, Sprite *targetSprite, const std::string &targetName) {
    if (collisionType == "mouse") {
        if (accurateCollision) return collision::pointInSprite(currentSprite, Input::mouseTouchX(), Input::mouseTouchY());
        else return collision::pointInSpriteFast(currentSprite, Input::mouseTouchX(), Input::mouseTouchY());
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

    if (sprite->penData.down) {
        if (accuratePen) Render::penMoveAccurate(oldX, oldY, sprite->xPosition, sprite->yPosition, sprite);
        else Render::penMoveFast(oldX, oldY, sprite->xPosition, sprite->yPosition, sprite);
    }
    if (sprite->visible || sprite->penData.down) Scratch::forceRedraw = true;
}

void Scratch::fenceSpriteWithinBounds(Sprite *sprite, double &x, double &y) {
    if (!sprite->centerOutsideImage && std::abs(x) < Scratch::projectWidth * 0.3 && std::abs(y) < Scratch::projectHeight * 0.3)
        return;

    if (sprite->spriteWidth == 0 || sprite->spriteHeight == 0) loadCurrentCostumeImage(sprite);

    const double drawnX = std::floor(sprite->xPosition + 0.5);
    const double drawnY = std::floor(sprite->yPosition + 0.5);
    const collision::ExactBounds bounds = collision::getFenceBounds(sprite, drawnX, drawnY);
    constexpr double fenceWidth = 15.0;

    const double width = bounds.right - bounds.left;
    const double height = bounds.top - bounds.bottom;
    const double inset = std::floor(std::min(width, height) * 0.5);

    const double sx = (Scratch::projectWidth * 0.5) - std::min(fenceWidth, inset);
    const double sy = (Scratch::projectHeight * 0.5) - std::min(fenceWidth, inset);

    const double dx = x - drawnX;
    const double dy = y - drawnY;

    if (bounds.right + dx < -sx) {
        x = std::ceil(drawnX - (sx + bounds.right));
    } else if (bounds.left + dx > sx) {
        x = std::floor(drawnX + (sx - bounds.left));
    }

    if (bounds.top + dy < -sy) {
        y = std::ceil(drawnY - (sy + bounds.top));
    } else if (bounds.bottom + dy > sy) {
        y = std::floor(drawnY + (sy - bounds.bottom));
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
    Render::updateVsync();
    Interpolation::refresh();
}

void Scratch::setInterpolation(bool enabled) {
    interpolation = enabled;
    Interpolation::refresh();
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

    if (sprite->spriteWidthExact <= 0 || sprite->spriteHeightExact <= 0) loadCurrentCostumeImage(sprite);

    double minScale;
    double maxScale;
    if (sprite->currentCostumeImage == nullptr || sprite->costumes.empty()) {
        minScale = 0.01;
        maxScale = 18.0;
    } else {
        const Costume &costume = sprite->costumes[sprite->currentCostume];
        const double exactWidth = sprite->spriteWidthExact;
        const double exactHeight = sprite->spriteHeightExact;
        const bool isHalved = Scratch::bitmapHalfQuality && !costume.isSVG && costume.bitmapResolution == 2;
        const double sprWidth = isHalved ? exactWidth : exactWidth / costume.bitmapResolution;
        const double sprHeight = isHalved ? exactHeight : exactHeight / costume.bitmapResolution;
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
    spriteToClone->centerOutsideImage = original->centerOutsideImage;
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
    spriteToClone->edgeHatValues = original->edgeHatValues;
    spriteToClone->currentCostumeImage = original->currentCostumeImage;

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

static void detachDeleted(Sprite *sprite) {
    if (sprite->visible) Scratch::forceRedraw = true;
    sprite->visible = false;
    BlockExecutor::spritesPendingDelete = true;

    std::vector<Sprite *> &sprites = Scratch::sprites;
    const auto position = std::find(sprites.begin(), sprites.end(), sprite);
    if (position == sprites.end()) return;
    const size_t inFront = position - sprites.begin();
    sprites.erase(position);
    for (size_t i = 0; i < inFront; i++)
        sprites[i]->layer = (sprites.size() - 1) - i;
    BlockExecutor::deletedSprites.push_back(sprite);
}

void Scratch::deleteClone(Sprite *clone) {
    if (!clone || !clone->isClone || clone->toDelete) return;
    clone->toDelete = true;
    detachDeleted(clone);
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
    detachDeleted(sprite);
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

namespace {
template <class V>
size_t vectorBytes(const V &v) {
    return v.capacity() * sizeof(typename V::value_type);
}

size_t heapBytes(const std::string &s) {
    const char *object = reinterpret_cast<const char *>(&s);
    const bool inline_ = s.data() >= object && s.data() < object + sizeof(s);
    return inline_ ? 0 : s.capacity() + 1;
}

size_t stringsBytes(const std::vector<std::string> &v) {
    size_t bytes = vectorBytes(v);
    for (const auto &s : v)
        bytes += heapBytes(s);
    return bytes;
}

template <class M>
size_t hashMapBytes(const M &m) {
    return m.bucket_count() * sizeof(void *) + m.size() * (sizeof(typename M::value_type) + 2 * sizeof(void *));
}

size_t chunkBytes(const BytecodeChunk &c) {
    size_t bytes = vectorBytes(c.instructions) + vectorBytes(c.numberConstants) + stringsBytes(c.stringConstants) + c.boolConstants.capacity() / 8 + vectorBytes(c.colorConstants) + vectorBytes(c.constants) + stringsBytes(c.strings);
    bytes += vectorBytes(c.opcodeSlots) + vectorBytes(c.variableSlots) + vectorBytes(c.listSlots);
    bytes += vectorBytes(c.paramKinds) + vectorBytes(c.paramNames) + vectorBytes(c.paramKindsStart) + vectorBytes(c.paramKindsCount);
    bytes += vectorBytes(c.procedures) + vectorBytes(c.scripts) + vectorBytes(c.escapeBlockOrdinals);
    bytes += vectorBytes(c.callSitePcs) + vectorBytes(c.callSiteDepths);
    bytes += vectorBytes(c.escapeWriteStart) + vectorBytes(c.escapeWriteCount) + vectorBytes(c.escapeWrittenVariables);
    return bytes;
}

template <typename T>
size_t sharedBytes(const SharedVector<T> &v, std::unordered_set<const void *> &seen) {
    return seen.insert(v.storage()).second ? v.capacity() * sizeof(T) : 0;
}

template <typename T>
size_t sharedBytes(const SharedVector<T> &v) {
    return v.capacity() * sizeof(T);
}

size_t linkBytes(const BytecodeLinkTable &l, std::unordered_set<const void *> &seenShared) {
    return sharedBytes(l.opcodes, seenShared) + sharedBytes(l.positional, seenShared) + sharedBytes(l.escapeBlocks, seenShared) + sharedBytes(l.scriptBlocks, seenShared) + vectorBytes(l.variables) + vectorBytes(l.lists);
}

size_t blockBytes(Block *root, std::unordered_set<const Block *> &seen) {
    size_t bytes = 0;
    std::vector<Block *> pending{root};
    while (!pending.empty()) {
        Block *block = pending.back();
        pending.pop_back();
        for (; block && seen.insert(block).second; block = block->nextBlock) {
            bytes += sizeof(Block) + heapBytes(block->opcode);
            if (block->hasProcedure()) {
                const BlockProcedureData &procedure = block->procedure();
                bytes += sizeof(BlockProcedureData) + heapBytes(procedure.bytecodeCallOpcode);
                bytes += stringsBytes(procedure.argumentIDs) + stringsBytes(procedure.argumentNames) + vectorBytes(procedure.argumentDefaults);
            }
            bytes += vectorBytes(block->inputs) + vectorBytes(block->fields);
            for (const auto &[name, input] : block->inputs) {
                bytes += heapBytes(name) + heapBytes(input.variableId);
                if (input.block) pending.push_back(input.block);
            }
            for (const auto &[name, field] : block->fields)
                bytes += heapBytes(name) + heapBytes(field.value) + heapBytes(field.id);
            if (block->MyBlockDefinitionID) pending.push_back(block->MyBlockDefinitionID);
            bytes += block->inputMap.storageBytes() + block->fieldMap.storageBytes();
            for (auto it = block->inputMap.begin(); it != block->inputMap.end(); ++it)
                bytes += heapBytes(it->first);
            for (auto it = block->fieldMap.begin(); it != block->fieldMap.end(); ++it)
                bytes += heapBytes(it->first);
        }
    }
    return bytes;
}
} // namespace

namespace {
/// Walks everything a project keeps in memory, in steps short enough to run between frames.
class ProjectMemoryCounter {
  public:
    ProjectMemoryCounter() { start(); }

    /// Begins a new count. Scripts don't change while a project runs, so they are only ever counted once.
    void start() {
        nextSprite = nextStringChunk = 0;
        maskImages = {};
        seenShared.clear();
        masks.clear();
        images.clear();
        bytes = vectorBytes(Scratch::sprites) + Unzip::zipBuffer.capacity();
        for (const auto &[name, image] : Scratch::costumeImages)
            images.insert(image.get());
    }

    /// Counts for about budgetMs, or to the end if it's negative. Returns whether everything has been counted.
    bool step(double budgetMs) {
        Timer timer(true, true);
        const auto spent = [&] { return budgetMs >= 0 && timer.getTimeMsDouble() >= budgetMs; };
        while (nextSprite < Scratch::sprites.size()) {
            countSprite(Scratch::sprites[nextSprite++]);
            if (spent()) return false;
        }
        while (!scripts.empty()) {
            Block *script = scripts.back();
            scripts.pop_back();
            scriptBytes += blockBytes(script, seenBlocks);
            if (spent()) return false;
        }
        while (StringPool::memoryBytes(nextStringChunk, bytes)) {
            if (spent()) return false;
        }
        bytes += scriptBytes;
        return true;
    }

    size_t bytes = 0;
    Scratch::ImageMemory maskImages;

  private:
    size_t nextSprite = 0;
    size_t nextStringChunk = 0;
    size_t scriptBytes = 0;
    std::vector<Block *> scripts; // Owned by the project, so they outlive any clone.
    // Sprites and images can be deleted between steps: these are only compared, never followed.
    std::unordered_set<const Block *> seenBlocks;
    std::unordered_set<const void *> seenShared;
    std::unordered_set<const CollisionMask *> masks;
    std::unordered_set<const Image *> images;

    void countSprite(const Sprite *sprite) {
        if (!seenShared.insert(sprite).second) return; // A clone made since the last step moved it back in the list.
        bytes += sizeof(Sprite) + heapBytes(sprite->name);
        bytes += vectorBytes(sprite->collisionPoints);

        bytes += vectorBytes(sprite->costumes);
        for (const Costume &costume : sprite->costumes) {
            bytes += heapBytes(costume.id) + heapBytes(costume.name) + heapBytes(costume.fullName) + heapBytes(costume.dataFormat);
            const CollisionMask *mask = costume.collisionMask.get();
            if (!mask || !masks.insert(mask).second) continue;
            bytes += sizeof(CollisionMask) + mask->alphaPixels.capacity() / 8;
            if (mask->image && images.insert(mask->image.get()).second) {
                maskImages.cpuBytes += mask->image->cpuBytes();
                maskImages.gpuBytes += mask->image->gpuBytes();
            }
        }
        if (seenShared.insert(sprite->sounds.storage()).second) {
            bytes += sharedBytes(sprite->sounds);
            for (const Sound &sound : sprite->sounds)
                bytes += heapBytes(sound.id) + heapBytes(sound.name) + heapBytes(sound.dataFormat) + heapBytes(sound.fullName);
        }
        const bool countNameIndex = seenShared.insert(sprite->costumeNameIndex.storage()).second;
        const bool countBroadcasts = seenShared.insert(sprite->broadcasts.storage()).second;
        const bool countHats = seenShared.insert(sprite->hats.storage()).second;
        if (countNameIndex) bytes += hashMapBytes(sprite->costumeNameIndex.get());
        if (countBroadcasts) bytes += hashMapBytes(sprite->broadcasts.get());
        if (countHats) bytes += hashMapBytes(sprite->hats.get());

        bytes += hashMapBytes(sprite->variables) + hashMapBytes(sprite->lists) + hashMapBytes(sprite->variablesByName) + hashMapBytes(sprite->firstVariableIds) + hashMapBytes(sprite->customHatBlock);
        for (const auto &[key, variable] : sprite->variables) {
            bytes += heapBytes(key) + heapBytes(variable.id) + heapBytes(variable.name);
            if (const auto *text = std::get_if<std::shared_ptr<const std::string>>(&variable.value)) {
                if (*text) bytes += sizeof(std::string) + heapBytes(**text);
            }
        }
        for (const auto &[key, list] : sprite->lists) {
            bytes += heapBytes(key) + heapBytes(list.id) + heapBytes(list.name) + vectorBytes(list.items);
        }
        for (const auto &[key, variable] : sprite->variablesByName)
            bytes += heapBytes(key);
        for (const auto &[name, id] : sprite->firstVariableIds)
            bytes += heapBytes(name) + heapBytes(id);
        if (countNameIndex) {
            for (const auto &[key, index] : sprite->costumeNameIndex)
                bytes += heapBytes(key);
        }
        if (countBroadcasts) {
            for (const auto &[key, broadcast] : sprite->broadcasts)
                bytes += heapBytes(key) + heapBytes(broadcast.id) + heapBytes(broadcast.name);
        }
        if (countHats) {
            for (const auto &[key, hats] : sprite->hats)
                bytes += heapBytes(key) + vectorBytes(hats);
        }
        for (const auto &[key, hat] : sprite->customHatBlock)
            bytes += heapBytes(key);

        if (countHats) {
            for (const auto &[opcode, hats] : sprite->hats)
                scripts.insert(scripts.end(), hats.begin(), hats.end());
        }
        for (const auto &[code, hat] : sprite->customHatBlock)
            scripts.push_back(hat);

        if (sprite->bytecode) bytes += chunkBytes(*sprite->bytecode);
        if (sprite->bytecodeLink) bytes += linkBytes(*sprite->bytecodeLink, seenShared);
    }
};

std::unique_ptr<ProjectMemoryCounter> memoryCounter;
bool memoryCounted = false;
size_t countedProjectBytes = 0;
Scratch::ImageMemory countedMaskImages;
} // namespace

size_t Scratch::projectMemoryBytes() {
    if (memoryCounted) return countedProjectBytes;
    ProjectMemoryCounter counter;
    counter.step(-1);
    return counter.bytes;
}

bool Scratch::stepProjectMemoryCount(double budgetMs) {
    if (!memoryCounter) memoryCounter = std::make_unique<ProjectMemoryCounter>();
    if (!memoryCounter->step(budgetMs)) return false;
    countedProjectBytes = memoryCounter->bytes;
    countedMaskImages = memoryCounter->maskImages;
    memoryCounted = true;
    memoryCounter->start();
    return true;
}

void Scratch::stopProjectMemoryCount() {
    memoryCounter.reset();
    memoryCounted = false;
}

const Scratch::ImageMemory *Scratch::countedMaskImageMemory() {
    return memoryCounted ? &countedMaskImages : nullptr;
}
