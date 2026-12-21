#pragma once

// Cloth: a sheet that falls, drapes and folds over what is below it (a tablecloth over a table, a
// blanket on a bed, a curtain hanging from its rail, a flag in the wind). It is simulated as
// particles at the mesh's vertices held together by its edges (stretch) and by the edges across
// each pair of neighboring triangles (bending), solved by extended position based dynamics in many
// small steps, which keeps the fabric from stretching however long it hangs.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>
#include <glm/mat3x3.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/ops/bvh.hpp"

namespace shapeword::ops {

// What a fabric is like: how heavy, how it bends, how much air slows it.
struct Fabric {
    float mass = 0.15f;         // kg per square meter
    float bending = 1.0f;       // stiffness against bending (relative: silk 0.05, leather 150)
    float stretch = 1.0f;       // stiffness against stretching (relative: rubber gives)
    float air = 1.0f;           // air damping per second
};

// Blender's cloth presets: cotton, silk, denim, leather, rubber. False for any other name.
bool fabric_preset(const std::string& name, Fabric& fabric);

struct ClothSettings {
    Fabric fabric;
    float friction = 0.5f;            // how much it grips what it touches (0 ice, 1 rubber)
    float thickness = 0.008f;         // how far it stays from what it lies on, in meters
    glm::vec3 wind{0.0f};             // meters per second, with gusts
    float max_time = 8.0f;            // seconds simulated at most
    bool ground = true;               // the plane z = 0 holds it up
    bool self_collision = true;       // folds do not pass through each other
    float record_rate = 0.0f;         // frames per second to record (0: none)
};

struct ClothResult {
    std::vector<glm::vec3> positions;  // where each particle ended
    bool settled = false;              // came to rest before the time ran out
    float time = 0.0f;                 // seconds simulated
    float stretch = 0.0f;              // how stretched its edges ended, all but the most stretched hundredth (0.01: 1 %)
    std::vector<float> frame_times;    // recorded moments
    std::vector<std::vector<glm::vec3>> frames;  // particle positions at each of them
};


// A particle carried by a moving triangle (a cape's collar on the shoulders): at the point with
// weights (1 - u - v, u, v) on its corners, plus `offset` in the triangle's own frame
// (anchor_frame), so it keeps where it was beside the triangle as that moves and turns. It is
// held, as if pinned.
struct ClothAnchor {
    std::uint32_t particle = 0;
    std::uint32_t triangle = 0;
    float u = 0.0f, v = 0.0f;
    glm::vec3 offset{0.0f};
};

// A triangle's own frame: columns along its first edge, across it in its plane, and its normal
// (identity for a triangle with no area).
glm::mat3 anchor_frame(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c);

// Simulates the sheet: world `positions` of its particles, `triangles` three indices each, and
// which particles are pinned (held where they are; empty: none). `statics` are the world triangles
// it collides with (may be null); `moving` (may be null) collides too, and carries what it touches
// along by friction; `anchors` ride on it. Throws std::invalid_argument when there is nothing to
// simulate, or when `moving` gives the wrong number of corners.
ClothResult simulate_cloth(const std::vector<glm::vec3>& positions, const std::vector<std::uint32_t>& triangles,
                           const std::vector<bool>& pinned, const Bvh* statics, const ClothSettings& settings,
                           const MovingSurface* moving = nullptr, const std::vector<ClothAnchor>& anchors = {});

// Splits every triangle into four (at its edge midpoints) until no edge is longer than `max_edge`,
// or until one more round would give more than `max_vertices`. Texture coordinates and normals are
// carried along; the surface keeps its shape (flat stays flat).
Mesh refine(const Mesh& mesh, float max_edge, std::size_t max_vertices);

// Vertices at the same place (split for sharp edges or texture seams) joined into one particle:
// `particle[v]` for each vertex, and `count` particles.
struct Welded {
    std::vector<std::uint32_t> particle;
    std::uint32_t count = 0;
};
Welded weld(const std::vector<glm::vec3>& positions, float tolerance);

}  // namespace shapeword::ops
