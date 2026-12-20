// Phase 53: animations retargeted onto a humanoid named and posed otherwise (import_gltf 'rig').
// A Mixamo-named skeleton, facing -Y in a T-pose, is keyed to walk forward a meter, lower its left
// arm and swing its left thigh. It is loaded onto KayKit- and Unity-named skeletons 0.6 times its
// size, facing +Y, with their arms hanging in an A-pose: their bones must point as the file's do
// (turned to face +Y) from the first frame on, and the hips travel 0.6 m. A rig with names that say
// nothing is paired by 'bone_map' to the same result.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p53";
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

// The parts of a body, laid out facing -Y, 1.8 m tall, arms straight out (left at +X).
struct Part {
    const char* key;
    glm::vec3 head, tail;
    const char* parent;
};
const std::vector<Part>& body() {
    static const std::vector<Part> parts = {
        {"hips", {0, 0, 1.0f}, {0, 0, 1.1f}, nullptr},
        {"spine", {0, 0, 1.1f}, {0, 0, 1.25f}, "hips"},
        {"spine1", {0, 0, 1.25f}, {0, 0, 1.4f}, "spine"},
        {"chest", {0, 0, 1.4f}, {0, 0, 1.5f}, "spine1"},
        {"neck", {0, 0, 1.5f}, {0, 0, 1.6f}, "chest"},
        {"head", {0, 0, 1.6f}, {0, 0, 1.8f}, "neck"},
        {"shoulder", {0.05f, 0, 1.45f}, {0.2f, 0, 1.45f}, "chest"},
        {"upperarm", {0.2f, 0, 1.45f}, {0.5f, 0, 1.45f}, "shoulder"},
        {"forearm", {0.5f, 0, 1.45f}, {0.75f, 0, 1.45f}, "upperarm"},
        {"hand", {0.75f, 0, 1.45f}, {0.85f, 0, 1.45f}, "forearm"},
        {"thigh", {0.1f, 0, 1.0f}, {0.1f, 0, 0.55f}, "hips"},
        {"shin", {0.1f, 0, 0.55f}, {0.1f, 0, 0.1f}, "thigh"},
        {"foot", {0.1f, 0, 0.1f}, {0.1f, -0.15f, 0.0f}, "shin"},
        {"toe", {0.1f, -0.15f, 0.0f}, {0.1f, -0.22f, 0.0f}, "foot"},
    };
    return parts;
}

// create_bones for a body named by `names` (part key and side -> name; parts not named are left out,
// their children hung from the nearest named part above). `turn` places each point: the file's
// skeleton as laid out, a rig turned to face +Y and shrunk. `a_pose` lets the arms hang 45 degrees.
json skeleton(const std::map<std::string, std::string>& names, float scale, bool face_plus_y, bool a_pose) {
    const auto place = [&](glm::vec3 p) { return face_plus_y ? glm::vec3(-p.x, -p.y, p.z) * scale : p * scale; };
    json bones = json::array();
    std::map<std::string, glm::vec3> heads;  // where each side's arm part starts, after the A-pose
    for (const int side : {0, 1, -1}) {
        for (const Part& part : body()) {
            const bool sided = part.head.x != 0.0f;
            if ((side == 0) == sided) continue;
            const std::string key = std::string(part.key) + (side == 1 ? ".l" : side == -1 ? ".r" : "");
            const auto named = names.find(key);
            if (named == names.end()) continue;
            glm::vec3 head = part.head, tail = part.tail;
            if (side == -1) {
                head.x = -head.x;
                tail.x = -tail.x;
            }
            const bool arm = std::string(part.key) == "upperarm" || std::string(part.key) == "forearm" || std::string(part.key) == "hand";
            if (a_pose && arm) {  // hang from the shoulder's end at 45 degrees, each part as long as before
                const std::string up = std::string(part.key) == "upperarm" ? "" : std::string(part.key) == "forearm" ? "upperarm" : "forearm";
                const glm::vec3 start = up.empty() ? head : heads.at(up + key.substr(key.size() - 2) + ".tail");
                const glm::vec3 along = glm::normalize(glm::vec3(side, 0, -1)) * glm::length(tail - head);
                head = start;
                tail = start + along;
                heads[std::string(part.key) + key.substr(key.size() - 2) + ".tail"] = tail;
            }
            std::string parent_key = part.parent ? part.parent : "";
            std::string parent_name;
            while (!parent_key.empty()) {
                const bool parent_sided = std::string(parent_key) != "hips" && std::string(parent_key) != "spine" &&
                                          std::string(parent_key) != "spine1" && std::string(parent_key) != "chest" &&
                                          std::string(parent_key) != "neck" && std::string(parent_key) != "head";
                const std::string full = parent_key + (parent_sided ? key.substr(key.size() - 2) : "");
                if (names.count(full)) {
                    parent_name = names.at(full);
                    break;
                }
                std::string next;
                for (const Part& q : body()) {
                    if (q.key == parent_key) next = q.parent ? q.parent : "";
                }
                parent_key = next;
            }
            if (parent_name.empty() && names.count("root")) parent_name = names.at("root");
            const glm::vec3 h = place(head), t = place(tail);
            json bone = {{"name", named->second}, {"head", {h.x, h.y, h.z}}, {"tail", {t.x, t.y, t.z}}};
            if (!parent_name.empty()) bone["parent"] = parent_name;
            bones.push_back(bone);
        }
    }
    if (names.count("root")) bones.insert(bones.begin(), json{{"name", names.at("root")}, {"head", {0, 0, 0}}, {"tail", {0, scale * 0.2f, 0}}});
    return bones;
}

