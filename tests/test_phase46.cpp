// Phase 46: rigging, after comparing with Blender. Dual quaternion skinning keeps joints from
// collapsing, weights can be smoothed, keys have more easings, bones reach for moving targets live
// (with poles and bends that turn with the body), and paths bank into turns or carry their up.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/animation.hpp"
#include "shapeword/core/ik.hpp"
#include "shapeword/core/path.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p46";
    std::filesystem::create_directories(dir);
    return dir;
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

// A 4 m capsule of 32k vertices up the z axis with two bones in it, meeting at z = 0.
void make_limb(CommandProcessor& p, int rings = 128) {
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Body"}, {"radius", 1}, {"segments", rings}, {"rings", rings}, {"scale", {0.3, 0.3, 2}}});
    run(p, "create_bones", {{"bones", json::array({{{"name", "Lower"}, {"head", {0, 0, -2}}, {"tail", {0, 0, 0}}},
                                                   {{"name", "Upper"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 2}}, {"parent", "Lower"}}})}});
}

// The average distance from the z axis of the bent body's surface near the joint (|z| < 2 cm).
float radius_at_joint(const CommandProcessor& p) {
    const Object& body = *p.scene().find_by_name("Body");
    const glm::mat4 world = p.scene().world_matrix(body);
    double sum = 0.0;
    int count = 0;
    for (const glm::vec3& v : body.shown_mesh()->positions) {
        const glm::vec3 w(world * glm::vec4(v, 1.0f));
        if (std::abs(w.z) > 0.02f) continue;
        sum += std::sqrt(w.x * w.x + w.y * w.y);
        ++count;
    }
    return count ? static_cast<float>(sum / count) : 0.0f;
}

// Twisting the upper bone half a turn thins a linear-blend joint to nothing; dual quaternions keep
// it round. Bending 90 degrees keeps more of the elbow too.
void test_dual_quaternions() {
    test::context = "dual quaternion skinning";
    CommandProcessor p;
    make_limb(p);
    run(p, "bind_skin", {{"names", {"Body"}}});
    run(p, "pose_bones", {{"pose", {{"Upper", {0, 0, 150}}}}});
    const float linear = radius_at_joint(p);
    // The linear blend is still exactly the blend of the bones' matrices.
    {
        const Object& body = *p.scene().find_by_name("Body");
        const SkinWeights& w = *body.skin.weights;
        std::vector<glm::mat4> bones;
        for (const ObjectId id : body.skin.bones) bones.push_back(p.scene().world_matrix(*p.scene().find(id)));
        const std::vector<glm::mat4> m = skin_matrices(body.skin, p.scene().world_matrix(body), bones);
        float worst = 0.0f;
        for (std::size_t i = 0; i < w.base->positions.size(); i += 7) {
            glm::mat4 blend(0.0f);
            for (int k = 0; k < 4; ++k) blend += m[w.joints[i][static_cast<std::size_t>(k)]] * w.weights[i][k];
            const glm::vec3 expect(blend * glm::vec4(w.base->positions[i], 1.0f));
            worst = std::max(worst, glm::length(expect - body.shown_mesh()->positions[i]));
        }
        CHECK(worst < 1e-5f);
    }
    const CommandResult changed = run(p, "bind_skin", {{"names", {"Body"}}, {"preserve_volume", true}});
    CHECK(changed.data.contains("changed"));
    const float kept = radius_at_joint(p);
    std::printf("  twist 150: radius at the joint %.3f linear, %.3f dual quaternion (0.300 unbent)\n", linear, kept);
    CHECK(linear < 0.12f);
    CHECK(kept > 0.27f);
    // The rest of the arm is just turned: the far end is where the bone takes it.
    run(p, "pose_bones", {{"pose", {{"Upper", {90, 0, 0}}}}});
    const Object& body = *p.scene().find_by_name("Body");
    float far_end = -1e9f;
    const glm::mat4 world = p.scene().world_matrix(body);
    for (const glm::vec3& v : body.shown_mesh()->positions) far_end = std::max(far_end, std::abs((world * glm::vec4(v, 1.0f)).y));
    std::printf("  bend 90: reaches %.3f m along y (2 expected)\n", far_end);
    CHECK(std::abs(far_end - 2.0f) < 0.05f);
    // Saved and opened again: still dual quaternions.
    const std::string path = (work_folder() / "dq.shapeword").string();
    run(p, "save_scene", {{"path", path}, {"overwrite", true}});
    run(p, "open_scene", {{"path", path}});
    CHECK(p.scene().find_by_name("Body")->skin.preserve_volume);
    run(p, "pose_bones", {{"pose", {{"Upper", {0, 0, 150}}}}});
    CHECK(radius_at_joint(p) > 0.27f);
    const json scene = run(p, "get_scene", {{"names", {"Body"}}}).data;
    CHECK(scene.dump().find("preserve_volume") != std::string::npos);
}

