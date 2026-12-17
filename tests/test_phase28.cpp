// Phase 28: paths and tracking. Objects and cameras that follow a curve, and objects that keep
// facing another one.

#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/path.hpp"
#include "shapeword/io/gltf.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// Where an object's own axis points in the world, at `time`.
glm::vec3 world_axis(const Scene& scene, const std::string& name, float time, const glm::vec3& axis) {
    const Scene pose = posed(scene, time);
    const Object* o = pose.find_by_name(name);
    return glm::normalize(glm::mat3(pose.world_matrix(*o)) * axis);
}

glm::vec3 world_location(const Scene& scene, const std::string& name, float time) {
    const Scene pose = posed(scene, time);
    return glm::vec3(pose.world_matrix(*pose.find_by_name(name))[3]);
}

void test_path_curve() {
    test::context = "path curve";
    const PathCurve line({{0, 0, 0}, {4, 0, 0}, {10, 0, 0}}, false, false);
    CHECK(test::approx(line.length(), 10.0f));
    CHECK(test::approx(line.point_at(5.0f), glm::vec3(5, 0, 0)));
    CHECK(test::approx(line.point_at(-1.0f), glm::vec3(0, 0, 0)) && test::approx(line.point_at(20.0f), glm::vec3(10, 0, 0)));
    CHECK(test::approx(line.direction_at(2.0f), glm::vec3(1, 0, 0)));
    // A smooth closed square is near a circle of radius about 1, and comes back to its start.
    const PathCurve loop({{1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}}, true, true);
    CHECK(loop.length() > 5.7f && loop.length() < 6.6f);
    CHECK(test::approx(loop.point_at(0.0f), glm::vec3(1, 0, 0)) && test::approx(loop.point_at(loop.length()), glm::vec3(1, 0, 0), 1e-3f));
    CHECK(std::abs(loop.direction_at(0.0f).y) > 0.99f);  // heading round, at the start too

    // Aiming: each facing axis ends up along the direction, upright.
    for (Facing f : {Facing::PosX, Facing::NegX, Facing::PosY, Facing::NegY, Facing::PosZ, Facing::NegZ}) {
        const glm::vec3 d = glm::normalize(glm::vec3(1, 2, 0.5f));
        const glm::mat3 r = aim_basis(d, f);
        CHECK(test::approx(r * axis_of(f), d, 1e-4f));
        const glm::vec3 up = (f == Facing::PosZ || f == Facing::NegZ) ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
        CHECK((r * up).z > 0.8f);
        CHECK(std::abs(glm::determinant(r) - 1.0f) < 1e-4f);
    }
    CHECK(test::approx(aim_rotation({0, 0, -1}, Facing::NegZ), glm::vec3(0.0f), 1e-3f));  // a camera looking down
    CHECK(test::approx(aim_rotation({0, -1, 0}, Facing::NegY), glm::vec3(0.0f), 1e-3f));  // already facing -y
}

