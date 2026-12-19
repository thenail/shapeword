// Phase 45: previews and files, after comparing with Blender. glTF import keeps the file's
// hierarchy (parts hang from their parents, nodes that hold parts together become groups) and
// brings in lights, cameras and the sun.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <filesystem>
#include <fstream>
#include <string>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/io/png.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p45";
    std::filesystem::create_directories(dir);
    return dir;
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    std::fflush(stdout);
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    print_failure(r);
    return r;
}

glm::vec3 world_location(const CommandProcessor& p, const std::string& name) {
    const Object* o = p.scene().find_by_name(name);
    CHECK(o != nullptr);
    return o ? glm::vec3(p.scene().world_matrix(*o)[3]) : glm::vec3(0.0f);
}

const Object* parent_of(const CommandProcessor& p, const std::string& name) {
    const Object* o = p.scene().find_by_name(name);
    return o && o->parent ? p.scene().find(o->parent) : nullptr;
}

// A car body with a wheel hanging from it, a lamp, a spot, an area light and a camera, exported and
// read back: the same parents, lights and camera.
void test_round_trip() {
    test::context = "gltf import: hierarchy, lights, cameras";
    CommandProcessor p;
    p.set_export_directory(work_folder());
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Body"}, {"dimensions", {2, 1, 0.5}}, {"location", {1, 2, 0.6}}, {"rotation", {0, 0, 30}}});
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Wheel"}, {"location", {1.6, 1.2, 0.3}}, {"scale", {0.3, 0.3, 0.1}}});
    run(p, "set_parent", {{"names", {"Wheel"}}, {"parent", "Body"}});
    run(p, "create_light", {{"name", "Lamp"}, {"type", "point"}, {"location", {0, -3, 4}}, {"power", 600}, {"color", "#ffcc88"}});
    run(p, "create_light", {{"name", "Spot"}, {"type", "spot"}, {"location", {3, 0, 3}}, {"look_at", {0, 0, 0}}, {"spot_size", 60}, {"spot_blend", 0.3}});
    run(p, "create_light", {{"name", "Panel"}, {"type", "area"}, {"location", {-3, 0, 3}}, {"look_at", {0, 0, 0}}, {"size", 2}, {"size_y", 0.5}, {"power", 250}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {6, -6, 3}}, {"look_at", {1, 2, 0.5}}, {"lens", 35}});
    const glm::vec3 wheel = world_location(p, "Wheel"), cam = world_location(p, "Cam");
    run(p, "export_gltf", {{"path", "rig.glb"}, {"overwrite", true}});

    CommandProcessor q;
    q.set_export_directory(work_folder());
    q.scene().environment().sun_strength = 0.0f;
    const CommandResult in = run(q, "import_gltf", {{"path", "rig.glb"}});
    CHECK(in.data.value("lights", 0) == 3 && in.data.value("cameras", 0) == 1);
    CHECK(in.data.contains("sun") && q.scene().environment().sun_strength > 0.0f);  // the exported sun
    const Object* body = parent_of(q, "Wheel");
    CHECK(body != nullptr && body->name == "Body");
    CHECK(glm::distance(world_location(q, "Wheel"), wheel) < 1e-3f && glm::distance(world_location(q, "Cam"), cam) < 1e-3f);
    const Object* lamp = q.scene().find_by_name("Lamp");
    const Object* spot = q.scene().find_by_name("Spot");
    const Object* panel = q.scene().find_by_name("Panel");
    const Object* camera = q.scene().find_by_name("Cam");
    CHECK(lamp && lamp->type == ObjectType::Light && std::abs(lamp->light.power - 600.0f) < 0.5f);
    CHECK(lamp && std::abs(lamp->light.color.g - p.scene().find_by_name("Lamp")->light.color.g) < 1e-3f);
    CHECK(spot && spot->light.type == LightType::Spot && std::abs(spot->light.spot_size - 60.0f) < 0.1f &&
          std::abs(spot->light.spot_blend - 0.3f) < 1e-3f);
    CHECK(panel && panel->light.type == LightType::Area && std::abs(panel->light.size_y - 0.5f) < 1e-4f &&
          std::abs(panel->light.power - 250.0f) < 0.5f);
    CHECK(camera && camera->type == ObjectType::Camera && std::abs(camera->camera.lens - 35.0f) < 0.05f);
    // Aimed the same way: both look along their local -Z.
    const auto forward = [](const Scene& s, const char* name) {
        return glm::normalize(-glm::vec3(s.world_matrix(*s.find_by_name(name))[2]));
    };
    CHECK(glm::dot(forward(p.scene(), "Cam"), forward(q.scene(), "Cam")) > 0.9999f);
    CHECK(glm::dot(forward(p.scene(), "Spot"), forward(q.scene(), "Spot")) > 0.9999f);
    std::printf("  lamp %.1f W, spot %.1f deg, camera %.2f mm\n", lamp ? lamp->light.power : 0.0f,
                spot ? spot->light.spot_size : 0.0f, camera ? camera->camera.lens : 0.0f);
}

