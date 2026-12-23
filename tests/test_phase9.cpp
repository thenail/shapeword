// Phase 9: glowing and glass materials, and the denoiser.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "../src/render/src/denoise.hpp"
#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/boolean.hpp"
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

json object_json(CommandProcessor& p, const std::string& name) {
    const CommandResult scene = p.execute("get_scene");  // kept alive: the loop reads into it
    for (const json& o : scene.data["objects"]) {
        if (o["name"] == name) return o;
    }
    return {};
}

void test_material_args() {
    test::context = "glow and glass materials";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Panel"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}}).ok);
    const json plain = object_json(p, "Panel");
    CHECK(plain.contains("color") && !plain.contains("emission") && !plain.contains("transmission"));
    CHECK(p.execute("set_material", {{"names", {"Panel"}}, {"emission", "#FF8000"}, {"emission_strength", 8}}).ok);
    CHECK(p.execute("set_material", {{"names", {"Ball"}}, {"transmission", 1}, {"ior", 1.5}, {"roughness", 0.05}}).ok);
    const json pm = object_json(p, "Panel");
    const json bm = object_json(p, "Ball");
    CHECK(pm["emission"]["color"] == "#ff8000" && pm["emission"]["strength"] == 8);
    CHECK(bm["transmission"] == 1 && std::abs(bm["ior"].get<double>() - 1.5) < 1e-4);
    const Material m = p.scene().find_by_name("Panel")->material;  // a copy: commands replace the scene
    CHECK(m.emits() && m.emission.r > 0.99f && m.emission.b == 0.0f && m.emission_strength == 8.0f);
    // Ranges and switching off.
    CHECK(!p.execute("set_material", {{"names", {"Ball"}}, {"transmission", 2}}).ok);
    CHECK(!p.execute("set_material", {{"names", {"Ball"}}, {"ior", 0.5}}).ok);
    CHECK(!p.execute("set_material", {{"names", {"Ball"}}, {"emission_strength", -1}}).ok);
    CHECK(contains(error_of(p.execute("set_material", {{"names", {"Ball"}}, {"emission", "orange"}})), "emission"));
    CHECK(p.execute("set_material", {{"names", {"Panel"}}, {"emission", "none"}}).ok);
    CHECK(!p.scene().find_by_name("Panel")->material.emits());
    CHECK(p.execute("set_material", {{"names", {"Panel"}}, {"emission", "#FF8000"}}).ok);

    // Scene files keep them.
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    const Material& lp = loaded.scene.find_by_name("Panel")->material;
    const Material& lb = loaded.scene.find_by_name("Ball")->material;
    CHECK(test::approx(lp.emission, m.emission) && lp.emission_strength == 8.0f);
    CHECK(lb.transmission == 1.0f && test::approx(lb.ior, 1.5f));

    // glTF: emissiveFactor, KHR_materials_emissive_strength, _transmission and _ior, there and back.
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    const std::string text(glb.begin(), glb.end());
    CHECK(contains(text, "KHR_materials_emissive_strength") && contains(text, "KHR_materials_transmission") &&
          contains(text, "KHR_materials_ior") && contains(text, "emissiveFactor"));
    const io::ImportResult imported = io::import_gltf(glb, nullptr);
    int glowing = 0, glass = 0;
    for (const io::ImportedObject& o : imported.objects) {
        if (o.material.emits() && test::approx(o.material.emission_strength, 8.0f) && o.material.emission.r > 0.99f) ++glowing;
        if (o.material.transmission > 0.99f && test::approx(o.material.ior, 1.5f)) ++glass;
    }
    CHECK(glowing == 1 && glass == 1);
}

float linear(const render::RenderResult& r, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(r.width) + static_cast<std::size_t>(x)) * 3;
    return test::from_display((r.rgb[i] + r.rgb[i + 1] + r.rgb[i + 2]) / (3.0f * 255.0f));
}

