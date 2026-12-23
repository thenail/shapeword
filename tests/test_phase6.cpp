// Phase 6: text, lights and cameras, image textures, animation.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/fonts.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/text.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void test_text() {
    test::context = "text";
    const std::vector<io::FontFace>& fonts = io::installed_fonts();
    const io::FontFace* face = io::find_font(fonts, "");
    if (face == nullptr) {
        std::printf("note: no fonts installed, text tests skipped\n");
        return;
    }
    CHECK(io::find_font(fonts, "no such font at all") == nullptr);
    CHECK(io::find_font(fonts, face->family) != nullptr);
    // Case, spaces and hyphens do not matter.
    std::string shouted = face->full_name;
    for (char& c : shouted) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    CHECK(io::find_font(fonts, shouted) != nullptr);

    const std::vector<std::uint8_t> file = read_bytes(face->file);
    ops::TextOptions options;
    options.text = "H";
    options.size = 1.0f;
    options.depth = 0.2f;
    options.align = ops::TextAlign::Left;
    ops::TextResult h = ops::make_text(file, face->index, options);
    Bounds b = h.mesh.bounds();
    CHECK(ops::is_closed(h.mesh) && ops::signed_volume(h.mesh) > 0.0);
    CHECK(test::approx(b.min.z, 0.0f) && test::approx(b.max.z, 0.2f));
    CHECK(b.min.y > -0.01f && b.max.y > 0.6f && b.max.y < 0.8f);  // capitals sit on the baseline, ~0.7 em tall
    CHECK(b.min.x >= 0.0f);

    // "o" has a hole: less volume than the same outline filled.
    options.text = "o";
    const ops::TextResult o = ops::make_text(file, face->index, options);
    CHECK(ops::is_closed(o.mesh));
    const Bounds ob = o.mesh.bounds();
    CHECK(ops::signed_volume(o.mesh) < 0.7 * ob.size().x * ob.size().y * ob.size().z);

    // Alignment, lines and missing letters.
    options.text = "Hi there";
    options.align = ops::TextAlign::Right;
    CHECK(ops::make_text(file, face->index, options).mesh.bounds().max.x <= 0.001f);
    options.align = ops::TextAlign::Center;
    b = ops::make_text(file, face->index, options).mesh.bounds();
    CHECK(std::abs(b.min.x + b.max.x) < 0.15f);
    options.text = "Hi there   ";  // trailing spaces do not shift centered text
    const Bounds padded = ops::make_text(file, face->index, options).mesh.bounds();
    CHECK(test::approx(padded.min, b.min) && test::approx(padded.max, b.max));
    options.text = "A\nB";
    b = ops::make_text(file, face->index, options).mesh.bounds();
    CHECK(b.min.y < -0.9f);  // the second line is below the first
    options.vertical_align = ops::TextVerticalAlign::Center;
    b = ops::make_text(file, face->index, options).mesh.bounds();
    CHECK(test::approx(b.center().y, 0.0f));
    options.vertical_align = ops::TextVerticalAlign::Baseline;
    options.text = "A\xF4\x8F\xBF\xBD" "B\xFF";  // a private-use letter no font has, then a broken byte
    const ops::TextResult missing = ops::make_text(file, face->index, options);
    CHECK(missing.missing.size() == 2);

    options.text = "   ";
    CHECK(test::throws_invalid_argument([&] { ops::make_text(file, face->index, options); }));
    options.text = "A";
    options.size = 0.0f;
    CHECK(test::throws_invalid_argument([&] { ops::make_text(file, face->index, options); }));
    const std::vector<std::uint8_t> junk(100, 7);
    options.size = 1.0f;
    CHECK(test::throws_invalid_argument([&] { ops::make_text(junk, 0, options); }));

    CommandProcessor p;
    CommandResult r = p.execute("create_text", {{"text", "Sign"}, {"size", 0.5}, {"rotation", {90, 0, 0}}});
    CHECK(r.ok && r.data["created"]["name"] == "Text" && r.data["created"]["kind"] == "text");
    CHECK(r.ok && r.data["font"] == face->full_name);
    r = p.execute("create_text", {{"text", "x"}, {"font", "no such font at all"}});
    CHECK(!r.ok && contains(error_of(r), "list_fonts"));
    r = p.execute("list_fonts", {{"filter", face->family}});
    CHECK(r.ok && r.data["family_count"].get<int>() >= 1 && r.data["families"][0].contains("styles"));
}

