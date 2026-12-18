// Phase 33: importing rigged and animated glTF: joints as bones, the file's own weights, and keyframes.

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-3f) {
    return glm::length(a - b) <= tolerance;
}

// A .glb put together by hand: accessors over one binary buffer.
struct Glb {
    json doc = {{"asset", {{"version", "2.0"}}}, {"bufferViews", json::array()}, {"accessors", json::array()}};
    std::vector<std::uint8_t> bin;

    int add(const void* data, std::size_t bytes, std::size_t count, const char* type, int component, bool normalized = false) {
        while (bin.size() % 4) bin.push_back(0);
        const std::size_t offset = bin.size();
        bin.insert(bin.end(), static_cast<const std::uint8_t*>(data), static_cast<const std::uint8_t*>(data) + bytes);
        doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}});
        json a = {{"bufferView", doc["bufferViews"].size() - 1}, {"componentType", component}, {"count", count}, {"type", type}};
        if (normalized) a["normalized"] = true;
        doc["accessors"].push_back(a);
        return static_cast<int>(doc["accessors"].size() - 1);
    }
    template <typename T>
    int add(const std::vector<T>& values, std::size_t per, const char* type, int component, bool normalized = false) {
        return add(values.data(), values.size() * sizeof(T), values.size() / per, type, component, normalized);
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

std::vector<float> quat_values(const glm::quat& q) {
    return {q.x, q.y, q.z, q.w};
}

// A strip 2 m up glTF's +Y, bent by two joints: Root at the bottom, turned 90 degrees about Y (so a
// bone's frame is not the world's), and Tip 1 m up. The animation "Bend" turns Tip 90 degrees about
// its own X; "Wave" turns it the other way. A Box in a Group scaled 2x jumps 1 m in X at t = 1.
std::vector<std::uint8_t> strip_file(const char* interpolation = "LINEAR", int bad_joint = -1, bool bad_count = false, int long_keys = 0) {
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
    if (bad_joint >= 0) joints[4] = static_cast<std::uint8_t>(bad_joint);
    const glm::quat turned = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0));
    const glm::mat4 root = glm::mat4_cast(turned);
    const glm::mat4 tip = root * glm::translate(glm::mat4(1.0f), glm::vec3(0, 1, 0));
    std::vector<float> inverse_binds;
    for (const glm::mat4& m : {glm::inverse(root), glm::inverse(tip)}) {
        inverse_binds.insert(inverse_binds.end(), glm::value_ptr(m), glm::value_ptr(m) + 16);
    }
    const int p = g.add(positions, 3, "VEC3", 5126);
    g.doc["accessors"][p]["min"] = {-0.1, 0, 0};
    g.doc["accessors"][p]["max"] = {0.1, 2, 0};
    const json strip_attributes = {{"POSITION", p}, {"NORMAL", g.add(normals, 3, "VEC3", 5126)},
                                   {"JOINTS_0", g.add(joints, 4, "VEC4", 5121)}, {"WEIGHTS_0", g.add(weights, 4, "VEC4", 5121, true)}};
    const int strip_indices = g.add(indices, 1, "SCALAR", 5123);
    const std::vector<float> box{0, 0, 0, 0.2f, 0, 0, 0, 0.2f, 0};
    const int box_positions = g.add(box, 3, "VEC3", 5126);
    g.doc["meshes"] = {{{"primitives", {{{"attributes", strip_attributes}, {"indices", strip_indices}}}}},
                       {{"primitives", {{{"attributes", {{"POSITION", box_positions}}}}}}}};
    g.doc["skins"] = {{{"joints", {1, 2}}, {"inverseBindMatrices", g.add(inverse_binds, 16, "MAT4", 5126)}}};
    g.doc["nodes"] = {{{"name", "Strip"}, {"mesh", 0}, {"skin", 0}},
                      {{"name", "Root"}, {"rotation", quat_values(turned)}, {"children", {2}}},
                      {{"name", "Tip"}, {"translation", {0, 1, 0}}},
                      {{"name", "Group"}, {"scale", {2, 2, 2}}, {"children", {4}}},
                      {{"name", "Box"}, {"mesh", 1}}};
    g.doc["scenes"] = {{{"nodes", {0, 1, 3}}}};

    const bool cubic = std::string(interpolation) == "CUBICSPLINE";
    const std::vector<float> times{0.0f, 1.0f};
    const int input = g.add(times, 1, "SCALAR", 5126);
    json animations = json::array();
    for (const float direction : {1.0f, -1.0f}) {
        const glm::quat bent = glm::angleAxis(glm::radians(90.0f * direction), glm::vec3(1, 0, 0));
        std::vector<float> turn;
        for (const glm::quat& q : {glm::quat(1, 0, 0, 0), bent}) {
            if (cubic) turn.insert(turn.end(), {0, 0, 0, 0});  // flat tangents
            for (float v : quat_values(q)) turn.push_back(v);
            if (cubic) turn.insert(turn.end(), {0, 0, 0, 0});
        }
        if (bad_count) turn.insert(turn.end(), {0, 0, 0, 1});
        const std::vector<float> jump{0, 0, 0, 1, 0, 0};
        animations.push_back({{"name", direction > 0 ? "Bend" : "Wave"},
                              {"samplers", {{{"input", input}, {"output", g.add(turn, 4, "VEC4", 5126)}, {"interpolation", interpolation}},
                                            {{"input", input}, {"output", g.add(jump, 3, "VEC3", 5126)}, {"interpolation", "STEP"}}}},
                              {"channels", {{{"sampler", 0}, {"target", {{"node", 2}, {"path", "rotation"}}}},
                                            {{"sampler", 1}, {"target", {{"node", 4}, {"path", "translation"}}}}}}});
    }
    if (long_keys > 0) {  // "Long": Tip swings back and forth, 60 keys a second
        std::vector<float> at, turn;
        for (int k = 0; k < long_keys; ++k) {
            at.push_back(static_cast<float>(k) / 60.0f);
            for (float v : quat_values(glm::angleAxis(glm::radians(30.0f * std::sin(0.3f * static_cast<float>(k))), glm::vec3(1, 0, 0)))) {
                turn.push_back(v);
            }
        }
        const int long_input = g.add(at, 1, "SCALAR", 5126);
        animations.push_back({{"name", "Long"},
                              {"samplers", {{{"input", long_input}, {"output", g.add(turn, 4, "VEC4", 5126)}}}},
                              {"channels", {{{"sampler", 0}, {"target", {{"node", 2}, {"path", "rotation"}}}}}}});
    }
    g.doc["animations"] = animations;
    return g.bytes();
}

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p33";
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// The middle of the strip's shown vertices that were at height `z` before bending, in the world.
glm::vec3 row(const Scene& scene, float z) {
    const Object& o = *scene.find_by_name("Strip");
    const glm::mat4 world = scene.world_matrix(o);
    glm::vec3 sum(0.0f);
    int n = 0;
    for (std::size_t i = 0; i < o.unskinned_mesh()->positions.size(); ++i) {
        if (std::abs(glm::vec3(world * glm::vec4(o.unskinned_mesh()->positions[i], 1.0f)).z - z) > 1e-4f) continue;
        sum += glm::vec3(world * glm::vec4(o.shown_mesh()->positions[i], 1.0f));
        ++n;
    }
    return n ? sum / static_cast<float>(n) : glm::vec3(1e9f);
}