float mean(const render::RenderResult& r, int x0, int y0, int x1, int y1) {
    float sum = 0.0f;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) sum += linear(r, x, y);
    }
    return sum / static_cast<float>((x1 - x0) * (y1 - y0));
}

// A grey floor seen from above in the dark, plus a camera.
Scene dark_floor() {
    Scene scene;
    Material grey;
    grey.base_color = glm::vec3(0.5f);
    grey.roughness = 1.0f;
    scene.add("Floor", std::make_shared<const Mesh>(ops::make_plane(6.0f)), {}, grey);
    Object camera;
    camera.name = "Cam";
    camera.type = ObjectType::Camera;
    camera.transform.translation = glm::vec3(0, 0, 4);
    scene.add(std::move(camera));
    scene.environment().sun_strength = 0.0f;
    scene.environment().ambient = 0.0f;
    scene.environment().background = glm::vec3(0.0f);
    return scene;
}

void test_emission() {
    test::context = "glowing surfaces";
    Scene scene = dark_floor();
    render::RenderSettings settings;
    settings.width = 32;
    settings.height = 24;
    settings.samples = 32;
    settings.denoise = false;
    CHECK(mean(render::render(scene, settings), 0, 0, 32, 24) == 0.0f);
    // A glowing panel facing down, above the floor, lights it; the light falls off to the sides.
    Material glow;
    glow.base_color = glm::vec3(1.0f);
    glow.emission = glm::vec3(1.0f);
    glow.emission_strength = 4.0f;
    const glm::vec3 face_down(180, 0, 0);
    scene.add("Panel", std::make_shared<const Mesh>(ops::make_plane(0.6f)), {glm::vec3(0, 0, 1), face_down, glm::vec3(1)}, glow);
    const render::RenderResult lit = render::render(scene, settings);
    // The floor beside the panel (not hidden by it) against a far corner.
    const auto near_panel = [](const render::RenderResult& r) { return mean(r, 6, 10, 9, 14); };
    const float near = near_panel(lit);
    const float far = mean(lit, 0, 0, 2, 2);
    CHECK(near > 0.01f && near > 2.0f * far);
    // The panel itself shows its glow.
    CHECK(linear(lit, 16, 12) > 0.9f);
    // Light sampling and bouncing agree: direct light alone is most of it, never more.
    settings.max_bounces = 0;
    const float direct = near_panel(render::render(scene, settings));
    CHECK(direct > 0.6f * near && direct <= near * 1.05f);
    // Twice the glow, twice the light (well below white, so nothing clips).
    scene.find_by_name("Panel")->material.emission_strength = 2.0f;
    settings.max_bounces = 6;
    const float dim = near_panel(render::render(scene, settings));
    scene.find_by_name("Panel")->material.emission_strength = 1.0f;
    const float dimmer = near_panel(render::render(scene, settings));
    CHECK(dimmer < 0.4f && dim > 1.6f * dimmer && dim < 2.4f * dimmer);
}