glm::vec3 vec(const json& a) {
    return glm::vec3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
}

void test_lights_and_cameras() {
    test::context = "lights and cameras";
    // look_at_rotation turns -Z toward the target and keeps +Y up.
    for (const auto& [from, to] : {std::pair{glm::vec3(0, -5, 1), glm::vec3(0, 0, 1)}, std::pair{glm::vec3(3, 2, 4), glm::vec3(-1, 0, 0)},
                                   std::pair{glm::vec3(0, 0, 5), glm::vec3(0, 0, 0)}, std::pair{glm::vec3(1, 1, 0), glm::vec3(1, 1, 9)}}) {
        Transform t;
        t.translation = from;
        t.rotation = look_at_rotation(from, to);
        const glm::mat4 m = t.matrix();
        const glm::vec3 forward = glm::vec3(m * glm::vec4(0, 0, -1, 0));
        CHECK(test::approx(forward, glm::normalize(to - from), 1e-4f));
        const glm::vec3 up = glm::vec3(m * glm::vec4(0, 1, 0, 0));
        CHECK(std::abs(forward.z) > 0.999f || up.z > 0.0f);
    }
    CHECK(test::approx(look_at_rotation(glm::vec3(0, -5, 0), glm::vec3(0, 0, 0)), glm::vec3(90, 0, 0), 1e-3f));  // Blender's front camera

    Camera lens;  // 50 mm: 39.6 degrees across a 36 mm sensor
    CHECK(test::approx(glm::degrees(vertical_fov(lens, 1.0f)), 39.5978f, 1e-3f));
    CHECK(test::approx(std::tan(vertical_fov(lens, 2.0f) * 0.5f), 0.18f, 1e-4f));
    CHECK(test::approx(glm::degrees(vertical_fov(lens, 0.5f)), 39.5978f, 1e-3f));  // portrait: the sensor runs vertically

    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {0, 0, 1}}}).ok);
    CommandResult r = p.execute("create_light", {});
    CHECK(r.ok && r.data["created"]["name"] == "Light" && r.data["created"]["type"] == "light");
    CHECK(r.ok && vec(r.data["created"]["location"]) == glm::vec3(0, 0, 3));
    CHECK(r.ok && test::approx(vec(r.data["created"]["direction"]), glm::vec3(0, 0, -1)));
    CHECK(r.ok && r.data["created"]["light"]["power"] == 1000.0 && !r.data["created"].contains("color"));
    r = p.execute("create_light", {{"name", "Spot"}, {"type", "spot"}, {"location", {0, -4, 1}}, {"look_at", "Box"},
                                   {"spot_size", 30}, {"color", "#ff0000"}});
    CHECK(r.ok && r.data["created"]["kind"] == "spot_light" && r.data["created"]["light"]["spot_size"] == 30.0);
    CHECK(r.ok && test::approx(vec(r.data["created"]["direction"]), glm::vec3(0, 1, 0)));
    r = p.execute("set_light", {{"name", "Spot"}, {"type", "point"}, {"power", 50}});
    CHECK(r.ok && r.data["updated"]["kind"] == "point_light" && r.data["updated"]["light"]["power"] == 50.0);
    r = p.execute("set_light", {{"name", "Spot"}, {"power", -1}});
    CHECK(!r.ok && contains(error_of(r), "'power' must be between 0"));
    r = p.execute("set_light", {{"name", "Box"}, {"power", 5}});
    CHECK(!r.ok && contains(error_of(r), "is a mesh, not a light"));
    r = p.execute("create_light", {{"rotation", {0, 0, 0}}, {"look_at", {1, 1, 1}}});
    CHECK(!r.ok && contains(error_of(r), "not both"));
    r = p.execute("create_light", {{"location", {1, 1, 1}}, {"look_at", {1, 1, 1}}});
    CHECK(!r.ok && contains(error_of(r), "own location"));
    r = p.execute("set_material", {{"names", {"Light"}}, {"color", "#ffffff"}});
    CHECK(!r.ok && contains(error_of(r), "set_light"));
    r = p.execute("add_modifier", {{"name", "Light"}, {"type", "array"}, {"count", 2}});
    CHECK(!r.ok && contains(error_of(r), "modifiers shape meshes"));
    r = p.execute("set_transform", {{"name", "Box"}, {"look_at", {0, 0, 0}}});
    CHECK(!r.ok && contains(error_of(r), "lights and cameras"));
    r = p.execute("set_transform", {{"name", "Light"}, {"location", {5, 0, 1}}, {"look_at", "Box"}});
    CHECK(r.ok && test::approx(vec(r.data["updated"]["direction"]), glm::vec3(-1, 0, 0)));
    r = p.execute("duplicate_object", {{"name", "Spot"}});
    CHECK(r.ok);
    CHECK(p.scene().find_by_name("Spot.001") != nullptr && p.scene().find_by_name("Spot.001")->type == ObjectType::Light);

    // Cameras: the default one sits where Blender's does and looks at the origin; the first is active.
    r = p.execute("create_camera", {});
    CHECK(r.ok && r.data["created"]["camera"]["active"] == true && r.data["created"]["camera"]["lens"] == 50.0);
    CHECK(r.ok && test::approx(vec(r.data["created"]["direction"]), -glm::normalize(glm::vec3(7.36f, -6.93f, 4.96f)), 1e-3f));
    r = p.execute("create_camera", {{"name", "Close"}, {"location", {0, -3, 1}}, {"look_at", {0, 0, 1}}, {"lens", 85}});
    CHECK(r.ok && r.data["created"]["camera"]["active"] == false);
    CHECK(p.execute("set_camera", {{"name", "Close"}, {"active", true}}).ok);
    CHECK(p.execute("get_scene", {}).data["active_camera"] == "Close");
    r = p.execute("set_camera", {{"name", "Close"}, {"clip_start", 5}, {"clip_end", 2}});
    CHECK(!r.ok && contains(error_of(r), "clip_start"));
    CHECK(p.scene().find_by_name("Close")->camera.clip_start == 0.1f);  // nothing changed
    CHECK(p.execute("delete_objects", {{"names", {"Close"}}}).ok);
    CHECK(p.execute("get_scene", {}).data["active_camera"] == "Camera");  // falls back to the remaining one

    // Environment.
    r = p.execute("set_environment", {{"sun_strength", 0}, {"ambient", 0.2}, {"background", "#000000"}, {"sun_direction", {0, 0, 2}}});
    CHECK(r.ok && r.data["environment"]["sun_strength"] == 0.0 && r.data["environment"]["background"] == "#000000");
    CHECK(r.ok && vec(r.data["environment"]["sun_direction"]) == glm::vec3(0, 0, 1));
    CHECK(!p.execute("set_environment", {{"sun_direction", {0, 0, 0}}}).ok);
    CHECK(!p.execute("set_environment", {{"ambient", 11}}).ok);
    CHECK(!p.execute("set_environment", {}).ok);
    CHECK(p.execute("undo", {}).ok);
    CHECK(p.execute("get_scene", {}).data["environment"]["sun_strength"] == 3.0);
}

