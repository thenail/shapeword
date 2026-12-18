// Phase 32: bones, skinning with automatic weights, posing and reaching, saving and glTF skins.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/skin.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

bool near(float a, float b, float tolerance = 1e-3f) {
    return std::abs(a - b) <= tolerance;
}

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-3f) {
    return glm::length(a - b) <= tolerance;
}

glm::vec3 vec(const json& v) {
    return {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
}

// A 1.8 m upright tube with rings every few centimeters, and three bones up its middle.
void make_arm(CommandProcessor& p, bool parts = false) {
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Arm"}, {"radius", 0.15}, {"depth", 1.8},
                                         {"location", {0, 0, 0.9}}, {"segments", 24}})
              .ok);
    CHECK(p.execute("add_modifier", {{"name", "Arm"}, {"type", "remesh"}, {"voxel_size", 0.03}}).ok);
    if (parts) {
        CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Knob"}, {"radius", 0.2}, {"location", {0, 0, 1.9}}}).ok);
    }
    json top = {{"name", "Top"}, {"head", {0, 0, 1.2}}, {"tail", {0, 0, 1.8}}, {"parent", "Middle"}};
    if (parts) top["parts"] = {"Knob"};
    const CommandResult made = p.execute("create_bones", {{"bones", {{{"name", "Upper"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 0.6}}},
                                                                      {{"name", "Middle"}, {"head", {0, 0, 0.6}}, {"tail", {0, 0, 1.2}}, {"parent", "Upper"}},
                                                                      top}}});
    CHECK(made.ok);
}

// The world position of the shown (bent) vertex nearest to where `rest` was before bending.
glm::vec3 follow(const Scene& scene, const std::string& name, const glm::vec3& rest) {
    const Object& o = *scene.find_by_name(name);
    const Mesh& base = *o.unskinned_mesh();
    const Mesh& shown = *o.shown_mesh();
    const glm::mat4 world = scene.world_matrix(o);
    std::size_t best = 0;
    float distance = 1e30f;
    for (std::size_t i = 0; i < base.positions.size(); ++i) {
        const float d = glm::length(glm::vec3(world * glm::vec4(base.positions[i], 1.0f)) - rest);
        if (d < distance) {
            distance = d;
            best = i;
        }
    }
    return glm::vec3(world * glm::vec4(shown.positions[best], 1.0f));
}

// How far the vertex nearest to `rest` has moved from where it was.
float moved(const Scene& scene, const std::string& name, const glm::vec3& rest) {
    const Object& o = *scene.find_by_name(name);
    const Mesh& base = *o.unskinned_mesh();
    const glm::mat4 world = scene.world_matrix(o);
    std::size_t best = 0;
    float distance = 1e30f;
    for (std::size_t i = 0; i < base.positions.size(); ++i) {
        const float d = glm::length(glm::vec3(world * glm::vec4(base.positions[i], 1.0f)) - rest);
        if (d < distance) {
            distance = d;
            best = i;
        }
    }
    return glm::length(follow(scene, name, rest) - glm::vec3(world * glm::vec4(base.positions[best], 1.0f)));
}

