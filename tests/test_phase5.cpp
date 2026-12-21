// Phase 5: subdivision, tubes, patterns and their commands.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/subdivide.hpp"
#include "shapeword/ops/sweep.hpp"

using namespace shapeword;
using nlohmann::json;
using test::approx;

namespace {

bool near(double a, double b, double tolerance) {
    return std::abs(a - b) <= tolerance;
}

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

void test_subdivide() {
    test::context = "subdivision";
    const Mesh cube = ops::make_cube(2.0f);
    const Mesh one = ops::subdivide(cube, 1);
    CHECK(ops::is_closed(one));
    CHECK(one.triangle_count() == 6 * 4 * 2);  // the 6 quads were recovered, each split into 4
    const Mesh three = ops::subdivide(cube, 3);
    CHECK(ops::is_closed(three) && three.triangle_count() == 6 * 64 * 2);
    const Bounds b = three.bounds();
    CHECK(approx(b.min, -b.max, 1e-4f));          // symmetric, like Blender's subdivided cube
    CHECK(b.max.x < 1.0f && b.max.x > 0.5f);
    const double v = ops::signed_volume(three);
    CHECK(b.max.x > 0.8394f && b.max.x < 0.8396f);  // on the limit surface, like Blender: 68/81 of its half-size
    CHECK(v > 2.5 && v < 2.8);

    const Mesh plane = ops::subdivide(ops::make_plane(2.0f), 2);
    CHECK(plane.triangle_count() == 16 * 2);
    CHECK(approx(plane.bounds().max.x, 1.0f, 1e-4f));  // corners of an open boundary stay put

    // Triangles that cannot pair still subdivide (a cone's caps are fans).
    CHECK(ops::is_closed(ops::subdivide(ops::make_cone(), 2)));
    CHECK(test::throws_invalid_argument([&] { ops::subdivide(cube, 0); }));
    CHECK(test::throws_invalid_argument([&] { ops::subdivide(cube, 6); }));
}

void test_sweep() {
    test::context = "sweep";
    const Mesh rod = ops::make_sweep({{0, 0, 0}, {0, 0, 2}}, ops::circle_profile(0.5f, 64));
    CHECK(ops::is_closed(rod) && near(ops::signed_volume(rod), 1.5683, 1e-3));

    // A ring: closed smooth path through 8 points on a circle of radius 1.
    std::vector<glm::vec3> circle;
    for (int i = 0; i < 8; ++i) {
        const float a = 6.2831853f * static_cast<float>(i) / 8.0f;
        circle.emplace_back(std::cos(a), std::sin(a), 0.0f);
    }
    const Mesh ring = ops::make_sweep(circle, ops::circle_profile(0.2f, 16), true, true);
    CHECK(ops::is_closed(ring));
    const double ring_volume = ops::signed_volume(ring);
    CHECK(ring_volume > 0.72 && ring_volume < 0.80);  // torus 2 pi^2 R r^2 = 0.79, less for polygons

    // A sharp L-bend keeps its thickness through the mitre: 1 m + 1 m of 0.2 x 0.2 bar.
    const std::vector<glm::vec2> square = {{-0.1f, -0.1f}, {0.1f, -0.1f}, {0.1f, 0.1f}, {-0.1f, 0.1f}};
    const Mesh bent = ops::make_sweep({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}}, square, false);
    CHECK(ops::is_closed(bent) && near(ops::signed_volume(bent), 0.08, 1e-3));
    // A clockwise profile gives the same solid.
    const std::vector<glm::vec2> clockwise(square.rbegin(), square.rend());
    CHECK(near(ops::signed_volume(ops::make_sweep({{0, 0, 0}, {1, 0, 0}, {1, 1, 0}}, clockwise, false)), 0.08, 1e-3));

    CHECK(test::throws_invalid_argument([] { ops::make_sweep({{0, 0, 0}, {0, 0, 0}}, ops::circle_profile(0.1f, 8)); }));
    CHECK(test::throws_invalid_argument([] { ops::make_sweep({{0, 0, 0}, {1, 0, 0}, {0, 0, 0}}, ops::circle_profile(0.1f, 8), false); }));
}

