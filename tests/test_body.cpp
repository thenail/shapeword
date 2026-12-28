// Bodies from joints (make body): closed skins with soft and hard joints, colors that run over, eyes, webs, bones and
// fur; changing one joint of a body; and choosing among versions by eye (try_values).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/body.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// Closed: every edge is gone along as often one way as the other, by place, since the skin is cut open for its picture.
bool closed(const Mesh& mesh) {
    std::map<std::array<float, 3>, std::uint32_t> places;
    std::vector<std::uint32_t> at(mesh.positions.size());
    for (std::size_t i = 0; i < at.size(); ++i) {
        const glm::vec3& p = mesh.positions[i];
        at[i] = places.try_emplace({p.x, p.y, p.z}, static_cast<std::uint32_t>(places.size())).first->second;
    }
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edges;
    for (std::size_t c = 0; c < mesh.indices.size(); ++c) {
        const std::uint32_t a = at[mesh.indices[c]], b = at[mesh.indices[c % 3 == 2 ? c - 2 : c + 1]];
        if (a < b) ++edges[{a, b}];
        else if (b < a) --edges[{b, a}];
    }
    return !mesh.indices.empty() && std::all_of(edges.begin(), edges.end(), [](const auto& e) { return e.second == 0; });
}

double volume(const Mesh& mesh) {
    double sum = 0.0;
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const glm::dvec3 a = mesh.positions[mesh.indices[t]], b = mesh.positions[mesh.indices[t + 1]], c = mesh.positions[mesh.indices[t + 2]];
        sum += glm::dot(a, glm::cross(b, c)) / 6.0;
    }
    return sum;
}

// The color of the skin next to a place.
glm::vec3 color_at(const ops::Body& body, const glm::vec3& p) {
    std::size_t best = 0;
    for (std::size_t i = 0; i < body.skin.positions.size(); ++i) {
        if (glm::length(body.skin.positions[i] - p) < glm::length(body.skin.positions[best] - p)) best = i;
    }
    const Image& image = *body.material.image;
    const int x = std::clamp(static_cast<int>(body.skin.uvs[best].x * static_cast<float>(image.width)), 0, image.width - 1);
    const int y = std::clamp(static_cast<int>(body.skin.uvs[best].y * static_cast<float>(image.height)), 0, image.height - 1);
    const std::uint8_t* rgb = &image.rgba[4 * (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x))];
    return {test::from_display(rgb[0] / 255.0f), test::from_display(rgb[1] / 255.0f), test::from_display(rgb[2] / 255.0f)};
}

ops::BodyJoint joint(const char* name, int from, const glm::vec3& at, float size, const glm::vec3& color = glm::vec3(0.5f)) {
    ops::BodyJoint j;
    j.name = name, j.from = from, j.at = at, j.size = glm::vec3(size), j.color = color;
    return j;
}

