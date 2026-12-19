// Phase 34: animation clips: named pieces of animation, played, looped, sequenced and blended on the
// timeline, kept in scene files and glTF, and walks paced to the path their character follows.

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
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-3f) {
    return glm::length(a - b) <= tolerance;
}

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p34";
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

glm::vec3 where(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    return glm::vec3(pose.world_matrix(*pose.find_by_name(name))[3]);
}

glm::vec3 turned(const Scene& scene, const char* name, float time) {
    return posed_transform(scene, *scene.find_by_name(name), time).rotation;
}

bool has_warning(const CommandResult& r, const char* text) {
    if (!r.data.contains("warnings")) return false;
    for (const json& w : r.data["warnings"]) {
        if (w.get<std::string>().find(text) != std::string::npos) return true;
    }
    return false;
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
}

// A box that slides 1 m along X in a second and a lid that turns 90 degrees in that second, made into
// the clip "Slide"; and "Back", the lid turning back.
void slide_scene(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.5}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Lid"}, {"size", 0.5}, {"location", {0, 2, 0}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {0, 0, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 1}, {"location", {1, 0, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Lid"}, {"time", 0}, {"rotation", {0, 0, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Lid"}, {"time", 1}, {"rotation", {0, 0, 90}}, {"interpolation", "linear"}}).ok);
    const CommandResult r = p.execute("create_clip", {{"name", "Slide"}});
    print_failure(r);
    CHECK(r.ok && r.data["clip"]["length"] == 1.0 && r.data["clip"]["objects"] == 2);
    CHECK(p.scene().find_by_name("Box")->animation.location.empty() && p.scene().find_by_name("Lid")->animation.rotation.empty());
    CHECK(p.execute("set_keyframe", {{"name", "Lid"}, {"time", 0}, {"rotation", {0, 0, 90}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Lid"}, {"time", 1}, {"rotation", {0, 0, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("create_clip", {{"name", "Back"}}).ok);
    CHECK(p.scene().clips().size() == 2);
}

void test_loops_and_sequences() {
    test::context = "loops and sequences";
    CommandProcessor p;
    slide_scene(p);

    // Three times through: the box keeps going, the lid starts over each time.
    CommandResult r = p.execute("play_clip", {{"clip", "Slide"}, {"repeat", 3}});
    print_failure(r);
    CHECK(r.ok && r.data["played"]["end"] == 3.0 && r.data["played"]["objects"] == 2 && r.data["animation_end"] == 3.0);
    CHECK(near(where(p.scene(), "Box", 0.0f), {0, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 2.5f), {2.5f, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 3.0f), {3, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 9.0f), {3, 0, 0}));  // holds the end
    CHECK(std::abs(turned(p.scene(), "Lid", 2.5f).z - 45.0f) < 0.01f);

    // Again, after the first: starts where it ended and carries on from where the box got to,
    // fading in over 0.3 s.
    r = p.execute("play_clip", {{"clip", "Slide"}});
    CHECK(r.ok && r.data["played"]["start"] == 3.0 && std::abs(r.data["played"]["blend"].get<float>() - 0.3f) < 1e-4f);
    CHECK(r.data["timeline"].size() == 2);
    CHECK(near(where(p.scene(), "Box", 3.5f), {3.5f, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 3.15f), {3.15f, 0, 0}));  // halfway into the blend: the first keeps sliding meanwhile
    CHECK(near(where(p.scene(), "Box", 4.0f), {4, 0, 0}));

    // The lid turns back, blending over half a second from where Slide left it.
    r = p.execute("play_clip", {{"clip", "Back"}, {"start", 4}, {"blend", 0.5}});
    CHECK(r.ok);
    CHECK(std::abs(turned(p.scene(), "Lid", 4.0f).z - 90.0f) < 0.01f);
    CHECK(std::abs(turned(p.scene(), "Lid", 4.25f).z - 78.75f) < 0.1f);  // halfway from Slide's 90 to Back's 67.5
    CHECK(std::abs(turned(p.scene(), "Lid", 5.0f).z) < 0.01f);
    CHECK(near(where(p.scene(), "Box", 4.5f), {4, 0, 0}));  // Back does not move the box

    // Clearing the plays of one clip, then all of them.
    r = p.execute("play_clip", {{"clip", "Back"}, {"clear", true}});
    CHECK(r.ok && r.data["timeline"].size() == 2);
    r = p.execute("play_clip", {{"clear", true}});
    CHECK(r.ok && r.data["timeline"].empty() && p.scene().find_by_name("Box")->animation.plays.empty());

    // Looping until a time at double speed, from a second in: still before the start.
    r = p.execute("play_clip", {{"clip", "Slide"}, {"start", 1}, {"until", 4}, {"speed", 2}});
    CHECK(r.ok && r.data["played"]["repeat"] == 6.0 && r.data["played"]["end"] == 4.0);
    CHECK(near(where(p.scene(), "Box", 0.5f), {0, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 2.0f), {2, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 2.25f), {2.5f, 0, 0}));
    CHECK(near(where(p.scene(), "Box", 4.0f), {6, 0, 0}));

    // Own keys win, and the result says so.
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {0, 5, 0}}}).ok);
    r = p.execute("play_clip", {{"clip", "Slide"}, {"start", 5}});
    CHECK(r.ok && has_warning(r, "'Box' has keyframes of their own, which override the clip"));
    CHECK(near(where(p.scene(), "Box", 2.0f), {0, 5, 0}));

    // Mistakes.
    r = p.execute("play_clip", {{"clip", "Jump"}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("'Slide', 'Back'") != std::string::npos);
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"repeat", 2}, {"until", 9}}).ok);
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"start", 3}, {"until", 2}}).ok);
    // Times a scene file could not hold are refused here too.
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"start", -1}}).ok);
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"speed", 0.0001}}).ok);
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"blend", 5000}}).ok);
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"start", 3}, {"until", 3.0000001}}).ok);
    CHECK(!p.execute("create_clip", {{"name", "Early"}, {"names", {"Box"}}, {"start", -1e9}}).ok);
    CHECK(!p.execute("create_clip", {{"name", "Late"}, {"names", {"Box"}}, {"end", 5000}}).ok);
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"pace_path", true}}).ok);  // it does not walk
    CHECK(!p.execute("create_clip", {{"name", "Nothing"}, {"names", {"Lid"}}}).ok);  // no keys left
    CHECK(!p.execute("play_clip", {{"clip", "Slide"}, {"start", 3599}, {"repeat", 5}}).ok);

    // Deleting a clip takes its plays with it.
    r = p.execute("create_clip", {{"name", "Slide"}, {"delete", true}});
    CHECK(r.ok && r.data["clips"].size() == 1 && p.scene().find_by_name("Lid")->animation.plays.empty());
    CHECK(!p.execute("create_clip", {{"name", "Slide"}, {"delete", true}}).ok);
}