json glb_json(const std::vector<std::uint8_t>& glb) {
    std::uint32_t length = 0;
    std::memcpy(&length, glb.data() + 12, 4);
    return json::parse(std::string(reinterpret_cast<const char*>(glb.data()) + 20, length));
}

void test_light_export() {
    test::context = "light export";
    CommandProcessor p;
    CHECK(p.execute("create_light", {{"name", "Lamp"}, {"type", "spot"}, {"power", 100}, {"spot_size", 60}, {"spot_blend", 0.5}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"lens", 50}}).ok);
    CHECK(p.execute("set_environment", {{"sun_direction", {0, -1, 1}}, {"sun_strength", 4}}).ok);
    const json doc = glb_json(io::export_glb(p.scene()));
    CHECK(doc["extensionsUsed"] == json::array({"KHR_lights_punctual"}));
    const json& lights = doc["extensions"]["KHR_lights_punctual"]["lights"];
    CHECK(lights.size() == 2 && lights[0]["type"] == "spot" && lights[1]["type"] == "directional");
    CHECK(test::approx(lights[0]["intensity"].get<float>(), 100.0f * 683.0f / (4.0f * 3.14159265f), 0.01f));
    CHECK(test::approx(lights[0]["spot"]["outerConeAngle"].get<float>(), glm::radians(30.0f)));
    CHECK(test::approx(lights[0]["spot"]["innerConeAngle"].get<float>(), glm::radians(15.0f)));
    CHECK(lights[1]["intensity"] == 4.0);
    CHECK(doc["cameras"].size() == 1 && doc["cameras"][0]["type"] == "perspective");
    CHECK(test::approx(doc["cameras"][0]["perspective"]["yfov"].get<float>(), vertical_fov(Camera{}, 16.0f / 9.0f)));
    CHECK(!doc.contains("meshes"));
    // The sun's node shines along its -Z axis, away from the sun.
    for (const json& node : doc["nodes"]) {
        if (node.value("name", "") != "Sun") continue;
        const json& r = node["rotation"];
        const glm::quat q(r[3].get<float>(), r[0].get<float>(), r[1].get<float>(), r[2].get<float>());
        CHECK(test::approx(q * glm::vec3(0, 0, -1), glm::normalize(glm::vec3(0, 1, -1)), 1e-4f));
    }
    CHECK(doc["nodes"][2].contains("camera"));
}