void test_skin() {
    test::context = "body skin";
    ops::BodyOptions o;
    o.draft = true;
    o.joints = {joint("A", -1, {0, 0, 0}, 0.2f, {0.8f, 0, 0}), joint("B", 0, {0, 0, 0.6f}, 0.2f, {0, 0, 0.8f})};
    ops::Body body = ops::make_body(o);
    CHECK(closed(body.skin));
    CHECK(body.pieces == 1);
    // A straight limb of one thickness is a rod with round ends.
    const double rod = 3.14159265 * 0.01 * (0.6 + 4.0 / 3.0 * 0.1);
    CHECK(std::abs(volume(body.skin) - rod) < 0.03 * rod);
    float off = 0.0f, turned = 1.0f;
    for (std::size_t i = 0; i < body.skin.positions.size(); ++i) {
        const glm::vec3 p = body.skin.positions[i], on(0, 0, std::clamp(p.z, 0.0f, 0.6f));
        off = std::max(off, std::abs(glm::length(p - on) - 0.1f));
        turned = std::min(turned, glm::dot(body.skin.normals[i], glm::normalize(p - on)));
    }
    std::printf("  a rod: points at most %.5f m off, normals' cosine at least %.4f\n", static_cast<double>(off), static_cast<double>(turned));
    CHECK(off < 0.001f && turned > 0.98f);  // no rings where one part ends and the next begins
    // The color runs over from joint to joint.
    const glm::vec3 low = color_at(body, {0.1f, 0, 0}), middle = color_at(body, {0.1f, 0, 0.3f}), high = color_at(body, {0.1f, 0, 0.6f});
    CHECK(low.r > 0.7f && low.b < 0.05f && high.b > 0.7f && high.r < 0.05f);
    CHECK(middle.r > 0.2f && middle.b > 0.2f);
    o.joints[1].fade = 0.0f;
    CHECK(color_at(ops::make_body(o), {0.1f, 0, 0.24f}).r > 0.7f && color_at(ops::make_body(o), {0.1f, 0, 0.36f}).b > 0.7f);

    // Branches, a hollow, eyes, a web and a mark.
    o.joints.push_back(joint("C", 1, {0.3f, 0, 0.8f}, 0.08f));
    o.joints.push_back(joint("D", 1, {-0.3f, 0, 0.8f}, 0.08f));
    o.carve.push_back({0, {{0, -0.1f, 0}}, glm::vec3(0.06f), glm::vec3(0.0f), 0.2f, {}, {}});
    o.marks.push_back({0, {{0, 0.1f, 0}}, glm::vec3(0.12f), glm::vec3(0.0f), 0.1f, glm::vec3(0, 0.6f, 0), {}});
    o.webs.push_back({{1, 2, 3}, 0.03f, {}});
    ops::BodyEye eye;
    eye.on = 1, eye.at = {0.04f, -0.08f, 0.6f}, eye.size = 0.04f;
    o.eyes.push_back(eye);
    body = ops::make_body(o);
    CHECK(closed(body.skin) && body.pieces == 1);
    CHECK(body.eyes && closed(*body.eyes));
    CHECK(body.eyes && std::abs(volume(*body.eyes) - 3.35e-5) < 2e-6);
    CHECK(color_at(body, {0, 0.1f, 0}).g > 0.5f);
    bool hollow = true;
    for (const glm::vec3& p : body.skin.positions) hollow = hollow && glm::length(p - glm::vec3(0, -0.1f, 0)) > 0.027f;
    CHECK(hollow);
    o.triangles = 3000;
    const ops::Body light = ops::make_body(o);
    CHECK(light.skin.triangle_count() < 3100 && light.skin.triangle_count() > 1500);

    // Hard joints are pieces of their own.
    o = {};
    o.draft = true;
    o.joints = {joint("A", -1, {0, 0, 0}, 0.2f), joint("B", 0, {0, 0, 0.3f}, 0.2f), joint("C", 1, {0, 0, 0.6f}, 0.2f)};
    for (ops::BodyJoint& j : o.joints) j.hard = true, j.round = 0.4f;
    body = ops::make_body(o);
    CHECK(body.pieces == 3 && closed(body.skin));
    CHECK(std::none_of(body.skin.positions.begin(), body.skin.positions.end(), [](const glm::vec3& p) { return p.z > 0.12f && p.z < 0.18f; }));
    o.joints[1].limb = 0.05f;
    body = ops::make_body(o);
    CHECK(std::any_of(body.skin.positions.begin(), body.skin.positions.end(), [](const glm::vec3& p) { return p.z > 0.12f && p.z < 0.18f; }));
    CHECK(test::throws_invalid_argument([] { ops::make_body({}); }));
}