// A file whose root (not an upright turn) holds two parts becomes a group; a node with one part
// passes its place on to it; a directional light becomes the sun; an orthographic camera is skipped.
void test_groups() {
    test::context = "gltf import: groups and the sun";
    const json doc = {
        {"asset", {{"version", "2.0"}}},
        {"extensionsUsed", {"KHR_lights_punctual"}},
        {"extensions", {{"KHR_lights_punctual", {{"lights", {{{"type", "point"}, {"intensity", 100}},
                                                              {{"type", "directional"}, {"intensity", 4}, {"color", {1, 0.9, 0.8}}}}}}}}},
        {"cameras", {{{"type", "perspective"}, {"perspective", {{"yfov", 0.6}, {"znear", 0.05}}}},
                     {{"type", "orthographic"}, {"orthographic", {{"xmag", 1}, {"ymag", 1}, {"znear", 0.1}, {"zfar", 10}}}}}},
        {"nodes", {{{"name", "Rig"}, {"translation", {5, 0, 0}}, {"children", {1, 2}}},
                   {{"name", "Holder"}, {"translation", {0, 1, 0}}, {"children", {3}}},
                   {{"name", "Bulb"}, {"translation", {0, 2, 0}}, {"extensions", {{"KHR_lights_punctual", {{"light", 0}}}}}},
                   {{"name", "Eye"}, {"camera", 0}},
                   {{"name", "Sun"}, {"rotation", {-0.3826834, 0, 0, 0.9238795}}, {"extensions", {{"KHR_lights_punctual", {{"light", 1}}}}}},
                   {{"name", "Flat"}, {"camera", 1}}}},
        {"scenes", {{{"nodes", {0, 4, 5}}}}},
    };
    const std::filesystem::path path = work_folder() / "groups.gltf";
    std::ofstream(path) << doc.dump();
    CommandProcessor p;
    p.set_export_directory(work_folder());
    const CommandResult in = run(p, "import_gltf", {{"path", "groups.gltf"}});
    const Object* rig = p.scene().find_by_name("Rig");
    CHECK(rig != nullptr && rig->kind == "group" && !rig->mesh);
    CHECK(p.scene().find_by_name("Holder") == nullptr);  // one part: no group of its own
    const Object* eye = parent_of(p, "Eye");
    CHECK(eye != nullptr && eye->name == "Rig" && parent_of(p, "Bulb") == rig);
    // glTF +Y is Shapeword +Z: the camera is at (5, 0, 1), the bulb at (5, 0, 2).
    CHECK(glm::distance(world_location(p, "Eye"), glm::vec3(5, 0, 1)) < 1e-4f && glm::distance(world_location(p, "Bulb"), glm::vec3(5, 0, 2)) < 1e-4f);
    const Object* camera = p.scene().find_by_name("Eye");
    // A 0.6 rad vertical view at 16:9 is about 49 mm across 36 mm.
    CHECK(camera && std::abs(camera->camera.lens - 18.0f / std::tan(std::atan(std::tan(0.3f) * 16.0f / 9.0f))) < 0.05f &&
          std::abs(camera->camera.clip_start - 0.05f) < 1e-6f);
    const Environment& e = p.scene().environment();
    CHECK(std::abs(e.sun_strength - 4.0f) < 1e-5f && std::abs(e.sun_color.z - 0.8f) < 1e-5f);
    // Turned 45 degrees down about X from shining along -Y (glTF -Z): toward the sun is up and to -Y.
    CHECK(e.sun_direction.z > 0.69f && e.sun_direction.z < 0.72f && e.sun_direction.y < -0.69f);
    CHECK(p.scene().find_by_name("Flat") == nullptr && in.data.contains("warnings"));
    print_failure(in);
}

