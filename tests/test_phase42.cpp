// Phase 42: rendering improvements found by comparing with Blender's Cycles. Rough metals keep
// the light plain GGX loses (energy compensation); bounces and the indirect clamp are settings;
// sampling is deterministic with the Sobol sequence; a smooth-shaded ball made of flat triangles
// is lit up to a smooth line, not along its facets (the shadow terminator).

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
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p42";
    std::filesystem::create_directories(dir);
    return dir;
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    std::fflush(stdout);
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    print_failure(r);
    return r;
}

float linear(std::uint8_t v) {
    const float c = static_cast<float>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float at(const render::RenderResult& r, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(r.width) + static_cast<std::size_t>(x)) * 3;
    return (linear(r.rgb[i]) + linear(r.rgb[i + 1]) + linear(r.rgb[i + 2])) / 3.0f;
}

float middle_mean(const render::RenderResult& r, int half) {
    double sum = 0.0;
    int n = 0;
    for (int y = r.height / 2 - half; y < r.height / 2 + half; ++y) {
        for (int x = r.width / 2 - half; x < r.width / 2 + half; ++x) {
            sum += at(r, x, y);
            ++n;
        }
    }
    return static_cast<float>(sum / n);
}

render::RenderSettings settings(int size, int samples) {
    render::RenderSettings s;
    s.width = size;
    s.height = size;
    s.samples = samples;
    s.denoise = false;
    s.adaptive = false;
    s.threads = 2;
    return s;
}

// A uniform grey panorama (Radiance .hdr, flat rows): light of 0.5 from every direction.
std::string grey_panorama() {
    const std::filesystem::path path = work_folder() / "grey.hdr";
    std::ofstream out(path, std::ios::binary);
    out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 4\n";
    for (int i = 0; i < 16; ++i) out.put(static_cast<char>(128)).put(static_cast<char>(128)).put(static_cast<char>(128)).put(static_cast<char>(128));
    return path.string();
}

// A white metal ball in light that is the same from every direction ("white furnace"): a perfect
// mirror shows exactly that light, and so should a rough one, since metal of white color absorbs
// nothing. Plain GGX loses light between the microfacets of rough metal; compensated, it does not.
void test_rough_metal_energy() {
    test::context = "rendering: rough metal energy";
    float brightness[2] = {};
    const float roughness[2] = {0.05f, 0.9f};
    for (int k = 0; k < 2; ++k) {
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"segments", 64}, {"rings", 32}});
        run(p, "set_material", {{"name", "Ball"}, {"color", "#ffffff"}, {"metallic", 1}, {"roughness", roughness[k]}});
        run(p, "set_environment", {{"sky", "image"}, {"image", grey_panorama()}, {"sun_strength", 0}, {"show_sky", true}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -6, 0}}, {"look_at", {0, 0, 0}}});
        ops::evaluate_modifiers(p.scene());
        const render::RenderResult r = render::render(p.scene(), settings(24, 64));
        brightness[k] = middle_mean(r, 3);
    }
    std::printf("  white metal in even light: mirror %.3f, rough %.3f\n", brightness[0], brightness[1]);
    CHECK(brightness[0] > 0.3f);
    CHECK(std::abs(brightness[1] / brightness[0] - 1.0f) < 0.06f);
}

void test_bounces_and_clamp() {
    test::context = "rendering: bounces and clamp";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -6, 2}}, {"look_at", {0, 0, 0}}});
    const std::string path = (work_folder() / "box.png").string();
    const CommandResult r = run(p, "render_image", {{"path", path}, {"width", 32}, {"height", 24}, {"samples", 4}, {"bounces", 12}, {"clamp", 0}, {"overwrite", true}});
    CHECK(r.ok);
    CHECK(!p.execute("render_image", {{"path", path}, {"width", 32}, {"height", 24}, {"bounces", 0}, {"overwrite", true}}).ok);
    CHECK(!p.execute("render_image", {{"path", path}, {"width", 32}, {"height", 24}, {"bounces", 40}, {"overwrite", true}}).ok);
    CHECK(!p.execute("render_image", {{"path", path}, {"width", 32}, {"height", 24}, {"clamp", -1}, {"overwrite", true}}).ok);
}

// The same picture every time, whatever the number of threads.
void test_deterministic() {
    test::context = "rendering: deterministic";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"location", {0, 0, 1}}, {"roughness", 0.4}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 10}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -6, 2}}, {"look_at", {0, 0, 1}}});
    ops::evaluate_modifiers(p.scene());
    render::RenderSettings s = settings(32, 16);
    const render::RenderResult a = render::render(p.scene(), s);
    s.threads = 1;
    const render::RenderResult b = render::render(p.scene(), s);
    CHECK(a.rgb == b.rgb);
}

// A ball of 12 x 6 flat faces, smooth-shaded, lit from the side: across its middle the light
// fades smoothly to dark, with no sudden step where a facet turns away from the sun.
void test_shadow_terminator() {
    test::context = "rendering: shadow terminator";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"segments", 12}, {"rings", 6}, {"color", "#ffffff"}, {"roughness", 1}});
    run(p, "set_environment", {{"ambient", 0}, {"sun_strength", 3}, {"sun_direction", {1, 0, 0.1}}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -4, 0}}, {"look_at", {0, 0, 0}}, {"lens", 50}});
    ops::evaluate_modifiers(p.scene());
    const render::RenderResult r = render::render(p.scene(), settings(64, 32));
    float worst = 0.0f;
    for (int y = 26; y <= 38; ++y) {
        for (int x = 22; x < 42; ++x) worst = std::max(worst, std::abs(at(r, x + 1, y) - at(r, x, y)));
    }
    std::printf("  largest step between neighbors across the lit edge %.3f\n", worst);
    CHECK(worst < 0.08f);
}

}  // namespace

void run_phase42_tests() {
    test_rough_metal_energy();
    test_bounces_and_clamp();
    test_deterministic();
    test_shadow_terminator();
}
