// Phase 17: area lights, bump from patterns, fog, subsurface scattering, and the scene check that
// warns about z-fighting, floating objects and other easy-to-miss mistakes.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/scene_check.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// The JSON chunk of a .glb file.
json glb_json(const std::vector<std::uint8_t>& glb) {
    const std::uint32_t length = glb[12] | glb[13] << 8 | glb[14] << 16 | static_cast<std::uint32_t>(glb[15]) << 24;
    return json::parse(std::string(glb.begin() + 20, glb.begin() + 20 + length));
}

render::RenderResult render_small(const Scene& scene, int samples = 256, int size = 16) {
    render::RenderSettings settings;
    settings.width = size;
    settings.height = size;
    settings.samples = samples;
    settings.denoise = false;
    settings.adaptive = false;
    settings.max_seconds = 120.0;
    return render::render(scene, settings);
}

// Average linear brightness of the middle of a render (a quarter of each side in from the edges).
double middle_brightness(const render::RenderResult& r, int channel = -1) {
    double sum = 0.0;
    int count = 0;
    for (int y = r.height / 4; y < r.height * 3 / 4; ++y) {
        for (int x = r.width / 4; x < r.width * 3 / 4; ++x) {
            for (int k = 0; k < 3; ++k) {
                if (channel >= 0 && k != channel) continue;
                const double c = r.rgb[(static_cast<std::size_t>(y) * r.width + x) * 3 + k] / 255.0;
                sum += c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
                ++count;
            }
        }
    }
    return count > 0 ? sum / count : 0.0;
}

// A white floor seen from straight above, lit only by what the caller adds.
void dark_floor(CommandProcessor& p) {
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}, {"color", "#ffffff"}, {"roughness", 1}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 1.2}}, {"look_at", {0, 0, 0}}, {"lens", 200}, {"active", true}}).ok);
}

void test_area_light() {
    test::context = "area light";
    // A small panel shines like a lambertian surface: straight below it gives four times the light
    // of a lamp of the same power (P/(pi d^2) against P/(4 pi d^2)). So it should match a lamp of
    // four times its power, and give nothing when turned to face up.
    CommandProcessor area;
    dark_floor(area);
    CHECK(area.execute("create_light", {{"name", "Panel"}, {"type", "area"}, {"size", 0.1}, {"location", {0.3, 0, 2}}, {"look_at", {0.3, 0, 0}}, {"power", 10}}).ok);
    CommandProcessor point;
    dark_floor(point);
    CHECK(point.execute("create_light", {{"name", "Lamp"}, {"type", "point"}, {"location", {0.3, 0, 2}}, {"power", 40}}).ok);
    const double from_area = middle_brightness(render_small(area.scene()));
    const double from_point = middle_brightness(render_small(point.scene()));
    CHECK(from_point > 0.01);
    CHECK(std::abs(from_area / from_point - 1.0) < 0.12);
    if (!(std::abs(from_area / from_point - 1.0) < 0.12)) std::fprintf(stderr, "  area %.4f, point %.4f\n", from_area, from_point);

    CHECK(area.execute("set_transform", {{"name", "Panel"}, {"look_at", {0.3, 0, 4}}}).ok);
    CHECK(middle_brightness(render_small(area.scene(), 64)) < from_area * 0.02);

    // Sizes: both from 'size', or each side on its own; and the description says so.
    CHECK(area.execute("set_light", {{"name", "Panel"}, {"size", 2}, {"size_y", 0.5}}).ok);
    const Object& panel = *area.scene().find_by_name("Panel");
    CHECK(panel.light.type == LightType::Area && test::approx(panel.light.size_x, 2.0f) && test::approx(panel.light.size_y, 0.5f));
    CHECK(!area.execute("set_light", {{"name", "Panel"}, {"size", 0}}).ok);
    // Another width leaves a strip its height, in a scene's description too; a square light stays square.
    CHECK(area.execute("set_light", {{"name", "Panel"}, {"size", 0.2}}).ok);
    CHECK(test::approx(area.scene().find_by_name("Panel")->light.size_x, 0.2f) && test::approx(area.scene().find_by_name("Panel")->light.size_y, 0.5f));
    CHECK(area.execute("apply_scene", {{"objects", {{"Panel", {{"light", {{"size", 0.3}}}}}}}, {"capture", false}}).ok);
    CHECK(test::approx(area.scene().find_by_name("Panel")->light.size_x, 0.3f) && test::approx(area.scene().find_by_name("Panel")->light.size_y, 0.5f));
    CHECK(area.execute("create_light", {{"name", "Square"}, {"type", "area"}, {"size", 2}}).ok && area.execute("set_light", {{"name", "Square"}, {"size", 3}}).ok);
    CHECK(test::approx(area.scene().find_by_name("Square")->light.size_y, 3.0f));
    CHECK(area.execute("set_light", {{"name", "Panel"}, {"size", 2}, {"size_y", 0.5}}).ok);

    // glTF has no area lights: a spot that lights the half space, with the panel kept in extras.
    const json doc = glb_json(io::export_glb(area.scene()));
    bool found = false;
    for (const json& node : doc["nodes"]) {
        if (node.value("name", "") != "Panel") continue;
        found = node.contains("extras") && node["extras"].contains("shapeword_area_light") &&
                test::approx(node["extras"]["shapeword_area_light"]["size_x"].get<float>(), 2.0f);
    }
    CHECK(found);
}

