#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

/** Decides which costume images to give up first when memory runs short. */
namespace CostumeRanking {

struct Usage {
    uint32_t lastFrame = 0; // the last frame a sprite wore it
    uint32_t count = 0;     // how many times a sprite has switched to it
};

struct Candidate {
    size_t bytes = 0;
    uint32_t idleFrames = 0;
    uint32_t uses = 0;
    bool slowToReload = false; // has to be decoded again, rather than read from the image cache
    bool hidden = false;       // a hidden sprite still wears it, so it may come back or be touched any time
};

/** Higher goes first: big images that nothing has needed for a while, over ones an animation keeps coming back to */
inline uint64_t dropScore(const Candidate &c) {
    constexpr uint32_t maxUses = 64, usesHalveAfterFrames = 128, maxIdleFrames = 1 << 16;
    const uint32_t uses = std::min(c.uses, maxUses) >> std::min<uint32_t>(c.idleFrames / usesHalveAfterFrames, 31);
    const uint64_t cost = (static_cast<uint64_t>(uses) + 1) * (c.slowToReload ? 2 : 1);
    return (c.bytes / 1024 + 1) * (static_cast<uint64_t>(std::min(c.idleFrames, maxIdleFrames)) + 1) * 16 / cost;
}

inline bool dropsBefore(const Candidate &a, const Candidate &b) {
    if (a.hidden != b.hidden) return b.hidden;
    return dropScore(a) > dropScore(b);
}

} // namespace CostumeRanking
