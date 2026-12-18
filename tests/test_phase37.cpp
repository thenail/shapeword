// Phase 37: texture maps: normal, roughness, metallic, occlusion and emission maps, in renders, the
// viewer's material, glTF (in and out, texture transforms) and scene files.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/tangents.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p37";
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
}

// A PNG of one color (RGB, opaque), `size` pixels square; returns its full path.
std::string solid_png(const char* name, int r, int g, int b, int size = 4) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(size) * size * 4);
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        rgba[i] = static_cast<std::uint8_t>(r);
        rgba[i + 1] = static_cast<std::uint8_t>(g);
        rgba[i + 2] = static_cast<std::uint8_t>(b);
        rgba[i + 3] = 255;
    }
    const std::filesystem::path path = work_folder() / name;
    write(path, io::encode_png_rgba(size, size, rgba.data()));
    return path.string();
}

// A matte grey floor seen from straight above, lit by the sun alone.
void floor_scene(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 4}, {"color", "#b0b0b0"}, {"roughness", 1}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -0.01, 5}}, {"look_at", {0, 0, 0}}, {"lens", 60}}).ok);
}

render::RenderSettings small() {
    render::RenderSettings s;
    s.width = 24;
    s.height = 24;
    s.samples = 16;
    s.denoise = false;
    s.adaptive = false;
    s.threads = 2;
    return s;
}

double brightness(const render::RenderResult& r) {
    double sum = 0.0;
    for (const std::uint8_t v : r.rgb) sum += v;
    return sum / static_cast<double>(r.rgb.size());
}

double mean_difference(const render::RenderResult& a, const render::RenderResult& b) {
    if (a.rgb.size() != b.rgb.size()) return 1e9;
    double sum = 0.0;
    for (std::size_t i = 0; i < a.rgb.size(); ++i) sum += std::abs(static_cast<int>(a.rgb[i]) - static_cast<int>(b.rgb[i]));
    return sum / static_cast<double>(a.rgb.size());
}

// The floor's brightness with the sun low from `direction` (x, y), and only the sun.
double lit_from(CommandProcessor& p, float x, float y) {
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 3}, {"sun_direction", {x, y, 0.6}}}).ok);
    ops::evaluate_modifiers(p.scene());
    return brightness(render::render(p.scene(), small()));
}

void test_tangents() {
    test::context = "MikkTSpace tangents";
    // A square in the ground plane facing up, u along +X and v down the picture toward -Y (glTF).
    Mesh m;
    m.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    m.normals.assign(4, glm::vec3(0, 0, 1));
    m.indices = {0, 1, 2, 0, 2, 3};
    m.uvs = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    std::vector<glm::vec4> t = ops::mikk_tangents(m);
    CHECK(t.size() == 6);
    for (const glm::vec4& v : t) {
        CHECK(glm::length(glm::vec3(v) - glm::vec3(1, 0, 0)) < 1e-4f);
        // up the picture (+Y here) is cross(normal, tangent) * w
        CHECK(glm::length(glm::cross(glm::vec3(0, 0, 1), glm::vec3(v)) * v.w - glm::vec3(0, 1, 0)) < 1e-4f);
    }
    // Mirrored along u (as on the far half of a symmetric model): the tangent turns, up stays up.
    m.uvs = {{1, 1}, {0, 1}, {0, 0}, {1, 0}};
    t = ops::mikk_tangents(m);
    for (const glm::vec4& v : t) {
        CHECK(glm::length(glm::vec3(v) - glm::vec3(-1, 0, 0)) < 1e-4f);
        CHECK(glm::length(glm::cross(glm::vec3(0, 0, 1), glm::vec3(v)) * v.w - glm::vec3(0, 1, 0)) < 1e-4f);
    }
    // Kept between calls by content: an equal mesh made again (an object moved, the next frame) gets
    // the same frames without making them, a changed one gets its own.
    const auto kept = ops::shared_mikk_tangents(m);
    const Mesh again = m;
    CHECK(ops::shared_mikk_tangents(again) == kept);
    CHECK(*kept == ops::mikk_tangents(m));
    Mesh other = m;
    other.uvs[0].x = 0.5f;
    CHECK(ops::shared_mikk_tangents(other) != kept);
    m.uvs.clear();
    CHECK(ops::mikk_tangents(m).empty());
}

