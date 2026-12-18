// Phase 35: shape keys: whole-mesh shapes made from deformers, other objects or a pull, weighted and
// keyed over time, played in clips, kept under a skin, in scene files and in glTF morph targets.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/shape_keys.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

struct Glb {
    json doc = {{"asset", {{"version", "2.0"}}}, {"bufferViews", json::array()}, {"accessors", json::array()}};
    std::vector<std::uint8_t> bin;

    int view(const void* data, std::size_t bytes) {
        while (bin.size() % 4) bin.push_back(0);
        const std::size_t offset = bin.size();
        bin.insert(bin.end(), static_cast<const std::uint8_t*>(data), static_cast<const std::uint8_t*>(data) + bytes);
        doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}});
        return static_cast<int>(doc["bufferViews"].size() - 1);
    }
    template <typename T>
    int add(const std::vector<T>& values, std::size_t per, const char* type, int component) {
        const int v = view(values.data(), values.size() * sizeof(T));
        doc["accessors"].push_back({{"bufferView", v}, {"componentType", component}, {"count", values.size() / per}, {"type", type}});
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
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p35";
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

// The vertices `name` shows at `time`, in its own space.
std::vector<glm::vec3> shown(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    const Object& o = *pose.find_by_name(name);
    return o.shown_mesh()->positions;
}

std::vector<glm::vec3> world_shown(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    const Object& o = *pose.find_by_name(name);
    const glm::mat4 world = pose.world_matrix(o);
    std::vector<glm::vec3> out;
    for (const glm::vec3& v : o.shown_mesh()->positions) out.emplace_back(world * glm::vec4(v, 1.0f));
    return out;
}

float farthest(const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
    if (a.size() != b.size()) return 1e9f;
    float worst = 0.0f;
    for (std::size_t i = 0; i < a.size(); ++i) worst = std::max(worst, glm::length(a[i] - b[i]));
    return worst;
}

// Every point of `a` to the nearest of `b`, both ways: for meshes whose vertices are ordered differently.
float apart(const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
    const auto one_way = [](const std::vector<glm::vec3>& from, const std::vector<glm::vec3>& to) {
        float worst = 0.0f;
        for (const glm::vec3& p : from) {
            float best = 1e9f;
            for (const glm::vec3& q : to) best = std::min(best, glm::length(p - q));
            worst = std::max(worst, best);
        }
        return worst;
    };
    return std::max(one_way(a, b), one_way(b, a));
}

float value_at(const Scene& scene, const char* name, float time, std::size_t key = 0) {
    const std::vector<float> values = shape_values_at(*scene.find_by_name(name), time);
    return key < values.size() ? values[key] : -100.0f;
}

json object_json(CommandProcessor& p, const char* name) {
    const CommandResult r = p.execute("get_scene", {{"names", {name}}});
    return r.ok ? r.data["objects"][0] : json();
}

void test_from_modifiers() {
    test::context = "shape key from modifiers";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Column"}, {"scale", {0.3, 0.3, 1}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Column"}, {"type", "subdivision"}, {"levels", 2}}).ok);
    const CommandResult m = p.execute("add_modifier", {{"name", "Column"}, {"type", "twist"}, {"angle", 120}, {"axis", "z"}});
    print_failure(m);
    CHECK(m.ok);
    const std::string twist = p.scene().find_by_name("Column")->modifiers.back().name;
    const std::string smooth = p.scene().find_by_name("Column")->modifiers.front().name;
    const std::vector<glm::vec3> twisted = shown(p.scene(), "Column", 0.0f);

    // A subdivision is not a deformer.
    CHECK(!p.execute("create_shape_key", {{"name", "Column"}, {"key", "Twist"}, {"from_modifiers", {smooth}}}).ok);
    CHECK(!p.execute("create_shape_key", {{"name", "Column"}, {"key", "Twist"}, {"from_modifiers", {"Nothing"}}}).ok);
    CHECK(!p.execute("create_shape_key", {{"name", "Column"}, {"key", "Twist"}}).ok);  // no source

    const CommandResult r = p.execute("create_shape_key", {{"name", "Column"}, {"key", "Twist"}, {"from_modifiers", {twist}}});
    print_failure(r);
    CHECK(r.ok && r.data["value"] == 1.0);
    // It looks the same: the key at 1 puts back what the twist (now at nothing) did.
    const Object& column = *p.scene().find_by_name("Column");
    CHECK(column.shapes_fit() && column.shapes->keys.size() == 1);
    CHECK(farthest(shown(p.scene(), "Column", 0.0f), twisted) < 1e-4f);
    const std::vector<glm::vec3> straight = column.unskinned_mesh()->positions;
    CHECK(farthest(straight, twisted) > 0.05f);  // the twist really moved it

    // At 0 it is straight, at 0.5 halfway.
    CHECK(p.execute("set_shape_key", {{"name", "Column"}, {"values", {{"Twist", 0}}}}).ok);
    CHECK(farthest(shown(p.scene(), "Column", 0.0f), straight) < 1e-5f);
    CHECK(p.execute("set_shape_key", {{"name", "Column"}, {"values", {{"Twist", 0.5}}}}).ok);
    std::vector<glm::vec3> half = shown(p.scene(), "Column", 0.0f);
    float off = 0.0f;
    for (std::size_t i = 0; i < half.size(); ++i) off = std::max(off, glm::length(half[i] - 0.5f * (straight[i] + twisted[i])));
    CHECK(off < 1e-4f);
    CHECK(!p.execute("set_shape_key", {{"name", "Column"}, {"values", {{"Twist", 11}}}}).ok);
    CHECK(!p.execute("set_shape_key", {{"name", "Column"}, {"values", {{"Bend", 1}}}}).ok);

    // The object says what it has.
    const json o = object_json(p, "Column");
    CHECK(o.contains("shape_keys") && o["shape_keys"]["keys"].size() == 1 && o["shape_keys"]["keys"][0]["name"] == "Twist");
    CHECK(std::abs(o["shape_keys"]["keys"][0]["value"].get<float>() - 0.5f) < 1e-4f);

    // A modifier change that changes the vertex count: the keys no longer fit, say so and do nothing.
    CHECK(p.execute("set_modifier", {{"name", "Column"}, {"modifier", smooth}, {"levels", 3}}).ok);
    CHECK(!p.scene().find_by_name("Column")->shapes_fit());
    CHECK(object_json(p, "Column")["shape_keys"].contains("error"));
    CHECK(farthest(shown(p.scene(), "Column", 0.0f), p.scene().find_by_name("Column")->unskinned_mesh()->positions) < 1e-6f);
    CHECK(p.execute("set_modifier", {{"name", "Column"}, {"modifier", smooth}, {"levels", 2}}).ok);
    CHECK(p.scene().find_by_name("Column")->shapes_fit());

    // Deleting it.
    CHECK(p.execute("create_shape_key", {{"name", "Column"}, {"key", "Twist"}, {"delete", true}}).ok);
    CHECK(!p.scene().find_by_name("Column")->shapes && p.scene().find_by_name("Column")->shape_values.empty());
    CHECK(!p.execute("create_shape_key", {{"name", "Column"}, {"key", "Twist"}, {"delete", true}}).ok);
}