// Laid flat, an animal's front legs would lie over its belly: both face the front and hang together.
// No two places of the skin may share a pixel, and none may take the color of what lies behind it.
void test_skin_laid_flat() {
    ops::BodyOptions o;
    const auto joint = [&](const char* name, int from, glm::vec3 at, glm::vec3 size, glm::vec3 color) {
        ops::BodyJoint j;
        j.name = name, j.from = from, j.at = at, j.size = size, j.color = color, j.fade = 0.0f;
        o.joints.push_back(j);
        return static_cast<int>(o.joints.size()) - 1;
    };
    const glm::vec3 orange(0.6f, 0.15f, 0.02f), black(0.01f);
    const int hips = joint("Hips", -1, {0, 0.14f, 0.12f}, {0.2f, 0.2f, 0.2f}, orange);
    const int chest = joint("Chest", hips, {0, 0, 0.3f}, {0.15f, 0.16f, 0.18f}, orange);
    for (const float s : {-1.0f, 1.0f}) {
        const int elbow = joint(s < 0 ? "Elbow.R" : "Elbow.L", chest, {s * 0.05f, -0.05f, 0.19f}, {0.05f, 0.06f, 0.07f}, orange);
        const int wrist = joint(s < 0 ? "Wrist.R" : "Wrist.L", elbow, {s * 0.045f, -0.075f, 0.1f}, {0.035f, 0.036f, 0.045f}, black);
        joint(s < 0 ? "Paw.R" : "Paw.L", wrist, {s * 0.045f, -0.1f, 0.018f}, {0.046f, 0.068f, 0.036f}, black);
    }
    o.draft = true;
    const ops::Body body = ops::make_body(o);
    const Mesh& m = body.skin;
    constexpr int kSize = 1024;
    std::vector<std::uint32_t> owner(static_cast<std::size_t>(kSize) * kSize, UINT32_MAX);
    int shared = 0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        const glm::vec2 a = m.uvs[m.indices[t]] * float(kSize), b = m.uvs[m.indices[t + 1]] * float(kSize), c = m.uvs[m.indices[t + 2]] * float(kSize);
        const auto cross = [](const glm::vec2& p, const glm::vec2& q) { return p.x * q.y - p.y * q.x; };
        const float area = cross(b - a, c - a);
        if (std::abs(area) < 1e-6f) continue;
        for (int y = std::max(0, int(std::min({a.y, b.y, c.y}))); y <= std::min(kSize - 1, int(std::max({a.y, b.y, c.y}))); ++y) {
            for (int x = std::max(0, int(std::min({a.x, b.x, c.x}))); x <= std::min(kSize - 1, int(std::max({a.x, b.x, c.x}))); ++x) {
                const glm::vec2 p(float(x) + 0.5f, float(y) + 0.5f);
                const float u = cross(p - a, c - a) / area, v = cross(b - a, p - a) / area;
                if (u < 1e-3f || v < 1e-3f || u + v > 0.999f) continue;
                std::uint32_t& own = owner[static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x)];
                if (own != UINT32_MAX) ++shared;
                own = static_cast<std::uint32_t>(t);
            }
        }
    }
    std::printf("    laid flat: %d pixels used twice\n", shared);
    CHECK(shared == 0);
    // Everything between the wrists and the ground at the front is black, also where the picture blends neighbors.
    const Image& image = *body.material.image;
    int legs = 0, stained = 0;
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        const glm::vec3& p = m.positions[i];
        if (p.z > 0.075f || p.y > -0.04f) continue;
        ++legs;
        const glm::vec2 q = m.uvs[i] * glm::vec2(image.width, image.height) - 0.5f;
        bool stain = false;
        for (int k = 0; k < 4; ++k) {
            const int x = std::clamp(int(std::floor(q.x)) + k % 2, 0, image.width - 1), y = std::clamp(int(std::floor(q.y)) + k / 2, 0, image.height - 1);
            stain = stain || image.rgba[4 * (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x))] > 60;
        }
        stained += stain;
    }
    std::printf("    front legs: %d of %d points touch the belly's color\n", stained, legs);
    CHECK(legs > 200);
    CHECK(stained == 0);
}