// A normal map tilting the surface toward the picture's +X (right) or +Y (up) must catch the sun
// from that side: on a tiled picture and, after a glTF round trip, on the mesh's own UVs.
void check_tilts(CommandProcessor& p, const char* label) {
    const double east = lit_from(p, 1, 0), west = lit_from(p, -1, 0);
    std::printf("    %s, map tilted toward +X: sun from +X %.1f, from -X %.1f\n", label, east, west);
    CHECK(east > west * 1.3);
}

void test_normal_map_render() {
    test::context = "normal maps in renders";
    CommandProcessor p;
    floor_scene(p);
    const double flat_east = lit_from(p, 1, 0), flat_west = lit_from(p, -1, 0);
    CHECK(std::abs(flat_east - flat_west) < 0.03 * flat_east + 0.5);
    // (0.6, 0, 0.8) and (0, 0.6, 0.8) in the map's colors
    const std::string right = solid_png("right.png", 204, 128, 230), up = solid_png("up.png", 128, 204, 230);
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_map", right}}).ok);
    check_tilts(p, "tiled");
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_map", up}}).ok);
    const double north = lit_from(p, 0, 1), south = lit_from(p, 0, -1);
    std::printf("    tiled, map tilted toward +Y: sun from +Y %.1f, from -Y %.1f\n", north, south);
    CHECK(north > south * 1.3);
    // Strength 0 is a flat surface again; the map turned half as far lights less unevenly.
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_map", right}}).ok);
    const double full_east = lit_from(p, 1, 0);
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_map", right}, {"normal_strength", 0}}).ok);
    CHECK(std::abs(lit_from(p, 1, 0) - flat_east) < 0.5);
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_strength", 0.5}}).ok);
    const double half_east = lit_from(p, 1, 0);
    std::printf("    sun from +X: flat %.1f, half strength %.1f, full %.1f\n", flat_east, half_east, full_east);
    CHECK(half_east > flat_east && half_east < full_east);

    // Through glTF: the picture's projection becomes UVs, the frame MikkTSpace's.
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_strength", 1}}).ok);
    write(work_folder() / "floor.glb", io::export_glb(p.scene()));
    CommandProcessor q;
    q.set_export_directory(work_folder());
    const CommandResult r = q.execute("import_gltf", {{"path", "floor.glb"}});
    print_failure(r);
    CHECK(r.ok);
    const Object* floor = q.scene().find_by_name("Floor");
    CHECK(floor && floor->material.normal_map && floor->material.image_mapping == ImageMapping::UV);
    CHECK(q.execute("create_camera", {{"name", "Cam"}, {"location", {0, -0.01, 5}}, {"look_at", {0, 0, 0}}, {"lens", 60}}).ok);
    check_tilts(q, "on UVs after glTF");
    CHECK(std::abs(lit_from(q, 1, 0) - lit_from(p, 1, 0)) < 1.0);
}