void test_from_object() {
    test::context = "shape key from another object";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}}).ok);
    CHECK(p.execute("duplicate_object", {{"name", "Ball"}, {"new_name", "Pear"}}).ok);
    CHECK(p.execute("set_transform", {{"name", "Pear"}, {"location", {3, 0, 0}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Pear"}, {"type", "taper"}, {"factor", 0.4}, {"axis", "z"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ball"}, {"type", "taper"}, {"factor", 1}, {"axis", "z"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    CHECK(!p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Pear"}, {"from_object", "Box"}}).ok);   // other vertex count
    CHECK(!p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Pear"}, {"from_object", "Ball"}}).ok);  // itself

    const CommandResult r = p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Pear"}, {"from_object", "Pear"}});
    print_failure(r);
    CHECK(r.ok && r.data["value"] == 0.0);
    // Its own space: at 1 the ball is the pear, where the ball is.
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Pear", 1}}}}).ok);
    CHECK(farthest(shown(p.scene(), "Ball", 0.0f), p.scene().find_by_name("Pear")->unskinned_mesh()->positions) < 1e-5f);
    // Twice as far: past the pear.
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Pear", 2}}}}).ok);
    const std::vector<glm::vec3>& ball = p.scene().find_by_name("Ball")->unskinned_mesh()->positions;
    const std::vector<glm::vec3>& pear = p.scene().find_by_name("Pear")->unskinned_mesh()->positions;
    const std::vector<glm::vec3> twice = shown(p.scene(), "Ball", 0.0f);
    float off = 0.0f;
    for (std::size_t i = 0; i < ball.size(); ++i) off = std::max(off, glm::length(twice[i] - (2.0f * pear[i] - ball[i])));
    CHECK(off < 1e-4f);
}

void test_pull() {
    test::context = "shape key by pulling";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}, {"location", {1, 0, 0}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Sheet"}, {"type", "subdivision"}, {"levels", 4}}).ok);
    CHECK(!p.execute("create_shape_key", {{"name", "Sheet"}, {"key", "Bump"}, {"pull", {{"at", {10, 10, 10}}, {"radius", 0.5}, {"by", {0, 0, 1}}}}}).ok);
    CHECK(!p.execute("create_shape_key", {{"name", "Sheet"}, {"key", "Bump"}, {"pull", {{"at", {1, 0, 0}}, {"radius", 0}, {"by", {0, 0, 1}}}}}).ok);
    const CommandResult r =
        p.execute("create_shape_key", {{"name", "Sheet"}, {"key", "Bump"}, {"value", 1}, {"pull", {{"at", {1, 0, 0}}, {"radius", 0.5}, {"by", {0, 0, 0.3}}}}});
    print_failure(r);
    CHECK(r.ok);
    const Object& sheet = *p.scene().find_by_name("Sheet");
    const Mesh& flat = *sheet.unskinned_mesh();
    const Scene pose = posed(p.scene(), 0.0f);
    const Mesh& bumped = *pose.find_by_name("Sheet")->shown_mesh();
    CHECK(bumped.positions.size() == flat.positions.size());
    std::size_t center = 0, moved = 0;
    float beyond = 0.0f, tilt = 0.0f;
    for (std::size_t i = 0; i < flat.positions.size(); ++i) {
        const float d = glm::length(glm::vec2(flat.positions[i]));  // the sheet's own center is the pull's
        if (d < glm::length(glm::vec2(flat.positions[center]))) center = i;
        const glm::vec3 rise = bumped.positions[i] - flat.positions[i];
        if (d > 0.5f) beyond = std::max(beyond, glm::length(rise));
        if (glm::length(rise) > 1e-6f) ++moved;
        if (d > 0.15f && d < 0.35f) tilt = std::max(tilt, glm::length(glm::vec2(bumped.normals[i])));
        CHECK(std::abs(rise.x) < 1e-6f && std::abs(rise.y) < 1e-6f);
    }
    std::printf("    pull moved %zu of %zu vertices; center up %.3f m\n", moved, flat.positions.size(),
                bumped.positions[center].z - flat.positions[center].z);
    CHECK(std::abs(bumped.positions[center].z - flat.positions[center].z - 0.3f) < 0.01f);
    CHECK(beyond < 1e-6f && moved > 10);
    CHECK(tilt > 0.2f);  // the sides of the bump face outward
}

// A ball that grows a bump from 0 to 1 over two seconds.
void bump_ball(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}}).ok);
    CHECK(p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Bump"}, {"pull", {{"at", {0, 0, 1}}, {"radius", 0.8}, {"by", {0, 0, 0.6}}}}}).ok);
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Bump", 0}}}, {"time", 0}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Bump", 1}}}, {"time", 2}, {"interpolation", "linear"}}).ok);
}