void test_keep_and_range() {
    test::context = "clip range";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    for (int i = 0; i <= 4; ++i) {
        CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", i}, {"location", {i, 0, 0}}, {"interpolation", "linear"}}).ok);
    }
    // Seconds 1.5 to 3 of the keys, left on the box too; the clip starts at the box's place at 1.5 s.
    const CommandResult r = p.execute("create_clip", {{"name", "Middle"}, {"start", 1.5}, {"end", 3}, {"keep_keys", true}});
    CHECK(r.ok && std::abs(r.data["clip"]["length"].get<float>() - 1.5f) < 1e-4f && !r.data.contains("note"));
    CHECK(p.scene().find_by_name("Box")->animation.location.size() == 5);
    const Clip& clip = *p.scene().find_clip("Middle");
    const ClipTrack& track = *clip.tracks.begin()->second;
    CHECK(track.location.size() == 3 && near(track.location.front().value, {1.5f, 0, 0}) && near(track.location.back().value, {3, 0, 0}));
    CHECK(!p.execute("create_clip", {{"name", "Bad"}, {"start", 3}, {"end", 2}}).ok);
    // A name in use gets a suffix.
    const CommandResult again = p.execute("create_clip", {{"name", "Middle"}, {"keep_keys", true}});
    CHECK(again.ok && again.data["clip"]["name"] == "Middle.001");
}

