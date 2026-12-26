// Phase 63: rendering on the graphics card (Vulkan compute). The card must give the same picture as
// the processor, give or take the grain: both render the same scenes with many samples and their
// pictures are compared block by block. Without a Vulkan device the comparisons are skipped, unless
// SHAPEWORD_REQUIRE_GPU is set (CI runs them on Mesa's software Vulkan, lavapipe).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/vec3.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    return r;
}

// How long the shutter is open, in frames of 1/24 s around half a second into the animation (0: no
// motion blur). For the pictures compared while one of these is in place.
float open_shutter = 0.0f;
struct Shutter {
    explicit Shutter(float frames) { open_shutter = frames; }
    ~Shutter() { open_shutter = 0.0f; }
    static void set(render::RenderSettings& s) {
        s.shutter = open_shutter;
        s.fps = 24.0f;
        if (open_shutter > 0.0f) s.time = 0.5f;
    }
};

render::RenderResult picture(const Scene& scene, render::RenderDevice device, int samples) {
    render::RenderSettings s;
    Shutter::set(s);
    s.width = 64;
    s.height = 48;
    s.samples = samples;
    s.denoise = false;
    s.adaptive = false;
    s.max_seconds = 600.0;
    s.device = device;
    return render::render(scene, s);
}

// Mean brightness of 8 x 8 blocks, in 0-255 levels (sRGB as shown).
std::vector<double> blocks(const render::RenderResult& r) {
    std::vector<double> out;
    for (int by = 0; by < r.height / 8; ++by) {
        for (int bx = 0; bx < r.width / 8; ++bx) {
            double sum = 0.0;
            for (int y = by * 8; y < by * 8 + 8; ++y) {
                for (int x = bx * 8; x < bx * 8 + 8; ++x) {
                    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(r.width) + static_cast<std::size_t>(x)) * 3;
                    sum += (r.rgb[i] + r.rgb[i + 1] + r.rgb[i + 2]) / 3.0;
                }
            }
            out.push_back(sum / 64.0);
        }
    }
    return out;
}

// Renders on both and compares; returns false when there is no card to compare with.
bool same_picture(const Scene& scene, const char* what, int samples = 256) {
    const render::RenderResult gpu = picture(scene, render::RenderDevice::Gpu, samples);
    if (gpu.device == "cpu") {
        std::printf("  %s: no GPU (%s)\n", what, gpu.gpu_note.c_str());
        std::fflush(stdout);
        return false;
    }
    const render::RenderResult cpu = picture(scene, render::RenderDevice::Cpu, samples);
    CHECK(cpu.device == "cpu" && gpu.gpu_note.empty());
    const std::vector<double> a = blocks(cpu), b = blocks(gpu);
    double mean_a = 0.0, mean_b = 0.0, worst = 0.0, total = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        mean_a += a[i] / static_cast<double>(a.size());
        mean_b += b[i] / static_cast<double>(b.size());
        worst = std::max(worst, std::abs(a[i] - b[i]));
        total += std::abs(a[i] - b[i]) / static_cast<double>(a.size());
    }
    std::printf("  %s: cpu %.2f, gpu %.2f levels; blocks %.2f apart on average, %.2f at most (cpu %.1f s, gpu %.1f s on %s)\n", what, mean_a,
                mean_b, total, worst, cpu.seconds, gpu.seconds, gpu.device.c_str());
    std::fflush(stdout);
    CHECK(std::abs(mean_a - mean_b) < 1.0);
    CHECK(total < 1.5);
    CHECK(worst < 6.0);
    return true;
}

// An environment variable's value ("" when it is not set).
std::string environment(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) return "";
    std::string text(value);
    std::free(value);
    return text;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
}

bool gpu_required() {
    const std::string v = environment("SHAPEWORD_REQUIRE_GPU");
    return !v.empty() && v != "0";
}