void test_glass() {
    test::context = "glass";
    // A slab above the floor, the sun at 45 degrees: from straight above, its shadow shows beside it (-X).
    Scene scene = dark_floor();
    scene.environment().sun_direction = glm::vec3(1, 0, 1);
    scene.environment().sun_strength = 3.0f;
    Material blocker;
    blocker.base_color = glm::vec3(0.8f);
    const ObjectId slab = scene.add("Slab", std::make_shared<const Mesh>(ops::make_cube(1.0f)), {glm::vec3(0, 0, 1), {}, glm::vec3(1.5f, 1.5f, 0.1f)}, blocker);
    render::RenderSettings settings;
    settings.width = 48;
    settings.height = 32;
    settings.samples = 32;
    settings.denoise = false;
    const auto shadow = [&](const render::RenderResult& r) { return mean(r, 1, 10, 6, 22); };
    const render::RenderResult opaque = render::render(scene, settings);
    scene.find(slab)->material.transmission = 1.0f;
    scene.find(slab)->material.roughness = 0.0f;
    scene.find(slab)->material.base_color = glm::vec3(1.0f);
    const render::RenderResult clear = render::render(scene, settings);
    CHECK(shadow(clear) > 3.0f * shadow(opaque) + 0.05f);
    // Tinted glass gives a tinted shadow.
    scene.find(slab)->material.base_color = glm::vec3(1.0f, 0.2f, 0.2f);
    const render::RenderResult red = render::render(scene, settings);
    const std::size_t i = (static_cast<std::size_t>(16) * 48 + 3) * 3;
    CHECK(red.rgb[i] > red.rgb[i + 1] + 20 && shadow(red) > shadow(opaque));
    // A glass ball refracts: rendering does not crash or produce NaN (black) everywhere.
    Scene ball = dark_floor();
    ball.environment().sun_direction = glm::normalize(glm::vec3(0.3f, 0.2f, 1));
    ball.environment().sun_strength = 3.0f;
    ball.environment().ambient = 0.5f;
    Material glass;
    glass.transmission = 1.0f;
    glass.roughness = 0.1f;
    glass.ior = 1.5f;
    ball.add("Ball", std::make_shared<const Mesh>(ops::make_uv_sphere(0.6f)), {glm::vec3(0, 0, 0.6f)}, glass);
    settings.camera.reset();
    const render::RenderResult b = render::render(ball, settings);
    CHECK(mean(b, 0, 0, 48, 32) > 0.05f);
}

void test_nested_glass() {
    test::context = "nested glass";
    // A hollow glass box filled with a liquid of the same index, the liquid reaching halfway into
    // the walls: light crosses one surface on the way in and one on the way out, like a solid
    // block. A thin layer of air between them (the liquid not touching) adds four more surfaces,
    // each reflecting part of the light away, so the floor behind looks darker.
    const auto floor_through = [](const std::vector<std::pair<Mesh, glm::vec3>>& parts) {
        Scene scene = dark_floor();
        scene.environment().sun_direction = glm::normalize(glm::vec3(0.2f, 0.1f, 1));
        scene.environment().sun_strength = 3.0f;  // and a black sky: light reflected away is lost
        int i = 0;
        for (const auto& [mesh, color] : parts) {
            Material glass;
            glass.transmission = 1.0f;
            glass.roughness = 0.0f;
            glass.ior = 1.5f;
            glass.base_color = color;
            scene.add("Part " + std::to_string(i++), std::make_shared<const Mesh>(mesh), {glm::vec3(0, 0, 1.5f), glm::vec3(25, 0, 0), glm::vec3(1)}, glass);
        }
        render::RenderSettings settings;
        settings.width = 48;
        settings.height = 32;
        settings.samples = 256;
        settings.denoise = false;
        settings.adaptive = false;
        return mean(render::render(scene, settings), 20, 12, 28, 20);
    };
    const glm::vec3 clear(1.0f);
    const Mesh shell = ops::boolean(ops::make_cube(1.0f), ops::make_cube(0.8f), ops::BooleanOp::Difference);
    const float solid = floor_through({{ops::make_cube(1.0f), clear}});
    const float filled = floor_through({{shell, clear}, {ops::make_cube(0.9f), clear}});
    const float gap = floor_through({{shell, clear}, {ops::make_cube(0.78f), clear}});
    CHECK(gap < 0.93f * solid);
    CHECK(std::abs(filled - solid) < 0.3f * (solid - gap));
    // A tinted liquid tints the light once, as a solid block of its color would.
    const glm::vec3 red(1.0f, 0.3f, 0.3f);
    const float red_block = floor_through({{ops::make_cube(1.0f), red}});
    const float red_filled = floor_through({{shell, clear}, {ops::make_cube(0.9f), red}});
    CHECK(red_block < 0.8f * solid && std::abs(red_filled - red_block) < 0.15f * red_block);
}

