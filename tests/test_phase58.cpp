// Phase 58: fixes from test drive 8. An imported character moves as one: its skeleton rides on the
// mesh it bends, so moving the character, keying it or sending it along a path takes the skin
// along (before, only its root bone did); where the skeleton is elsewhere, moving the mesh says
// what to move instead. An animation with only an exporter's name ("mixamo.com") is named after its
// file. Imports report their size and warn when they reach below the ground; a new camera says when
// another stays the active one; a cloth pinned to something far away says so; check_scene takes the
// parts of a character (a body, arms, a helmet bent by one skeleton) as one thing.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/modifiers.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// A .glb put together by hand: accessors over one binary buffer.
struct Glb {
    json doc = {{"asset", {{"version", "2.0"}}}, {"bufferViews", json::array()}, {"accessors", json::array()}};
    std::vector<std::uint8_t> bin;

    template <typename T>
    int add(const std::vector<T>& values, std::size_t per, const char* type, int component, bool normalized = false) {
        while (bin.size() % 4) bin.push_back(0);
        const std::size_t offset = bin.size();
        const auto* data = reinterpret_cast<const std::uint8_t*>(values.data());
        bin.insert(bin.end(), data, data + values.size() * sizeof(T));
        doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", values.size() * sizeof(T)}});
        json a = {{"bufferView", doc["bufferViews"].size() - 1}, {"componentType", component}, {"count", values.size() / per}, {"type", type}};
        if (normalized) a["normalized"] = true;
        doc["accessors"].push_back(a);
        return static_cast<int>(doc["accessors"].size() - 1);
    }