// Smoothed weights blend over a wider band at the joint, still add up to one, and stay the same on
// both sides of a seam.
void test_weight_smoothing() {
    test::context = "weight smoothing";
    CommandProcessor p;
    make_limb(p, 24);  // a low-poly limb, where hard joints show
    const auto mixed = [&p] {
        const SkinWeights& w = *p.scene().find_by_name("Body")->skin.weights;
        // The blur: how much of every vertex's weight is not its strongest bone's, summed.
        double count = 0;
        float worst_sum = 0.0f;
        for (std::size_t i = 0; i < w.weights.size(); ++i) {
            const glm::vec4& v = w.weights[i];
            count += 1.0f - std::max(std::max(v.x, v.y), std::max(v.z, v.w));
            worst_sum = std::max(worst_sum, std::abs(v.x + v.y + v.z + v.w - 1.0f));
        }
        CHECK(worst_sum < 1e-4f);
        return static_cast<int>(count * 100.0);
    };
    run(p, "bind_skin", {{"names", {"Body"}}});
    const int plain = mixed();
    run(p, "bind_skin", {{"names", {"Body"}}, {"smooth", 5}});
    const int smooth = mixed();
    std::printf("  blur (summed weight off the strongest bone, x100): %d plain, %d after 5 rounds of smoothing\n", plain, smooth);
    CHECK(smooth > plain + plain / 4);
    // Vertices at one place (the seam of the sphere) share their weights.
    const Object& body = *p.scene().find_by_name("Body");
    const SkinWeights& w = *body.skin.weights;
    const std::vector<glm::vec3>& pos = w.base->positions;
    float worst = 0.0f;
    for (std::size_t i = 0; i < pos.size(); ++i) {
        for (std::size_t j = i + 1; j < pos.size() && j < i + 200; ++j) {
            if (pos[i] != pos[j]) continue;
            for (int k = 0; k < 4; ++k) {
                for (int l = 0; l < 4; ++l) {
                    if (w.joints[i][static_cast<std::size_t>(k)] == w.joints[j][static_cast<std::size_t>(l)] && w.weights[i][k] > 0.0f) {
                        worst = std::max(worst, std::abs(w.weights[i][k] - w.weights[j][l]));
                    }
                }
            }
        }
    }
    CHECK(worst < 1e-5f);
    const std::string path = (work_folder() / "smooth.shapeword").string();
    run(p, "save_scene", {{"path", path}, {"overwrite", true}});
    run(p, "open_scene", {{"path", path}});
    CHECK(p.scene().find_by_name("Body")->skin.smooth == 5);
    CHECK(mixed() == smooth);
    CHECK(!p.execute("bind_skin", {{"names", {"Body"}}, {"smooth", 30}}).ok);
}

