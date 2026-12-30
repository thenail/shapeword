// From a 3D print file to pictures: a new version of a file taking the place of the old one (import_mesh update),
// the printed finishes and their layers, and present_model with its settings, cameras and files.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/material_graph.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/io/video.hpp"
#include "shapeword/ops/material_graph.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* command, const json& args) {
    CommandResult r = p.execute(command, args);
    CHECK(r.ok);
    if (!r.ok) std::fprintf(stderr, "  %s: %s\n", command, r.data.dump().c_str());
    return r;
}

const Object& get(const CommandProcessor& p, const char* name) {
    static const Object none;
    const Object* o = p.scene().find_by_name(name);
    CHECK(o != nullptr);
    if (o == nullptr) std::fprintf(stderr, "  no object '%s'\n", name);
    return o != nullptr ? *o : none;
}

Bounds box_of(const CommandProcessor& p, const char* name) { return p.scene().world_bounds(get(p, name)); }

bool warned(const CommandResult& r, const char* text) {
    for (const json& w : r.data.value("warnings", json::array())) {
        if (w.get<std::string>().find(text) != std::string::npos) return true;
    }
    return false;
}

// A box with a knob on it; the second version is taller, its base has another color and it has a lid.
void write_design(const std::filesystem::path& file, bool second, bool knob = true) {
    CommandProcessor p;
    const double h = second ? 0.03 : 0.02;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Base"}, {"dimensions", {0.04, 0.03, h}}, {"location", {0.1, 0, 0.5 * h}}, {"color", second ? "#00ff00" : "#ff0000"}});
    if (knob) run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Knob"}, {"radius", 0.005}, {"depth", 0.01}, {"location", {0.11, 0, h + 0.005}}, {"color", "#2050c0"}});
    if (second) run(p, "create_primitive", {{"shape", "box"}, {"name", "Lid"}, {"dimensions", {0.02, 0.02, 0.004}}, {"location", {0.09, 0, h + 0.002}}, {"color", "#ffff00"}});
    run(p, "export_mesh", {{"path", file.string()}, {"overwrite", true}});
}