void test_fur_and_bones() {
    test::context = "body fur and bones";
    ops::BodyOptions o;
    o.draft = true;
    o.weights = true;
    o.joints = {joint("Hips", -1, {0, 0, 0.5f}, 0.2f), joint("Chest", 0, {0, -0.5f, 0.5f}, 0.2f), joint("Head", 1, {0, -0.8f, 0.7f}, 0.15f)};
    o.joints[0].fur = o.joints[1].fur = 0.05f;
    o.fur.flow_from = 2;
    const ops::Body body = ops::make_body(o);
    CHECK(body.fur && body.strands > 1000);
    CHECK(body.bones.size() == 3 && body.bones[2].parent == 1);
    CHECK(body.skin_weights.size() == body.skin.positions.size() && body.fur_weights.size() == body.fur->positions.size());
    bool whole = true;
    for (const glm::vec4& w : body.skin_weights) whole = whole && std::abs(w.x + w.y + w.z + w.w - 1.0f) < 1e-3f;
    CHECK(whole);
    // The coat lies away from the head, along the back, and none grows on the head itself.
    const std::size_t per_strand = body.fur->positions.size() / body.strands;
    glm::vec3 lie(0.0f);
    std::size_t on_head = 0;
    for (std::size_t s = 0; s < body.strands; ++s) {
        const glm::vec3 root = body.fur->positions[s * per_strand], tip = body.fur->positions[(s + 1) * per_strand - 1];
        lie += tip - root;
        on_head += root.y < -0.79f;
    }
    std::size_t outward = 0;  // the strands' sides
    for (std::size_t t = 0; t + 2 < body.fur->indices.size(); t += 3) {
        const std::uint32_t a = body.fur->indices[t], b = body.fur->indices[t + 1], c = body.fur->indices[t + 2];
        const glm::vec3 root = body.fur->positions[a / per_strand * per_strand], *q = body.fur->positions.data() + a / per_strand * per_strand;
        const glm::vec3 axis = (q[0] + q[1] + q[2]) / 3.0f, along = glm::normalize(body.fur->positions[a / per_strand * per_strand + per_strand - 1] - root);
        const glm::vec3 middle = (body.fur->positions[a] + body.fur->positions[b] + body.fur->positions[c]) / 3.0f - axis;
        outward += glm::dot(glm::cross(body.fur->positions[b] - body.fur->positions[a], body.fur->positions[c] - body.fur->positions[a]), middle - along * glm::dot(middle, along)) > 0.0f;
    }
    CHECK(outward * 3 > body.fur->indices.size() * 6 / 10);
    CHECK(lie.y / static_cast<float>(body.strands) > 0.015f);
    CHECK(on_head * 50 < body.strands);
}

std::string error_of(const CommandResult& r) { return r.ok ? "" : r.data.value("error", ""); }

json animal() {
    return json::parse(R"({"Hips": {"at": [0, 0.3, 0.5], "size": 0.2, "color": "#aa5522"}, "Chest": {"from": "Hips", "at": [0, -0.1, 0.5], "size": 0.22},
        "Head": {"from": "Chest", "at": [0, -0.35, 0.7], "size": 0.15}, "Knee.L": {"from": "Hips", "at": [0.07, 0.3, 0.25], "size": 0.06},
        "Foot.L": {"from": "Knee.L", "at": [0.07, 0.27, 0.02], "size": 0.05}, "Hand.L": {"from": "Chest", "at": [0.07, -0.1, 0.02], "size": 0.05}})");
}

