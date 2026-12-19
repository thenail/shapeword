// Phase 39: volumes. Smoke, clouds, glowing gas and liquid in glass as media inside objects; fog
// that thins with height; scattering that favors a direction (Henyey-Greenstein).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p39";
    std::filesystem::create_directories(dir);
    return dir;
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
}

render::RenderSettings settings(int samples) {
    render::RenderSettings s;
    s.width = 32;
    s.height = 32;
    s.samples = samples;
    s.denoise = false;
    s.adaptive = false;
    s.threads = 2;
    return s;
}

// The Standard view transform encodes with a plain 2.2 gamma (not the sRGB curve).
float linear(std::uint8_t v) {
    return std::pow(static_cast<float>(v) / 255.0f, 2.2f);
}

// The mean linear green over the middle `half` x `half` pixels.
double middle(const render::RenderResult& r, int half) {
    double sum = 0.0;
    int n = 0;
    for (int y = r.height / 2 - half / 2; y < r.height / 2 + half / 2; ++y) {
        for (int x = r.width / 2 - half / 2; x < r.width / 2 + half / 2; ++x) {
            sum += linear(r.rgb[(static_cast<std::size_t>(y) * r.width + x) * 3 + 1]);
            ++n;
        }
    }
    return sum / n;
}

void run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    print_failure(r);
}

// Darkness all around; a camera at `from` looking at `to`.
void dark_stage(CommandProcessor& p, const json& from, const json& to) {
    run(p, "set_environment", {{"ambient", 0}, {"sun_strength", 0}, {"background", "#000000"}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", from}, {"look_at", to}, {"lens", 50}});
}

// A glowing panel at y = 3 facing the camera: radiance 0.5 (linear) everywhere on it.
void panel(CommandProcessor& p) {
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Panel"}, {"size", 12}, {"location", {0, 3, 1}}, {"rotation", {90, 0, 0}},
                                {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 0.5}});
}

// A black volume (it only absorbs) lets through exactly exp(-density * depth).
void test_absorption() {
    test::context = "volumes: absorption";
    CommandProcessor p;
    dark_stage(p, {0, -4, 1}, {0, 3, 1});
    panel(p);
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Ink"}, {"size", 1}, {"location", {0, 0, 1}}, {"color", "#000000"}});
    run(p, "set_material", {{"names", {"Ink"}}, {"volume_density", 1.0}});
    const double through = middle(render::render(p.scene(), settings(128)), 4);
    CHECK(std::abs(through - 0.5 * std::exp(-1.0)) < 0.01);
    std::printf("    through 1 m of density 1: %.4f (exact %.4f)\n", through, 0.5 * std::exp(-1.0));
    // The surface itself is not there: without the volume nothing is in the way.
    run(p, "set_material", {{"names", {"Ink"}}, {"volume_density", 0.0}});
    CHECK(middle(render::render(p.scene(), settings(8)), 4) < 0.01);  // now an opaque black cube
}

// A glowing volume that absorbs gives emission * (1 - exp(-density * depth)) / density.
void test_glow() {
    test::context = "volumes: glow";
    CommandProcessor p;
    dark_stage(p, {0, -4, 1}, {0, 3, 1});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Gas"}, {"size", 1}, {"location", {0, 0, 1}}, {"color", "#000000"},
                                {"emission", "#ffffff"}, {"emission_strength", 0.5}});
    run(p, "set_material", {{"names", {"Gas"}}, {"volume_density", 1.0}});
    const double glow = middle(render::render(p.scene(), settings(256)), 4);
    const double exact = 0.5 * (1.0 - std::exp(-1.0));
    CHECK(std::abs(glow - exact) < 0.012);
    std::printf("    glow of 1 m: %.4f (exact %.4f)\n", glow, exact);
}

// Fog that thins with height: looking level through black fog at two heights, the panel is dimmed
// by exp(-fog * exp(-z / height) * distance). Camera rays start at the clip distance, 0.1 m out, as
// in Blender: the panel 7 m away is seen through 6.9 m of fog.
void test_ground_fog() {
    test::context = "volumes: ground fog";
    for (const double z : {0.5, 2.0}) {
        CommandProcessor p;
        dark_stage(p, {0, -4, z}, {0, 3, z});
        panel(p);
        // The fog fills the box around the objects: this reaches past the camera.
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Back"}, {"size", 0.2}, {"location", {5, -4.5, 0.1}}});
        run(p, "set_environment", {{"fog", 0.5}, {"fog_height", 1.0}, {"fog_color", "#000000"}});
        const double seen = middle(render::render(p.scene(), settings(128)), 4);
        const double exact = 0.5 * std::exp(-0.5 * std::exp(-z) * 6.9);
        CHECK(std::abs(seen - exact) < 0.012);
        std::printf("    level through ground fog at %.1f m: %.4f (exact %.4f)\n", z, seen, exact);
    }
}