void test_update(const std::filesystem::path& dir) {
    test::context = "present: a new version of a file";
    std::filesystem::create_directories(dir / "new");
    const std::string first = (dir / "box.3mf").string(), second = (dir / "new" / "box.3mf").string();
    write_design(first, false);
    write_design(second, true);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(!p.execute("import_mesh", {{"path", first}, {"update", true}}).ok);  // nothing to update yet
    run(p, "import_mesh", {{"path", first}, {"location", {1, 0, 0}}});
    CHECK(get(p, "Base").source && get(p, "Base").source->file == "box.3mf");  // no folder: scene files are passed on
    // Moved and turned as a whole, one part given its own color, the other a finish, and a key.
    run(p, "set_parent", {{"names", {"Knob"}}, {"parent", "Base"}});
    run(p, "set_transform", {{"name", "Base"}, {"rotation", {0, 0, 90}}, {"location", {2, 3, 0.51}}});
    run(p, "set_material", {{"names", {"Knob"}}, {"color", "#ffffff"}});
    run(p, "set_material", {{"names", {"Base"}}, {"material", "silk_pla"}, {"color", "#ff0000"}});
    run(p, "set_keyframe", {{"name", "Base"}, {"time", 0}, {"location", {2, 3, 0.51}}});
    const ObjectId base = get(p, "Base").id;

    const CommandResult r = run(p, "import_mesh", {{"path", second}, {"update", true}});
    CHECK(r.data["updated"].size() == 2 && r.data["added"] == json::array({"Lid"}) && !r.data.contains("removed"));
    CHECK(get(p, "Base").id == base);
    const Bounds b = box_of(p, "Base");
    CHECK(test::approx(b.size(), glm::vec3(0.03f, 0.04f, 0.03f), 1e-5f));  // turned, and taller
    CHECK(test::approx(b.min.z, 0.5f, 1e-5f));                             // its foot where it was
    CHECK(test::approx(b.center().x, 2.0f, 1e-5f) && test::approx(b.center().y, 3.0f, 1e-5f));
    CHECK(test::approx(get(p, "Base").animation.location.front().value.z, 0.515f, 1e-5f));  // the key moved along
    CHECK(test::approx(box_of(p, "Lid").min.z, 0.53f, 1e-5f));  // the new part on top of it, turned with it
    CHECK(test::approx(box_of(p, "Lid").center().y, 2.99f, 1e-5f));
    CHECK(test::approx(box_of(p, "Knob").min.z, 0.53f, 1e-5f) && test::approx(box_of(p, "Knob").center().y, 3.01f, 1e-5f));  // a part attached to it too
    CHECK(test::approx(get(p, "Base").material.base_color, glm::vec3(0, 1, 0), 1e-3f));  // the file's new color, the finish kept
    CHECK(get(p, "Base").material.graph != nullptr && get(p, "Base").material.metallic > 0.0f);
    CHECK(test::approx(get(p, "Knob").material.base_color, glm::vec3(1.0f), 1e-3f));     // the color given here

    // It still works after saving, with a file of another name, and takes out what the file no longer has.
    run(p, "save_scene", {{"path", "box.shapeword"}, {"overwrite", true}});
    std::ifstream in(dir / "box.shapeword", std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(saved.find("\"import\"") != std::string::npos);
    CommandProcessor q;
    q.set_export_directory(dir);
    run(q, "open_scene", {{"path", "box.shapeword"}});
    const std::string third = (dir / "box_v3.3mf").string();
    write_design(third, false, false);
    const CommandResult again = run(q, "import_mesh", {{"path", third}, {"update", true}});
    CHECK(again.data["updated"] == json::array({"Base"}) && again.data["removed"].size() == 2);
    CHECK(test::approx(box_of(q, "Base").max.z, 0.52f, 1e-5f));
    run(q, "undo", json::object());
    CHECK(q.scene().find_by_name("Lid") != nullptr);

    // What was reshaped here stays, and says so; another model is refused.
    run(q, "create_primitive", {{"shape", "box"}, {"name", "Cutter"}, {"dimensions", {0.01, 0.01, 1}}, {"location", {2, 3, 0.5}}});
    run(q, "boolean", {{"operation", "difference"}, {"target", "Base"}, {"tools", {"Cutter"}}});
    CHECK(warned(run(q, "import_mesh", {{"path", second}, {"update", true}}), "reshaped"));
    CommandProcessor other;
    run(other, "create_primitive", {{"shape", "box"}, {"name", "Something else"}, {"dimensions", {0.01, 0.01, 0.01}}});
    run(other, "export_mesh", {{"path", (dir / "other.3mf").string()}, {"overwrite", true}});
    CHECK(!q.execute("import_mesh", {{"path", (dir / "other.3mf").string()}, {"update", true}}).ok);
    CHECK(!q.execute("import_mesh", {{"path", first}, {"names", {"Base"}}}).ok);
}

// The scale of the first import counts for the next version too, also with the attached part first in the file.
void test_update_scale(const std::filesystem::path& dir) {
    test::context = "present: a new version at the scale of the old";
    CommandProcessor p;
    run(p, "import_mesh", {{"path", (dir / "box.3mf").string()}, {"scale", 2}});
    run(p, "set_parent", {{"names", {"Base"}}, {"parent", "Knob"}});
    run(p, "import_mesh", {{"path", (dir / "new" / "box.3mf").string()}, {"update", true}});
    CHECK(test::approx(box_of(p, "Base").size(), glm::vec3(0.08f, 0.06f, 0.06f), 1e-5f) && test::approx(box_of(p, "Base").min.z, 0.0f, 1e-5f));
    CHECK(test::approx(box_of(p, "Knob").min.z, 0.06f, 1e-5f) && test::approx(box_of(p, "Lid").min.z, 0.06f, 1e-5f));
    CHECK(test::approx(box_of(p, "Lid").center().x, 0.18f, 1e-5f));
}

void test_layers() {
    test::context = "present: printed layers";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Print"}, {"dimensions", {0.05, 0.05, 0.05}}});
    for (const char* name : {"pla", "matte_pla", "silk_pla", "petg", "clear_petg"}) {
        run(p, "set_material", {{"names", {"Print"}}, {"material", name}, {"color", "#3366cc"}});
        const Material& m = get(p, "Print").material;
        CHECK(m.graph != nullptr && m.bump > 0.0f && std::abs(m.base_color.b - test::from_display(0.8f)) < 1e-3f);
        // The relief runs up the object: it tilts a wall's normal, both ways within a layer, and not a flat top's.
        float low = 0.0f, high = 0.0f, sideways = 0.0f;
        for (int i = 0; i < 40; ++i) {
            ops::GraphPoint at;
            at.sized = {0.025f, 0.01f, 0.01f + 0.00001f * static_cast<float>(i)};  // over two layers
            at.normal = at.sized_normal = {1, 0, 0};
            const glm::vec3 slope = ops::shade_material_graph(*m.graph, m, at, true).slope;
            low = std::min(low, slope.z);
            high = std::max(high, slope.z);
            sideways = std::max(sideways, std::abs(slope.x) + std::abs(slope.y));
        }
        // The steepest slope of a 0.2 mm sine wave of this depth is pi * depth / 0.2 mm; read over 20 micrometers to
        // each side it is 6.5% less.
        const float steepest = 0.9355f * 3.14159f * m.bump / 0.0002f;
        CHECK(test::approx(high, steepest, 0.01f * steepest) && test::approx(low, -steepest, 0.01f * steepest) && sideways < 0.01f * steepest);
    }
    // Read back and given again it is the same, relief included.
    const json graph = run(p, "get_material", {{"name", "Print"}}).data["graph"];
    CHECK(graph["output"]["bump_depth"].get<double>() > 1e-5);
    const float bump = get(p, "Print").material.bump;
    run(p, "set_material", {{"names", {"Print"}}, {"graph", graph}});
    CHECK(test::approx(get(p, "Print").material.bump, bump, 1e-7f));
    // Coarser graphs keep the step they had.
    CHECK(ops::graph_relief_step(*ops::compile_material_graph(R"({"coordinates": "object", "output": {"roughness": 0.5}})")) == 0.0005f);
    run(p, "set_material", {{"names", {"Print"}}, {"material", "oak"}});
    CHECK(get(p, "Print").material.graph == nullptr);
}

void test_present(const std::filesystem::path& dir) {
    test::context = "present: the stage";
    const std::string file = (dir / "box.3mf").string();
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(!p.execute("present_model", json::object()).ok);  // nothing to show
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Bystander"}});
    const CommandResult r = run(p, "present_model", {{"path", file}, {"preview", false}});
    CHECK(r.images.empty() && r.data["parts"].size() == 2 && r.data["cameras"].size() == 4 && r.data["hidden"] == json::array({"Bystander"}));
    CHECK(!get(p, "Bystander").visible);
    CHECK(r.data["model"] == "box" && r.data["filament"] == "pla");
    CHECK(test::approx(box_of(p, "Base").min.z, 0.0f, 1e-6f));
    CHECK(get(p, "Base").material.graph != nullptr && test::approx(get(p, "Base").material.base_color, glm::vec3(1, 0, 0), 1e-3f));
    CHECK(p.scene().active_camera()->name == "Picture camera");
    CHECK(test::approx(posed(p.scene(), 1.0f).world_bounds(*posed(p.scene(), 1.0f).find_by_name("Base")).size(), glm::vec3(0.03f, 0.04f, 0.02f), 1e-4f));  // a quarter turn
    {
        const Scene apart = posed(p.scene(), 5.75f);  // the exploded view: the knob well clear of the base
        CHECK(apart.world_bounds(*apart.find_by_name("Knob")).min.z > apart.world_bounds(*apart.find_by_name("Base")).max.z + 0.002f);
    }
    // Each setting takes the place of the one before, with the model at its height and size.
    for (const auto& [setting, foot] : {std::pair{"desk", 0.74f}, std::pair{"shelf", 1.35f}, std::pair{"studio", 0.0f}}) {
        const CommandResult s = run(p, "present_model", {{"setting", setting}, {"preview", false}, {"shape", "square"}});
        CHECK(s.data.value("restaged", false) && s.data["model"] == "box");
        CHECK(test::approx(box_of(p, "Base").min.z, foot, 1e-5f));
        CHECK(test::approx(box_of(p, "Base").size(), glm::vec3(0.04f, 0.03f, 0.02f), 1e-5f));
        CHECK(p.scene().find_by_name("Turntable.001") == nullptr && p.scene().find_by_name("Key light.001") == nullptr);
        CHECK(get(p, "Base").animation.location.size() == 4 || get(p, "Knob").animation.location.size() == 4);
    }
    CHECK(p.scene().find_by_name("Desk") == nullptr && p.scene().find_by_name("Shelf") == nullptr);
    // In every shape of picture the whole model is in it, and fills it well: a tall one its height.
    for (const auto& [shape, aspect] : {std::pair{"wide", 16.0f / 9.0f}, std::pair{"landscape", 4.0f / 3.0f}, std::pair{"square", 1.0f}, std::pair{"portrait", 0.75f}}) {
        CommandProcessor tall;
        run(tall, "create_primitive", {{"shape", "box"}, {"name", "Tower"}, {"dimensions", {0.02, 0.02, 0.12}}});
        run(tall, "present_model", {{"shape", shape}, {"preview", false}});
        const Object& camera = get(tall, "Picture camera");
        const glm::mat4 view = glm::inverse(tall.scene().world_matrix(camera));
        const Bounds tower = box_of(tall, "Tower");
        const float across = 18.0f / camera.camera.lens, up = aspect >= 1.0f ? across / aspect : across;
        float low = 1.0f, high = -1.0f;
        for (int k = 0; k < 8; ++k) {
            const glm::vec4 c = view * glm::vec4((k & 1) ? tower.max.x : tower.min.x, (k & 2) ? tower.max.y : tower.min.y, (k & 4) ? tower.max.z : tower.min.z, 1);
            low = std::min(low, c.y / -c.z / up);
            high = std::max(high, c.y / -c.z / up);
        }
        CHECK(low > -0.85f && high < 0.85f && high - low > 1.5f);
    }
    // Against a wall it touches it with its back and stays, while the camera passes.
    run(p, "present_model", {{"setting", "wall"}, {"rotation", {90, 0, 0}}, {"preview", false}});
    CHECK(test::approx(p.scene().world_bounds(get(p, "Base")).max.y, 0.0f, 1e-5f) || test::approx(box_of(p, "Knob").max.y, 0.0f, 1e-5f));
    CHECK(get(p, "Turntable").animation.rotation.empty() && get(p, "Turntable camera").animation.location.size() > 8);
    // A new stage keeps the turn.
    run(p, "present_model", {{"preview", false}});
    CHECK(test::approx(box_of(p, "Base").size(), glm::vec3(0.04f, 0.02f, 0.03f), 1e-5f));
    // Turning is from how the file has it, not on top of the last turn.
    run(p, "present_model", {{"rotation", {0, 0, 0}}, {"preview", false}});
    CHECK(test::approx(box_of(p, "Base").size(), glm::vec3(0.04f, 0.03f, 0.02f), 1e-5f));
    // The path of a newer version updates it, and keeps it on stage once.
    const CommandResult newer = run(p, "present_model", {{"path", (dir / "new" / "box.3mf").string()}, {"preview", false}});
    CHECK(newer.data["parts"].size() == 3 && p.scene().find_by_name("Base.001") == nullptr);
    CHECK(!p.execute("present_model", {{"path", file}, {"names", {"Base"}}}).ok);
    CHECK(!p.execute("present_model", {{"filament", "wood"}}).ok);
    CHECK(p.scene().find_by_name("Turntable") != nullptr);  // a refusal changes nothing

    test::context = "present: the better way up";
    {
        // A hook printed on its side: a back plate at -X, an arm toward +X. Its plate belongs to the wall, its length up.
        CommandProcessor h;
        run(h, "create_extrusion", {{"name", "Hook"}, {"height", 0.02}, {"points", {{0, 0}, {0.008, 0}, {0.008, 0.03}, {0.05, 0.03}, {0.05, 0.038}, {0.008, 0.038}, {0.008, 0.09}, {0, 0.09}}}});
        CHECK(!run(h, "present_model", {{"preview", false}}).data.contains("suggested_rotation"));
        const CommandResult lying = run(h, "present_model", {{"setting", "wall"}, {"preview", false}});
        CHECK(lying.data.contains("suggested_rotation") && warned(lying, "printer's bed"));
        run(h, "present_model", {{"rotation", lying.data["suggested_rotation"]}, {"setting", "wall"}, {"preview", false}});
        const Object& hook = get(h, "Hook");
        const glm::mat4 world = h.scene().world_matrix(hook);
        CHECK(test::approx(glm::vec3(world * glm::vec4(-1, 0, 0, 0)), glm::vec3(0, 1, 0), 1e-4f));
        CHECK(test::approx(glm::vec3(world * glm::vec4(0, 1, 0, 0)), glm::vec3(0, 0, 1), 1e-4f));
        // A sign's back is its underside; a ball on a stick stands on neither end's tip but does not fall lying down.
        CommandProcessor sign;
        run(sign, "create_primitive", {{"shape", "box"}, {"name", "Sign"}, {"dimensions", {0.06, 0.1, 0.004}}});
        CHECK(run(sign, "present_model", {{"setting", "wall"}, {"preview", false}}).data["suggested_rotation"] == json::array({90.0, 0.0, 0.0}));
        // An L stood on its short foot's edge falls; upright it does not.
        CommandProcessor lamp;
        run(lamp, "create_extrusion", {{"name", "Arm"}, {"height", 0.02}, {"points", {{0, 0}, {0.01, 0}, {0.01, 0.08}, {0.1, 0.08}, {0.1, 0.1}, {0, 0.1}}}});
        run(lamp, "set_transform", {{"name", "Arm"}, {"rotation", {90, 0, 0}}});
        const CommandResult falling = run(lamp, "present_model", {{"preview", false}});
        CHECK(falling.data.contains("suggested_rotation") && warned(falling, "fall over"));
        CHECK(!run(lamp, "present_model", {{"rotation", falling.data["suggested_rotation"]}, {"preview", false}}).data.contains("suggested_rotation"));
        CHECK(box_of(lamp, "Arm").size().z < 0.0201f || box_of(lamp, "Arm").size().z > 0.09f);
    }

    test::context = "present: files";
    std::filesystem::remove_all(dir / "pictures");
    const json call = {{"folder", "pictures"}, {"pictures", {"picture", "closeup"}}, {"samples", 1}};
    const CommandResult saved = run(p, "present_model", call);
    CHECK(saved.images.size() == 2 && std::filesystem::exists(dir / "pictures" / "box_picture.png") && std::filesystem::exists(dir / "pictures" / "box_closeup.png"));
    CHECK(!p.execute("present_model", call).ok);  // no overwrite without asking
    if (io::video_supported()) {
        run(p, "present_model", {{"folder", "pictures"}, {"pictures", {"exploded"}}, {"samples", 1}, {"draft", true}});
        CHECK(std::filesystem::exists(dir / "pictures" / "box_exploded_draft.mp4") && !std::filesystem::exists(dir / "pictures" / "box_exploded_draft_frames"));
    }
    CommandProcessor single;
    run(single, "create_primitive", {{"shape", "cube"}, {"name", "Cube"}, {"size", 0.02}});
    CHECK(!single.execute("present_model", {{"pictures", {"exploded"}}, {"preview", false}}).ok);
    const CommandResult plain = run(single, "present_model", {{"preview", false}});
    CHECK(plain.data["filament"] == "none" && plain.data["cameras"].size() == 3);

    // A camera close to the model's parts sees the product, no crowd of copies to delete.
    CommandProcessor cup;
    run(cup, "create_primitive", {{"shape", "box"}, {"name", "Base"}, {"dimensions", {0.09, 0.095, 0.012}}, {"location", {0, 0, 0.006}}});
    run(cup, "create_primitive", {{"shape", "cylinder"}, {"name", "Cup"}, {"radius", 0.038}, {"depth", 0.09}, {"location", {0, 0, 0.057}}});
    run(cup, "present_model", {{"preview", false}});
    run(cup, "set_transform", {{"name", "Close-up camera"}, {"location", {0.1, -0.17, 0.075}}});
    run(cup, "apply_scene", {{"objects", {{"Close-up camera", {{"look_at", {0, 0, 0.05}}}}}}, {"capture", false}});
    const CommandResult close = run(cup, "render_image", {{"camera", "Close-up camera"}, {"width", 64}, {"height", 48}, {"samples", 1}, {"path", (dir / "close.png").string()}, {"overwrite", true}});
    CHECK(close.data.dump().find("among the copies") == std::string::npos);
}

}  // namespace

void run_present_tests() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_present";
    std::filesystem::create_directories(dir);
    test_update(dir);
    test_update_scale(dir);
    test_layers();
    test_present(dir);
}
