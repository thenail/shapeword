#include "shapeword/ops/primitives.hpp"

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <glm/geometric.hpp>

namespace shapeword::ops {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

void require_positive(float value, const char* what) {
    if (!(value > 0.0f) || !std::isfinite(value)) {
        throw std::invalid_argument(std::string(what) + " must be a positive number");
    }
}

void require_at_least(int value, int minimum, const char* what) {
    if (value < minimum) {
        throw std::invalid_argument(std::string(what) + " must be at least " + std::to_string(minimum));
    }
}

std::uint32_t add_vertex(Mesh& mesh, const glm::vec3& position, const glm::vec3& normal) {
    mesh.positions.push_back(position);
    mesh.normals.push_back(normal);
    return static_cast<std::uint32_t>(mesh.positions.size() - 1);
}

void add_triangle(Mesh& mesh, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    mesh.indices.push_back(a);
    mesh.indices.push_back(b);
    mesh.indices.push_back(c);
}

// Direction in the XY plane for step `step` of `steps` around a full circle.
glm::vec3 ring_direction(int step, int steps) {
    const float angle = kTwoPi * static_cast<float>(step) / static_cast<float>(steps);
    return {std::cos(angle), std::sin(angle), 0.0f};
}

// Square face with side 2 * half, centred on `center`, facing `normal`.
// `right` must be perpendicular to `normal`; up = normal x right keeps the winding counter-clockwise.
void add_square_face(Mesh& mesh, const glm::vec3& center, const glm::vec3& normal, const glm::vec3& right, float half) {
    const glm::vec3 up = glm::cross(normal, right);
    const std::uint32_t a = add_vertex(mesh, center + (-right - up) * half, normal);
    const std::uint32_t b = add_vertex(mesh, center + (right - up) * half, normal);
    const std::uint32_t c = add_vertex(mesh, center + (right + up) * half, normal);
    const std::uint32_t d = add_vertex(mesh, center + (-right + up) * half, normal);
    add_triangle(mesh, a, b, c);
    add_triangle(mesh, a, c, d);
}

// Flat disk at height z, facing +Z or -Z.
void add_disk(Mesh& mesh, float z, float radius, int segments, bool facing_up) {
    const glm::vec3 normal(0.0f, 0.0f, facing_up ? 1.0f : -1.0f);
    const std::uint32_t center = add_vertex(mesh, {0.0f, 0.0f, z}, normal);
    const auto first = static_cast<std::uint32_t>(mesh.positions.size());
    for (int s = 0; s < segments; ++s) {
        const glm::vec3 dir = ring_direction(s, segments);
        add_vertex(mesh, {dir.x * radius, dir.y * radius, z}, normal);
    }
    for (int s = 0; s < segments; ++s) {
        const std::uint32_t current = first + static_cast<std::uint32_t>(s);
        const std::uint32_t next = first + static_cast<std::uint32_t>((s + 1) % segments);
        if (facing_up) {
            add_triangle(mesh, center, current, next);
        } else {
            add_triangle(mesh, center, next, current);
        }
    }
}

}  // namespace

Mesh make_cube(float size) {
    require_positive(size, "cube size");
    const float h = size * 0.5f;
    Mesh mesh;
    mesh.positions.reserve(24);
    mesh.normals.reserve(24);
    mesh.indices.reserve(36);
    add_square_face(mesh, {h, 0, 0}, {1, 0, 0}, {0, 1, 0}, h);
    add_square_face(mesh, {-h, 0, 0}, {-1, 0, 0}, {0, -1, 0}, h);
    add_square_face(mesh, {0, h, 0}, {0, 1, 0}, {-1, 0, 0}, h);
    add_square_face(mesh, {0, -h, 0}, {0, -1, 0}, {1, 0, 0}, h);
    add_square_face(mesh, {0, 0, h}, {0, 0, 1}, {1, 0, 0}, h);
    add_square_face(mesh, {0, 0, -h}, {0, 0, -1}, {1, 0, 0}, h);
    return mesh;
}

Mesh make_plane(float size) {
    require_positive(size, "plane size");
    Mesh mesh;
    add_square_face(mesh, {0, 0, 0}, {0, 0, 1}, {1, 0, 0}, size * 0.5f);
    return mesh;
}