// An animated parent keeps its keys; the part that hangs from it needs none to follow.
void test_animated_parent() {
    test::context = "gltf import: animated parent";
    CommandProcessor p;
    p.set_export_directory(work_folder());
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Cart"}, {"location", {0, 0, 0.5}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Load"}, {"location", {0, 0, 1.5}}, {"radius", 0.5}});
    run(p, "set_parent", {{"names", {"Load"}}, {"parent", "Cart"}});
    run(p, "set_keyframe", {{"name", "Cart"}, {"time", 0}, {"location", {0, 0, 0.5}}});
    run(p, "set_keyframe", {{"name", "Cart"}, {"time", 2}, {"location", {4, 0, 0.5}}});
    run(p, "export_gltf", {{"path", "cart.glb"}, {"overwrite", true}});
    CommandProcessor q;
    q.set_export_directory(work_folder());
    run(q, "import_gltf", {{"path", "cart.glb"}});
    CHECK(parent_of(q, "Load") && parent_of(q, "Load")->name == "Cart");
    const Scene at_one = posed(q.scene(), 1.0f);
    const glm::vec3 load(at_one.world_matrix(*at_one.find_by_name("Load"))[3]);
    std::printf("  load at t=1 at x %.3f\n", load.x);
    CHECK(std::abs(load.x - 2.0f) < 0.02f && std::abs(load.z - 1.5f) < 1e-3f);
    const ObjectId cart = q.scene().find_by_name("Cart")->id, held = q.scene().find_by_name("Load")->id;
    bool cart_keyed = false, load_keyed = false;
    for (const Clip& clip : q.scene().clips()) {
        cart_keyed = cart_keyed || clip.tracks.count(cart) != 0;
        load_keyed = load_keyed || clip.tracks.count(held) != 0;
    }
    CHECK(cart_keyed && !load_keyed);
}

// A .glb made of a JSON document and one binary chunk.
std::vector<std::uint8_t> make_glb(const json& doc, const std::vector<std::uint8_t>& bin) {
    std::string text = doc.dump();
    while (text.size() % 4 != 0) text.push_back(' ');
    std::vector<std::uint8_t> padded = bin;
    while (padded.size() % 4 != 0) padded.push_back(0);
    std::vector<std::uint8_t> out;
    const auto u32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    };
    u32(0x46546C67);
    u32(2);
    u32(static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + padded.size()));
    u32(static_cast<std::uint32_t>(text.size()));
    u32(0x4E4F534A);
    out.insert(out.end(), text.begin(), text.end());
    u32(static_cast<std::uint32_t>(padded.size()));
    u32(0x004E4942);
    out.insert(out.end(), padded.begin(), padded.end());
    return out;
}

void append_floats(std::vector<std::uint8_t>& bin, const std::vector<float>& values) {
    const std::size_t at = bin.size();
    bin.resize(at + values.size() * 4);
    std::memcpy(bin.data() + at, values.data(), values.size() * 4);
}

io::BufferLoader no_files() {
    return [](const std::string&) -> std::vector<std::uint8_t> { throw std::invalid_argument("no files"); };
}

