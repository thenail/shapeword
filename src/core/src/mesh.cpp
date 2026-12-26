#include "shapeword/core/mesh.hpp"

#include <cmath>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

namespace shapeword {

void Bounds::expand(const glm::vec3& point) {
    if (empty) {
        min = point;
        max = point;
        empty = false;
        return;
    }
    min = glm::min(min, point);
    max = glm::max(max, point);
}

void Bounds::expand(const Bounds& other) {
    if (other.empty) {
        return;
    }
    expand(other.min);
    expand(other.max);
}

Bounds Bounds::transformed(const glm::mat4& matrix) const {
    Bounds result;
    if (empty) return result;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 p((corner & 1) ? max.x : min.x, (corner & 2) ? max.y : min.y, (corner & 4) ? max.z : min.z);
        result.expand(glm::vec3(matrix * glm::vec4(p, 1.0f)));
    }
    return result;
}

Bounds Mesh::bounds() const {
    Bounds result;
    for (const glm::vec3& p : positions) {
        result.expand(p);
    }
    return result;
}

namespace {

bool is_finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

}  // namespace

std::string Mesh::validate() const {
    if (normals.size() != positions.size()) {
        return "normal count (" + std::to_string(normals.size()) + ") does not match position count (" +
               std::to_string(positions.size()) + ")";
    }
    if (!uvs.empty() && uvs.size() != positions.size()) {
        return "uv count (" + std::to_string(uvs.size()) + ") does not match position count (" +
               std::to_string(positions.size()) + ")";
    }
    if (!uvs2.empty() && uvs2.size() != positions.size()) {
        return "second uv count (" + std::to_string(uvs2.size()) + ") does not match position count (" +
               std::to_string(positions.size()) + ")";
    }
    if (indices.size() % 3 != 0) {
        return "index count (" + std::to_string(indices.size()) + ") is not a multiple of 3";
    }
    for (std::size_t i = 0; i < indices.size(); ++i) {
        if (indices[i] >= positions.size()) {
            return "index " + std::to_string(i) + " refers to vertex " + std::to_string(indices[i]) +
                   ", but there are only " + std::to_string(positions.size());
        }
    }
    for (std::size_t i = 0; i < positions.size(); ++i) {
        if (!is_finite(positions[i])) {
            return "position " + std::to_string(i) + " is not finite";
        }
        if (!is_finite(normals[i]) || std::abs(glm::length(normals[i]) - 1.0f) > 1e-3f) {
            return "normal " + std::to_string(i) + " is not unit length";
        }
    }
    return {};
}

}  // namespace shapeword
