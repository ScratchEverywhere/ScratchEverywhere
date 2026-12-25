#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <renderer.hpp>
#include <vector>

class PenColorTiles {
  public:
    static constexpr int shift = 5;
    static constexpr int size = 1 << shift;

    struct Rect {
        int x = 0, y = 0, w = 0, h = 0;
    };

    bool resize(int width, int height) {
        if (width == width_ && height == height_) return false;
        width_ = width;
        height_ = height;
        across_ = (width + size - 1) >> shift;
        down_ = (height + size - 1) >> shift;
        stale_.assign(static_cast<size_t>(across_) * down_, 1);
        return true;
    }

    void invalidate() { std::fill(stale_.begin(), stale_.end(), uint8_t{1}); }
    void allRead() { std::fill(stale_.begin(), stale_.end(), uint8_t{0}); }

    void drew(double left, double top, double right, double bottom) {
        if (stale_.empty()) return;
        if (!(left > -1e6 && top > -1e6 && right < 1e6 && bottom < 1e6)) {
            invalidate();
            return;
        }
        const int x0 = std::max(0, static_cast<int>(std::floor(left)) - 2) >> shift;
        const int y0 = std::max(0, static_cast<int>(std::floor(top)) - 2) >> shift;
        const int x1 = std::min(across_ - 1, (static_cast<int>(std::ceil(right)) + 2) >> shift);
        const int y1 = std::min(down_ - 1, (static_cast<int>(std::ceil(bottom)) + 2) >> shift);
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++)
                stale_[index(x, y)] = 1;
    }

    bool staleTiles(int x0, int y0, int x1, int y1, Rect &out) const {
        int left = across_, top = down_, right = -1, bottom = -1;
        for (int y = y0 >> shift; y <= (y1 - 1) >> shift; y++) {
            for (int x = x0 >> shift; x <= (x1 - 1) >> shift; x++) {
                if (!stale_[index(x, y)]) continue;
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
        if (right < 0) return false;
        out = {left, top, right - left + 1, bottom - top + 1};
        return true;
    }

    size_t index(int tileX, int tileY) const { return static_cast<size_t>(tileY) * across_ + tileX; }
    size_t count() const { return stale_.size(); }
    bool isStale(size_t tile) const { return stale_[tile] != 0; }
    void setStale(size_t tile, bool stale) { stale_[tile] = stale; }
    int width() const { return width_; }
    int height() const { return height_; }

  private:
    int width_ = 0, height_ = 0, across_ = 0, down_ = 0;
    std::vector<uint8_t> stale_;
};

class PenColorCache {
  public:
    using Rect = PenColorTiles::Rect;

    void invalidate() {
        tiles_.invalidate();
        drawn_ = true;
    }

    void drew(double left, double top, double right, double bottom) {
        tiles_.drew(left, top, right, bottom);
        drawn_ = true;
    }

    void release() {
        tiles_ = {};
        std::vector<std::unique_ptr<uint8_t[]>>().swap(pixels_); // assigning {} would keep the memory
        held_ = 0;
        drawn_ = true;
    }

    size_t bytes() const { return held_ * tileBytes + pixels_.capacity() * sizeof(pixels_[0]) + tiles_.count(); }

    template <typename Read>
    bool require(int width, int height, int x0, int y0, int x1, int y1, Read &&read) {
        if (width <= 0 || height <= 0 || x1 <= x0 || y1 <= y0) return false;
        if (tiles_.resize(width, height)) {
            pixels_.clear();
            pixels_.resize(tiles_.count());
            held_ = 0;
            drawn_ = true;
        }
        Rect area;
        if (!tiles_.staleTiles(x0, y0, x1, y1, area)) return true;

        const size_t budget = Render::penColorBudget() / tileBytes;
        if (!drawn_ && tiles_.count() <= budget) tiles_.staleTiles(0, 0, width, height, area);
        if (held_ + missing(area) > budget) dropOutside(x0 >> shift, y0 >> shift, (x1 - 1) >> shift, (y1 - 1) >> shift);

        const int bandTiles = std::max(1, bandBytes / (area.w * static_cast<int>(tileBytes)));
        const int pixelsAcross = std::min(width, (area.x + area.w) << shift) - (area.x << shift);
        std::unique_ptr<uint8_t[]> band(new (std::nothrow) uint8_t[static_cast<size_t>(pixelsAcross) * (std::min(bandTiles, area.h) << shift) * 4]);
        if (!band) return false;
        for (int top = area.y; top < area.y + area.h; top += bandTiles) {
            const int bottom = std::min(area.y + area.h, top + bandTiles);
            const Rect rect = {area.x << shift, top << shift, pixelsAcross, std::min(height, bottom << shift) - (top << shift)};
            if (!read(rect, band.get())) return false;
            for (int y = top; y < bottom; y++)
                for (int x = area.x; x < area.x + area.w; x++)
                    if (!store(x, y, rect, band.get())) return false;
        }
        drawn_ = false;
        return true;
    }

    const uint8_t *pixel(int x, int y) const {
        if (x < 0 || y < 0 || x >= tiles_.width() || y >= tiles_.height()) return nullptr;
        const size_t tile = tiles_.index(x >> shift, y >> shift);
        if (tiles_.isStale(tile)) return nullptr;
        return &pixels_[tile][((y & (PenColorTiles::size - 1)) * PenColorTiles::size + (x & (PenColorTiles::size - 1))) * 4];
    }

  private:
    static constexpr int shift = PenColorTiles::shift;
    static constexpr size_t tileBytes = static_cast<size_t>(PenColorTiles::size) * PenColorTiles::size * 4;
    static constexpr int bandBytes = 256 * 1024;

    PenColorTiles tiles_;
    std::vector<std::unique_ptr<uint8_t[]>> pixels_;
    size_t held_ = 0;
    bool drawn_ = true;

    size_t missing(const Rect &area) const {
        size_t count = 0;
        for (int y = area.y; y < area.y + area.h; y++)
            for (int x = area.x; x < area.x + area.w; x++)
                count += !pixels_[tiles_.index(x, y)];
        return count;
    }

    void dropOutside(int x0, int y0, int x1, int y1) {
        for (int y = 0; y << shift < tiles_.height(); y++) {
            for (int x = 0; x << shift < tiles_.width(); x++) {
                const size_t tile = tiles_.index(x, y);
                if (!pixels_[tile] || (x >= x0 && x <= x1 && y >= y0 && y <= y1)) continue;
                pixels_[tile].reset();
                tiles_.setStale(tile, true);
                held_--;
            }
        }
    }

    bool store(int tileX, int tileY, const Rect &rect, const uint8_t *band) {
        const size_t tile = tiles_.index(tileX, tileY);
        if (!pixels_[tile]) {
            pixels_[tile].reset(new (std::nothrow) uint8_t[tileBytes]);
            if (!pixels_[tile]) return false;
            held_++;
        }
        const int left = (tileX << shift) - rect.x, top = (tileY << shift) - rect.y;
        const size_t across = static_cast<size_t>(std::min(PenColorTiles::size, rect.w - left)) * 4;
        const int down = std::min(PenColorTiles::size, rect.h - top);
        for (int row = 0; row < down; row++) {
            const uint8_t *from = band + (static_cast<size_t>(top + row) * rect.w + left) * 4;
            std::copy(from, from + across, pixels_[tile].get() + static_cast<size_t>(row) * PenColorTiles::size * 4);
        }
        tiles_.setStale(tile, false);
        return true;
    }
};