void test_same_picture() {
    test::context = "the GPU gives the CPU's picture";
    const std::vector<std::string> devices = render::gpu_devices();
    for (const std::string& d : devices) std::printf("  Vulkan device: %s\n", d.c_str());
    std::fflush(stdout);
    if (devices.empty()) {
        std::printf("  no Vulkan device: the GPU comparisons are skipped\n");
        CHECK(!gpu_required());
        return;
    }

    {
        // The default scene's light (studio and sun) on a plain box.
        CommandProcessor plain;
        run(plain, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
        run(plain, "create_camera", {{"name", "Cam"}, {"location", {3, -4, 2.5}}, {"look_at", {0, 0, 0}}, {"active", true}});
        if (!same_picture(plain.scene(), "a box in the default light")) {
            CHECK(!gpu_required());
            return;
        }
    }

    {
        // Nothing but the sky.
        CommandProcessor empty;
        run(empty, "create_camera", {{"name", "Cam"}, {"location", {0, -4, 1}}, {"look_at", {0, 0, 1.5}}, {"active", true}});
        run(empty, "set_environment", {{"show_sky", true}});
        same_picture(empty.scene(), "an empty scene", 16);
    }

    {
        // Every pattern, with relief, on objects turned, stretched and parented, so the box projection,
        // its blend over curves and the bump all go through the frames the GPU rebuilds from world space.
        CommandProcessor q;
        run(q, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
        run(q, "set_material", {{"names", {"Floor"}}, {"pattern", "checker"}, {"pattern_color", "#202020"}, {"pattern_scale", 1.5}, {"bump", 0.004}});
        run(q, "create_primitive", {{"shape", "plane"}, {"name", "Wall"}, {"size", 6}, {"location", {0, 2, 2}}, {"rotation", {90, 0, 0}}});
        run(q, "set_material", {{"names", {"Wall"}}, {"pattern", "bricks"}, {"color", "#a04030"}, {"pattern_color", "#d0c8b8"}, {"pattern_scale", 0.8}, {"bump", 0.006}});
        run(q, "create_primitive", {{"shape", "cube"}, {"name", "Bench"}, {"location", {-1.2, 0.5, 0.3}}, {"rotation", {0, 0, 25}}});
        run(q, "set_transform", {{"name", "Bench"}, {"scale", {1.6, 0.5, 0.6}}});
        run(q, "set_material", {{"names", {"Bench"}}, {"pattern", "wood"}, {"color", "#b08050"}, {"pattern_color", "#603010"}, {"bump", 0.003}});
        run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Stone"}, {"radius", 0.5}, {"location", {0.9, 0.2, 0.5}}});
        run(q, "set_material", {{"names", {"Stone"}}, {"pattern", "marble"}, {"color", "#f0f0e8"}, {"pattern_color", "#404850"}, {"pattern_scale", 0.6}, {"bump", 0.002}});
        run(q, "create_primitive", {{"shape", "cylinder"}, {"name", "Post"}, {"radius", 0.2}, {"depth", 1.2}, {"location", {0.2, 1.0, 0.6}}, {"rotation", {0, 20, 0}}});
        run(q, "set_material", {{"names", {"Post"}}, {"pattern", "tiles"}, {"color", "#3070b0"}, {"pattern_color", "#e8e8e8"}, {"pattern_scale", 0.3}, {"bump", 0.004}});
        run(q, "create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"size", 0.4}, {"location", {0.6, -0.4, 0}}, {"rotation", {10, 30, 40}}});
        run(q, "set_material", {{"names", {"Block"}}, {"pattern", "stripes"}, {"pattern_color", "#c0a020"}, {"pattern_scale", 0.2}});
        run(q, "set_parent", {{"names", {"Block"}}, {"parent", "Bench"}});
        run(q, "create_primitive", {{"shape", "cube"}, {"name", "Crate"}, {"size", 0.5}, {"location", {-0.4, -0.9, 0.25}}});
        run(q, "set_transform", {{"name", "Crate"}, {"scale", {1, 2, 0.7}}});
        run(q, "set_material", {{"names", {"Crate"}}, {"pattern", "noise"}, {"color", "#80a060"}, {"pattern_color", "#304020"}, {"pattern_scale", 0.4}});
        // Solid wood: a chair, whose grain turns with each of its parts, and boards on something broad.
        run(q, "create_furniture", {{"kind", "chair"}, {"name", "Chair"}, {"material", "oak"}, {"location", {1.7, 0.6, 0}}, {"rotation", {0, 0, 30}}});
        run(q, "create_primitive", {{"shape", "box"}, {"name", "Deck"}, {"dimensions", {1.6, 1.4, 0.05}}, {"location", {-2.2, -0.8, 0.03}}, {"material", "pine"}});
        run(q, "create_primitive", {{"shape", "box"}, {"name", "Lawn"}, {"dimensions", {1.6, 1.4, 0.05}}, {"location", {2.4, -0.8, 0.03}}, {"material", "grass"}});
        run(q, "create_camera", {{"name", "Cam"}, {"location", {0.5, -4, 1.8}}, {"look_at", {0, 0.5, 0.5}}, {"active", true}});
        if (!same_picture(q.scene(), "every pattern, with relief")) {
            CHECK(!gpu_required());
            return;
        }
    }

    // A room: matte walls (one red, one green), a rough metal ball, a glass ball, a glowing panel,
    // an area lamp, a point lamp and a spot, in the studio.
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 4}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Back"}, {"size", 4}, {"location", {0, 2, 2}}, {"rotation", {90, 0, 0}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Left"}, {"size", 4}, {"location", {-2, 0, 2}}, {"rotation", {0, 90, 0}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Right"}, {"size", 4}, {"location", {2, 0, 2}}, {"rotation", {0, -90, 0}}});
    run(p, "set_material", {{"names", {"Left"}}, {"color", "#c03020"}, {"roughness", 0.8}});
    run(p, "set_material", {{"names", {"Right"}}, {"color", "#30a040"}, {"roughness", 0.8}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Metal"}, {"radius", 0.5}, {"location", {-0.7, 0.3, 0.5}}});
    run(p, "set_material", {{"names", {"Metal"}}, {"color", "#e0c080"}, {"metallic", 1}, {"roughness", 0.3}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Glass"}, {"radius", 0.45}, {"location", {0.8, -0.3, 0.45}}});
    run(p, "set_material", {{"names", {"Glass"}}, {"material", "glass"}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Panel"}, {"size", 0.4}, {"location", {0, 1.8, 1.6}}});
    run(p, "set_material", {{"names", {"Panel"}}, {"emission", "#ffd0a0"}, {"emission_strength", 4}});
    run(p, "create_light", {{"name", "Soft"}, {"type", "area"}, {"location", {0, 0, 3.9}}, {"size", 1.0}, {"power", 300}});
    run(p, "create_light", {{"name", "Bulb"}, {"type", "point"}, {"location", {1.2, 0.8, 2.5}}, {"power", 60}});
    run(p, "create_light", {{"name", "Spot"}, {"type", "spot"}, {"location", {-1.5, -1.5, 3}}, {"rotation", {40, 0, -45}}, {"power", 200}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -5, 2}}, {"look_at", {0, 0, 1}}, {"active", true}});
    run(p, "set_environment", {{"sun_strength", 0}});
    if (!same_picture(p.scene(), "room with lamps, glass and metal")) {
        CHECK(!gpu_required());
        return;
    }

    if (!environment("SHAPEWORD_GPU_BENCH").empty()) {
        for (const int size : {320, 640, 1024}) {
            render::RenderSettings s;
            s.width = size;
            s.height = size * 3 / 4;
            s.samples = 64;
            s.max_seconds = 600.0;
            s.adaptive = false;
            double seconds[2];
            for (int k = 0; k < 2; ++k) {
                s.device = k == 0 ? render::RenderDevice::Cpu : render::RenderDevice::Gpu;
                seconds[k] = render::render(p.scene(), s).seconds;
            }
            std::printf("  room %dx%d, 64 samples: cpu %.2f s, gpu %.2f s\n", s.width, s.height, seconds[0], seconds[1]);
            std::fflush(stdout);
        }
    }

    // Outdoors: the daylight sky (sampled by its brightness) and the sun, with depth of field.
    run(p, "delete_objects", {{"names", {"Back", "Left", "Right", "Soft", "Bulb", "Spot", "Panel"}}});
    run(p, "set_environment", {{"sky", "sky"}, {"sun_strength", 3}, {"sun_direction", {0.4, -0.3, 0.8}}});
    run(p, "set_camera", {{"name", "Cam"}, {"fstop", 1.4}, {"focus_on", "Metal"}});
    same_picture(p.scene(), "daylight sky with depth of field");
}

// A wall of things, each in its own square cell of the picture (`cell` pixels, border included),
// compared pixel by pixel: there is next to no grain in what they show, so one that differs is named.
void same_cells(const Scene& scene, const std::vector<std::string>& names, int columns, int cell, int samples, const char* what, int max_bounces = render::RenderSettings{}.max_bounces) {
    render::RenderSettings s;
    Shutter::set(s);
    s.width = columns * cell;
    s.height = (static_cast<int>(names.size()) + columns - 1) / columns * cell;
    s.samples = samples;
    s.max_bounces = max_bounces;
    s.denoise = false;
    s.adaptive = false;
    s.max_seconds = 600.0;
    const render::RenderResult cpu = render::render(scene, s);
    s.device = render::RenderDevice::Gpu;
    const render::RenderResult gpu = render::render(scene, s);
    if (gpu.device == "cpu") {
        std::printf("  %s: no GPU (%s)\n", what, gpu.gpu_note.c_str());
        CHECK(!gpu_required());
        return;
    }
    double worst = 0.0;
    std::string worst_name;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const int left = static_cast<int>(i % columns) * cell, top = static_cast<int>(i / columns) * cell;
        double apart = 0.0;
        int low = 255, high = 0;
        for (int y = top + 2; y < top + cell - 2; ++y) {
            for (int x = left + 2; x < left + cell - 2; ++x) {
                for (int k = 0; k < 3; ++k) {
                    const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(s.width) + static_cast<std::size_t>(x)) * 3 + static_cast<std::size_t>(k);
                    apart += std::abs(static_cast<int>(cpu.rgb[at]) - static_cast<int>(gpu.rgb[at])) / (3.0 * (cell - 4) * (cell - 4));
                    low = std::min(low, static_cast<int>(cpu.rgb[at]));
                    high = std::max(high, static_cast<int>(cpu.rgb[at]));
                }
            }
        }
        if (apart > worst) {
            worst = apart;
            worst_name = names[i];
        }
        if (apart >= 0.25 || high - low < 5) std::printf("    %s: %.2f levels apart, showing %d to %d\n", names[i].c_str(), apart, low, high);
        CHECK(apart < 0.25);
        CHECK(high - low >= 5);  // the patch shows something to compare
    }
    std::printf("  %zu %s: %.3f levels apart per pixel at most (%s; cpu %.1f s, gpu %.1f s)\n", names.size(), what, worst, worst_name.c_str(), cpu.seconds, gpu.seconds);
    std::fflush(stdout);
}

// Every node, mode and operation, each on a patch of its own that glows with the node's value in the
// dark: no light noise, so a node that differs shows up at once, by name.
void test_every_node() {
    test::context = "every node gives the CPU's values on the GPU";
    if (render::gpu_devices().empty()) return;  // reported by test_same_picture

    struct Patch {
        std::string name;
        json node;
        std::string output;  // "" for the first
        double low = -1.0, high = 1.5;  // the values shown from black to white
    };
    std::vector<Patch> patches;
    const auto add = [&](const std::string& name, json node, const std::string& output = "") { patches.push_back({name, std::move(node), output}); };
    // `p` (the coordinates, about -1..1) and `q` (0..1 and varied) feed the nodes.
    add("noise", {{"type", "noise"}, {"vector", "p"}, {"scale", 2}, {"detail", 2.5}, {"seed", 3}});
    add("noise color", {{"type", "noise"}, {"vector", "p"}, {"scale", 3}, {"distortion", 0.7}, {"roughness", 0.7}}, "color");
    for (const char* feature : {"f1", "f2", "edge"}) add(std::string("voronoi ") + feature, {{"type", "voronoi"}, {"vector", "p"}, {"scale", 2}, {"feature", feature}, {"seed", 5}});
    add("voronoi color", {{"type", "voronoi"}, {"vector", "p"}, {"scale", 2}, {"randomness", 0.6}}, "color");
    for (const char* kind : {"bands", "rings"}) {
        for (const char* profile : {"sine", "saw", "triangle"}) {
            add(std::string("wave ") + kind + " " + profile, {{"type", "wave"}, {"vector", "p"}, {"scale", 1.5}, {"distortion", 0.4}, {"kind", kind}, {"profile", profile}, {"axis", "diagonal"}});
        }
    }
    for (const char* kind : {"linear", "quadratic", "easing", "diagonal", "spherical", "radial"}) add(std::string("gradient ") + kind, {{"type", "gradient"}, {"vector", "p"}, {"kind", kind}, {"axis", "x"}});
    add("checker", {{"type", "checker"}, {"vector", "p"}, {"scale", 2.3}, {"color1", "#ff8020"}, {"color2", "#103060"}});
    for (const char* pattern : {"bricks", "tiles", "wood", "timber", "grass", "marble", "noise", "checker", "stripes"}) {
        add(std::string("pattern ") + pattern, {{"type", "pattern"}, {"vector", "p"}, {"scale", 0.7}, {"pattern", pattern}, {"color1", "#c06040"}, {"color2", "#40a0c0"}});
        add(std::string("pattern height ") + pattern, {{"type", "pattern"}, {"vector", "p"}, {"scale", 0.7}, {"pattern", pattern}}, "height");
        if (std::string(pattern) == "timber") patches.back().low = 0.8, patches.back().high = 1.1;  // its grain is shallow
    }
    for (const char* interpolation : {"linear", "constant", "ease"}) {
        add(std::string("color_ramp ") + interpolation, {{"type", "color_ramp"}, {"fac", "q.y"}, {"interpolation", interpolation}, {"stops", {{0.2, "#ff2000"}, {0.45, "#20ff80"}, {0.8, "#2040ff"}}}});
    }
    for (const char* blend : {"mix", "multiply", "add", "subtract", "screen", "overlay", "darken", "lighten", "difference", "divide"}) {
        add(std::string("mix ") + blend, {{"type", "mix"}, {"blend", blend}, {"fac", 0.7}, {"a", "v"}, {"b", "w"}, {"clamp", true}});
    }
    for (const char* operation : {"add", "subtract", "multiply", "divide", "multiply_add", "power", "logarithm", "sqrt", "absolute", "minimum", "maximum", "less_than",
                                  "greater_than", "sign", "round", "floor", "ceil", "fraction", "modulo", "snap", "sine", "cosine", "smoothstep", "dot", "cross",
                                  "length", "distance", "normalize"}) {
        // a runs below zero too; the result is brought into 0..1 so that every part of it shows.
        add(std::string("math ") + operation, {{"type", "math"}, {"operation", operation}, {"a", "p"}, {"b", {0.37, 0.61, 0.83}}, {"c", {0.9, 0.2, 0.5}}});
    }
    for (const char* kind : {"linear", "stepped", "smoothstep", "smootherstep"}) {
        add(std::string("map_range ") + kind, {{"type", "map_range"}, {"kind", kind}, {"value", "p"}, {"from_min", -0.8}, {"from_max", 0.7}, {"to_min", 0.9}, {"to_max", 0.1}, {"steps", 3}, {"clamp", true}});
    }
    add("separate", {{"type", "separate"}, {"vector", "p"}}, "y");
    add("combine", {{"type", "combine"}, {"x", "q.x"}, {"y", 0.4}, {"z", "q.y"}});
    add("hsv", {{"type", "hsv"}, {"color", "v"}, {"hue", 0.7}, {"saturation", 1.4}, {"value", 0.8}, {"fac", 0.9}});
    add("invert", {{"type", "invert"}, {"color", "v"}, {"fac", 0.8}});
    add("mapping", {{"type", "mapping"}, {"vector", "p"}, {"location", {0.1, 0.2, 0.3}}, {"rotation", {20, 35, 50}}, {"scale", {1, 0.6, 1.4}}});

    constexpr int kColumns = 12;
    const int rows = (static_cast<int>(patches.size()) + kColumns - 1) / kColumns;
    CommandProcessor p;
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"background", "#000000"}});
    for (std::size_t i = 0; i < patches.size(); ++i) {
        const Patch& patch = patches[i];
        const double x = static_cast<double>(i % kColumns) - 0.5 * (kColumns - 1), y = 0.5 * (rows - 1) - static_cast<double>(i / kColumns);
        const std::string name = "Patch" + std::to_string(i);
        run(p, "create_primitive", {{"shape", "plane"}, {"name", name}, {"size", 0.9}, {"location", {x, y, 0}}});
        json nodes = {{"at", {{"type", "coordinates"}}},
                      {"p", {{"type", "mapping"}, {"vector", "at.object"}, {"location", {0.03, 0.05, 0.21}}, {"scale", {2.1, 2.1, 1}}}},
                      {"half", {{"type", "map_range"}, {"value", "p"}, {"from_min", -1}, {"from_max", 1}}},
                      {"q", {{"type", "separate"}, {"vector", "half"}}},
                      {"v", {{"type", "voronoi"}, {"vector", "p"}, {"scale", 2}, {"seed", 11}}},
                      {"w0", {{"type", "voronoi"}, {"vector", "p"}, {"scale", 1.7}, {"seed", 12}}},
                      {"node", patch.node},
                      {"shown", {{"type", "map_range"}, {"value", patch.output.empty() ? std::string("node") : "node." + patch.output}, {"from_min", patch.low}, {"from_max", patch.high}, {"clamp", true}}}};
        // v and w stand for the cells' colors.
        for (auto& [key, value] : nodes["node"].items()) {
            if (value == "v") value = "v.color";
            if (value == "w") value = "w0.color";
        }
        run(p, "set_material", {{"names", {name}}, {"graph", {{"coordinates", "object"}, {"nodes", nodes}, {"output", {{"base_color", "#000000"}, {"emission", "shown"}, {"emission_strength", 1}}}}}});
    }
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.001, 60}}, {"look_at", {0, 0, 0}}, {"lens", 36.0 * 60.0 / kColumns}, {"active", true}});
    std::vector<std::string> names;
    for (const Patch& patch : patches) names.push_back(patch.name);
    same_cells(p.scene(), names, kColumns, 12, 16, "nodes and modes");
}