void test_bump() {
    test::context = "bump";
    Material m;
    m.pattern = Pattern::Bricks;
    m.pattern_scale = 0.5f;
    float low = 1.0f, high = 0.0f;
    for (int i = 0; i < 400; ++i) {
        const float h = ops::pattern_height(m, (i % 20) * 0.037f, (i / 20) * 0.041f);
        low = std::min(low, h);
        high = std::max(high, h);
    }
    CHECK(low >= 0.0f && high <= 1.0f && high - low > 0.5f);  // mortar sits well below the bricks

    // Bump changes the shading of a lit wall but not its colors on average.
    auto wall = [](float bump) {
        CommandProcessor p;
        CHECK(p.execute("set_environment", {{"ambient", 0.2}, {"sun_strength", 3}, {"sun_direction", {0.8, 0, 0.6}}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Wall"}, {"size", 4}, {"pattern", "bricks"}, {"pattern_scale", 0.5},
                                              {"bump", bump}}).ok);
        CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 3}}, {"look_at", {0, 0, 0}}, {"active", true}}).ok);
        return std::pair(render_small(p.scene(), 32, 48), p.scene());
    };
    const auto [flat, flat_scene] = wall(0.0f);
    const auto [bumped, bumped_scene] = wall(0.01f);
    double difference = 0.0;
    for (std::size_t i = 0; i < flat.rgb.size(); ++i) difference += std::abs(flat.rgb[i] - bumped.rgb[i]);
    CHECK(difference / flat.rgb.size() > 2.0);
    CHECK(std::abs(middle_brightness(flat) - middle_brightness(bumped)) < 0.25 * middle_brightness(flat));

    // Exported as a normal map, only when there is bump.
    CHECK(!glb_json(io::export_glb(flat_scene))["materials"][0].contains("normalTexture"));
    CHECK(glb_json(io::export_glb(bumped_scene))["materials"][0].contains("normalTexture"));
}

void test_fog() {
    test::context = "fog";
    // A glowing wall 5 m away, behind fog that only absorbs (black fog scatters nothing back): it
    // must dim by exp(-density * distance), like a wall glowing that much less without fog.
    auto scene = [](float fog, float glow) {
        CommandProcessor p;
        CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}, {"fog", fog}, {"fog_color", "#000000"}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Wall"}, {"size", 20}, {"rotation", {90, 0, 0}}, {"location", {0, 5, 0}},
                                              {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", glow}}).ok);
        // Something behind the camera, so the fog's box reaches it.
        CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"location", {0, -1, 0}}}).ok);
        CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 0}}, {"look_at", {0, 5, 0}}, {"lens", 100}, {"active", true}}).ok);
        return middle_brightness(render_small(p.scene(), 16));
    };
    const double fogged = scene(0.2f, 0.5f);
    const double reference = scene(0.0f, 0.5f * std::exp(-0.2f * 5.0f));
    CHECK(std::abs(fogged / reference - 1.0) < 0.05);
    if (!(std::abs(fogged / reference - 1.0) < 0.05)) std::fprintf(stderr, "  fogged %.4f, expected %.4f\n", fogged, reference);
}