// Sunlight through ground fog: the floor gets exactly the share the fog lets through above it.
void test_fog_shadow() {
    test::context = "volumes: sunlight through ground fog";
    double lit[2] = {0.0, 0.0};
    for (int fog = 0; fog < 2; ++fog) {
        CommandProcessor p;
        run(p, "set_environment", {{"ambient", 0}, {"sun_strength", 1}, {"sun_direction", {0, 0, 1}}, {"background", "#000000"}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.001, 0.5}}, {"look_at", {0, 0, 0}}, {"lens", 50}});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}, {"color", "#808080"}, {"roughness", 1}});
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "Top"}, {"size", 0.1}, {"location", {8, 8, 2.95}}});
        if (fog) run(p, "set_environment", {{"fog", 0.5}, {"fog_height", 1.0}, {"fog_color", "#000000"}});
        lit[fog] = middle(render::render(p.scene(), settings(32)), 4);
    }
    // Up from the floor to the box's top at 3 m, and from the floor up to where camera rays start,
    // 0.1 m below the camera at 0.5 m.
    const double sun = std::exp(-0.5 * (1.0 - std::exp(-3.0))), eye = std::exp(-0.5 * (1.0 - std::exp(-0.4)));
    CHECK(lit[0] > 0.02 && std::abs(lit[1] / lit[0] - sun * eye) < 0.02);
    std::printf("    sunlit floor under ground fog: %.4f of its light (exact %.4f)\n", lit[1] / lit[0], sun * eye);
}

// A noisy volume: camera rays (delta tracking) and shadow rays (ratio tracking) let the same share
// through, measured along the same vertical line through a black slab of noise.
void test_noise_tracking() {
    test::context = "volumes: noise seen and in shadows";
    const auto slab = [](CommandProcessor& p) {
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Slab"}, {"dimensions", {20, 20, 1}}, {"location", {0, 0, 1.5}}, {"color", "#000000"}});
        run(p, "set_material", {{"names", {"Slab"}}, {"volume_density", 3.0}, {"volume_noise", 1.0}, {"volume_noise_size", 1.0}});
    };
    // Looking up through it at a glowing ceiling.
    double seen[2] = {0.0, 0.0};
    for (int with = 0; with < 2; ++with) {
        CommandProcessor p;
        dark_stage(p, {0, 0, 0.5}, {0, 0.001, 3});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Ceiling"}, {"size", 30}, {"location", {0, 0, 3}}, {"rotation", {180, 0, 0}},
                                    {"color", "#000000"}, {"emission", "#ffffff"}, {"emission_strength", 0.5}});
        if (with) slab(p);
        seen[with] = middle(render::render(p.scene(), settings(256)), 4);
    }
    // A floor lit by the sun straight down through it.
    double lit[2] = {0.0, 0.0};
    for (int with = 0; with < 2; ++with) {
        CommandProcessor p;
        run(p, "set_environment", {{"ambient", 0}, {"sun_strength", 1}, {"sun_direction", {0, 0, 1}}, {"background", "#000000"}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.001, 0.5}}, {"look_at", {0, 0, 0}}, {"lens", 50}});
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 30}, {"color", "#808080"}, {"roughness", 1}});
        if (with) slab(p);
        lit[with] = middle(render::render(p.scene(), settings(256)), 4);
    }
    const double by_camera = seen[1] / seen[0], by_shadow = lit[1] / lit[0];
    CHECK(by_camera > 0.05 && by_camera < 0.95);  // the noise lets some through, not all
    CHECK(std::abs(by_camera - by_shadow) < 0.03);
    std::printf("    through noise: %.4f seen, %.4f in shadow\n", by_camera, by_shadow);
}