void test_images() {
    test::context = "images";
    // A 2 x 2 PNG: red, green / blue, white (top row first).
    const std::uint8_t pixels[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    std::vector<std::uint8_t> png = io::encode_png_rgba(2, 2, pixels);
    const std::shared_ptr<const Image> image = io::decode_image(png, "tiny.png");
    CHECK(image->width == 2 && image->height == 2 && image->mime_type == "image/png" && image->encoded == png);
    CHECK(image->rgba == std::vector<std::uint8_t>(std::begin(pixels), std::end(pixels)));
    CHECK(test::throws_invalid_argument([] { io::decode_image({'n', 'o', 't', ' ', 'a', 'n', ' ', 'i', 'm', 'a', 'g', 'e'}, "x"); }));
    std::vector<std::uint8_t> truncated(png.begin(), png.begin() + 40);
    CHECK(test::throws_invalid_argument([&] { io::decode_image(truncated, "cut.png"); }));
    const std::vector<std::uint8_t> wide_pixels(9000 * 4, 128);
    CHECK(test::throws_invalid_argument([&] { io::decode_image(io::encode_png_rgba(9000, 1, wide_pixels.data()), "wide.png"); }));

    // Projection: upright and readable from outside every side of a 2 m cube; fit spans each side.
    Bounds cube;
    cube.expand(glm::vec3(-1));
    cube.expand(glm::vec3(1));
    const auto fit = [&](glm::vec3 p, glm::vec3 n) { return ops::image_uv(p, n, ImageMapping::Fit, 1.0f, 1.0f, cube); };
    const auto approx2 = [](glm::vec2 a, glm::vec2 b) { return test::approx(a.x, b.x) && test::approx(a.y, b.y); };
    CHECK(approx2(fit({-1, -1, 1}, {0, -1, 0}), {0, 0}));   // front: top left
    CHECK(approx2(fit({1, -1, -1}, {0, -1, 0}), {1, 1}));   // front: bottom right
    CHECK(approx2(fit({1, -1, 1}, {1, 0, 0}), {0, 0}));     // right side, seen from +X
    CHECK(approx2(fit({1, 1, 1}, {0, 1, 0}), {0, 0}));      // back, seen from +Y
    CHECK(approx2(fit({-1, 1, 1}, {-1, 0, 0}), {0, 0}));    // left, seen from -X
    CHECK(approx2(fit({-1, 1, 1}, {0, 0, 1}), {0, 0}));     // top, +Y up
    CHECK(approx2(fit({1, 1, -1}, {0, 0, -1}), {0, 0}));    // bottom, seen from below
    // Tile keeps the image's shape: an image twice as tall as wide repeats every 0.5 x 1 m here.
    CHECK(approx2(ops::image_uv({0.5f, -1, 0.25f}, {0, -1, 0}, ImageMapping::Tile, 0.5f, 2.0f, cube), {1.0f, -0.25f}));

    // Commands read files from the processor's folder.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_image_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    {
        std::ofstream(dir / "tiny.png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        std::ofstream(dir / "notes.txt") << "hello";
    }
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "A"}, {"image", "tiny.png"}, {"image_mapping", "fit"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "B"}, {"pattern", "wood"}}).ok);
    CommandResult r = p.execute("set_material", {{"names", {"B"}}, {"image", "tiny.png"}, {"image_scale", 2}});
    CHECK(r.ok && r.data["updated"][0]["image"]["file"] == "tiny.png" && r.data["updated"][0]["image"]["scale"] == 2.0);
    CHECK(r.ok && !r.data["updated"][0].contains("pattern"));  // the picture replaces the pattern
    CHECK(p.scene().find_by_name("A")->material.image == p.scene().find_by_name("B")->material.image);  // decoded once
    r = p.execute("set_material", {{"names", {"A"}}, {"pattern", "bricks"}});
    CHECK(r.ok && !p.scene().find_by_name("A")->material.image);
    CHECK(p.execute("set_material", {{"names", {"B"}}, {"image", "none"}}).ok && !p.scene().find_by_name("B")->material.image);
    r = p.execute("set_material", {{"names", {"B"}}, {"image", "tiny.png"}, {"pattern", "wood"}});
    CHECK(!r.ok && contains(error_of(r), "not both"));
    r = p.execute("set_material", {{"names", {"B"}}, {"image", "notes.txt"}});
    CHECK(!r.ok && contains(error_of(r), "not a PNG or JPEG"));
    r = p.execute("set_material", {{"names", {"B"}}, {"image", "missing.png"}});
    CHECK(!r.ok && contains(error_of(r), "cannot read image"));
    r = p.execute("set_material", {{"names", {"B"}}, {"image_mapping", "sideways"}});
    CHECK(!r.ok && contains(error_of(r), "tile, fit or uv"));

    // Export embeds the original file; fit uses clamped edges. Import brings the picture back on
    // the exported texture coordinates.
    CHECK(p.execute("set_material", {{"names", {"A"}}, {"image", "tiny.png"}, {"image_mapping", "fit"}}).ok);
    CHECK(p.execute("delete_objects", {{"names", {"B"}}}).ok);
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    const json doc = glb_json(glb);
    CHECK(doc["images"].size() == 1 && doc["images"][0]["mimeType"] == "image/png");
    CHECK(doc["samplers"].size() == 2 && doc["samplers"][1]["wrapS"] == 33071 && doc["textures"][0]["sampler"] == 1);
    CHECK(doc["meshes"][0]["primitives"][0]["attributes"].contains("TEXCOORD_0"));
    const io::ImportResult back = io::import_gltf(glb, {});
    CHECK(back.objects.size() == 1 && back.warnings.empty());
    CHECK(back.objects[0].material.image && back.objects[0].material.image_mapping == ImageMapping::UV);
    CHECK(back.objects[0].material.image && back.objects[0].material.image->rgba == image->rgba);
    CHECK(back.objects[0].mesh->uvs.size() == back.objects[0].mesh->positions.size());
    CHECK(back.objects[0].mesh->validate().empty());

    // Moving or copying a mesh keeps its uvs; joining one with uvs to one without drops them.
    Mesh with = *back.objects[0].mesh;
    CHECK(ops::transformed(with, glm::mat4(2.0f)).uvs.size() == with.positions.size());
    CHECK(ops::array(with, 3, glm::vec3(1, 0, 0)).uvs.size() == with.positions.size() * 3);
    Mesh joined = with;
    ops::append(joined, ops::make_cube());
    CHECK(joined.uvs.empty() && joined.validate().empty());
    std::filesystem::remove_all(dir);
}


