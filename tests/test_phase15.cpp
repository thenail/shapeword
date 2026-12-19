// Phase 15: faster renders (adaptive sampling), flat shading, wooden boards, and tubes whose origin
// is their own middle.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <set>
#include <string>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void test_flat_mesh() {
    test::context = "flat_shaded mesh";
    const Mesh sphere = ops::make_uv_sphere();
    const Mesh flat = ops::flat_shaded(sphere);
    CHECK(flat.triangle_count() == sphere.triangle_count());
    CHECK(flat.vertex_count() == sphere.triangle_count() * 3);
    CHECK(flat.uvs.size() == (sphere.uvs.empty() ? 0 : flat.vertex_count()));
    bool faceted = true;
    for (std::size_t t = 0; t + 2 < flat.indices.size(); t += 3) {
        const glm::vec3 &a = flat.positions[flat.indices[t]], &b = flat.positions[flat.indices[t + 1]], &c = flat.positions[flat.indices[t + 2]];
        const glm::vec3 n = glm::cross(b - a, c - a);
        if (glm::length(n) < 1e-9f) continue;
        const glm::vec3 face = glm::normalize(n);
        for (int k = 0; k < 3; ++k) faceted = faceted && test::approx(flat.normals[flat.indices[t + k]], face, 1e-4f);
    }
    CHECK(faceted);
    // One shared faceted mesh per source mesh.
    const auto source = std::make_shared<const Mesh>(sphere);
    CHECK(ops::flat_shaded(source) == ops::flat_shaded(source));
    const auto other = std::make_shared<const Mesh>(sphere);
    CHECK(ops::flat_shaded(other) != ops::flat_shaded(source));
}

void test_flat_shading_command(const std::filesystem::path& dir) {
    test::context = "flat_shading material";
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 20}}).ok);
    const CommandResult created = p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Rock"}, {"location", {40, 0, 0}}, {"flat_shading", true}});
    CHECK(created.ok && created.data.dump().find("\"flat_shading\":true") != std::string::npos);
    const Object* rock = p.scene().find_by_name("Rock");
    CHECK(rock != nullptr && rock->material.flat_shading);
    if (rock == nullptr) return;
    CHECK(rock->evaluated && rock->evaluated->vertex_count() == rock->mesh->triangle_count() * 3);

    // Scattered copies share one faceted mesh, so the ray index still shares their geometry.
    CHECK(p.execute("scatter_objects", {{"source", "Rock"}, {"target", "Ground"}, {"count", 50}, {"seed", 3}, {"keep_apart", false}}).ok);
    std::set<const Mesh*> shown;
    std::size_t copies = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.material.flat_shading && o.shown_mesh()) {
            shown.insert(o.shown_mesh().get());
            ++copies;
        }
    }
    CHECK(copies > 40);
    CHECK(shown.size() == 1);

    // With modifiers the stack's result is faceted.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {0, 30, 0}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Box"}, {"type", "subdivision"}, {"levels", 1}}).ok);
    const std::size_t smooth_vertices = p.scene().find_by_name("Box")->shown_mesh()->vertex_count();
    CHECK(p.execute("set_material", {{"names", {"Box"}}, {"flat_shading", true}}).ok);
    const Object* box = p.scene().find_by_name("Box");
    CHECK(box->shown_mesh()->vertex_count() == box->shown_mesh()->triangle_count() * 3);
    CHECK(box->shown_mesh()->vertex_count() != smooth_vertices);
    CHECK(p.execute("set_material", {{"names", {"Box"}}, {"flat_shading", false}}).ok);
    CHECK(p.scene().find_by_name("Box")->shown_mesh()->vertex_count() == smooth_vertices);
    CHECK(!p.execute("set_material", {{"names", {"Box"}}, {"flat_shading", "yes"}}).ok);

    // Saved and opened again.
    CHECK(p.execute("save_scene", {{"path", "flat.shapeword"}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "flat.shapeword"}}).ok);
    const Object* reopened = q.scene().find_by_name("Rock");
    CHECK(reopened && reopened->material.flat_shading && reopened->evaluated);
}