void test_arguments() {
    test::context = "volumes: arguments";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Smoke"}});
    run(p, "set_material", {{"names", {"Smoke"}}, {"volume_density", 2}, {"volume_anisotropy", 0.4}, {"volume_noise", 0.8}, {"volume_noise_size", 0.5}});
    const Material& m = p.scene().find_by_name("Smoke")->material;
    CHECK(m.volume_density == 2.0f && m.volume_anisotropy == 0.4f && m.volume_noise == 0.8f && m.volume_noise_size == 0.5f);
    CHECK(m.volume_only());
    const json scene = p.execute("get_scene", json::object()).data;
    bool described = false;
    for (const json& o : scene.at("objects")) {
        if (o.at("name") == "Smoke") described = o.contains("volume") && o.at("volume").at("density") == 2.0 && o.at("volume").at("noise") == 0.8;
    }
    CHECK(described);
    for (const json& bad : {json{{"names", {"Smoke"}}, {"volume_density", -1}}, json{{"names", {"Smoke"}}, {"volume_density", 5000}},
                            json{{"names", {"Smoke"}}, {"volume_anisotropy", 1}}, json{{"names", {"Smoke"}}, {"volume_noise", 2}},
                            json{{"names", {"Smoke"}}, {"volume_noise_size", 0}}}) {
        CHECK(!p.execute("set_material", bad).ok);
    }
    // Glass filled with a volume keeps its surface.
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Glass"}, {"transmission", 1}});
    run(p, "set_material", {{"names", {"Glass"}}, {"volume_density", 0.5}});
    CHECK(p.scene().find_by_name("Glass")->material.is_volume() && !p.scene().find_by_name("Glass")->material.volume_only());
    // An open surface has no inside: a warning.
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Sheet"}});
    const CommandResult open = p.execute("set_material", {{"names", {"Sheet"}}, {"volume_density", 1}});
    CHECK(open.ok && open.data.contains("warnings"));
    // A preset is a whole new look: no volume.
    run(p, "set_material", {{"names", {"Smoke"}}, {"material", "gold"}});
    CHECK(!p.scene().find_by_name("Smoke")->material.is_volume());
    // The fog's new settings.
    run(p, "set_environment", {{"fog", 0.2}, {"fog_height", 3}, {"fog_anisotropy", 0.5}});
    CHECK(p.scene().environment().fog_height == 3.0f && p.scene().environment().fog_anisotropy == 0.5f);
    CHECK(!p.execute("set_environment", {{"fog_anisotropy", 0.99}}).ok);
    CHECK(!p.execute("set_environment", {{"fog_height", -1}}).ok);
    const json env = p.execute("get_scene", json::object()).data.at("environment");
    CHECK(env.at("fog").at("height") == 3.0 && env.at("fog").at("anisotropy") == 0.5);
    // A floating cloud is not a mistake.
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Cloud"}, {"location", {0, 0, 8}}});
    run(p, "set_material", {{"names", {"Cloud"}}, {"volume_density", 3}, {"volume_noise", 1}});
    const json check = p.execute("check_scene", json::object()).data;
    CHECK(check.dump().find("Cloud") == std::string::npos);
}

void test_files() {
    test::context = "volumes: scene files and glTF";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Smoke"}, {"color", "#c0c0c0"}});
    run(p, "set_material", {{"names", {"Smoke"}}, {"volume_density", 2}, {"volume_anisotropy", -0.3}, {"volume_noise", 0.6}, {"volume_noise_size", 2}});
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Glass"}, {"location", {3, 0, 0}}, {"transmission", 1}});
    run(p, "set_material", {{"names", {"Glass"}}, {"volume_density", 0.5}});
    run(p, "set_environment", {{"fog", 0.2}, {"fog_height", 3}, {"fog_anisotropy", 0.5}});
    const auto same = [](const Scene& s) {
        const Material& a = s.find_by_name("Smoke")->material;
        const Material& b = s.find_by_name("Glass")->material;
        return a.volume_density == 2.0f && a.volume_anisotropy == -0.3f && a.volume_noise == 0.6f && a.volume_noise_size == 2.0f &&
               a.volume_only() && b.volume_density == 0.5f && b.transmission == 1.0f;
    };
    const Scene saved = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    CHECK(same(saved));
    CHECK(saved.environment().fog_height == 3.0f && saved.environment().fog_anisotropy == 0.5f);
    // glTF has no volumes: a see-through stand-in, and the settings in extras come back in Shapeword.
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    const std::string text(glb.begin(), glb.end());
    CHECK(text.find("shapeword_volume") != std::string::npos && text.find("BLEND") != std::string::npos);
    {
        std::ofstream out(work_folder() / "volumes.glb", std::ios::binary);
        out.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
    }
    CommandProcessor q;
    q.set_export_directory(work_folder());
    const CommandResult r = q.execute("import_gltf", {{"path", "volumes.glb"}});
    CHECK(r.ok);
    print_failure(r);
    if (q.scene().find_by_name("Smoke") && q.scene().find_by_name("Glass")) {
        CHECK(same(q.scene()));
        CHECK(q.scene().find_by_name("Smoke")->material.alpha_mode == AlphaMode::Opaque);
    } else {
        CHECK(false);
    }
}

}  // namespace

// Found by the fuzzer: a shape key pulled with a short 'at' read past the end of the array.
void test_bad_pull() {
    test::context = "shape keys: a malformed pull";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}});
    for (const json& pull : {json{{"at", json::array()}, {"by", {0, 0, 1}}, {"radius", 1}}, json{{"at", {0, 0}}, {"by", {0, 0, 1}}, {"radius", 1}},
                             json{{"at", {0, 0, 1}}, {"by", {1}}, {"radius", 1}}, json{{"at", {0, 0, 1}}, {"by", {0, 0, 1}}}, json::array()}) {
        const CommandResult r = p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Dent"}, {"pull", pull}});
        CHECK(!r.ok && r.data.contains("error"));
    }
    CHECK(p.execute("create_shape_key", {{"name", "Ball"}, {"key", "Dent"}, {"pull", {{"at", {0, 0, 1}}, {"by", {0, 0, -0.2}}, {"radius", 0.5}}}}).ok);
}

void run_phase39_tests() {
    test_bad_pull();
    test_arguments();
    test_files();
    test_absorption();
    test_glow();
    test_ground_fog();
    test_fog_shadow();
    test_noise_tracking();
}
