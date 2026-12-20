// Phase 16: scattering multi-part objects, the conform modifier, glass that stays clear through many
// surfaces, ease_in/ease_out keys and animated GIFs.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/animation.hpp"
#include "shapeword/io/gif.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/ops/scene_query.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void test_scatter_with_parts() {
    test::context = "scatter with attached parts";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 20}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Trunk"}, {"radius", 0.1}, {"depth", 2}, {"location", {40, 0, 1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Crown"}, {"radius", 0.8}, {"location", {40, 0, 2.5}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Crown"}}, {"parent", "Trunk"}}).ok);
    const CommandResult r = p.execute("scatter_objects", {{"source", "Trunk"}, {"target", "Ground"}, {"count", 12}, {"seed", 3}, {"min_distance", 2}, {"hide_source", true}});
    CHECK(r.ok && r.data.value("placed", 0) == 12);
    const Scene& scene = p.scene();
    int trunks = 0, crowns = 0;
    bool attached = true, resting = true;
    for (const Object& o : scene.objects()) {
        if (o.id == scene.find_by_name("Trunk")->id || o.id == scene.find_by_name("Crown")->id) continue;
        if (!o.mesh) continue;  // the scatter group
        if (o.name.rfind("Trunk", 0) == 0) {
            ++trunks;
            const std::vector<ObjectId> kids = scene.children(o.id);
            attached = attached && kids.size() == 1;
            if (kids.size() != 1) continue;
            const Object& crown = *scene.find(kids[0]);
            // The crown keeps its place on its trunk: 1.5 m above the trunk's middle, times its size.
            const glm::vec3 trunk_at(scene.world_matrix(o)[3]), crown_at(scene.world_matrix(crown)[3]);
            const float size = glm::length(glm::vec3(scene.world_matrix(o)[0]));
            attached = attached && test::approx(crown_at - trunk_at, glm::vec3(0, 0, 1.5f * size), 1e-3f) && crown.visible;
            resting = resting && std::abs(scene.world_bounds(o).min.z) < 1e-3f;
        }
        if (o.name.rfind("Crown", 0) == 0) ++crowns;
    }
    CHECK(trunks == 12 && crowns == 12);
    CHECK(attached);
    CHECK(resting);
    CHECK(!scene.find_by_name("Trunk")->visible && !scene.find_by_name("Crown")->visible);

    // An empty parent holding the parts scatters too.
    CHECK(p.execute("clear_scene", json::object()).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 20}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Part"}, {"size", 0.5}, {"location", {40, 0, 0.25}}}).ok);
    p.scene();  // the group empty is made by scatter itself; use a scatter group as an empty parent
    CHECK(p.execute("scatter_objects", {{"source", "Part"}, {"target", "Ground"}, {"count", 1}, {"group", "Holder"}}).ok);
    const CommandResult again = p.execute("scatter_objects", {{"source", "Holder"}, {"target", "Ground"}, {"count", 3}, {"seed", 5}});
    CHECK(again.ok && again.data.value("placed", 0) == 3);
    // Too many parts for one scatter is refused, not attempted.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Big"}, {"location", {60, 0, 1}}}).ok);
    for (int i = 0; i < 20; ++i) {
        CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Bit"}, {"size", 0.1}, {"location", {60, 0, 3}}}).ok);
    }
    std::vector<std::string> bits;
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Bit", 0) == 0) bits.push_back(o.name);
    }
    CHECK(p.execute("set_parent", {{"names", bits}, {"parent", "Big"}}).ok);
    CHECK(!p.execute("scatter_objects", {{"source", "Big"}, {"target", "Ground"}, {"count", 5000}}).ok);
}