void test_animation() {
    test::context = "animation";
    // Sampling: holds outside the keys, hits the keys exactly, and smooth keys never overshoot.
    std::vector<Keyframe> keys;
    CHECK(test::approx(sample(keys, 1.0f, glm::vec3(7)), glm::vec3(7)));
    set_keyframe(keys, {2.0f, glm::vec3(10, 0, 0), Interpolation::Smooth});
    set_keyframe(keys, {0.0f, glm::vec3(0), Interpolation::Smooth});
    set_keyframe(keys, {1.0f, glm::vec3(9, 0, 0), Interpolation::Smooth});
    CHECK(keys.size() == 3 && keys[0].time == 0.0f && keys[2].time == 2.0f);
    set_keyframe(keys, {1.0004f, glm::vec3(9.5f, 0, 0), Interpolation::Smooth});  // replaces the key at 1
    CHECK(keys.size() == 3 && keys[1].value.x == 9.5f);
    CHECK(test::approx(sample(keys, -1.0f, glm::vec3(0)), glm::vec3(0)));
    CHECK(test::approx(sample(keys, 5.0f, glm::vec3(0)), glm::vec3(10, 0, 0)));
    CHECK(test::approx(sample(keys, 1.0004f, glm::vec3(0)).x, 9.5f, 1e-3f));
    float previous = -1.0f;
    bool monotonic = true;
    for (int i = 0; i <= 200; ++i) {
        const float x = sample(keys, i * 0.01f, glm::vec3(0)).x;
        monotonic = monotonic && x >= previous - 1e-5f && x <= 10.0f + 1e-5f;
        previous = x;
    }
    CHECK(monotonic);
    // Smooth eases out of the first key: slower near it than linear would be.
    CHECK(sample(keys, 0.1f, glm::vec3(0)).x < 0.95f);
    std::vector<Keyframe> linear = {{0.0f, glm::vec3(0), Interpolation::Linear}, {2.0f, glm::vec3(4), Interpolation::Linear}};
    CHECK(test::approx(sample(linear, 0.5f, glm::vec3(0)), glm::vec3(1)));
    std::vector<Keyframe> step = {{0.0f, glm::vec3(0), Interpolation::Step}, {1.0f, glm::vec3(4), Interpolation::Step}};
    CHECK(test::approx(sample(step, 0.999f, glm::vec3(0)), glm::vec3(0)));
    CHECK(test::approx(sample(step, 1.0f, glm::vec3(0)), glm::vec3(4)));

    // Commands.
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    CHECK(!p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}}).ok);
    CHECK(contains(error_of(p.execute("set_keyframe", {{"name", "Box"}, {"time", -1}, {"location", {0, 0, 0}}})), "time"));
    CHECK(!p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {0, 0, 0}}, {"interpolation", "bouncy"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {0, 0, 0}}}).ok);
    CommandResult r = p.execute("set_keyframe", {{"name", "Box"}, {"time", 2}, {"location", {4, 0, 0}}, {"rotation", {0, 0, 90}}, {"interpolation", "linear"}});
    CHECK(r.ok && r.data["keyed"].size() == 2 && r.data["animation_end"] == 2.0f);
    CHECK(p.scene().animation_end() == 2.0f);
    json box = p.execute("get_scene").data["objects"][0];
    CHECK(box["animation"]["location"].size() == 2 && box["animation"]["rotation"].size() == 1);
    CHECK(box["location"] == json::array({0.0, 0.0, 0.0}));  // the rest pose is unchanged
    // Time is not an undo step, but it is shown.
    const std::size_t depth = p.undo_depth();
    CHECK(p.execute("set_time", {{"time", 2}}).ok && p.undo_depth() == depth && p.scene().time() == 2.0f);
    json scene = p.execute("get_scene").data;
    CHECK(scene["time"] == 2.0f && scene["animation_end"] == 2.0f);
    CHECK(scene["objects"][0]["animation"]["at_scene_time"]["location"] == json::array({4.0, 0.0, 0.0}));
    const Scene posed_scene = posed(p.scene(), 1.0f);
    CHECK(test::approx(posed_scene.objects()[0].transform.translation, glm::vec3(2, 0, 0), 1e-3f));
    CHECK(test::approx(posed_scene.objects()[0].transform.rotation.z, 90.0f));  // single key holds
    // set_transform warns when it changes an animated channel.
    r = p.execute("set_transform", {{"name", "Box"}, {"location", {1, 1, 1}}});
    CHECK(r.ok && r.data.contains("warnings"));
    CHECK(!p.execute("set_transform", {{"name", "Box"}, {"scale", {2, 2, 2}}}).data.contains("warnings"));
    // Cameras can be aimed per key.
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -10, 2}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Cam"}, {"time", 1}, {"location", {10, 0, 2}}, {"look_at", "Box"}}).ok);
    const Object* cam = p.scene().find_by_name("Cam");
    CHECK(cam != nullptr && cam->animation.rotation.size() == 1 && cam->animation.location.size() == 1);
    if (cam != nullptr) {
        const Transform t = animated_transform(cam->transform, cam->animation, 1.0f);
        const glm::vec3 forward = glm::vec3(t.matrix() * glm::vec4(0, 0, -1, 0));
        CHECK(forward.x < -0.9f);  // looks back toward the box from +X
    }
    // Deleting keys.
    CHECK(!p.execute("delete_keyframes", {{"name", "Box"}, {"time", 5}}).ok);
    r = p.execute("delete_keyframes", {{"name", "Box"}, {"channel", "location"}, {"time", 2}});
    CHECK(r.ok && r.data["removed"] == 1);
    CHECK(p.execute("delete_keyframes", {{"name", "Cam"}}).ok && p.scene().find_by_name("Cam")->animation.empty());
    CHECK(p.execute("undo").ok && !p.scene().find_by_name("Cam")->animation.empty());

    // Export: one animation with a channel per keyed property; rotation as unit quaternions.
    CommandProcessor e;
    CHECK(e.execute("create_primitive", {{"shape", "cube"}, {"name", "Mover"}}).ok);
    CHECK(e.execute("set_keyframe", {{"name", "Mover"}, {"time", 0}, {"location", {0, 0, 0}}, {"rotation", {0, 0, 0}}}).ok);
    CHECK(e.execute("set_keyframe", {{"name", "Mover"}, {"time", 1}, {"location", {2, 0, 0}}, {"rotation", {0, 0, 180}}}).ok);
    CHECK(e.execute("create_light", {{"name", "Blink"}}).ok);
    CHECK(e.execute("set_keyframe", {{"name", "Blink"}, {"time", 0}, {"location", {0, 0, 3}}, {"interpolation", "step"}}).ok);
    CHECK(e.execute("set_keyframe", {{"name", "Blink"}, {"time", 0.5}, {"location", {0, 0, 5}}, {"interpolation", "step"}}).ok);
    const std::vector<std::uint8_t> glb = io::export_glb(e.scene());
    const json doc = glb_json(glb);
    CHECK(doc["animations"].size() == 1);
    const json& anim = doc["animations"][0];
    CHECK(anim["channels"].size() == 3);
    bool step_found = false;
    for (const json& channel : anim["channels"]) {
        const json& sampler = anim["samplers"][channel["sampler"].get<int>()];
        const json& input = doc["accessors"][sampler["input"].get<int>()];
        if (sampler["interpolation"] == "STEP") {
            step_found = true;
            CHECK(input["count"] == 2 && channel["target"]["path"] == "translation");
        } else {
            CHECK(input["count"].get<int>() >= 31);  // baked at 30 fps over one second
            CHECK(input["max"][0] == 1.0f);
        }
        if (channel["target"]["path"] == "rotation") CHECK(doc["accessors"][sampler["output"].get<int>()]["type"] == "VEC4");
    }
    CHECK(step_found);
    // Imported again (phases 33-34), the motion comes back as a clip, the half turn without a jump.
    const io::ImportResult back = io::import_gltf(glb, {});
    CHECK(back.warnings.empty() && back.animations.size() == 1 && back.clips.size() == 1 && back.play == 0);
    const ClipTrack* moved = nullptr;
    for (const auto& [index, track] : back.clips[0].tracks) {
        if (back.objects[index].name == "Mover") moved = &track;
    }
    CHECK(moved != nullptr);
    if (moved != nullptr) {
        CHECK(glm::length(sample(moved->location, 1.0f, {}) - glm::vec3(2, 0, 0)) < 1e-4f);
        CHECK(std::abs(sample(moved->rotation, 1.0f, {}).z - 180.0f) < 1e-2f && std::abs(sample(moved->rotation, 0.5f, {}).z - 90.0f) < 1.0f);
    }
}

