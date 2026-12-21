// Phase 26: STL and OBJ files. Round trips keep size, place and look; STL is written in millimeters
// and read back as such; parts with holes are named; OBJ files are untrusted like glTF.

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/ops/mesh_tools.hpp"

using namespace shapeword;

namespace {

std::filesystem::path work_dir() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase26";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool near(float a, float b, float tolerance = 1e-3f) {
    return std::abs(a - b) <= tolerance;
}

void test_stl_round_trip() {
    test::context = "STL round trip";
    const std::filesystem::path dir = work_dir();
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Part"}, {"dimensions", {0.04, 0.02, 0.01}}, {"location", {1, 2, 0.005}}, {"bevel", 0.002}}).ok);
    const CommandResult out = p.execute("export_mesh", {{"path", "part.stl"}});
    CHECK(out.ok);
    CHECK(out.data["units"] == "mm");
    CHECK(near(out.data["size"][0].get<float>(), 40.0f, 0.01f) && near(out.data["size"][2].get<float>(), 10.0f, 0.01f));
    CHECK(!out.data.contains("warnings"));  // a closed box is watertight
    CHECK(!p.execute("export_mesh", {{"path", "part.stl"}}).ok);  // no overwrite without asking
    CHECK(p.execute("export_mesh", {{"path", "part.stl"}, {"overwrite", true}}).ok);

    CommandProcessor q;
    q.set_export_directory(dir);
    const CommandResult in = q.execute("import_mesh", {{"path", "part.stl"}});
    CHECK(in.ok && in.data["created"][0] == "part");
    const Object* part = q.scene().find_by_name("part");
    CHECK(part != nullptr);
    if (part) {
        const Bounds b = q.scene().world_bounds(*part);
        CHECK(near(b.size().x, 0.04f) && near(b.size().y, 0.02f) && near(b.size().z, 0.01f));
        CHECK(near(part->transform.translation.x, 1.0f) && near(part->transform.translation.y, 2.0f));  // origin at its middle, where it was
        CHECK(near(b.min.z, 0.0f));
        CHECK(ops::is_closed(*part->mesh) || part->mesh->triangle_count() > 0);
        CHECK(part->mesh->normals.size() == part->mesh->positions.size());
    }
}

void test_stl_open_part_warning() {
    test::context = "STL names parts with holes";
    const std::filesystem::path dir = work_dir();
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"location", {3, 0, 1}}}).ok);
    const CommandResult out = p.execute("export_mesh", {{"path", "both.stl"}});
    CHECK(out.ok && out.data.contains("warnings"));
    if (out.data.contains("warnings")) {
        const std::string w = out.data["warnings"][0];
        CHECK(w.find("'Sheet'") != std::string::npos && w.find("'Block'") == std::string::npos && w.find("watertight") != std::string::npos);
    }
    // Hidden objects (boolean cutters) stay out; an empty selection is an error.
    CHECK(p.execute("set_visibility", {{"names", {"Sheet", "Block"}}, {"visible", false}}).ok);
    CHECK(!p.execute("export_mesh", {{"path", "none.stl"}}).ok);
}

void test_ascii_stl() {
    test::context = "ASCII STL";
    const std::string text =
        "solid tri\n facet normal 0 0 1\n  outer loop\n   vertex 0 0 0\n   vertex 10 0 0\n   vertex 0 10 0\n  endloop\n endfacet\nendsolid tri\n";
    const io::ImportResult r = io::import_stl(std::vector<std::uint8_t>(text.begin(), text.end()), "tri");
    CHECK(r.objects.size() == 1 && r.objects[0].mesh->triangle_count() == 1);
    CHECK(test::throws_invalid_argument([&] { io::import_stl(std::vector<std::uint8_t>{'h', 'i'}, "x"); }));
    const std::string broken = "solid x\n facet\n vertex 0 0 0\n vertex 1 nan 0\n vertex 0 1 0\n endfacet\n";
    CHECK(test::throws_invalid_argument([&] { io::import_stl(std::vector<std::uint8_t>(broken.begin(), broken.end()), "x"); }));
}