void test_conform() {
    test::context = "conform modifier";
    CommandProcessor p;
    // Sloped, bumpy ground and a thin strip floating above it.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Hill"}, {"size", 10}, {"rotation", {8, 0, 0}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Hill"}, {"type", "subdivision"}, {"levels", 4}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Hill"}, {"type", "displace"}, {"strength", 0.3}, {"size", 2}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Path"}, {"dimensions", {6, 1, 0.05}}, {"location", {0, 0, 3}}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "Path"}, {"type", "conform"}}).ok);  // needs a target
    CHECK(!p.execute("add_modifier", {{"name", "Path"}, {"type", "conform"}, {"object", "Path"}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "Path"}, {"type", "conform"}, {"object", "Hill"}, {"direction", {0, 0, 0}}}).ok);
    const CommandResult added = p.execute("add_modifier", {{"name", "Path"}, {"type", "conform"}, {"object", "Hill"}, {"gap", 0.01}});
    CHECK(added.ok);
    if (!added.ok) std::fprintf(stderr, "  conform: %s\n", added.data.dump().c_str());
    const Scene& scene = p.scene();
    const Object& path = *scene.find_by_name("Path");
    CHECK(path.shown_mesh() && path.shown_mesh()->vertex_count() > path.mesh->vertex_count());  // refined to bend
    // Its underside lies on the hill everywhere, 1 cm up, and it keeps its 5 cm thickness.
    const ops::SceneGeometry hill(scene, [&](const Object& o) { return o.name == "Hill"; });
    const glm::mat4 world = scene.world_matrix(path);
    // Every vertex is between the underside (1 cm up) and the top (6 cm up); wall vertices made by
    // splitting edges sit in between. Both faces are at their exact heights.
    int bottom = 0, top = 0, outside = 0;
    const Mesh& shown = *path.shown_mesh();
    for (const glm::vec3& v : shown.positions) {
        const glm::vec3 w(world * glm::vec4(v, 1.0f));
        const auto down = hill.cast(w + glm::vec3(0, 0, 5), {0, 0, -1}, 100.0f);
        if (!down) continue;
        const float height = w.z - down->point.z;
        if (std::abs(height - 0.01f) < 2e-3f) ++bottom;
        else if (std::abs(height - 0.06f) < 2e-3f) ++top;
        else if (height < 0.008f || height > 0.062f) ++outside;
    }
    CHECK(outside == 0);
    CHECK(bottom > 200 && top > 200);
    // It follows the hill when the hill moves, and survives saving.
    CHECK(p.execute("set_transform", {{"name", "Hill"}, {"location", {0, 0, 1}}}).ok);
    const Bounds moved = p.scene().world_bounds(*p.scene().find_by_name("Path"));
    CHECK(moved.min.z > 0.4f);
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase16_conform";
    std::filesystem::create_directories(dir);
    p.set_export_directory(dir);
    CHECK(p.execute("save_scene", {{"path", "c.shapeword"}, {"overwrite", true}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "c.shapeword"}}).ok);
    const Object* reopened = q.scene().find_by_name("Path");
    CHECK(reopened && reopened->modifiers.size() == 1 && reopened->modifiers[0].type == ModifierType::Conform &&
          reopened->modifiers[0].error.empty() && test::approx(reopened->modifiers[0].gap, 0.01f));
    std::filesystem::remove_all(dir);
    // Deleting the target reports why instead of failing silently.
    CHECK(p.execute("delete_objects", {{"names", {"Hill"}}}).ok);
    const Object& orphan = *p.scene().find_by_name("Path");
    CHECK(!orphan.modifiers[0].error.empty());

    // Lettering pressed sideways onto a round bottle hugs its curve.
    CommandProcessor b;
    CHECK(b.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Bottle"}, {"radius", 0.1}, {"depth", 0.3}, {"segments", 64}, {"location", {0, 0, 0.15}}}).ok);
    CHECK(b.execute("create_primitive", {{"shape", "box"}, {"name", "Label"}, {"dimensions", {0.12, 0.004, 0.05}}, {"location", {0, -0.2, 0.15}}}).ok);
    CHECK(b.execute("add_modifier", {{"name", "Label"}, {"type", "conform"}, {"object", "Bottle"}, {"direction", {0, 1, 0}}}).ok);
    const Object& label = *b.scene().find_by_name("Label");
    const glm::mat4 lw = b.scene().world_matrix(label);
    float closest = 1.0f, farthest = 0.0f;
    for (const glm::vec3& v : label.shown_mesh()->positions) {
        const glm::vec3 w(lw * glm::vec4(v, 1.0f));
        const float r = glm::length(glm::vec2(w.x, w.y));
        closest = std::min(closest, r);
        farthest = std::max(farthest, r);
    }
    CHECK(closest > 0.0995f && closest < 0.1005f);  // touching, not inside
    CHECK(farthest < 0.1045f);                         // the 4 mm stays 4 mm (plus the cylinder's facets)
}