std::map<std::string, std::string> mixamo_names() {
    std::map<std::string, std::string> n = {{"hips", "Hips"}, {"spine", "Spine"}, {"spine1", "Spine1"}, {"chest", "Spine2"}, {"neck", "Neck"}, {"head", "Head"}};
    for (const auto& [side, word] : {std::pair<const char*, const char*>{".l", "Left"}, {".r", "Right"}}) {
        for (const auto& [part, name] : std::map<std::string, std::string>{{"shoulder", "Shoulder"}, {"upperarm", "Arm"}, {"forearm", "ForeArm"},
                                                                           {"hand", "Hand"}, {"thigh", "UpLeg"}, {"shin", "Leg"},
                                                                           {"foot", "Foot"}, {"toe", "ToeBase"}}) {
            n[part + side] = word + name;
        }
    }
    for (auto& [part, name] : n) name = "mixamorig:" + name;
    return n;
}

std::map<std::string, std::string> kaykit_names() {
    std::map<std::string, std::string> n = {{"root", "root"}, {"hips", "hips"}, {"spine", "spine"}, {"chest", "chest"}, {"head", "head"}};
    for (const char* side : {".l", ".r"}) {
        for (const auto& [part, name] : std::map<std::string, std::string>{{"upperarm", "upperarm"}, {"forearm", "lowerarm"}, {"hand", "wrist"},
                                                                           {"thigh", "upperleg"}, {"shin", "lowerleg"}, {"foot", "foot"}, {"toe", "toes"}}) {
            n[part + side] = name + side;
        }
    }
    return n;
}

std::map<std::string, std::string> unity_names() {
    std::map<std::string, std::string> n = {{"hips", "Hips"}, {"spine", "Spine"}, {"chest", "Chest"}, {"neck", "Neck"}, {"head", "Head"}};
    for (const auto& [side, word] : {std::pair<const char*, const char*>{".l", "Left"}, {".r", "Right"}}) {
        for (const auto& [part, name] : std::map<std::string, std::string>{{"shoulder", "Shoulder"}, {"upperarm", "UpperArm"}, {"forearm", "LowerArm"},
                                                                           {"hand", "Hand"}, {"thigh", "UpperLeg"}, {"shin", "LowerLeg"},
                                                                           {"foot", "Foot"}, {"toe", "Toes"}}) {
            n[part + side] = word + name;
        }
    }
    return n;
}

