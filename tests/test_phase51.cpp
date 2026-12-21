// Phase 51: animations loaded onto a character already in the scene (import_gltf 'rig').
// An arm of three bones is keyed and exported; a fresh scene imports the arm without its animation,
// moves and turns it, then loads the animation from the file onto it: every bone must move as in
// the file, carried along by the move. A second copy (bones named "Upper.001"...) is matched without
// the suffix, a file holding only the animation is refused without a rig and named after its '@'.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p51";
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

std::string error_of(const CommandResult& r) { return r.data.value("error", std::string()); }

// A copy of a .glb with its meshes taken off the nodes: the skeleton and its animation only, as an
// animation file (a Mixamo download without skin, a character@Walk.glb) holds them.
void strip_meshes(const std::string& from, const std::string& to) {
    std::ifstream in(from, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (int i = 3; i >= 0; --i) v = (v << 8) | static_cast<std::uint8_t>(bytes[at + static_cast<std::size_t>(i)]);
        return v;
    };
    const std::uint32_t json_length = u32(12);
    json doc = json::parse(std::string(bytes.begin() + 20, bytes.begin() + 20 + json_length));
    for (json& node : doc["nodes"]) {
        node.erase("mesh");
        node.erase("skin");
    }
    std::string text = doc.dump();
    while (text.size() % 4) text.push_back(' ');
    std::vector<char> out;
    const auto put32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>(v >> (8 * i)));
    };
    const std::vector<char> rest(bytes.begin() + 20 + json_length, bytes.end());  // the binary chunk
    put32(0x46546C67);
    put32(2);
    put32(static_cast<std::uint32_t>(12 + 8 + text.size() + rest.size()));
    put32(static_cast<std::uint32_t>(text.size()));
    put32(0x4E4F534A);
    out.insert(out.end(), text.begin(), text.end());
    out.insert(out.end(), rest.begin(), rest.end());
    std::ofstream(to, std::ios::binary).write(out.data(), static_cast<std::streamsize>(out.size()));
}

// The arm of phase 32: a remeshed cylinder bound to Upper, Middle and Top, keyed to bend and lift.
void write_arm(const std::string& path, const std::string& only_bones_path) {
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Arm"}, {"radius", 0.15}, {"depth", 1.8}, {"location", {0, 0, 0.9}}, {"segments", 24}});
    run(p, "add_modifier", {{"name", "Arm"}, {"type", "remesh"}, {"voxel_size", 0.05}});
    run(p, "create_bones", {{"bones", {{{"name", "Upper"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 0.6}}},
                                       {{"name", "Middle"}, {"head", {0, 0, 0.6}}, {"tail", {0, 0, 1.2}}, {"parent", "Upper"}},
                                       {{"name", "Top"}, {"head", {0, 0, 1.2}}, {"tail", {0, 0, 1.8}}, {"parent", "Middle"}}}}});
    run(p, "bind_skin", {{"names", {"Arm"}}});
    for (const auto& [time, bend, lift] : {std::tuple{0.0, 0.0, 0.0}, std::tuple{1.0, 60.0, 0.5}}) {
        run(p, "set_keyframe", {{"name", "Middle"}, {"time", time}, {"rotation", {bend, 0, 0}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "Top"}, {"time", time}, {"rotation", {0, bend / 2, 0}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "Upper"}, {"time", time}, {"location", {0, 0, lift}}, {"interpolation", "linear"}});
    }
    run(p, "export_gltf", {{"path", path}, {"overwrite", true}});
    strip_meshes(path, only_bones_path);
}

glm::vec3 head_at(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    return glm::vec3(pose.world_matrix(*pose.find_by_name(name))[3]);
}

glm::vec3 tip_at(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    const Object& o = *pose.find_by_name(name);
    return glm::vec3(pose.world_matrix(o) * glm::vec4(o.bone.tail, 1.0f));
}

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 2e-3f) { return glm::length(a - b) < tolerance; }