void test_keys_and_clips() {
    test::context = "keyed shape keys and clips";
    CommandProcessor p;
    bump_ball(p);
    CHECK(std::abs(value_at(p.scene(), "Ball", 1.0f) - 0.5f) < 1e-4f);
    CHECK(std::abs(value_at(p.scene(), "Ball", 3.0f) - 1.0f) < 1e-4f);
    const std::vector<glm::vec3> rest = p.scene().find_by_name("Ball")->unskinned_mesh()->positions;
    const std::vector<glm::vec3> full = shown(p.scene(), "Ball", 2.0f);
    const std::vector<glm::vec3> mid = shown(p.scene(), "Ball", 1.0f);
    float off = 0.0f;
    for (std::size_t i = 0; i < rest.size(); ++i) off = std::max(off, glm::length(mid[i] - 0.5f * (rest[i] + full[i])));
    CHECK(off < 1e-4f && farthest(full, rest) > 0.5f);
    CHECK(object_json(p, "Ball")["animation"].contains("shape_keys"));
    // Setting the rest value while keys drive it warns.
    const CommandResult rest_set = p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Bump", 0.7}}}});
    CHECK(rest_set.ok && rest_set.data.contains("warnings"));

    // Into a clip, played twice, then a clip shrinking it blended in.
    CommandResult r = p.execute("create_clip", {{"name", "Grow"}});
    print_failure(r);
    CHECK(r.ok && p.scene().find_by_name("Ball")->animation.shapes.empty());
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Bump", 1}}}, {"time", 0}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Bump", 0}}}, {"time", 1}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("create_clip", {{"name", "Shrink"}}).ok);
    const Clip* grow = p.scene().find_clip("Grow");
    CHECK(grow && !grow->tracks.empty() && grow->tracks.begin()->second->shapes.count("Bump") == 1);
    const float length = grow ? grow->length : 0.0f;
    r = p.execute("play_clip", {{"clip", "Grow"}, {"repeat", 2}});
    print_failure(r);
    CHECK(r.ok);
    CHECK(std::abs(value_at(p.scene(), "Ball", 0.5f * length) - 0.25f * length) < 1e-3f);
    CHECK(std::abs(value_at(p.scene(), "Ball", 1.5f * length) - 0.25f * length) < 1e-3f);  // starts over
    const float end = 2.0f * length;
    CHECK(p.execute("play_clip", {{"clip", "Shrink"}, {"blend", 0.5}}).ok);
    const float before = value_at(p.scene(), "Ball", end);
    const float expected = 0.5f * before + 0.5f * 0.75f;  // halfway into the blend, Shrink a quarter in
    CHECK(std::abs(value_at(p.scene(), "Ball", end + 0.25f) - expected) < 1e-3f);
    CHECK(std::abs(value_at(p.scene(), "Ball", end + 1.0f)) < 1e-4f);
    CHECK(std::abs(value_at(p.scene(), "Ball", end + 5.0f)) < 1e-4f);  // holds the end

    // The object's own keys win over the clips.
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Bump", 0.25}}}, {"time", 0}}).ok);
    CHECK(std::abs(value_at(p.scene(), "Ball", end + 0.25f) - 0.25f) < 1e-4f);
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"remove_keys", {"Bump"}}}).ok);
    CHECK(std::abs(value_at(p.scene(), "Ball", end + 1.0f)) < 1e-4f);
}