void test_value_maps() {
    test::context = "roughness, metallic and emission maps";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 1}, {"color", "#c08040"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -5, 1}}, {"look_at", {0, 0, 0}}}).ok);
    CHECK(p.execute("set_environment", {{"sky", "studio"}, {"ambient", 1}, {"sun_strength", 3}}).ok);
    const auto shot = [&]() {
        ops::evaluate_modifiers(p.scene());
        return render::render(p.scene(), small());
    };
    // A grey map of 128 is roughness 128/255 times the value (set to 1 by giving the map alone).
    const std::string grey = solid_png("grey.png", 128, 128, 128), black = solid_png("black.png", 0, 0, 0);
    CHECK(p.execute("set_material", {{"name", "Ball"}, {"roughness", 128.0 / 255.0}, {"metallic", 0}}).ok);
    const render::RenderResult plain = shot();
    CHECK(p.execute("set_material", {{"name", "Ball"}, {"roughness_map", grey}}).ok);
    CHECK(std::abs(p.scene().find_by_name("Ball")->material.roughness - 1.0f) < 1e-6f);
    const render::RenderResult mapped = shot();
    std::printf("    roughness map against the same roughness: %.3f apart\n", mean_difference(plain, mapped));
    CHECK(mean_difference(plain, mapped) < 0.3);
    // A black metallic map makes a metal plain again.
    CHECK(p.execute("set_material", {{"name", "Ball"}, {"metallic_map", black}}).ok);
    CHECK(p.scene().find_by_name("Ball")->material.metallic == 1.0f);
    CHECK(mean_difference(plain, shot()) < 0.3);
    CHECK(p.execute("set_material", {{"name", "Ball"}, {"metallic_map", "none"}}).ok);
    CHECK(mean_difference(plain, shot()) > 3.0);  // now a copper-colored metal

    // An emission map colors the glow and the light it casts: a ball over a red-glowing floor.
    CommandProcessor e;
    CHECK(e.execute("create_primitive", {{"shape", "plane"}, {"name", "Glow"}, {"size", 6}, {"color", "#000000"}, {"roughness", 1}}).ok);
    CHECK(e.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 1}, {"location", {0, 0, 1.2}}, {"color", "#ffffff"}, {"roughness", 1}}).ok);
    CHECK(e.execute("create_camera", {{"name", "Cam"}, {"location", {0, -6, 1.2}}, {"look_at", {0, 0, 1.2}}}).ok);
    CHECK(e.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}}).ok);
    const std::string red = solid_png("red.png", 255, 0, 0);
    CommandResult r = e.execute("set_material", {{"name", "Glow"}, {"emission_map", red}, {"emission_strength", 4}});
    print_failure(r);
    CHECK(r.ok && e.scene().find_by_name("Glow")->material.emits());  // white glow when none was set
    ops::evaluate_modifiers(e.scene());
    render::RenderSettings settings = small();
    settings.width = 32;
    settings.height = 32;
    const render::RenderResult lit = render::render(e.scene(), settings);
    // The ball's underside, in the middle of the picture just below its center.
    const std::uint8_t* under = &lit.rgb[(static_cast<std::size_t>(21) * 32 + 16) * 3];
    std::printf("    under the ball over a red glow: %d %d %d\n", under[0], under[1], under[2]);
    CHECK(under[0] > 40 && under[1] < under[0] / 4 && under[2] < under[0] / 4);
    CHECK(e.execute("set_material", {{"name", "Glow"}, {"emission_map", black}}).ok);
    ops::evaluate_modifiers(e.scene());
    const render::RenderResult dark = render::render(e.scene(), settings);
    const std::uint8_t* unlit = &dark.rgb[(static_cast<std::size_t>(21) * 32 + 16) * 3];
    CHECK(unlit[0] < 3 && unlit[1] < 3 && unlit[2] < 3);  // a black glow lights nothing
}

// A floor with every map, set from separate files.
void mapped_floor(CommandProcessor& p) {
    floor_scene(p);
    const CommandResult r = p.execute("set_material", {{"name", "Floor"},
                                                       {"image", solid_png("color.png", 200, 180, 160)},
                                                       {"normal_map", solid_png("right.png", 204, 128, 230)},
                                                       {"normal_strength", 0.7},
                                                       {"roughness_map", solid_png("rough.png", 90, 90, 90, 8)},
                                                       {"metallic_map", solid_png("metal.png", 40, 40, 40)},
                                                       {"occlusion_map", solid_png("ao.png", 180, 180, 180)},
                                                       {"occlusion_strength", 0.5},
                                                       {"emission_map", solid_png("glow.png", 0, 20, 60)},
                                                       {"image_scale", 2}});
    print_failure(r);
    CHECK(r.ok);
}