void test_subsurface() {
    test::context = "subsurface";
    // A thick block that scatters light inside it looks about as light as a matte one of the same
    // color (a little darker: light goes in deep before it turns around, as in Blender), keeps its
    // hue, and lets light through where it is thin.
    auto block = [](float subsurface) {
        CommandProcessor p;
        CHECK(p.execute("set_environment", {{"ambient", 0.3}, {"sun_strength", 3}, {"sun_direction", {0, 0, 1}}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"size", 4}, {"location", {0, 0, -2}}, {"color", "#5fae7a"},
                                              {"roughness", 0.5}, {"subsurface", subsurface}, {"subsurface_radius", 0.02}}).ok);
        CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 2}}, {"look_at", {0, 0, 0}}, {"lens", 100}, {"active", true}}).ok);
        return render_small(p.scene(), 128);
    };
    const render::RenderResult matte = block(0.0f), soft = block(1.0f);
    const double ratio = middle_brightness(soft) / middle_brightness(matte);
    CHECK(ratio > 0.7 && ratio < 1.02);
    if (!(ratio > 0.7 && ratio < 1.02)) std::fprintf(stderr, "  subsurface / matte %.3f\n", ratio);
    const double green_share = middle_brightness(soft, 1) / middle_brightness(soft);
    CHECK(std::abs(green_share / (middle_brightness(matte, 1) / middle_brightness(matte)) - 1.0) < 0.1);
    for (const std::uint8_t c : soft.rgb) CHECK(c < 255);

    // A thin wax sheet lit from behind glows through; a matte one stays dark.
    auto sheet = [](float subsurface) {
        CommandProcessor p;
        CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Sheet"}, {"size", 1}, {"scale", {2, 2, 0.01}}, {"color", "#f0e0c0"},
                                              {"subsurface", subsurface}, {"subsurface_radius", 0.05}}).ok);
        CHECK(p.execute("create_light", {{"name", "Back"}, {"type", "point"}, {"location", {0, 0, -0.5}}, {"power", 20}}).ok);
        CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 1.5}}, {"look_at", {0, 0, 0}}, {"lens", 100}, {"active", true}}).ok);
        return middle_brightness(render_small(p.scene(), 64));
    };
    CHECK(sheet(1.0f) > 0.02);
    CHECK(sheet(0.0f) < 0.002);
}

void test_save_new_fields() {
    test::context = "scene file keeps phase 17 settings";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p17";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_light", {{"name", "Panel"}, {"type", "area"}, {"size", 1.5}, {"size_y", 0.25}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Wax"}, {"subsurface", 0.8}, {"subsurface_radius", 0.03}, {"pattern", "bricks"},
                                          {"bump", 0.004}}).ok);
    CHECK(p.execute("set_environment", {{"fog", 0.3}, {"fog_color", "#88aaff"}}).ok);
    CHECK(p.execute("save_scene", {{"path", "p17.shapeword"}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "p17.shapeword"}}).ok);
    const Object* panel = q.scene().find_by_name("Panel");
    const Object* wax = q.scene().find_by_name("Wax");
    CHECK(panel && panel->light.type == LightType::Area && test::approx(panel->light.size_x, 1.5f) && test::approx(panel->light.size_y, 0.25f));
    CHECK(wax && test::approx(wax->material.subsurface, 0.8f) && test::approx(wax->material.subsurface_radius, 0.03f) &&
          test::approx(wax->material.bump, 0.004f));
    CHECK(test::approx(q.scene().environment().fog, 0.3f));
    std::filesystem::remove_all(dir);
}

bool has_issue(const ops::SceneCheck& check, const std::string& kind, const std::string& text) {
    for (const ops::SceneIssue& issue : check.issues) {
        if (issue.kind == kind && issue.message.find(text) != std::string::npos) return true;
    }
    return false;
}

bool mentions(const ops::SceneCheck& check, const std::string& text) {
    for (const ops::SceneIssue& issue : check.issues) {
        if (issue.message.find(text) != std::string::npos) return true;
    }
    return false;
}

