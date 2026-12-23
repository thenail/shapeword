// The choice of denoiser: the built-in filter, or Open Image Denoise where the user has it. The library
// is not part of Shapeword: GitHub's builds fetch it for this test and set SHAPEWORD_REQUIRE_OIDN.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

void run_denoiser_tests() {
    test::context = "denoiser";
    const bool asked = std::getenv("SHAPEWORD_OIDN") != nullptr;
    const bool needed = std::getenv("SHAPEWORD_REQUIRE_OIDN") != nullptr;
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"size", 8}, {"material", "oak"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"location", {0, 0, 1}}, {"color", "#c04020"}}).ok);
    CHECK(p.execute("create_camera", {{"location", {4, -5, 3}}, {"look_at", {0, 0, 0.8}}}).ok);

    render::RenderSettings settings;
    settings.width = 160;
    settings.height = 120;
    settings.adaptive = false;
    settings.denoise = false;
    settings.samples = 512;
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
