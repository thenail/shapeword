// Phase 14: the fast paths for large scenes (names, lookups, the two-level ray index, shared
// imported meshes) give the same answers as the simple ones they replaced.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "client_setup.hpp"
#include "scripts.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/scene_query.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::shared_ptr<const Mesh> shared(Mesh m) {
    return std::make_shared<const Mesh>(std::move(m));
}

void test_names_and_lookup() {
    test::context = "unique names";
    Scene scene;
    const auto cube = shared(ops::make_cube());
    CHECK(scene.unique_name("Cube") == "Cube");
    scene.add("Cube", cube);
    CHECK(scene.unique_name("Cube") == "Cube.001");
    scene.add("Cube", cube);
    scene.add("Cube", cube);
    CHECK(scene.find_by_name("Cube.002") != nullptr);
    // A gap is filled first; look-alikes that are not numbered versions do not count.
    scene.remove(scene.find_by_name("Cube.001")->id);
    scene.add("Cube.0001", cube);
    scene.add("Cube.1", cube);
    scene.add("Cube.abc", cube);
    scene.add("Cubes", cube);
    CHECK(scene.unique_name("Cube") == "Cube.001");
    CHECK(scene.unique_name("") == "Object");
    CHECK(scene.unique_name("Cube.002") == "Cube.002.001");
    // Past 999 the number simply grows.
    Scene many;
    for (int i = 0; i < 1001; ++i) many.add("Rock", cube);
    CHECK(many.find_by_name("Rock.999") != nullptr && many.find_by_name("Rock.1000") != nullptr);
    CHECK(many.unique_name("Rock") == "Rock.1001");

    test::context = "find by id";
    std::vector<ObjectId> ids;
    for (const Object& o : many.objects()) ids.push_back(o.id);
    for (std::size_t i = 0; i < ids.size(); i += 37) {
        CHECK(many.find(ids[i]) != nullptr && many.find(ids[i])->id == ids[i]);
    }
    many.remove(ids[500]);
    CHECK(many.find(ids[500]) == nullptr && many.find(ids[501]) != nullptr && many.find(ids[499]) != nullptr);
    CHECK(many.find(0) == nullptr && many.find(ids.back() + 1) == nullptr);
}

// The closest hit over every triangle of every instance, by brute force.
float brute_force(const std::vector<ops::Instance>& instances, const ops::Ray& ray) {
    float best = std::numeric_limits<float>::infinity();
    for (const ops::Instance& in : instances) {
        const Mesh& m = *in.mesh;
        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
            glm::vec3 c[3];
            for (int k = 0; k < 3; ++k) c[k] = glm::vec3(in.world * glm::vec4(m.positions[m.indices[t + k]], 1.0f));
            // Moeller-Trumbore, both sides.
            const glm::vec3 e1 = c[1] - c[0], e2 = c[2] - c[0];
            const glm::vec3 p = glm::cross(ray.direction, e2);
            const float det = glm::dot(e1, p);
            if (std::abs(det) < 1e-12f) continue;
            const glm::vec3 s = ray.origin - c[0];
            const float u = glm::dot(s, p) / det;
            if (u < 0.0f || u > 1.0f) continue;
            const glm::vec3 q = glm::cross(s, e1);
            const float v = glm::dot(ray.direction, q) / det;
            if (v < 0.0f || u + v > 1.0f) continue;
            const float d = glm::dot(e2, q) / det;
            if (d > 1e-6f && d < ray.t_max && d < best) best = d;
        }
    }
    return best;
}

