#include "shapeword/core/shape_keys.hpp"

#include <glm/geometric.hpp>

namespace shapeword {

std::size_t ShapeKeys::index_of(std::string_view name) const {
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].name == name) return i;
    }
    return keys.size();
}

bool shapes_move(const ShapeKeys& keys, const std::vector<float>& values) {
    for (std::size_t i = 0; i < keys.keys.size() && i < values.size(); ++i) {
        if (values[i] != 0.0f && !keys.keys[i].offsets.empty()) return true;
    }
    return false;
}

Mesh shaped(const Mesh& base, const ShapeKeys& keys, const std::vector<float>& values) {
    Mesh out = base;
    if (!keys.fits(base)) return out;
    bool normals = false;
    for (std::size_t k = 0; k < keys.keys.size() && k < values.size(); ++k) {
        const float w = values[k];
        const ShapeKey& key = keys.keys[k];
        if (w == 0.0f) continue;
        if (key.offsets.size() == out.positions.size()) {
            for (std::size_t v = 0; v < out.positions.size(); ++v) out.positions[v] += w * key.offsets[v];
        }
        if (key.normal_offsets.size() == out.normals.size() && !out.normals.empty()) {
            for (std::size_t v = 0; v < out.normals.size(); ++v) out.normals[v] += w * key.normal_offsets[v];
            normals = true;
        }
    }
    if (normals) {
        for (glm::vec3& n : out.normals) {
            const float length = glm::length(n);
            n = length > 1e-12f ? n / length : glm::vec3(0, 0, 1);
        }
    }
    return out;
}

}  // namespace shapeword
