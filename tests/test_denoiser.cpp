// The choice of denoiser: the built-in filter, a network with the published weights of Open Image Denoise (and a simple
// filter where they are left out), or the library itself where the user has it. The library
// is not part of Shapeword: GitHub's builds fetch it for this test and set SHAPEWORD_REQUIRE_OIDN.

#include <algorithm>
#include <chrono>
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
#include "../src/render/src/network.hpp"
#include "../src/render/src/oidn.hpp"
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

// A picture of `width` x `height` with grain: two walls of different color and a striped floor, lit from one side.
render::detail::DenoiseInput grainy(int width, int height, std::vector<glm::vec3>& truth) {
    render::detail::DenoiseInput in;
    in.width = width;
    in.height = height;
    in.samples = 8;
    in.threads = 4;
    unsigned state = 9;
    const auto random = [&] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f;
    };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool floor = 3 * y > 2 * height, left = 2 * x < width;
            const glm::vec3 color = floor ? (x / 7 % 2 == 0 ? glm::vec3(0.1f, 0.2f, 0.3f) : glm::vec3(0.8f)) : left ? glm::vec3(0.8f, 0.75f, 0.7f) : glm::vec3(0.6f, 0.2f, 0.15f);
            const float light = 0.2f + 1.5f * static_cast<float>(x) / static_cast<float>(width);
            truth.push_back(color * light);
            const float grain = random() < 0.1f ? 5.5f : 0.5f;  // rare bright bounces, one on average
            in.color.push_back(truth.back() * grain);
            in.variance.push_back(1.0f);
            in.albedo.push_back(color);
            in.normal.push_back(floor ? glm::vec3(0, 0, 1) : left ? glm::vec3(1, 0, 0) : glm::vec3(0, -1, 0));
            in.depth.push_back(4.0f);
        }
    }
    return in;
}

double apart(const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
    if (a.size() != b.size() || a.empty()) return 1e9;
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += static_cast<double>(glm::dot(a[i] - b[i], a[i] - b[i])) / 3.0;
    return std::sqrt(sum / static_cast<double>(a.size()));
}

// The network: much closer to the truth than the grain and than the simple filter; the same whatever the number of
// threads; any size of picture; black, burnt out and broken pixels; and the same as Intel's library where that is here.
void test_network() {
    test::context = "denoiser, network";
    std::vector<glm::vec3> truth;
    render::detail::DenoiseInput in = grainy(250, 167, truth);
    const std::vector<glm::vec3> smooth = render::detail::denoise_with_network(in);
    const double before = apart(in.color, truth), after = apart(smooth, truth), simple = apart(render::detail::denoise(in), truth);
    std::printf("    grain of %.2f: %.3f left by the network, %.3f by the simple filter\n", before, after, simple);
    CHECK(after < 0.12 * before && after < 0.8 * simple);
    in.threads = 1;
    CHECK(render::detail::denoise_with_network(in) == smooth);

    std::string problem;
    if (const auto library = render::detail::denoise_with_oidn(in, problem)) {
        const double difference = apart(library->image, smooth);
        std::printf("    against Open Image Denoise %s: %.6f\n", library->version.c_str(), difference);
        CHECK(difference < 0.002);
    }

    for (const auto& [w, h] : {std::pair(1, 1), std::pair(17, 3), std::pair(5, 40)}) {
        std::vector<glm::vec3> unused;
        const render::detail::DenoiseInput tiny = grainy(w, h, unused);
        const std::vector<glm::vec3> out = render::detail::denoise_with_network(tiny);
        CHECK(out.size() == tiny.color.size() && std::all_of(out.begin(), out.end(), [](const glm::vec3& c) { return std::isfinite(c.r + c.g + c.b) && c.r >= 0.0f; }));
    }
    in.color[1000] = glm::vec3(std::nanf(""));
    in.color[2000] = glm::vec3(1e30f);
    for (const glm::vec3& c : render::detail::denoise_with_network(in)) {
        if (!std::isfinite(c.r + c.g + c.b)) {
            CHECK(false);
            break;
        }
    }
    std::fill(in.color.begin(), in.color.end(), glm::vec3(0.0f));
    CHECK(apart(render::detail::denoise_with_network(in), in.color) < 0.01);
    CHECK(render::detail::denoise_with_network({}).empty());

    std::vector<glm::vec3> large_truth;
    render::detail::DenoiseInput large = grainy(1200, 800, large_truth);
    large.threads = 8;
    const auto start = std::chrono::steady_clock::now();
    const std::vector<glm::vec3> out = render::detail::denoise_with_network(large);
    std::printf("    1200 x 800 in %.2f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    CHECK(apart(out, large_truth) < 0.12 * apart(large.color, large_truth));
}

}  // namespace

void run_denoiser_tests() {
    test_edges();
    test_colorless();
    test_network();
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