CommandResult import(CommandProcessor& p, const std::vector<std::uint8_t>& file, json args = json::object()) {
    p.set_export_directory(work_folder());
    write(work_folder() / "strip.glb", file);
    args["path"] = "strip.glb";
    return p.execute("import_gltf", args);
}

void test_skeleton() {
    test::context = "skeleton";
    CommandProcessor p;
    const CommandResult r = import(p, strip_file());
    CHECK(r.ok);
    if (!r.ok) {
        std::printf("    %s\n", r.data.dump().c_str());
        return;
    }
    CHECK(r.data["bones"] == 2 && r.data["skinned_meshes"] == 1);
    CHECK(r.data["clips"].size() == 2 && r.data["clips"][0]["name"] == "Bend" && r.data["clips"][1]["name"] == "Wave" && r.data["playing"] == "Bend");
    const Scene& scene = p.scene();
    const Object& root = *scene.find_by_name("Root");
    const Object& tip = *scene.find_by_name("Tip");
    CHECK(root.type == ObjectType::Bone && tip.type == ObjectType::Bone && tip.parent == root.id);
    // Bones have no rotation of their own at rest; the file's turned frame is taken out.
    CHECK(near(root.transform.rotation, glm::vec3(0.0f), 1e-3f) && near(tip.transform.rotation, glm::vec3(0.0f), 1e-3f));
    CHECK(near(tip.transform.translation, {0, 0, 1}));
    CHECK(near(root.bone.tail, {0, 0, 1}));        // toward its child
    CHECK(near(tip.bone.tail, {0, 0, 0.5f}));      // a leaf: to the middle of the part it moves
    const Object& strip = *scene.find_by_name("Strip");
    CHECK(strip.skin.bound() && strip.skin.given && strip.skin.weights == strip.skin.given && strip.skin.error.empty());
    CHECK(tip.animation.plays.size() == 1 && tip.animation.plays[0].track->rotation.size() >= 2 && root.animation.empty());
}