void test_glass_layers() {
    test::context = "glass through many surfaces";
    // Six panes of clear glass (twelve surfaces) between the camera and a bright studio.
    CommandProcessor p;
    for (int i = 0; i < 6; ++i) {
        CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Pane"}, {"dimensions", {2, 0.02, 2}}, {"location", {0, 0.1 * i, 1}},
                                              {"transmission", 1}, {"roughness", 0}, {"ior", 1.5}, {"color", "#ffffff"}}).ok);
    }
    CHECK(p.execute("set_environment", {{"sky", "studio"}, {"show_sky", true}, {"sun_strength", 0}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -3, 1}}, {"look_at", {0, 0, 1}}, {"lens", 200}}).ok);
    render::RenderSettings settings;
    settings.width = 16;
    settings.height = 16;
    settings.samples = 16;
    settings.denoise = false;
    const render::RenderResult through = render::render(p.scene(), settings);
    CHECK(p.execute("delete_objects", {{"names", {"Pane", "Pane.001", "Pane.002", "Pane.003", "Pane.004", "Pane.005"}}}).ok);
    const render::RenderResult open = render::render(p.scene(), settings);
    double a = 0.0, b = 0.0;
    for (std::size_t i = 0; i < through.rgb.size(); ++i) {
        a += through.rgb[i];
        b += open.rgb[i];
    }
    // Each surface reflects about 4%, so twelve keep well over half the light; before glass had its
    // own allowance the paths stopped after six surfaces and the panes looked nearly black.
    CHECK(a > 0.55 * b);
    if (!(a > 0.55 * b)) std::fprintf(stderr, "  through glass %.1f vs open %.1f\n", a / through.rgb.size(), b / open.rgb.size());
}

void test_easing() {
    test::context = "ease_in and ease_out";
    std::vector<Keyframe> keys;
    set_keyframe(keys, {0.0f, glm::vec3(0.0f), Interpolation::EaseIn});
    set_keyframe(keys, {1.0f, glm::vec3(4.0f), Interpolation::EaseOut});
    set_keyframe(keys, {2.0f, glm::vec3(0.0f), Interpolation::Linear});
    CHECK(test::approx(sample(keys, 0.5f, glm::vec3(0.0f)).x, 1.0f));   // falling: a quarter of the way at half time
    CHECK(test::approx(sample(keys, 1.5f, glm::vec3(0.0f)).x, 1.0f));   // rising back: three quarters done
    CHECK(test::approx(sample(keys, 1.0f, glm::vec3(0.0f)).x, 4.0f));
    CHECK(std::string(to_string(Interpolation::EaseIn)) == "ease_in" && std::string(to_string(Interpolation::EaseOut)) == "ease_out");
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Ball"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Ball"}, {"time", 0}, {"location", {0, 0, 2}}, {"interpolation", "ease_in"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Ball"}, {"time", 1}, {"location", {0, 0, 0}}, {"interpolation", "ease_out"}}).ok);
    CHECK(!p.execute("set_keyframe", {{"name", "Ball"}, {"time", 2}, {"location", {0, 0, 1}}, {"interpolation", "bouncy"}}).ok);
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase16_ease";
    std::filesystem::create_directories(dir);
    p.set_export_directory(dir);
    CHECK(p.execute("save_scene", {{"path", "e.shapeword"}, {"overwrite", true}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "e.shapeword"}}).ok);
    const Object* ball = q.scene().find_by_name("Ball");
    CHECK(ball && ball->animation.location.size() == 2 && ball->animation.location[0].interpolation == Interpolation::EaseIn &&
          ball->animation.location[1].interpolation == Interpolation::EaseOut);
    std::filesystem::remove_all(dir);
}