void test_instanced_bvh() {
    test::context = "instanced ray index";
    const auto sphere = shared(ops::make_uv_sphere(0.5f, 12, 6));
    const auto box = shared(ops::make_box({1.0f, 0.4f, 0.2f}));
    std::vector<ops::Instance> instances;
    std::mt19937 random(14);
    std::uniform_real_distribution<float> place(-6.0f, 6.0f), turn(0.0f, 6.28f), size(0.3f, 1.6f);
    for (int i = 0; i < 60; ++i) {
        glm::mat4 world = glm::translate(glm::mat4(1.0f), {place(random), place(random), place(random) * 0.3f});
        world = glm::rotate(world, turn(random), glm::normalize(glm::vec3(0.3f, 1.0f, 0.2f)));
        world = glm::scale(world, {size(random), size(random), size(random)});
        instances.push_back({i % 3 == 0 ? box : sphere, world});
    }
    // A flattened copy (a decal-like box scaled to nothing along z) still has a face to hit.
    instances.push_back({box, glm::scale(glm::translate(glm::mat4(1.0f), {0, 0, 4}), {3, 3, 0})});
    instances.push_back({shared(Mesh{}), glm::mat4(1.0f)});  // nothing to index

    const ops::InstancedBvh bvh(instances);
    CHECK(bvh.instance_count() == 61);
    std::size_t triangles = 0;
    for (std::size_t i = 0; i + 1 < instances.size(); ++i) triangles += instances[i].mesh->triangle_count();
    CHECK(bvh.triangle_count() == triangles);

    int hits = 0, mismatches = 0;
    for (int i = 0; i < 400; ++i) {
        const glm::vec3 origin(place(random) * 1.5f, place(random) * 1.5f, place(random) * 1.5f);
        const glm::vec3 target(place(random), place(random), place(random) * 0.3f);
        const ops::Ray ray{origin, glm::normalize(target - origin), 100.0f};
        const float expected = brute_force(instances, ray);
        ops::InstanceHit hit;
        const bool found = bvh.intersect(ray, hit);
        if (found != std::isfinite(expected) || (found && std::abs(hit.t - expected) > 1e-3f)) ++mismatches;
        if (found) {
            ++hits;
            // The hit's corners and weights put it on the ray.
            const std::array<glm::vec3, 3> c = bvh.corners(hit.instance, hit.triangle);
            const glm::vec3 point = c[0] * (1.0f - hit.u - hit.v) + c[1] * hit.u + c[2] * hit.v;
            if (glm::distance(point, ray.origin + ray.direction * hit.t) > 1e-3f) ++mismatches;
        }
        if (bvh.occluded(ray) != std::isfinite(expected)) ++mismatches;
    }
    CHECK(mismatches == 0);
    CHECK(hits > 50);
    // Straight down onto the flattened box.
    ops::InstanceHit hit;
    CHECK(bvh.intersect({{0.2f, 0.1f, 9.0f}, {0, 0, -1}, 100.0f}, hit) && test::approx(hit.t, 5.0f, 1e-3f) && hit.instance == 60);
    // The same mesh is indexed once.
    CHECK(ops::mesh_bvh(sphere) == ops::mesh_bvh(sphere));
}

void test_scene_geometry() {
    test::context = "scene geometry";
    Scene scene;
    const auto cube = shared(ops::make_cube(1.0f));
    Transform a, b;
    a.translation = {0, 0, 0};
    b.translation = {5, 0, 0};
    const ObjectId first = scene.add("A", cube, a);
    const ObjectId second = scene.add("B", cube, b);
    const ops::SceneGeometry geometry(scene);
    CHECK(geometry.triangle_count() == 24);
    CHECK(geometry.object_of(0) == first && geometry.object_of(23) == second);
    CHECK(geometry.points().size() == 2 * cube->vertex_count());
    Bounds near_b;
    near_b.min = {4, -1, -1};
    near_b.max = {6, 1, 1};
    near_b.empty = false;
    const std::vector<glm::vec3> inside = geometry.points_in(near_b);
    CHECK(inside.size() == cube->vertex_count());
    for (const glm::vec3& p : inside) CHECK(p.x > 4.0f);
    const auto hit = geometry.cast({5, 0, 5}, {0, 0, -1}, 100.0f);
    CHECK(hit && hit->object == second && test::approx(hit->distance, 4.5f, 1e-3f));
}

