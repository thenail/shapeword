#pragma once

#include <cstdint>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

// One seamlessly tiling repeat of a material's pattern, as sRGB 8-bit RGBA rows (row 0 is v = 0).
// The viewer samples it with GL_REPEAT and glTF export embeds it as the base color texture, so
// both show the same thing. The tile covers `material.pattern_scale` meters in each direction.
struct PatternImage {
    int size = 0;
    std::vector<std::uint8_t> rgba;
};

// With `height_in_alpha` the alpha channel holds pattern_height (0..255) instead of 255.
PatternImage bake_pattern(const Material& material, int size = 512, bool height_in_alpha = false);

// The pattern's linear color at tile coordinates (u, v); one repeat spans [0, 1) and it is
// periodic in both, so pattern_color(m, u + 1, v) == pattern_color(m, u, v).
glm::vec3 pattern_color(const Material& material, float u, float v);
// The same for a pattern of two given colors (a node material's pattern node).
glm::vec3 pattern_color(Pattern pattern, const glm::vec3& base, const glm::vec3& other, float u, float v);
// The pattern as shares of the two colors: color = clamp(x * base + y * other, 0, 1). The viewer
// keeps these in a texture so a node material can mix any two colors with it.
glm::vec2 pattern_weights(Pattern pattern, float u, float v);

// Height of the pattern's relief at tile coordinates (u, v), periodic like pattern_color: 1 where
// the base color is (the top), 0 in the pattern color's grooves (mortar, joints, veins), with
// rounded edges in between. Material::bump says how deep 0 lies, in meters.
float pattern_height(const Material& material, float u, float v);
float pattern_height(Pattern pattern, float u, float v);

// The directions (in the object's sized frame, unit length) in which pattern_uv's u and v grow on a
// face pointing along `face_normal`.
void pattern_axes(const glm::vec3& face_normal, int turn, glm::vec3& along_u, glm::vec3& along_v);

// Box projection used for patterns: drop the axis the face points along most, and measure the
// other two in pattern repeats. `position` is in the object's sized frame (local times scale).
// v follows local Y wherever the face contains it, or another axis by `turn`: 1 local X, 2 local Z.
glm::vec2 pattern_uv(const glm::vec3& position, const glm::vec3& face_normal, float pattern_scale, int turn = 0);

// One of the box projection's three sides: where it puts the point, how much of the color it gives,
// and the directions its u and v grow in (sized frame, unit length).
struct PatternProjection {
    glm::vec2 uv{0.0f};
    float weight = 0.0f;
    glm::vec3 along_u{0.0f}, along_v{0.0f};
};

// The box projection blended where the surface turns from one side to the next, like Blender's box
// mapping with a blend: by the smooth `normal` (sized frame), a face that points along an axis takes
// that side alone, and a curve (a ball, a cylinder, a rounded edge) fades from one to the next
// instead of showing a seam. Fills `out` with the sides that count (weights summing to 1) and returns
// how many.
int pattern_projections(const glm::vec3& position, const glm::vec3& normal, float pattern_scale, int turn, PatternProjection out[3]);

// Wood grain runs along the object's longer horizontal side: true when that is X.
// `sized_extent` is the object's size in meters along its own axes.
bool grain_along_x(const Material& material, const glm::vec3& sized_extent);

// The separate pieces a mesh is made of (a chair's legs, seat and rails), by their size along the
// object's own axes. `of_vertex` has the size of each vertex's piece, and is empty for a single piece.
struct MeshParts {
    std::vector<glm::vec3> sizes;
    std::vector<glm::vec3> of_vertex;
};
MeshParts mesh_parts(const Mesh& mesh);

// Timber: the `turn` that lays the grain along a piece's longest side.
int timber_turn(const glm::vec3& sized_extent);
// What a pattern shows on these pieces at this scale: Timber becomes Wood (floorboards) on anything
// broader than a plank or a table top could be, a floor or a wall; every other pattern is itself.
Pattern shown_pattern(Pattern pattern, const MeshParts& parts, const glm::vec3& scale);

// Texture coordinates for a picture laid on with the Tile or Fit mapping, in glTF's convention
// (v = 0 is the image's top row). The picture is projected along the object's own axis the face
// points along most, upright (+Z up on the sides, +Y up on top) and readable from outside the face.
// `position`, `normal` and `bounds` are in the object's sized frame; `aspect` is the image's
// height / width, which Tile keeps while Fit stretches the image over each side of `bounds`.
glm::vec2 image_uv(const glm::vec3& position, const glm::vec3& normal, ImageMapping mapping, float image_scale,
                   float aspect, const Bounds& bounds);

}  // namespace shapeword::ops