void test_pane_reflection() {
    test::context = "pane reflection";
    // A pane in front of black, under an even bright sky: every pixel shows the same faint
    // reflection. It is weighed, not left to chance, so few samples show it without grain, and as
    // bright as many do.
    Scene scene = dark_floor();
    scene.find_by_name("Floor")->material.base_color = glm::vec3(0.0f);
    scene.environment().sun_strength = 0.0f;
    scene.environment().ambient = 4.0f;
    Material glass;
    glass.transmission = 1.0f;
    glass.roughness = 0.0f;
    glass.ior = 1.5f;
    glass.base_color = glm::vec3(1.0f);
    scene.add("Pane", std::make_shared<const Mesh>(ops::make_cube(1.0f)), {glm::vec3(0, 0, 1), {}, glm::vec3(3.0f, 3.0f, 0.02f)}, glass);
    render::RenderSettings settings;
    settings.width = 48;
    settings.height = 32;
    settings.denoise = false;
    settings.adaptive = false;
    const auto middle = [&](int samples) {
        settings.samples = samples;
        const render::RenderResult r = render::render(scene, settings);
        double sum = 0.0, squares = 0.0;
        for (int y = 12; y < 20; ++y) {
            for (int x = 20; x < 28; ++x) {
                const double v = mean(r, x, y, x + 1, y + 1);
                sum += v;
                squares += v * v;
            }
        }
        const double m = sum / 64.0;
        return std::pair<double, double>(m, std::sqrt(std::max(0.0, squares / 64.0 - m * m)));
    };
    const auto [few, grain] = middle(4);
    const auto [many, rest] = middle(256);
    CHECK(many > 0.1);
    CHECK(std::abs(few - many) < 0.05 * many);
    CHECK(grain < 0.15 * many);
}

float rms(const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const glm::vec3 d = glm::clamp(a[i], 0.0f, 1.0f) - glm::clamp(b[i], 0.0f, 1.0f);
        sum += glm::dot(d, d);
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(a.size())));
}

void test_denoiser() {
    test::context = "denoiser";
    // A synthetic image: two flat regions with a hard edge, plus noise.
    render::detail::DenoiseInput in;
    in.width = 64;
    in.height = 48;
    in.samples = 8;
    const std::size_t n = 64 * 48;
    std::vector<glm::vec3> truth(n);
    std::uint32_t state = 11;
    const auto noise = [&] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f - 0.5f;
    };
    for (int y = 0; y < 48; ++y) {
        for (int x = 0; x < 64; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * 64 + static_cast<std::size_t>(x);
            const bool left = x < 32;
            truth[i] = left ? glm::vec3(0.2f) : glm::vec3(0.7f, 0.5f, 0.3f);
            const float e = 0.3f * noise();
            in.color.push_back(glm::max(truth[i] + glm::vec3(e), glm::vec3(0.0f)));
            in.variance.push_back(0.3f * 0.3f / 12.0f);
            in.albedo.push_back(left ? glm::vec3(0.5f) : glm::vec3(0.9f, 0.7f, 0.5f));
            in.normal.push_back(left ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0));
            in.depth.push_back(left ? 3.0f : 5.0f);
        }
    }
    const std::vector<glm::vec3> out = render::detail::denoise(in);
    CHECK(out.size() == n);
    CHECK(rms(out, truth) < 0.4f * rms(in.color, truth));
    // The edge stays sharp: the columns next to it keep their own side's value.
    CHECK(test::approx(out[10 * 64 + 31], truth[10 * 64 + 31], 0.06f) && test::approx(out[10 * 64 + 32], truth[10 * 64 + 32], 0.06f));

    // In a real render: closer to a many-sample reference than the raw image.
    Scene scene = dark_floor();
    scene.environment().sun_direction = glm::normalize(glm::vec3(0.4f, 0.2f, 1));
    scene.environment().sun_strength = 2.0f;
    scene.environment().ambient = 0.6f;
    scene.add("Box", std::make_shared<const Mesh>(ops::make_cube(1.0f)), {glm::vec3(0, 0, 0.5f)});
    render::RenderSettings settings;
    settings.width = 40;
    settings.height = 30;
    settings.samples = 256;
    settings.denoise = false;
    const render::RenderResult reference = render::render(scene, settings);
    settings.samples = 4;
    const render::RenderResult raw = render::render(scene, settings);
    settings.denoise = true;
    const render::RenderResult smooth = render::render(scene, settings);
    CHECK(smooth.denoised && !raw.denoised);
    // Measured in linear light, where the denoiser works.
    const auto error = [&](const render::RenderResult& r) {
        double sum = 0.0;
        for (std::size_t k = 0; k < r.rgb.size(); ++k) {
            const double d = test::from_display(r.rgb[k] / 255.0f) - test::from_display(reference.rgb[k] / 255.0f);
            sum += d * d;
        }
        return std::sqrt(sum / static_cast<double>(r.rgb.size()));
    };
    CHECK(error(smooth) < 0.8 * error(raw));
}