void test_motion(const char* interpolation) {
    static std::string context;
    context = std::string("motion, ") + interpolation;
    test::context = context.c_str();
    CommandProcessor p;
    const CommandResult r = import(p, strip_file(interpolation));
    CHECK(r.ok);
    if (!r.ok) return;
    // At rest the strip is where the file has it, stood up in Z.
    const Scene start = posed(p.scene(), 0.0f);
    CHECK(near(row(start, 2.0f), {0, 0, 2}));
    // Tip turns 90 degrees about its own X axis, which the root's turn makes the file's -Z: the
    // top swings over to +X. Halfway, it is at 45 degrees.
    const Scene half = posed(p.scene(), 0.5f);
    CHECK(near(row(half, 2.0f), {std::sin(glm::radians(45.0f)), 0, 1 + std::cos(glm::radians(45.0f))}, 2e-3f));
    const Scene end = posed(p.scene(), 1.0f);
    CHECK(near(row(end, 2.0f), {1, 0, 1}));
    CHECK(near(row(end, 0.5f), {0, 0, 0.5f}));       // the root's part stays
    CHECK(near(row(end, 1.0f), {0, 0, 1}, 1e-3f));   // the joint itself does not move
    // The box steps 1 m inside its group, which is scaled 2x.
    const auto box = [](const Scene& s) { return glm::vec3(s.world_matrix(*s.find_by_name("Box"))[3]); };
    CHECK(near(box(posed(p.scene(), 0.9f)), {0, 0, 0}) && near(box(end), {2, 0, 0}));
    CHECK(near(p.scene().find_by_name("Box")->transform.scale, {2, 2, 2}));
}

void test_choices_and_files() {
    test::context = "animation choice and files";
    CommandProcessor p;
    CHECK(import(p, strip_file(), {{"animation", "Wave"}}).ok);
    CHECK(near(row(posed(p.scene(), 1.0f), 2.0f), {-1, 0, 1}));
    CommandProcessor q;
    CHECK(import(q, strip_file(), {{"animation", "1"}, {"scale", 2}, {"location", {5, 0, 0}}}).ok);
    CHECK(near(row(posed(q.scene(), 1.0f), 4.0f), {3, 0, 2}));  // all of it twice the size, 5 m over
    CHECK(near(glm::vec3(q.scene().world_matrix(*q.scene().find_by_name("Box"))[3]), {5, 0, 0}));
    const CommandResult missing = import(q, strip_file(), {{"animation", "Run"}});
    CHECK(!missing.ok && missing.data["error"].get<std::string>().find("'Bend', 'Wave'") != std::string::npos);

    // Saved and opened, the file's weights come along.
    Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    ops::evaluate_modifiers(reopened);
    const Object& strip = *reopened.find_by_name("Strip");
    CHECK(strip.skin.given && strip.skin.weights == strip.skin.given);
    CHECK(near(row(posed(reopened, 1.0f), 2.0f), {-1, 0, 1}));
    // Rebinding makes weights of its own.
    CHECK(p.execute("bind_skin", {{"names", {"Strip"}}, {"root", "Root"}}).ok);
    CHECK(!p.scene().find_by_name("Strip")->skin.given);
}

// A long motion (over five minutes at 60 keys a second) saves and opens again, quickly.
void test_long_motion() {
    test::context = "long motion";
    CommandProcessor p;
    CHECK(import(p, strip_file("LINEAR", -1, false, 20000), {{"animation", "Long"}}).ok);
    const Object& tip = *p.scene().find_by_name("Tip");
    CHECK(tip.animation.end_time() > 333.0f && tip.animation.end_time() < 334.0f);
    const auto start = std::chrono::steady_clock::now();
    Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    ops::evaluate_modifiers(reopened);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("    a 333 s motion saved and opened in %.0f ms\n", ms);
    const float t = 200.0f + 1.0f / 120.0f;
    CHECK(near(row(posed(reopened, t), 2.0f), row(posed(p.scene(), t), 2.0f), 1e-4f));
}

void test_bad_files() {
    test::context = "bad rigged files";
    CommandProcessor p;
    const CommandResult joint = import(p, strip_file("LINEAR", 7));
    CHECK(!joint.ok && joint.data["error"].get<std::string>().find("joint") != std::string::npos);
    const CommandResult count = import(p, strip_file("LINEAR", -1, true));
    CHECK(!count.ok && count.data["error"].get<std::string>().find("do not match") != std::string::npos);
    CHECK(p.scene().objects().empty());
}

