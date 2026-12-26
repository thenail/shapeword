// The choice of denoiser: the built-in filter, or Open Image Denoise where the user has it. The library
// is not part of Shapeword: GitHub's builds fetch it for this test and set SHAPEWORD_REQUIRE_OIDN.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <nlohmann/json.hpp>

#include "../src/render/src/denoise.hpp"
#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// Pixels on an edge show a bit of both sides: they get the light of both, mixed as they are, and not a speck of
// their own noise. A wire thinner than a pixel, which neither side explains, keeps its own light when that is certain
// and takes that of the pixels along it when it is not.
void test_edges() {
    test::context = "denoiser, edges";
    render::detail::DenoiseInput in;
    in.width = 64;
    in.height = 48;
    in.samples = 64;
    const glm::vec3 wall(0.0f, -1.0f, 0.0f), ceiling(0.0f, 0.0f, -1.0f), white(0.8f), red(0.7f, 0.1f, 0.1f);
    const float wall_light = 0.5f, ceiling_light = 1.5f, wire_light = 6.0f, noise = 0.6f;
    const int wire = 50, noisy_wire = 40;
    std::vector<float> expected;
    unsigned state = 7;
    for (int y = 0; y < in.height; ++y) {
        for (int x = 0; x < in.width; ++x) {
            // The edge slants, so its pixels show the ceiling in every proportion.
            const float share = std::clamp(20.3f + 0.13f * static_cast<float>(x) - static_cast<float>(y), 0.0f, 1.0f);
            const bool noisy = x == noisy_wire && y > 32, on_wire = noisy || (x == wire && y > 32);
            const glm::vec3 albedo = on_wire ? red : white;
            const float light = on_wire ? wire_light : glm::mix(wall_light, ceiling_light, share);
            state = state * 1664525u + 1013904223u;
            const float grain = on_wire && !noisy ? 1.0f : 1.0f + noise * (static_cast<float>(state >> 16) / 32767.5f - 1.0f);
            expected.push_back(light);
            in.color.push_back(albedo * light * grain);
            const float spread = 0.8f * light * (on_wire && !noisy ? 0.0f : noise / std::sqrt(3.0f));
            in.variance.push_back(spread * spread);
            in.albedo.push_back(albedo);
            in.normal.push_back(glm::normalize(glm::mix(wall, ceiling, share)));
            in.depth.push_back(4.0f);
        }
    }
    const std::vector<glm::vec3> out = render::detail::denoise(in);
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)  // a page without threads has just the one
    in.threads = 4;
    CHECK(render::detail::denoise(in) == out);  // the same on any number of threads
#endif
    float worst = 0.0f;
    int edge = 0;
    for (int y = 2; y < in.height - 2; ++y) {
        for (int x = 2; x < in.width - 2; ++x) {
            const std::size_t p = static_cast<std::size_t>(y * in.width + x);
            const bool mixed = in.normal[p].y != 0.0f && in.normal[p].z != 0.0f && in.normal[p].y != -1.0f && in.normal[p].z != -1.0f;
            if (!mixed) continue;
            ++edge;
            worst = std::max(worst, std::abs(out[p].r / in.albedo[p].r - expected[p]) / expected[p]);
        }
    }
    std::printf("    %d edge pixels: at most %.0f%% off, with %.0f%% noise\n", edge, 100.0f * worst, 100.0f * noise);
    CHECK(edge > 40 && worst < 0.5f * noise);
    const glm::vec3 kept = out[static_cast<std::size_t>(40 * in.width + wire)];
    CHECK(std::abs(kept.r / red.r - wire_light) < 0.05f * wire_light);
    worst = 0.0f;
    for (int y = 35; y < in.height - 2; ++y) {
        const glm::vec3 c = out[static_cast<std::size_t>(y * in.width + noisy_wire)];
        worst = std::max(worst, std::abs(c.r / red.r - wire_light) / wire_light);
    }
    std::printf("    a wire: at most %.0f%% off, with %.0f%% noise\n", 100.0f * worst, 100.0f * noise);
    CHECK(worst < 0.5f * noise);
}