void test_obj_round_trip() {
    test::context = "OBJ round trip";
    const std::filesystem::path dir = work_dir();
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Red box"}, {"dimensions", {1, 2, 0.5}}, {"location", {2, 0, 0.25}},
                                         {"color", "#ff0000"}, {"roughness", 0.3}, {"metallic", 1}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Lamp"}, {"radius", 0.2}, {"location", {0, 3, 1}},
                                         {"emission", "#ffcc88"}, {"emission_strength", 5}}).ok);
    const CommandResult out = p.execute("export_mesh", {{"path", "two things.obj"}});
    CHECK(out.ok && out.data["units"] == "m" && out.data["files"].size() == 2);
    const std::string obj = read_text(dir / "two things.obj");
    CHECK(obj.find("mtllib two_things.mtl") != std::string::npos && obj.find("o Red_box") != std::string::npos);
    CHECK(std::filesystem::exists(dir / "two_things.mtl"));

    CommandProcessor q;
    q.set_export_directory(dir);
    const CommandResult in = q.execute("import_mesh", {{"path", "two things.obj"}});
    CHECK(in.ok && in.data["object_count"] == 2);
    const Object* box = q.scene().find_by_name("Red_box");
    const Object* lamp = q.scene().find_by_name("Lamp");
    CHECK(box && lamp);
    if (box && lamp) {
        const Bounds b = q.scene().world_bounds(*box);
        CHECK(near(b.size().x, 1.0f) && near(b.size().y, 2.0f) && near(b.size().z, 0.5f));  // Z up again, not Y
        CHECK(near(b.center().x, 2.0f) && near(b.center().z, 0.25f));
        CHECK(box->material.base_color.r > 0.95f && box->material.base_color.g < 0.05f);
        CHECK(near(box->material.roughness, 0.3f, 0.01f) && near(box->material.metallic, 1.0f));
        CHECK(lamp->material.emits() && near(lamp->material.emission_strength, 5.0f, 0.05f));
    }
}