void test_bones() {
    test::context = "bones";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Hand.L"}, {"radius", 0.05}, {"location", {0.5, 0, 1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Hand.R"}, {"radius", 0.05}, {"location", {-0.5, 0, 1}}}).ok);
    const CommandResult r = p.execute(
        "create_bones", {{"mirror", true},
                         {"bones", {{{"name", "Spine"}, {"head", {0, 0, 0.8}}, {"tail", {0, 0, 1.4}}},
                                    {{"name", "Arm.L"}, {"head", {0.1, 0, 1.3}}, {"tail", {0.5, 0, 1.0}}, {"parent", "Spine"}, {"parts", {"Hand.L"}}}}}});
    CHECK(r.ok);
    CHECK(r.data["bones"].size() == 3);  // the spine is in the middle: not mirrored
    const Object* right = p.scene().find_by_name("Arm.R");
    CHECK(right && right->type == ObjectType::Bone);
    CHECK(right && p.scene().find(right->parent)->name == "Spine");
    CHECK(p.scene().find_by_name("Hand.L")->parent == p.scene().find_by_name("Arm.L")->id);
    CHECK(p.scene().find_by_name("Hand.R")->parent == right->id);  // the mirrored part
    const json got = p.execute("get_scene", {{"names", {"Arm.R"}}}).data["objects"][0];
    CHECK(got["type"] == "bone");
    CHECK(near(vec(got["head"]), {-0.1f, 0, 1.3f}) && near(vec(got["tail"]), {-0.5f, 0, 1.0f}));
    CHECK(near(got["length"].get<float>(), 0.5f));
    // A bone is not a lamp or camera: check_scene does not say it is inside something.
    const CommandResult check = p.execute("check_scene");
    CHECK(check.ok && check.data.dump().find("Spine") == std::string::npos);

    // Turning the spine carries the arm bones and their hands.
    CHECK(p.execute("pose_bones", {{"pose", {{"Spine", {0, 0, 90}}}}}).ok);
    const glm::vec3 hand(p.scene().world_matrix(*p.scene().find_by_name("Hand.L"))[3]);
    CHECK(near(hand, {0.0f, 0.5f, 1.0f}));

    // Mistakes.
    CHECK(!p.execute("create_bones", {{"bones", {{{"name", "Dot"}, {"head", {1, 1, 1}}, {"tail", {1, 1, 1}}}}}}).ok);
    CHECK(!p.execute("create_bones", {{"bones", {{{"name", "Lost"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 1}}, {"parent", "Nobody"}}}}}).ok);
    CHECK(!p.execute("create_bones", {{"bones", {{{"name", "Twin"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 1}}},
                                                 {{"name", "Twin"}, {"head", {0, 0, 1}}, {"tail", {0, 0, 2}}}}}}).ok);
    CHECK(!p.execute("create_bones", {{"bones", {{{"name", "Odd"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 1}}, {"roll", 3}}}}}).ok);
    CHECK(!p.execute("pose_bones", {{"pose", {{"Hand.L", {0, 0, 10}}}}}).ok);  // not a bone
    CHECK(!p.execute("pose_bones", {{"pose", {{"Nobody", {0, 0, 10}}}}}).ok);
    CHECK(!p.execute("pose_bones", json::object()).ok);
}

void test_skin() {
    test::context = "skin";
    CommandProcessor p;
    make_arm(p);
    const CommandResult bound = p.execute("bind_skin", {{"names", {"Arm"}}});
    CHECK(bound.ok);
    CHECK(bound.data["bound"][0]["vertices_per_bone"].size() == 3);
    CHECK(!bound.data.contains("warnings"));
    const Object& arm = *p.scene().find_by_name("Arm");
    CHECK(arm.skin.bound() && arm.skin.weights && arm.skin.error.empty());
    const SkinWeights& w = *arm.skin.weights;
    CHECK(w.joints.size() == arm.unskinned_mesh()->positions.size());
    bool sums = true;
    for (const glm::vec4& v : w.weights) sums = sums && near(v.x + v.y + v.z + v.w, 1.0f, 1e-4f);
    CHECK(sums);
    // At rest it is unbent.
    CHECK(moved(p.scene(), "Arm", {0.15f, 0, 1.5f}) < 1e-5f);

    // Bend the middle by 90 degrees about x: the top of the tube follows the top bone's tail.
    CHECK(p.execute("pose_bones", {{"pose", {{"Middle", {90, 0, 0}}}}}).ok);
    const glm::vec3 tip = follow(p.scene(), "Arm", {0, 0, 1.8f});
    CHECK(near(tip, {0, -1.2f, 0.6f}, 0.04f));
    // The bottom stays put, and the middle of the lower bone barely moves.
    CHECK(moved(p.scene(), "Arm", {0, 0, 0}) < 1e-4f);
    const float halfway = moved(p.scene(), "Arm", {0.15f, 0, 0.3f});
    const float near_joint = moved(p.scene(), "Arm", {0.15f, 0, 0.45f});
    std::printf("    a 90 degree bend moves the surface below the joint %.1f cm one radius away (Blender 1.5), %.1f cm two radii away (Blender 0)\n",
                near_joint * 100.0f, halfway * 100.0f);
    CHECK(halfway < 0.002f && near_joint > 0.005f && near_joint < 0.03f);
    // Bounds follow the bent shape.
    const Bounds b = p.scene().world_bounds(arm);
    CHECK(b.min.y < -1.1f && b.max.z < 1.0f);

    // Turning the root moves the whole tube.
    CHECK(p.execute("pose_bones", {{"rest", true}, {"pose", {{"Upper", {0, 0, 0}}}}}).ok);
    CHECK(p.execute("set_transform", {{"name", "Upper"}, {"location", {2, 0, 0}}}).ok);
    CHECK(near(follow(p.scene(), "Arm", {0, 0, 1.8f}), {2, 0, 1.8f}, 0.04f));

    // Undo takes back the move; undoing the binding frees the mesh.
    CHECK(p.execute("undo").ok);
    CHECK(moved(p.scene(), "Arm", {0, 0, 1.8f}) < 1e-4f);
    CHECK(p.execute("bind_skin", {{"names", {"Arm"}}, {"unbind", true}}).ok);
    CHECK(!p.scene().find_by_name("Arm")->skin.bound() && !p.scene().find_by_name("Arm")->skinned);

    // A deleted bone: the skin reports it and the mesh shows unbent.
    CHECK(p.execute("bind_skin", {{"names", {"Arm"}}}).ok);
    CHECK(p.execute("pose_bones", {{"pose", {{"Middle", {90, 0, 0}}}}}).ok);
    CHECK(p.execute("delete_objects", {{"names", {"Top"}}}).ok);
    const json described = p.execute("get_scene", {{"names", {"Arm"}}}).data["objects"][0];
    CHECK(described.contains("skin") && described["skin"].contains("error"));
    CHECK(moved(p.scene(), "Arm", {0, 0, 1.8f}) < 1e-4f);

    // Mistakes.
    CHECK(!p.execute("bind_skin", {{"names", {"Upper"}}}).ok);           // a bone is not a mesh
    CHECK(!p.execute("bind_skin", {{"names", {"Arm"}}, {"root", "Nobody"}}).ok);
}