void test_gltf_maps() {
    test::context = "texture maps in glTF";
    CommandProcessor p;
    mapped_floor(p);
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    // The JSON chunk: one material with every texture, roughness and metallic packed in one picture.
    const std::uint32_t length = glb[12] | (glb[13] << 8) | (glb[14] << 16) | (static_cast<std::uint32_t>(glb[15]) << 24);
    const json doc = json::parse(std::string(glb.begin() + 20, glb.begin() + 20 + length));
    const json& m = doc["materials"][0];
    CHECK(m["pbrMetallicRoughness"].contains("baseColorTexture") && m["pbrMetallicRoughness"].contains("metallicRoughnessTexture"));
    CHECK(m.contains("normalTexture") && std::abs(m["normalTexture"].value("scale", 1.0) - 0.7) < 1e-6);
    CHECK(m.contains("occlusionTexture") && std::abs(m["occlusionTexture"].value("strength", 1.0) - 0.5) < 1e-6);
    CHECK(m.contains("emissiveTexture") && m.contains("emissiveFactor"));
    CHECK(doc["images"].size() == 5);

    write(work_folder() / "maps.glb", glb);
    CommandProcessor q;
    q.set_export_directory(work_folder());
    const CommandResult r = q.execute("import_gltf", {{"path", "maps.glb"}});
    print_failure(r);
    CHECK(r.ok && !r.data.contains("warnings"));
    const Object* floor = q.scene().find_by_name("Floor");
    CHECK(floor != nullptr);
    if (!floor) return;
    const Material& a = floor->material;
    CHECK(a.image && a.normal_map && a.roughness_map && a.occlusion_map && a.emission_map);
    CHECK(a.roughness_map == a.metallic_map);  // one packed picture
    if (a.roughness_map) {
        const Image& packed = *a.roughness_map;
        CHECK(packed.width == 8 && packed.height == 8);  // the larger of the two
        CHECK(packed.rgba[1] == 90 && packed.rgba[2] == 40);  // green roughness, blue metallic
    }
    CHECK(std::abs(a.normal_strength - 0.7f) < 1e-6f && std::abs(a.occlusion_strength - 0.5f) < 1e-6f);
    CHECK(a.image_mapping == ImageMapping::UV);

    // Renders match: the same maps on the projection's UVs.
    for (CommandProcessor* c : {&p, &q}) {
        CHECK(c->execute("set_environment", {{"ambient", 0.5}, {"sun_strength", 3}, {"sun_direction", {1, 0.3, 0.6}}}).ok);
        ops::evaluate_modifiers(c->scene());
    }
    if (!q.scene().find_by_name("Cam")) CHECK(q.execute("create_camera", {{"name", "Cam"}, {"location", {0, -0.01, 5}}, {"look_at", {0, 0, 0}}, {"lens", 60}}).ok);
    const double apart = mean_difference(render::render(p.scene(), small()), render::render(q.scene(), small()));
    std::printf("    render before and after the round trip: %.2f apart\n", apart);
    CHECK(apart < 1.5);

    // A tint (glTF's base color factor with a picture) comes back and goes out again.
    const Object* f = q.scene().find_by_name("Floor");
    CHECK(f && f->material.image_tint == glm::vec3(1.0f));
}