void test_denoise_through_glass() {
    test::context = "denoiser through glass";
    // A clear pane between the camera and a lit floor: the floor seen through it is smoothed as well
    // as the floor beside it. Glass reflects some samples and refracts the rest at random; the
    // reflected ones must not make the pane's features noisy, or the denoiser leaves its grain.
    Scene scene = dark_floor();
    scene.environment().sun_direction = glm::normalize(glm::vec3(0.4f, 0.2f, 1));
    scene.environment().sun_strength = 2.0f;
    scene.environment().ambient = 0.6f;
    scene.environment().background = glm::vec3(0.6f);
    Material glass;
    glass.transmission = 1.0f;
    glass.roughness = 0.0f;
    glass.ior = 1.5f;
    scene.add("Pane", std::make_shared<const Mesh>(ops::make_cube(1.0f)), {glm::vec3(0, 0, 2), glm::vec3(20, 0, 0), glm::vec3(2.0f, 2.0f, 0.05f)}, glass);
    render::RenderSettings settings;
    settings.width = 48;
    settings.height = 32;
    settings.samples = 512;
    settings.denoise = false;
    settings.adaptive = false;
    const render::RenderResult reference = render::render(scene, settings);
    settings.samples = 8;
    const render::RenderResult raw = render::render(scene, settings);
    settings.denoise = true;
    const render::RenderResult smooth = render::render(scene, settings);
    // In linear light, over the middle of the image, which the pane covers.
    const auto error = [&](const render::RenderResult& r) {
        double sum = 0.0;
        int count = 0;
        for (int y = 10; y < 22; ++y) {
            for (int x = 16; x < 32; ++x) {
                for (int c = 0; c < 3; ++c) {
                    const std::size_t k = (static_cast<std::size_t>(y) * 48 + static_cast<std::size_t>(x)) * 3 + static_cast<std::size_t>(c);
                    const double d = test::from_display(r.rgb[k] / 255.0f) - test::from_display(reference.rgb[k] / 255.0f);
                    sum += d * d;
                    ++count;
                }
            }
        }
        return std::sqrt(sum / count);
    };
    CHECK(error(smooth) < 0.5 * error(raw));
}

void test_render_options() {
    test::context = "render_image denoise";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {4, -4, 3}}, {"look_at", "Box"}}).ok);
    CommandResult r = p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 2}});
    CHECK(r.ok && r.data["denoised"] == true);
    r = p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 2}, {"denoise", false}});
    CHECK(r.ok && r.data["denoised"] == false);
    CHECK(contains(error_of(p.execute("render_image", {{"denoise", "yes"}})), "denoise"));
}

}  // namespace

void run_phase9_tests() {
    test_material_args();
    test_emission();
    test_glass();
    test_nested_glass();
    test_pane_reflection();
    test_denoiser();
    test_denoise_through_glass();
    test_render_options();
}