// Node materials in the light: every kind of coordinates with relief, on turned, stretched and
// parented objects; one that glows and lights the rest; rough glass; the box projection's grain.
void test_node_materials() {
    test::context = "node materials on the GPU";
    if (render::gpu_devices().empty()) return;
    CommandProcessor p;
    const auto graph = [&](const char* name, const json& g) { run(p, "set_material", {{"names", {name}}, {"graph", g}}); };
    const json stone = {{"n", {{"type", "noise"}, {"scale", 6}, {"detail", 3}}},
                        {"c", {{"type", "color_ramp"}, {"fac", "n"}, {"stops", {{0.35, "#3a2a20"}, {0.65, "#e0d0b0"}}}}},
                        {"rough", {{"type", "map_range"}, {"value", "n"}, {"to_min", 0.2}, {"to_max", 0.9}}}};
    const json stone_out = {{"base_color", "c"}, {"roughness", "rough"}, {"bump", "n"}, {"bump_depth", 0.02}};
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    graph("Floor", {{"coordinates", "world"}, {"nodes", stone}, {"output", stone_out}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Wall"}, {"size", 6}, {"location", {0, 2, 2}}, {"rotation", {90, 0, 0}}});
    graph("Wall", run(p, "get_material", {{"material", "brick"}}).data["graph"]);
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Bench"}, {"size", 1}, {"location", {-1.3, 0.6, 0.4}}, {"rotation", {0, 0, 25}}});
    run(p, "set_transform", {{"name", "Bench"}, {"scale", {1.6, 0.5, 0.8}}});
    graph("Bench", {{"coordinates", "box"}, {"scale", 0.6}, {"nodes", {{"w", {{"type", "pattern"}, {"pattern", "wood"}, {"color1", "#b08050"}, {"color2", "#402010"}}}}}, {"output", {{"base_color", "w"}, {"roughness", 0.4}, {"bump", "w.height"}, {"bump_depth", 0.004}}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Rock"}, {"radius", 0.45}, {"location", {0.7, 0.4, 0.45}}, {"rotation", {30, 20, 10}}});
    run(p, "set_transform", {{"name", "Rock"}, {"scale", {1.2, 0.8, 1}}});
    graph("Rock", {{"coordinates", "object"}, {"nodes", stone}, {"output", stone_out}});
    run(p, "set_parent", {{"names", {"Rock"}}, {"parent", "Bench"}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Globe"}, {"radius", 0.35}, {"location", {-0.3, -0.7, 0.35}}});
    run(p, "add_modifier", {{"name", "Globe"}, {"type", "uv_project"}, {"projection", "sphere"}});
    graph("Globe", {{"coordinates", "uv"},
                    {"nodes", {{"c", {{"type", "checker"}, {"scale", 8}, {"color1", "#d03020"}, {"color2", "#f0f0e0"}}}, {"w", {{"type", "wave"}, {"scale", 6}, {"axis", "y"}}}, {"m", {{"type", "math"}, {"operation", "greater_than"}, {"a", "w"}, {"b", 0.5}}}}},
                    {"output", {{"base_color", "c"}, {"metallic", "m"}, {"roughness", 0.35}, {"bump", "w"}, {"bump_depth", 0.01}}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Sign"}, {"size", 0.5}, {"location", {1.6, 0.9, 1.2}}});
    graph("Sign", {{"coordinates", "object"}, {"nodes", {{"g", {{"type", "checker"}, {"scale", 5}, {"color1", "#ffb040"}, {"color2", "#000000"}}}}}, {"output", {{"base_color", "#202020"}, {"emission", "g"}, {"emission_strength", 6}}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Frosted"}, {"radius", 0.3}, {"location", {0.9, -0.8, 0.3}}});
    graph("Frosted", {{"coordinates", "object"}, {"nodes", {{"n", {{"type", "voronoi"}, {"scale", 5}}}}}, {"output", {{"base_color", "#e0f0ff"}, {"transmission", 1}, {"roughness", "n"}}}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0.3, -4, 1.9}}, {"look_at", {0.1, 0.3, 0.6}}, {"active", true}});
    if (!same_picture(p.scene(), "node materials in the light")) CHECK(!gpu_required());
    // By the glowing one alone.
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}});
    same_picture(p.scene(), "lit by a glowing node material");
}

// A PNG with something different everywhere: soft color blobs (`kind` 0), a normal map of bumps (1),
// roughness in green and metallic in blue (2), or the blobs with holes and soft, half-clear parts (3).
std::string picture_file(const char* name, int width, int height, int kind) {
    std::vector<std::uint8_t> rgba;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const double u = (x + 0.5) / width, v = (y + 0.5) / height;
            double c[3] = {0.5 + 0.5 * std::sin(9.0 * u + 4.0 * v), 0.5 + 0.5 * std::sin(13.0 * v - 3.0 * u), 0.5 + 0.5 * std::sin(17.0 * u * v + 1.0)};
            if (kind == 1) {
                const double nx = 0.6 * std::sin(12.0 * u), ny = 0.6 * std::cos(10.0 * v);
                c[0] = 0.5 + 0.5 * nx;
                c[1] = 0.5 + 0.5 * ny;
                c[2] = 0.5 + 0.5 * std::sqrt(1.0 - nx * nx - ny * ny);
            }
            for (const double value : c) rgba.push_back(static_cast<std::uint8_t>(std::lround(255.0 * value)));
            const double alpha = kind == 3 ? std::clamp(0.5 + 0.9 * std::sin(11.0 * u + 1.0) * std::cos(9.0 * v), 0.0, 1.0) : 1.0;
            rgba.push_back(static_cast<std::uint8_t>(std::lround(255.0 * alpha)));
        }
    }
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "shapeword_tests_p63";
    std::filesystem::create_directories(folder);
    const std::vector<std::uint8_t> png = io::encode_png_rgba(width, height, rgba.data());
    std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return (folder / name).string();
}

// Pictures and texture maps: first every way of laying them on, each on blocks of its own in the
// dark (glowing) or by the sun alone, then all together in a lit scene.
void test_pictures() {
    test::context = "pictures and texture maps on the GPU";
    if (render::gpu_devices().empty()) return;
    const std::string color = picture_file("color.png", 40, 24, 0), bumps = picture_file("bumps.png", 32, 32, 1), numbers = picture_file("numbers.png", 16, 20, 2);

    constexpr int kColumns = 8;
    CommandProcessor p;
    std::vector<std::string> names;
    // Two blocks for each: turned so that between them all six sides show, one of them stretched.
    const auto add = [&](const std::string& what, const json& material, const json& uvs = json(), const json& second = json()) {
        for (int turn = 0; turn < 2; ++turn) {
            const std::size_t i = names.size();
            const std::string name = "Block" + std::to_string(i);
            names.push_back(what + (turn == 0 ? "" : " from behind"));
            run(p, "create_primitive", {{"shape", "cube"}, {"name", name}, {"size", 0.5}, {"location", {static_cast<double>(i % kColumns) - 0.5 * (kColumns - 1), -static_cast<double>(i / kColumns), 0}},
                                        {"rotation", turn == 0 ? json({40, 0, 35}) : json({215, 10, 50})}});
            if (turn == 1) run(p, "set_transform", {{"name", name}, {"scale", {1.2, 0.8, 1}}});
            json given = material;
            given["names"] = json::array({name});
            run(p, "set_material", given);
            // The projection switches the mapping to uv.
            for (json modifier : {uvs, second}) {
                if (modifier.is_null()) continue;
                modifier["name"] = name;
                modifier["type"] = "uv_project";
                run(p, "add_modifier", modifier);
            }
        }
    };
    const json tiled = {{"projection", "box"}, {"tile_size", 0.3}};
    const auto each_layout = [&](const std::string& what, const json& material) {
        const auto with = [&](json extra) {
            extra.update(material);
            return extra;
        };
        add(what + " tiled", with({{"image_mapping", "tile"}, {"image_scale", 0.35}}));
        add(what + " fitted", with({{"image_mapping", "fit"}}));
        for (const char* wrap : {"repeat", "clamp", "mirror"}) add(what + " on uvs, " + wrap, with({{"image_mapping", "uv"}, {"image_wrap", wrap}}), tiled);
        json maps = json::array();
        for (const char* map : {"image", "normal", "roughness", "metallic", "emission"}) maps.push_back(map);
        add(what + " on the second uvs", with({{"image_mapping", "uv"}, {"second_uv", maps}}), tiled, {{"projection", "sphere"}, {"uv_set", 2}});
    };
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, 0, 80}}, {"look_at", {0, 0.0001, 0}}, {"lens", 36.0 * 80.0 / kColumns}, {"active", true}});
    const auto wall = [&](const char* what, int samples) {
        // The rows centered in the picture.
        const double middle = -0.5 * (static_cast<double>((names.size() + kColumns - 1) / kColumns) - 1.0);
        run(p, "set_transform", {{"name", "Cam"}, {"location", {0, middle, 80}}});
        same_cells(p.scene(), names, kColumns, 24, samples, what);
    };
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"background", "#000000"}});
    each_layout("glow", {{"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 1}, {"emission_map", color}});
    wall("glowing pictures", 16);

    // By the sun alone: the color, the relief, and roughness and metallic, whose highlights show them.
    run(p, "set_environment", {{"sun_strength", 4}, {"sun_direction", {0.3, 0.2, 0.9}}});
    std::vector<std::string> all;
    for (std::size_t i = 0; i < names.size(); ++i) all.push_back("Block" + std::to_string(i));
    run(p, "delete_objects", {{"names", all}});
    names.clear();
    each_layout("color", {{"image", color}, {"roughness", 1}});
    each_layout("normal map", {{"color", "#c0c0c0"}, {"roughness", 1}, {"normal_map", bumps}, {"normal_strength", 1.3}});
    each_layout("roughness and metallic", {{"color", "#e0c080"}, {"roughness", 1}, {"metallic", 1}, {"roughness_map", numbers}, {"metallic_map", numbers}});
    wall("sunlit pictures", 64);

    // All together, in the studio's light: a globe with smooth tangents, a node material with maps, a
    // picture on glass, and a screen that lights the rest.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    run(q, "set_material", {{"names", {"Floor"}}, {"image", color}, {"image_scale", 0.8}, {"normal_map", bumps}, {"roughness", 0.5}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Globe"}, {"radius", 0.5}, {"location", {-0.7, 0, 0.5}}, {"rotation", {20, 10, 40}}});
    run(q, "set_material", {{"names", {"Globe"}}, {"image", color}, {"normal_map", bumps}, {"roughness_map", numbers}, {"metallic_map", numbers}, {"roughness", 0.8}, {"metallic", 1}});
    run(q, "add_modifier", {{"name", "Globe"}, {"type", "uv_project"}, {"projection", "sphere"}});
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Screen"}, {"size", 1}, {"location", {0.6, 1.2, 0.6}}, {"rotation", {0, 0, 20}}});
    run(q, "set_material", {{"names", {"Screen"}}, {"color", "#101010"}, {"emission", "#ffffff"}, {"emission_strength", 5}, {"emission_map", color}, {"image_mapping", "fit"}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Glass"}, {"radius", 0.35}, {"location", {0.7, -0.4, 0.35}}});
    run(q, "set_material", {{"names", {"Glass"}}, {"material", "glass"}});
    run(q, "set_material", {{"names", {"Glass"}}, {"image", color}, {"image_mapping", "fit"}});
    run(q, "create_camera", {{"name", "Cam"}, {"location", {0.3, -4, 1.9}}, {"look_at", {0, 0.3, 0.5}}, {"active", true}});
    if (!same_picture(q.scene(), "pictures and maps in the light")) CHECK(!gpu_required());
    run(q, "set_environment", {{"sun_strength", 0}, {"ambient", 0}});
    same_picture(q.scene(), "lit by a glowing picture");
}

// See-through (blend) and cut-out (mask) surfaces: by opacity, a picture's alpha and a node
// material's, first glowing in the dark (what the camera sees through them), then over a sunlit
// floor (what their shadows let through), then all together in the light.
void test_see_through() {
    test::context = "see-through and cut-out surfaces on the GPU";
    if (render::gpu_devices().empty()) return;
    const std::string leaf = picture_file("leaf.png", 40, 24, 3), color = picture_file("color.png", 40, 24, 0);

    struct Look {
        std::string name;
        json material;
        std::vector<json> uvs;
    };
    std::vector<Look> looks;
    const json tiled = {{"projection", "box"}, {"tile_size", 0.3}}, round = {{"projection", "sphere"}, {"uv_set", 2}};
    for (const char* mode : {"mask", "blend"}) {
        const std::string m = std::string(mode) + " ";
        const auto by_picture = [&](const std::string& name, json material, std::vector<json> uvs = {}) {
            material["image"] = leaf;
            material["alpha_mode"] = mode;
            looks.push_back({m + name, std::move(material), std::move(uvs)});
        };
        by_picture("tiled", {{"image_mapping", "tile"}, {"image_scale", 0.35}});
        by_picture("fitted", {{"image_mapping", "fit"}, {"alpha_cutoff", 0.2}});
        for (const char* wrap : {"repeat", "clamp", "mirror"}) by_picture(std::string("on uvs, ") + wrap, {{"image_mapping", "uv"}, {"image_wrap", wrap}}, {tiled});
        by_picture("on the second uvs", {{"image_mapping", "uv"}, {"second_uv", json::array({"image"})}}, {tiled, round});
        by_picture("with opacity", {{"image_mapping", "fit"}, {"opacity", 0.7}});
        for (const char* coordinates : {"box", "object", "world", "uv"}) {
            const json graph = {{"coordinates", coordinates},
                                {"alpha_mode", mode},
                                {"nodes", {{"n", {{"type", "noise"}, {"scale", 5}, {"detail", 1}}}, {"a", {{"type", "map_range"}, {"value", "n"}, {"from_min", 0.35}, {"from_max", 0.65}, {"clamp", true}}}}},
                                {"output", {{"alpha", "a"}, {"alpha_cutoff", 0.6}}}};
            looks.push_back({m + "by a graph, " + coordinates, {{"graph", graph}}, {tiled}});
        }
        // A node material without an alpha of its own, over a picture with one.
        by_picture("picture under a graph", {{"image_mapping", "fit"}, {"graph", {{"nodes", {{"n", {{"type", "noise"}}}}}, {"output", {{"roughness", "n"}}}}}});
    }
    looks.push_back({"blend by opacity", {{"opacity", 0.35}}, {}});

    constexpr int kColumns = 8;
    const int rows = (static_cast<int>(looks.size()) + kColumns - 1) / kColumns;
    std::vector<std::string> names;
    for (const Look& look : looks) names.push_back(look.name);
    for (const bool shadows : {false, true}) {
        CommandProcessor p;
        run(p, "set_environment", {{"sun_strength", shadows ? 5 : 0}, {"sun_direction", {0.75, 0.3, 0.6}}, {"ambient", 0}, {"background", "#000000"}});
        if (shadows) {
            run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}, {"location", {0, 0, -0.35}}});
            run(p, "set_material", {{"names", {"Floor"}}, {"color", "#c0c0c0"}, {"roughness", 1}});
        }
        for (std::size_t i = 0; i < looks.size(); ++i) {
            const Look& look = looks[i];
            const std::string name = "Thing" + std::to_string(i);
            const double x = static_cast<double>(i % kColumns) - 0.5 * (kColumns - 1), y = 0.5 * (rows - 1) - static_cast<double>(i / kColumns);
            // Hollow blocks: the far sides show through the near ones. Smaller where the shadow needs room.
            run(p, "create_primitive", {{"shape", "cube"}, {"name", name}, {"size", shadows ? 0.34 : 0.5}, {"location", {x + (shadows ? 0.15 : 0.0), y, 0}}, {"rotation", {40, 0, 35}}});
            json material = {{"names", {name}}, {"color", "#000000"}, {"roughness", 1}};
            if (!shadows) material.update({{"emission", "#ffffff"}, {"emission_strength", 0.8}, {"emission_map", color}});
            material.update(look.material);
            run(p, "set_material", material);
            for (json modifier : look.uvs) {
                modifier["name"] = name;
                modifier["type"] = "uv_project";
                run(p, "add_modifier", modifier);
            }
        }
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.0001, 80}}, {"look_at", {0, 0, 0}}, {"lens", 36.0 * 80.0 / kColumns}, {"active", true}});
        // Without bounces: those meet blend surfaces by a chance of their own, which is grain.
        same_cells(p.scene(), names, kColumns, 24, 64, shadows ? "shadows of see-through surfaces" : "see-through surfaces", 0);
    }

    // In the studio's light: a bush of overlapping leaf cards that share a mesh, a sheer curtain in
    // front of a metal ball, cut-out node material, glass (one with holes), and eleven thin layers over the floor.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    for (int i = 0; i < 24; ++i) {
        const std::string name = "Leaf" + std::to_string(i);
        const double a = 2.4 * i;
        run(q, "create_primitive", {{"shape", "plane"}, {"name", name}, {"size", 0.6}, {"location", {-1.0 + 0.4 * std::cos(a), 0.3 + 0.4 * std::sin(a), 0.3 + 0.045 * i}}, {"rotation", {25.0 + 9.0 * (i % 7), 15.0 * (i % 5), 47.0 * i}}});
        run(q, "set_material", {{"names", {name}}, {"image", leaf}, {"image_mapping", "fit"}, {"alpha_mode", "mask"}});
    }
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Metal"}, {"radius", 0.4}, {"location", {0.5, 0.6, 0.4}}});
    run(q, "set_material", {{"names", {"Metal"}}, {"color", "#e0c080"}, {"metallic", 1}, {"roughness", 0.3}});
    run(q, "create_primitive", {{"shape", "plane"}, {"name", "Curtain"}, {"size", 1.2}, {"location", {0.6, 0, 0.6}}, {"rotation", {90, 0, 10}}});
    run(q, "set_material", {{"names", {"Curtain"}}, {"color", "#a04050"}, {"opacity", 0.4}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Cage"}, {"radius", 0.35}, {"location", {1.6, 0.3, 0.35}}});
    run(q, "set_material", {{"names", {"Cage"}}, {"graph", {{"coordinates", "object"}, {"alpha_mode", "mask"}, {"nodes", {{"v", {{"type", "voronoi"}, {"scale", 5}, {"feature", "edge"}}}, {"a", {{"type", "math"}, {"operation", "less_than"}, {"a", "v"}, {"b", 0.12}}}}}, {"output", {{"base_color", "#3060a0"}, {"alpha", "a"}}}}}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Glass"}, {"radius", 0.25}, {"location", {0.1, -0.8, 0.25}}});
    run(q, "set_material", {{"names", {"Glass"}}, {"material", "glass"}});
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Vase"}, {"size", 0.4}, {"location", {-0.6, -1.1, 0.2}}, {"rotation", {0, 0, 30}}});
    run(q, "set_material", {{"names", {"Vase"}}, {"material", "glass"}});
    run(q, "set_material", {{"names", {"Vase"}}, {"image", leaf}, {"image_mapping", "fit"}, {"alpha_mode", "blend"}});
    for (int i = 0; i < 11; ++i) {
        const std::string name = "Layer" + std::to_string(i);
        run(q, "create_primitive", {{"shape", "plane"}, {"name", name}, {"size", 0.6}, {"location", {1.2, -0.8, 0.1 + 0.05 * i}}});
        run(q, "set_material", {{"names", {name}}, {"color", "#40a060"}, {"opacity", 0.1}});
    }
    run(q, "create_light", {{"name", "Soft"}, {"type", "area"}, {"location", {-1, -2, 3}}, {"look_at", {0, 0, 0}}, {"size", 1.0}, {"power", 150}});
    run(q, "create_camera", {{"name", "Cam"}, {"location", {0.3, -4, 1.9}}, {"look_at", {0.2, 0.2, 0.5}}, {"active", true}});
    if (!same_picture(q.scene(), "leaves, sheer cloth and glass in the light", 512)) CHECK(!gpu_required());
    // Cut-outs alone: no surface dims a shadow, so shadow rays take the short way.
    std::vector<std::string> sheer = {"Curtain", "Glass", "Vase"};
    for (int i = 0; i < 11; ++i) sheer.push_back("Layer" + std::to_string(i));
    run(q, "delete_objects", {{"names", sheer}});
    same_picture(q.scene(), "cut-outs alone");
}

// A glowing surface lights the scene by what is there of it: a tenth of a panel ten times as bright
// gives the light of the whole panel, one cut away entirely gives none. On both renderers.
void test_glowing_holes() {
    test::context = "glowing surfaces with holes";
    const std::string leaf = picture_file("leaf.png", 40, 24, 3);
    CommandProcessor p;
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"background", "#000000"}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    run(p, "set_material", {{"names", {"Floor"}}, {"color", "#808080"}, {"roughness", 1}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Panel"}, {"size", 1}, {"location", {0, 0, 1.5}}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -2.5, 1.2}}, {"look_at", {0, -0.3, 0}}, {"active", true}});  // the floor alone
    const auto light = [&](const json& panel, render::RenderDevice device) {
        json material = {{"names", {"Panel"}}, {"color", "#000000"}, {"emission", "#ffffff"}};
        material.update(panel);
        run(p, "set_material", material);
        double sum = 0.0;
        const std::vector<double> b = blocks(picture(p.scene(), device, 256));
        for (std::size_t i = b.size() / 2; i < b.size(); ++i) sum += b[i] / static_cast<double>(b.size() - b.size() / 2);
        return sum;
    };
    for (const render::RenderDevice device : {render::RenderDevice::Cpu, render::RenderDevice::Gpu}) {
        const double whole = light({{"emission_strength", 1}, {"opacity", 1}, {"alpha_mode", "opaque"}}, device);
        const double tenth = light({{"emission_strength", 10}, {"opacity", 0.1}, {"alpha_mode", "blend"}}, device);
        const double none = light({{"emission_strength", 10}, {"opacity", 0.1}, {"alpha_mode", "mask"}}, device);
        std::printf("  lit by a panel (%s): whole %.2f, a tenth of it ten times as bright %.2f, cut away %.2f levels\n", device == render::RenderDevice::Cpu ? "cpu" : "gpu", whole, tenth, none);
        std::fflush(stdout);
        CHECK(whole > 20.0);
        CHECK(std::abs(whole - tenth) < 1.5);
        CHECK(none < 0.01);
    }
    if (render::gpu_devices().empty()) return;
    // Lit by a glowing picture with holes, then by a node material with holes: the same on both.
    for (const char* mode : {"mask", "blend"}) {
        run(p, "set_material", {{"names", {"Panel"}}, {"emission_strength", 6}, {"opacity", 1}, {"image", leaf}, {"image_mapping", "fit"}, {"alpha_mode", mode}});
        same_picture(p.scene(), (std::string("lit by a glowing picture with holes, ") + mode).c_str());
    }
    run(p, "set_material", {{"names", {"Panel"}}, {"image", "none"}, {"graph", {{"coordinates", "object"}, {"alpha_mode", "mask"},
        {"nodes", {{"c", {{"type", "checker"}, {"scale", 3}, {"color1", "#ffffff"}, {"color2", "#000000"}}}}}, {"output", {{"base_color", "#000000"}, {"alpha", "c"}, {"emission", "#ffc080"}, {"emission_strength", 6}}}}}});
    same_picture(p.scene(), "lit by a glowing node material with holes");
}

// Subsurface scattering: light wandering inside wax, jade and skin. The two renderers draw different
// random numbers on the way, so these are compared as whole pictures with many samples.
void test_subsurface() {
    test::context = "subsurface scattering on the GPU";
    if (render::gpu_devices().empty()) return;
    const std::string color = picture_file("color.png", 40, 24, 0), leaf = picture_file("leaf.png", 40, 24, 3);
    {
        // Colors from near black to near white, short and long ways inside, half and whole: a wall of
        // balls and thin slabs, half of them lit through from behind.
        CommandProcessor p;
        const char* const colors[4] = {"#f0e8d8", "#e04030", "#308050", "#181420"};
        for (int i = 0; i < 12; ++i) {
            const std::string name = "Thing" + std::to_string(i);
            const bool slab = i % 2 == 1;
            run(p, "create_primitive", {{"shape", slab ? "cube" : "uv_sphere"}, {"name", name}, {slab ? "size" : "radius", slab ? 0.8 : 0.42}, {"location", {i % 4 - 1.5, 0, 1 - i / 4}}, {"rotation", {0, 0, 20}}});
            if (slab) run(p, "set_transform", {{"name", name}, {"scale", {1, 0.06, 1}}});
            run(p, "set_material", {{"names", {name}}, {"color", colors[(i + i / 4) % 4]}, {"roughness", i % 3 == 0 ? 0.0 : 0.4}, {"subsurface", i < 8 ? 1.0 : 0.5}, {"subsurface_radius", i < 4 ? 0.02 : i < 8 ? 0.1 : 0.4}});
        }
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -9, 0}}, {"look_at", {0, 0, 0}}, {"lens", 75}, {"active", true}});
        run(p, "set_environment", {{"sun_strength", 4}, {"sun_direction", {0.4, -0.7, 0.5}}});
        if (!same_picture(p.scene(), "subsurface scattering, lit from the front", 1024)) CHECK(!gpu_required());
        run(p, "set_environment", {{"ambient", 0}, {"sun_strength", 8}, {"sun_direction", {0.3, 0.8, 0.4}}});
        same_picture(p.scene(), "subsurface scattering, lit from behind", 1024);
    }
    // With everything else: a candle with its flame inside a wax shell, patterned, pictured and node
    // material wax, cut-out leaves of it, glass and a mirror beside them, a lamp behind.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    run(q, "create_primitive", {{"shape", "cylinder"}, {"name", "Candle"}, {"radius", 0.25}, {"depth", 0.9}, {"location", {-1.1, 0.2, 0.45}}});
    run(q, "set_material", {{"names", {"Candle"}}, {"color", "#f0d8b0"}, {"subsurface", 1}, {"subsurface_radius", 0.08}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Flame"}, {"radius", 0.08}, {"location", {-1.1, 0.2, 1.02}}});
    run(q, "set_material", {{"names", {"Flame"}}, {"emission", "#ffb060"}, {"emission_strength", 60}});
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Soap"}, {"size", 0.5}, {"location", {-0.2, 0.5, 0.25}}, {"rotation", {0, 0, 30}}});
    run(q, "set_material", {{"names", {"Soap"}}, {"pattern", "marble"}, {"color", "#e0f0e0"}, {"pattern_color", "#408060"}, {"pattern_scale", 0.4}, {"subsurface", 0.8}, {"subsurface_radius", 0.05}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Fruit"}, {"radius", 0.3}, {"location", {0.6, 0.4, 0.3}}});
    run(q, "set_material", {{"names", {"Fruit"}}, {"image", color}, {"subsurface", 0.6}, {"subsurface_radius", 0.04}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Jade"}, {"radius", 0.3}, {"location", {1.4, 0.2, 0.3}}});
    run(q, "set_material", {{"names", {"Jade"}}, {"graph", {{"coordinates", "object"}, {"nodes", {{"n", {{"type", "noise"}, {"scale", 6}}}, {"c", {{"type", "color_ramp"}, {"fac", "n"}, {"stops", {{0.3, "#206040"}, {0.7, "#a0e0b0"}}}}}}}, {"output", {{"base_color", "c"}, {"roughness", 0.2}, {"subsurface", 0.9}}}}}});
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Leaf"}, {"size", 0.7}, {"location", {0.4, -0.5, 0.35}}, {"rotation", {0, 0, 15}}});
    run(q, "set_transform", {{"name", "Leaf"}, {"scale", {1, 0.05, 1}}});
    run(q, "set_material", {{"names", {"Leaf"}}, {"image", leaf}, {"image_mapping", "fit"}, {"alpha_mode", "mask"}, {"subsurface", 1}, {"subsurface_radius", 0.05}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Glass"}, {"radius", 0.2}, {"location", {-0.5, -0.7, 0.2}}});
    run(q, "set_material", {{"names", {"Glass"}}, {"material", "glass"}});
    run(q, "create_light", {{"name", "Back"}, {"type", "area"}, {"location", {0.5, 2, 1.5}}, {"look_at", {0.2, 0, 0.3}}, {"size", 0.8}, {"power", 150}});
    run(q, "create_camera", {{"name", "Cam"}, {"location", {0.2, -4, 1.6}}, {"look_at", {0.1, 0.2, 0.4}}, {"active", true}});
    same_picture(q.scene(), "wax, soap, fruit, jade and a leaf in the light", 1024);
}

// Fog and volumes. First dark ones (they only absorb, or glow) in front of a glowing wall: both
// renderers draw the same first random numbers, so these are compared pixel by pixel. Then smoke,
// clouds, beams and liquid in the light, as whole pictures.
void test_media() {
    test::context = "fog and volumes on the GPU";
    if (render::gpu_devices().empty()) return;
    {
        struct Look {
            std::string name;
            json shape, scale, material;
        };
        const json cube = {{"shape", "cube"}, {"size", 0.5}}, ball = {{"shape", "uv_sphere"}, {"radius", 0.35}}, ring = {{"shape", "torus"}, {"major_radius", 0.26}, {"minor_radius", 0.11}};
        const std::vector<Look> looks = {
            {"block", cube, {1, 1, 1}, {{"volume_density", 1.5}}},
            {"ball", ball, {1, 1, 1}, {{"volume_density", 2}}},
            {"ring", ring, {1, 1, 1}, {{"volume_density", 4}}},
            {"mirrored block", cube, {-1.2, 0.8, 1}, {{"volume_density", 1.5}}},
            {"thin haze", ball, {1, 1, 0.5}, {{"volume_density", 0.3}}},
            {"glowing gas", ball, {1, 1, 1}, {{"volume_density", 2}, {"emission", "#ff6020"}, {"emission_strength", 1.5}}},
            {"puffs in a block", cube, {1, 1, 1}, {{"volume_density", 4}, {"volume_noise", 1}, {"volume_noise_size", 0.15}}},
            {"puffs in a mirrored ball", ball, {1.1, -0.9, 1.3}, {{"volume_density", 5}, {"volume_noise", 0.6}, {"volume_noise_size", 0.25}}},
            {"glowing puffs", ring, {1, 1, 1.4}, {{"volume_density", 6}, {"volume_noise", 0.8}, {"volume_noise_size", 0.1}, {"emission", "#40a0ff"}, {"emission_strength", 4}}},
            {"nested", ball, {1, 1, 1}, {{"volume_density", 1}}},  // another inside it, below
        };
        for (const bool fog : {false, true}) {
            CommandProcessor p;
            run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"background", "#000000"}});
            if (fog) run(p, "set_environment", {{"fog", 0.35}, {"fog_color", "#000000"}, {"fog_height", 0.7}});
            run(p, "create_primitive", {{"shape", "plane"}, {"name", "Wall"}, {"size", 12}, {"location", {0, 0, -0.8}}});
            run(p, "set_material", {{"names", {"Wall"}}, {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 0.8}});
            std::vector<std::string> names;
            for (std::size_t i = 0; i < looks.size(); ++i) {
                const std::string name = "Thing" + std::to_string(i);
                names.push_back(looks[i].name + (fog ? " in ground fog" : ""));
                json shape = looks[i].shape;
                shape.update({{"name", name}, {"location", {static_cast<double>(i % 5) - 2.0, 0.5 - static_cast<double>(i / 5), 0}}, {"rotation", {40, 0, 35}}});
                run(p, "create_primitive", shape);
                run(p, "set_transform", {{"name", name}, {"scale", looks[i].scale}});
                json material = {{"names", {name}}, {"color", "#000000"}};
                material.update(looks[i].material);
                run(p, "set_material", material);
            }
            run(p, "create_primitive", {{"shape", "cube"}, {"name", "Core"}, {"size", 0.3}, {"location", {2, -0.5, 0.05}}, {"rotation", {10, 20, 0}}});
            run(p, "set_material", {{"names", {"Core"}}, {"color", "#000000"}, {"volume_density", 5}});
            run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.0001, 80}}, {"look_at", {0, 0, 0}}, {"lens", 36.0 * 80.0 / 5}, {"active", true}});
            same_cells(p.scene(), names, 5, 24, 64, fog ? "dark volumes in ground fog" : "dark volumes", 0);
        }
    }
    {
        // Along and down through ground fog, below the ground too: the forms the shader uses in place
        // of the CPU's doubles.
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Room"}, {"size", 12}});
        run(p, "set_material", {{"names", {"Room"}}, {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 0.8}});
        run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"fog", 0.4}, {"fog_color", "#000000"}, {"fog_height", 0.8}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -5, 0.6}}, {"look_at", {0, 0, 0.3}}, {"lens", 24}, {"active", true}});
        same_picture(p.scene(), "level, up and down through ground fog");
    }
    {
        // Beams: a spot, a bulb and an area lamp in forward-scattering fog, with a box and glass in the
        // way; the first thing made glows, and lights the fog around it.
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Panel"}, {"size", 0.8}, {"location", {-1.6, 1, 1}}, {"rotation", {90, 0, 60}}});
        run(p, "set_material", {{"names", {"Panel"}}, {"color", "#000000"}, {"emission", "#80c0ff"}, {"emission_strength", 8}});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.6}, {"location", {0.4, 0.3, 0.3}}, {"rotation", {0, 0, 30}}});
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Glass"}, {"radius", 0.3}, {"location", {-0.6, -0.5, 0.3}}});
        run(p, "set_material", {{"names", {"Glass"}}, {"material", "glass"}});
        run(p, "create_light", {{"name", "Spot"}, {"type", "spot"}, {"location", {0.5, 0.5, 3}}, {"power", 150}});
        run(p, "create_light", {{"name", "Bulb"}, {"type", "point"}, {"location", {1.4, 0.8, 1.2}}, {"power", 25}});
        run(p, "create_light", {{"name", "Soft"}, {"type", "area"}, {"location", {-1, -1, 2.5}}, {"look_at", {0, 0, 0}}, {"size", 0.6}, {"power", 60}});
        run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}, {"fog", 0.25}, {"fog_color", "#e0e8ff"}, {"fog_anisotropy", 0.5}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0.2, -4.5, 1.6}}, {"look_at", {0, 0, 0.9}}, {"active", true}});
        if (!same_picture(p.scene(), "beams in fog", 1024)) CHECK(!gpu_required());
        run(p, "delete_objects", {{"names", {"Spot", "Bulb", "Soft"}}});
        same_picture(p.scene(), "fog lit by a glowing panel", 1024);
        run(p, "set_environment", {{"sun_strength", 3}, {"sun_direction", {0.5, 0.4, 0.6}}, {"ambient", 1}, {"fog_height", 0.6}, {"sky", "sky"}});
        same_picture(p.scene(), "ground fog in daylight", 1024);
    }
    // Smoke, a cloud with the camera's edge in it, fire that lights the floor, tinted water in glass.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    run(q, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Smoke"}, {"radius", 0.6}, {"location", {-1.1, 0.5, 0.8}}});
    run(q, "set_material", {{"names", {"Smoke"}}, {"color", "#c0c0c8"}, {"volume_density", 8}, {"volume_noise", 0.9}, {"volume_noise_size", 0.3}, {"volume_anisotropy", 0.4}});
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Mist"}, {"size", 1}, {"location", {0.2, -3, 1.2}}});
    run(q, "set_transform", {{"name", "Mist"}, {"scale", {3, 2.4, 1.6}}});
    run(q, "set_material", {{"names", {"Mist"}}, {"color", "#ffffff"}, {"volume_density", 0.2}});
    run(q, "create_primitive", {{"shape", "cone"}, {"name", "Fire"}, {"radius", 0.25}, {"depth", 0.8}, {"location", {0.3, 0.6, 0.4}}});
    run(q, "set_material", {{"names", {"Fire"}}, {"color", "#201008"}, {"volume_density", 6}, {"volume_noise", 0.7}, {"volume_noise_size", 0.15}, {"emission", "#ff7020"}, {"emission_strength", 30}});
    run(q, "create_primitive", {{"shape", "cylinder"}, {"name", "Tumbler"}, {"radius", 0.3}, {"depth", 0.8}, {"location", {1.3, 0.1, 0.41}}});
    run(q, "set_material", {{"names", {"Tumbler"}}, {"color", "#ffffff"}, {"transmission", 1}, {"roughness", 0}, {"ior", 1.33}});
    run(q, "set_material", {{"names", {"Tumbler"}}, {"volume_density", 1.5}, {"volume_anisotropy", 0.6}});
    run(q, "create_light", {{"name", "Bulb"}, {"type", "point"}, {"location", {-0.3, -0.6, 2}}, {"power", 60}});
    run(q, "create_camera", {{"name", "Cam"}, {"location", {0.2, -4, 1.5}}, {"look_at", {0.1, 0.3, 0.6}}, {"active", true}});
    same_picture(q.scene(), "smoke, mist, fire and murky water", 1024);
}

