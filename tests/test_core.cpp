// Mesh, primitives, transforms and scene.

#include <cmath>
#include <memory>
#include <string>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include "check.hpp"
#include "shapeword/core/scene.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;
using test::approx;

namespace {

struct TriangleStats {
    int degenerate = 0;
    int inverted = 0;  // winding disagrees with the vertex normals
};

TriangleStats triangle_stats(const Mesh& mesh) {
    TriangleStats stats;
    for (std::size_t t = 0; t < mesh.triangle_count(); ++t) {
        const auto i0 = mesh.indices[3 * t];
        const auto i1 = mesh.indices[3 * t + 1];
        const auto i2 = mesh.indices[3 * t + 2];
        const glm::vec3 face =
            glm::cross(mesh.positions[i1] - mesh.positions[i0], mesh.positions[i2] - mesh.positions[i0]);
        if (glm::length(face) < 1e-9f) {
            ++stats.degenerate;
            continue;
        }
        const glm::vec3 vertex_normals = mesh.normals[i0] + mesh.normals[i1] + mesh.normals[i2];
        if (glm::dot(face, vertex_normals) <= 0.0f) {
            ++stats.inverted;
        }
    }
    return stats;
}

void check_primitive(const char* name, const Mesh& mesh, std::size_t vertices, std::size_t triangles) {
    test::context = name;
    const std::string problem = mesh.validate();
    if (!problem.empty()) {
        std::fprintf(stderr, "[%s] %s\n", name, problem.c_str());
    }
    CHECK(problem.empty());
    CHECK(mesh.vertex_count() == vertices);
    CHECK(mesh.triangle_count() == triangles);
    const TriangleStats stats = triangle_stats(mesh);
    CHECK(stats.degenerate == 0);
    CHECK(stats.inverted == 0);
}

void test_primitives() {
    check_primitive("cube", ops::make_cube(), 24, 12);
    check_primitive("plane", ops::make_plane(), 4, 2);
    check_primitive("uv_sphere", ops::make_uv_sphere(), 33 * 17, 2 * 32 * 15);
    check_primitive("cylinder", ops::make_cylinder(), 2 * 33 + 2 * 33, 2 * 32 + 2 * 32);
    check_primitive("cone", ops::make_cone(), 3 * 32 + 33, 32 + 32);
    check_primitive("torus", ops::make_torus(), 49 * 13, 2 * 48 * 12);
    check_primitive("low-poly sphere", ops::make_uv_sphere(0.5f, 3, 3), 4 * 4, 2 * 3 * 2);
}

void test_bounds() {
    test::context = "bounds";
    const Bounds cube = ops::make_cube(3.0f).bounds();
    CHECK(approx(cube.min, glm::vec3(-1.5f)));
    CHECK(approx(cube.max, glm::vec3(1.5f)));

    const Bounds sphere = ops::make_uv_sphere(2.0f).bounds();
    CHECK(approx(sphere.max.z, 2.0f) && approx(sphere.min.z, -2.0f));
    CHECK(approx(sphere.max.x, 2.0f));

    const Bounds cylinder = ops::make_cylinder(1.0f, 4.0f).bounds();
    CHECK(approx(cylinder.min.z, -2.0f) && approx(cylinder.max.z, 2.0f));

    const Bounds torus = ops::make_torus(1.0f, 0.25f).bounds();
    CHECK(approx(torus.max.x, 1.25f));
    CHECK(approx(torus.max.z, 0.25f) && approx(torus.min.z, -0.25f, 1e-3f));
}

void test_invalid_parameters() {
    test::context = "invalid parameters";
    CHECK(test::throws_invalid_argument([] { ops::make_cube(0.0f); }));
    CHECK(test::throws_invalid_argument([] { ops::make_cube(-1.0f); }));
    CHECK(test::throws_invalid_argument([] { ops::make_cube(NAN); }));
    CHECK(test::throws_invalid_argument([] { ops::make_uv_sphere(1.0f, 2, 16); }));
    CHECK(test::throws_invalid_argument([] { ops::make_uv_sphere(1.0f, 32, 2); }));
    CHECK(test::throws_invalid_argument([] { ops::make_cylinder(1.0f, 0.0f); }));
    CHECK(test::throws_invalid_argument([] { ops::make_torus(1.0f, 0.25f, 48, 2); }));
}

void test_transform() {
    test::context = "transform";
    const Transform turn{.rotation = {0, 0, 90}};
    CHECK(approx(glm::vec3(turn.matrix() * glm::vec4(1, 0, 0, 1)), glm::vec3(0, 1, 0)));

    // XYZ order: rotate 90 about X first (Y -> Z), then 90 about Z (Z stays Z).
    const Transform xz{.rotation = {90, 0, 90}};
    CHECK(approx(glm::vec3(xz.matrix() * glm::vec4(0, 1, 0, 1)), glm::vec3(0, 0, 1)));

    const Transform full{.translation = {1, 2, 3}, .scale = {2, 2, 2}};
    CHECK(approx(glm::vec3(full.matrix() * glm::vec4(1, 1, 1, 1)), glm::vec3(3, 4, 5)));
}

void test_scene() {
    test::context = "scene";
    Scene scene;
    const auto cube = std::make_shared<const Mesh>(ops::make_cube());

    const ObjectId a = scene.add("Cube", cube);
    const ObjectId b = scene.add("Cube", cube, Transform{.translation = {3, 0, 0}});
    const ObjectId c = scene.add("Cube", cube);
    CHECK(a != b && b != c);
    CHECK(scene.find(b) != nullptr && scene.find(b)->name == "Cube.001");
    CHECK(scene.find(c) != nullptr && scene.find(c)->name == "Cube.002");
    CHECK(scene.find_by_name("Cube.001") != nullptr && scene.find_by_name("Cube.001")->id == b);
    CHECK(scene.add("", cube) != 0 && scene.find_by_name("Object") != nullptr);

    const Bounds world = scene.world_bounds();
    CHECK(approx(world.min, glm::vec3(-1.0f)));
    CHECK(approx(world.max, glm::vec3(4.0f, 1.0f, 1.0f)));

    CHECK(scene.remove(b));
    CHECK(!scene.remove(b));
    CHECK(scene.find(b) == nullptr);
    CHECK(scene.objects().size() == 3);
    CHECK(scene.unique_name("Cube") == "Cube.001");  // freed name is reused
}

}  // namespace

void run_core_tests() {
    test_primitives();
    test_bounds();
    test_invalid_parameters();
    test_transform();
    test_scene();
}