void test_follow_path() {
    test::context = "follow_path";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Car"}, {"scale", {2, 1, 0.5}}}).ok);
    CommandResult r = p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {10, 0, 0}}}, {"start", 1}, {"end", 3}, {"timing", "linear"}});
    CHECK(r.ok && test::approx(r.data["length"].get<float>(), 10.0f) && test::approx(r.data["average_speed"].get<float>(), 5.0f));
    CHECK(r.ok && test::approx(r.data["animation_end"].get<float>(), 3.0f));
    const Scene& s = p.scene();
    CHECK(test::approx(world_location(s, "Car", 0.0f), glm::vec3(0, 0, 0)));  // waits at the start
    CHECK(test::approx(world_location(s, "Car", 2.0f), glm::vec3(5, 0, 0), 1e-3f));
    CHECK(test::approx(world_location(s, "Car", 9.0f), glm::vec3(10, 0, 0)));  // stays at the end
    // A mesh's front is -y: it now points along +x, and its top stays up. Its own scale stays.
    CHECK(test::approx(world_axis(s, "Car", 2.0f, {0, -1, 0}), glm::vec3(1, 0, 0), 1e-4f));
    CHECK(test::approx(world_axis(s, "Car", 2.0f, {0, 0, 1}), glm::vec3(0, 0, 1), 1e-4f));
    CHECK(test::approx(posed(s, 2.0f).find_by_name("Car")->transform.scale, glm::vec3(2, 1, 0.5f)));
    // Smooth timing starts slower than linear.
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {10, 0, 0}}}, {"start", 1}, {"end", 3}}).ok);
    CHECK(world_location(p.scene(), "Car", 1.5f).x < 2.0f && test::approx(world_location(p.scene(), "Car", 2.0f), glm::vec3(5, 0, 0), 1e-3f));
    // A model built facing +x.
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {0, 10, 0}}}, {"facing", "x"}}).ok);
    CHECK(test::approx(world_axis(p.scene(), "Car", 2.0f, {1, 0, 0}), glm::vec3(0, 1, 0), 1e-4f));
    // Climbing: its front tilts up along the slope, its sides stay level.
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {10, 0, 10}}}, {"facing", "-y"}}).ok);
    CHECK(test::approx(world_axis(p.scene(), "Car", 2.0f, {0, -1, 0}), glm::normalize(glm::vec3(1, 0, 1)), 1e-4f));
    CHECK(std::abs(world_axis(p.scene(), "Car", 2.0f, {1, 0, 0}).z) < 1e-4f);
    // orient false keeps its own rotation.
    CHECK(p.execute("set_transform", {{"name", "Car"}, {"rotation", {0, 0, 30}}}).ok);
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {0, 10, 0}}}, {"orient", false}}).ok);
    CHECK(test::approx(posed(p.scene(), 2.5f).find_by_name("Car")->transform.rotation, glm::vec3(0, 0, 30), 1e-3f));

    // A camera making laps round a point, facing (-z) the way it goes; a lap is linear by default.
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 2}}}).ok);
    r = p.execute("follow_path", {{"name", "Cam"}, {"points", {{5, 0, 2}, {0, 5, 2}, {-5, 0, 2}, {0, -5, 2}}}, {"closed", true}, {"end", 8}});
    CHECK(r.ok);
    const glm::vec3 quarter = world_location(p.scene(), "Cam", 2.0f);
    CHECK(test::approx(quarter, glm::vec3(0, 5, 2), 0.05f));
    CHECK(test::approx(world_axis(p.scene(), "Cam", 2.0f, {0, 0, -1}), glm::vec3(-1, 0, 0), 0.01f));
    CHECK(test::approx(world_axis(p.scene(), "Cam", 2.0f, {0, 1, 0}), glm::vec3(0, 0, 1), 0.01f));
    CHECK(test::approx(world_location(p.scene(), "Cam", 8.0f), glm::vec3(5, 0, 2), 1e-3f));

    // On a parent: the path is in the parent's space.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Train"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Base"}, {"location", {0, 0, 10}}, {"rotation", {0, 0, 90}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Train"}}, {"parent", "Base"}, {"keep_transform", false}}).ok);
    CHECK(p.execute("follow_path", {{"name", "Train"}, {"points", {{0, 0, 0}, {4, 0, 0}}}, {"timing", "linear"}, {"end", 4}}).ok);
    CHECK(test::approx(world_location(p.scene(), "Train", 2.0f), glm::vec3(0, 2, 10), 1e-3f));
    CHECK(test::approx(world_axis(p.scene(), "Train", 2.0f, {0, -1, 0}), glm::vec3(0, 1, 0), 1e-4f));

    // Location keys give way to the path; it says so. Removing the path brings them back.
    CHECK(p.execute("set_keyframe", {{"name", "Car"}, {"time", 0}, {"location", {7, 7, 7}}}).ok);
    r = p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {1, 0, 0}}}});
    CHECK(r.ok && r.data.contains("notes"));
    CHECK(test::approx(world_location(p.scene(), "Car", 0.0f), glm::vec3(0, 0, 0)));
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"remove", true}}).ok);
    CHECK(test::approx(world_location(p.scene(), "Car", 0.0f), glm::vec3(7, 7, 7)));

    // Mistakes.
    CHECK(!p.execute("follow_path", {{"name", "Car"}, {"remove", true}}).ok);  // no path now
    CHECK(!p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}}}}).ok);
    CHECK(!p.execute("follow_path", {{"name", "Car"}, {"points", {{1, 1, 1}, {1, 1, 1}}}}).ok);
    CHECK(!p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {1, 0, 0}}}, {"start", 3}, {"end", 2}}).ok);
    CHECK(!p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {1, 0, 0}}}, {"facing", "up"}}).ok);
    CHECK(!p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {1, 0, 0}}}, {"timing", "fast"}}).ok);
    CHECK(!p.execute("follow_path", {{"name", "Nope"}, {"points", {{0, 0, 0}, {1, 0, 0}}}}).ok);
    // Undo takes the path away again.
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {1, 0, 0}}}}).ok);
    CHECK(p.execute("undo").ok && !p.scene().find_by_name("Car")->animation.has_path());
}