// The walk: a meter forward (-Y), the spine lifted 5 cm off the hips, the left arm lowered and the
// left thigh swung, over a second.
void write_walk(const std::string& path) {
    CommandProcessor p;
    run(p, "create_bones", {{"bones", skeleton(mixamo_names(), 1.0f, false, false)}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Body"}, {"dimensions", {0.2, 0.2, 0.2}}, {"location", {0, 0, 1.2}}});
    run(p, "bind_skin", {{"names", {"Body"}}});
    const glm::vec3 hips = p.scene().find_by_name("mixamorig:Hips")->transform.translation;
    const glm::vec3 spine = p.scene().find_by_name("mixamorig:Spine")->transform.translation;
    for (const auto& [time, amount] : {std::pair{0.0, 0.0}, std::pair{1.0, 1.0}}) {
        run(p, "set_keyframe", {{"name", "mixamorig:Hips"}, {"time", time}, {"location", {hips.x, hips.y - amount, hips.z}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "mixamorig:Spine"}, {"time", time}, {"location", {spine.x, spine.y, spine.z + 0.05 * amount}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "mixamorig:LeftArm"}, {"time", time}, {"rotation", {0, 50 * amount, 0}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "mixamorig:LeftUpLeg"}, {"time", time}, {"rotation", {30 * amount, 0, 0}}, {"interpolation", "linear"}});
    }
    run(p, "export_gltf", {{"path", path}, {"overwrite", true}});
}

glm::vec3 head_at(const Scene& scene, const std::string& name, float time) {
    const Scene pose = posed(scene, time);
    const Object* o = pose.find_by_name(name);
    CHECK(o != nullptr);
    return o ? glm::vec3(pose.world_matrix(*o)[3]) : glm::vec3(0.0f);
}

glm::vec3 direction(const Scene& scene, const std::string& from, const std::string& to, float time) {
    return glm::normalize(head_at(scene, to, time) - head_at(scene, from, time));
}

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 2e-3f) { return glm::length(a - b) < tolerance; }

// The file turned to face +Y: x and y reversed.
glm::vec3 turned(const glm::vec3& v) { return {-v.x, -v.y, v.z}; }

// The rig's bones point as the file's do, turned, at the start, the middle and the end.
void check_pose(const Scene& file, const Scene& rig, const std::map<std::string, std::string>& rig_names) {
    const std::map<std::string, std::string> m = mixamo_names();
    const std::vector<std::pair<std::string, std::string>> chains = {
        {"upperarm.l", "forearm.l"}, {"forearm.l", "hand.l"}, {"upperarm.r", "forearm.r"}, {"thigh.l", "shin.l"},
        {"shin.l", "foot.l"},        {"thigh.r", "shin.r"},   {"foot.l", "toe.l"},         {"hips", "spine"}, {"spine", "chest"}};
    for (const float t : {0.0f, 0.5f, 1.0f}) {
        for (const auto& [a, b] : chains) {
            const glm::vec3 want = turned(direction(file, m.at(a), m.at(b), t));
            const glm::vec3 got = direction(rig, rig_names.at(a), rig_names.at(b), t);
            CHECK(near(got, want));
            if (!near(got, want)) {
                std::printf("    %s at %.1f: (%.3f %.3f %.3f), want (%.3f %.3f %.3f)\n", a.c_str(), t, got.x, got.y, got.z, want.x, want.y, want.z);
            }
        }
        // The spine's lift, scaled: 3 cm.
        const glm::vec3 lift_want = 0.6f * turned(head_at(file, m.at("spine"), t) - head_at(file, m.at("hips"), t));
        const glm::vec3 lift = head_at(rig, rig_names.at("spine"), t) - head_at(rig, rig_names.at("hips"), t);
        CHECK(near(lift, lift_want, 1e-3f));
        // The hips travel 0.6 m for the file's meter, forward for the rig: +Y.
        const glm::vec3 travel = head_at(rig, rig_names.at("hips"), t) - head_at(rig, rig_names.at("hips"), 0.0f);
        CHECK(near(travel, glm::vec3(0, 0.6f * t, 0)));
        if (!near(travel, glm::vec3(0, 0.6f * t, 0))) std::printf("    hips travel at %.1f: (%.3f %.3f %.3f)\n", t, travel.x, travel.y, travel.z);
    }
}

void test_kaykit_and_unity() {
    std::printf("  a Mixamo T-pose walk onto KayKit and Unity skeletons in an A-pose, smaller and facing the other way\n");
    const std::string walk = (folder() / "walk.glb").string();
    write_walk(walk);
    CommandProcessor file;
    run(file, "import_gltf", {{"path", walk}});

    for (const auto& names : {kaykit_names(), unity_names()}) {
        CommandProcessor p;
        run(p, "create_bones", {{"bones", skeleton(names, 0.6f, true, true)}});
        // Before: the arms hang.
        const glm::vec3 hanging = direction(p.scene(), names.at("upperarm.l"), names.at("forearm.l"), 0.0f);
        CHECK(hanging.z < -0.6f);
        const CommandResult r = run(p, "import_gltf", {{"path", walk}, {"rig", names.at("hips")}});
        const std::size_t want = names.size() - names.count("root");
        CHECK(r.data.value("bones_matched", 0) == static_cast<int>(want));
        CHECK(r.data.contains("retargeted") && r.data["retargeted"].value(names.at("upperarm.l"), std::string()) == "mixamorig:LeftArm");
        CHECK(r.data.contains("retargeted") && r.data["retargeted"].value(names.at("chest"), std::string()) == "mixamorig:Spine2");
        CHECK(r.data.contains("retargeted") && r.data["retargeted"].value(names.at("thigh.r"), std::string()) == "mixamorig:RightUpLeg");
        CHECK(!r.data.contains("warnings"));
        check_pose(file.scene(), p.scene(), names);
    }
}

void test_bone_map() {
    std::printf("  bones whose names say nothing, paired by bone_map; retarget false; refusals\n");
    const std::string walk = (folder() / "walk.glb").string();
    CommandProcessor file;
    run(file, "import_gltf", {{"path", walk}});
    std::map<std::string, std::string> plain = unity_names();
    json map = json::object();
    int i = 0;
    for (auto& [part, name] : plain) {
        const std::string bone = "B" + std::to_string(i++);
        map[mixamo_names().at(part)] = bone;
        name = bone;
    }
    CommandProcessor p;
    run(p, "create_bones", {{"bones", skeleton(plain, 0.6f, true, true)}});
    // Without the map nothing pairs.
    CommandResult r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}});
    CHECK(!r.ok && error_of(r).find("bone_map") != std::string::npos);
    r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}, {"retarget", false}});
    CHECK(!r.ok && error_of(r).find("named like a bone") != std::string::npos);
    r = run(p, "import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", map}});
    CHECK(r.data.value("bones_matched", 0) == static_cast<int>(plain.size()));
    check_pose(file.scene(), p.scene(), plain);

    // A partial map: the rest is left at rest, with a warning.
    CommandProcessor q;
    run(q, "create_bones", {{"bones", skeleton(plain, 0.6f, true, true)}});
    r = run(q, "import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", {{"mixamorig:Hips", plain.at("hips")}}}});
    CHECK(r.data.value("bones_matched", 0) == 1 && r.data.contains("warnings"));

    r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", {{"mixamorig:Nobody", "B1"}}}});
    CHECK(!r.ok && error_of(r).find("the file has no bone named 'mixamorig:Nobody'") != std::string::npos);
    r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", {{"mixamorig:Hips", "Nobody"}}}});
    CHECK(!r.ok && error_of(r).find("the rig has no bone named 'Nobody'") != std::string::npos);
    r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", {{"mixamorig:Hips", "B1"}, {"mixamorig:Spine", "B1"}}}});
    CHECK(!r.ok && error_of(r).find("twice") != std::string::npos);
    r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", {{"mixamorig:Hips", 3}}}});
    CHECK(!r.ok && error_of(r).find("bone_map") != std::string::npos);
    r = p.execute("import_gltf", {{"path", walk}, {"rig", "B0"}, {"bone_map", map}, {"retarget", false}});
    CHECK(!r.ok && error_of(r).find("not with 'retarget' false") != std::string::npos);
    r = p.execute("import_gltf", {{"path", walk}, {"bone_map", map}});
    CHECK(!r.ok && error_of(r).find("go with 'rig'") != std::string::npos);
}

void test_same_rig_stays_exact() {
    std::printf("  the file's own skeleton is not retargeted unless asked, and retargeting it changes nothing\n");
    const std::string walk = (folder() / "walk.glb").string();
    CommandProcessor file;
    run(file, "import_gltf", {{"path", walk}});
    for (const bool force : {false, true}) {
        CommandProcessor p;
        run(p, "import_gltf", {{"path", walk}, {"animation", "none"}});
        json args = {{"path", walk}, {"rig", "mixamorig:Hips"}};
        if (force) args["retarget"] = true;
        const CommandResult r = run(p, "import_gltf", args);
        CHECK(r.data.contains("retargeted") == force);
        for (const float t : {0.0f, 0.5f, 1.0f}) {
            for (const char* bone : {"mixamorig:LeftForeArm", "mixamorig:LeftLeg", "mixamorig:Head", "mixamorig:RightToeBase"}) {
                CHECK(near(head_at(p.scene(), bone, t), head_at(file.scene(), bone, t)));
            }
        }
    }
}

}  // namespace

void run_phase53_tests() {
    test_kaykit_and_unity();
    test_bone_map();
    test_same_rig_stays_exact();
}
