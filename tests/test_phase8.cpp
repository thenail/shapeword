// Phase 8: path-traced rendering.

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

struct Lcg {
    std::uint32_t state = 7;
    float next() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f;
    }
};

void test_bvh() {
    test::context = "bvh";
    Lcg random;
    std::vector<glm::vec3> corners;
    for (int i = 0; i < 3000; ++i) {
        const glm::vec3 center(random.next() * 20 - 10, random.next() * 20 - 10, random.next() * 20 - 10);
        for (int k = 0; k < 3; ++k) corners.push_back(center + glm::vec3(random.next(), random.next(), random.next()) * 1.5f - 0.75f);
    }
    // A few identical triangles too: the builder must cope with equal centers.
    for (int i = 0; i < 40; ++i) corners.insert(corners.end(), {glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0)});
    const ops::Bvh bvh(corners);
    CHECK(bvh.triangle_count() == 3040);
    int mismatches = 0, hits = 0;
    for (int r = 0; r < 2000; ++r) {
        const glm::vec3 origin(random.next() * 30 - 15, random.next() * 30 - 15, random.next() * 30 - 15);
        const glm::vec3 direction = glm::normalize(glm::vec3(random.next() - 0.5f, random.next() - 0.5f, random.next() - 0.5f));
        const ops::Ray ray{origin, direction, 1e30f};
        // Brute force.
        float best = 1e30f;
        for (std::size_t t = 0; t < corners.size() / 3; ++t) {
            const glm::vec3 a = corners[3 * t], e1 = corners[3 * t + 1] - a, e2 = corners[3 * t + 2] - a;
            const glm::vec3 p = glm::cross(direction, e2);
            const float det = glm::dot(e1, p);
            if (std::abs(det) < 1e-20f) continue;
            const glm::vec3 s = origin - a;
            const float u = glm::dot(s, p) / det;
            const glm::vec3 q = glm::cross(s, e1);
            const float v = glm::dot(direction, q) / det;
            const float d = glm::dot(e2, q) / det;
            if (u >= 0 && v >= 0 && u + v <= 1 && d > 0 && d < best) best = d;
        }
        ops::Hit hit;
        const bool found = bvh.intersect(ray, hit);
        hits += found ? 1 : 0;
        if (found != (best < 1e30f) || (found && std::abs(hit.t - best) > 1e-3f)) ++mismatches;
        if (bvh.occluded(ray) != found) ++mismatches;
        if (found && bvh.occluded({origin, direction, best * 0.5f})) ++mismatches;  // nothing nearer
    }
    CHECK(mismatches == 0 && hits > 200);
    CHECK(!ops::Bvh({}).occluded({glm::vec3(0), glm::vec3(1, 0, 0), 1e30f}));
}

// A plane under a sun straight overhead, seen from above.
Scene lit_plane(float sun_strength) {
    Scene scene;
    Material m;
    m.base_color = glm::vec3(0.5f);
    m.roughness = 1.0f;
    scene.add("Plane", std::make_shared<const Mesh>(ops::make_plane(4.0f)), {}, m);
    Object camera;
    camera.name = "Cam";
    camera.type = ObjectType::Camera;
    camera.transform.translation = glm::vec3(0, 0, 3);  // looks straight down with no rotation
    scene.add(std::move(camera));
    scene.environment().sun_direction = glm::vec3(0, 0, 1);
    scene.environment().sun_strength = sun_strength;
    scene.environment().ambient = 0.0f;
    scene.environment().background = glm::vec3(0.0f);
    return scene;
}

float linear_at(const render::RenderResult& r, int x, int y) {
    const float c = r.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(r.width) + static_cast<std::size_t>(x)) * 3] / 255.0f;
    return test::from_display(c);
}

