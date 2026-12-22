#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {

// Sculpting described in words rather than by a brush under a mouse: each stroke says what to do
// (raise, carve, ...), where (around a point, along a path, over some vertices, or everywhere), how
// far it reaches and how strongly. The surface gains triangles where a stroke needs them (edges
// longer than `detail` inside its reach are halved, curving with the surface), so a primitive can
// grow horns, folds and wrinkles without being remeshed first.

enum class SculptTool {
    Raise,     // push the surface out along its average normal there (draw); `strength` meters
    Carve,     // push it in
    Inflate,   // push each point out along its own normal: swells, rounds out
    Smooth,    // relax toward the neighbours' average; `strength` 0..1 per pass, `passes` times
    Flatten,   // pull toward the average plane of the reach; `strength` 0..1
    Pinch,     // pull toward the stroke's center or line, tightening a crease or a ridge; 0..1
    Crease,    // a sharp groove along the path (or a dimple at the point); `strength` meters deep
    Fold,      // a soft raised ridge with a dip on each side, as cloth folds; `strength` meters high
    Wrinkles,  // fine grooves along the path, one every `spacing` meters across it; `strength` meters
    Roughen,   // bumps from fractal noise `spacing` meters across: stone, bark, worn clay; `strength` meters
};

enum class SculptFalloff { Smooth, Linear, Sharp, Sphere, Constant };

struct SculptStroke {
    SculptTool tool = SculptTool::Raise;
    // Where: a point, a path (two or more points), the vertices flagged in `region` (with the reach
    // fading over `radius` outside them), or everywhere when none is given. World coordinates.
    std::optional<glm::vec3> at;
    std::vector<glm::vec3> path;
    std::vector<bool> region;  // per vertex of the mesh as it was given to sculpt()
    float radius = 0.2f;       // meters the stroke reaches from its point, path or region
    float strength = 0.02f;    // see SculptTool
    SculptFalloff falloff = SculptFalloff::Smooth;
    std::optional<glm::vec3> direction;  // raise / carve / crease / fold / wrinkles: this way instead of the surface's normal
    float spacing = 0.0f;  // wrinkles and roughen: meters between grooves or across bumps (0: radius / 3)
    int passes = 1;        // smooth: how many times
    std::uint32_t seed = 0;  // roughen
};

struct SculptOptions {
    float detail = 0.0f;  // longest edge in meters where strokes reach (0: each stroke's radius / 6)
    std::size_t max_triangles = 2'000'000;
};

struct SculptStrokeReport {
    std::size_t vertices = 0;  // vertices it moved
    float moved = 0.0f;        // the farthest one moved, meters
};

struct SculptResult {
    SharedVertexMesh geometry;
    std::vector<SculptStrokeReport> strokes;
    std::size_t added_triangles = 0;
    std::vector<std::string> warnings;
};

// Sculpts a welded surface (shared vertices, world coordinates). Strokes run in order, each on the
// surface the last one left. Throws std::invalid_argument when a stroke cannot run (a path of one
// point, a radius of 0) or the surface would grow past max_triangles.
SculptResult sculpt(SharedVertexMesh geometry, const std::vector<SculptStroke>& strokes, const SculptOptions& options);

}  // namespace shapeword::ops
