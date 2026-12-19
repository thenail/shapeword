// Phase 38: see-through surfaces: pictures cut out along their transparent pixels (mask) and surfaces
// that let a share of the light through (blend), in renders and their shadows, glTF, scene files and
// the arguments; and scatter on steep surfaces.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p38";
    std::filesystem::create_directories(dir);
    return dir;
}

void write(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
}

// A white PNG, `size` pixels square, with a transparent square hole in the middle half (or none).
std::string card_png(const char* name, bool hole, int size = 16) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(size) * size * 4, 255);
    if (hole) {
        for (int y = size / 4; y < 3 * size / 4; ++y) {
            for (int x = size / 4; x < 3 * size / 4; ++x) rgba[(static_cast<std::size_t>(y) * size + x) * 4 + 3] = 0;
        }
    }
    const std::filesystem::path path = work_folder() / name;
    write(path, io::encode_png_rgba(size, size, rgba.data()));
    return path.string();
}

render::RenderSettings settings(int samples = 32) {
    render::RenderSettings s;
    s.width = 32;
    s.height = 32;
    s.samples = samples;
    s.denoise = false;
    s.adaptive = false;
    s.threads = 2;
    return s;
}

float linear(std::uint8_t v) {
    const float c = static_cast<float>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// The mean linear value of one channel over the middle `half` x `half` pixels, and its spread.
void middle(const render::RenderResult& r, int channel, int half, double& mean, double& spread) {
    double sum = 0.0, squares = 0.0;
    int n = 0;
    for (int y = r.height / 2 - half / 2; y < r.height / 2 + half / 2; ++y) {
        for (int x = r.width / 2 - half / 2; x < r.width / 2 + half / 2; ++x) {
            const double v = linear(r.rgb[(static_cast<std::size_t>(y) * r.width + x) * 3 + channel]);
            sum += v;
            squares += v * v;
            ++n;
        }
    }
    mean = sum / n;
    spread = std::sqrt(std::max(0.0, squares / n - mean * mean));
}

// A red floor under a white card at 1 m, seen and lit from straight above, nothing else lighting it.
void card_scene(CommandProcessor& p, const std::string& picture) {
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 8}, {"color", "#ff0000"}, {"roughness", 1}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Card"}, {"size", 2}, {"location", {0, 0, 1}}, {"roughness", 1}}).ok);
    CHECK(p.execute("set_material", {{"name", "Card"}, {"image", picture}, {"image_mapping", "fit"}}).ok);
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 3}, {"sun_direction", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -0.001, 4}}, {"look_at", {0, 0, 0}}, {"lens", 50}}).ok);
}

void test_filter() {
    test::context = "hit filters";
    // Two squares, one above the other, seen from above: the filter can skip the upper one.
    std::vector<glm::vec3> corners;
    for (float z : {1.0f, 0.0f}) {
        for (const glm::vec3 c : {glm::vec3(-1, -1, z), glm::vec3(1, -1, z), glm::vec3(1, 1, z), glm::vec3(-1, -1, z), glm::vec3(1, 1, z), glm::vec3(-1, 1, z)}) {
            corners.push_back(c);
        }
    }
    const ops::Bvh bvh(corners);
    const ops::Ray down{{0.2f, -0.3f, 5}, {0, 0, -1}, 100};
    ops::Hit hit;
    CHECK(bvh.intersect(down, hit) && std::abs(hit.t - 4.0f) < 1e-4f);
    const ops::HitFilter lower_only{[](const void*, std::uint32_t id, float, float) { return id >= 2; }, nullptr};
    CHECK(bvh.intersect(down, hit, &lower_only) && std::abs(hit.t - 5.0f) < 1e-4f && hit.triangle >= 2);
    const ops::HitFilter none{[](const void*, std::uint32_t, float, float) { return false; }, nullptr};
    CHECK(!bvh.intersect(down, hit, &none));
    CHECK(bvh.occluded(down) && !bvh.occluded(down, &none));

    // Placed meshes: one copied into the world index, the same mesh twice (each indexed once).
    auto square = std::make_shared<Mesh>();
    square->positions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    square->indices = {0, 1, 2, 0, 2, 3};
    auto other = std::make_shared<Mesh>(*square);
    std::vector<ops::Instance> instances;
    instances.push_back({other, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 2))});
    instances.push_back({square, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 1))});
    instances.push_back({square, glm::mat4(1.0f)});
    const ops::InstancedBvh placed(std::move(instances));
    ops::InstanceHit ih;
    CHECK(placed.intersect(down, ih) && ih.instance == 0);
    const ops::InstanceFilter skip_two{[](const void*, std::uint32_t instance, std::uint32_t, float, float) { return instance == 2; }, nullptr};
    CHECK(placed.intersect(down, ih, ops::kEverySlice, &skip_two) && ih.instance == 2 && std::abs(ih.t - 5.0f) < 1e-4f);
    const ops::InstanceFilter nothing{[](const void*, std::uint32_t, std::uint32_t, float, float) { return false; }, nullptr};
    CHECK(!placed.occluded(down, ops::kEverySlice, &nothing) && placed.occluded(down));
}