void test_scatter_round_trip(const std::filesystem::path& dir) {
    test::context = "scatter scene round trip";
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 20}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cone"}, {"name", "Tree"}, {"radius", 0.3}, {"depth", 1}, {"location", {40, 0, 0}}}).ok);
    const CommandResult r = p.execute("scatter_objects", {{"source", "Tree"}, {"target", "Ground"}, {"count", 300}, {"seed", 2}});
    CHECK(r.ok);
    if (!r.ok) std::fprintf(stderr, "  scatter: %s\n", r.data.dump().c_str());
    const std::size_t objects = p.scene().objects().size();
    CHECK(objects > 250);
    // Scatter groups (empty objects holding the copies) survive saving and opening.
    CHECK(p.execute("save_scene", {{"path", "forest.shapeword"}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "forest.shapeword"}}).ok);
    CHECK(q.scene().objects().size() == objects);
    // Names stay unique.
    std::set<std::string> names;
    for (const Object& o : q.scene().objects()) names.insert(o.name);
    CHECK(names.size() == objects);
}

void test_gltf_sharing() {
    test::context = "glTF shared meshes";
    Scene scene;
    const auto sphere = shared(ops::make_uv_sphere(0.5f, 8, 4));
    for (int i = 0; i < 20; ++i) {
        Transform t;
        t.translation = {static_cast<float>(i), 0, 0};
        scene.add("Ball", sphere, t);
    }
    const io::ImportResult imported = io::import_gltf(io::export_glb(scene), [](const std::string&) -> std::vector<std::uint8_t> {
        throw std::invalid_argument("no external files");
    });
    CHECK(imported.objects.size() == 20);
    std::set<const Mesh*> meshes;
    for (const io::ImportedObject& o : imported.objects) meshes.insert(o.mesh.get());
    CHECK(meshes.size() <= 2);  // copies of one mesh share it (rather than 20 copies)
}

void test_malformed_files() {
    test::context = "wrongly typed fields";
    // A glTF whose node list is a string: refused as a bad file, not an internal error.
    const std::string gltf = R"({"asset": {"version": "2.0"}, "scenes": [{"nodes": "x"}], "scene": 0})";
    CHECK(test::throws_invalid_argument([&] {
        io::import_gltf(std::vector<std::uint8_t>(gltf.begin(), gltf.end()), [](const std::string&) { return std::vector<std::uint8_t>(); });
    }));
}


std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

void test_client_setup(const std::filesystem::path& dir) {
    test::context = "Claude Desktop setup";
    // Only ever a config file in the test folder: never the real one.
    const std::filesystem::path config = dir / "Claude" / "claude_desktop_config.json";
    app::ServerEntry entry;
    entry.command = dir / "Shapeword" / "shapeword.exe";

    // No file yet: one is made.
    app::SetupReport r = app::setup_desktop(config, entry, false, false);
    CHECK(r.changed && !r.existed && r.backup.empty());
    json written = json::parse(read_text(config));
    CHECK(written["mcpServers"]["shapeword"]["args"] == json::array({"--mcp"}));
    CHECK(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(
              written["mcpServers"]["shapeword"]["command"].get<std::string>().c_str()))) == entry.command);
    // Again: nothing to do.
    CHECK(!app::setup_desktop(config, entry, false, false).changed);

    // Other servers and settings are kept; the old file is backed up.
    write_text(config, R"({"theme": "dark", "mcpServers": {"other": {"command": "other.exe", "args": []},
                         "shapeword": {"command": "old.exe", "args": ["--mcp"]}}})");
    entry.args.push_back("--headless");
    r = app::setup_desktop(config, entry, false, false);
    CHECK(r.changed && r.existed && std::filesystem::exists(r.backup));
    written = json::parse(read_text(config));
    CHECK(written["theme"] == "dark" && written["mcpServers"]["other"]["command"] == "other.exe");
    CHECK(written["mcpServers"]["shapeword"]["args"] == json::array({"--mcp", "--headless"}));
    CHECK(json::parse(read_text(r.backup))["mcpServers"]["shapeword"]["command"] == "old.exe");

    // A dry run shows the result and writes nothing.
    const std::string before = read_text(config);
    r = app::setup_desktop(config, entry, true, true);
    CHECK(r.changed && read_text(config) == before && !json::parse(r.text)["mcpServers"].contains("shapeword"));

    // Removing keeps the rest.
    r = app::setup_desktop(config, entry, true, false);
    written = json::parse(read_text(config));
    CHECK(r.changed && !written["mcpServers"].contains("shapeword") && written["mcpServers"].contains("other"));
    CHECK(!app::setup_desktop(config, entry, true, false).changed);

    // Files that are not a config are left alone.
    for (const char* text : {"{not json", "[1, 2]", R"({"mcpServers": 5})"}) {
        write_text(config, text);
        bool refused = false;
        try {
            app::setup_desktop(config, entry, false, false);
        } catch (const std::runtime_error&) {
            refused = true;
        }
        CHECK(refused && read_text(config) == text);
    }
    // An empty file counts as no settings.
    write_text(config, "");
    CHECK(app::setup_desktop(config, entry, false, false).changed);
    CHECK(!std::filesystem::exists(dir / "Claude" / "claude_desktop_config.json.shapeword-new"));

    test::context = "Claude Code setup";
    entry.command = "C:/Program Files/Shapeword/shapeword.exe";
    entry.args = {"--mcp"};
    const std::vector<std::string> add = app::claude_code_command(entry, false);
    CHECK(app::command_line(add) == "claude mcp add --scope user shapeword -- \"C:/Program Files/Shapeword/shapeword.exe\" --mcp");
    CHECK(app::command_line(app::claude_code_command(entry, true)) == "claude mcp remove --scope user shapeword");
