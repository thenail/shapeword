// Phase 25 (test drive 7, watching the AI build): set_time reaches the watch window, a single
// 'name' is taken where a command wants 'names', and overlapping copies of one shape get advice
// that fits scattered copies.

#include <cmath>
#include <filesystem>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/scene_check.hpp"

using namespace shapeword;

namespace {

void test_set_time_is_a_change() {
    test::context = "set_time raises the revision";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Ball"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Ball"}, {"time", 0}, {"location", {0, 0, 0}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Ball"}, {"time", 1}, {"location", {0, 0, 2}}}).ok);
    CHECK(p.execute("save_scene", {{"path", (std::filesystem::temp_directory_path() / "shapeword_phase25.shapeword").string()}, {"overwrite", true}}).ok);
    const std::uint64_t before = p.revision();
    const std::size_t depth = p.undo_depth();
    CHECK(!p.unsaved_changes());
    const CommandResult r = p.execute("set_time", {{"time", 0.5}});
    CHECK(r.ok && r.data["revision"].get<std::uint64_t>() == before + 1);
    CHECK(p.revision() == before + 1 && p.undo_depth() == depth);  // still not an undo step
    CHECK(p.unsaved_changes());                                    // the time is saved with the scene
    // Undo and redo still count once each; a failed one not at all.
    CHECK(p.execute("undo").ok && p.revision() == before + 2);
    CHECK(p.execute("redo").ok && p.revision() == before + 3);
    CHECK(!p.execute("redo").ok && p.revision() == before + 3);
    // Reading does not change it.
    CHECK(p.execute("get_scene").ok && p.revision() == before + 3);
}

void test_name_for_names() {
    test::context = "'name' where 'names' is wanted";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 4}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {0, 0, 3}}}).ok);
    CHECK(p.execute("set_material", {{"name", "Box"}, {"color", "#ff0000"}}).ok);
    CHECK(p.scene().find_by_name("Box")->material.base_color.r > 0.9f);
    const CommandResult placed = p.execute("place_on", {{"name", "Box"}, {"onto", "Floor"}});
    CHECK(placed.ok);
    CHECK(std::abs(p.scene().find_by_name("Box")->transform.translation.z - 1.0f) < 0.01f);
    // Commands that take 'name' are untouched, and both together are still an error.
    CHECK(p.execute("set_transform", {{"name", "Box"}, {"location", {1, 0, 1}}}).ok);
    const CommandResult both = p.execute("set_material", {{"name", "Box"}, {"names", {"Box"}}, {"color", "#00ff00"}});
    CHECK(!both.ok);
    CHECK(!p.execute("set_material", {{"name", 3}, {"color", "#00ff00"}}).ok);
}

void test_overlapping_copies_advice() {
    test::context = "overlapping copies of one shape";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Crate"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("duplicate_object", {{"name", "Crate"}, {"new_name", "Crate copy"}}).ok);
    CHECK(p.execute("set_transform", {{"name", "Crate copy"}, {"location", {1, 0.5, 1}}}).ok);
    bool found = false;
    for (const ops::SceneIssue& issue : ops::check_scene(p.scene()).issues) {
        if (issue.kind != "coplanar_faces") continue;
        found = true;
        CHECK(issue.message.find("copies of one shape") != std::string::npos);
        CHECK(issue.message.find("min_distance") != std::string::npos);
    }
    CHECK(found);
}

}  // namespace

void run_phase25_tests() {
    test_set_time_is_a_change();
    test_name_for_names();
    test_overlapping_copies_advice();
}