Mesh make_uv_sphere(float radius, int segments, int rings) {
    require_positive(radius, "sphere radius");
    require_at_least(segments, 3, "sphere segments");
    require_at_least(rings, 3, "sphere rings");

    Mesh mesh;
    const int columns = segments + 1;  // the seam column is duplicated
    for (int r = 0; r <= rings; ++r) {
        const float theta = kPi * static_cast<float>(r) / static_cast<float>(rings);  // 0 at the top pole
        for (int s = 0; s <= segments; ++s) {
            const glm::vec3 dir = ring_direction(s, segments);
            const glm::vec3 normal(std::sin(theta) * dir.x, std::sin(theta) * dir.y, std::cos(theta));
            add_vertex(mesh, normal * radius, normal);
        }
    }
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto a = static_cast<std::uint32_t>(r * columns + s);  // this ring
            const auto b = a + static_cast<std::uint32_t>(columns);      // ring below
            const std::uint32_t c = b + 1;
            const std::uint32_t d = a + 1;
            if (r != rings - 1) {
                add_triangle(mesh, a, b, c);  // skipped at the bottom pole, where it collapses
            }
            if (r != 0) {
                add_triangle(mesh, a, c, d);  // skipped at the top pole, where it collapses
            }
        }
    }
    return mesh;
}

Mesh make_cylinder(float radius, float depth, int segments) {
    require_positive(radius, "cylinder radius");
    require_positive(depth, "cylinder depth");
    require_at_least(segments, 3, "cylinder segments");

    Mesh mesh;
    const float h = depth * 0.5f;
    const auto side_start = static_cast<std::uint32_t>(mesh.positions.size());
    for (int s = 0; s <= segments; ++s) {
        const glm::vec3 dir = ring_direction(s, segments);
        add_vertex(mesh, {dir.x * radius, dir.y * radius, -h}, dir);
        add_vertex(mesh, {dir.x * radius, dir.y * radius, h}, dir);
    }
    for (int s = 0; s < segments; ++s) {
        const std::uint32_t bottom = side_start + static_cast<std::uint32_t>(2 * s);
        const std::uint32_t top = bottom + 1;
        const std::uint32_t next_bottom = bottom + 2;
        const std::uint32_t next_top = bottom + 3;
        add_triangle(mesh, bottom, next_bottom, next_top);
        add_triangle(mesh, bottom, next_top, top);
    }
    add_disk(mesh, h, radius, segments, true);
    add_disk(mesh, -h, radius, segments, false);
    return mesh;
}

Mesh make_cone(float radius, float depth, int segments) {
    require_positive(radius, "cone radius");
    require_positive(depth, "cone depth");
    require_at_least(segments, 3, "cone segments");

    Mesh mesh;
    const float h = depth * 0.5f;
    const auto slope_normal = [&](const glm::vec3& dir) {
        return glm::normalize(glm::vec3(dir.x * depth, dir.y * depth, radius));
    };
    // Each side triangle gets its own apex vertex so the shading stays smooth around the cone.
    for (int s = 0; s < segments; ++s) {
        const glm::vec3 dir0 = ring_direction(s, segments);
        const glm::vec3 dir1 = ring_direction(s + 1, segments);
        const glm::vec3 mid = glm::normalize(dir0 + dir1);
        const std::uint32_t a = add_vertex(mesh, {dir0.x * radius, dir0.y * radius, -h}, slope_normal(dir0));
        const std::uint32_t b = add_vertex(mesh, {dir1.x * radius, dir1.y * radius, -h}, slope_normal(dir1));
        const std::uint32_t apex = add_vertex(mesh, {0.0f, 0.0f, h}, slope_normal(mid));
        add_triangle(mesh, a, b, apex);
    }
    add_disk(mesh, -h, radius, segments, false);
    return mesh;
}

Mesh make_torus(float major_radius, float minor_radius, int major_segments, int minor_segments) {
    require_positive(major_radius, "torus major radius");
    require_positive(minor_radius, "torus minor radius");
    require_at_least(major_segments, 3, "torus major segments");
    require_at_least(minor_segments, 3, "torus minor segments");

    Mesh mesh;
    const glm::vec3 up(0.0f, 0.0f, 1.0f);
    const int columns = minor_segments + 1;
    for (int i = 0; i <= major_segments; ++i) {
        const glm::vec3 dir = ring_direction(i, major_segments);
        const glm::vec3 center = dir * major_radius;
        for (int j = 0; j <= minor_segments; ++j) {
            const float v = kTwoPi * static_cast<float>(j) / static_cast<float>(minor_segments);
            const glm::vec3 normal = std::cos(v) * dir + std::sin(v) * up;
            add_vertex(mesh, center + normal * minor_radius, normal);
        }
    }
    for (int i = 0; i < major_segments; ++i) {
        for (int j = 0; j < minor_segments; ++j) {
            const auto a = static_cast<std::uint32_t>(i * columns + j);
            const auto b = a + static_cast<std::uint32_t>(columns);  // next step around the major ring
            const std::uint32_t c = b + 1;
            const std::uint32_t d = a + 1;
            add_triangle(mesh, a, b, c);
            add_triangle(mesh, a, c, d);
        }
    }
    return mesh;
}

}  // namespace shapeword::ops