// The new easings, by their shape: bounce lands on the key early and bounces, back and elastic go
// past it and come back, ease_in_out is symmetric.
void test_easings() {
    test::context = "easing modes";
    CHECK(std::abs(eased(Interpolation::EaseInOut, 0.5f) - 0.5f) < 1e-6f);
    CHECK(std::abs(eased(Interpolation::Bounce, 1.0f / 2.75f) - 1.0f) < 1e-4f);
    CHECK(eased(Interpolation::Bounce, 1.5f / 2.75f) < 0.8f);
    float back = 0.0f, elastic = 0.0f;
    for (int i = 0; i <= 1000; ++i) {
        back = std::max(back, eased(Interpolation::Back, i / 1000.0f));
        elastic = std::max(elastic, eased(Interpolation::Elastic, i / 1000.0f));
    }
    std::printf("  back overshoots to %.3f, elastic to %.3f\n", back, elastic);
    CHECK(back > 1.08f && back < 1.12f);
    CHECK(elastic > 1.2f && elastic < 1.5f);
    for (const Interpolation i : all_interpolations()) {
        if (i == Interpolation::Smooth || i == Interpolation::Step) continue;
        CHECK(std::abs(eased(i, 0.0f)) < 1e-6f);
        CHECK(std::abs(eased(i, 1.0f) - 1.0f) < 1e-6f);
        CHECK(interpolation_named(to_string(i)) == i);
    }

    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Crate"}, {"location", {0, 0, 3}}});
    run(p, "set_keyframe", {{"name", "Crate"}, {"time", 0}, {"location", {0, 0, 3}}, {"interpolation", "bounce"}});
    run(p, "set_keyframe", {{"name", "Crate"}, {"time", 1}, {"location", {0, 0, 1}}});
    const auto z_at = [&p](float t) { return posed(p.scene(), t).find_by_name("Crate")->transform.translation.z; };
    CHECK(std::abs(z_at(1.0f / 2.75f) - 1.0f) < 1e-3f);  // first landing
    CHECK(z_at(1.5f / 2.75f) > 1.4f);                     // up again
    CHECK(std::abs(z_at(1.0f) - 1.0f) < 1e-5f);
    // Saved with its easing, and exported with its landings sampled.
    const std::string path = (work_folder() / "bounce.shapeword").string();
    run(p, "save_scene", {{"path", path}, {"overwrite", true}});
    run(p, "open_scene", {{"path", path}});
    CHECK(p.scene().find_by_name("Crate")->animation.location.front().interpolation == Interpolation::Bounce);
    const std::string glb = (work_folder() / "bounce.glb").string();
    run(p, "export_gltf", {{"path", glb}, {"overwrite", true}});
    run(p, "clear_scene", json::object());
    run(p, "import_gltf", {{"path", glb}});
    const float landed = posed(p.scene(), 1.0f / 2.75f).find_by_name("Crate")->transform.translation.z;
    std::printf("  exported bounce at the first landing: z %.4f (1 keyed)\n", landed);
    CHECK(std::abs(landed - 1.0f) < 0.01f);
    CHECK(!p.execute("set_keyframe", {{"name", "Crate"}, {"time", 2}, {"location", {0, 0, 1}}, {"interpolation", "wobble"}}).ok);
}