void test_obj_untrusted() {
    test::context = "OBJ files are untrusted";
    const std::filesystem::path dir = work_dir();
    std::filesystem::create_directories(dir / "inner");
    write_text(dir / "secret.mtl", "newmtl red\nKd 1 0 0\n");
    // A quad, a pentagon with negative indices, no normals, a library outside the folder.
    write_text(dir / "inner" / "shape.obj",
               "mtllib ../secret.mtl\n"
               "o Quad\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nusemtl red\nf 1 2 3 4\n"
               "o Penta\nv 0 0 1\nv 1 0 1\nv 1.5 0.5 1\nv 1 1 1\nv 0 1 1\nf -5 -4 -3 -2 -1\n");
    CommandProcessor p;
    p.set_export_directory(dir);
    const CommandResult r = p.execute("import_mesh", {{"path", "inner/shape.obj"}});
    CHECK(r.ok && r.data["object_count"] == 2);
    CHECK(r.data.contains("warnings") && r.data["warnings"].dump().find("outside its folder") != std::string::npos);
    const Object* quad = p.scene().find_by_name("Quad");
    const Object* penta = p.scene().find_by_name("Penta");
    CHECK(quad && quad->mesh->triangle_count() == 2 && penta && penta->mesh->triangle_count() == 3);
    if (quad) CHECK(quad->material.base_color.r < 0.9f);  // the red from outside the folder was not used

    const auto bad = [](const std::string& text) {
        return test::throws_invalid_argument([&] {
            io::import_obj(std::vector<std::uint8_t>(text.begin(), text.end()), [](const std::string&) -> std::vector<std::uint8_t> {
                throw std::invalid_argument("no files");
            });
        });
    };
    CHECK(bad("v 0 0 0\nv 1 0 0\nf 1 2 3\n"));    // a vertex that does not exist
    CHECK(bad("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n"));  // OBJ counts from 1
    // A number that is not one ("nan") is read as 0, as Blender reads it: nothing that is not finite gets in.
    {
        const std::string text = "v 0 0 0\nv 1 0 0\nv 0 1 nan\nf 1 2 3\n";
        const io::ImportResult read = io::import_obj(std::vector<std::uint8_t>(text.begin(), text.end()),
                                                     [](const std::string&) -> std::vector<std::uint8_t> { throw std::invalid_argument("no files"); });
        CHECK(read.objects.size() == 1 && !read.warnings.empty());
        for (const auto& o : read.objects) {
            for (const glm::vec3& v : o.mesh->positions) CHECK(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
        }
    }
    CHECK(bad("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1/5 2 3\n"));  // a texture coordinate that does not exist
    CHECK(bad("# nothing\n"));
    CHECK(!bad("v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvn 0 0 1\nf 1/1/1 2/1/1 3//1\n"));  // mixed corner forms are fine
}

// Several boolean modifiers in a row are cut in one pass; the result is the same as one at a time,
// and a modifier whose tool is gone still reports that on its own while the others cut.
void test_boolean_modifier_run() {
    test::context = "boolean modifiers cut together";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}}).ok);
    const double xs[3] = {-0.6, 0.0, 0.6};
    for (int i = 0; i < 3; ++i) {
        const std::string drill = "Drill" + std::to_string(i);
        CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", drill}, {"radius", 0.2}, {"depth", 3}, {"location", {xs[i], 0, 0}}}).ok);
    }
    const auto volume = [&] { return ops::signed_volume(*p.scene().find_by_name("Block")->shown_mesh()); };
    CHECK(p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill0"}}).ok);
    const double hole = 8.0 - volume();
    CHECK(hole > 0.2 && hole < 0.3);
    CHECK(p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill1"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill2"}}).ok);
    CHECK(near(static_cast<float>(volume()), static_cast<float>(8.0 - 3.0 * hole), 1e-3f));
    CHECK(ops::is_closed(*p.scene().find_by_name("Block")->shown_mesh()));
    for (const Modifier& m : p.scene().find_by_name("Block")->modifiers) CHECK(m.error.empty());

    // Moving one tool away moves its hole away.
    CHECK(p.execute("set_transform", {{"name", "Drill1"}, {"location", {5, 0, 0}}}).ok);
    CHECK(near(static_cast<float>(volume()), static_cast<float>(8.0 - 2.0 * hole), 1e-3f));
    CHECK(p.execute("set_transform", {{"name", "Drill1"}, {"location", {0, 0, 0}}}).ok);

    // A tool that is gone: its modifier says so, the others still cut.
    const CommandResult gone = p.execute("delete_objects", {{"names", {"Drill1"}}});
    CHECK(gone.ok && gone.data.contains("warnings"));
    const Object& block = *p.scene().find_by_name("Block");
    CHECK(block.modifiers[0].error.empty() && !block.modifiers[1].error.empty() && block.modifiers[2].error.empty());
    CHECK(near(static_cast<float>(volume()), static_cast<float>(8.0 - 2.0 * hole), 1e-3f));

    // A different operation starts a new run: a union after the holes adds a knob.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Knob"}, {"size", 0.5}, {"location", {0, 0, 1.2}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Knob"}, {"operation", "union"}}).ok);
    CHECK(near(static_cast<float>(volume()), static_cast<float>(8.0 - 2.0 * hole + 0.5 * 0.5 * 0.45), 0.02f));  // the part above the top
}

}  // namespace

void run_phase26_tests() {
    test_stl_round_trip();
    test_stl_open_part_warning();
    test_ascii_stl();
    test_obj_round_trip();
    test_obj_untrusted();
    test_boolean_modifier_run();
}
