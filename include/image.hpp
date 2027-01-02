#pragma once
#include "nonstd/expected.hpp"
#include <optional>
#include <se_export.hpp>
#ifdef ENABLE_SVG
#include "lunasvg.h"
#endif
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory.h>
#include <runtime/costume_ranking.hpp>
#include <string>
#include <types.hpp>
#include <vector>
#include <zip_archive.hpp>

constexpr const char *EXTERNAL_IMAGE_PREFIX = "file://";
inline std::string externalImagePath(const std::string &absolutePath) { return EXTERNAL_IMAGE_PREFIX + absolutePath; }

struct SE_EXPORT ImageSubrect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct SE_EXPORT ImageRenderParams {
    float x = 0.0f;
    float y = 0.0f;
    float scale = 1.0f;
    float stretchX = 1.0f;
    float stretchY = 1.0f;
    float rotCos = 1.0f;
    float rotSin = 0.0f;
    bool centered = true;
    float opacity = 1.0f;
    int brightness = 0;
    float rotation = 0;
    bool flip = false;
    bool blend = true;
    bool hasRotationTrig = false;
    ImageSubrect *subrect = nullptr;

    float colorEffect = 0.0f;
    float fisheyeEffect = 0.0f;
    float whirlEffect = 0.0f;
    float pixelateEffect = 0.0f;
    float mosaicEffect = 0.0f;
};

enum class SE_EXPORT ImageFormat {
    None,
    RGBA8,
    RGBA4,
    RGB565,
    PAL8, // used by GL2D (NDS)
};

struct SE_EXPORT ImageData {
    int width = 0;
    int height = 0;
    ImageFormat format = ImageFormat::None;
    int pitch = 0;
    void *pixels = nullptr;
    float scale = 1.0f;
    ImageSubrect crop;

    bool isCropped() const { return crop.w > 0; }
    int storedWidth() const { return isCropped() ? crop.w : width; }
    int storedHeight() const { return isCropped() ? crop.h : height; }
};

#ifdef ENABLE_SVG
struct SE_EXPORT SVGFont {
    std::string path;
    bool isLoaded = false;
    bool fromProject = false;
};
#endif

class SE_EXPORT Image {
  private:
#ifdef ENABLE_SVG
    std::unique_ptr<lunasvg::Document> svgDocument = nullptr;
    static std::unordered_map<std::string, SVGFont> loadedFonts;
#endif

    bool loadFont(const std::string &family);
    void releaseSVGDocumentIfFinal(float requestedScale, float renderedScale);
    inline nonstd::expected<std::vector<unsigned char>, std::string> readFileToBuffer(const std::string &filePath, bool fromScratchProject, bool external = false);
    inline nonstd::expected<unsigned char *, std::string> loadSVGFromMemory(const char *data, size_t size, int &width, int &height, float scale = 1, bool scratch2 = false);
    inline nonstd::expected<unsigned char *, std::string> loadRasterFromMemory(const unsigned char *data, size_t size, int &width, int &height, bool bitmapHalfQuality = false,
                                                                               const unsigned char *textData = nullptr, size_t textSize = 0);
    void setOpaque();
#ifdef ENABLE_SVG
    unsigned char *rasterizeSVG(int width, int height, ImageSubrect &crop);
#endif
    bool rgba8Torgba4();
    bool rgba8Torgba565();
    uint8_t decodeQuality();
    nonstd::expected<void, std::string> reducePixels(uint8_t quality);
    bool qualityChosen = false;

  protected:
    ImageData imgData;
    struct {
        std::string path;
        ZipArchive *zip = nullptr;
        bool useZip = false;
        bool fromProject = true;
        bool halfQuality = false;
        float scale = 1.0f;
        bool valid = false;
    } reloadInfo;
    std::vector<uint8_t> alpha8;
    std::pair<float, float> svgViewOffset = {0, 0};
    std::pair<unsigned int, unsigned int> maxTextureSize = {0, 0};
    bool colorDataUnavailable = false;
    float logicalWidth = 0.0f;
    bool logicalSizeKnown = false;
    float logicalHeight = 0.0f;
    bool isSVGImage = false;
    // This image's own Scratch::textureQuality; they only differ with the Smart setting.
    uint8_t quality = 2;

    int cropAlignment = 0;

    struct CropBounds {
        float left = 0.0f, top = 0.0f, right = 1.0f, bottom = 1.0f;
    };
    CropBounds cropBounds() const;

    void discardColorData();
    virtual nonstd::expected<void, std::string> refreshTexture() = 0;

    // cache stuff

    // set by the renderer's constructor before initCached(). if true, the renderer has a custom cache writer/reader.
    bool nativeCache = false;

    bool loadedFromCache = false;
    bool cachedNative = false;
    size_t cachePayloadBytes = 0;

    nonstd::expected<void, std::string> initCached(std::string filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale);
    nonstd::expected<void, std::string> initCached(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality, float scale);

    // stores imgData.pixels for renderers without a native cache.
    void addToCache();

    // if the cached image is invalid fsr, this function decodes the image the normal way.
    bool dropCachedTexture(bool corrupt = true);

    // re-decodes image
    bool reloadSourcePixels();

