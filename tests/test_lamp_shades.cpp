// A bulb inside an open lamp shade: the renderer finds the shade and lets what bounces inside it shine from the
// openings. The room gets the light it would get from following every path into the shade, with far less grain.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
}

// Mean light of a picture, and its grain: how much neighbors differ, as a share of that.
struct Look {
    double light = 0.0, grain = 0.0;
};

Look look(const Scene& scene, int samples, bool turning, render::RenderDevice device = render::RenderDevice::Cpu) {
    render::RenderSettings s;
    s.width = 48;
    s.height = 36;
    s.samples = samples;
    s.denoise = false;
    s.adaptive = false;
    s.max_seconds = 600.0;
    s.clamp = 0.0f;
    s.max_bounces = 24;
    s.device = device;
    if (turning) {
        s.time = 0.5f;
        s.fps = 24.0f;
        s.shutter = 0.5f;
        s.motion_steps = 2;
    }
    const render::RenderResult r = render::render(scene, s);
    const auto at = [&](int x, int y) {
        const double v = r.rgb[static_cast<std::size_t>((y * r.width + x) * 3 + 1)] / 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    Look out;
    double differences = 0.0;
    for (int y = 0; y < r.height; ++y) {
        for (int x = 0; x < r.width; ++x) {
            out.light += at(x, y) / (r.width * r.height);
            if (x > 0) differences += (at(x, y) - at(x - 1, y)) * (at(x, y) - at(x - 1, y)) / (r.width * r.height);
        }
    }
    out.grain = std::sqrt(differences) / out.light;
    return out;
}

// A room without windows and a camera in it that looks at a wall, the lamp behind its back.
void room(CommandProcessor& p) {
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"background", "#000000"}, {"view_transform", "standard"}});
    const auto wall = [&](const char* name, json size, json at) {
        run(p, "create_primitive", {{"shape", "box"}, {"name", name}, {"dimensions", size}, {"location", at}, {"color", "#d0d0d0"}, {"roughness", 1}});
    };
    wall("Floor", {4, 4, 0.1}, {0, 0, -0.05});
    wall("Ceiling", {4, 4, 0.1}, {0, 0, 2.55});
    wall("Back", {4, 0.1, 2.5}, {0, 2.05, 1.25});
    wall("Front", {4, 0.1, 2.5}, {0, -2.05, 1.25});
    wall("Left", {0.1, 4, 2.5}, {-2.05, 0, 1.25});
    wall("Right", {0.1, 4, 2.5}, {2.05, 0, 1.25});
    run(p, "create_camera", {{"location", {0, 0.3, 1.2}}, {"look_at", {0, 2, 1.2}}, {"lens", 24}});
}

void test_room() {
    test::context = "lamp shades, light and grain";
    CommandProcessor p;
    room(p);
    run(p, "create_furniture", {{"kind", "floor_lamp"}, {"name", "Lamp"}, {"location", {0.8, -0.6, 0}}});
    run(p, "set_material", {{"name", "Lamp shade"}, {"emission_strength", 0}});
    run(p, "set_light", {{"name", "Lamp light"}, {"power", 150}});
    const Look now = look(p.scene(), 256, false);
    // A shade that turns while the shutter is open is not looked for: its light is found path by path. It is round,
    // so nothing else changes.
    run(p, "set_keyframe", {{"name", "Lamp shade"}, {"time", 0}, {"rotation", {0, 0, 0}}, {"interpolation", "linear"}});
    run(p, "set_keyframe", {{"name", "Lamp shade"}, {"time", 1}, {"rotation", {0, 0, 216}}, {"interpolation", "linear"}});
    const Look before = look(p.scene(), 256, true), true_light = look(p.scene(), 6144, true);
    std::printf("    light %.4f, path by path %.4f; grain %.3f, path by path %.3f\n", now.light, true_light.light, now.grain, before.grain);
    CHECK(std::abs(now.light / true_light.light - 1.0) < 0.07);
    CHECK(now.grain < 0.5 * before.grain);
}

// Shades of other makes and in other places, on the processor and on the graphics card.
void test_shapes() {
    test::context = "lamp shades, processor and graphics card";
    const bool card = !render::gpu_devices().empty();
    if (!card) std::printf("    no Vulkan device: only on the processor\n");
    // Open below only, its axis leaning; a cylinder open at both ends.
    const std::vector<std::pair<std::string, json>> makes = {
        {"dome", {{"profile", {{0.004, 0.12}, {0.1, 0.09}, {0.16, 0}, {0.17, 0}, {0.108, 0.1}, {0.004, 0.13}}}, {"rotation", {25, 0, 40}}}},
        {"tube", {{"profile", {{0.15, -0.12}, {0.155, -0.12}, {0.155, 0.15}, {0.15, 0.15}, {0.15, -0.12}}}}},
    };
    for (const auto& [name, make] : makes) {
        CommandProcessor p;
        room(p);
        json shade = make;
        shade["name"] = "Shade";
        shade["location"] = {0.5, -0.5, 1.5};
        shade["color"] = "#e8d8b0";
        run(p, "create_lathe", shade);
        run(p, "create_light", {{"type", "point"}, {"name", "Bulb"}, {"location", {0.5, -0.5, 1.53}}, {"rotation", make.value("rotation", json{0, 0, 0})}, {"power", 150}});
        const Look cpu = look(p.scene(), 256, false);
        CHECK(cpu.light > 0.001);
        if (!card) continue;
        const Look gpu = look(p.scene(), 256, false, render::RenderDevice::Gpu);
        std::printf("    %s: light %.4f, grain %.3f; on the card %.4f, %.3f\n", name.c_str(), cpu.light, cpu.grain, gpu.light, gpu.grain);
        CHECK(std::abs(gpu.light / cpu.light - 1.0) < 0.03);
    }
}

}  // namespace

void run_lamp_shade_tests() {
    test_room();
    test_shapes();
}