#ifndef __EMSCRIPTEN__
    CHECK(!app::executable_path().empty());
#endif
}

// Somewhere for script logs to go.
std::FILE* quiet_log() {
#ifdef _MSC_VER
    std::FILE* file = nullptr;
    return tmpfile_s(&file) == 0 ? file : nullptr;
#else
    return std::tmpfile();
#endif
}

// A stand-in for capture_view (which needs a window): returns a tiny image.
void add_fake_capture(CommandProcessor& p) {
    CommandSpec c;
    c.name = "capture_view";
    c.description = "test";
    c.input_schema = json::parse(R"({"type": "object"})");
    c.read_only = true;
    c.run = [](Scene&, const json&) {
        CommandResult r = CommandResult::success({{"view", "test"}});
        r.images.push_back({"image/png", {0x89, 'P', 'N', 'G'}});
        return r;
    };
    p.add(std::move(c));
}

void test_scripts(const std::filesystem::path& dir) {
    test::context = "scripts";
    CommandProcessor p;
    p.set_export_directory(dir);
    add_fake_capture(p);
    std::FILE* quiet = quiet_log();
    const json good = json::parse(R"({"steps": [
        {"tool": "create_primitive", "arguments": {"shape": "cube", "name": "A"}},
        {"tool": "capture_view", "save_image": "look.png"},
        {"tool": "set_transform", "arguments": {"name": "A", "location": [1, 2, 3]}}]})");
    CHECK(app::run_script(p, good, quiet) == 0);
    CHECK(p.scene().find_by_name("A") != nullptr && std::filesystem::file_size(dir / "look.png") == 4);
    // Stops at the first failing step, and says which.
    const json failing = json::parse(R"({"steps": [{"tool": "create_primitive", "arguments": {"shape": "cube", "name": "B"}},
        {"tool": "set_transform", "arguments": {"name": "Nope"}}, {"tool": "create_primitive", "arguments": {"shape": "cube", "name": "C"}}]})");
    CHECK(app::run_script(p, failing, quiet) == 2);
    CHECK(p.scene().find_by_name("B") != nullptr && p.scene().find_by_name("C") == nullptr);
    // Malformed scripts.
    for (const char* text : {R"([])", R"({"steps": 3})", R"({"steps": [{"arguments": {}}]})", R"({"steps": [{"tool": "fly"}]})",
                             R"({"steps": [{"tool": "get_scene", "arguments": [1]}]})",
                             R"({"steps": [{"tool": "capture_view", "save_image": "../up.png"}]})",
                             R"({"steps": [{"tool": "capture_view", "save_image": "x.bmp"}]})"}) {
        CHECK(test::throws_invalid_argument([&] { app::run_script(p, json::parse(text), quiet); }));
    }
    std::fclose(quiet);

    test::context = "tool reference";
    const json tools = json::parse(R"([{"name": "paint", "description": "Paints.\nWell.", "annotations": {"readOnlyHint": true},
        "inputSchema": {"type": "object", "required": ["color"], "properties": {
            "color": {"type": "string", "description": "A | B"},
            "mode": {"type": "string", "enum": ["a", "b"]},
            "size": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
            "level": {"type": "integer", "minimum": 0, "maximum": 5}}}},
        {"name": "rest", "description": "Rests.", "inputSchema": {"type": "object"}}])");
    const std::string md = app::tool_reference(tools, "9.9.9");
    CHECK(md.find("Shapeword 9.9.9") != std::string::npos && md.find("## paint") != std::string::npos);
    CHECK(md.find("| `color` | string | yes | A \\| B |") != std::string::npos);
    CHECK(md.find("`a`, `b`") != std::string::npos && md.find("number[3]") != std::string::npos);
    CHECK(md.find("integer (0 to 5)") != std::string::npos && md.find("Read-only") != std::string::npos);
    CHECK(md.find("No arguments.") != std::string::npos);
}