void test_reach_around_surface() {
    test::context = "weights do not cross the surface";
    // Two legs joined at the top: the inside of one leg must not follow the other leg's bones.
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Legs"}, {"radius", 0.07}, {"depth", 0.9}, {"location", {0.09, 0, 0.45}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Other"}, {"radius", 0.07}, {"depth", 0.9}, {"location", {-0.09, 0, 0.45}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Hips"}, {"dimensions", {0.36, 0.16, 0.2}}, {"location", {0, 0, 0.95}}}).ok);
    CHECK(p.execute("boolean", {{"target", "Legs"}, {"tools", {"Other", "Hips"}}, {"operation", "union"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Legs"}, {"type", "remesh"}, {"voxel_size", 0.015}}).ok);
    CHECK(p.execute("create_bones", {{"mirror", true},
                                     {"bones", {{{"name", "Pelvis"}, {"head", {0, 0, 0.85}}, {"tail", {0, 0, 1.05}}},
                                                {{"name", "Leg.L"}, {"head", {0.09, 0, 0.85}}, {"tail", {0.09, 0, 0.0}}, {"parent", "Pelvis"}}}}})
              .ok);
    CHECK(p.execute("bind_skin", {{"names", {"Legs"}}}).ok);
    const Object& legs = *p.scene().find_by_name("Legs");
    const glm::mat4 world = p.scene().world_matrix(legs);
    const SkinWeights& w = *legs.skin.weights;
    const ObjectId left = p.scene().find_by_name("Leg.L")->id, right = p.scene().find_by_name("Leg.R")->id;
    std::size_t inner = 0, crossed = 0;
    for (std::size_t i = 0; i < w.joints.size(); ++i) {
        const glm::vec3 v(world * glm::vec4(legs.unskinned_mesh()->positions[i], 1.0f));
        if (v.z > 0.6f || v.x < 0.0f || v.x > 0.05f) continue;  // the inner side of the left leg, below the hips
        ++inner;
        for (int k = 0; k < 4; ++k) {
            const ObjectId bone = legs.skin.bones[w.joints[i][static_cast<std::size_t>(k)]];
            if (bone == right && w.weights[i][k] > 0.0f) ++crossed;
        }
        (void)left;
    }
    std::printf("    %zu vertices on the inside of the left leg, %zu follow the right leg\n", inner, crossed);
    CHECK(inner > 20 && crossed == 0);

    // Lifting the right leg leaves the left one where it is.
    CHECK(p.execute("pose_bones", {{"pose", {{"Leg.R", {-60, 0, 0}}}}}).ok);
    CHECK(moved(p.scene(), "Legs", {0.16f, 0, 0.3f}) < 1e-4f);
    CHECK(follow(p.scene(), "Legs", {-0.09f, 0, 0.0f}).y < -0.6f);
}

void test_reach() {
    test::context = "reach";
    CommandProcessor p;
    make_arm(p);
    // Two bones: an exact reach, bending toward -y.
    CommandResult r = p.execute("pose_bones", {{"reach", {{"bone", "Middle"}, {"target", {0, 0, 0.9}}, {"bend", {0, -1, 0}}}}});
    CHECK(r.ok && r.data["reach"][0]["distance_left"].get<float>() < 1e-3f);
    const Scene& s = p.scene();
    const Object& middle = *s.find_by_name("Middle");
    CHECK(glm::vec3(s.world_matrix(middle)[3]).y < -0.3f);  // the joint bent forward, toward -y
    // Out of reach: it points at the target and says so.
    r = p.execute("pose_bones", {{"reach", {{"bone", "Top"}, {"target", {0, 5, 1}}, {"chain", 3}}}});
    CHECK(r.ok && r.data["reach"][0]["distance_left"].get<float>() > 1.0f && r.data["reach"][0].contains("note"));
    const glm::vec3 tail(s.world_matrix(*s.find_by_name("Top")) * glm::vec4(s.find_by_name("Top")->bone.tail, 1.0f));
    CHECK(near(glm::normalize(tail), glm::normalize(glm::vec3(0, 5, 1)), 0.01f));
    // Three bones curl to a point inside their reach.
    r = p.execute("pose_bones", {{"rest", true}, {"reach", {{"bone", "Top"}, {"target", {0, 0.9, 0.6}}, {"chain", 3}}}});
    CHECK(r.ok && r.data["reach"][0]["distance_left"].get<float>() < 1e-3f);
    // An object as the target, keyed at a time.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Goal"}, {"size", 0.1}, {"location", {0.5, 0, 1.2}}}).ok);
    r = p.execute("pose_bones", {{"time", 1}, {"reach", {{"bone", "Top"}, {"target", "Goal"}, {"chain", 2}}}});
    CHECK(r.ok && r.data["reach"][0]["distance_left"].get<float>() < 1e-3f);
    CHECK(s.find_by_name("Top")->animation.rotation.size() == 1);
    CHECK(!p.execute("pose_bones", {{"reach", {{"bone", "Top"}, {"target", "Nobody"}}}}).ok);
    CHECK(!p.execute("pose_bones", {{"reach", {{"bone", "Top"}, {"target", {0, 0, 1}}, {"chain", 0}}}}).ok);
}

void test_animation_and_files() {
    test::context = "animation and files";
    CommandProcessor p;
    make_arm(p, true);
    CHECK(p.execute("bind_skin", {{"names", {"Arm"}}}).ok);
    CHECK(p.execute("pose_bones", {{"time", 0}, {"rest", true}}).ok);
    const CommandResult keyed = p.execute("pose_bones", {{"time", 2}, {"pose", {{"Middle", {90, 0, 0}}}}, {"interpolation", "linear"}});
    CHECK(keyed.ok && keyed.data["animation_end"].get<float>() == 2.0f);
    // A static pose on a keyed bone would not show: it says so.
    const CommandResult still = p.execute("pose_bones", {{"pose", {{"Middle", {10, 0, 0}}}}});
    CHECK(still.ok && still.data.contains("warnings"));
    CHECK(p.execute("undo").ok);

    const Scene half = posed(p.scene(), 1.0f);
    const glm::vec3 tip = follow(half, "Arm", {0, 0, 1.8f});
    // 45 degrees about the joint at 0.6 m: the tip is 1.2 m out along that angle.
    CHECK(near(tip, {0, -1.2f * std::sin(glm::radians(45.0f)), 0.6f + 1.2f * std::cos(glm::radians(45.0f))}, 0.04f));
    // The knob rides along on the top bone.
    const glm::vec3 knob(half.world_matrix(*half.find_by_name("Knob"))[3]);
    CHECK(knob.y < -0.8f);

    // Saved and opened again, it bends the same.
    const std::vector<std::uint8_t> file = io::save_scene(p.scene(), "test");
    Scene reopened = io::load_scene(file).scene;
    ops::evaluate_modifiers(reopened);
    const Object& arm = *reopened.find_by_name("Arm");
    CHECK(arm.skin.bound() && arm.skin.bones.size() == 3 && reopened.find(arm.skin.bones[2])->name == "Top");
    CHECK(near(follow(posed(reopened, 1.0f), "Arm", {0, 0, 1.8f}), tip, 1e-4f));
    CHECK(near(reopened.find_by_name("Top")->bone.tail, {0, 0, 0.6f}));

    // The live window gets the weights and bends the mesh itself.
    io::LiveSceneWriter writer;
    io::LiveSceneReader reader;
    const Scene live = reader.read(writer.write(p.scene())).scene;
    const Object& shown = *live.find_by_name("Arm");
    CHECK(shown.skin.weights && shown.modifiers.empty());
    CHECK(near(follow(posed(live, 1.0f), "Arm", {0, 0, 1.8f}), tip, 1e-4f));

    // glTF: bones are joints of a skin, the mesh carries joints and weights, and the bones' keys are
    // the animation.
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    std::uint32_t length = 0;
    std::memcpy(&length, glb.data() + 12, 4);
    const json doc = json::parse(std::string(reinterpret_cast<const char*>(glb.data() + 20), length));
    CHECK(doc.contains("skins") && doc["skins"].size() == 1);
    CHECK(doc["skins"][0]["joints"].size() == 3);
    const int matrices = doc["skins"][0]["inverseBindMatrices"].get<int>();
    CHECK(doc["accessors"][matrices]["type"] == "MAT4" && doc["accessors"][matrices]["count"] == 3);
    bool weighted = false;
    for (const json& mesh : doc["meshes"]) {
        const json& a = mesh["primitives"][0]["attributes"];
        weighted = weighted || (a.contains("JOINTS_0") && a.contains("WEIGHTS_0"));
    }
    CHECK(weighted);
    CHECK(doc.contains("animations") && doc["animations"][0]["channels"].size() >= 3);
    // Only the mesh chosen: its bones come along.
    const std::vector<std::uint8_t> only = io::export_glb(p.scene(), {p.scene().find_by_name("Arm")->id});
    std::memcpy(&length, only.data() + 12, 4);
    CHECK(json::parse(std::string(reinterpret_cast<const char*>(only.data() + 20), length))["skins"][0]["joints"].size() == 3);
}

void test_stiff_triangles() {
    test::context = "long triangles across joints";
    // A plain cylinder has one row of side faces: they run from the bottom to the top and cannot bend.
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Arm"}, {"radius", 0.15}, {"depth", 1.8}, {"location", {0, 0, 0.9}}}).ok);
    CHECK(p.execute("create_bones", {{"bones", {{{"name", "Low"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 0.9}}},
                                                {{"name", "High"}, {"head", {0, 0, 0.9}}, {"tail", {0, 0, 1.8}}, {"parent", "Low"}}}}})
              .ok);
    const CommandResult r = p.execute("bind_skin", {{"names", {"Arm"}}});
    CHECK(r.ok && r.data.contains("warnings") && r.data["bound"][0].contains("triangles_across_joints"));
}

void test_speed() {
    test::context = "speed";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Body"}, {"radius", 1}, {"segments", 256}, {"rings", 128},
                                         {"scale", {0.3, 0.3, 2}}})
              .ok);
    json bones = json::array();
    for (int i = 0; i < 16; ++i) {
        json b = {{"name", "Bone" + std::to_string(i)}, {"head", {0, 0, -2 + i * 0.25}}, {"tail", {0, 0, -2 + (i + 1) * 0.25}}};
        if (i > 0) b["parent"] = "Bone" + std::to_string(i - 1);
        bones.push_back(b);
    }
    CHECK(p.execute("create_bones", {{"bones", bones}}).ok);
    auto start = std::chrono::steady_clock::now();
    CHECK(p.execute("bind_skin", {{"names", {"Body"}}}).ok);
    const double bind = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    json pose = json::object();
    for (int i = 0; i < 16; ++i) pose["Bone" + std::to_string(i)] = {10, 0, 0};
    start = std::chrono::steady_clock::now();
    CHECK(p.execute("pose_bones", {{"pose", pose}}).ok);
    const double bend = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    32k vertices, 16 bones: bound in %.0f ms, bent in %.1f ms\n", bind, bend);
    // A full circle in 16 steps of 10 degrees bends the 4 m capsule a long way from upright.
    const Bounds b = p.scene().world_bounds(*p.scene().find_by_name("Body"));
    CHECK(b.max.z < 1.5f);
}

}  // namespace

void run_phase32_tests() {
    test_bones();
    test_skin();
    test_reach_around_surface();
    test_reach();
    test_animation_and_files();
    test_stiff_triangles();
    test_speed();
}
