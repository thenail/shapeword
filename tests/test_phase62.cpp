// Phase 62: node materials. A material as a JSON graph (noise, voronoi, waves, gradients, patterns,
// color ramps, mixing, math, texture coordinates) compiled to a short program the path tracer runs on
// the CPU and the viewer runs in its shader; every preset opens as a graph that renders the same as
// the preset; graphs are kept in scene files, checked as untrusted input when read, and baked to
// textures for glTF export (one repeating tile when the graph tiles, the object's own layout otherwise).

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/material_graph.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

std::string error_of(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(!r.ok);
    return r.ok ? "" : r.data.dump();
}

std::string compile_error(const json& graph) {
    try {
        ops::compile_material_graph(graph.dump());
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return "";
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

ops::GraphPoint point_at(const glm::vec3& sized, const glm::vec3& normal) {
    ops::GraphPoint p;
    p.sized = sized;
    p.world = sized;
    p.sized_normal = normal;
    p.normal = normal;
    return p;
}

render::RenderResult picture(const Scene& scene) {
    render::RenderSettings s;
    s.width = 40;
    s.height = 30;
    s.samples = 8;
    s.threads = 1;
    s.denoise = false;
    s.adaptive = false;
    return render::render(scene, s);
}

double difference(const render::RenderResult& a, const render::RenderResult& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < a.rgb.size() && i < b.rgb.size(); ++i) sum += std::abs(static_cast<int>(a.rgb[i]) - static_cast<int>(b.rgb[i]));
    return sum / static_cast<double>(std::max<std::size_t>(a.rgb.size(), 1));
}

std::uint32_t read32(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

json glb_json(const std::vector<std::uint8_t>& glb) {
    return json::parse(std::string(reinterpret_cast<const char*>(glb.data()) + 20, read32(glb, 12)));
}

void test_compile_errors() {
    test::context = "node materials: what the compiler says";
    CHECK(contains(compile_error({{"nodes", {{"n", {{"type", "nosie"}}}}}, {"output", {{"base_color", "n"}}}}), "unknown type 'nosie'"));
    CHECK(contains(compile_error({{"nodes", {{"n", {{"type", "noise"}, {"scal", 3}}}}}, {"output", {{"base_color", "n"}}}}), "unknown input 'scal'"));
    CHECK(contains(compile_error({{"nodes", {{"a", {{"type", "math"}, {"a", "b"}}}, {"b", {{"type", "math"}, {"a", "a"}}}}}, {"output", {{"roughness", "a"}}}}),
                   "loop"));
    CHECK(contains(compile_error({{"output", {{"base_color", "missing"}}}}), "not in 'nodes'"));
    CHECK(contains(compile_error({{"nodes", {{"n", {{"type", "noise"}}}}}, {"output", {{"base_color", "n.colour"}}}}), "has no output 'colour'"));
    CHECK(contains(compile_error({{"output", {{"shine", 1}}}}), "unknown output 'shine'"));
    CHECK(contains(compile_error({{"nodes", {{"r", {{"type", "color_ramp"}}}}}, {"output", {{"base_color", "r"}}}}), "needs 'stops'"));
    CHECK(contains(compile_error({{"coordinates", "planar"}, {"output", {{"roughness", 1}}}}), "box, object, world or uv"));
    CHECK(compile_error({{"output", {{"roughness", 0.3}}}}).empty());
}

void test_nodes() {
    test::context = "node materials: what the nodes give";
    // A checker of two colors: the color alternates, and box coordinates tile with the scale.
    {
        Material m;
        ops::apply_material_graph(m, json({{"coordinates", "object"},
                                           {"nodes", {{"c", {{"type", "checker"}, {"scale", 1}, {"color1", "#ff0000"}, {"color2", "#0000ff"}}}}},
                                           {"output", {{"base_color", "c"}, {"roughness", 0.25}}}})
                                         .dump());
        CHECK(m.graph && m.graph->base_color >= 0 && test::approx(m.roughness, 0.25f));
        const ops::GraphShading a = ops::shade_material_graph(*m.graph, m, point_at({0.5f, 0.5f, 0.5f}, {0, 0, 1}), false);
        const ops::GraphShading b = ops::shade_material_graph(*m.graph, m, point_at({1.5f, 0.5f, 0.5f}, {0, 0, 1}), false);
        CHECK(test::approx(a.base_color, glm::vec3(1, 0, 0)) && test::approx(b.base_color, glm::vec3(0, 0, 1)));
        CHECK(test::approx(a.roughness, 0.25f));
    }
    // Noise in box coordinates tiles: the same one repeat further along.
    {
        Material m;
        ops::apply_material_graph(m, json({{"scale", 0.5}, {"nodes", {{"n", {{"type", "noise"}, {"scale", 4}, {"detail", 3}}}}}, {"output", {{"roughness", "n"}}}}).dump());
        float spread = 0.0f, lowest = 1.0f, highest = 0.0f;
        for (int k = 0; k < 40; ++k) {
            const glm::vec3 at(0.013f * k, 0.071f * k, 0.0f);
            const float here = ops::shade_material_graph(*m.graph, m, point_at(at, {0, 0, 1}), false).roughness;
            const float there = ops::shade_material_graph(*m.graph, m, point_at(at + glm::vec3(0.5f, -1.0f, 0.0f), {0, 0, 1}), false).roughness;
            spread = std::max(spread, std::abs(here - there));
            lowest = std::min(lowest, here);
            highest = std::max(highest, here);
        }
        CHECK(spread < 1e-4f);
        CHECK(highest - lowest > 0.15f && lowest >= 0.0f && highest <= 1.0f);
        CHECK(ops::graph_tiles(*m.graph));
    }
    // A ramp, math and mapping: a gradient along x through a two-stop ramp, x doubled.
    {
        Material m;
        ops::apply_material_graph(m, json({{"coordinates", "object"},
                                           {"nodes",
                                            {{"x", {{"type", "separate"}, {"vector", "coords.object"}}},
                                             {"coords", {{"type", "coordinates"}}},
                                             {"twice", {{"type", "math"}, {"operation", "multiply"}, {"a", "x.x"}, {"b", 2}}},
                                             {"r", {{"type", "color_ramp"}, {"fac", "twice"}, {"stops", {{0, "#000000"}, {1, "#ffffff"}}}}}}},
                                           {"output", {{"base_color", "r"}}}})
                                         .dump());
        const float at = ops::shade_material_graph(*m.graph, m, point_at({0.2f, 0, 0}, {0, 0, 1}), false).base_color.g;
        CHECK(test::approx(at, 0.4f, 1e-4f));
        CHECK(!ops::graph_tiles(*m.graph));
    }
    // Voronoi cells: points in one cell share its color.
    {
        Material m;
        ops::apply_material_graph(m, json({{"coordinates", "object"}, {"nodes", {{"v", {{"type", "voronoi"}, {"scale", 2}}}}}, {"output", {{"base_color", "v.color"}}}}).dump());
        int different = 0;
        glm::vec3 first = ops::shade_material_graph(*m.graph, m, point_at({0, 0, 0}, {0, 0, 1}), false).base_color;
        for (int k = 1; k < 20; ++k) {
            const glm::vec3 c = ops::shade_material_graph(*m.graph, m, point_at({0.37f * k, 0.11f * k, 0.05f * k}, {0, 0, 1}), false).base_color;
            if (!test::approx(c, first, 1e-3f)) ++different;
        }
        CHECK(different > 10);
    }
}

void test_presets_as_graphs() {
    test::context = "node materials: presets open as graphs and render the same";
    CommandProcessor p;
    run(p, "set_environment", {{"sun_direction", {0.3, -0.5, 0.8}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Block"}, {"dimensions", {1.6, 1.2, 0.8}}, {"location", {0, 0, 0.4}}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {2.4, -2.6, 2.0}}, {"look_at", {0, 0, 0.3}}, {"active", true}});
    int checked = 0;
    for (const char* preset : {"brick", "oak", "marble", "tiles", "grass", "plaster", "chrome", "glass", "wax"}) {
        run(p, "set_material", {{"names", {"Block"}}, {"material", preset}});
        const render::RenderResult plain = picture(p.scene());
        const CommandResult opened = run(p, "get_material", {{"material", preset}});
        const json graph = opened.data["graph"];
        run(p, "set_material", {{"names", {"Block"}}, {"graph", graph}});
        CHECK(p.scene().find_by_name("Block")->material.graph != nullptr);
        const render::RenderResult graphed = picture(p.scene());
        const double d = difference(plain, graphed);
        std::printf("  %-8s as a graph: %.3f levels apart on average\n", preset, d);
        CHECK(d < 0.05);
        ++checked;
    }
    CHECK(checked == 9);
    // The graph comes back as it went in, with the material's numbers as they are now.
    run(p, "set_material", {{"names", {"Block"}}, {"graph", run(p, "get_material", {{"material", "brick"}}).data["graph"]}});
    run(p, "set_material", {{"names", {"Block"}}, {"bump", 0.008}});
    const json back = run(p, "get_material", {{"name", "Block"}}).data["graph"];
    CHECK(back["nodes"]["pattern"]["pattern"] == "bricks");
    CHECK(std::abs(back["output"]["bump_depth"].get<double>() - 0.008) < 1e-6);
    // The color comes from the graph: setting it beside the graph is refused, with the way to do it.
    CHECK(contains(error_of(p, "set_material", {{"names", {"Block"}}, {"color", "#ff0000"}}), "comes from its node graph"));
    // A pattern takes the graph's place.
    run(p, "set_material", {{"names", {"Block"}}, {"pattern", "checker"}});
    CHECK(p.scene().find_by_name("Block")->material.graph == nullptr);
    CHECK(contains(error_of(p, "set_material", {{"names", {"Block"}}, {"material", "oak"}, {"graph", back}}), "either 'material' or 'graph'"));
}

void test_render_effects() {
    test::context = "node materials: renders show the graph";
    CommandProcessor p;
    run(p, "set_environment", {{"sun_direction", {0.2, -0.4, 0.9}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 4}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.01, 3.0}}, {"look_at", {0, 0, 0}}, {"lens", 30}, {"active", true}});
    // Left half dark, right half bright, from a gradient along world x through a constant ramp.
    run(p, "set_material", {{"names", {"Floor"}},
                            {"graph", {{"coordinates", "world"},
                                       {"nodes", {{"g", {{"type", "map_range"}, {"value", "c.world"}, {"from_min", -0.01}, {"from_max", 0.01}, {"clamp", true}}},
                                                  {"c", {{"type", "coordinates"}}},
                                                  {"x", {{"type", "separate"}, {"vector", "g"}}},
                                                  {"r", {{"type", "color_ramp"}, {"fac", "x.x"}, {"interpolation", "constant"},
                                                         {"stops", {{0, "#101010"}, {0.5, "#f0f0f0"}}}}}}},
                                       {"output", {{"base_color", "r"}, {"roughness", 0.9}}}}}});
    const render::RenderResult r = picture(p.scene());
    double left = 0.0, right = 0.0;
    for (int y = 10; y < 20; ++y) {
        for (int x = 2; x < 12; ++x) left += r.rgb[(static_cast<std::size_t>(y) * r.width + x) * 3 + 1];
        for (int x = 28; x < 38; ++x) right += r.rgb[(static_cast<std::size_t>(y) * r.width + x) * 3 + 1];
    }
    std::printf("  left %.0f, right %.0f\n", left / 100.0, right / 100.0);
    CHECK(right > 3.0 * left);
    // Glowing where a voronoi edge is: the emission lights up the floor's picture.
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}});
    run(p, "set_material", {{"names", {"Floor"}},
                            {"graph", {{"coordinates", "object"},
                                       {"nodes", {{"v", {{"type", "voronoi"}, {"scale", 1}, {"feature", "edge"}}},
                                                  {"glow", {{"type", "math"}, {"operation", "less_than"}, {"a", "v"}, {"b", 0.08}}}}},
                                       {"output", {{"emission", "glow"}, {"emission_strength", 2}, {"base_color", "#202020"}}}}}});
    CHECK(p.scene().find_by_name("Floor")->material.emits());
    const render::RenderResult glow = picture(p.scene());
    int lit = 0, dark = 0;
    for (std::size_t i = 0; i < glow.rgb.size(); i += 3) (glow.rgb[i] > 128 ? lit : dark) += 1;
    std::printf("  glowing edges: %d of %d pixels lit\n", lit, lit + dark);
    CHECK(lit > 20 && dark > lit);
}