void test_files() {
    test::context = "clips in files";
    CommandProcessor p;
    slide_scene(p);
    CHECK(p.execute("play_clip", {{"clip", "Slide"}, {"repeat", 2}}).ok);
    CHECK(p.execute("play_clip", {{"clip", "Back"}, {"speed", 1.5}, {"blend", 0.25}}).ok);
    CHECK(p.execute("play_clip", {{"clip", "Slide"}, {"start", 3}}).ok);
    const std::vector<float> times = {0.0f, 0.7f, 1.6f, 2.1f, 2.4f, 3.2f, 3.9f, 5.0f};

    // Saved and opened.
    Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    ops::evaluate_modifiers(reopened);
    CHECK(reopened.clips().size() == 2 && reopened.find_by_name("Box")->animation.plays.size() == 2);
    for (const float t : times) {
        CHECK(near(where(reopened, "Box", t), where(p.scene(), "Box", t), 1e-5f));
        CHECK(near(turned(reopened, "Lid", t), turned(p.scene(), "Lid", t), 1e-3f));
    }
    // A copy of an object that plays a clip saves and opens (the clip does not move the copy).
    {
        CommandProcessor c;
        slide_scene(c);
        CHECK(c.execute("play_clip", {{"clip", "Slide"}}).ok);
        CHECK(c.execute("duplicate_object", {{"name", "Box"}, {"new_name", "Copy"}}).ok);
        bool opened = true;
        try {
            (void)io::load_scene(io::save_scene(c.scene(), "test"));
        } catch (const std::exception&) {
            opened = false;
        }
        CHECK(opened);
        CHECK(!c.execute("set_transform", {{"name", "Copy"}, {"rotation", {0, -1e308, 0}}}).ok);  // no float holds it
    }
    // The live window plays them too.
    io::LiveSceneWriter writer;
    io::LiveSceneReader reader;
    const Scene live = reader.read(writer.write(p.scene())).scene;
    for (const float t : times) {
        CHECK(near(where(live, "Box", t), where(p.scene(), "Box", t), 1e-5f));
        CHECK(near(turned(live, "Lid", t), turned(p.scene(), "Lid", t), 1e-3f));
    }

    // glTF: the timeline is the first animation and each clip a named one after it; importing it
    // brings all of them back as clips and plays the timeline.
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    write(work_folder() / "clips.glb", glb);
    CommandProcessor q;
    q.set_export_directory(work_folder());
    const CommandResult r = q.execute("import_gltf", {{"path", "clips.glb"}});
    print_failure(r);
    CHECK(r.ok && r.data["clips"].size() == 3 && r.data["playing"] == "Animation");
    CHECK(q.scene().find_clip("Slide") && q.scene().find_clip("Back"));
    float worst = 0.0f, turn = 0.0f;
    for (const float t : times) {
        worst = std::max(worst, glm::length(where(q.scene(), "Box", t) - where(p.scene(), "Box", t)));
        const glm::vec3 a = turned(q.scene(), "Lid", t), b = turned(p.scene(), "Lid", t);
        turn = std::max(turn, std::abs(std::remainder(a.z - b.z, 360.0f)));
    }
    std::printf("    glTF round trip: within %.2f mm and %.3f degrees\n", worst * 1000.0f, turn);
    CHECK(worst < 2e-3f && turn < 0.1f);
    // The clip itself, played on its own, slides the box a meter in a second.
    CHECK(q.execute("play_clip", {{"clear", true}}).ok);
    CHECK(q.execute("play_clip", {{"clip", "Slide"}}).ok);
    CHECK(near(where(q.scene(), "Box", 1.0f) - where(q.scene(), "Box", 0.0f), {1, 0, 0}, 2e-3f));
}

// Two legs of a thigh and a shin each, stepping in place: a planted leg swings back straight, a
// lifted one forward with the knee bent.
void legs(CommandProcessor& p) {
    CHECK(p.execute("create_bones", {{"bones", {{{"name", "Hips"}, {"head", {0, 0, 1}}, {"tail", {0, 0, 1.2}}},
                                                {{"name", "ThighL"}, {"head", {0.2, 0, 1}}, {"tail", {0.2, 0, 0.5}}, {"parent", "Hips"}},
                                                {{"name", "ShinL"}, {"head", {0.2, 0, 0.5}}, {"tail", {0.2, 0, 0}}, {"parent", "ThighL"}},
                                                {{"name", "ThighR"}, {"head", {-0.2, 0, 1}}, {"tail", {-0.2, 0, 0.5}}, {"parent", "Hips"}},
                                                {{"name", "ShinR"}, {"head", {-0.2, 0, 0.5}}, {"tail", {-0.2, 0, 0}}, {"parent", "ThighR"}}}}})
              .ok);
    const auto key = [&](float t, float thigh_l, float shin_l, float thigh_r, float shin_r) {
        CHECK(p.execute("pose_bones", {{"time", t},
                                       {"interpolation", "linear"},
                                       {"pose", {{"ThighL", {thigh_l, 0, 0}}, {"ShinL", {shin_l, 0, 0}}, {"ThighR", {thigh_r, 0, 0}}, {"ShinR", {shin_r, 0, 0}}}}})
                  .ok);
    };
    key(0.0f, -30, 0, 30, 0);
    key(0.25f, 0, 0, 0, 60);
    key(0.5f, 30, 0, -30, 0);
    key(0.75f, 0, 60, 0, 0);
    key(1.0f, -30, 0, 30, 0);
}

