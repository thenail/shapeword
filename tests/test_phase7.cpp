// Phase 7: scene files.

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// get_scene without the parts that describe the session rather than the scene.
json scene_state(CommandProcessor& p) {
    json state = p.execute("get_scene").data;
    state.erase("revision");
    state.erase("file");
    state.erase("unsaved_changes");
    return state;
}

void run(CommandProcessor& p, const char* command, const json& args) {
    const CommandResult r = p.execute(command, args);
    if (!r.ok) std::fprintf(stderr, "%s failed: %s\n", command, error_of(r).c_str());
    CHECK(r.ok);
}

void build_everything(CommandProcessor& p) {
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 6}, {"pattern", "bricks"}, {"pattern_color", "#553322"}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Block"}, {"dimensions", {2, 2, 1}}, {"location", {0, 0, 0.5}},
                                {"color", "#cc6f45"}, {"roughness", 0.3}, {"metallic", 0.2}});
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Drill"}, {"radius", 0.3}, {"depth", 3}, {"rotation", {90, 0, 0}},
                                {"location", {0, 0, 0.5}}});
    run(p, "add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill"}});
    run(p, "add_modifier", {{"name", "Block"}, {"type", "bevel"}, {"width", 0.05}, {"segments", 2}});
    run(p, "add_modifier", {{"name", "Block"}, {"type", "mirror"}, {"axes", {"x", "z"}}, {"center", {3, 0, 0}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Pebble"}, {"location", {-2, 2, 0.4}}});
    run(p, "add_modifier", {{"name", "Pebble"}, {"type", "subdivision"}, {"levels", 2}});
    run(p, "add_modifier", {{"name", "Pebble"}, {"type", "array"}, {"count", 3}, {"offset", {1.5, 0, 0}}});
    run(p, "duplicate_object", {{"name", "Pebble"}, {"location", {-2, -2, 0.4}}});
    run(p, "set_modifier", {{"name", "Pebble.001"}, {"modifier", "Array"}, {"enabled", false}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Poster"}, {"location", {0, 3, 1}}, {"image", "tiny.png"},
                                {"image_mapping", "fit"}});
    run(p, "create_light", {{"name", "Spot"}, {"type", "spot"}, {"power", 500}, {"color", "#ffd8a8"}, {"spot_size", 30},
                            {"location", {2, 2, 4}}, {"look_at", "Block"}});
    run(p, "create_camera", {{"name", "Side"}, {"location", {10, 0, 2}}, {"look_at", {0, 0, 0}}, {"lens", 35}});
    run(p, "create_camera", {{"name", "Main"}, {"active", true}});
    run(p, "set_environment", {{"background", "#101820"}, {"sun_strength", 2}, {"ambient", 0.4}, {"shadows", false}});
    run(p, "set_keyframe", {{"name", "Pebble"}, {"time", 0}, {"location", {-2, 2, 0.4}}});
    run(p, "set_keyframe", {{"name", "Pebble"}, {"time", 1.25}, {"location", {-2, 2, 3}}, {"rotation", {0, 45, 0}}, {"interpolation", "linear"}});
    run(p, "set_keyframe", {{"name", "Spot"}, {"time", 2}, {"location", {0, 0, 5}}, {"interpolation", "step"}});
    run(p, "set_visibility", {{"names", {"Drill"}}, {"visible", false}});
    run(p, "set_time", {{"time", 0.6}});
}

void test_scene_files() {
    test::context = "scene files";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_scene_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    {
        const std::uint8_t rgba[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
        const std::vector<std::uint8_t> png = io::encode_png_rgba(2, 2, rgba);
        std::ofstream(dir / "tiny.png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    }

    CommandProcessor a;
    a.set_export_directory(dir);
    build_everything(a);
    CHECK(a.unsaved_changes() && a.scene_file().empty());
    CHECK(contains(error_of(a.execute("save_scene")), "not been saved"));
    CHECK(contains(error_of(a.execute("save_scene", {{"path", "scene.glb"}})), ".shapeword"));
    CHECK(contains(error_of(a.execute("save_scene", {{"path", "missing/scene.shapeword"}})), "does not exist"));
    CommandResult r = a.execute("save_scene", {{"path", "world.shapeword"}});
    CHECK(r.ok && r.data["object_count"] == 9 && !a.unsaved_changes());
    CHECK(!std::filesystem::exists(dir / "world.shapeword.saving"));
    json saved = a.execute("get_scene").data;
    CHECK(saved["unsaved_changes"] == false && contains(saved["file"].get<std::string>(), "world.shapeword"));

    // Saving again to the scene's own file needs no overwrite; another existing file does.
    run(a, "set_transform", {{"name", "Floor"}, {"location", {0, 0, -0.01}}});
    CHECK(a.unsaved_changes());
    CHECK(a.execute("save_scene").ok && !a.unsaved_changes());
    std::ofstream(dir / "other.shapeword") << "x";
    CHECK(contains(error_of(a.execute("save_scene", {{"path", "other.shapeword"}})), "overwrite"));

    // Opening restores everything get_scene describes, including evaluated modifiers.
    CommandProcessor b;
    b.set_export_directory(dir);
    run(b, "create_primitive", {{"shape", "cube"}, {"name", "Old"}});
    r = b.execute("open_scene", {{"path", (dir / "world.shapeword").string()}});
    CHECK(r.ok && r.data["object_count"] == 9 && !r.data.contains("warnings"));
    CHECK(scene_state(b) == scene_state(a));
    CHECK(!b.unsaved_changes() && b.scene().find_by_name("Old") == nullptr);
    CHECK(b.scene().time() == 0.6f && b.scene().active_camera() && b.scene().active_camera()->name == "Main");
    const Object* block = b.scene().find_by_name("Block");
    CHECK(block && block->modifiers.size() == 3 && block->evaluated && block->modifiers[0].error.empty());
    CHECK(block && b.scene().find(block->modifiers[0].tool) && b.scene().find(block->modifiers[0].tool)->name == "Drill");
    // A mesh shared by duplicates stays shared; the image keeps its original file.
    const Object* p1 = b.scene().find_by_name("Pebble");
    const Object* p2 = b.scene().find_by_name("Pebble.001");
    CHECK(p1 && p2 && p1->mesh == p2->mesh);
    const Object* poster = b.scene().find_by_name("Poster");
    CHECK(poster && poster->material.image && poster->material.image->width == 2 &&
          poster->material.image->encoded == a.scene().find_by_name("Poster")->material.image->encoded);
    // The geometry is bit for bit the same.
    CHECK(*b.scene().find_by_name("Floor")->mesh->positions.data() == *a.scene().find_by_name("Floor")->mesh->positions.data());
    // Undo brings back the scene from before opening.
    CHECK(b.execute("undo").ok && b.scene().find_by_name("Old") != nullptr);

    // Opening errors.
    CHECK(contains(error_of(b.execute("open_scene", {{"path", "nothing.shapeword"}})), "no file"));
    CHECK(contains(error_of(b.execute("open_scene", {{"path", "other.shapeword"}})), "not a Shapeword scene"));
    CHECK(b.scene().find_by_name("Old") != nullptr);  // failed opens change nothing

    // Damaged files are refused cleanly: every truncation and many corrupted bytes.
    const std::vector<std::uint8_t> good = io::save_scene(a.scene(), "test");
    CHECK(io::load_scene(good).scene.objects().size() == 9);
    int refused = 0;
    for (std::size_t length = 0; length < good.size(); length += 1 + length / 7) {
        try {
            io::load_scene(std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length)));
        } catch (const std::invalid_argument&) {
            ++refused;
            continue;
        }
        CHECK(false);  // a truncated file must never load
    }
    CHECK(refused > 10);
    std::uint32_t seed = 12345;
    for (int trial = 0; trial < 300; ++trial) {
        std::vector<std::uint8_t> damaged = good;
        for (int k = 0; k < 4; ++k) {
            seed = seed * 1664525u + 1013904223u;
            damaged[seed % damaged.size()] ^= static_cast<std::uint8_t>(1u << (seed >> 29));
        }
        try {
            const io::LoadedScene loaded = io::load_scene(damaged);
            for (const Object& o : loaded.scene.objects()) {
                if (o.mesh) CHECK(o.mesh->validate().empty());
            }
        } catch (const std::invalid_argument&) {
        }
    }
    // A file from a newer Shapeword says so.
    std::vector<std::uint8_t> newer = good;
    newer[4] = 99;
    try {
        io::load_scene(newer);
        CHECK(false);
    } catch (const std::invalid_argument& e) {
        CHECK(contains(e.what(), "newer Shapeword"));
    }
    std::filesystem::remove_all(dir);
}


glm::vec3 world_location(const CommandProcessor& p, const char* name) {
    const Object* o = p.scene().find_by_name(name);
    return o ? glm::vec3(p.scene().world_matrix(*o)[3]) : glm::vec3(1e9f);
}

bool same_matrix(const glm::mat4& a, const glm::mat4& b, float tolerance = 1e-4f) {
    for (int c = 0; c < 4; ++c) {
        if (!test::approx(glm::vec3(a[c]), glm::vec3(b[c]), tolerance)) return false;
    }
    return true;
}

json glb_document(const std::vector<std::uint8_t>& glb) {
    const std::uint32_t length = glb[12] | (glb[13] << 8) | (glb[14] << 16) | (glb[15] << 24);
    return json::parse(glb.begin() + 20, glb.begin() + 20 + length);
}

void test_parenting() {
    test::context = "parenting";
    // Matrices split back into the transform that made them.
    for (const Transform t : {Transform{{1, 2, 3}, {10, 20, 30}, {1, 2, 3}}, Transform{{0, 0, 0}, {90, 0, 0}, {1, 1, 1}},
                              Transform{{-4, 1, 0}, {-170, 80, 45}, {0.5f, 0.5f, 2}}, Transform{{0, 0, 0}, {0, 0, 0}, {-1, 1, 1}}}) {
        bool exact = false;
        const Transform back = transform_from_matrix(t.matrix(), &exact);
        CHECK(exact && same_matrix(back.matrix(), t.matrix()));
    }
    bool exact = true;
    const glm::mat4 sheared = Transform{{0, 0, 0}, {0, 0, 0}, {2, 1, 1}}.matrix() * Transform{{0, 0, 0}, {0, 0, 45}, {1, 1, 1}}.matrix();
    transform_from_matrix(sheared, &exact);
    CHECK(!exact);

    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {2, 1, 0.1}}, {"location", {2, 0, 1}}, {"rotation", {0, 0, 90}}});
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Cup"}, {"radius", 0.1}, {"depth", 0.2}, {"location", {2, 0.5, 1.15}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Lamp"}, {"size", 0.2}});
    const glm::vec3 cup_before = world_location(p, "Cup");
    CommandResult r = p.execute("set_parent", {{"names", {"Cup"}}, {"parent", "Table"}});
    CHECK(r.ok && !r.data.contains("warnings"));
    CHECK(test::approx(world_location(p, "Cup"), cup_before));
    json cup = r.data["updated"][0];
    CHECK(cup["parent"] == "Table" && test::approx(cup["location"][0].get<float>(), 0.5f, 1e-3f));  // along the turned table
    // The child follows its parent.
    run(p, "set_transform", {{"name", "Table"}, {"location", {5, 0, 1}}});
    CHECK(test::approx(world_location(p, "Cup"), cup_before + glm::vec3(3, 0, 0), 1e-4f));
    run(p, "set_transform", {{"name", "Table"}, {"rotation", {0, 0, 0}}});
    CHECK(test::approx(world_location(p, "Cup"), glm::vec3(5.5f, 0, 1.15f), 1e-4f));
    // Loops are refused.
    CHECK(contains(error_of(p.execute("set_parent", {{"names", {"Table"}}, {"parent", "Cup"}})), "cannot be the parent"));
    CHECK(!p.execute("set_parent", {{"names", {"Table"}}, {"parent", "Table"}}).ok);
    // Without keep_transform the values stay and become relative.
    run(p, "set_parent", {{"names", {"Lamp"}}, {"parent", "Cup"}, {"keep_transform", false}});
    CHECK(test::approx(world_location(p, "Lamp"), glm::vec3(5.5f, 0, 1.15f), 1e-4f));
    // A whole family moves together; the scene bounds follow.
    run(p, "set_transform", {{"name", "Table"}, {"location", {0, 0, 1}}});
    CHECK(test::approx(world_location(p, "Lamp"), glm::vec3(0.5f, 0, 1.15f), 1e-4f));
    CHECK(p.scene().world_bounds().max.x < 1.1f);
    // Detaching keeps the place in the world.
    run(p, "set_parent", {{"names", {"Lamp"}}, {"parent", nullptr}});
    CHECK(p.scene().find_by_name("Lamp")->parent == 0 && test::approx(world_location(p, "Lamp"), glm::vec3(0.5f, 0, 1.15f), 1e-4f));
    // Deleting a parent keeps its children in place; undo brings the link back.
    run(p, "delete_objects", {{"names", {"Table"}}});
    CHECK(p.scene().find_by_name("Cup")->parent == 0 && test::approx(world_location(p, "Cup"), glm::vec3(0.5f, 0, 1.15f), 1e-4f));
    run(p, "undo", json::object());
    CHECK(p.scene().find_by_name("Cup")->parent == p.scene().find_by_name("Table")->id);

    // Uneven scale on a turned parent cannot be kept exactly: say so.
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Stretched"}, {"scale", {3, 1, 1}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Turned"}, {"rotation", {0, 0, 30}}, {"location", {4, 0, 0}}});
    r = p.execute("set_parent", {{"names", {"Turned"}}, {"parent", "Stretched"}});
    CHECK(r.ok && r.data.contains("warnings"));

    // Animation of a parent carries its children.
    run(p, "set_keyframe", {{"name", "Table"}, {"time", 0}, {"location", {0, 0, 1}}});
    run(p, "set_keyframe", {{"name", "Table"}, {"time", 1}, {"location", {0, 4, 1}}});
    const Scene later = posed(p.scene(), 1.0f);
    CHECK(test::approx(glm::vec3(later.world_matrix(*later.find_by_name("Cup"))[3]), glm::vec3(0.5f, 4, 1.15f), 1e-4f));

    // A camera on a turned rig still aims where it is told.
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Rig"}, {"location", {0, -6, 2}}, {"rotation", {0, 0, 70}}, {"scale", {0.2, 0.2, 0.2}}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -6, 2}}});
    run(p, "set_parent", {{"names", {"Cam"}}, {"parent", "Rig"}});
    run(p, "set_transform", {{"name", "Cam"}, {"look_at", {3, 0, 1}}});
    const Object* cam = p.scene().find_by_name("Cam");
    const glm::mat4 cam_world = p.scene().world_matrix(*cam);
    const glm::vec3 forward = glm::normalize(glm::vec3(cam_world * glm::vec4(0, 0, -1, 0)));
    CHECK(test::approx(forward, glm::normalize(glm::vec3(3, 0, 1) - glm::vec3(cam_world[3])), 1e-3f));

    // A boolean cutter moved by its parent cuts somewhere else.
    CommandProcessor b;
    run(b, "create_primitive", {{"shape", "cube"}, {"name", "Block"}});
    run(b, "create_primitive", {{"shape", "cylinder"}, {"name", "Drill"}, {"radius", 0.3}, {"depth", 3}});
    run(b, "create_primitive", {{"shape", "cube"}, {"name", "Arm"}, {"size", 0.1}});
    run(b, "add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill"}});
    run(b, "set_parent", {{"names", {"Drill"}}, {"parent", "Arm"}});
    const std::size_t drilled = b.scene().find_by_name("Block")->evaluated->triangle_count();
    CHECK(drilled > 12);
    run(b, "set_transform", {{"name", "Arm"}, {"location", {10, 0, 0}}});
    CHECK(b.scene().find_by_name("Block")->evaluated->triangle_count() == 12);  // the drill is gone from the block

    // glTF: children hang under their parents; a hidden parent becomes an empty node.
    CommandProcessor g;
    run(g, "create_primitive", {{"shape", "cube"}, {"name", "Car"}, {"location", {0, 0, 1}}});
    run(g, "create_primitive", {{"shape", "cylinder"}, {"name", "Wheel"}, {"location", {1, 1, 0.5}}});
    run(g, "create_primitive", {{"shape", "cube"}, {"name", "Hidden"}, {"location", {0, 5, 0}}});
    run(g, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Orphan"}, {"location", {0, 5, 2}}});
    run(g, "set_parent", {{"names", {"Wheel"}}, {"parent", "Car"}});
    run(g, "set_parent", {{"names", {"Orphan"}}, {"parent", "Hidden"}});
    run(g, "set_visibility", {{"names", {"Hidden"}}, {"visible", false}});
    const json doc = glb_document(io::export_glb(g.scene()));
    const auto node_named = [&](const std::string& name) {
        for (std::size_t i = 0; i < doc["nodes"].size(); ++i) {
            if (doc["nodes"][i].value("name", "") == name) return static_cast<int>(i);
        }
        return -1;
    };
    const int car = node_named("Car"), wheel = node_named("Wheel"), hidden = node_named("Hidden"), orphan = node_named("Orphan");
    CHECK(car > 0 && wheel > 0 && hidden > 0 && orphan > 0);
    if (car > 0 && wheel > 0 && hidden > 0 && orphan > 0) {
        CHECK(doc["nodes"][car]["children"] == json::array({wheel}));
        CHECK(doc["nodes"][wheel]["translation"] == json::array({1.0, 1.0, -0.5}));
        CHECK(!doc["nodes"][hidden].contains("mesh") && doc["nodes"][hidden]["children"] == json::array({orphan}));
        const json& root_children = doc["nodes"][0]["children"];
        CHECK(std::find(root_children.begin(), root_children.end(), json(car)) != root_children.end());
        CHECK(std::find(root_children.begin(), root_children.end(), json(wheel)) == root_children.end());
    }

    // Scene files keep the family; a loop of parents in a file is refused.
    const std::vector<std::uint8_t> saved = io::save_scene(g.scene(), "test");
    const io::LoadedScene loaded = io::load_scene(saved);
    const Object* loaded_wheel = loaded.scene.find_by_name("Wheel");
    CHECK(loaded_wheel && loaded.scene.find(loaded_wheel->parent) && loaded.scene.find(loaded_wheel->parent)->name == "Car");
    CHECK(loaded_wheel && same_matrix(loaded.scene.world_matrix(*loaded_wheel), g.scene().world_matrix(*g.scene().find_by_name("Wheel"))));
    std::uint64_t json_length = 0;
    for (int i = 0; i < 8; ++i) json_length |= static_cast<std::uint64_t>(saved[8 + i]) << (8 * i);
    json description = json::parse(saved.begin() + 16, saved.begin() + 16 + static_cast<std::ptrdiff_t>(json_length));
    description["objects"][0]["parent"] = 1;  // Car under Wheel, which is under Car
    const std::string text = description.dump();
    std::vector<std::uint8_t> looped(saved.begin(), saved.begin() + 8);
    for (int i = 0; i < 8; ++i) looped.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(text.size()) >> (8 * i)));
    looped.insert(looped.end(), text.begin(), text.end());
    looped.insert(looped.end(), saved.begin() + 16 + static_cast<std::ptrdiff_t>(json_length), saved.end());
    try {
        io::load_scene(looped);
        CHECK(false);
    } catch (const std::invalid_argument& e) {
        CHECK(contains(e.what(), "loop"));
    }
}

}  // namespace

void run_phase7_tests() {
    test_scene_files();
    test_parenting();
}