void test_files_and_export() {
    test::context = "node materials: scene files and glTF";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Tiled"}, {"dimensions", {1, 1, 1}}, {"material", "brick"}});
    run(p, "set_material", {{"names", {"Tiled"}}, {"graph", run(p, "get_material", {{"material", "brick"}}).data["graph"]}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Stone"}, {"location", {3, 0, 0}}});
    const json stone = {{"coordinates", "object"},
                        {"nodes", {{"n", {{"type", "noise"}, {"scale", 3}, {"detail", 4}}},
                                   {"c", {{"type", "color_ramp"}, {"fac", "n"}, {"stops", {{0.3, "#3a3632"}, {0.7, "#b0a898"}}}}},
                                   {"rough", {{"type", "map_range"}, {"value", "n"}, {"to_min", 0.5}, {"to_max", 0.95}}}}},
                        {"output", {{"base_color", "c"}, {"roughness", "rough"}, {"bump", "n"}, {"bump_depth", 0.004}}}};
    run(p, "set_material", {{"names", {"Stone"}}, {"graph", stone}});

    // Kept in scene files and read back the same.
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    const Object* back = loaded.scene.find_by_name("Stone");
    CHECK(back && back->material.graph && back->material.graph->source == p.scene().find_by_name("Stone")->material.graph->source);
    CHECK(back && test::approx(back->material.bump, 0.004f));
    // A graph in a file is checked like any other input.
    {
        std::vector<std::uint8_t> file = io::save_scene(p.scene(), "test");
        const std::string from = "\"noise\"", to = "\"nois!\"";
        std::string text(file.begin(), file.end());
        const auto at = text.find(from);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) {
            std::copy(to.begin(), to.end(), file.begin() + static_cast<std::ptrdiff_t>(at));
            CHECK(test::throws_invalid_argument([&] { io::load_scene(file); }));
        }
    }

    // glTF: the tiling one as one repeat on box uvs, the other baked over its own layout.
    const json doc = glb_json(io::export_glb(p.scene()));
    int baked_color = 0, baked_rough = 0, relief = 0;
    for (const json& image : doc["images"]) {
        const std::string name = image["name"];
        baked_color += contains(name, " color") ? 1 : 0;
        baked_rough += contains(name, "roughness and metallic") ? 1 : 0;
        relief += contains(name, "relief") ? 1 : 0;
    }
    std::printf("  glTF: %d color, %d roughness, %d relief pictures\n", baked_color, baked_rough, relief);
    CHECK(baked_color == 2 && baked_rough == 1 && relief == 2);
    for (const json& mesh : doc["meshes"]) CHECK(mesh["primitives"][0]["attributes"].contains("TEXCOORD_0"));
    for (const json& material : doc["materials"]) CHECK(material["pbrMetallicRoughness"].contains("baseColorTexture"));

    // The tile bake holds one repeat of the color and its relief.
    const Material& m = p.scene().find_by_name("Stone")->material;
    const ops::GraphBake tile = ops::bake_graph_tile(*p.scene().find_by_name("Tiled")->material.graph, p.scene().find_by_name("Tiled")->material, 64);
    CHECK(tile.size == 64 && tile.color.size() == 64u * 64u * 4u && tile.normal.size() == tile.color.size());
    CHECK(m.graph->roughness >= 0);
}

}  // namespace

void run_phase62_tests() {
    test_compile_errors();
    test_nodes();
    test_presets_as_graphs();
    test_render_effects();
    test_files_and_export();
}