// The examples in examples/ run from start to end (with smaller, quicker images).
void test_examples(const std::filesystem::path& dir) {
    test::context = "examples";
    const std::filesystem::path folder = std::filesystem::path(SHAPEWORD_SOURCE_DIR) / "examples";
    std::size_t count = 0;
    for (const auto& item : std::filesystem::directory_iterator(folder)) {
        if (item.path().extension() != ".json") continue;
        ++count;
        json script = app::read_script(item.path());
        CHECK(script.contains("description"));
        for (json& step : script["steps"]) {
            json& args = step["arguments"];
            if (step["tool"] == "render_image") {
                args["width"] = 32;
                args["height"] = 24;
                args["samples"] = 1;
                if (args.contains("frame_end")) args["frame_end"] = args.value("frame_start", 0) + 2;
            }
            if (step["tool"] == "capture_view") args = json::object();  // the stand-in takes none
            if (step["tool"] == "scatter_objects") args["count"] = std::min(args.value("count", 1), 20);
        }
        CommandProcessor p;
        p.set_export_directory(dir);
        add_fake_capture(p);
        std::FILE* quiet = quiet_log();
        const int failed = app::run_script(p, script, quiet);
        std::fclose(quiet);
        if (failed != 0) std::fprintf(stderr, "  %s stopped at step %d\n", item.path().filename().string().c_str(), failed);
        CHECK(failed == 0);
    }
    CHECK(count >= 4);

    test::context = "tool reference file";
    // docs/TOOLS.md is generated (shapeword --tool-docs > docs/TOOLS.md); every tool must be in it.
    std::string docs = read_text(std::filesystem::path(SHAPEWORD_SOURCE_DIR) / "docs" / "TOOLS.md");
    std::erase(docs, '\r');  // as checked out on Windows
    CommandProcessor p;
    for (const CommandSpec& spec : p.commands()) {
        const bool listed = docs.find("\n## " + spec.name + "\n") != std::string::npos;
        if (!listed) std::fprintf(stderr, "  docs/TOOLS.md lacks %s: regenerate it with shapeword --tool-docs\n", spec.name.c_str());
        CHECK(listed);
    }
    CHECK(docs.find("\n## capture_view\n") != std::string::npos);
}

}  // namespace

void run_phase14_tests() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase14_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    test_names_and_lookup();
    test_instanced_bvh();
    test_scene_geometry();
    test_scatter_round_trip(dir);
    test_gltf_sharing();
    test_malformed_files();
    test_client_setup(dir);
    test_scripts(dir);
    test_examples(dir);
    std::filesystem::remove_all(dir);
}