    std::vector<std::uint8_t> bytes() {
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
    }
};

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p58";
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const char* name, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(work_folder() / name, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

std::string warnings_of(const CommandResult& r) {
    return r.data.contains("warnings") ? r.data["warnings"].dump() : std::string();
}

// A strip 2 m up glTF's +Y bent by two joints, Root at its foot and Tip 1 m up, as characters are
// exported: the mesh and the skeleton's root side by side at the top. Its one animation, named as
// Mixamo names them, bends Tip 90 degrees over a second. `mesh_scale` scales the mesh's node (which
// does nothing to the skin, as glTF says).
std::vector<std::uint8_t> strip_file(const glm::vec3& mesh_scale = glm::vec3(1.0f), bool two_parts = false) {
    Glb g;
    std::vector<float> positions, normals;
    std::vector<std::uint8_t> joints, weights;
    std::vector<std::uint16_t> indices;
    for (int row = 0; row <= 8; ++row) {
        const float y = 0.25f * static_cast<float>(row);
        for (const float x : {-0.1f, 0.1f}) {
            positions.insert(positions.end(), {x, y, 0.0f});
            normals.insert(normals.end(), {0.0f, 0.0f, 1.0f});
            joints.insert(joints.end(), {0, 1, 0, 0});
            const std::uint8_t tip = row < 4 ? 0 : row == 4 ? 128 : 255;
            weights.insert(weights.end(), {static_cast<std::uint8_t>(255 - tip), tip, 0, 0});
        }
        if (row > 0) {
            const auto a = static_cast<std::uint16_t>(2 * row - 2);
            indices.insert(indices.end(), {a, static_cast<std::uint16_t>(a + 1), static_cast<std::uint16_t>(a + 3), a,
                                           static_cast<std::uint16_t>(a + 3), static_cast<std::uint16_t>(a + 2)});
        }
    }
    const glm::mat4 tip = glm::translate(glm::mat4(1.0f), glm::vec3(0, 1, 0));
    std::vector<float> inverse_binds;
    for (const glm::mat4& m : {glm::mat4(1.0f), glm::inverse(tip)}) inverse_binds.insert(inverse_binds.end(), glm::value_ptr(m), glm::value_ptr(m) + 16);
    const int p = g.add(positions, 3, "VEC3", 5126);
    g.doc["accessors"][p]["min"] = {-0.1, 0, 0};
    g.doc["accessors"][p]["max"] = {0.1, 2, 0};
    const json attributes = {{"POSITION", p}, {"NORMAL", g.add(normals, 3, "VEC3", 5126)},
                             {"JOINTS_0", g.add(joints, 4, "VEC4", 5121)}, {"WEIGHTS_0", g.add(weights, 4, "VEC4", 5121, true)}};
    g.doc["meshes"] = {{{"primitives", {{{"attributes", attributes}, {"indices", g.add(indices, 1, "SCALAR", 5123)}}}}}};
    g.doc["skins"] = {{{"joints", {1, 2}}, {"inverseBindMatrices", g.add(inverse_binds, 16, "MAT4", 5126)}}};
    json strip = {{"name", "Strip"}, {"mesh", 0}, {"skin", 0}};
    if (mesh_scale != glm::vec3(1.0f)) strip["scale"] = {mesh_scale.x, mesh_scale.y, mesh_scale.z};
    g.doc["nodes"] = {strip, {{"name", "Root"}, {"children", {2}}}, {{"name", "Tip"}, {"translation", {0, 1, 0}}}};
    g.doc["scenes"] = {{{"nodes", {0, 1}}}};
    if (two_parts) {  // a second part bent by the same skeleton, 1 m to the side
        g.doc["nodes"].push_back({{"name", "Strip2"}, {"mesh", 0}, {"skin", 0}, {"translation", {1, 0, 0}}});
        g.doc["scenes"][0]["nodes"].push_back(3);
    }
    const std::vector<float> times{0.0f, 1.0f};
    const glm::quat bent = glm::angleAxis(glm::radians(90.0f), glm::vec3(1, 0, 0));
    const std::vector<float> turn{0, 0, 0, 1, bent.x, bent.y, bent.z, bent.w};
    const int input = g.add(times, 1, "SCALAR", 5126);
    g.doc["animations"] = {{{"name", "mixamo.com"},
                            {"samplers", {{{"input", input}, {"output", g.add(turn, 4, "VEC4", 5126)}}}},
                            {"channels", {{{"sampler", 0}, {"target", {{"node", 2}, {"path", "rotation"}}}}}}}};
    return g.bytes();
}

// The strip's shown vertices in the world, placed as at the scene's time.
std::vector<glm::vec3> shown(const Scene& scene) {
    const Object& o = *scene.find_by_name("Strip");
    const Scene pose = posed(scene, scene.time());
    const glm::mat4 world = pose.world_matrix(*pose.find(o.id));
    std::vector<glm::vec3> out;
    for (const glm::vec3& p : o.shown_mesh()->positions) out.emplace_back(world * glm::vec4(p, 1.0f));
    return out;
}

glm::vec3 middle(const std::vector<glm::vec3>& points) {
    glm::vec3 sum(0.0f);
    for (const glm::vec3& p : points) sum += p;
    return points.empty() ? sum : sum / static_cast<float>(points.size());
}

void test_character_moves_as_one() {
    test::context = "an imported character moves as one";
    write("Walking.glb", strip_file());
    CommandProcessor p;
    p.set_export_directory(work_folder());
    CommandResult r = run(p, "import_gltf", {{"path", "Walking.glb"}});
    // The clip is named after the file, not "mixamo.com".
    CHECK(r.data.value("playing", "") == "Walking");
    CHECK(p.scene().find_clip("Walking") != nullptr);
    const Object* strip = p.scene().find_by_name("Strip");
    const Object* root = p.scene().find_by_name("Root");
    CHECK(strip && root && root->parent == strip->id);
    if (!strip || !root || root->parent != strip->id) return;
    CHECK(r.data.contains("dimensions") && std::abs(r.data["dimensions"][2].get<double>() - 2.0) < 1e-3);

    // The skin bends exactly as it does where the skeleton is not carried (a mesh node scaled
    // unevenly, which skinning ignores, keeps it at the top).
    write("Uneven.glb", strip_file(glm::vec3(1.0f, 1.0f, 1.5f)));
    CommandProcessor q;
    q.set_export_directory(work_folder());
    run(q, "import_gltf", {{"path", "Uneven.glb"}});
    CHECK(q.scene().find_by_name("Root")->parent == 0);
    float worst = 0.0f;
    for (const float t : {0.0f, 0.5f, 1.0f}) {
        run(p, "set_time", {{"time", t}});
        run(q, "set_time", {{"time", t}});
        ops::evaluate_modifiers(p.scene());
        ops::evaluate_modifiers(q.scene());
        const std::vector<glm::vec3> a = shown(p.scene()), b = shown(q.scene());
        CHECK(a.size() == b.size());
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) worst = std::max(worst, glm::length(a[i] - b[i]));
    }
    std::printf("    carried and not carried skins differ by %.6f m\n", worst);
    CHECK(worst < 1e-4f);

    // Moving the character moves its skin; where the skeleton is not carried, it says what to move.
    run(p, "set_time", {{"time", 0}});
    ops::evaluate_modifiers(p.scene());
    const glm::vec3 before = middle(shown(p.scene()));
    r = run(p, "set_transform", {{"name", "Strip"}, {"location", {3, 0, 0}}});
    CHECK(warnings_of(r).find("carries its skeleton") == std::string::npos);
    ops::evaluate_modifiers(p.scene());
    const glm::vec3 after = middle(shown(p.scene()));
    std::printf("    moved by %.4f %.4f %.4f\n", after.x - before.x, after.y - before.y, after.z - before.z);
    CHECK(std::abs(after.x - before.x - 3.0f) < 1e-3f && std::abs(after.y - before.y) < 1e-3f && std::abs(after.z - before.z) < 1e-3f);
    r = run(q, "set_transform", {{"name", "Strip"}, {"location", {3, 0, 0}}});
    CHECK(warnings_of(r).find("move 'Root'") != std::string::npos);
    r = run(q, "follow_path", {{"name", "Strip"}, {"points", {{0, 0, 0}, {4, 0, 0}}}, {"start", 0}, {"end", 2}});
    CHECK(warnings_of(r).find("move 'Root'") != std::string::npos);

    // Along a path, keyed and turned, it goes as a whole.
    run(p, "follow_path", {{"name", "Strip"}, {"points", {{0, 0, 0}, {4, 0, 0}}}, {"start", 0}, {"end", 2}, {"orient", false}, {"timing", "linear"}});
    run(p, "set_time", {{"time", 1}});
    ops::evaluate_modifiers(p.scene());
    const glm::vec3 halfway = middle(shown(p.scene()));
    std::printf("    halfway along the path: %.3f\n", halfway.x);
    CHECK(std::abs(halfway.x - 2.0f) < 0.15f);
    // The scene file keeps the skeleton on the mesh.
    run(p, "save_scene", {{"path", (work_folder() / "carried.shapeword").string()}, {"overwrite", true}});
    CommandProcessor o;
    run(o, "open_scene", {{"path", (work_folder() / "carried.shapeword").string()}});
    CHECK(o.scene().find_by_name("Root")->parent == o.scene().find_by_name("Strip")->id);
}