void test_scene() {
    test::context = "body in a scene";
    CommandProcessor p;
    CommandResult r = p.execute("apply_scene", {{"objects", {{"Dog", {{"make", {{"body", animal()}, {"detail", 0.012}, {"bones", true},
        {"eyes", json::array({{{"on", "Head"}, {"at", {0.04, -0.41, 0.72}}, {"size", 0.03}}})}}}, {"location", {1, 0}}, {"on", "ground"}}}}}});
    if (!r.ok) std::printf("  %s\n", error_of(r).c_str());
    CHECK(r.ok);
    const Object* dog = p.scene().find_by_name("Dog");
    CHECK(dog != nullptr && dog->skin.bound() && dog->skin.bones.size() == 9 && dog->recipe_holds());  // six joints, three of them on both sides
    CHECK(p.scene().find_by_name("Dog Foot.R") != nullptr && p.scene().find_by_name("Dog eyes") != nullptr);
    if (dog == nullptr) return;
    const std::shared_ptr<const Mesh> before = dog->mesh;
    // One joint, one field; a turned bone stays turned.
    CHECK(p.execute("pose_bones", {{"pose", {{"Dog Head", {0, 0, 30}}}}}).ok);
    r = p.execute("apply_scene", {{"objects", {{"Dog", {{"make", {{"body", {{"Head", {{"size", 0.2}}}, {"Hand.L", nullptr}}}}}}}}}});
    if (!r.ok) std::printf("  %s\n", error_of(r).c_str());
    CHECK(r.ok);
    dog = p.scene().find_by_name("Dog");
    CHECK(dog->mesh != before && dog->skin.bones.size() == 7);
    CHECK(p.scene().find_by_name("Dog Hand.L") == nullptr);
    CHECK(test::approx(p.scene().find_by_name("Dog Head")->transform.rotation.z, 30.0f, 0.01f));
    const json kept = json::parse(dog->recipe->arguments);
    CHECK(kept["joints"].size() == 5 && kept["joints"]["Head"]["at"].size() == 3 && kept["joints"]["Head"]["size"] == 0.2);
    // The same again changes nothing.
    const std::shared_ptr<const Mesh> smaller = dog->mesh;
    r = p.execute("apply_scene", {{"objects", {{"Dog", {{"make", {{"body", {{"Head", {{"size", 0.2}}}}}}}}}}}});
    CHECK(r.ok && p.scene().find_by_name("Dog")->mesh == smaller);

    const auto refuses = [&](json joints, const char* words) {
        const CommandResult bad = p.execute("create_body", {{"joints", std::move(joints)}});
        if (error_of(bad).find(words) == std::string::npos) std::printf("  said: %s\n", error_of(bad).c_str());
        CHECK(error_of(bad).find(words) != std::string::npos);
    };
    json j = animal();
    j["Head"]["from"] = "Neck";
    refuses(j, "'Neck', which is no joint");
    j = animal();
    j["Head"].erase("from");
    refuses(j, "these do not: 'Head', 'Hips'");
    j = animal();
    j["Head"]["colour"] = "#ffffff";
    refuses(j, "unknown field 'colour'");
    refuses(json::object(), "joints by name");

    // Out to glTF with its bones, and through a scene file.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "shapeword-body-test";
    std::filesystem::create_directories(folder);
    p.set_export_directory(folder);
    CHECK(p.execute("export_gltf", {{"path", "dog.glb"}, {"overwrite", true}}).ok);
    CommandProcessor other;
    other.set_export_directory(folder);
    r = other.execute("import_gltf", {{"path", (folder / "dog.glb").string()}});
    CHECK(r.ok);
    CHECK(std::any_of(other.scene().objects().begin(), other.scene().objects().end(), [](const Object& o) { return o.skin.bones.size() == 7; }));
    CHECK(p.execute("save_scene", {{"path", "dog.shapeword"}, {"overwrite", true}}).ok);
    CHECK(other.execute("open_scene", {{"path", (folder / "dog.shapeword").string()}}).ok);
    CHECK(other.scene().find_by_name("Dog") != nullptr && other.scene().find_by_name("Dog")->recipe_holds());
    r = other.execute("apply_scene", {{"objects", {{"Dog", {{"make", {{"body", {{"Head", {{"size", 0.16}}}}}}}}}}}});
    CHECK(r.ok);
    std::filesystem::remove_all(folder);
}

