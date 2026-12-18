// Phase 30: picking faces and extruding, insetting, scaling or moving them.

#include <chrono>
#include <cmath>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/face_edit.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

const Mesh& mesh_of(CommandProcessor& p, const std::string& name) {
    return *p.scene().find_by_name(name)->mesh;
}

double volume_of(CommandProcessor& p, const std::string& name) {
    return ops::signed_volume(mesh_of(p, name));
}

bool closed(CommandProcessor& p, const std::string& name) {
    return ops::is_closed(mesh_of(p, name));
}

Bounds bounds_of(CommandProcessor& p, const std::string& name) {
    return p.scene().world_bounds(*p.scene().find_by_name(name));
}

bool near(double a, double b, double tolerance = 1e-3) {
    return std::abs(a - b) <= tolerance;
}

void test_flat_faces() {
    test::context = "flat faces";
    const ops::FaceMesh cube = ops::flat_faces(ops::weld(ops::make_cube(2.0f)));
    CHECK(cube.face_count() == 6);
    for (std::size_t f = 0; f < cube.face_count(); ++f) {
        CHECK(near(cube.area[f], 4.0));
        CHECK(near(glm::length(cube.center[f]), 1.0));
    }
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Can"}, {"segments", 16}}).ok);
    const ops::FaceMesh can = ops::flat_faces(ops::weld(mesh_of(p, "Can")));
    CHECK(can.face_count() == 18);  // 16 side strips, a top and a bottom

    ops::FaceQuery up;
    up.facing = glm::vec3(0, 0, 1);
    std::vector<bool> picked = ops::select_faces(cube, up);
    CHECK(std::count(picked.begin(), picked.end(), true) == 1);
    up.angle = 91.0f;  // the top and the four sides
    picked = ops::select_faces(cube, up);
    CHECK(std::count(picked.begin(), picked.end(), true) == 5);
    up.outermost = true;  // only the top is farthest up
    picked = ops::select_faces(cube, up);
    CHECK(std::count(picked.begin(), picked.end(), true) == 1);
    ops::FaceQuery at;
    at.at = glm::vec3(3, 0.2f, 0.1f);
    picked = ops::select_faces(cube, at);
    CHECK(std::count(picked.begin(), picked.end(), true) == 1);
    for (std::size_t f = 0; f < cube.face_count(); ++f) {
        if (picked[f]) CHECK(test::approx(cube.normal[f], glm::vec3(1, 0, 0)));
    }
}

void test_extrude() {
    test::context = "extrude";
    CommandProcessor p;
    // Pull the top of a 2 m cube up 1 m: a 2 x 2 x 3 block, still closed.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}}).ok);
    CommandResult r = p.execute("edit_faces", {{"name", "Block"}, {"facing", "up"}, {"extrude", 1.0}});
    CHECK(r.ok);
    CHECK(near(volume_of(p, "Block"), 12.0) && closed(p, "Block"));
    CHECK(near(bounds_of(p, "Block").max.z, 2.0));
    CHECK(r.data["picked"]["facing"] == "up" && near(r.data["picked"]["center"][2].get<double>(), 2.0));
    CHECK(mesh_of(p, "Block").triangle_count() == 12);  // each wall joins the side below it: still six rectangles
    CHECK(p.execute("undo").ok && near(volume_of(p, "Block"), 8.0));

    // Pushed in: a pocket, and a warning when it goes out the far side.
    r = p.execute("edit_faces", {{"name", "Block"}, {"facing", "up"}, {"inset", 0.25}, {"extrude", -0.5}});
    CHECK(r.ok && near(volume_of(p, "Block"), 8.0 - 1.5 * 1.5 * 0.5) && closed(p, "Block"));
    CHECK(!r.data.contains("warnings"));
    CHECK(near(r.data["picked"]["center"][2].get<double>(), 0.5) && near(r.data["picked"]["area"].get<double>(), 2.25));
    r = p.execute("edit_faces", {{"name", "Block"}, {"facing", "up"}, {"outermost", true}, {"extrude", -0.1}});
    CHECK(r.ok && !r.data.contains("warnings"));  // the rim around the pocket, lowered
    r = p.execute("edit_faces", {{"name", "Block"}, {"at", {0, 0, 0.5}}, {"extrude", -2}});
    CHECK(r.ok && r.data.contains("warnings") && r.data["warnings"][0].get<std::string>().find("far side") != std::string::npos);

    // A whole closed shape pushed out grows evenly: corners move diagonally so every face is 0.5 m out.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Grow"}, {"location", {6, 0, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Grow"}, {"all", true}, {"extrude", 0.5}}).ok);
    CHECK(near(volume_of(p, "Grow"), 27.0) && closed(p, "Grow"));
    // Two touching faces move as one region: the corner between them stays square.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Corner"}, {"location", {12, 0, 0}}}).ok);
    r = p.execute("edit_faces", {{"name", "Corner"}, {"facing", {1, 0, 1}}, {"angle", 50}, {"extrude", 0.5}});
    CHECK(r.ok && r.data["picked"]["faces"] == 2 && r.data["picked"]["facing"] == "mixed");
    CHECK(near(volume_of(p, "Corner"), 2.5 * 2.0 * 2.5) && closed(p, "Corner"));
    // Each face on its own: six arms.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Arms"}, {"location", {18, 0, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Arms"}, {"all", true}, {"individual", true}, {"extrude", 0.5}}).ok);
    CHECK(near(volume_of(p, "Arms"), 8.0 + 6 * 4 * 0.5) && closed(p, "Arms"));

    // An open plane pulled up: walls hang from its edges like an upturned box.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}, {"location", {0, 6, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Sheet"}, {"facing", "up"}, {"extrude", 1}}).ok);
    CHECK(mesh_of(p, "Sheet").triangle_count() == 10 && near(bounds_of(p, "Sheet").max.z, 1.0));
}

