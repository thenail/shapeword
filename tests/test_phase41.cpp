// Phase 41: fixes found by comparing with Blender. Keys made from a direction turn the short way;
// scattered copies keep apart and rest on their lowest point; friction grips the same in every
// direction; glTF files that require extensions Shapeword reads (and quantized meshes) load; looping
// clips keep their pace across the seam and through a crossfade.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/transform.hpp"
#include "shapeword/io/gltf.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    std::fflush(stdout);
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    print_failure(r);
    return r;
}

glm::vec3 where(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    return glm::vec3(pose.world_matrix(*pose.find_by_name(name))[3]);
}

void test_nearest_angles() {
    test::context = "fixes: nearest angles";
    CHECK(test::approx(nearest_angles({0, 0, -170}, {0, 0, 170}), {0, 0, 190}));
    CHECK(test::approx(nearest_angles({0, 0, 10}, {0, 0, 725}), {0, 0, 730}));
    // The other solution of the same turn, (180, 80, 180), is (0, 100, 0) near a bone turned 95 degrees.
    CHECK(test::approx(nearest_angles({180, 80, 180}, {0, 95, 0}), {0, 100, 0}, 1e-3f));
}

// A camera keyed all the way round a target, aimed with look_at, turns a little at each key.
void test_look_at_keys() {
    test::context = "fixes: look_at keys";
    CommandProcessor p;
    run(p, "create_camera", {{"name", "Cam"}, {"location", {5, 0, 2}}});
    for (int k = 0; k <= 16; ++k) {
        const float a = glm::radians(30.0f * static_cast<float>(k));  // past a whole turn
        run(p, "set_keyframe", {{"name", "Cam"}, {"time", k}, {"location", {5 * std::cos(a), 5 * std::sin(a), 2}}, {"look_at", {0, 0, 0}}});
    }
    const std::vector<Keyframe>& keys = p.scene().find_by_name("Cam")->animation.rotation;
    CHECK(keys.size() == 17);
    float most = 0.0f;
    for (std::size_t k = 1; k < keys.size(); ++k) {
        const glm::vec3 step = glm::abs(keys[k].value - keys[k - 1].value);
        most = std::max({most, step.x, step.y, step.z});
    }
    std::printf("    largest turn between keys %.1f degrees\n", most);
    CHECK(most < 31.0f);
}

// Copies keep clear of each other unless told not to; a turned rock rests on its lowest point.
void test_scatter() {
    test::context = "fixes: scatter";
    for (const bool apart : {true, false}) {
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 10}});
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Crate"}, {"size", 1}, {"location", {0, 0, -5}}});
        const CommandResult r = run(p, "scatter_objects", {{"source", "Crate"}, {"target", "Ground"}, {"count", 40}, {"keep_apart", apart}});
        std::vector<glm::vec3> spots;
        for (const Object& o : p.scene().objects()) {
            if (o.name.rfind("Crate.", 0) == 0) spots.push_back(glm::vec3(p.scene().world_matrix(o)[3]));
        }
        float closest = 1e9f;
        for (std::size_t i = 0; i < spots.size(); ++i) {
            for (std::size_t j = i + 1; j < spots.size(); ++j) closest = std::min(closest, glm::length(glm::vec2(spots[i] - spots[j])));
        }
        std::printf("    keep_apart %s: %zu placed, closest %.2f m\n", apart ? "true" : "false", spots.size(), closest);
        if (apart) {
            CHECK(spots.size() >= 25 && closest > 0.9f);
        } else {
            CHECK(spots.size() == 40 && closest < 0.9f);
            CHECK(!r.data.contains("warnings"));
        }
    }
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 20}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Rock"}, {"radius", 1}, {"location", {0, 0, -5}}, {"rotation", {45, 0, 0}}});
    run(p, "scatter_objects", {{"source", "Rock"}, {"target", "Ground"}, {"count", 8}, {"rotation_random", 0}});
    int rocks = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Rock.", 0) != 0) continue;
        ++rocks;
        // Its lowest vertex on the ground, not floating on the corner of its turned box.
        const glm::mat4 world = p.scene().world_matrix(o);
        float lowest = 1e9f;
        for (const glm::vec3& v : o.shown_mesh()->positions) lowest = std::min(lowest, (world * glm::vec4(v, 1.0f)).z);
        CHECK(std::abs(lowest) < 2e-3f);
    }
    CHECK(rocks == 8);
}