// Keys that carry a thing through its place at half a second: `by` meters, degrees and times its size
// while the shutter is open for one frame.
void moves(CommandProcessor& p, const std::string& name, const glm::vec3& at, const glm::vec3& by, const glm::vec3& turn = glm::vec3(0.0f), float grow = 0.0f) {
    for (const int end : {-1, 1}) {
        const float frames = 12.0f * static_cast<float>(end);
        const glm::vec3 place = at + by * frames, angle = turn * frames;
        json key = {{"name", name}, {"time", end < 0 ? 0 : 1}, {"location", {place.x, place.y, place.z}}, {"interpolation", "linear"}};
        if (turn != glm::vec3(0.0f)) key["rotation"] = {angle.x, angle.y, angle.z};
        if (grow != 0.0f) key["scale"] = json::array({1.0f + grow * static_cast<float>(end), 1.0f + grow * static_cast<float>(end), 1.0f + grow * static_cast<float>(end)});  // the whole way: it may not turn inside out
        run(p, "set_keyframe", key);
    }
}

void test_motion() {
    test::context = "motion blur on the GPU";
    if (render::gpu_devices().empty()) return;
    const std::string color = picture_file("color.png", 40, 24, 0), leaf = picture_file("leaf.png", 40, 24, 3), bumps = picture_file("bumps.png", 32, 32, 1);
    {
        struct Look {
            std::string name;
            json shape, material;
            glm::vec3 by, turn;
            float grow;
        };
        const json cube = {{"shape", "cube"}, {"size", 0.42}}, ball = {{"shape", "uv_sphere"}, {"radius", 0.27}}, ring = {{"shape", "torus"}, {"major_radius", 0.2}, {"minor_radius", 0.08}};
        const glm::vec3 none(0.0f), along(0.2f, 0.08f, 0.0f), spin(0.0f, 25.0f, 50.0f);
        const std::vector<Look> looks = {
            {"standing still", cube, {{"pattern", "checker"}, {"pattern_scale", 0.12}}, none, none, 0.0f},
            {"sliding", cube, {{"color", "#e06020"}}, along, none, 0.0f},
            {"turning, checkered", cube, {{"pattern", "checker"}, {"pattern_scale", 0.12}}, none, spin, 0.0f},
            {"growing, bricks", ball, {{"pattern", "bricks"}, {"pattern_scale", 0.15}, {"bump", 0.02}}, none, none, 0.9f},
            {"bending", ball, {{"color", "#40a0e0"}}, none, none, 0.0f},
            {"a picture on uvs", cube, {{"image", color}, {"image_mapping", "uv"}}, along, spin, 0.0f},
            {"a fitted normal map", cube, {{"color", "#c0c0c0"}, {"normal_map", bumps}, {"normal_strength", 1.3}, {"image_mapping", "uv"}}, none, spin, 0.0f},
            {"a node material", ball, {{"graph", {{"coordinates", "object"}, {"nodes", {{"n", {{"type", "noise"}, {"scale", 0.1}}}}}, {"output", {{"base_color", "n"}}}}}}, along, spin, 0.0f},
            {"cut out", cube, {{"image", leaf}, {"image_mapping", "fit"}, {"alpha_mode", "mask"}}, along, none, 0.0f},
            {"see-through", cube, {{"color", "#40c040"}, {"opacity", 0.5}, {"alpha_mode", "blend"}}, along, spin, 0.0f},
            {"glowing", ring, {{"color", "#000000"}, {"emission", "#ff8040"}, {"emission_strength", 0.7}}, along, spin, 0.0f},
            {"smoke", ball, {{"color", "#000000"}, {"volume_density", 5}}, along, none, 0.0f},
            {"turning puffs", cube, {{"color", "#000000"}, {"volume_density", 8}, {"volume_noise", 0.9}, {"volume_noise_size", 0.15}}, along, spin, 0.0f},
            {"smoke standing still", ring, {{"color", "#000000"}, {"volume_density", 8}}, none, none, 0.0f},
            {"mirrored and sliding", cube, {{"color", "#a040e0"}}, along, none, 0.0f},
        };
        CommandProcessor p;
        run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 1}});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Wall"}, {"size", 12}, {"location", {0, 0, -0.8}}});
        run(p, "set_material", {{"names", {"Wall"}}, {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 0.8}});
        std::vector<std::string> names;
        std::size_t moving = 0;
        for (std::size_t i = 0; i < looks.size(); ++i) {
            const Look& look = looks[i];
            const std::string name = "Thing" + std::to_string(i);
            names.push_back(look.name);
            const glm::vec3 at(static_cast<float>(i % 5) - 2.0f, 1.0f - static_cast<float>(i / 5), 0.0f);
            json shape = look.shape;
            shape.update({{"name", name}, {"location", {at.x, at.y, at.z}}});
            run(p, "create_primitive", shape);
            if (look.material.value("image_mapping", "") == "uv") run(p, "add_modifier", {{"name", name}, {"type", "uv_project"}, {"projection", "box"}, {"tile_size", 0.3}});
            if (look.name.starts_with("mirrored")) run(p, "set_transform", {{"name", name}, {"scale", {-1, 0.8, 1}}});
            json material = {{"names", {name}}};
            material.update(look.material);
            run(p, "set_material", material);
            if (look.by != none || look.turn != none || look.grow != 0.0f) {
                moves(p, name, at, look.by, look.turn, look.grow);
                ++moving;
            }
            if (look.name == "bending") {
                run(p, "create_shape_key", {{"name", name}, {"key", "Long"}, {"pull", {{"at", {at.x + 0.27, at.y, at.z}}, {"radius", 0.4}, {"by", {3, 1, 0}}}}});
                for (const int k : {0, 1}) run(p, "set_shape_key", {{"name", name}, {"values", {{"Long", k}}}, {"time", k}, {"interpolation", "linear"}});
                ++moving;
            }
        }
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.0001, 80}}, {"look_at", {0, 0, 0}}, {"lens", 36.0 * 80.0 / 5}, {"active", true}});
        ops::evaluate_modifiers(p.scene());
        const Shutter open(1.0f);
        same_cells(p.scene(), names, 5, 24, 64, "things on the move", 0);
        const render::RenderResult blurred = picture(p.scene(), render::RenderDevice::Gpu, 16);
        CHECK(blurred.motion_steps == 16 && blurred.moving_objects == moving && !blurred.camera_moves);
        CHECK(picture(p.scene(), render::RenderDevice::Gpu, 4).motion_steps == 4);
    }
    {
        // A lamp of glowing glass panels swinging through a room: its light, the shadows of the box and
        // the glass that fall past it, all at the same moment.
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.6}});
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Glass"}, {"radius", 0.3}});
        run(p, "set_material", {{"names", {"Glass"}}, {"material", "glass"}});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Panel"}, {"size", 0.7}});
        run(p, "set_material", {{"names", {"Panel"}}, {"color", "#000000"}, {"emission", "#ffc080"}, {"emission_strength", 12}});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Strip"}, {"size", 0.5}, {"location", {-1.8, 1.5, 0.8}}, {"rotation", {90, 0, 40}}});
        run(p, "set_material", {{"names", {"Strip"}}, {"color", "#000000"}, {"emission", "#4080ff"}, {"emission_strength", 8}});
        run(p, "create_light", {{"name", "Bulb"}, {"type", "point"}, {"location", {1.2, -1, 2}}, {"power", 40}});
        run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0.1}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0.2, -4.5, 1.6}}, {"look_at", {0, 0, 0.6}}, {"active", true}});
        moves(p, "Box", {0.5f, 0.3f, 0.5f}, {0.5f, 0.0f, 0.1f}, {0.0f, 20.0f, 30.0f});
        moves(p, "Glass", {-0.7f, -0.4f, 0.5f}, {0.0f, 0.3f, 0.3f});
        moves(p, "Panel", {0.0f, 0.5f, 1.8f}, {0.9f, 0.0f, 0.2f}, {0.0f, 40.0f, 0.0f});
        const Shutter open(1.0f);
        same_picture(p.scene(), "a swinging light, box and glass", 1024);
        // The camera moves too, with depth of field.
        moves(p, "Cam", {0.2f, -4.5f, 1.6f}, {0.15f, 0.1f, 0.0f});
        run(p, "set_camera", {{"name", "Cam"}, {"fstop", 0.8}, {"focus_distance", 4.5}});
        same_picture(p.scene(), "the camera moving as well, with depth of field", 1024);
        // Smoke blown through fog, and nothing at all that stands still.
        run(p, "delete_objects", {{"names", {"Floor", "Strip", "Glass"}}});
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Smoke"}, {"radius", 0.5}});
        run(p, "set_material", {{"names", {"Smoke"}}, {"color", "#c0c0c8"}, {"volume_density", 6}, {"volume_noise", 0.8}, {"volume_noise_size", 0.3}});
        moves(p, "Smoke", {-0.8f, 0.2f, 0.7f}, {0.5f, 0.0f, 0.2f}, {0.0f, 0.0f, 40.0f});
        run(p, "set_environment", {{"fog", 0.15}, {"fog_color", "#e0e8ff"}});
        same_picture(p.scene(), "smoke blown through fog, nothing standing still", 1024);
        // Too much to hold a copy of for every moment.
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Dense"}, {"radius", 0.2}, {"segments", 512}, {"rings", 256}});
        moves(p, "Dense", {0.0f, 0.0f, 0.3f}, {0.2f, 0.0f, 0.0f});
        render::RenderSettings s;
        Shutter::set(s);
        s.width = 32;
        s.height = 24;
        s.samples = 1;
        s.motion_steps = 64;
        s.device = render::RenderDevice::Gpu;
        const render::RenderResult dense = render::render(p.scene(), s);
        CHECK(dense.device == "cpu" && dense.gpu_note.find("moving meshes this detailed") != std::string::npos);
        std::printf("  %s\n", dense.gpu_note.c_str());
    }
}