void test_revisions() {
    test::context = "revisions";
    CommandProcessor p;
    // Every result reports the revision; reads do not change it.
    const auto revision = [&] { return p.execute("get_scene").data["revision"].get<std::uint64_t>(); };
    const std::uint64_t start = revision();
    CommandResult r = p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"expected_revision", start}});
    CHECK(r.ok && r.data["revision"] == start + 1 && revision() == start + 1);
    // Another agent's plan, based on the old revision, is refused and changes nothing.
    r = p.execute("set_transform", {{"name", "Box"}, {"location", {5, 0, 0}}, {"expected_revision", start}});
    CHECK(!r.ok && contains(error_of(r), "changed since revision") && r.data["revision"] == start + 1);
    CHECK(p.scene().find_by_name("Box")->transform.translation.x == 0.0f && p.undo_depth() == 1);
    // With the current revision it goes through; without the argument nothing is checked.
    CHECK(p.execute("set_transform", {{"name", "Box"}, {"location", {5, 0, 0}}, {"expected_revision", start + 1}}).ok);
    CHECK(p.execute("set_transform", {{"name", "Box"}, {"location", {6, 0, 0}}}).ok);
    CHECK(!p.execute("set_transform", {{"name", "Box"}, {"location", {6, 0, 0}}, {"expected_revision", -1}}).ok);
    CHECK(!p.execute("set_transform", {{"name", "Box"}, {"location", {6, 0, 0}}, {"expected_revision", "three"}}).ok);
    // Written as text, as a client may send it, it is still checked.
    r = p.execute("set_transform", {{"name", "Box"}, {"location", {7, 0, 0}}, {"expected_revision", std::to_string(start)}});
    CHECK(!r.ok && contains(error_of(r), "changed since revision") && p.scene().find_by_name("Box")->transform.translation.x == 6.0f);
    CHECK(p.execute("set_transform", {{"name", "Box"}, {"location", {6, 0, 0}}, {"expected_revision", std::to_string(revision())}}).ok);
    // Undo is a change too.
    const std::uint64_t before_undo = revision();
    CHECK(p.execute("undo", {{"expected_revision", before_undo}}).ok && revision() == before_undo + 1);
    // Read-only commands do not take it; changing ones advertise it.
    CHECK(!p.execute("get_scene", {{"expected_revision", 0}}).ok);
    CHECK(p.find("set_material")->input_schema["properties"].contains("expected_revision"));
    CHECK(!p.find("get_scene")->input_schema["properties"].contains("expected_revision"));
}

}  // namespace

void run_phase6_tests() {
    test_text();
    test_lights_and_cameras();
    test_light_export();
    test_images();
    test_animation();
    test_revisions();
}