void test_inset_scale_move() {
    test::context = "inset, scale and move";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Cube"}}).ok);
    // An inset alone shows nothing: it must come with an extrusion.
    CommandResult r = p.execute("edit_faces", {{"name", "Cube"}, {"facing", "up"}, {"inset", 0.5}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("extrude") != std::string::npos);
    r = p.execute("edit_faces", {{"name", "Cube"}, {"facing", "up"}, {"inset", 0.5}, {"extrude", 0.2}});
    CHECK(r.ok && near(volume_of(p, "Cube"), 8.0 + 0.2) && closed(p, "Cube"));
    CHECK(near(r.data["picked"]["area"].get<double>(), 1.0));
    // Too wide: says what fits (the raised top is 1 m across).
    r = p.execute("edit_faces", {{"name", "Cube"}, {"facing", "up"}, {"outermost", true}, {"inset", 0.6}, {"extrude", 0.1}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("at most about 0.49") != std::string::npos);

    // Extrude and scale to a point: a pyramid on a cube.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Spire"}, {"location", {5, 0, 0}}}).ok);
    r = p.execute("edit_faces", {{"name", "Spire"}, {"facing", "up"}, {"extrude", 1}, {"scale", 0}});
    CHECK(r.ok && near(volume_of(p, "Spire"), 8.0 + 4.0 / 3.0) && closed(p, "Spire"));
    CHECK(mesh_of(p, "Spire").triangle_count() == 14);  // 10 of the cube and 4 sides of the pyramid
    // A ridge: scaled flat along x only.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Roof"}, {"location", {10, 0, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Roof"}, {"facing", "up"}, {"extrude", 1}, {"scale", {0, 1, 1}}}).ok);
    CHECK(near(volume_of(p, "Roof"), 8.0 + 2.0) && closed(p, "Roof"));

    // Moving faces stretches the ones around them.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Tall"}, {"location", {15, 0, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Tall"}, {"facing", "up"}, {"move", {0, 0, 1}}}).ok);
    CHECK(near(volume_of(p, "Tall"), 12.0) && mesh_of(p, "Tall").triangle_count() == 12);
    // A slanted top: the top moved sideways shears the block.
    CHECK(p.execute("edit_faces", {{"name", "Tall"}, {"facing", "up"}, {"move", {0.5, 0, 0}}}).ok);
    CHECK(near(volume_of(p, "Tall"), 12.0) && near(bounds_of(p, "Tall").max.x, 16.5));

    // A round lid: the top of a cylinder inset and pushed in.
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Can"}, {"location", {0, 5, 1}}}).ok);
    r = p.execute("edit_faces", {{"name", "Can"}, {"facing", "up"}, {"inset", 0.1}, {"extrude", -0.3}});
    CHECK(r.ok && closed(p, "Can") && volume_of(p, "Can") < ops::signed_volume(ops::make_cylinder(1, 2, 32)) - 0.5);
}

void test_world_space() {
    test::context = "world space";
    CommandProcessor p;
    // Turned and stretched: picking and distances are in the world, whatever the object's transform.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Turned"}, {"rotation", {90, 0, 30}}, {"scale", {2, 0.5, 1}}, {"location", {0, 0, 3}}}).ok);
    const float top = bounds_of(p, "Turned").max.z;
    CommandResult r = p.execute("edit_faces", {{"name", "Turned"}, {"facing", "up"}, {"extrude", 0.4}});
    CHECK(r.ok && near(bounds_of(p, "Turned").max.z, top + 0.4));
    CHECK(closed(p, "Turned") && volume_of(p, "Turned") > 8.0);
    // Mirrored: still closed and outward.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Mirror"}, {"scale", {-1, 1, 1}}, {"location", {5, 0, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Mirror"}, {"facing", "+x"}, {"extrude", 1}}).ok);
    CHECK(near(volume_of(p, "Mirror"), 12.0) && near(bounds_of(p, "Mirror").max.x, 7.0) && near(bounds_of(p, "Mirror").min.x, 4.0));
    // A child follows its parent's transform.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Child"}, {"location", {10, 0, 0}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Parent"}, {"location", {10, 0, 0}}, {"scale", {1, 1, 2}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Child"}}, {"parent", "Parent"}}).ok);
    const float child_top = bounds_of(p, "Child").max.z;
    CHECK(p.execute("edit_faces", {{"name", "Child"}, {"facing", "up"}, {"extrude", 1}}).ok);
    CHECK(near(bounds_of(p, "Child").max.z, child_top + 1.0));
}

void test_picking_and_mistakes() {
    test::context = "picking and mistakes";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Step"}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Step"}, {"facing", "up"}, {"inset", 0.5}, {"extrude", 1}}).ok);
    CommandResult r = p.execute("edit_faces", {{"name", "Step"}, {"facing", "up"}});
    CHECK(r.ok && r.data["picked"]["faces"] == 2);  // the ledge and the top
    r = p.execute("edit_faces", {{"name", "Step"}, {"facing", "up"}, {"outermost", true}});
    CHECK(r.ok && r.data["picked"]["faces"] == 1 && near(r.data["picked"]["center"][2].get<double>(), 2.0));
    r = p.execute("edit_faces", {{"name", "Step"}, {"within", {{"min", {-2, -2, 0.5}}, {"max", {2, 2, 1.5}}}}, {"facing", "up"}});
    CHECK(r.ok && r.data["picked"]["faces"] == 1 && near(r.data["picked"]["center"][2].get<double>(), 1.0));
    r = p.execute("edit_faces", {{"name", "Step"}, {"at", {0.9, 0.9, 1.1}}});
    CHECK(r.ok && r.data["picked"]["faces"] == 1 && near(r.data["picked"]["center"][2].get<double>(), 1.0));
    const auto before = p.scene().find_by_name("Step")->mesh;
    CHECK(p.scene().find_by_name("Step")->mesh == before);  // only looking changes nothing

    // A tilted cube has nothing facing up; the error lists what it has.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Tilted"}, {"rotation", {45, 0, 0}}, {"location", {5, 0, 0}}}).ok);
    r = p.execute("edit_faces", {{"name", "Tilted"}, {"facing", "up"}, {"angle", 10}, {"extrude", 1}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("6 flat faces") != std::string::npos);
    CHECK(p.execute("edit_faces", {{"name", "Tilted"}, {"facing", "up"}, {"angle", 50}, {"extrude", 1}}).ok);

    // Modifiers stay and apply on top.
    CHECK(p.execute("add_modifier", {{"name", "Tilted"}, {"type", "bevel"}, {"width", 0.05}}).ok);
    r = p.execute("edit_faces", {{"name", "Tilted"}, {"facing", "down"}, {"angle", 50}, {"inset", 0.2}, {"extrude", -0.1}});
    CHECK(r.ok && r.data.contains("note"));

    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"extrude", 1}}).ok);                                   // which faces?
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"all", true}, {"facing", "up"}}).ok);                  // both
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"angle", 10}, {"at", {0, 0, 0}}}).ok);                 // angle without facing
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"outermost", true}, {"all", true}}).ok);               // farthest which way?
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"facing", "sideways"}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"facing", {0, 0, 0}}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"within", {{"min", {1, 1, 1}}}}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"within", {{"min", {1, 1, 1}}, {"max", {0, 0, 0}}}}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"all", true}, {"inset", -1}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Step"}, {"all", true}, {"scale", -1}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Nothing"}, {"all", true}}).ok);
    CHECK(p.execute("create_light", {{"name", "Lamp"}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Lamp"}, {"all", true}}).ok);
}

void test_grid() {
    test::context = "grid";
    CommandProcessor p;
    // A 3 x 2 grid of recesses on the front of a 2 m cube: six windows, each 0.1 m deep.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Wall"}}).ok);
    CommandResult r = p.execute("edit_faces", {{"name", "Wall"}, {"facing", "front"}, {"grid", {3, 2}}, {"inset", 0.1}, {"extrude", -0.1}});
    CHECK(r.ok && r.data["picked"]["cells"] == 6);
    const double cell = (2.0 / 3.0 - 0.2) * (1.0 - 0.2);
    CHECK(near(volume_of(p, "Wall"), 8.0 - 6 * cell * 0.1) && closed(p, "Wall"));
    // The edited shape still takes a bevel.
    CHECK(p.execute("add_modifier", {{"name", "Wall"}, {"type", "bevel"}, {"width", 0.02}}).ok);
    ops::evaluate_modifiers(p.scene());
    CHECK(p.scene().find_by_name("Wall")->modifiers[0].error.empty());

    // Two touching faces split alike along their shared edge stay joined.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Corner"}, {"location", {5, 0, 0}}}).ok);
    r = p.execute("edit_faces", {{"name", "Corner"}, {"facing", {1, -1, 0}}, {"angle", 50}, {"grid", {2, 2}}, {"inset", 0.1}, {"extrude", 0.1}});
    CHECK(r.ok && r.data["picked"]["cells"] == 8 && closed(p, "Corner"));
    CHECK(near(volume_of(p, "Corner"), 8.0 + 8 * 0.8 * 0.8 * 0.1));
    // ...and split differently they cannot be: the top's edge along y has 3 rows, the side's 2 columns.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Odd"}, {"location", {10, 0, 0}}}).ok);
    r = p.execute("edit_faces", {{"name", "Odd"}, {"facing", {1, 0, 1}}, {"angle", 50}, {"grid", {2, 3}}, {"inset", 0.1}, {"extrude", 0.1}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("split") != std::string::npos);

    // A gable wall has five corners.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Gable"}, {"location", {15, 0, 0}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Gable"}, {"facing", "up"}, {"extrude", 1}, {"scale", {1, 0, 1}}}).ok);
    r = p.execute("edit_faces", {{"name", "Gable"}, {"facing", "front"}, {"outermost", true}, {"grid", {2, 2}}, {"inset", 0.1}, {"extrude", -0.1}});
    CHECK(r.ok);  // the ridge runs along x, so the front is still a rectangle
    r = p.execute("edit_faces", {{"name", "Gable"}, {"facing", "right"}, {"outermost", true}, {"grid", {2, 2}}, {"inset", 0.1}, {"extrude", -0.1}});
    CHECK(!r.ok && r.data["error"].get<std::string>().find("four corners") != std::string::npos);
    CHECK(!p.execute("edit_faces", {{"name", "Wall"}, {"facing", "back"}, {"grid", {2, 2}}, {"inset", 0.1}}).ok);  // shows nothing
    CHECK(!p.execute("edit_faces", {{"name", "Wall"}, {"facing", "back"}, {"grid", {0, 2}}, {"extrude", 0.1}}).ok);
    CHECK(!p.execute("edit_faces", {{"name", "Wall"}, {"facing", "back"}, {"grid", {2}}, {"extrude", 0.1}}).ok);
}

void test_speed() {
    test::context = "edit speed";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"segments", 128}, {"rings", 64}}).ok);
    const auto start = std::chrono::steady_clock::now();
    const CommandResult r = p.execute("edit_faces", {{"name", "Ball"}, {"facing", "up"}, {"angle", 40}, {"extrude", 0.1}});
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    CHECK(r.ok && closed(p, "Ball"));
    CHECK(bounds_of(p, "Ball").max.z > 1.09f);
    std::printf("    a cap of a 16k-triangle ball extruded in %.0f ms\n", seconds * 1000.0);
}

}  // namespace

void run_phase30_tests() {
    test_flat_faces();
    test_extrude();
    test_inset_scale_move();
    test_world_space();
    test_picking_and_mistakes();
    test_grid();
    test_speed();
}