void test_nested_glass() {
    test::context = "nested glass on the GPU";
    if (render::gpu_devices().empty()) return;
    // Wine and a stone in a tumbler: each liquid reaches into the wall of what holds it, so light goes
    // straight from glass to wine; frosted glass and a glass ball inside the wine as well.
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    run(p, "set_material", {{"names", {"Floor"}}, {"pattern", "checker"}, {"pattern_scale", 0.25}});
    const auto tumbler = [&](const std::string& name, double x, const json& wine, const json& glass) {
        run(p, "create_primitive", {{"shape", "cylinder"}, {"name", name}, {"radius", 0.5}, {"depth", 1}, {"location", {x, 0, 0.51}}});
        run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Hollow"}, {"radius", 0.42}, {"depth", 1}, {"location", {x, 0, 0.61}}});
        run(p, "boolean", {{"target", name}, {"tools", {"Hollow"}}, {"operation", "difference"}});
        run(p, "create_primitive", {{"shape", "cylinder"}, {"name", name + " wine"}, {"radius", 0.46}, {"depth", 0.6}, {"location", {x, 0, 0.36}}});
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", name + " ball"}, {"radius", 0.18}, {"location", {x, 0, 0.4}}});
        const auto look = [&](const std::string& part, json material) {
            material["names"] = {part};
            material["transmission"] = 1;
            if (!material.contains("roughness")) material["roughness"] = 0;
            run(p, "set_material", material);
        };
        look(name, glass);
        look(name + " wine", wine);
        look(name + " ball", {{"color", "#ffffff"}, {"ior", 2.4}});
    };
    tumbler("Clear", -0.65, {{"color", "#c02040"}, {"ior", 1.33}}, {{"color", "#ffffff"}, {"ior", 1.5}});
    tumbler("Frosted", 0.65, {{"color", "#f0d060"}, {"ior", 1.36}}, {{"color", "#e0ffe8"}, {"ior", 1.5}, {"roughness", 0.25}});
    run(p, "create_light", {{"name", "Soft"}, {"type", "area"}, {"location", {-1.5, -1.5, 3}}, {"look_at", {0, 0, 0}}, {"size", 1}, {"power", 120}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -3.4, 1.6}}, {"look_at", {0, 0, 0.45}}, {"active", true}});
    if (!same_picture(p.scene(), "wine, frosted glass and glass balls in the wine", 1024)) CHECK(!gpu_required());

    // The denoiser gets the same features: some samples, smoothed, come out alike.
    render::RenderSettings s;
    s.width = 64;
    s.height = 48;
    s.samples = 256;
    s.adaptive = false;
    s.max_seconds = 600.0;
    const std::vector<double> a = blocks(render::render(p.scene(), s));
    s.device = render::RenderDevice::Gpu;
    const std::vector<double> b = blocks(render::render(p.scene(), s));
    double apart = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) apart += std::abs(a[i] - b[i]) / static_cast<double>(a.size());
    std::printf("  256 samples, denoised: blocks %.2f apart on average\n", apart);
    CHECK(apart < 1.5);
}

