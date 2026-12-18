#include "shapeword/core/skin.hpp"

#include <cmath>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

namespace shapeword {

std::vector<glm::mat4> skin_matrices(const Skin& skin, const glm::mat4& mesh_world, const std::vector<glm::mat4>& bone_worlds) {
    std::vector<glm::mat4> result(skin.bones.size(), glm::mat4(1.0f));
    const glm::mat4 to_mesh = glm::inverse(mesh_world);
    for (std::size_t j = 0; j < result.size() && j < bone_worlds.size() && j < skin.bind_bones.size(); ++j) {
        result[j] = to_mesh * bone_worlds[j] * glm::inverse(skin.bind_bones[j]) * skin.bind_mesh;
    }
    return result;
}

Mesh skinned(const Mesh& base, const SkinWeights& weights, const std::vector<glm::mat4>& matrices) {
    Mesh result;
    result.indices = base.indices;
    result.uvs = base.uvs;
    const std::size_t n = base.positions.size();
    result.positions.resize(n);
    result.normals.resize(base.normals.size());
    const bool normals = base.normals.size() == n;
    for (std::size_t i = 0; i < n; ++i) {
        if (i >= weights.joints.size()) {
            result.positions[i] = base.positions[i];
            if (normals) result.normals[i] = base.normals[i];
            continue;
        }
        const auto& joint = weights.joints[i];
        const glm::vec4& w = weights.weights[i];
        glm::mat4 blend(0.0f);
        for (int k = 0; k < 4; ++k) {
            if (w[k] <= 0.0f || joint[static_cast<std::size_t>(k)] >= matrices.size()) continue;
            blend += matrices[joint[static_cast<std::size_t>(k)]] * w[k];
        }
        if (blend[3][3] <= 0.0f) blend = glm::mat4(1.0f);
        result.positions[i] = glm::vec3(blend * glm::vec4(base.positions[i], 1.0f));
        if (normals) {
            // Bones are turned, not stretched, so the blended matrix itself turns normals well.
            const glm::vec3 turned = glm::mat3(blend) * base.normals[i];
            const float length = glm::length(turned);
            result.normals[i] = length > 1e-12f ? turned / length : base.normals[i];
        }
    }
    return result;
}

}  // namespace shapeword