void test_scene_files() {
    test::context = "texture maps in scene files";
    CommandProcessor p;
    mapped_floor(p);
    Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    const Object* floor = reopened.find_by_name("Floor");
    CHECK(floor != nullptr);
    if (!floor) return;
    const Material& m = floor->material;
    CHECK(m.normal_map && m.roughness_map && m.metallic_map && m.occlusion_map && m.emission_map && m.image);
    CHECK(m.roughness_map != m.metallic_map && m.roughness_map->width == 8);
    CHECK(std::abs(m.normal_strength - 0.7f) < 1e-6f && std::abs(m.occlusion_strength - 0.5f) < 1e-6f);
    CHECK(m.image_mapping == ImageMapping::Tile && std::abs(m.image_scale - 2.0f) < 1e-6f);
    // The live writer sends each picture once.
    io::LiveSceneWriter writer;
    io::LiveSceneReader reader;
    const Scene live = reader.read(writer.write(p.scene())).scene;
    CHECK(live.find_by_name("Floor") && live.find_by_name("Floor")->material.normal_map);
    const std::vector<std::uint8_t> again = writer.write(p.scene());
    CHECK(again.size() < 4000);  // no picture bytes the second time
    const Scene live2 = reader.read(again).scene;
    CHECK(live2.find_by_name("Floor") && live2.find_by_name("Floor")->material.emission_map);
}