void test_fallback() {
    test::context = "what the GPU cannot do yet goes to the CPU";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    // Sixty-four slabs of haze in a row: more surfaces along a ray than the card keeps a list for.
    for (int i = 0; i < 64; ++i) {
        const std::string name = "Slab" + std::to_string(i);
        run(p, "create_primitive", {{"shape", "cube"}, {"name", name}, {"location", {0, 0, 2 + 0.02 * i}}});
        run(p, "set_transform", {{"name", name}, {"scale", {1, 1, 0.005}}});
        run(p, "set_material", {{"names", {name}}, {"volume_density", 0.5}});
    }
    run(p, "create_camera", {{"name", "Cam"}, {"location", {3, -4, 2.5}}, {"look_at", {0, 0, 0}}, {"active", true}});
    const render::RenderResult r = picture(p.scene(), render::RenderDevice::Gpu, 2);
    CHECK(r.device == "cpu");
    CHECK(r.gpu_note.find("does not do volumes this folded") != std::string::npos || r.gpu_note.find("could not be used") != std::string::npos);
    std::printf("  %s\n", r.gpu_note.c_str());
    const render::RenderResult plain = picture(p.scene(), render::RenderDevice::Cpu, 2);
    CHECK(plain.device == "cpu" && plain.gpu_note.empty());

    const CommandResult c = p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 2}, {"device", "gpu"}});
    CHECK(c.ok && c.data["device"] == "cpu" && c.data.contains("gpu_note"));
    // An animation says where its frames were rendered, and why when it was not the card.
    p.set_export_directory(std::filesystem::temp_directory_path());
    json frames = {{"width", 32}, {"height", 24}, {"samples", 2}, {"device", "gpu"}, {"frame_start", 0}, {"frame_end", 1}, {"motion_blur", 0.5}, {"path", "shapeword_gpu_frames_##.png"}, {"overwrite", true}};
    const CommandResult folded = p.execute("render_image", frames);
    CHECK(folded.ok && folded.data["device"] == "cpu" && folded.data.contains("gpu_note"));
    if (!render::gpu_devices().empty()) {
        for (int i = 0; i < 64; ++i) run(p, "delete_objects", {{"names", {"Slab" + std::to_string(i)}}});
        const CommandResult card = p.execute("render_image", frames);
        CHECK(card.ok && card.data["device"] != "cpu" && !card.data.contains("gpu_note"));
    }
    const CommandResult bad = p.execute("render_image", {{"width", 32}, {"height", 24}, {"device", "tpu"}});
    CHECK(!bad.ok);
}

}  // namespace

void run_phase63_tests() {
    test_same_picture();
    test_every_node();
    test_node_materials();
    test_pictures();
    test_see_through();
    test_glowing_holes();
    test_subsurface();
    test_media();
    test_motion();
    test_nested_glass();
    test_fallback();
}