// A box sliding down a ramp goes as far along it whichever way the ramp faces.
void test_round_friction() {
    test::context = "fixes: round friction";
    float slid[2] = {};
    for (int turned = 0; turned < 2; ++turned) {
        CommandProcessor p;
        const float yaw = turned ? 45.0f : 0.0f;
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Ramp"}, {"dimensions", {6, 2, 0.2}}, {"location", {0, 0, 2}}, {"rotation", {0, -30, yaw}}});
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.4}, {"location", {0, 0, 2.35}}, {"rotation", {0, -30, yaw}}});
        run(p, "drop_objects", {{"names", {"Box"}}, {"time", 6}});
        slid[turned] = glm::length(glm::vec2(where(p.scene(), "Box", 0.0f)));
    }
    std::printf("    slid %.3f m with the ramp along x, %.3f m turned 45 degrees\n", slid[0], slid[1]);
    CHECK(slid[0] > 0.5f && std::abs(slid[1] - slid[0]) < 0.05f * slid[0]);
}

std::vector<std::uint8_t> bytes(const std::string& s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

// A file that requires extensions Shapeword reads loads; one that requires others is refused.
void test_required_extensions() {
    test::context = "fixes: required extensions";
    // A triangle with whole-number SHORT positions (KHR_mesh_quantization), 8 bytes apart.
    const auto file = [](const json& required) {
        json doc = {{"asset", {{"version", "2.0"}}},
                    {"extensionsUsed", required},
                    {"extensionsRequired", required},
                    {"buffers", {{{"byteLength", 24}, {"uri", "data:application/octet-stream;base64,AAAAAAAAAAACAAAAAAAAAAAAAwAAAAAA"}}}},
                    {"bufferViews", {{{"buffer", 0}, {"byteLength", 24}, {"byteStride", 8}}}},
                    {"accessors", {{{"bufferView", 0}, {"componentType", 5122}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {2, 3, 0}}}}},
                    {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}}}}}}}}},
                    {"nodes", {{{"mesh", 0}}}},
                    {"scenes", {{{"nodes", {0}}}}},
                    {"scene", 0}};
        return bytes(doc.dump());
    };
    const auto none = [](const std::string&) -> std::vector<std::uint8_t> { throw std::invalid_argument("no external files"); };
    const io::ImportResult r = io::import_gltf(file({"KHR_mesh_quantization", "KHR_texture_transform"}), none);
    CHECK(r.objects.size() == 1);
    if (!r.objects.empty()) {
        const Bounds b = r.objects[0].mesh->bounds();
        std::printf("    quantized triangle %.2f x %.2f x %.2f\n", b.size().x, b.size().y, b.size().z);
        CHECK(test::approx(b.size(), {2, 3, 0}, 1e-4f));  // whole numbers as stored (the node turns Y up to Z)
    }
    // Draco is read since phase 57: a file that requires it but carries this mesh uncompressed imports.
    CHECK(io::import_gltf(file({"KHR_draco_mesh_compression"}), none).objects.size() == 1);
    bool refused = false;
    try {
        io::import_gltf(file({"EXT_not_a_real_extension"}), none);
    } catch (const std::invalid_argument& e) {
        refused = std::string(e.what()).find("EXT_not_a_real_extension") != std::string::npos;
    }
    CHECK(refused);
}

// A smooth step forward played three times keeps its pace across each repeat, and keeps going while
// another clip fades in over it.
void test_loop_seam() {
    test::context = "fixes: loop seam";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.5}});
    run(p, "set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {0, 0, 0}}});
    run(p, "set_keyframe", {{"name", "Box"}, {"time", 1}, {"location", {1, 0, 0}}});
    run(p, "create_clip", {{"name", "Step"}});
    run(p, "play_clip", {{"clip", "Step"}, {"repeat", 3}});
    const auto speed = [&](float t) { return (where(p.scene(), "Box", t + 0.01f).x - where(p.scene(), "Box", t - 0.01f).x) / 0.02f; };
    std::printf("    speed at the seams %.2f and %.2f m/s, mid pass %.2f\n", speed(1.0f), speed(2.0f), speed(1.5f));
    CHECK(speed(1.0f) > 0.8f && speed(2.0f) > 0.8f);
    CHECK(std::abs(where(p.scene(), "Box", 3.0f).x - 3.0f) < 1e-3f);
    // A single play still eases in and out.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.5}});
    run(q, "set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {0, 0, 0}}});
    run(q, "set_keyframe", {{"name", "Box"}, {"time", 1}, {"location", {1, 0, 0}}});
    run(q, "create_clip", {{"name", "Step"}});
    run(q, "play_clip", {{"clip", "Step"}});
    CHECK(where(q.scene(), "Box", 0.02f).x < 0.01f);
    // Crossfading into a second play: no stall in the middle of the blend.
    run(p, "play_clip", {{"clip", "Step"}, {"blend", 0.5}});
    std::printf("    speed in the blend %.2f m/s\n", speed(3.25f));
    CHECK(speed(3.25f) > 0.5f);
}

}  // namespace

void run_phase41_tests() {
    test_nearest_angles();
    test_look_at_keys();
    test_scatter();
    test_round_friction();
    test_required_extensions();
    test_loop_seam();
}