// A leg reaching for a moving foot target, live: the tail is on the target at every moment, the
// knee points at a pole, a bend turns with the hips, and the export bakes the turned bones.
void test_live_ik() {
    test::context = "live ik";
    CommandProcessor p;
    run(p, "create_bones", {{"bones", json::array({{{"name", "Hips"}, {"head", {0, 0, 1}}, {"tail", {0, 0, 1.2}}},
                                                   {{"name", "Thigh"}, {"head", {0, 0, 1}}, {"tail", {0, 0, 0.5}}, {"parent", "Hips"}},
                                                   {{"name", "Shin"}, {"head", {0, 0, 0.5}}, {"tail", {0, 0, 0}}, {"parent", "Thigh"}}})}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Foot"}, {"radius", 0.02}, {"location", {0, 0.2, 0.2}}});
    run(p, "set_keyframe", {{"name", "Foot"}, {"time", 0}, {"location", {0, 0.2, 0.2}}});
    run(p, "set_keyframe", {{"name", "Foot"}, {"time", 1}, {"location", {0.3, -0.1, 0.35}}});
    const CommandResult set = run(p, "set_ik", {{"bone", "Shin"}, {"target", "Foot"}});
    CHECK(set.data.value("distance_left", 1.0f) < 1e-3f);
    const auto tail_at = [&p](float t, const char* bone = "Shin") {
        const Scene s = posed(p.scene(), t);
        return bone_tail(s, *s.find_by_name(bone));
    };
    const auto head_at = [&p](float t, const char* bone) {
        const Scene s = posed(p.scene(), t);
        return bone_head(s, *s.find_by_name(bone));
    };
    const auto foot_at = [&p](float t) {
        const Scene s = posed(p.scene(), t);
        return glm::vec3(s.world_matrix(*s.find_by_name("Foot"))[3]);
    };
    for (const float t : {0.0f, 0.37f, 1.0f}) CHECK(glm::length(tail_at(t) - foot_at(t)) < 1e-3f);
    // The bones keep their lengths.
    CHECK(std::abs(glm::length(head_at(1.0f, "Shin") - head_at(1.0f, "Thigh")) - 0.5f) < 1e-4f);

    // A pole behind the leg turns the knee backward.
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "KneeTarget"}, {"size", 0.05}, {"location", {0, -1, 0.5}}});
    run(p, "set_ik", {{"bone", "Shin"}, {"pole", "KneeTarget"}});
    CHECK(head_at(0.0f, "Shin").y < -0.05f);
    CHECK(glm::length(tail_at(0.0f) - foot_at(0.0f)) < 1e-3f);

    // A bend toward -y, kept with the hips: turn the hips half round and the knee points +y.
    run(p, "set_ik", {{"bone", "Shin"}, {"bend", {0, -1, 0}}});
    CHECK(head_at(0.0f, "Shin").y < -0.05f);
    run(p, "pose_bones", {{"pose", {{"Hips", {0, 0, 180}}}}});
    std::printf("  knee with the hips turned half round: y %.3f (was negative)\n", head_at(0.0f, "Shin").y);
    CHECK(head_at(0.0f, "Shin").y > 0.05f);
    CHECK(glm::length(tail_at(0.0f) - foot_at(0.0f)) < 1e-3f);
    run(p, "pose_bones", {{"rest", true}});

    // Half influence: between the keyed (straight) leg and the reach.
    run(p, "set_ik", {{"bone", "Shin"}, {"influence", 0.5}});
    const float half = glm::length(tail_at(1.0f) - foot_at(1.0f));
    CHECK(half > 0.02f && half < glm::length(glm::vec3(0, 0, 0) - foot_at(1.0f)));
    run(p, "set_ik", {{"bone", "Shin"}, {"influence", 1}});

    // Out of reach: pointing at it as far as it goes.
    run(p, "set_keyframe", {{"name", "Foot"}, {"time", 2}, {"location", {0, 0, -1}}});
    CHECK(glm::length(tail_at(2.0f) - glm::vec3(0, 0, 0)) < 0.01f);

    // Saved and opened: the same reach.
    const std::string path = (work_folder() / "ik.shapeword").string();
    run(p, "save_scene", {{"path", path}, {"overwrite", true}});
    run(p, "open_scene", {{"path", path}});
    CHECK(p.scene().find_by_name("Shin")->animation.ik.target == p.scene().find_by_name("Foot")->id);
    CHECK(glm::length(tail_at(0.37f) - foot_at(0.37f)) < 1e-3f);
    const json scene = run(p, "get_scene", {{"names", {"Shin"}}}).data;
    CHECK(scene.dump().find("\"ik\"") != std::string::npos);

    // Exported: the thigh, which has no keys, is baked.
    const std::string glb = (work_folder() / "ik.glb").string();
    run(p, "export_gltf", {{"path", glb}, {"overwrite", true}});
    std::ifstream in(glb, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::uint32_t length = 0;
    std::memcpy(&length, bytes.data() + 12, 4);
    const json doc = json::parse(std::string(bytes.data() + 20, length));
    int thigh = -1;
    for (std::size_t n = 0; n < doc["nodes"].size(); ++n) {
        if (doc["nodes"][n].value("name", "") == "Thigh") thigh = static_cast<int>(n);
    }
    bool baked = false;
    for (const json& a : doc.value("animations", json::array())) {
        for (const json& ch : a["channels"]) baked = baked || (ch["target"].value("node", -1) == thigh && ch["target"]["path"] == "rotation");
    }
    CHECK(thigh >= 0 && baked);

    // Mistakes.
    CHECK(!p.execute("set_ik", {{"bone", "Shin"}, {"target", "Thigh"}}).ok);  // hangs from the chain
    CHECK(!p.execute("set_ik", {{"bone", "Shin"}, {"chain", 5}}).ok);
    CHECK(!p.execute("set_ik", {{"bone", "Shin"}, {"pole", "KneeTarget"}, {"bend", {0, 1, 0}}}).ok);
    run(p, "set_ik", {{"bone", "Shin"}, {"remove", true}});
    CHECK(p.scene().find_by_name("Shin")->animation.ik.target == 0);
}