    bool willWriteCache() const { return !cacheKey.empty() && !loadedFromCache; }
    virtual std::string cacheVariant() const { return ""; }
    /** Whether an image cached at this size should load from its compact cache file, if it has one */
    virtual bool prefersCompactCache(int width, int height, size_t payloadBytes, uint8_t quality) const { return false; }
    static std::string compactCacheKey(const std::string &key) { return key + "_c"; }

    class CacheWriter {
      public:
        CacheWriter(Image &image, int textureWidth, int textureHeight, size_t payloadBytes);
        ~CacheWriter();
        CacheWriter(const CacheWriter &) = delete;
        CacheWriter &operator=(const CacheWriter &) = delete;

        bool ok() const { return file != nullptr; }
        bool write(const void *data, size_t bytes);
        bool finish();

      private:
        void abort();
        FILE *file = nullptr;
        std::string path;
        std::string tempPath;
        size_t remaining = 0;
    };

    std::string cacheKey;

  private:
    std::string makeCacheKey(const std::string &filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale) const;
    bool loadFromCache(const std::string &filePath, bool fromScratchProject, ZipArchive *zip, bool useZip, bool bitmapHalfQuality, float scale);

  public:
    static inline bool textureCacheEnabled = true;

    static std::string textureCacheKey(const std::string &filePath, bool fromScratchProject, bool bitmapHalfQuality, float scale, const std::string &variant);
    static bool hasTextureCacheFile(const std::string &key);
    static size_t textureCacheFileSize(const std::string &key); // 0 without a file
    /**
     * Set if an error occurs in the constructor.
     */
    std::optional<std::string> error;

    const unsigned int maxFreeTimer = 540;
    unsigned int freeTimer = maxFreeTimer;
    CostumeRanking::Usage usage;
    bool isOpaque = false;

    static void registerProjectFont(const std::string &family, const std::string &fileName);
    static void clearProjectFonts();
    static unsigned char *resizeRaster(const unsigned char *srcPixels, int srcW, int srcH, int &outW, int &outH, const Image *keep = nullptr);

    void freePixels() {
        if (imgData.pixels) {
            free(imgData.pixels);
            imgData.pixels = nullptr;
        }
    }
    Image() {}
    Image(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);
    Image(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);
    nonstd::expected<void, std::string> init(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);
    nonstd::expected<void, std::string> init(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);
    virtual ~Image();

    // Color sensing needs CPU pixels even when a renderer keeps only GPU data.
    virtual bool ensureColorData();
    void releaseColorData() { discardColorData(); }

    virtual ImageData getPixels(ImageSubrect rect);
    inline ImageData getPixels() {
        return getPixels({.x = 0, .y = 0, .w = imgData.width, .h = imgData.height});
    }

#ifdef __XBOX__
    std::vector<uint8_t> alphaMask;
    int alphaMaskPitch = 0;
#endif

    inline size_t cpuBytes() const {
        return (imgData.pixels ? static_cast<size_t>(imgData.pitch) * imgData.storedHeight() : 0) + alpha8.capacity()
#ifdef __XBOX__
               + alphaMask.capacity()
#endif
            ;
    }
    virtual size_t gpuBytes() const { return 0; }
    bool slowToReload() const { return cacheKey.empty(); }

    uint8_t getQuality() const { return quality; }
    /** The lowest quality that makes the current renderer store images in fewer bytes */
    static uint8_t lowestUsefulQuality();

    inline int getPixelWidth() const { return imgData.width; }
    inline int getPixelHeight() const { return imgData.height; }
    inline bool hasAlphaData() const {
        return imgData.pixels != nullptr || isOpaque || !alpha8.empty()
#ifdef __XBOX__
               || !alphaMask.empty()
#endif
            ;
    }

    uint8_t getAlphaAt(int x, int y) const;
    void getColorAt(int x, int y, uint8_t &r, uint8_t &g, uint8_t &b) const;

    int getWidth();
    int getHeight();
    float getExactWidth();
    float getExactHeight();

    inline float getScale() const { return imgData.scale; }
    inline const std::pair<float, float> &getSVGViewOffset() const { return svgViewOffset; }

    nonstd::expected<void, std::string> resizeSVG(float scale);

    bool rasterizeSVGAlpha(unsigned int step, std::vector<bool> &out, unsigned int &outWidth, unsigned int &outHeight, float &outScale);

    bool silhouetteAlpha(float scale, std::vector<bool> &out, unsigned int &outWidth, unsigned int &outHeight);

    virtual bool setSmooth(bool on) {
        (void)on;
        return false;
    }
    bool smoothScaling = false;

    virtual void *getNativeTexture() = 0;

    virtual void render(ImageRenderParams &params) = 0;
    virtual void renderNineslice(double xPos, double yPos, double width, double height, double padding, bool centered = false) = 0;
};

SE_EXPORT nonstd::expected<std::shared_ptr<Image>, std::string> createImageFromFile(std::string filePath, bool fromScratchProject = true, bool bitmapHalfQuality = false, float scale = 1);
SE_EXPORT nonstd::expected<std::shared_ptr<Image>, std::string> createImageFromZip(std::string filePath, ZipArchive *zip, bool bitmapHalfQuality = false, float scale = 1);