glm::vec3 tip(const Scene& pose, const char* bone) {
    const Object& o = *pose.find_by_name(bone);
    return glm::vec3(pose.world_matrix(o) * glm::vec4(o.bone.tail, 1.0f));
}

// The fastest a planted foot slides over the ground between `from` and `to`.
float worst_slide(const Scene& scene, float from, float to) {
    float worst = 0.0f;
    const float dt = 1.0f / 240.0f;
    for (const char* foot : {"ShinL", "ShinR"}) {
        for (float t = from; t < to; t += dt) {
            const Scene now = posed(scene, t);
            const glm::vec3 here = tip(now, foot);
            if (here.z > 0.005f) continue;  // lifted
            glm::vec3 moved = tip(posed(scene, t + dt), foot) - tip(posed(scene, t - dt), foot);
            moved.z = 0.0f;
            worst = std::max(worst, glm::length(moved) / (2.0f * dt));
        }
    }
    return worst;
}

void test_pace_path() {
    test::context = "pace path";
    CommandProcessor p;
    legs(p);
    CommandResult r = p.execute("create_clip", {{"name", "Walk"}});
    print_failure(r);
    CHECK(r.ok && r.data["clip"]["objects"] == 4 && r.data["clip"].contains("ground_speed"));
    if (!r.ok || !r.data["clip"].contains("ground_speed")) return;
    // A planted foot, a meter below the hip, swings through 60 degrees in half a second.
    const float ground = r.data["clip"]["ground_speed"].get<float>();
    const glm::vec3 heading(r.data["clip"]["heading"][0].get<float>(), r.data["clip"]["heading"][1].get<float>(),
                            r.data["clip"]["heading"][2].get<float>());
    std::printf("    walk cycle: %.3f m/s toward (%.2f, %.2f, %.2f)\n", ground, heading.x, heading.y, heading.z);
    CHECK(std::abs(ground - 2.0944f) < 0.1f && near(heading, {0, -1, 0}, 0.02f));

    // Ten meters in eight seconds, at an even pace, carrying the hips.
    const glm::vec3 end = glm::vec3(0, 0, 1) + 10.0f * heading;
    CHECK(p.execute("follow_path", {{"name", "Hips"}, {"points", {{0, 0, 1}, {end.x, end.y, end.z}}}, {"smooth", false},
                                    {"start", 0}, {"end", 8}, {"timing", "linear"}, {"orient", false}})
              .ok);
    r = p.execute("play_clip", {{"clip", "Walk"}, {"until", 8}});
    CHECK(r.ok);
    const float sliding = worst_slide(p.scene(), 1.0f, 3.0f);
    CHECK(p.execute("play_clip", {{"clear", true}}).ok);
    r = p.execute("play_clip", {{"clip", "Walk"}, {"pace_path", true}});
    print_failure(r);
    CHECK(r.ok && r.data["played"]["start"] == 0.0 && r.data["played"]["end"] == 8.0 && !r.data.contains("warnings"));
    if (!r.ok) return;
    CHECK(std::abs(r.data["played"]["speed"].get<float>() - 1.25f / ground) < 0.01f);
    const float paced = worst_slide(p.scene(), 1.0f, 7.0f);
    std::printf("    feet slide %.3f m/s at the clip's own speed, %.3f m/s paced to the path\n", sliding, paced);
    CHECK(sliding > 0.5f && paced < 0.08f);

    // An eased path: still paced, with a warning about the ends.
    CHECK(p.execute("follow_path", {{"name", "Hips"}, {"points", {{0, 0, 1}, {end.x, end.y, end.z}}}, {"smooth", false},
                                    {"start", 0}, {"end", 8}, {"orient", false}})
              .ok);
    CHECK(p.execute("play_clip", {{"clear", true}}).ok);
    r = p.execute("play_clip", {{"clip", "Walk"}, {"pace_path", true}});
    CHECK(r.ok && has_warning(r, "slide a little"));

    // Without a path there is nothing to pace to.
    CHECK(p.execute("follow_path", {{"name", "Hips"}, {"remove", true}}).ok);
    r = p.execute("play_clip", {{"clip", "Walk"}, {"pace_path", true}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("follow_path") != std::string::npos);
}

}  // namespace

void run_phase34_tests() {
    test_loops_and_sequences();
    test_keep_and_range();
    test_files();
    test_pace_path();
}