void test_tube_origin() {
    test::context = "create_tube origin";
    CommandProcessor p;
    const CommandResult r = p.execute("create_tube", {{"name", "Rail"}, {"points", {{2, 0, 1}, {4, 0, 1}}}, {"radius", 0.1}});
    CHECK(r.ok);
    const Object* rail = p.scene().find_by_name("Rail");
    if (rail == nullptr) return;
    // The origin is the middle of the tube, and the tube stays where the points put it.
    CHECK(test::approx(rail->transform.translation, glm::vec3(3, 0, 1), 1e-3f));
    const Bounds local = rail->mesh->bounds();
    CHECK(test::approx((local.min + local.max) * 0.5f, glm::vec3(0.0f), 1e-3f));
    // A given location moves the path; a rotation turns it around its middle.
    CHECK(p.execute("create_tube", {{"name", "Moved"}, {"points", {{2, 0, 1}, {4, 0, 1}}}, {"location", {0, 5, 0}}, {"rotation", {0, 0, 90}}}).ok);
    const Object* moved = p.scene().find_by_name("Moved");
    CHECK(moved && test::approx(moved->transform.translation, glm::vec3(0, 8, 1), 1e-3f));
}

void test_wood() {
    test::context = "wood boards";
    Material m;
    m.pattern = Pattern::Wood;
    m.base_color = glm::vec3(0.5f, 0.3f, 0.15f);
    m.pattern_color = glm::vec3(0.1f, 0.05f, 0.02f);
    // Tiles in both directions.
    for (float u : {0.1f, 0.37f, 0.8f}) {
        for (float v : {0.05f, 0.5f, 0.93f}) {
            CHECK(test::approx(ops::pattern_color(m, u, v), ops::pattern_color(m, u + 1.0f, v), 1e-3f));
            CHECK(test::approx(ops::pattern_color(m, u, v), ops::pattern_color(m, u, v + 1.0f), 1e-3f));
        }
    }
    // Joints between the four boards are dark; the boards themselves are shaded differently.
    const auto brightness = [&](float u, float v) {
        const glm::vec3 c = ops::pattern_color(m, u, v);
        return c.r + c.g + c.b;
    };
    float joint = 0.0f, board = 0.0f;
    for (int i = 0; i < 64; ++i) {
        const float v = (static_cast<float>(i) + 0.5f) / 64.0f;
        joint += brightness(0.25f, v);
        board += brightness(0.125f, v);
    }
    CHECK(joint < board * 0.8f);
    std::set<int> shades;
    for (int b = 0; b < 4; ++b) {
        float sum = 0.0f;
        for (int i = 0; i < 256; ++i) sum += brightness((static_cast<float>(b) + 0.1f + 0.8f * static_cast<float>(i % 16) / 16.0f) / 4.0f, static_cast<float>(i) / 256.0f);
        shades.insert(static_cast<int>(sum * 4.0f));
    }
    CHECK(shades.size() >= 3);
}

void test_adaptive_render() {
    test::context = "adaptive sampling";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 10}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {6, -6, 4}}, {"look_at", {0, 0, 0.5}}}).ok);
    render::RenderSettings settings;
    settings.width = 48;
    settings.height = 32;
    settings.samples = 64;
    settings.denoise = false;
    settings.max_seconds = 120.0;
    settings.threads = 2;
    const render::RenderResult adaptive = render::render(p.scene(), settings);
    settings.adaptive = false;
    const render::RenderResult full = render::render(p.scene(), settings);
    CHECK(full.average_samples == 64.0);
    CHECK(adaptive.average_samples < 64.0 && adaptive.average_samples >= 8.0);
    CHECK(!adaptive.out_of_time && !full.out_of_time);
    // The same picture: mean brightness and per-pixel differences stay small.
    double a = 0.0, f = 0.0, diff = 0.0;
    for (std::size_t i = 0; i < full.rgb.size(); ++i) {
        a += adaptive.rgb[i];
        f += full.rgb[i];
        diff += std::abs(static_cast<int>(adaptive.rgb[i]) - static_cast<int>(full.rgb[i]));
    }
    const double n = static_cast<double>(full.rgb.size());
    CHECK(std::abs(a - f) / n < 3.0);
    CHECK(diff / n < 12.0);
    if (std::abs(a - f) / n >= 3.0 || diff / n >= 12.0) {
        std::fprintf(stderr, "  mean %.2f vs %.2f, mean difference %.2f\n", a / n, f / n, diff / n);
    }
}

}  // namespace

void run_phase15_tests() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase15_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    test_flat_mesh();
    test_flat_shading_command(dir);
    test_tube_origin();
    test_wood();
    test_adaptive_render();
    std::filesystem::remove_all(dir);
}
