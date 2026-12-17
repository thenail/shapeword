// Phase 21: faster renders of rooms. Shadow rays toward light that could add only a little are
// traced only now and then (with that light raised to make up for it), shadow rays test opaque
// surfaces and glass apart, and the sky picks its directions from an alias table.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;

namespace {

render::RenderResult render_small(const Scene& scene, int samples = 256, int size = 16) {
    render::RenderSettings settings;
    settings.width = size;
    settings.height = size;
    settings.samples = samples;
    settings.denoise = false;
    settings.adaptive = false;
    settings.max_seconds = 120.0;
    return render::render(scene, settings);
}

double linear(std::uint8_t v) {
    const double c = v / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

// Average linear brightness of the columns [x0, x1) of a render, over all channels or one.
double brightness(const render::RenderResult& r, int x0, int x1, int channel = -1) {
    double sum = 0.0;
    int count = 0;
    for (int y = 0; y < r.height; ++y) {
        for (int x = x0; x < x1; ++x) {
            for (int k = 0; k < 3; ++k) {
                if (channel >= 0 && k != channel) continue;
                sum += linear(r.rgb[(static_cast<std::size_t>(y) * r.width + x) * 3 + k]);
                ++count;
            }
        }
    }
    return count > 0 ? sum / count : 0.0;
}

// A white floor seen from straight above, lit only by what the caller adds.
void dark_floor(CommandProcessor& p) {
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}, {"color", "#ffffff"}, {"roughness", 1}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 1.2}}, {"look_at", {0, 0, 0}}, {"lens", 200}, {"active", true}}).ok);
}

// A Radiance .hdr file whose upper half has the brightness `top` and lower half `bottom`.
void write_hdr(const std::filesystem::path& path, int width, int height, float top, float bottom) {
    const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) + " +X " + std::to_string(width) + "\n";
    std::vector<std::uint8_t> file(header.begin(), header.end());
    for (int y = 0; y < height; ++y) {
        int exponent = 0;
        const float mantissa = std::frexp(y < height / 2 ? top : bottom, &exponent);
        const auto m = static_cast<std::uint8_t>(mantissa * 256.0f);
        for (int x = 0; x < width; ++x) file.insert(file.end(), {m, m, m, static_cast<std::uint8_t>(exponent + 128)});
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
}

void test_faint_light() {
    test::context = "faint light";
    // A lamp a thousand times fainter, with the exposure raised by as much, gives the same picture:
    // its shadow rays are traced only now and then but count for more, so the light and the shadow
    // of a board across half the view come out the same on average.
    auto floor = [](float power, float exposure) {
        CommandProcessor p;
        dark_floor(p);
        CHECK(p.execute("set_environment", {{"exposure", exposure}}).ok);
        CHECK(p.execute("create_light", {{"name", "Lamp"}, {"type", "point"}, {"location", {0.3, 0, 2}}, {"power", power}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Board"}, {"dimensions", {0.3, 0.6, 0.02}}, {"location", {0.3, 0, 1}}}).ok);
        return render_small(p.scene(), 512);
    };
    const render::RenderResult bright = floor(40.0f, 0.0f);
    const render::RenderResult faint = floor(0.04f, std::log2(1000.0f));
    const double bright_lit = brightness(bright, 0, 6), bright_shadow = brightness(bright, 10, 16);
    const double faint_lit = brightness(faint, 0, 6), faint_shadow = brightness(faint, 10, 16);
    CHECK(bright_lit > 0.05 && bright_shadow < bright_lit * 0.3);  // the board's shadow is there
    CHECK(std::abs(faint_lit / bright_lit - 1.0) < 0.1);
    CHECK(std::abs(faint_shadow - bright_shadow) < 0.1 * bright_lit);
    if (!(std::abs(faint_lit / bright_lit - 1.0) < 0.1)) std::fprintf(stderr, "  lit %.4f vs %.4f\n", faint_lit, bright_lit);
}

void test_sky_sampling(const std::filesystem::path& dir) {
    test::context = "sky sampling";
    // Under a sky picture of even brightness L, a white matte floor shines with about L. A picture
    // much brighter below the horizon (hidden by the floor) has most sky samples go there, yet the
    // floor must still come out the same: the samples that reach it count for that much more.
    auto floor = [&](const std::string& file, float top, float bottom) {
        write_hdr(dir / file, 64, 32, top, bottom);
        CommandProcessor p;
        p.set_export_directory(dir);
        dark_floor(p);
        CHECK(p.execute("set_environment", {{"image", file}, {"ambient", 1}}).ok);
        CHECK(p.execute("set_environment", {{"sun_strength", 0}}).ok);
        return brightness(render_small(p.scene(), 256), 0, 16);
    };
    const double even = floor("even.hdr", 0.25f, 0.25f);
    const double below = floor("below.hdr", 0.25f, 8.0f);
    CHECK(std::abs(even / 0.25 - 1.0) < 0.1);
    CHECK(std::abs(below / even - 1.0) < 0.08);
    if (!(std::abs(below / even - 1.0) < 0.08)) std::fprintf(stderr, "  even %.4f, bright below %.4f\n", even, below);

    // The daylight sky lights the floor too, and more with the sun higher (no sun light here).
    auto daylight = [](float z) {
        CommandProcessor p;
        dark_floor(p);
        CHECK(p.execute("set_environment", {{"sky", "sky"}, {"ambient", 1}, {"sun_direction", {1, 0, z}}}).ok);
        CHECK(p.execute("set_environment", {{"sun_strength", 0}}).ok);
        return brightness(render_small(p.scene(), 128), 0, 16);
    };
    const double low = daylight(0.1f), high = daylight(1.5f);
    CHECK(low > 0.01 && high > low);
}

void test_glass_shadows() {
    test::context = "glass shadows";
    // Light through a red pane comes out red; an opaque board above the pane still blocks it all.
    // The lamp is off to the side, so its reflection in the pane is out of the camera's narrow view.
    CommandProcessor p;
    dark_floor(p);
    CHECK(p.execute("create_light", {{"name", "Lamp"}, {"type", "point"}, {"location", {1, 0, 2}}, {"power", 40}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Pane"}, {"dimensions", {2, 2, 0.01}}, {"location", {0, 0, 1}},
                                          {"color", "#ff2020"}, {"transmission", 1}, {"roughness", 0}}).ok);
    const render::RenderResult tinted = render_small(p.scene(), 64);
    const double red = brightness(tinted, 0, 16, 0), blue = brightness(tinted, 0, 16, 2);
    CHECK(red > 0.02 && red > blue * 3.0);
    if (!(red > 0.02 && red > blue * 3.0)) std::fprintf(stderr, "  red %.4f, blue %.4f\n", red, blue);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Board"}, {"dimensions", {3, 3, 0.02}}, {"location", {0, 0, 1.5}}}).ok);
    CHECK(brightness(render_small(p.scene(), 64), 0, 16) < red * 0.05);
}

}  // namespace

void run_phase21_tests() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase21_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    test_faint_light();
    test_sky_sampling(dir);
    test_glass_shadows();
    std::filesystem::remove_all(dir);
}