void test_patterns() {
    test::context = "patterns";
    Material m;
    m.base_color = glm::vec3(1.0f);
    m.pattern_color = glm::vec3(0.0f);
    m.pattern = Pattern::Checker;
    const ops::PatternImage checker = ops::bake_pattern(m, 64);
    CHECK(checker.size == 64 && checker.rgba.size() == 64u * 64u * 4u);
    CHECK(checker.rgba[0] == 255 && checker.rgba[(10 * 64 + 40) * 4] == 0);  // 2 x 2 squares per repeat

    // Every pattern tiles: one repeat over is the same color, and the baked image's wrap-around
    // matches the pattern just past the edge.
    for (Pattern p : {Pattern::Checker, Pattern::Stripes, Pattern::Bricks, Pattern::Wood, Pattern::Marble, Pattern::Noise}) {
        m.pattern = p;
        m.base_color = glm::vec3(0.8f, 0.5f, 0.3f);
        m.pattern_color = glm::vec3(0.2f, 0.1f, 0.05f);
        float worst = 0.0f;
        for (int i = 0; i < 64; ++i) {
            const float u = 0.013f + 0.0151f * static_cast<float>(i), v = 0.97f - 0.0149f * static_cast<float>(i);
            const glm::vec3 c = ops::pattern_color(m, u, v);
            worst = std::max({worst, glm::length(ops::pattern_color(m, u + 1.0f, v) - c),
                              glm::length(ops::pattern_color(m, u, v + 1.0f) - c),
                              glm::length(ops::pattern_color(m, u - 1.0f, v - 1.0f) - c)});
        }
        CHECK(worst < 1e-3f);
    }

    // Box projection: v follows local Y wherever the face contains it.
    CHECK(approx(glm::vec3(ops::pattern_uv({1, 2, 3}, {0, 0, 1}, 0.5f), 0), glm::vec3(2, 4, 0)));
    CHECK(approx(glm::vec3(ops::pattern_uv({1, 2, 3}, {1, 0, 0}, 1.0f), 0), glm::vec3(3, 2, 0)));
}

void test_pattern_export() {
    test::context = "pattern export";
    Scene scene;
    auto cube = std::make_shared<const Mesh>(ops::make_cube());  // 2 m cube
    Material wood{.base_color = glm::vec3(0.6f, 0.4f, 0.2f)};
    wood.pattern = Pattern::Wood;
    wood.pattern_color = glm::vec3(0.3f, 0.2f, 0.1f);
    wood.pattern_scale = 1.0f;
    scene.add("Plank", cube, Transform{.scale = {2, 1, 1}}, wood);  // longer along X: grain follows X
    scene.add("Plain", cube, Transform{}, Material{});

    const std::vector<std::uint8_t> glb = io::export_glb(scene);
    const auto read32 = [&glb](std::size_t at) {
        std::uint32_t v = 0;
        std::memcpy(&v, glb.data() + at, 4);
        return v;
    };
    const json doc = json::parse(std::string(reinterpret_cast<const char*>(glb.data()) + 20, read32(12)));
    const std::size_t bin = 20 + read32(12) + 8;

    CHECK(doc["images"].size() == 1 && doc["textures"].size() == 1 && doc["samplers"].size() == 1);
    CHECK(doc["samplers"][0]["wrapS"] == 10497 && doc["samplers"][0]["wrapT"] == 10497);
    const json& image_view = doc["bufferViews"][doc["images"][0]["bufferView"].get<int>()];
    CHECK(doc["images"][0]["mimeType"] == "image/png" && !image_view.contains("target"));
    const std::size_t png_at = bin + image_view["byteOffset"].get<std::size_t>();
    CHECK(glb[png_at] == 0x89 && glb[png_at + 1] == 'P' && glb[png_at + 2] == 'N' && glb[png_at + 3] == 'G');

    const json& textured = doc["materials"][0]["pbrMetallicRoughness"];
    CHECK(textured["baseColorTexture"]["index"] == 0);
    CHECK(textured["baseColorFactor"] == json::array({1.0, 1.0, 1.0, 1.0}));
    CHECK(!doc["materials"][1]["pbrMetallicRoughness"].contains("baseColorTexture"));
    CHECK(doc["meshes"].size() == 2);  // the patterned copy has its own geometry
    const json& plank = doc["meshes"][0]["primitives"][0]["attributes"];
    CHECK(plank.contains("TEXCOORD_0") && !doc["meshes"][1]["primitives"][0]["attributes"].contains("TEXCOORD_0"));

    // The UVs are the viewer's projection: on the top face, with the grain swapped onto X,
    // u follows Y and v follows X in meters, so the corner (1, 1, 1) of the 4 m plank is (1, 2).
    const auto floats = [&](int accessor, std::size_t index, int width) {
        const json& view = doc["bufferViews"][doc["accessors"][accessor]["bufferView"].get<int>()];
        std::vector<float> out(static_cast<std::size_t>(width));
        std::memcpy(out.data(), glb.data() + bin + view["byteOffset"].get<std::size_t>() + index * width * 4, width * 4u);
        return out;
    };
    const int positions = plank["POSITION"], normals = plank["NORMAL"], uvs = plank["TEXCOORD_0"];
    CHECK(doc["accessors"][uvs]["count"] == doc["accessors"][positions]["count"]);
    bool found = false;
    for (std::size_t i = 0; i < doc["accessors"][positions]["count"].get<std::size_t>(); ++i) {
        const auto p = floats(positions, i, 3), n = floats(normals, i, 3);
        if (p[0] == 1.0f && p[1] == 1.0f && p[2] == 1.0f && n[2] > 0.9f) {
            const auto uv = floats(uvs, i, 2);
            found = near(uv[0], 1.0, 1e-5) && near(uv[1], 2.0, 1e-5);
        }
    }
    CHECK(found);
}