void test_cutout_render() {
    test::context = "cut-out renders";
    CommandProcessor p;
    p.set_export_directory(work_folder());
    card_scene(p, card_png("hole.png", true));
    const Material& card = p.scene().find_by_name("Card")->material;
    CHECK(card.alpha_mode == AlphaMode::Mask);  // a picture with transparent pixels is cut out
    ops::evaluate_modifiers(p.scene());
    double red = 0, green = 0, spread = 0;
    // Through the hole the floor shows, and it is lit: its shadow has the hole too.
    render::RenderResult r = render::render(p.scene(), settings());
    middle(r, 0, 4, red, spread);
    middle(r, 1, 4, green, spread);
    std::printf("    cut out: middle red %.3f green %.3f\n", red, green);
    CHECK(red > 0.3 && green < 0.05);
    // Kept whole, the card is white there.
    CHECK(p.execute("set_material", {{"name", "Card"}, {"alpha_mode", "opaque"}}).ok);
    r = render::render(p.scene(), settings());
    middle(r, 1, 4, green, spread);
    std::printf("    kept whole: middle green %.3f\n", green);
    CHECK(green > 0.3);
    // A cutoff above the picture's alpha everywhere: the whole card is gone, even its shadow.
    CHECK(p.execute("set_material", {{"name", "Card"}, {"alpha_mode", "mask"}, {"opacity", 0.4}}).ok);
    r = render::render(p.scene(), settings());
    const int corner = 9;  // over the card, outside the hole
    const double corner_red = linear(r.rgb[(static_cast<std::size_t>(corner) * r.width + corner) * 3]);
    std::printf("    below the cutoff everywhere: red %.3f where the card was\n", corner_red);
    CHECK(corner_red > 0.3);
}

void test_blend_render() {
    test::context = "see-through renders";
    CommandProcessor p;
    p.set_export_directory(work_folder());
    card_scene(p, card_png("whole.png", false));
    CHECK(p.scene().find_by_name("Card")->material.alpha_mode == AlphaMode::Opaque);  // nothing transparent in the picture
    CHECK(p.execute("set_material", {{"name", "Card"}, {"image", "none"}, {"color", "#000000"}}).ok);
    ops::evaluate_modifiers(p.scene());
    double full = 0, spread = 0, through = 0;
    CHECK(p.execute("set_visibility", {{"names", {"Card"}}, {"visible", false}}).ok);
    middle(render::render(p.scene(), settings()), 0, 8, full, spread);
    CHECK(p.execute("set_visibility", {{"names", {"Card"}}, {"visible", true}}).ok);
    // Half there: half the sunlight reaches the floor, and half of that is seen past the black card.
    const CommandResult r = p.execute("set_material", {{"name", "Card"}, {"opacity", 0.5}});
    CHECK(r.ok && p.scene().find_by_name("Card")->material.alpha_mode == AlphaMode::Blend);
    middle(render::render(p.scene(), settings(64)), 0, 8, through, spread);
    std::printf("    floor alone %.3f, under and behind a card at opacity 0.5 %.3f (%.2f of it, spread %.3f)\n", full, through, through / full, spread);
    CHECK(std::abs(through / full - 0.25) < 0.05);
    CHECK(spread < 0.04 * full);  // the camera's choices are spread evenly over each pixel's samples
}