// Light behind frosted glass comes with the color of whatever each path met first, none for the sky: neighbors differ
// at random, and every pixel looks like an edge. Such pixels stay as bright as they are, not black.
void test_colorless() {
    test::context = "denoiser, light without a surface color";
    render::detail::DenoiseInput in;
    in.width = in.height = 32;
    in.samples = 64;
    unsigned state = 3;
    for (int i = 0; i < in.width * in.height; ++i) {
        state = state * 1664525u + 1013904223u;
        const float seen = static_cast<float>(state >> 30) / 3.0f;  // the share of paths that met a surface
        in.color.emplace_back(0.6f);
        in.variance.push_back(0.01f);
        in.albedo.emplace_back(0.8f * seen);
        in.normal.push_back(seen > 0.0f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f));
        in.depth.push_back(4.0f);
    }
    float least = 1e9f, most = 0.0f;
    for (const glm::vec3& c : render::detail::denoise(in)) {
        least = std::min(least, c.r);
        most = std::max(most, c.r);
    }
    std::printf("    light of 0.60 without a surface color: %.2f to %.2f\n", least, most);
    CHECK(least > 0.5f && most < 0.7f);
}

}  // namespace

void run_denoiser_tests() {
    test_edges();
    test_colorless();
    test::context = "denoiser";
    const bool asked = std::getenv("SHAPEWORD_OIDN") != nullptr;
    const bool needed = std::getenv("SHAPEWORD_REQUIRE_OIDN") != nullptr;
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"size", 8}, {"material", "oak"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"location", {0, 0, 1}}, {"color", "#c04020"}}).ok);
    CHECK(p.execute("create_camera", {{"location", {4, -5, 3}}, {"look_at", {0, 0, 0.8}}}).ok);

    render::RenderSettings settings;
    settings.width = 96;
    settings.height = 72;
    settings.adaptive = false;
    settings.denoise = false;
    settings.samples = 256;
    const render::RenderResult reference = render::render(p.scene(), settings);
    CHECK(reference.denoiser.empty() && reference.denoiser_note.empty());
    settings.samples = 4;
    const render::RenderResult raw = render::render(p.scene(), settings);
    settings.denoise = true;
    const render::RenderResult smooth = render::render(p.scene(), settings);
    const auto error = [&](const render::RenderResult& r) {
        double sum = 0.0;
        for (std::size_t k = 0; k < r.rgb.size(); ++k) {
            const double d = test::from_display(r.rgb[k] / 255.0f) - test::from_display(reference.rgb[k] / 255.0f);
            sum += d * d;
        }
        return sum / static_cast<double>(r.rgb.size());
    };
    std::printf("    %s: squared error %.2e, %.2e before%s%s\n", smooth.denoiser.c_str(), error(smooth), error(raw),
                smooth.denoiser_note.empty() ? "" : "; ", smooth.denoiser_note.c_str());
    CHECK(error(smooth) < 0.7 * error(raw));
    if (needed) CHECK(smooth.denoiser.starts_with("Open Image Denoise 2.") && smooth.denoiser_note.empty());
    if (!asked && smooth.denoiser_note.empty()) CHECK(!smooth.denoiser.empty());
    // Asked for but not usable: rendered all the same, and said so.
    if (asked && smooth.denoiser == "built-in") CHECK(!smooth.denoiser_note.empty());

    const CommandResult r = p.execute("render_image", {{"width", 64}, {"height", 48}, {"samples", 2}});
    CHECK(r.ok && r.data["denoiser"] == smooth.denoiser && r.data.contains("denoiser_note") == !smooth.denoiser_note.empty());
    const CommandResult grain = p.execute("render_image", {{"width", 64}, {"height", 48}, {"samples", 2}, {"denoise", false}});
    CHECK(grain.ok && !grain.data.contains("denoiser"));
}