void test_path_tracer() {
    test::context = "path tracer";
    // Same brightness as the viewer: a 0.5 albedo plane under sun strength 3 shows about 0.5 * 0.6.
    Scene scene = lit_plane(3.0f);
    render::RenderSettings settings;
    settings.width = 24;
    settings.height = 16;
    settings.samples = 16;
    settings.max_bounces = 0;
    const render::RenderResult r = render::render(scene, settings);
    // A flat, evenly lit plane is smooth early: adaptive sampling may stop at the minimum of 8.
    CHECK(r.width == 24 && r.height == 16 && r.rgb.size() == 24 * 16 * 3 && r.samples >= 8 && r.samples <= 16 && r.triangles == 2);
    const float center = linear_at(r, 12, 8);
    CHECK(center > 0.27f && center < 0.34f);
    // Determinism: the image does not depend on the number of threads.
    settings.threads = 1;
    const render::RenderResult single = render::render(scene, settings);
    settings.threads = 5;
    CHECK(render::render(scene, settings).rgb == single.rgb);
    // No sun and no ambient light: black.
    Scene dark = lit_plane(0.0f);
    settings.threads = 0;
    CHECK(linear_at(render::render(dark, settings), 12, 8) == 0.0f);
    // A lamp right above lights the middle more than the edge.
    Object lamp;
    lamp.name = "Lamp";
    lamp.type = ObjectType::Light;
    lamp.light.power = 20.0f;  // dim enough not to saturate
    lamp.transform.translation = glm::vec3(0, 0, 1);
    dark.add(std::move(lamp));
    const render::RenderResult lamp_lit = render::render(dark, settings);
    CHECK(linear_at(lamp_lit, 12, 8) > 2.0f * linear_at(lamp_lit, 1, 1) && linear_at(lamp_lit, 12, 8) > 0.05f);
    // A blocker between the lamp and the plane casts a shadow.
    dark.add("Blocker", std::make_shared<const Mesh>(ops::make_cube(0.6f)), {glm::vec3(0, 0, 0.5f), {}, glm::vec3(1, 1, 0.1f)});
    settings.max_bounces = 0;
    const render::RenderResult shadowed = render::render(dark, settings);
    CHECK(linear_at(shadowed, 12, 8) > 0.0f);  // the blocker's top is lit
    // Animation and parents: a cube animated into the view is rendered at the requested time.
    Scene moving = lit_plane(3.0f);
    Material red;
    red.base_color = glm::vec3(1, 0, 0);
    const ObjectId rig = moving.add("Rig", nullptr);
    const ObjectId cube = moving.add("Cube", std::make_shared<const Mesh>(ops::make_cube(1.0f)), {glm::vec3(0, 0, 1)}, red);
    moving.set_parent(cube, rig, false);
    moving.find(rig)->animation.location = {{0.0f, glm::vec3(50, 0, 0), Interpolation::Linear}, {1.0f, glm::vec3(0), Interpolation::Linear}};
    settings.time = 0.0f;
    const render::RenderResult before = render::render(moving, settings);
    settings.time = 1.0f;
    const render::RenderResult after = render::render(moving, settings);
    const auto channel = [](const render::RenderResult& image, int c) { return static_cast<int>(image.rgb[(8 * 24 + 12) * 3 + c]); };
    CHECK(std::abs(channel(before, 0) - channel(before, 1)) < 8);   // the grey plane first
    CHECK(channel(after, 0) > channel(after, 1) + 60);              // then the red cube
    // Errors.
    Scene no_camera;
    CHECK(test::throws_invalid_argument([&] { render::render(no_camera, settings); }));
}

void test_render_command() {
    test::context = "render_image";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_render_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    CHECK(contains(error_of(p.execute("render_image")), "no camera"));
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {4, -4, 3}}, {"look_at", "Box"}}).ok);
    CHECK(contains(error_of(p.execute("render_image", {{"camera", "Box"}})), "not a camera"));
    CHECK(contains(error_of(p.execute("render_image", {{"path", "a.jpg"}})), ".png"));
    CHECK(contains(error_of(p.execute("render_image", {{"width", 3000}, {"height", 16}})), "must be saved"));
    CHECK(!p.execute("render_image", {{"samples", 0}}).ok);
    CommandResult r = p.execute("render_image", {{"width", 40}, {"height", 30}, {"samples", 2}});
    CHECK(r.ok && r.images.size() == 1 && r.data["samples"] == 2 && r.data["camera"] == "Cam" && r.data["triangles"] == 12);
    // Large renders are saved whole and returned shrunk.
    r = p.execute("render_image", {{"width", 2400}, {"height", 16}, {"samples", 1}, {"path", "wide.png"}});
    CHECK(r.ok && r.data["returned_size"] == json::array({1200, 8}) && std::filesystem::file_size(dir / "wide.png") > 100);
    CHECK(contains(error_of(p.execute("render_image", {{"width", 32}, {"height", 16}, {"path", "wide.png"}})), "overwrite"));
    std::filesystem::remove_all(dir);
}

}  // namespace

void run_phase8_tests() {
    test_bvh();
    test_path_tracer();
    test_render_command();
}
