#pragma once
#include "blockExecutor.hpp"
#include "types.hpp"
#include <image.hpp>
#include <se_export.hpp>
#include <set>
#include <string>
#include <time.hpp>
#include <unordered_map>
#include <vector>

#ifdef ENABLE_CUSTOM_EXTENSIONS
#include <extensions/meta.hpp>
#endif

#if defined(__EMSCRIPTEN__) || defined(__PLAYDATE__)
#define SE_FRAME_STEPPED
#endif

enum class ProjectType {
    UNZIPPED,
    EMBEDDED,
    UNEMBEDDED
};

#ifdef ENABLE_MENU
class PauseMenu;
#endif
class BlockExecutor;
extern BlockExecutor executor;

class SE_EXPORT Scratch {
  public:
#ifdef ENABLE_CUSTOM_EXTENSIONS
    static std::vector<std::unique_ptr<extensions::Extension>> extensions;
#endif

    static bool initializeRuntime();
    static void initializeScratchProject();
    static bool getInputValue(Block *block, const std::string &inputName, ScriptThread *thread, Sprite *sprite, Value &outValue);

    template <typename T>
    static bool getInputValueAs(Block *block, const std::string &inputName, ScriptThread *thread, Sprite *sprite, T &outValue);

    static ParsedInput *getInput(Block *block, const std::string &inputName);
    static void resetInput(Block *block, const std::string &inputName = "");

    /**
     * Returns the distinct Scratch controls ("up arrow", "w", "space", ...) that
     * the currently loaded project reacts to.
     */
    static std::vector<std::string> getUsedControls();

    /**
     * Runs a single step of execution.
     * @return First bool for if loop should be continued, second bool for exit code
     */
    static std::pair<bool, bool> stepScratchProject(ScriptThread &monitorDisplayThread);
    static bool startScratchProject();
#ifdef SE_FRAME_STEPPED
    /**
     * True while a project is running on a frame-stepped platform (see SE_FRAME_STEPPED).
     * startScratchProject() then runs a single step per call and must be called
     * again on the next frame until this becomes false.
     */
    static bool projectStepping;
#endif
    static void cleanupScratchProject();

    static void greenFlagClicked();
    static void stopClicked();
    static void stopAll();

    static std::pair<float, float> screenToScratchCoords(float screenX, float screenY, int windowWidth, int windowHeight);

    static ParsedField *getField(Block &block, const std::string &fieldName);
    static std::string getFieldValue(Block &block, const std::string &fieldName);
    static const std::string &getFieldId(Block &block, const std::string &fieldName);
    static std::string getListName(Block &block);
    static ValueList *getListItems(Block &block, Sprite *sprite);
    static ValueList *getListItems(const std::string &name, Sprite *sprite);

    static bool resolveSoundName(Sprite *sprite, const Value &soundValue, std::string &outFullName, std::string &outName);

    /**
     * Starts the sound `fullName` at the sprite's volume so that "play sound until done" can wait on it with `isSoundStillPlaying`.
     */
    static uint32_t startSoundUntilDone(Sprite *sprite, const std::string &fullName, const std::string &soundName);
    static bool isSoundStillPlaying(const std::string &fullName, uint32_t start);

    /**
     * Frees every Sprite from memory.
     */
    static void cleanupSprites();

    static void gotoXY(Sprite *sprite, double x, double y);
    static void fenceSpriteWithinBounds(Sprite *sprite, double &x, double &y);
    static bool isColliding(const std::string &collisionType, Sprite *currentSprite, Sprite *targetSprite = nullptr, const std::string &targetName = "");
    static bool isTouchingObject(Sprite *sprite, const std::string &targetName);
    static void switchCostume(Sprite *sprite, double costumeIndex);
    static void setDirection(Sprite *sprite, double direction);

    static void setSize(Sprite *sprite, double percent);

    static void setStageSize(int width, int height);
    static void setFramerate(int fps);
    static void setInterpolation(bool enabled);
    static void setHighQualityPen(bool enabled);

    static Sprite *createClone(Sprite *original);
    static void deleteClone(Sprite *clone);

    static void deleteSprite(Sprite *sprite);
    static void sortSprites();
    static void moveLayer(Sprite *s, int layers);

    static std::unordered_map<std::string, std::shared_ptr<Image>> costumeImages;
    /** Raised whenever costumeImages gains, loses or replaces an image */
    static uint64_t costumeImagesGeneration;
    static std::set<std::string> failedCostumeImages;