// A plain GIF LZW decoder, to check the encoder against.
std::vector<std::uint8_t> decode_lzw(const std::vector<std::uint8_t>& blocks) {
    std::vector<std::uint8_t> data;
    for (std::size_t i = 0; i < blocks.size() && blocks[i] != 0;) {
        const std::size_t n = blocks[i];
        data.insert(data.end(), blocks.begin() + static_cast<std::ptrdiff_t>(i + 1), blocks.begin() + static_cast<std::ptrdiff_t>(i + 1 + n));
        i += n + 1;
    }
    const int min_size = 8;
    const std::uint32_t clear = 256, end = 257;
    std::vector<std::vector<std::uint8_t>> table;
    auto reset = [&] {
        table.assign(258, {});
        for (int c = 0; c < 256; ++c) table[static_cast<std::size_t>(c)] = {static_cast<std::uint8_t>(c)};
    };
    reset();
    int size = min_size + 1;
    std::size_t bit = 0;
    std::vector<std::uint8_t> out, previous;
    bool have_previous = false;
    for (;;) {
        if (bit + static_cast<std::size_t>(size) > data.size() * 8) break;
        std::uint32_t code = 0;
        for (int k = 0; k < size; ++k, ++bit) code |= ((data[bit / 8] >> (bit % 8)) & 1u) << k;
        if (code == clear) {
            reset();
            size = min_size + 1;
            have_previous = false;
            continue;
        }
        if (code == end) break;
        std::vector<std::uint8_t> entry;
        if (code < table.size()) entry = table[code];
        else if (have_previous && code == table.size()) {
            entry = previous;
            entry.push_back(previous[0]);
        } else {
            return {};  // corrupt
        }
        out.insert(out.end(), entry.begin(), entry.end());
        if (have_previous && table.size() < 4096) {
            std::vector<std::uint8_t> added = previous;
            added.push_back(entry[0]);
            table.push_back(added);
            if (table.size() == (std::size_t{1} << size) && size < 12) ++size;
        }
        previous = entry;
        have_previous = true;
    }
    return out;
}

void test_gif(const std::filesystem::path& dir) {
    test::context = "animated GIF";
    std::mt19937 random(7);
    for (const std::size_t n : {std::size_t(0), std::size_t(1), std::size_t(5000), std::size_t(70000)}) {
        std::vector<std::uint8_t> indices(n);
        // Runs and noise, so the table fills up and starts over.
        for (std::size_t i = 0; i < n; ++i) indices[i] = static_cast<std::uint8_t>((i / 37) % 3 == 0 ? random() % 256 : (i / 11) % 7);
        CHECK(decode_lzw(io::gif_lzw(indices)) == indices);
    }

    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"rotation", {0, 0, 0}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 1}, {"rotation", {0, 0, 90}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {5, -5, 4}}, {"look_at", {0, 0, 0}}}).ok);
    const json args = {{"width", 40}, {"height", 30}, {"samples", 2}, {"frame_start", 0}, {"frame_end", 3}, {"fps", 4},
                       {"path", "spin_####.png"}, {"gif", true}};
    const CommandResult r = p.execute("render_image", args);
    CHECK(r.ok);
    const std::filesystem::path gif = dir / "spin.gif";
    CHECK(std::filesystem::exists(gif) && r.data.contains("gif"));
    std::ifstream in(gif, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(bytes.size() > 800 && std::string(bytes.begin(), bytes.begin() + 6) == "GIF89a" && bytes.back() == 0x3B);
    CHECK(bytes.size() > 8 && bytes[6] == 40 && bytes[8] == 30);
    std::size_t frames = 0;
    for (std::size_t i = 0; i + 3 < bytes.size(); ++i) frames += bytes[i] == 0x21 && bytes[i + 1] == 0xF9 && bytes[i + 2] == 0x04;
    CHECK(frames == 4);
    CHECK(!std::filesystem::exists(dir / "spin.gif.partial"));
    // Not replaced without overwrite; refused for a single image.
    CHECK(!p.execute("render_image", args).ok);
    CHECK(!p.execute("render_image", {{"width", 40}, {"height", 30}, {"samples", 1}, {"gif", true}}).ok);
}