void test_under_skin() {
    test::context = "shape keys under a skin";
    CommandProcessor p;
    CHECK(p.execute("create_bones", {{"bones", {{{"name", "Root"}, {"head", {0, 0, -1}}, {"tail", {0, 0, 0}}},
                                                {{"name", "Top"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 1}}, {"parent", "Root"}}}}})
              .ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Arm"}, {"scale", {0.25, 0.25, 1}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Arm"}, {"type", "subdivision"}, {"levels", 3}}).ok);
    CHECK(p.execute("bind_skin", {{"names", {"Arm"}}}).ok);
    CHECK(p.execute("create_shape_key", {{"name", "Arm"}, {"key", "Fist"}, {"value", 0}, {"pull", {{"at", {0, 0, 1}}, {"radius", 0.6}, {"by", {0.3, 0, 0}}}}}).ok);
    CHECK(p.execute("pose_bones", {{"time", 0}, {"rest", true}}).ok);
    CHECK(p.execute("pose_bones", {{"time", 1}, {"pose", {{"Top", {60, 0, 60}}}}}).ok);
    const std::vector<glm::vec3> bent = world_shown(p.scene(), "Arm", 1.0f);
    const std::vector<glm::vec3> rest = world_shown(p.scene(), "Arm", 0.0f);
    CHECK(p.execute("set_shape_key", {{"name", "Arm"}, {"values", {{"Fist", 1}}}}).ok);
    const std::vector<glm::vec3> bent_fist = world_shown(p.scene(), "Arm", 1.0f);
    const std::vector<glm::vec3> rest_fist = world_shown(p.scene(), "Arm", 0.0f);
    CHECK(bent.size() == bent_fist.size() && rest.size() == rest_fist.size() && rest.size() == bent.size());
    if (bent.size() != bent_fist.size() || rest.size() != bent.size()) return;
    // At rest the key moves the top along +X; bent, the bone turns that move with it.
    std::size_t top = 0;
    for (std::size_t i = 0; i < rest.size(); ++i) {
        if (rest[i].z > rest[top].z + 1e-6f || (std::abs(rest[i].z - rest[top].z) <= 1e-6f && glm::length(glm::vec2(rest[i])) < glm::length(glm::vec2(rest[top])))) top = i;
    }
    const glm::vec3 at_rest = rest_fist[top] - rest[top];
    const glm::vec3 posed_move = bent_fist[top] - bent[top];
    std::printf("    rest move (%.3f %.3f %.3f), bent move (%.3f %.3f %.3f)\n", at_rest.x, at_rest.y, at_rest.z, posed_move.x, posed_move.y, posed_move.z);
    CHECK(at_rest.x > 0.25f && std::abs(at_rest.y) < 1e-4f && std::abs(at_rest.z) < 1e-4f);
    CHECK(std::abs(glm::length(posed_move) - glm::length(at_rest)) < 0.15f * glm::length(at_rest));
    CHECK(glm::dot(glm::normalize(posed_move), glm::normalize(at_rest)) < 0.85f);  // turned with the bone
    // The bottom, far from the pull, is not moved at all.
    float bottom = 0.0f;
    for (std::size_t i = 0; i < rest.size(); ++i) {
        if (rest[i].z < -0.5f) bottom = std::max(bottom, glm::length(bent_fist[i] - bent[i]));
    }
    CHECK(bottom < 1e-5f);
}