void test_track_object() {
    test::context = "track_object";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Car"}, {"location", {0, 0, 0.5}}, {"scale", {0.5, 0.5, 0.5}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Car"}, {"time", 0}, {"location", {-10, 0, 0.5}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Car"}, {"time", 4}, {"location", {10, 0, 0.5}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -10, 3}}}).ok);
    CHECK(p.execute("create_light", {{"type", "spot"}, {"name", "Spot"}, {"location", {0, 0, 8}}}).ok);
    CommandResult r = p.execute("track_object", {{"names", {"Cam", "Spot"}}, {"target", "Car"}});
    CHECK(r.ok && r.data["tracking"].size() == 2 && r.data["tracking"][0]["facing"] == "-z");
    for (float t : {0.0f, 1.0f, 2.0f, 3.5f}) {
        const glm::vec3 car = world_location(p.scene(), "Car", t);
        for (const char* who : {"Cam", "Spot"}) {
            const glm::vec3 to = glm::normalize(car - world_location(p.scene(), who, t));
            CHECK(test::approx(world_axis(p.scene(), who, t, {0, 0, -1}), to, 1e-4f));
        }
        CHECK(world_axis(p.scene(), "Cam", t, {0, 1, 0}).z > 0.9f);  // upright
    }
    // Straight down: the spot points down at the car beneath it.
    CHECK(p.execute("set_keyframe", {{"name", "Spot"}, {"time", 0}, {"location", {-10, 0, 8}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Spot"}, {"time", 4}, {"location", {10, 0, 8}}}).ok);
    CHECK(test::approx(world_axis(p.scene(), "Spot", 2.0f, {0, 0, -1}), glm::vec3(0, 0, -1), 1e-4f));

    // A camera riding along a path while it watches: the two together.
    CHECK(p.execute("follow_path", {{"name", "Cam"}, {"points", {{0, -10, 3}, {10, -10, 6}}}, {"end", 4}}).ok);
    {
        const glm::vec3 car = world_location(p.scene(), "Car", 3.0f);
        const glm::vec3 cam = world_location(p.scene(), "Cam", 3.0f);
        CHECK(cam.x > 5.0f);
        CHECK(test::approx(world_axis(p.scene(), "Cam", 3.0f, {0, 0, -1}), glm::normalize(car - cam), 1e-4f));
    }

    // A tracker on a turned, moving parent still looks at the target in the world.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Tower"}, {"location", {5, 5, 0}}, {"rotation", {0, 0, 40}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Turret"}, {"location", {0, 0, 1.5}}, {"scale", {0.3, 0.3, 0.3}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Turret"}}, {"parent", "Tower"}, {"keep_transform", false}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Tower"}, {"time", 0}, {"rotation", {0, 0, 0}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Tower"}, {"time", 4}, {"rotation", {0, 0, 180}}}).ok);
    CHECK(p.execute("track_object", {{"names", {"Turret"}}, {"target", "Car"}, {"facing", "x"}}).ok);
    for (float t : {0.5f, 2.0f, 3.0f}) {
        const glm::vec3 to = glm::normalize(world_location(p.scene(), "Car", t) - world_location(p.scene(), "Turret", t));
        CHECK(test::approx(world_axis(p.scene(), "Turret", t, {1, 0, 0}), to, 1e-3f));
    }
    // Watching another tracker's child settles too: a second turret aims at the first.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Watcher"}, {"location", {-5, 8, 2}}, {"scale", {0.2, 0.2, 0.2}}}).ok);
    CHECK(p.execute("track_object", {{"names", {"Watcher"}}, {"target", "Turret"}}).ok);
    {
        const glm::vec3 to = glm::normalize(world_location(p.scene(), "Turret", 2.0f) - world_location(p.scene(), "Watcher", 2.0f));
        CHECK(test::approx(world_axis(p.scene(), "Watcher", 2.0f, {0, -1, 0}), to, 1e-3f));
    }

    // get_scene shows it; the scene's animation end includes the path.
    r = p.execute("get_scene");
    CHECK(r.ok);
    if (r.ok) {
        for (const json& o : r.data["objects"]) {
            if (o["name"] == "Cam") {
                CHECK(o["animation"]["track"] == "Car" && o["animation"]["facing"] == "-z");
                CHECK(o["animation"]["path"]["points"].size() == 2 && o["animation"]["path"]["timing"] == "smooth");
            }
        }
    }

    // Mistakes, and stopping.
    CHECK(!p.execute("track_object", {{"names", {"Car"}}, {"target", "Car"}}).ok);
    CHECK(!p.execute("track_object", {{"names", {"Car"}}, {"target", "Nope"}}).ok);
    CHECK(!p.execute("track_object", {{"names", {"Car"}}}).ok);
    CHECK(!p.execute("track_object", {{"names", {"Car"}}, {"stop", true}}).ok);  // it tracks nothing
    CHECK(p.execute("track_object", {{"names", {"Spot"}}, {"stop", true}}).ok);
    CHECK(p.scene().find_by_name("Spot")->animation.track == 0);

    // A deleted target is simply no longer looked at.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Gone"}, {"location", {0, 9, 0}}}).ok);
    CHECK(p.execute("track_object", {{"names", {"Spot"}}, {"target", "Gone"}}).ok);
    CHECK(p.execute("delete_objects", {{"names", {"Gone"}}}).ok);
    CHECK(test::approx(posed(p.scene(), 1.0f).find_by_name("Spot")->transform.rotation, glm::vec3(0.0f), 1e-3f));
    CHECK(p.execute("get_scene").ok);
}

// The JSON chunk of a .glb file.
json glb_json(const std::vector<std::uint8_t>& glb) {
    std::uint32_t length = 0;
    std::memcpy(&length, glb.data() + 12, 4);
    return json::parse(std::string(reinterpret_cast<const char*>(glb.data()) + 20, length));
}

void test_save_and_export() {
    test::context = "paths and tracking in files";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase28";
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Car"}}).ok);
    CHECK(p.execute("follow_path", {{"name", "Car"}, {"points", {{0, 0, 0}, {5, 5, 0}, {10, 0, 0}}}, {"closed", true}, {"start", 1}, {"end", 3},
                                    {"timing", "smooth"}, {"facing", "x"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -10, 3}}}).ok);
    CHECK(p.execute("track_object", {{"names", {"Cam"}}, {"target", "Car"}}).ok);
    CHECK(p.execute("save_scene", {{"path", "paths.shapeword"}, {"overwrite", true}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "paths.shapeword"}}).ok);
    const Object* car = q.scene().find_by_name("Car");
    const Object* cam = q.scene().find_by_name("Cam");
    CHECK(car && car->animation.path.points.size() == 3 && car->animation.path.closed && car->animation.path.ease &&
          test::approx(car->animation.path.start, 1.0f) && test::approx(car->animation.path.end, 3.0f) &&
          car->animation.facing_set && car->animation.facing == Facing::PosX);
    CHECK(car && cam && cam->animation.track == car->id && !cam->animation.facing_set);
    CHECK(test::approx(world_axis(q.scene(), "Cam", 2.0f, {0, 0, -1}), world_axis(p.scene(), "Cam", 2.0f, {0, 0, -1}), 1e-4f));

    // glTF: both are sampled 30 times a second over the whole animation.
    const json gltf = glb_json(io::export_glb(p.scene()));
    CHECK(gltf.contains("animations") && gltf["animations"][0]["channels"].size() == 4);
    if (gltf.contains("animations")) {
        const int input = gltf["animations"][0]["samplers"][0]["input"].get<int>();
        CHECK(gltf["accessors"][input]["count"].get<int>() == 91);  // 0 to 3 s
        CHECK(test::approx(gltf["accessors"][input]["max"][0].get<float>(), 3.0f));
    }
    std::filesystem::remove_all(dir);
}

}  // namespace

void run_phase28_tests() {
    test_path_curve();
    test_follow_path();
    test_track_object();
    test_save_and_export();
}
