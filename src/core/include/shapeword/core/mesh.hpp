#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace shapeword {

// Axis-aligned bounding box.
struct Bounds {
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
    bool empty = true;

    void expand(const glm::vec3& point);
    void expand(const Bounds& other);
    Bounds transformed(const glm::mat4& matrix) const;  // around this box's corners, moved by it
    glm::vec3 center() const { return (min + max) * 0.5f; }
    glm::vec3 size() const { return max - min; }
};

// Indexed triangle mesh stored as flat attribute arrays.
//
// Conventions: Z is up, units are meters, and triangles wind counter-clockwise
// when seen from the side their normals point to.
// Meshes are treated as immutable once shared: operations return new meshes.
struct Mesh {
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;      // one per position
    std::vector<std::uint32_t> indices;  // three per triangle
    // Optional texture coordinates, one per position, in glTF's convention (v = 0 is the image's top
    // row). Imported models carry them; operations that rebuild the surface drop them.
    std::vector<glm::vec2> uvs;
    // An optional second set, one per position or empty (glTF's TEXCOORD_1, Blender's second UV map):
    // a lightmap or occlusion layout beside the first. Kept wherever the first set is kept.
    std::vector<glm::vec2> uvs2;

    std::size_t vertex_count() const { return positions.size(); }
    std::size_t triangle_count() const { return indices.size() / 3; }

    Bounds bounds() const;

    // Returns an empty string when the mesh is well formed,
    // otherwise a description of the first problem found.
    std::string validate() const;
};

}  // namespace shapeword