// The arm of phase 32, bent by keys and with a knob riding on its top bone, out to glTF and back:
// it moves the same.
void test_round_trip() {
    test::context = "round trip";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Arm"}, {"radius", 0.15}, {"depth", 1.8},
                                         {"location", {0, 0, 0.9}}, {"segments", 24}})
              .ok);
    CHECK(p.execute("add_modifier", {{"name", "Arm"}, {"type", "remesh"}, {"voxel_size", 0.03}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Knob"}, {"radius", 0.2}, {"location", {0, 0, 1.9}}}).ok);
    CHECK(p.execute("create_bones", {{"bones", {{{"name", "Upper"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 0.6}}},
                                                {{"name", "Middle"}, {"head", {0, 0, 0.6}}, {"tail", {0, 0, 1.2}}, {"parent", "Upper"}},
                                                {{"name", "Top"}, {"head", {0, 0, 1.2}}, {"tail", {0, 0, 1.8}}, {"parent", "Middle"}, {"parts", {"Knob"}}}}}})
              .ok);
    CHECK(p.execute("bind_skin", {{"names", {"Arm"}}}).ok);
    CHECK(p.execute("pose_bones", {{"time", 0}, {"rest", true}}).ok);
    CHECK(p.execute("pose_bones", {{"time", 1}, {"pose", {{"Middle", {60, 0, 30}}, {"Top", {0, -40, 0}}}}}).ok);
    CHECK(p.execute("pose_bones", {{"time", 2}, {"pose", {{"Upper", {0, 20, 0}}, {"Middle", {-30, 0, 0}}}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Upper"}, {"time", 0}, {"location", {0, 0, 0}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Upper"}, {"time", 2}, {"location", {1, 0.5, 0}}}).ok);
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    write(work_folder() / "arm.glb", glb);

    CommandProcessor q;
    q.set_export_directory(work_folder());
    const auto start = std::chrono::steady_clock::now();
    const CommandResult r = q.execute("import_gltf", {{"path", "arm.glb"}});
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    CHECK(r.ok);
    if (!r.ok) {
        std::printf("    %s\n", r.data.dump().c_str());
        return;
    }
    std::printf("    rigged arm (%zu vertices) imported in %.1f ms\n", p.scene().find_by_name("Arm")->shown_mesh()->positions.size(), ms);
    CHECK(r.data["bones"] == 3);
    const Scene& back = q.scene();
    CHECK(back.find(back.find_by_name("Top")->parent)->name == "Middle");
    CHECK(near(back.find_by_name("Top")->bone.tail, {0, 0, 0.6f}));

    // Every vertex of the imported arm against the original one that was in the same place at rest.
    const Object& a = *p.scene().find_by_name("Arm");
    const Object& b = *back.find_by_name("Arm");
    const glm::mat4 wa = p.scene().world_matrix(a), wb = back.world_matrix(b);
    std::vector<std::size_t> match;
    float worst_rest = 0.0f;
    for (std::size_t i = 0; i < b.unskinned_mesh()->positions.size(); i += 5) {
        const glm::vec3 pb(wb * glm::vec4(b.unskinned_mesh()->positions[i], 1.0f));
        std::size_t best = 0;
        float distance = 1e30f;
        for (std::size_t j = 0; j < a.unskinned_mesh()->positions.size(); ++j) {
            const float d = glm::length(glm::vec3(wa * glm::vec4(a.unskinned_mesh()->positions[j], 1.0f)) - pb);
            if (d < distance) {
                distance = d;
                best = j;
            }
        }
        worst_rest = std::max(worst_rest, distance);
        match.push_back(best);
    }
    CHECK(worst_rest < 1e-4f);
    float worst = 0.0f, knob = 0.0f;
    for (const float t : {0.0f, 0.4f, 1.0f, 1.37f, 2.0f, 2.5f}) {
        const Scene sa = posed(p.scene(), t), sb = posed(back, t);
        const Object& oa = *sa.find_by_name("Arm");
        const Object& ob = *sb.find_by_name("Arm");
        const glm::mat4 ma = sa.world_matrix(oa), mb = sb.world_matrix(ob);
        for (std::size_t k = 0; k < match.size(); ++k) {
            const glm::vec3 va(ma * glm::vec4(oa.shown_mesh()->positions[match[k]], 1.0f));
            const glm::vec3 vb(mb * glm::vec4(ob.shown_mesh()->positions[5 * k], 1.0f));
            worst = std::max(worst, glm::length(va - vb));
        }
        knob = std::max(knob, glm::length(glm::vec3(sa.world_matrix(*sa.find_by_name("Knob"))[3]) -
                                          glm::vec3(sb.world_matrix(*sb.find_by_name("Knob"))[3])));
    }
    std::printf("    round trip: vertices within %.2f mm, the knob within %.2f mm\n", worst * 1000.0f, knob * 1000.0f);
    CHECK(worst < 2e-3f && knob < 2e-3f);
}

}  // namespace

void run_phase33_tests() {
    test_skeleton();
    test_motion("LINEAR");
    test_motion("CUBICSPLINE");
    test_choices_and_files();
    test_bad_files();
    test_long_motion();
    test_round_trip();
}