void test_arguments() {
    test::context = "see-through arguments";
    CommandProcessor p;
    p.set_export_directory(work_folder());
    const std::string hole = card_png("hole.png", true), whole = card_png("whole.png", false);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Card"}}).ok);
    const auto material = [&]() -> const Material& { return p.scene().find_by_name("Card")->material; };
    CHECK(p.execute("set_material", {{"name", "Card"}, {"image", hole}}).ok && material().alpha_mode == AlphaMode::Mask);
    json shown = p.execute("get_scene", {{"names", {"Card"}}}).data["objects"][0];
    CHECK(shown.contains("alpha") && shown["alpha"]["mode"] == "mask" && shown["alpha"]["from_image"] == true);
    CHECK(p.execute("set_material", {{"name", "Card"}, {"image", whole}}).ok && material().alpha_mode == AlphaMode::Opaque);
    CHECK(p.execute("set_material", {{"name", "Card"}, {"image", hole}, {"alpha_mode", "opaque"}}).ok && material().alpha_mode == AlphaMode::Opaque);
    CHECK(p.execute("set_material", {{"name", "Card"}, {"image", "none"}, {"opacity", 0.3}}).ok && material().alpha_mode == AlphaMode::Blend);
    CHECK(p.execute("set_material", {{"name", "Card"}, {"alpha_mode", "mask"}, {"alpha_cutoff", 0.2}}).ok);
    CHECK(material().alpha_mode == AlphaMode::Mask && std::abs(material().alpha_cutoff - 0.2f) < 1e-6f);
    shown = p.execute("get_scene", {{"names", {"Card"}}}).data["objects"][0];
    CHECK(shown["alpha"]["cutoff"] == 0.2 && shown["alpha"]["opacity"] == 0.3);
    for (const json& bad : {json{{"alpha_mode", "clip"}}, json{{"opacity", 1.5}}, json{{"alpha_cutoff", -0.1}}}) {
        json args = bad;
        args["name"] = "Card";
        CHECK(!p.execute("set_material", args).ok);
    }
    CHECK(p.execute("set_material", {{"name", "Card"}, {"material", "oak"}}).ok && material().alpha_mode == AlphaMode::Opaque);  // a preset is a whole new look
    CHECK(p.execute("undo", json::object()).ok && material().alpha_mode == AlphaMode::Mask);
}

void test_files() {
    test::context = "see-through surfaces in glTF and scene files";
    CommandProcessor p;
    p.set_export_directory(work_folder());
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Leaf"}}).ok);
    CHECK(p.execute("set_material", {{"name", "Leaf"}, {"image", card_png("hole.png", true)}, {"alpha_cutoff", 0.3}, {"opacity", 0.9}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Veil"}, {"location", {3, 0, 0}}, {"opacity", 0.25}}).ok);
    CHECK(p.scene().find_by_name("Veil")->material.alpha_mode == AlphaMode::Blend);
    ops::evaluate_modifiers(p.scene());

    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    const std::uint32_t length = glb[12] | (glb[13] << 8) | (glb[14] << 16) | (static_cast<std::uint32_t>(glb[15]) << 24);
    const json doc = json::parse(std::string(glb.begin() + 20, glb.begin() + 20 + length));
    int masks = 0, blends = 0;
    for (const json& m : doc["materials"]) {
        const double opacity = m["pbrMetallicRoughness"]["baseColorFactor"][3].get<double>();
        if (m.value("alphaMode", "") == "MASK") {
            ++masks;
            CHECK(std::abs(m.value("alphaCutoff", 0.5) - 0.3) < 1e-6 && std::abs(opacity - 0.9) < 1e-6);
        } else if (m.value("alphaMode", "") == "BLEND") {
            ++blends;
            CHECK(std::abs(opacity - 0.25) < 1e-6);
        }
    }
    CHECK(masks == 1 && blends == 1);
    write(work_folder() / "alpha.glb", glb);
    CommandProcessor q;
    q.set_export_directory(work_folder());
    const CommandResult r = q.execute("import_gltf", {{"path", "alpha.glb"}});
    print_failure(r);
    for (const Scene* scene : {&q.scene()}) {
        const Object* leaf = scene->find_by_name("Leaf");
        const Object* veil = scene->find_by_name("Veil");
        CHECK(leaf && leaf->material.alpha_mode == AlphaMode::Mask && std::abs(leaf->material.alpha_cutoff - 0.3f) < 1e-6f &&
              std::abs(leaf->material.opacity - 0.9f) < 1e-6f && leaf->material.image && leaf->material.image->has_transparency());
        CHECK(veil && veil->material.alpha_mode == AlphaMode::Blend && std::abs(veil->material.opacity - 0.25f) < 1e-6f);
    }

    const Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    const Object* leaf = reopened.find_by_name("Leaf");
    const Object* veil = reopened.find_by_name("Veil");
    CHECK(leaf && leaf->material.alpha_mode == AlphaMode::Mask && std::abs(leaf->material.alpha_cutoff - 0.3f) < 1e-6f &&
          std::abs(leaf->material.opacity - 0.9f) < 1e-6f);
    CHECK(veil && veil->material.alpha_mode == AlphaMode::Blend && std::abs(veil->material.opacity - 0.25f) < 1e-6f);
    io::LiveSceneReader reader;
    const Scene live = reader.read(io::LiveSceneWriter().write(p.scene())).scene;
    CHECK(live.find_by_name("Veil") && live.find_by_name("Veil")->material.alpha_mode == AlphaMode::Blend);
}

void test_scatter_on_ball() {
    test::context = "scatter tilted to a ball";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Crown"}, {"radius", 1}, {"location", {0, 0, 3}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Leaf"}, {"size", 0.1}, {"location", {0, 0, -5}}}).ok);
    const CommandResult r = p.execute("scatter_objects", {{"source", "Leaf"}, {"target", "Crown"}, {"count", 600}, {"max_slope", 180},
                                                          {"align_to_normal", true}, {"uncovered_only", false}, {"avoid_objects", false}, {"keep_apart", false}});
    print_failure(r);
    CHECK(r.ok);
    // By area, a ball's band within a third of its radius of the middle holds a third of it.
    int middle_band = 0, placed = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Leaf.", 0) != 0) continue;
        ++placed;
        if (std::abs(p.scene().world_matrix(o)[3].z - 3.0f) < 1.0f / 3.0f) ++middle_band;
    }
    std::printf("    %d of %d copies around the middle third of the ball\n", middle_band, placed);
    CHECK(placed == 600 && middle_band > placed / 4);
}