void test_parts() {
    test::context = "a character in parts moves as one";
    write("Knightly.glb", strip_file(glm::vec3(1.0f), true));
    CommandProcessor p;
    p.set_export_directory(work_folder());
    run(p, "import_gltf", {{"path", "Knightly.glb"}});
    const Object* group = p.scene().find_by_name("Knightly");
    CHECK(group != nullptr);
    if (!group) return;
    CHECK(p.scene().find_by_name("Root")->parent == group->id);
    CHECK(p.scene().find_by_name("Strip")->parent == group->id && p.scene().find_by_name("Strip2")->parent == group->id);
    // Its parts lie in each other (the second part's node is moved, which its skin ignores), as a
    // character's body and clothes do: no warning about one buried in another. (Being the same
    // shape in the same place, they are still a duplicate.)
    const CommandResult checked = run(p, "check_scene", json::object());
    CHECK(checked.data.dump().find("buried") == std::string::npos);
    ops::evaluate_modifiers(p.scene());
    const glm::vec3 before = middle(shown(p.scene()));
    run(p, "set_transform", {{"name", "Knightly"}, {"location", {0, 2, 0}}});
    ops::evaluate_modifiers(p.scene());
    const glm::vec3 after = middle(shown(p.scene()));
    CHECK(std::abs(after.y - before.y - 2.0f) < 1e-3f && std::abs(after.x - before.x) < 1e-3f);
}