void test_lamp_highlights() {
    test::context = "lamps seen through glass and in mirrors";
    // A lamp straight ahead in the dark: the camera does not see lamps (as in Blender), but through a
    // pane of clear glass, which cannot sample a tiny light, the lamp's sphere shows.
    const auto center = [](CommandProcessor& p) {
        render::RenderSettings settings;
        settings.width = 16;
        settings.height = 16;
        settings.samples = 16;
        settings.denoise = false;
        settings.adaptive = false;
        const render::RenderResult r = render::render(p.scene(), settings);
        const std::size_t i = (8 * 16 + 8) * 3;
        return r.rgb[i] + r.rgb[i + 1] + r.rgb[i + 2];
    };
    CommandProcessor p;
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}, {"background", "#000000"}}).ok);
    CHECK(p.execute("create_light", {{"name", "Bulb"}, {"type", "point"}, {"power", 1000}, {"location", {0, 2, 1}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -3, 1}}, {"look_at", {0, 2, 1}}, {"lens", 300}}).ok);
    CHECK(center(p) < 10);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Pane"}, {"dimensions", {2, 0.02, 2}}, {"location", {0, 0, 1}},
                                          {"transmission", 1}, {"roughness", 0}, {"color", "#ffffff"}}).ok);
    CHECK(center(p) > 600);
    // A mirror turned 45 degrees shows the lamp beside it.
    CommandProcessor m;
    CHECK(m.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}, {"background", "#000000"}}).ok);
    CHECK(m.execute("create_light", {{"name", "Bulb"}, {"type", "point"}, {"power", 1000}, {"location", {3, 0, 1}}}).ok);
    CHECK(m.execute("create_primitive", {{"shape", "box"}, {"name", "Mirror"}, {"dimensions", {2, 0.02, 2}}, {"location", {0, 0, 1}},
                                          {"rotation", {0, 0, 45}}, {"metallic", 1}, {"roughness", 0}, {"color", "#ffffff"}}).ok);
    CHECK(m.execute("create_camera", {{"name", "Cam"}, {"location", {0, -3, 1}}, {"look_at", {0, 0, 1}}, {"lens", 300}}).ok);
    CHECK(center(m) > 600);
}

void test_glass_tint() {
    test::context = "glass tint";
    // A tinted glass cube in front of a white glowing panel: the light through it is tinted by the
    // color once (as in Blender), not once per surface, and dimmed only by the two reflections.
    CommandProcessor p;
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}, {"background", "#000000"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Panel"}, {"size", 4}, {"rotation", {90, 0, 0}}, {"location", {0, 3, 0}},
                                          {"emission", "#ffffff"}, {"emission_strength", 1}, {"color", "#000000"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Glass"}, {"size", 1}, {"transmission", 1}, {"roughness", 0},
                                          {"ior", 1.5}, {"color", "#f0b860"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -6, 0}}, {"look_at", {0, 0, 0}}, {"lens", 200}}).ok);
    render::RenderSettings settings;
    settings.width = 8;
    settings.height = 8;
    settings.samples = 64;
    settings.denoise = false;
    const render::RenderResult r = render::render(p.scene(), settings);
    const std::uint8_t* c = &r.rgb[(4 * 8 + 4) * 3];
    // #f0b860 times 0.92 (two reflections of 4%), in sRGB: about (231, 177, 93); twice tinted gave (217, 126, 35).
    CHECK(std::abs(c[0] - 231) <= 4 && std::abs(c[1] - 177) <= 4 && std::abs(c[2] - 93) <= 4);
    if (!(std::abs(c[1] - 177) <= 4)) std::fprintf(stderr, "  through tinted glass: %d %d %d\n", c[0], c[1], c[2]);
}