void test_modifiers_kept_when_moved() {
    test::context = "modifier results kept when objects move";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ball"}, {"type", "subdivision"}, {"levels", 2}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Half"}, {"location", {3, 0, 1}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Half"}, {"type", "mirror"}, {"axes", {"x"}}}).ok);
    const auto shown = [&](const char* name) { return p.scene().find_by_name(name)->shown_mesh(); };
    const std::shared_ptr<const Mesh> ball = shown("Ball"), half = shown("Half");
    // Moving and turning a subdivided ball keeps its shape: the same mesh, not made again.
    CHECK(p.execute("set_transform", {{"name", "Ball"}, {"location", {1, 2, 3}}, {"rotation", {0, 0, 45}}}).ok);
    CHECK(shown("Ball") == ball);
    // Its size does change it.
    CHECK(p.execute("set_transform", {{"name", "Ball"}, {"scale", {2, 1, 1}}}).ok);
    CHECK(shown("Ball") != ball);
    // A mirror's plane is in the world: moving the mirrored object changes what it shows.
    CHECK(p.execute("set_transform", {{"name", "Half"}, {"location", {4, 0, 1}}}).ok);
    CHECK(shown("Half") != half);
}

// A bevel far too fine for a stretched object (fuzzing found 1 cm on a 500 m box) stops with a
// message instead of making millions of triangles and taking minutes.
void test_bevel_too_fine() {
    test::context = "bevel too fine for the object's size";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {2, 1, 0.1}}, {"bevel", 0.02}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Table"}, {"type", "bevel"}, {"width", 0.01}}).ok);
    const auto start = std::chrono::steady_clock::now();
    CHECK(p.execute("set_transform", {{"name", "Table"}, {"scale", {-273, -1, 417}}}).ok);
    const Object* table = p.scene().find_by_name("Table");
    CHECK(table->shown_mesh()->triangle_count() < 10'000);
    CHECK(!table->modifiers.empty() && table->modifiers[0].error.find("too small") != std::string::npos);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 20.0);
    // A moderate stretch still bevels.
    CHECK(p.execute("set_transform", {{"name", "Table"}, {"scale", {3, 1, 4}}}).ok);
    CHECK(table->modifiers[0].error.empty());
}

// Smooth normals around a vertex shared by many faces (the middle of a big fan) are worked out
// once per normal, not once per corner: right and quick.
void test_big_fan() {
    test::context = "smooth normals of a big fan";
    ops::SharedVertexMesh fan;
    const std::uint32_t n = 40'000;
    fan.positions.push_back({0, 0, 0});
    for (std::uint32_t i = 0; i < n; ++i) {
        const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(n);
        fan.positions.push_back({std::cos(a), std::sin(a), 0});
    }
    for (std::uint32_t i = 0; i < n; ++i) fan.indices.insert(fan.indices.end(), {0, 1 + i, 1 + (i + 1) % n});
    const auto start = std::chrono::steady_clock::now();
    const Mesh smooth = ops::with_auto_smooth_normals(fan, 30.0f, true);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 5.0);
    CHECK(smooth.positions.size() == n + 1);
    bool up = true;
    for (const glm::vec3& normal : smooth.normals) up = up && normal.z > 0.9999f;
    CHECK(up);
}

}  // namespace

void run_phase38_tests() {
    test_bevel_too_fine();
    test_big_fan();
    test_modifiers_kept_when_moved();
    test_filter();
    test_cutout_render();
    test_blend_render();
    test_arguments();
    test_files();
    test_scatter_on_ball();
}