    // Costumes there was no memory for. Failing to load one is slow, and a script can switch to it any number of times
    // a frame, so each has to wait before it is tried again, for longer every time.
    struct CostumeRetry {
        uint32_t frame = 0;
        uint32_t delay = 30;
    };
    static std::unordered_map<std::string, CostumeRetry> costumeRetries;
    static void loadCurrentCostumeImage(Sprite *sprite);
    static void flushCostumeImages();
    static void freeUnusedCostumeImages(const Image *keep = nullptr, bool evictHidden = false);
    /** Drops unused costume images, the least useful first, until `bytes` are freed. Returns how much was.
     *  Leaves alone the ones used in the last `minIdleFrames`. */
    static size_t freeCostumeImages(size_t bytes, bool evictHidden = false, uint32_t minIdleFrames = 0);
    /** Loads images again at a lower quality, the largest first and also the ones in use, until `bytes` are freed.
     *  New images get that quality too, until the project stops. Returns how much was freed. */
    static size_t lowerImageQuality(size_t bytes);
    static void reclaimMemory(bool hard);

    static bool releaseProjectArchive();
    struct ImageMemory {
        size_t cpuBytes = 0, gpuBytes = 0;
    };
    /** Counts the project's memory, or returns the last finished background count while one is kept up to date */
    static size_t projectMemoryBytes();
    /** Counts for about budgetMs, resuming where the last call stopped. True when that finished a count */
    static bool stepProjectMemoryCount(double budgetMs);
    /** Drops the background count, for when nothing keeps it up to date or its project goes away */
    static void stopProjectMemoryCount();
    /** Images only collision masks hold, from the background count. Null without a finished one */
    static const ImageMemory *countedMaskImageMemory();

    static bool hasNativeExtensions;

    static double tempo;

    static int projectWidth;
    static int projectHeight;
    static std::unordered_map<std::string, std::string> unresolvedVariableNames;
    static int FPS;
    static int cloneCount;
    static int maxClones;
    static uint8_t textureQuality; // 0 = low, 1 = med, 2 = high
    static bool qualityLowered;    // textureQuality is below the setting, because the images did not fit
    static bool smartQuality;      // each image picks its own quality by free memory, up to textureQuality
    static void setTextureQuality(const std::string &name);
#if defined(__PSP__) || defined(__NDS__) || defined(GAMECUBE) || defined(__PLAYDATE__) || defined(__3DS__) || defined(__XBOX__)
    static constexpr const char *defaultTextureQuality = "Low";
#elif defined(WII) || defined(VITA)
    static constexpr const char *defaultTextureQuality = "Medium";
#else
    static constexpr const char *defaultTextureQuality = "High";
#endif
    static bool turbo;
    static bool interpolation;
    static bool fencing;
    static bool hqpen;
    static bool accuratePen;
    static bool accurateCollision;
    static bool miscellaneousLimits;
    static bool shouldStop;
    static bool forceRedraw;
    static bool warpTimer;
    static bool highQualitySvgs;
    static bool imageCache;
    static bool bitmapHalfQuality;
    static bool debugVars;
    static bool sb3InRam;
    static bool useBytecode;
    static bool useJit;
    static std::string runtimeOverride;
    static bool bytecodeCacheTooNew;

    static double counter;

    static bool nextProject;
    static Value dataNextProject;
    static std::string newBroadcast;

#ifdef ENABLE_MENU
    static PauseMenu *pauseMenu;
#endif

    static std::vector<Sprite *> sprites;
    static uint64_t spritesEpoch;
    static Sprite *stageSprite;
    static std::vector<Block *> blocks;
    static std::string answer;
    static ProjectType projectType;

    static bool useCustomUsername;
    static std::string customUsername;

#ifdef ENABLE_CLOUDVARS
    static bool cloudProject;
    static std::string cloudUsername;
#endif
};

#define GET_INPUT_VALUE_AS_TEMPLATE_EXTERN(T) extern template bool Scratch::getInputValueAs<T>(Block *, const std::string &, ScriptThread *, Sprite *, T &outValue)
GET_INPUT_VALUE_AS_TEMPLATE_EXTERN(Value);
GET_INPUT_VALUE_AS_TEMPLATE_EXTERN(double);
GET_INPUT_VALUE_AS_TEMPLATE_EXTERN(std::string);
GET_INPUT_VALUE_AS_TEMPLATE_EXTERN(bool);
GET_INPUT_VALUE_AS_TEMPLATE_EXTERN(Color);