// Two triangles, one red and one blue by their vertex colors: one object whose palette picture gives
// each its color. A glass material with KHR_materials_volume: tinted by what is left across its thickness.
void test_vertex_colors_and_volume() {
    test::context = "gltf import: vertex colors, volume";
    std::vector<std::uint8_t> bin;
    append_floats(bin, {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1});  // positions
    append_floats(bin, {1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1});  // colors
    const json doc = {
        {"asset", {{"version", "2.0"}}},
        {"buffers", {{{"byteLength", bin.size()}}}},
        {"bufferViews", {{{"buffer", 0}, {"byteOffset", 0}, {"byteLength", 72}}, {{"buffer", 0}, {"byteOffset", 72}, {"byteLength", 72}}}},
        {"accessors", {{{"bufferView", 0}, {"componentType", 5126}, {"count", 6}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 1}}},
                       {{"bufferView", 1}, {"componentType", 5126}, {"count", 6}, {"type", "VEC3"}}}},
        {"materials", {{{"name", "Plain"}},
                       {{"name", "Glass"},
                        {"extensions", {{"KHR_materials_transmission", {{"transmissionFactor", 1}}},
                                        {"KHR_materials_volume", {{"thicknessFactor", 0.2}, {"attenuationDistance", 0.1}, {"attenuationColor", {0.5, 1, 1}}}}}}}}},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}, {"COLOR_0", 1}}}, {"material", 0}}}}},
                    {{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"material", 1}}}}}}},
        {"nodes", {{{"name", "Painted"}, {"mesh", 0}}, {{"name", "Glass"}, {"mesh", 1}, {"translation", {3, 0, 0}}}}},
        {"scenes", {{{"nodes", {0, 1}}}}},
    };
    const io::ImportResult r = io::import_gltf(make_glb(doc, bin), no_files());
    CHECK(r.objects.size() == 2);
    if (r.objects.size() != 2) return;
    const io::ImportedObject& painted = r.objects[0];
    const Material& m = painted.material;
    CHECK(m.image != nullptr && m.image_mapping == ImageMapping::UV && painted.mesh->uvs.size() == painted.mesh->positions.size());
    if (m.image && !painted.mesh->uvs.empty()) {
        const auto pixel = [&](glm::vec2 uv) {
            const int x = static_cast<int>(uv.x * static_cast<float>(m.image->width)), y = static_cast<int>(uv.y * static_cast<float>(m.image->height));
            return &m.image->rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(m.image->width) + static_cast<std::size_t>(x)) * 4];
        };
        const Mesh& mesh = *painted.mesh;
        const std::uint8_t* first = pixel(mesh.uvs[mesh.indices[0]]);
        const std::uint8_t* second = pixel(mesh.uvs[mesh.indices[3]]);
        CHECK(first[0] == 255 && first[2] == 0 && second[0] == 0 && second[2] == 255);
    }
    const Material& glass = r.objects[1].material;
    // Half the red is left after 0.1 m; across 0.2 m a quarter.
    CHECK(glass.transmission == 1.0f && std::abs(glass.base_color.r - 0.25f) < 1e-4f && std::abs(glass.base_color.g - 1.0f) < 1e-4f);
    std::printf("  palette %dx%d, glass red %.3f\n", m.image ? m.image->width : 0, m.image ? m.image->height : 0, glass.base_color.r);
}

