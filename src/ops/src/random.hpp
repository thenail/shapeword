#pragma once

#include <cstdint>

namespace shapeword::ops {

// Small deterministic random numbers (splitmix64).
class Random {
public:
    explicit Random(std::uint64_t seed) : state_(seed * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull) {}
    float next() {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        z ^= z >> 31;
        return static_cast<float>(z >> 40) * (1.0f / 16777216.0f);
    }
    float range(float low, float high) { return low + (high - low) * next(); }

private:
    std::uint64_t state_;
};

}  // namespace shapeword::ops