void test_scene_check() {
    test::context = "scene check";
    CommandProcessor p;
    auto add = [&](json args) { CHECK(p.execute("create_primitive", args).ok); };
    add({{"shape", "plane"}, {"name", "Floor"}, {"size", 6}});
    add({{"shape", "plane"}, {"name", "Rug"}, {"size", 1.5}, {"location", {1, 0, 0}}});  // in the floor's plane
    add({{"shape", "box"}, {"name", "Table"}, {"dimensions", {1.2, 0.8, 0.05}}, {"location", {-1, 0, 0.725}}});
    add({{"shape", "box"}, {"name", "Leg"}, {"dimensions", {0.05, 0.05, 0.7}}, {"location", {-1.5, 0.3, 0.35}}});
    add({{"shape", "box"}, {"name", "Book"}, {"dimensions", {0.2, 0.3, 0.04}}, {"location", {-1.2, 0, 0.77}}});       // resting
    add({{"shape", "cylinder"}, {"name", "Vase"}, {"radius", 0.06}, {"depth", 0.2}, {"location", {-0.8, 0.1, 0.854}}});  // 4 mm up
    add({{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.4, 0.4, 0.4}}, {"location", {0, 2, 0.2}}});
    CHECK(p.execute("duplicate_object", {{"name", "Crate"}, {"new_name", "CrateCopy"}}).ok);
    add({{"shape", "box"}, {"name", "Left"}, {"dimensions", {0.5, 0.5, 0.5}}, {"location", {2, -1.5, 0.25}}});    // side by side on
    add({{"shape", "box"}, {"name", "Right"}, {"dimensions", {0.5, 0.5, 0.5}}, {"location", {2.5, -1.5, 0.25}}});  // the floor: fine
    add({{"shape", "uv_sphere"}, {"name", "Marble"}, {"radius", 0.05}, {"location", {0, 2, 0.2}}});
    add({{"shape", "uv_sphere"}, {"name", "Bulb"}, {"radius", 0.08}, {"location", {-2, -1.5, 1.5}}});
    CHECK(p.execute("create_light", {{"name", "Hidden"}, {"type", "point"}, {"location", {-2, -1.5, 1.5}}}).ok);
    add({{"shape", "uv_sphere"}, {"name", "Glass bulb"}, {"radius", 0.08}, {"location", {-2, 1.5, 1.5}}, {"transmission", 1}});
    CHECK(p.execute("create_light", {{"name", "Shining"}, {"type", "point"}, {"location", {-2, 1.5, 1.5}}}).ok);
    add({{"shape", "plane"}, {"name", "Window"}, {"size", 1}, {"location", {0, -2.5, 1.5}}, {"rotation", {90, 0, 0}}, {"transmission", 1}});
    add({{"shape", "box"}, {"name", "Pane"}, {"dimensions", {1, 0.01, 1}}, {"location", {1.5, -2.5, 1.5}}, {"transmission", 1}});

    const ops::SceneCheck check = ops::check_scene(p.scene());
    CHECK(check.complete);
    CHECK(has_issue(check, "coplanar_faces", "'Rug' and 'Floor'"));
    CHECK(has_issue(check, "coplanar_faces", "duplicate"));
    CHECK(has_issue(check, "floating", "'Vase' floats 4.0 mm above 'Table'"));
    CHECK(has_issue(check, "hidden_inside", "'Marble'"));
    CHECK(has_issue(check, "light_inside", "'Hidden' is inside 'Bulb'"));
    CHECK(has_issue(check, "thin_glass", "'Window'"));
    // And nothing about what is fine.
    for (const char* fine : {"'Leg'", "'Book'", "'Left'", "'Right'", "'Shining'", "'Pane'", "'Glass bulb'"}) {
        CHECK(!mentions(check, fine));
        if (mentions(check, fine)) std::fprintf(stderr, "  wrongly reported: %s\n", fine);
    }
    CHECK(check.issues.size() == 6);

    // Through the commands: check_scene lists them, exporting warns.
    const CommandResult listed = p.execute("check_scene");
    CHECK(listed.ok && listed.data["count"] == 6 && listed.data["issues"][0].contains("objects"));
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_check";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    p.set_export_directory(dir);
    const CommandResult exported = p.execute("export_gltf", {{"path", "room.glb"}});
    CHECK(exported.ok && exported.data.contains("warnings") && exported.data["warnings"].size() == 6);
    std::filesystem::remove_all(dir);

    // Fixing the rug (1 mm up) and the vase (set down) takes their warnings away.
    CHECK(p.execute("set_transform", {{"name", "Rug"}, {"location", {1, 0, 0.001}}}).ok);
    CHECK(p.execute("place_on", {{"names", {"Vase"}}}).ok);
    const ops::SceneCheck after = ops::check_scene(p.scene());
    CHECK(!mentions(after, "'Rug'") && !mentions(after, "'Vase'"));
    CHECK(after.issues.size() == 4);

    CHECK(ops::check_scene(Scene()).issues.empty());
}

}  // namespace

void run_phase17_tests() {
    test_area_light();
    test_bump();
    test_fog();
    test_subsurface();
    test_save_new_fields();
    test_scene_check();
}
