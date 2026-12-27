// Very glossy surfaces under lamps: a glaze keeps its own color however smooth it is. Just below and just above the
// smoothness from which reflected rays look for round lamps, a surface must look the same, on the processor and on the
// graphics card.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include <glm/vec3.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    return r;
}

// A cream ball on the ground, lit by one lamp from the upper left.
void ball(CommandProcessor& p, const std::string& lamp, double roughness, double metallic = 0.0, const char* ground = "#ffffff") {
    json objects;
    objects["Ground"] = {{"make", {{"shape", "plane"}, {"size", 8}}}, {"material", {{"color", ground}, {"roughness", 0.9}}}};
    objects["Ball"] = {{"make", {{"shape", "uv_sphere"}, {"radius", 0.5}, {"segments", 96}, {"rings", 48}}}, {"location", {0, 0, 0.5}}, {"material", {{"color", "#f0e2c4"}, {"roughness", roughness}, {"metallic", metallic}}}};
    objects["Cam"] = {{"camera", {{"lens", 70}, {"active", true}, {"look_at", {0, 0, 0.5}}}}, {"location", {0, -5, 1}}};
    if (lamp == "shade") {
        objects["Lamp"] = {{"make", {{"furniture", "table_lamp"}}}, {"location", {-1.0, -0.6, 0}}};
    } else if (lamp == "area") {
        objects["Lamp"] = {{"light", {{"type", "area"}, {"size", 1}, {"power", 220}, {"look_at", {0, 0, 0.5}}}}, {"location", {-2, -3, 3}}};
    } else {
        objects["Lamp"] = {{"light", {{"type", "point"}, {"power", 600}}}, {"location", {-2, -3, 3}}};
    }
    run(p, "apply_scene", {{"objects", objects}, {"environment", {{"ambient", 0}, {"sun_strength", 0}}}, {"capture", false}});
}

struct Seen {
    double front = 0.0, all = 0.0, brightest = 0.0;  // linear: the ball's front, the whole picture, the brightest spot of the ball
    std::string device;
};

Seen look(const Scene& scene, render::RenderDevice device, float clamp = 10.0f, int samples = 256) {
    render::RenderSettings s;
    s.width = 96;
    s.height = 64;
    s.samples = samples;
    s.denoise = false;
    s.adaptive = false;
    s.keep_linear = true;
    s.device = device;
    s.clamp = clamp;
    const render::RenderResult r = render::render(scene, s);
    Seen seen;
    seen.device = r.device;
    const auto at = [&](int x, int y) {
        const glm::vec3 c = r.linear[static_cast<std::size_t>(y * s.width + x)];
        return static_cast<double>(c.r + c.g + c.b) / 3.0;
    };
    for (int y = 0; y < s.height; ++y) {
        for (int x = 0; x < s.width; ++x) seen.all += at(x, y) / (s.width * s.height);
    }
    for (int y = 36; y < 42; ++y) {
        for (int x = 45; x < 51; ++x) seen.front += at(x, y) / 36.0;
    }
    for (int y = 16; y < 46; ++y) {
        for (int x = 33; x < 63; ++x) seen.brightest = std::max(seen.brightest, at(x, y));
    }
    return seen;
}

}  // namespace

void run_gloss_tests() {
    for (const char* lamp : {"area", "point", "shade"}) {
        test::context = lamp;
        CommandProcessor smooth, satin;
        ball(smooth, lamp, 0.05);
        ball(satin, lamp, 0.12);
        const int samples = std::string(lamp) == "shade" ? 2048 : 256;  // only light off the ground reaches the front there: grainy
        const Seen a = look(smooth.scene(), render::RenderDevice::Cpu, 10.0f, samples), b = look(satin.scene(), render::RenderDevice::Cpu, 10.0f, samples);
        std::printf("  %s: front %.3f at roughness 0.05 and %.3f at 0.12, picture %.4f and %.4f, brightest %.2f and %.2f\n", lamp, a.front, b.front, a.all, b.all, a.brightest, b.brightest);
        CHECK(a.front > 0.02);
        CHECK(std::abs(a.front / b.front - 1.0) < 0.06);
        CHECK(std::abs(a.all / b.all - 1.0) < 0.05);
        // The lamp still mirrors in it: a soft light at least as bright as in the satin one.
        if (std::string(lamp) == "area") CHECK(a.brightest > b.brightest * 0.95 && a.brightest > a.front * 1.5);
        const Seen c = look(smooth.scene(), render::RenderDevice::Gpu, 10.0f, samples);
        if (c.device == "cpu") {
            std::printf("    no GPU\n");
        } else {
            std::printf("    on the graphics card: front %.3f, picture %.4f\n", c.front, c.all);
            CHECK(std::abs(c.front / a.front - 1.0) < 0.05 && std::abs(c.all / a.all - 1.0) < 0.05);
        }
    }
    // A mirror gets nothing twice: polished metal in a soft light gives back as much as satin metal
    // (on black ground, so that the light it throws there does not count, and without the cap on stray light).
    test::context = "gloss, metal";
    CommandProcessor smooth, satin;
    ball(smooth, "area", 0.05, 1.0, "#000000");
    ball(satin, "area", 0.12, 1.0, "#000000");
    const Seen a = look(smooth.scene(), render::RenderDevice::Cpu, 0.0f), b = look(satin.scene(), render::RenderDevice::Cpu, 0.0f);
    std::printf("  metal: picture %.4f and %.4f\n", a.all, b.all);
    CHECK(std::abs(a.all / b.all - 1.0) < 0.05);
}