void test_files() {
    test::context = "shape keys in files";
    CommandProcessor p;
    bump_ball(p);
    CHECK(p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Flat"}, {"value", 0.3}, {"pull", {{"at", {0, 0, -1}}, {"radius", 1}, {"by", {0, 0, 0.5}}}}}).ok);
    const std::vector<float> times = {0.0f, 0.5f, 1.3f, 2.0f, 4.0f};

    Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    ops::evaluate_modifiers(reopened);
    const Object& again = *reopened.find_by_name("Ball");
    CHECK(again.shapes_fit() && again.shapes->keys.size() == 2 && again.shapes->keys[1].name == "Flat");
    CHECK(again.shape_values.size() == 2 && std::abs(again.shape_values[1] - 0.3f) < 1e-6f);
    for (const float t : times) CHECK(farthest(shown(reopened, "Ball", t), shown(p.scene(), "Ball", t)) < 1e-5f);

    io::LiveSceneWriter writer;
    io::LiveSceneReader reader;
    const Scene live = reader.read(writer.write(p.scene())).scene;
    for (const float t : times) CHECK(farthest(shown(live, "Ball", t), shown(p.scene(), "Ball", t)) < 1e-5f);
    // A second write of the same keys sends them by id only, and the reader still has them.
    CHECK(p.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Flat", 0.6}}}}).ok);
    const std::vector<std::uint8_t> update = writer.write(p.scene());
    const Scene live2 = reader.read(update).scene;
    CHECK(std::string(update.begin(), update.end()).find("offsets") == std::string::npos);
    for (const float t : times) CHECK(farthest(shown(live2, "Ball", t), shown(p.scene(), "Ball", t)) < 1e-5f);
}

void test_gltf_round_trip() {
    test::context = "shape keys in glTF";
    CommandProcessor p;
    bump_ball(p);
    CHECK(p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Flat"}, {"value", 0.3}, {"pull", {{"at", {0, 0, -1}}, {"radius", 1}, {"by", {0, 0, 0.5}}}}}).ok);
    CHECK(p.execute("set_transform", {{"name", "Ball"}, {"location", {1, 2, 3}}}).ok);
    write(work_folder() / "shapes.glb", io::export_glb(p.scene()));
    CommandProcessor q;
    q.set_export_directory(work_folder());
    const CommandResult r = q.execute("import_gltf", {{"path", "shapes.glb"}});
    print_failure(r);
    CHECK(r.ok);
    const Object* ball = q.scene().find_by_name("Ball");
    CHECK(ball && ball->shapes_fit() && ball->shapes->keys.size() == 2);
    if (!ball || !ball->shapes || ball->shapes->keys.size() != 2) return;
    CHECK(ball->shapes->keys[0].name == "Bump" && ball->shapes->keys[1].name == "Flat");
    CHECK(ball->shape_values.size() == 2 && std::abs(ball->shape_values[1] - 0.3f) < 1e-5f);
    float worst = 0.0f;
    for (const float t : {0.0f, 0.7f, 1.0f, 1.6f, 2.0f}) {
        worst = std::max(worst, apart(world_shown(q.scene(), "Ball", t), world_shown(p.scene(), "Ball", t)));
        CHECK(std::abs(value_at(q.scene(), "Ball", t) - value_at(p.scene(), "Ball", t)) < 2e-3f);
    }
    std::printf("    glTF round trip: within %.3f mm\n", worst * 1000.0f);
    CHECK(worst < 1e-3f);
}

// A square of four vertices with two morph targets: "Up" lifts two corners 1 m (sparse), "Side"
// moves every vertex 1 m along X. The node's weights [1, 0] are over the mesh's [0.5, 0.5]; the
// animation moves both weights from 0 to 1 over a second with flat CUBICSPLINE tangents.
std::vector<std::uint8_t> morph_file(int bad = 0) {
    Glb g;
    const std::vector<float> positions{0, 0, 0, 1, 0, 0, 1, 0, -1, 0, 0, -1};  // glTF's XZ plane: Shapeword's ground
    const std::vector<float> normals{0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3};
    const int p = g.add(positions, 3, "VEC3", 5126);
    g.doc["accessors"][p]["min"] = {0, 0, -1};
    g.doc["accessors"][p]["max"] = {1, 0, 0};
    const int n = g.add(normals, 3, "VEC3", 5126);
    const int i = g.add(indices, 1, "SCALAR", 5123);

    const std::vector<std::uint32_t> sparse_indices{2, bad == 1 ? 7u : 3u};
    const std::vector<float> sparse_values{0, 1, 0, 0, 1, 0};
    const int si = g.view(sparse_indices.data(), sparse_indices.size() * 4);
    const int sv = g.view(sparse_values.data(), sparse_values.size() * 4);
    g.doc["accessors"].push_back({{"componentType", 5126},
                                  {"count", 4},
                                  {"type", "VEC3"},
                                  {"min", {0, 0, 0}},
                                  {"max", {0, 1, 0}},
                                  {"sparse", {{"count", 2}, {"indices", {{"bufferView", si}, {"componentType", 5125}}}, {"values", {{"bufferView", sv}}}}}});
    const int up = static_cast<int>(g.doc["accessors"].size() - 1);
    std::vector<float> side{1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0};
    if (bad == 2) side.resize(9);  // one vertex short
    const int sideways = g.add(side, 3, "VEC3", 5126);

    g.doc["meshes"] = {{{"primitives", {{{"attributes", {{"POSITION", p}, {"NORMAL", n}}}, {"indices", i}, {"targets", {{{"POSITION", up}}, {{"POSITION", sideways}}}}}}},
                        {"weights", {0.5, 0.5}},
                        {"extras", {{"targetNames", {"Up", "Side"}}}}}};
    g.doc["nodes"] = {{{"name", "Square"}, {"mesh", 0}, {"weights", {1, 0}}}};
    g.doc["scenes"] = {{{"nodes", {0}}}};

    const std::vector<float> times{0.0f, 1.0f};
    // Per key: in-tangents (2), values (2), out-tangents (2).
    std::vector<float> weights{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0};
    if (bad == 3) weights.resize(10);
    g.doc["animations"] = {{{"name", "Morph"},
                            {"samplers", {{{"input", g.add(times, 1, "SCALAR", 5126)}, {"output", g.add(weights, 1, "SCALAR", 5126)}, {"interpolation", "CUBICSPLINE"}}}},
                            {"channels", {{{"sampler", 0}, {"target", {{"node", 0}, {"path", "weights"}}}}}}}};
    return g.bytes();
}

void test_gltf_morph_file() {
    test::context = "glTF morph targets";
    write(work_folder() / "morph.glb", morph_file());
    CommandProcessor p;
    p.set_export_directory(work_folder());
    const CommandResult r = p.execute("import_gltf", {{"path", "morph.glb"}, {"animation", "none"}});
    print_failure(r);
    CHECK(r.ok);
    const Object* square = p.scene().find_by_name("Square");
    CHECK(square && square->shapes_fit() && square->shapes->keys.size() == 2);
    if (!square || !square->shapes || square->shapes->keys.size() != 2) return;
    CHECK(square->shapes->keys[0].name == "Up" && square->shapes->keys[1].name == "Side");
    CHECK(square->shape_values.size() == 2 && square->shape_values[0] == 1.0f && square->shape_values[1] == 0.0f);  // the node's
    const Mesh& base = *square->unskinned_mesh();
    const ShapeKey& up = square->shapes->keys[0];
    const ShapeKey& side = square->shapes->keys[1];
    const glm::mat3 turn(p.scene().world_matrix(*square));
    std::size_t lifted = 0;
    for (std::size_t v = 0; v < base.positions.size(); ++v) {
        const glm::vec3 o = turn * up.offsets[v];  // the file's Y up may be kept in the object's turn
        if (glm::length(o - glm::vec3(0, 0, 1)) < 1e-6f) ++lifted;
        else CHECK(glm::length(o) < 1e-6f);
        CHECK(glm::length(turn * side.offsets[v] - glm::vec3(1, 0, 0)) < 1e-6f);
    }
    CHECK(lifted == 2);
    float top = -1e9f;
    for (const glm::vec3& v : world_shown(p.scene(), "Square", 0.0f)) top = std::max(top, v.z);
    CHECK(std::abs(top - 1.0f) < 1e-5f);

    // Played: the flat cubic tangents ease in and out.
    CommandProcessor q;
    q.set_export_directory(work_folder());
    CHECK(q.execute("import_gltf", {{"path", "morph.glb"}}).ok);
    for (const float t : {0.25f, 0.5f, 0.8f}) {
        const float eased = t * t * (3.0f - 2.0f * t);
        CHECK(std::abs(value_at(q.scene(), "Square", t, 0) - eased) < 0.01f);
        CHECK(std::abs(value_at(q.scene(), "Square", t, 1) - eased) < 0.01f);
    }

    // Broken files are refused, whatever is wrong with them.
    for (int bad = 1; bad <= 3; ++bad) {
        write(work_folder() / "bad_morph.glb", morph_file(bad));
        CommandProcessor b;
        b.set_export_directory(work_folder());
        const CommandResult broken = b.execute("import_gltf", {{"path", "bad_morph.glb"}});
        CHECK(!broken.ok);
    }
}

}  // namespace

void run_phase35_tests() {
    test_from_modifiers();
    test_from_object();
    test_pull();
    test_keys_and_clips();
    test_under_skin();
    test_files();
    test_gltf_round_trip();
    test_gltf_morph_file();
}