void test_onto_a_moved_character() {
    std::printf("  an arm's animation loaded onto the same arm, moved and turned, and onto a second copy\n");
    const std::string arm = (folder() / "arm.glb").string();
    const std::string wave = (folder() / "arm@Wave.glb").string();
    write_arm(arm, wave);

    // Where the file puts the bones, imported as usual.
    CommandProcessor reference;
    run(reference, "import_gltf", {{"path", arm}});

    CommandProcessor p;
    run(p, "import_gltf", {{"path", arm}, {"animation", "none"}});
    // Moved 3 m and turned a quarter; Middle posed, which must not change the rest the keys go onto.
    run(p, "set_transform", {{"name", "Upper"}, {"location", {3, 0, 0}}, {"rotation", {0, 0, 90}}});
    run(p, "pose_bones", {{"pose", {{"Middle", {20, 0, 0}}}}});
    const CommandResult r = run(p, "import_gltf", {{"path", arm}, {"rig", "Arm"}});
    CHECK(r.data.value("bones_matched", 0) == 3 && r.data.value("rig_bones", 0) == 3);
    CHECK(r.data.value("rig", std::string()) == "Upper");
    CHECK(!r.data.value("playing", std::string()).empty());
    CHECK(p.scene().find_by_name("Arm.001") == nullptr);  // no objects made
    const glm::mat4 moved = glm::translate(glm::mat4(1.0f), glm::vec3(3, 0, 0)) * glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0, 0, 1));
    for (const float t : {0.0f, 0.4f, 1.0f}) {
        for (const char* bone : {"Upper", "Middle", "Top"}) {
            const glm::vec3 want(moved * glm::vec4(tip_at(reference.scene(), bone, t), 1.0f));
            CHECK(near(tip_at(p.scene(), bone, t), want));
            if (!near(tip_at(p.scene(), bone, t), want)) std::printf("    %s at %.1f\n", bone, t);
        }
    }
    // The skin follows: the arm's top bends with the bones.
    CHECK(near(head_at(p.scene(), "Top", 1.0f), glm::vec3(moved * glm::vec4(head_at(reference.scene(), "Top", 1.0f), 1.0f))));

    // A second copy: its bones are "Upper.001"...; the first copy is left alone.
    run(p, "import_gltf", {{"path", arm}, {"animation", "none"}, {"location", {-3, 0, 0}}});
    CHECK(p.scene().find_by_name("Upper.001") != nullptr);
    const CommandResult second = run(p, "import_gltf", {{"path", wave}, {"rig", "Middle.001"}});
    CHECK(second.data.value("bones_matched", 0) == 3);
    CHECK(second.data.contains("clips") && second.data["clips"].size() == 1 && second.data["clips"][0].value("name", std::string()) == "Wave");
    CHECK(near(tip_at(p.scene(), "Top.001", 1.0f), tip_at(reference.scene(), "Top", 1.0f) + glm::vec3(-3, 0, 0)));
    CHECK(near(tip_at(p.scene(), "Top", 1.0f), glm::vec3(moved * glm::vec4(tip_at(reference.scene(), "Top", 1.0f), 1.0f))));

    // The rig already plays, so loading more only adds clips unless one is asked for.
    const CommandResult more = run(p, "import_gltf", {{"path", wave}, {"rig", "Upper"}});
    CHECK(!more.data.contains("playing") && more.data.contains("note"));
    CHECK(run(p, "import_gltf", {{"path", wave}, {"rig", "Upper"}, {"animation", "0"}}).data.contains("playing"));
}

void test_refusals() {
    std::printf("  an animation-only file without a rig, and rigs that are not rigs\n");
    const std::string arm = (folder() / "arm.glb").string();
    const std::string wave = (folder() / "arm@Wave.glb").string();
    CommandProcessor p;
    // Without a rig the file's own skeleton comes in (phase 61), with a note naming 'rig'.
    CommandResult r = p.execute("import_gltf", {{"path", wave}});
    CHECK(r.ok && r.data.contains("warnings") && r.data["warnings"].dump().find("'rig'") != std::string::npos);
    run(p, "clear_scene", json::object());
    run(p, "import_gltf", {{"path", arm}, {"animation", "none"}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    r = p.execute("import_gltf", {{"path", wave}, {"rig", "Box"}});
    CHECK(!r.ok && error_of(r).find("neither") != std::string::npos);
    r = p.execute("import_gltf", {{"path", wave}, {"rig", "Nobody"}});
    CHECK(!r.ok && error_of(r).find("no object") != std::string::npos);
    r = p.execute("import_gltf", {{"path", wave}, {"rig", "Upper"}, {"scale", 2}});
    CHECK(!r.ok && error_of(r).find("where the character stands") != std::string::npos);
    // Bones none of which the file names.
    run(p, "create_bones", {{"bones", {{{"name", "Tail"}, {"head", {5, 0, 0}}, {"tail", {5, 0, 1}}}}}});
    r = p.execute("import_gltf", {{"path", wave}, {"rig", "Tail"}});
    CHECK(!r.ok && error_of(r).find("could be paired") != std::string::npos);
    // Undo takes the clips away again.
    const std::size_t clips_before = p.scene().clips().size();
    run(p, "import_gltf", {{"path", wave}, {"rig", "Upper"}});
    CHECK(p.scene().clips().size() == clips_before + 1);
    run(p, "undo", json::object());
    CHECK(p.scene().clips().size() == clips_before);
}

}  // namespace

void run_phase51_tests() {
    test_onto_a_moved_character();
    test_refusals();
}