void test_texture_transform() {
    test::context = "glTF texture transforms";
    // A square with a base color picture whose texture transform offsets, scales and turns its UVs.
    const auto file = [](const json& transform, const json& second) {
        json doc = {{"asset", {{"version", "2.0"}}}};
        std::vector<std::uint8_t> bin;
        const auto view = [&](const void* data, std::size_t bytes) {
            while (bin.size() % 4) bin.push_back(0);
            const std::size_t offset = bin.size();
            bin.insert(bin.end(), static_cast<const std::uint8_t*>(data), static_cast<const std::uint8_t*>(data) + bytes);
            doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}});
            return static_cast<int>(doc["bufferViews"].size() - 1);
        };
        const std::vector<float> positions{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
        const std::vector<float> uvs{0, 1, 1, 1, 1, 0, 0, 0};
        const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3};
        doc["accessors"] = json::array({{{"bufferView", view(positions.data(), 48)}, {"componentType", 5126}, {"count", 4}, {"type", "VEC3"},
                                         {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
                                        {{"bufferView", view(uvs.data(), 32)}, {"componentType", 5126}, {"count", 4}, {"type", "VEC2"}},
                                        {{"bufferView", view(indices.data(), 12)}, {"componentType", 5123}, {"count", 6}, {"type", "SCALAR"}}});
        std::vector<std::uint8_t> rgba(16, 255);
        const std::vector<std::uint8_t> png = io::encode_png_rgba(2, 2, rgba.data());
        doc["images"] = json::array({{{"bufferView", view(png.data(), png.size())}, {"mimeType", "image/png"}}});
        doc["textures"] = json::array({{{"source", 0}}});
        json base = {{"index", 0}};
        if (!transform.is_null()) base["extensions"]["KHR_texture_transform"] = transform;
        json material = {{"pbrMetallicRoughness", {{"baseColorTexture", base}}}};
        if (!second.is_null()) material["normalTexture"] = {{"index", 0}, {"extensions", {{"KHR_texture_transform", second}}}};
        doc["materials"] = json::array({material});
        doc["meshes"] = json::array({{{"primitives", json::array({{{"attributes", {{"POSITION", 0}, {"TEXCOORD_0", 1}}}, {"indices", 2}, {"material", 0}}})}}});
        doc["nodes"] = json::array({{{"mesh", 0}, {"name", "Square"}}});
        doc["scenes"] = json::array({{{"nodes", {0}}}});
        doc["scene"] = 0;
        while (bin.size() % 4) bin.push_back(0);
        doc["buffers"] = json::array({{{"byteLength", bin.size()}}});
        std::string text = doc.dump();
        while (text.size() % 4) text.push_back(' ');
        std::vector<std::uint8_t> out;
        const auto put = [&](std::uint32_t v) {
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        };
        put(0x46546C67);
        put(2);
        put(static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + bin.size()));
        put(static_cast<std::uint32_t>(text.size()));
        put(0x4E4F534A);
        out.insert(out.end(), text.begin(), text.end());
        put(static_cast<std::uint32_t>(bin.size()));
        put(0x004E4942);
        out.insert(out.end(), bin.begin(), bin.end());
        return out;
    };
    const json transform = {{"offset", {0.5, 0.25}}, {"scale", {2, 3}}, {"rotation", 1.5707963}};
    write(work_folder() / "transform.glb", file(transform, nullptr));
    CommandProcessor p;
    p.set_export_directory(work_folder());
    CommandResult r = p.execute("import_gltf", {{"path", "transform.glb"}});
    print_failure(r);
    CHECK(r.ok && !r.data.contains("warnings"));
    const Object* square = p.scene().find_by_name("Square");
    CHECK(square && square->mesh && square->mesh->uvs.size() == 4);
    if (square && square->mesh && square->mesh->uvs.size() == 4) {
        // glTF: uv' = offset + rotate(scale * uv), rotation turning u toward -v (clockwise in the picture)
        const auto expect = [](float u, float v) {
            const float c = std::cos(1.5707963f), s = std::sin(1.5707963f);
            const float x = 2 * u, y = 3 * v;
            return glm::vec2(0.5f + c * x + s * y, 0.25f - s * x + c * y);
        };
        const std::vector<glm::vec2> source{{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        float worst = 0.0f;
        for (std::size_t i = 0; i < 4; ++i) worst = std::max(worst, glm::length(square->mesh->uvs[i] - expect(source[i].x, source[i].y)));
        std::printf("    transformed UVs within %.6f\n", worst);
        CHECK(worst < 1e-5f);
    }
    // Two textures with different transforms: the first one is used, with a warning.
    write(work_folder() / "mixed.glb", file(transform, json{{"scale", {4, 4}}}));
    CommandProcessor q;
    q.set_export_directory(work_folder());
    r = q.execute("import_gltf", {{"path", "mixed.glb"}});
    CHECK(r.ok && r.data.contains("warnings") && r.data["warnings"].dump().find("texture transforms") != std::string::npos);
}

void test_arguments() {
    test::context = "texture map arguments";
    CommandProcessor p;
    floor_scene(p);
    const std::string right = solid_png("right.png", 204, 128, 230);
    CHECK(!p.execute("set_material", {{"name", "Floor"}, {"normal_map", right}, {"normal_strength", 11}}).ok);
    CHECK(!p.execute("set_material", {{"name", "Floor"}, {"normal_map", right}, {"pattern", "bricks"}}).ok);
    CHECK(!p.execute("set_material", {{"name", "Floor"}, {"normal_map", (work_folder() / "missing.png").string()}}).ok);
    CHECK(!p.execute("set_material", {{"name", "Floor"}, {"occlusion_strength", 2}}).ok);
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"roughness_map", right}, {"roughness", 0.4}}).ok);
    CHECK(std::abs(p.scene().find_by_name("Floor")->material.roughness - 0.4f) < 1e-6f);  // kept when given
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_map", right}}).ok);
    const CommandResult listed = p.execute("get_scene", {{"names", {"Floor"}}});
    CHECK(listed.ok && listed.data["objects"][0].contains("maps") && listed.data["objects"][0]["maps"].contains("normal"));
    // A pattern replaces the maps; "none" removes one.
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"pattern", "bricks"}}).ok);
    CHECK(!p.scene().find_by_name("Floor")->material.has_maps());
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"pattern", "none"}, {"normal_map", right}}).ok);
    CHECK(p.execute("set_material", {{"name", "Floor"}, {"normal_map", "none"}}).ok);
    CHECK(!p.scene().find_by_name("Floor")->material.has_maps());
    // Undo brings a map back.
    CHECK(p.execute("undo", json::object()).ok);
    CHECK(p.scene().find_by_name("Floor")->material.normal_map != nullptr);
}

}  // namespace

void run_phase37_tests() {
    test_tangents();
    test_normal_map_render();
    test_value_maps();
    test_gltf_maps();
    test_scene_files();
    test_texture_transform();
    test_arguments();
}
