#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec2.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

enum class TerrainStyle { Hills, Mountains, Dunes, Canyon, Island };

struct TerrainSettings {
    glm::vec2 size{100.0f};    // meters, around the origin
    float height = 20.0f;      // from the lowest place to the highest, about
    TerrainStyle style = TerrainStyle::Hills;
    std::uint32_t seed = 1;
    float feature = 0.0f;      // how far apart hills or ridges are, in meters; 0: a third of the size
    float erosion = 0.5f;      // 0 to 1: how much water has run over it
    int detail = 200;          // cells along the longer side
    struct Place {
        glm::vec2 at{0.0f};
        float radius = 10.0f;
        float height = 0.0f;   // peaks: added there; flats: the level, if `level`
        bool level = false;
    };
    std::vector<Place> peaks;  // hills put where they are wanted (or hollows: a negative height)
    std::vector<Place> flats;  // level ground: building plots, clearings, lakes
    float base = 0.0f;         // a closed block this thick below the lowest place, for printing; 0: a surface
};

// Ground as nature makes it: noise shaped by the style, then worn by drops of water that run downhill,
// take ground along where they are fast and leave it where they slow down. The same settings give the same
// ground. Its lowest place is at z = 0. Throws std::invalid_argument for bad input.
Mesh make_terrain(const TerrainSettings& settings);

}  // namespace shapeword::ops