void test_light_under_glass() {
    test::context = "light under glass";
    // Two equal glowing panels over a white floor, one of them above a clear pane. Light sampling
    // looks through the pane, and a bounced ray runs through it into the panel as well; counted
    // both ways the floor under the pane came out brighter than the open floor, which no glass can do.
    CommandProcessor p;
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}, {"color", "#ffffff"}, {"roughness", 1}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Pane"}, {"size", 1}, {"scale", {1.5, 3, 0.02}}, {"location", {-1.5, 0, 0.3}},
                                          {"transmission", 1}, {"roughness", 0}, {"ior", 1.5}}).ok);
    for (const float x : {-1.5f, 1.5f}) {  // glowing panels facing down, beside the camera's view
        CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"size", 1}, {"rotation", {180, 0, 0}}, {"location", {x, 1, 0.8}},
                                              {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 2}}).ok);
    }
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 10}}, {"look_at", {0, 0, 0}}, {"lens", 50}}).ok);
    render::RenderSettings settings;
    settings.width = 16;
    settings.height = 8;
    settings.samples = 512;
    settings.denoise = false;
    settings.adaptive = false;  // the same samples everywhere: the two sides are compared
    const render::RenderResult r = render::render(p.scene(), settings);
    auto brightness = [&](int x0, int x1) {
        double sum = 0.0;
        for (int y = 3; y <= 4; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const std::uint8_t* c = &r.rgb[(y * 16 + x) * 3];
                for (int k = 0; k < 3; ++k) sum += test::from_display(c[k] / 255.0f);  // linear light
            }
        }
        return sum;
    };
    const double under = brightness(4, 5), open = brightness(10, 11);
    // The camera looks through the pane too (about 8% reflected away): 0.97 now, 1.00 when doubled.
    CHECK(under <= open * 0.99);
    CHECK(under >= open * 0.8);
    if (!(under <= open * 0.99) || !(under >= open * 0.8)) std::fprintf(stderr, "  under glass %.3f, open %.3f, ratio %.3f\n", under, open, under / open);
}

// The JSON chunk of a .glb file.
json glb_json(const std::vector<std::uint8_t>& glb) {
    const std::uint32_t length = glb[12] | glb[13] << 8 | glb[14] << 16 | static_cast<std::uint32_t>(glb[15]) << 24;
    return json::parse(std::string(glb.begin() + 20, glb.begin() + 20 + length));
}

void test_camera_export_aspect() {
    test::context = "glTF camera aspect";
    Scene scene;
    Object camera;
    camera.type = ObjectType::Camera;
    camera.name = "Cam";
    camera.camera.lens = 50.0f;
    scene.add(std::move(camera));
    const float half_wide = std::atan(18.0f / 50.0f);
    // Landscape: 36 mm across the width, so the vertical angle shrinks with the shape.
    const json wide = glb_json(io::export_glb(scene));
    CHECK(test::approx(wide["cameras"][0]["perspective"]["yfov"].get<float>(), 2.0f * std::atan(std::tan(half_wide) / (16.0f / 9.0f)), 1e-5f));
    // Portrait: 36 mm across the height.
    const json tall = glb_json(io::export_glb(scene, {}, 0.8f));
    CHECK(test::approx(tall["cameras"][0]["perspective"]["yfov"].get<float>(), 2.0f * half_wide, 1e-5f));
    CHECK(test::approx(tall["cameras"][0]["perspective"]["aspectRatio"].get<float>(), 0.8f));
    CHECK(test::throws_invalid_argument([&] { io::export_glb(scene, {}, 0.0f); }));
    CommandProcessor p;
    CHECK(p.execute("create_camera", {{"name", "Cam"}}).ok);
    CHECK(!p.execute("export_gltf", {{"path", "x.glb"}, {"aspect_ratio", 50}}).ok);
}

}  // namespace

void run_phase16_tests() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase16_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    test_scatter_with_parts();
    test_conform();
    test_glass_layers();
    test_easing();
    test_gif(dir);
    test_lamp_highlights();
    test_glass_tint();
    test_light_under_glass();
    test_camera_export_aspect();
    std::filesystem::remove_all(dir);
}