void test_try_values() {
    test::context = "try_values";
    CommandProcessor p;
    std::vector<float> seen;  // how wide the box was in each picture
    {
        CommandSpec c;
        c.name = "capture_view";
        c.input_schema = {{"type", "object"}, {"properties", {{"view", {{"type", "string"}}}, {"width", {{"type", "integer"}}}, {"height", {{"type", "integer"}}}}}};
        c.read_only = true;
        c.run = [&](Scene& scene, const json& args) {
            seen.push_back(scene.world_bounds(*scene.find_by_name("Box")).size().x);
            const int w = args.value("width", 64), h = args.value("height", 64);
            const std::vector<std::uint8_t> grey(static_cast<std::size_t>(w * h * 3), 128);
            CommandResult r = CommandResult::success({{"view", "perspective"}});
            r.images.push_back({"image/png", io::encode_png_rgb(w, h, grey.data())});
            return r;
        };
        p.add(std::move(c));
    }
    CHECK(p.execute("apply_scene", {{"objects", {{"Box", {{"make", {{"shape", "box"}, {"dimensions", {1, 1, 1}}}}}}}}, {"capture", false}}).ok);
    const std::size_t undo = p.undo_depth();
    const json change = {{"objects", {{"Box", {{"make", {{"dimensions", {"=w", 1, "=w*h"}}}}}}}}};
    CommandResult r = p.execute("try_values", {{"vary", {{"w", {{"from", 2}, {"to", 9}}}}}, {"change", change}});
    // Two names in a formula, one of them unknown.
    CHECK(error_of(r).find("h") != std::string::npos);
    r = p.execute("try_values", {{"vary", {{"w", {{"from", 2}, {"to", 9}}}, {"h", {0.5, 1}}}}, {"change", change}});
    if (!r.ok) std::printf("  %s\n", error_of(r).c_str());
    CHECK(r.ok && r.images.size() == 1 && r.data["versions"].size() == 9);
    CHECK(p.undo_depth() == undo && test::approx(p.scene().world_bounds(*p.scene().find_by_name("Box")).size().x, 1.0f));
    CHECK(seen.size() >= 9 && test::approx(seen[seen.size() - 9], 1.0f));
    std::vector<float> widths(seen.end() - 8, seen.end());
    const float fourth = widths[2];  // number 4 of the picture
    std::sort(widths.begin(), widths.end());
    for (int k = 0; k < 8; ++k) CHECK(test::approx(widths[static_cast<std::size_t>(k)], 2.0f + static_cast<float>(k), 1e-3f));
    r = p.execute("try_values", {{"pick", 4}, {"narrow", true}});
    CHECK(r.ok && r.images.size() == 1 && p.undo_depth() == undo + 1);
    CHECK(test::approx(p.scene().world_bounds(*p.scene().find_by_name("Box")).size().x, fourth, 1e-3f));
    float least = 100.0f, largest = 0.0f;
    for (std::size_t k = seen.size() - 8; k < seen.size(); ++k) least = std::min(least, seen[k]), largest = std::max(largest, seen[k]);
    CHECK(test::approx(least, 0.5f * (fourth + 2.0f), 1e-2f) && test::approx(largest, 0.5f * (fourth + 9.0f), 1e-2f));
    CHECK(p.execute("try_values", {{"pick", 1}}).ok && p.undo_depth() == undo + 1);
    CHECK(!p.execute("try_values", {{"pick", 2}}).ok);

    // The scene's own values, and a body's joints as rules.
    CHECK(p.execute("apply_scene", {{"vars", {{"head", 0.15}}}, {"capture", false},
                                    {"objects", {{"Ball", {{"make", {{"detail", 0.02}, {"body", {{"Hips", {{"at", {0, 0, 0.3}}, {"size", 0.2}}}, {"Head", {{"from", "Hips"}, {"at", {0, 0, 0.6}}, {"size", "=head"}}}}}}}}}}}}).ok);
    r = p.execute("try_values", {{"vary", {{"head", {0.2, 0.3}}}}});
    if (!r.ok) std::printf("  %s\n", error_of(r).c_str());
    CHECK(r.ok && r.data["versions"].size() == 3);
    CHECK(p.execute("try_values", {{"pick", 3}}).ok);
    CHECK(test::approx(p.scene().world_bounds(*p.scene().find_by_name("Ball")).max.z, 0.75f, 0.01f));
    CHECK(!p.execute("try_values", {{"vary", {{"nose", {1, 2}}}}}).ok);
}

}  // namespace

void run_body_tests() {
    test_skin();
    test_skin_laid_flat();
    test_fur_and_bones();
    test_scene();
    test_try_values();
}