void test_import_report() {
    test::context = "import size and the ground";
    // A square 2 m across in the file's x-y plane, made around its middle: it reaches 1 m below the ground.
    Glb g;
    const std::vector<float> positions{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3};
    const int pos = g.add(positions, 3, "VEC3", 5126);
    g.doc["accessors"][pos]["min"] = {-1, -1, 0};
    g.doc["accessors"][pos]["max"] = {1, 1, 0};
    g.doc["meshes"] = {{{"primitives", {{{"attributes", {{"POSITION", pos}}}, {"indices", g.add(indices, 1, "SCALAR", 5123)}}}}}};
    g.doc["nodes"] = {{{"name", "Sign"}, {"mesh", 0}}, {{"name", "View"}, {"camera", 0}, {"translation", {0, 0, 5}}}};
    g.doc["cameras"] = {{{"type", "perspective"}, {"perspective", {{"yfov", 0.6}, {"znear", 0.1}}}}};
    g.doc["scenes"] = {{{"nodes", {0, 1}}}};
    write("sign.glb", g.bytes());
    CommandProcessor p;
    p.set_export_directory(work_folder());
    CommandResult r = run(p, "import_gltf", {{"path", "sign.glb"}});
    std::printf("    %s\n", warnings_of(r).c_str());
    CHECK(warnings_of(r).find("'Sign' reaches 1.00 m below the ground") != std::string::npos);
    CHECK(r.data.contains("bounds") && std::abs(r.data["bounds"]["min"][2].get<double>() + 1.0) < 1e-3);
    r = run(p, "import_gltf", {{"path", "sign.glb"}, {"location", {0, 3, 1}}});
    CHECK(warnings_of(r).find("below the ground") == std::string::npos);

    // The file's camera became the active one; a new camera says so, unless it is made active.
    r = run(p, "create_camera", {{"name", "Mine"}, {"location", {0, -5, 2}}});
    CHECK(r.data.value("note", "").find("stays the active camera") != std::string::npos);
    r = run(p, "create_camera", {{"name", "Mine2"}, {"location", {0, -5, 2}}, {"active", true}});
    CHECK(!r.data.contains("note"));
}

void test_far_pin() {
    test::context = "a cloth pinned to something far away";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Post"}, {"dimensions", {0.2, 0.2, 2}}, {"location", {0, 0, 1}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Flag"}, {"size", 0.5}, {"location", {3, 0, 1.5}}, {"rotation", {90, 0, 0}}});
    CommandResult r = run(p, "simulate_cloth", {{"names", {"Flag"}}, {"pin", "top"}, {"pin_to", "Post"}, {"time", 0.2}});
    std::printf("    %s\n", warnings_of(r).c_str());
    CHECK(warnings_of(r).find("m from 'Post'") != std::string::npos);
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Near"}, {"size", 0.5}, {"location", {0.4, 0, 1.5}}, {"rotation", {90, 0, 0}}});
    r = run(p, "simulate_cloth", {{"names", {"Near"}}, {"pin", "top"}, {"pin_to", "Post"}, {"time", 0.2}});
    CHECK(warnings_of(r).find("m from 'Post'") == std::string::npos);
}

void test_hung_on_moving() {
    test::context = "a cloth hung on something that moves";
    // A banner parented to a cart that drives 3 m in 2 s: it starts where the cart is at 'start',
    // rides along, and is taken off the cart so the motion is not added twice.
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Cart"}, {"dimensions", {0.6, 0.4, 1.2}}, {"location", {0, 0, 0.6}}});
    run(p, "set_keyframe", {{"name", "Cart"}, {"time", 0}, {"location", {-2, 0, 0.6}}, {"interpolation", "linear"}});
    run(p, "set_keyframe", {{"name", "Cart"}, {"time", 2}, {"location", {1, 0, 0.6}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Banner"}, {"size", 0.5}, {"location", {0, 0.3, 0.9}}, {"rotation", {90, 0, 0}}});
    run(p, "set_parent", {{"names", {"Banner"}}, {"parent", "Cart"}});
    const CommandResult r = run(p, "simulate_cloth", {{"names", {"Banner"}}, {"pin", "top"}, {"pin_to", "Cart"}, {"animate", true}, {"time", 2}});
    std::printf("    %s\n", warnings_of(r).c_str());
    CHECK(warnings_of(r).find("taken off 'Cart'") != std::string::npos);
    CHECK(warnings_of(r).find("m from 'Cart'") == std::string::npos);
    CHECK(p.scene().find_by_name("Banner")->parent == 0);
    for (const float t : {0.0f, 2.0f}) {
        run(p, "set_time", {{"time", t}});
        ops::evaluate_modifiers(p.scene());
        const Scene pose = posed(p.scene(), t);
        const Object& banner = *pose.find_by_name("Banner");
        const Bounds b = pose.world_bounds(banner);
        std::printf("    at %.0f s the banner is around x %.3f (the cart at %.1f)\n", t, b.center().x, t == 0.0f ? -2.0 : 1.0);
        CHECK(std::abs(b.center().x - (t == 0.0f ? -2.0f : 1.0f)) < 0.35f);
    }
}

}  // namespace

void run_phase58_tests() {
    test_character_moves_as_one();
    test_parts();
    test_import_report();
    test_far_pin();
    test_hung_on_moving();
}
