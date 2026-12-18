#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword {

// Another shape for a mesh (a smile, a blink, a bulge): how far each vertex moves to get there.
// Blender calls these shape keys, glTF morph targets. A weight of 1 gives the whole shape, 0.5
// half of it, and several keys add up.
struct ShapeKey {
    std::string name;
    std::vector<glm::vec3> offsets;         // one per vertex
    std::vector<glm::vec3> normal_offsets;  // one per vertex, or none (the normals stay as they are)
};

// The shape keys of an object, made for its shape after its modifiers (and before its bones bend
// it): they fit while that shape has the same number of vertices.
struct ShapeKeys {
    std::vector<ShapeKey> keys;
    std::size_t vertices = 0;

    bool fits(const Mesh& mesh) const { return mesh.positions.size() == vertices; }
    // The key's index, or keys.size() if there is none by that name.
    std::size_t index_of(std::string_view name) const;
};

// `base` with every key moved in by its weight in `values` (one per key; missing ones count as 0).
Mesh shaped(const Mesh& base, const ShapeKeys& keys, const std::vector<float>& values);

// Whether any weight in `values` moves the shape.
bool shapes_move(const ShapeKeys& keys, const std::vector<float>& values);

}  // namespace shapeword
