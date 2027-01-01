#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace PlaydateGfx {

enum class DitherMode : uint8_t {
    Bayer8,
    Bayer4,
    Diffusion,
    Threshold,
};

struct DitherSettings {
    DitherMode mode = DitherMode::Bayer8;
    int bias = 0;
    bool operator==(const DitherSettings &o) const { return mode == o.mode && bias == o.bias; }
    bool operator!=(const DitherSettings &o) const { return !(*this == o); }
};

// "ditherMode" is bayer|bayer4|diffusion|threshold, "ditherLevel" is darkest|darker|normal|lighter|lightest.
DitherSettings parseDither(const std::string &mode, const std::string &level);

void setProjectDither(const DitherSettings &settings);
const DitherSettings &projectDither();

const DitherSettings &activeDither();

std::string ditherCacheSuffix(const DitherSettings &settings);

class Ditherer {
  public:
    Ditherer(const DitherSettings &settings, int width);

    void startRow(int y);
    bool decide(int x, int value);
    void skip(int) {}

  private:
    DitherSettings settings_;
    int width_;
    int y_ = 0;
    const uint8_t *table_ = nullptr;
    std::vector<int> current_, next_;
};

const uint8_t *ditherTable(DitherMode mode);

} // namespace PlaydateGfx