// A bike on a circle leans in by the bank angle; a coaster car through a vertical loop is upside
// down at the top with follow_up and upright without.
void test_path_frames() {
    test::context = "path banking and follow_up";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Bike"}, {"size", 0.5}});
    json circle = json::array();
    for (int k = 0; k < 12; ++k) {
        const float a = 6.2831853f * static_cast<float>(k) / 12.0f;
        circle.push_back({5.0f * std::cos(a), 5.0f * std::sin(a), 0.0f});
    }
    run(p, "follow_path", {{"name", "Bike"}, {"points", circle}, {"closed", true}, {"start", 0}, {"end", 12}, {"bank", 30}});
    for (const float t : {1.0f, 4.5f, 9.0f}) {
        const Scene s = posed(p.scene(), t);
        const glm::mat4 m = s.world_matrix(*s.find_by_name("Bike"));
        const glm::vec3 up = glm::normalize(glm::vec3(m[2]));
        const glm::vec3 inward = -glm::normalize(glm::vec3(m[3].x, m[3].y, 0.0f));
        const float lean = glm::degrees(std::asin(glm::dot(up, inward)));
        if (t == 4.5f) std::printf("  leans %.1f degrees into the circle (30 asked)\n", lean);
        CHECK(std::abs(lean - 30.0f) < 3.0f);
        CHECK(glm::length(glm::vec3(m[3]) - glm::vec3(0.0f, 0.0f, 0.0f)) > 4.9f);
    }
    // Straight: upright.
    run(p, "follow_path", {{"name", "Bike"}, {"points", {{0, 0, 0}, {10, 0, 0}, {20, 0, 0}}}, {"bank", 30}});
    {
        const Scene s = posed(p.scene(), 2.5f);
        CHECK(glm::normalize(glm::vec3(s.world_matrix(*s.find_by_name("Bike"))[2])).z > 0.999f);
    }
    // A vertical loop.
    const json loop = {{0, 0, 0}, {5, 0, 5}, {0, 0, 10}, {-5, 0, 5}};
    run(p, "follow_path", {{"name", "Bike"}, {"points", loop}, {"closed", true}, {"start", 0}, {"end", 4}, {"follow_up", true}});
    const auto up_at = [&p](float t) {
        const Scene s = posed(p.scene(), t);
        return glm::normalize(glm::vec3(s.world_matrix(*s.find_by_name("Bike"))[2]));
    };
    std::printf("  loop with follow_up: up at the bottom z %.3f, at the top z %.3f\n", up_at(0.0f).z, up_at(2.0f).z);
    CHECK(up_at(0.0f).z > 0.99f);
    CHECK(up_at(2.0f).z < -0.99f);
    CHECK(up_at(3.99f).z > 0.99f);  // back round without a twist
    // Saved and opened.
    const std::string path = (work_folder() / "loop.shapeword").string();
    run(p, "save_scene", {{"path", path}, {"overwrite", true}});
    run(p, "open_scene", {{"path", path}});
    CHECK(p.scene().find_by_name("Bike")->animation.path.follow_up);
    CHECK(up_at(2.0f).z < -0.99f);
    run(p, "follow_path", {{"name", "Bike"}, {"points", loop}, {"closed", true}, {"start", 0}, {"end", 4}});
    CHECK(up_at(2.0f).z > 0.99f);
    CHECK(!p.execute("follow_path", {{"name", "Bike"}, {"points", loop}, {"bank", 90}}).ok);
    CHECK(!p.execute("follow_path", {{"name", "Bike"}, {"points", loop}, {"bank", 10}, {"orient", false}}).ok);
}

// Bending a 32k-vertex capsule with 16 bones: the time of one bend, for the record.
void test_skinning_speed() {
    test::context = "skinning speed";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Body"}, {"radius", 1}, {"segments", 256}, {"rings", 128}, {"scale", {0.3, 0.3, 2}}});
    json bones = json::array();
    for (int i = 0; i < 16; ++i) {
        json b = {{"name", "B" + std::to_string(i)}, {"head", {0, 0, -2 + 0.25 * i}}, {"tail", {0, 0, -1.75 + 0.25 * i}}};
        if (i > 0) b["parent"] = "B" + std::to_string(i - 1);
        bones.push_back(b);
    }
    run(p, "create_bones", {{"bones", bones}});
    run(p, "bind_skin", {{"names", {"Body"}}});
    const Object& body = *p.scene().find_by_name("Body");
    const SkinWeights& w = *body.skin.weights;
    std::vector<glm::mat4> m(16, glm::mat4(1.0f));
    for (std::size_t j = 0; j < m.size(); ++j) m[j][3] = glm::vec4(0.01f * static_cast<float>(j), 0, 0, 1);
    for (const bool dq : {false, true}) {
        double best = 1e9;
        for (int k = 0; k < 15; ++k) {
            const auto t0 = std::chrono::steady_clock::now();
            const Mesh bent = skinned(*w.base, w, m, dq);
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            CHECK(bent.positions.size() == w.base->positions.size());
        }
        std::printf("  bend %zu vertices (%s): %.2f ms\n", w.base->positions.size(), dq ? "dual quaternion" : "linear", best);
    }
}

}  // namespace

void run_phase46_tests() {
    test_dual_quaternions();
    test_weight_smoothing();
    test_easings();
    test_live_ik();
    test_path_frames();
    test_skinning_speed();
}