void test_commands() {
    test::context = "phase 5 commands";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Pebble"}}).ok);
    CommandResult r = p.execute("add_modifier", {{"name", "Pebble"}, {"type", "subdivision"}, {"levels", 3}});
    CHECK(r.ok && r.data["updated"]["modifiers"][0]["levels"] == 3);
    CHECK(r.data["updated"]["triangles"] == 768);
    r = p.execute("add_modifier", {{"name", "Pebble"}, {"type", "subdivision"}, {"levels", 9}});
    CHECK(!r.ok && contains(error_of(r), "between 1 and 5"));

    r = p.execute("create_tube", {{"points", {{0, 0, 0}, {0, 0, 1}, {0.5, 0, 1.5}}}, {"radius", 0.1}, {"name", "Pipe"},
                                  {"color", "#b0b0b0"}, {"metallic", 1}});
    CHECK(r.ok && r.data["created"]["kind"] == "tube");
    r = p.execute("create_tube", {{"points", {{0, 0, 0}, {1, 0, 0}}}, {"radius", 0.1}, {"profile", {{0, 0}, {1, 0}, {0, 1}}}});
    CHECK(!r.ok && contains(error_of(r), "not both"));
    r = p.execute("create_tube", {{"points", {{0, 0}, {1, 0}}}});
    CHECK(!r.ok && contains(error_of(r), "three numbers"));

    r = p.execute("set_material", {{"names", {"Pebble"}}, {"pattern", "wood"}, {"pattern_color", "#5a3a1a"}, {"pattern_scale", 0.4}});
    CHECK(r.ok && r.data["updated"][0]["pattern"]["type"] == "wood" && r.data["updated"][0]["pattern"]["color"] == "#5a3a1a");
    r = p.execute("set_material", {{"names", {"Pebble"}}, {"pattern", "plaid"}});
    CHECK(!r.ok && contains(error_of(r), "'pattern' must be"));
    r = p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"pattern", "checker"}, {"pattern_scale", 2}});
    CHECK(r.ok && r.data["created"]["pattern"]["scale"] == 2.0);
}

}  // namespace

void run_phase5_tests() {
    test_subdivide();
    test_sweep();
    test_patterns();
    test_pattern_export();
    test_commands();
}