std::string png(const char* name, int r, int g, int b, int alpha_left, int alpha_right) {
    std::vector<std::uint8_t> rgba(8 * 8 * 4);
    for (int i = 0; i < 64; ++i) {
        rgba[static_cast<std::size_t>(i) * 4] = static_cast<std::uint8_t>(r);
        rgba[static_cast<std::size_t>(i) * 4 + 1] = static_cast<std::uint8_t>(g);
        rgba[static_cast<std::size_t>(i) * 4 + 2] = static_cast<std::uint8_t>(b);
        rgba[static_cast<std::size_t>(i) * 4 + 3] = static_cast<std::uint8_t>(i % 8 < 4 ? alpha_left : alpha_right);
    }
    const std::vector<std::uint8_t> bytes = io::encode_png_rgba(8, 8, rgba.data());
    std::ofstream(work_folder() / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return name;
}

// OBJ materials: a cut-out leaf picture, a half-dissolved pane, a normal map and a height map, and
// a separate alpha picture; written back out with them.
void test_obj_maps() {
    test::context = "obj: alpha and texture maps";
    const std::filesystem::path dir = work_folder();
    png("leaf.png", 40, 160, 40, 0, 255);
    png("normal.png", 128, 128, 255, 255, 255);
    png("height.png", 90, 90, 90, 255, 255);
    png("mask.png", 255, 255, 255, 255, 255);
    png("rough.png", 200, 200, 200, 255, 255);
    {
        std::ofstream(dir / "maps.mtl") << "newmtl leaf\nKd 1 1 1\nmap_Kd leaf.png\n"
                                           "newmtl pane\nKd 0.8 0.9 1\nd 0.5\n"
                                           "newmtl bumpy\nKd 0.5 0.5 0.5\nmap_Bump -bm 0.7 normal.png\nmap_Pr rough.png\n"
                                           "newmtl heights\nKd 0.5 0.5 0.5\nbump height.png\n"
                                           "newmtl stencil\nKd 1 0 0\nmap_d mask.png\n";
        std::ofstream obj(dir / "maps.obj");
        obj << "mtllib maps.mtl\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n";
        for (const char* m : {"leaf", "pane", "bumpy", "heights", "stencil"}) obj << "o " << m << "\nusemtl " << m << "\nf 1/1 2/2 3/3 4/4\n";
    }
    CommandProcessor p;
    p.set_export_directory(dir);
    const CommandResult in = run(p, "import_mesh", {{"path", "maps.obj"}});
    const auto material = [&](const char* name) -> const Material* {
        const Object* o = p.scene().find_by_name(name);
        CHECK(o != nullptr);
        return o ? &o->material : nullptr;
    };
    const Material* leaf = material("leaf");
    const Material* pane = material("pane");
    const Material* bumpy = material("bumpy");
    const Material* heights = material("heights");
    const Material* stencil = material("stencil");
    CHECK(leaf && leaf->image && leaf->alpha_mode == AlphaMode::Mask);
    CHECK(pane && pane->alpha_mode == AlphaMode::Blend && std::abs(pane->opacity - 0.5f) < 1e-6f);
    CHECK(bumpy && bumpy->normal_map && std::abs(bumpy->normal_strength - 0.7f) < 1e-6f && bumpy->roughness_map);
    CHECK(heights && !heights->normal_map && in.data.dump().find("heights, not normals") != std::string::npos);
    // The mask, white everywhere, makes a picture of the red color that is solid: nothing to cut.
    CHECK(stencil && stencil->image && stencil->image->rgba[0] == 255 && stencil->image->rgba[1] == 0 && stencil->alpha_mode == AlphaMode::Opaque);

    run(p, "export_mesh", {{"path", "maps_out.obj"}, {"overwrite", true}});
    std::ifstream file(dir / "maps_out.mtl");
    const std::string mtl((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(mtl.find("map_d ") != std::string::npos && mtl.find("norm ") != std::string::npos && mtl.find("d 0.5") != std::string::npos &&
          mtl.find("map_Pr ") != std::string::npos);
}

// A mirrored picture on the model's own coordinates keeps its wrap mode through glTF and a saved
// scene; small meshes are indexed with 16-bit numbers.
void test_wrap_and_small_indices() {
    test::context = "gltf: wrap modes, 16-bit indices";
    const std::filesystem::path dir = work_folder();
    png("tile.png", 200, 100, 50, 255, 255);
    CommandProcessor p;
    p.set_export_directory(dir);
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 2}});
    run(p, "add_modifier", {{"name", "Floor"}, {"type", "uv_project"}, {"projection", "box"}});
    run(p, "apply_modifiers", {{"name", "Floor"}});
    run(p, "set_material", {{"name", "Floor"}, {"image", (dir / "tile.png").string()}, {"image_mapping", "uv"}, {"image_wrap", "mirror"}});
    CHECK(!p.execute("set_material", {{"name", "Floor"}, {"image_wrap", "twice"}}).ok);
    const json shown = run(p, "get_scene", {{"names", {"Floor"}}}).data;
    CHECK(shown.dump().find("\"wrap\":\"mirror\"") != std::string::npos);
    run(p, "export_gltf", {{"path", "wrap.glb"}, {"overwrite", true}});
    std::ifstream file(dir / "wrap.glb", std::ios::binary);
    const std::string glb((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(glb.find("33648") != std::string::npos);  // a mirrored sampler
    CHECK(glb.find("\"componentType\":5123,\"count\":6") != std::string::npos);  // the plane's indices, 16-bit
    CommandProcessor q;
    q.set_export_directory(dir);
    run(q, "import_gltf", {{"path", "wrap.glb"}});
    const Object* floor = q.scene().find_by_name("Floor");
    CHECK(floor && floor->material.image_wrap == ImageWrap::Mirror && floor->mesh->triangle_count() == 2);
    run(q, "save_scene", {{"path", "wrap.shapeword"}, {"overwrite", true}});
    CommandProcessor r;
    r.set_export_directory(dir);
    run(r, "open_scene", {{"path", "wrap.shapeword"}});
    const Object* again = r.scene().find_by_name("Floor");
    CHECK(again && again->material.image_wrap == ImageWrap::Mirror);
}

}  // namespace

void run_phase45_tests() {
    test_round_trip();
    test_groups();
    test_animated_parent();
    test_vertex_colors_and_volume();
    test_obj_maps();
    test_wrap_and_small_indices();
}
