#pragma once

// Colors per face, for the importers of files that color vertices or faces (glTF's COLOR_0, PLY).
// Shapeword meshes have no colors of their own, so each face's color goes into a small palette
// picture laid on with texture coordinates.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::io::detail {

// Gives each triangle of `mesh` its color from `face` (linear RGB, one per triangle). A mesh with a
// picture already, or whose vertices must stay as they are (skins, shape keys), or with more than
// 16384 colors gets their average as its one color. A vertex shared by faces of different colors is
// split, one copy per color; normals go along when the mesh has them.
inline void paint_faces(Mesh& mesh, Material& material, const std::vector<glm::vec3>& face, bool fixed_vertices,
                        const std::function<void(const std::string&)>& warn) {
    const std::size_t triangles = mesh.indices.size() / 3;
    if (triangles == 0 || face.size() != triangles) return;
    glm::vec3 sum(0.0f);
    for (const glm::vec3& c : face) sum += c;
    const glm::vec3 average = sum / static_cast<float>(triangles);
    if (material.image || material.has_maps() || fixed_vertices) {
        material.base_color *= average;
        if (!material.image) warn("vertex colors of skinned or shape-keyed meshes were averaged into one color");
        return;
    }
    const auto srgb8 = [](float linear) {
        const float c = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        return static_cast<std::uint32_t>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f));
    };
    // The palette: each color a 4x4 block, read at its middle so no neighbor bleeds in.
    std::map<std::uint32_t, std::uint32_t> palette;
    std::vector<std::uint32_t> face_entry(triangles);
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::uint32_t key = srgb8(face[t].r) << 16 | srgb8(face[t].g) << 8 | srgb8(face[t].b);
        face_entry[t] = palette.emplace(key, static_cast<std::uint32_t>(palette.size())).first->second;
    }
    if (palette.size() > 16384) {
        warn("vertex colors with more than 16384 different colors were averaged into one color");
        material.base_color *= average;
        return;
    }
    const int cells = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(palette.size()))));
    auto picture = std::make_shared<Image>();
    picture->width = picture->height = cells * 4;
    picture->mime_type = "image/png";
    picture->source = "vertex colors";
    picture->rgba.assign(static_cast<std::size_t>(picture->width) * static_cast<std::size_t>(picture->height) * 4, 255);
    for (const auto& [key, entry] : palette) {
        const int cx = static_cast<int>(entry) % cells, cy = static_cast<int>(entry) / cells;
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                std::uint8_t* px = &picture->rgba[(static_cast<std::size_t>(cy * 4 + y) * static_cast<std::size_t>(picture->width) +
                                                   static_cast<std::size_t>(cx * 4 + x)) * 4];
                px[0] = static_cast<std::uint8_t>(key >> 16);
                px[1] = static_cast<std::uint8_t>(key >> 8);
                px[2] = static_cast<std::uint8_t>(key);
            }
        }
    }
    const bool normals = mesh.normals.size() == mesh.positions.size();
    Mesh out;
    std::map<std::uint64_t, std::uint32_t> copies;
    const float size = static_cast<float>(picture->width);
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::uint32_t entry = face_entry[t];
        const glm::vec2 uv((static_cast<float>(entry % static_cast<std::uint32_t>(cells)) * 4.0f + 2.0f) / size,
                           (static_cast<float>(entry / static_cast<std::uint32_t>(cells)) * 4.0f + 2.0f) / size);
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t v = mesh.indices[3 * t + static_cast<std::size_t>(k)];
            const auto [it, added] = copies.emplace(std::uint64_t{v} << 32 | entry, static_cast<std::uint32_t>(out.positions.size()));
            if (added) {
                out.positions.push_back(mesh.positions[v]);
                if (normals) out.normals.push_back(mesh.normals[v]);
                out.uvs.push_back(uv);
            }
            out.indices.push_back(it->second);
        }
    }
    mesh = std::move(out);
    material.image_tint = material.base_color;
    material.image = std::move(picture);
    material.image_mapping = ImageMapping::UV;
}

// The color of each triangle from colors at its corners (linear RGB, one per vertex): their average,
// with `blended` set when the corners of a face differ.
inline std::vector<glm::vec3> face_colors(const Mesh& mesh, const std::vector<glm::vec3>& vertex, bool& blended) {
    const std::size_t triangles = mesh.indices.size() / 3;
    std::vector<glm::vec3> face(triangles);
    blended = false;
    for (std::size_t t = 0; t < triangles; ++t) {
        const glm::vec3 a = vertex[mesh.indices[3 * t]], b = vertex[mesh.indices[3 * t + 1]], c = vertex[mesh.indices[3 * t + 2]];
        face[t] = (a + b + c) / 3.0f;
        blended = blended || glm::length(a - b) > 0.01f || glm::length(b - c) > 0.01f;
    }
    return face;
}

}  // namespace shapeword::io::detail
