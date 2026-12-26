// Light for rooms in one setting: finding windows and the side left open, the lights a look makes and what it leaves
// alone, the exposure it measures; the dusk sky; and the glow of light brighter than white.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "../src/render/src/bloom.hpp"
#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/core/sky.hpp"
#include "shapeword/io/scene_file.hpp"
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

std::vector<const Object*> look_lights(const Scene& scene, const std::string& name) {
    std::vector<const Object*> found;
    for (const Object& o : scene.objects()) {
        if (o.collection == "Look" && o.name.rfind(name, 0) == 0) found.push_back(&o);
    }
    return found;
}

// A room of 5 x 4 m, 2.6 m high: a wall behind, one at the left (with a window of 1.4 x 1.2 m), and where asked a wall
// at the right, a ceiling, and one in front. The camera looks from the front to the back.
json room(bool window, bool glass, bool closed) {
    json o;
    const json plaster = "plaster";
    o["Floor"] = {{"make", {{"shape", "box"}, {"dimensions", {5, 4, 0.1}}}}, {"location", {0, 0, -0.05}}, {"material", "oak"}};
    o["Back"] = {{"make", {{"shape", "box"}, {"dimensions", {5.2, 0.1, 2.6}}}}, {"location", {0, 2.05, 1.3}}, {"material", plaster}};
    json wall = {{"extrusion", {{-2, 0}, {2, 0}, {2, 2.6}, {-2, 2.6}}}, {"height", 0.1}};
    if (window) wall["holes"] = {{{-0.5, 0.9}, {0.9, 0.9}, {0.9, 2.1}, {-0.5, 2.1}}};
    o["Left"] = {{"make", wall}, {"location", {-2.6, 0, 0}}, {"rotation", {90, 0, 90}}, {"material", plaster}};
    if (glass) o["Pane"] = {{"make", {{"shape", "box"}, {"dimensions", {0.01, 1.4, 1.2}}}}, {"location", {-2.55, 0.2, 1.5}}, {"material", "glass"}};
    if (closed) {
        o["Right"] = {{"make", {{"shape", "box"}, {"dimensions", {0.1, 4, 2.6}}}}, {"location", {2.55, 0, 1.3}}, {"material", plaster}};
        o["Front"] = {{"make", {{"shape", "box"}, {"dimensions", {5.2, 0.1, 2.6}}}}, {"location", {0, -2.05, 1.3}}, {"material", plaster}};
        o["Ceiling"] = {{"make", {{"shape", "box"}, {"dimensions", {5.2, 4.2, 0.1}}}}, {"location", {0, 0, 2.65}}, {"material", plaster}};
    }
    o["Sofa"] = {{"make", {{"furniture", "sofa"}}}, {"location", {0, 1.5}}, {"on", "Floor"}};
    o["Cam"] = {{"camera", {{"lens", 22}, {"active", true}}}, {"location", {0.5, closed ? -1.8 : -4.0, 1.5}}, {"look_at", {0, 1.5, 0.9}}};
    return o;
}

double middle_of_picture(const Scene& scene) {
    render::RenderSettings s;
    s.width = 96;
    s.height = 64;
    s.samples = 32;
    const render::RenderResult r = render::render(scene, s);
    CHECK(!exposure_warning(r.rgb.data(), r.rgb.size() / 3));
    std::vector<double> light;
    for (std::size_t i = 0; i < r.rgb.size() / 3; ++i) light.push_back((0.2126 * r.rgb[3 * i] + 0.7152 * r.rgb[3 * i + 1] + 0.0722 * r.rgb[3 * i + 2]) / 255.0);
    std::nth_element(light.begin(), light.begin() + static_cast<std::ptrdiff_t>(light.size() / 2), light.end());
    return light[light.size() / 2];
}

void test_rooms() {
    struct Case {
        const char* name;
        bool window, glass, closed;
    };
    for (const Case c : {Case{"glass", true, true, false}, Case{"open hole", true, false, false}, Case{"no window", false, false, false}, Case{"closed", true, true, true}}) {
        CommandProcessor p;
        run(p, "apply_scene", {{"objects", room(c.window, c.glass, c.closed)}, {"environment", {{"look", "interior"}}}, {"capture", false}});
        const std::vector<const Object*> windows = look_lights(p.scene(), "Look window"), fill = look_lights(p.scene(), "Look fill");
        CHECK(windows.size() == (c.window ? 1u : 0u));
        CHECK(fill.size() == 1);
        if (c.window && !windows.empty()) {
            const Object& w = *windows.front();
            CHECK(std::abs(w.light.size_x - 1.4f) < 0.25f && std::abs(w.light.size_y - 1.2f) < 0.25f);
            CHECK(glm::length(w.transform.translation - glm::vec3(-2.2f, 0.2f, 1.5f)) < 0.2f);
            const glm::vec3 shines = glm::vec3(p.scene().world_matrix(w) * glm::vec4(0, 0, -1, 0));
            CHECK(shines.x > 0.99f);
            const glm::vec3 sun = p.scene().environment().sun_direction;
            CHECK(sun.x < -0.5f);  // behind it
            // and its light reaches the wall behind, not far from the middle
            const float way = (2.0f - 0.2f) / -sun.y;
            CHECK(sun.y < 0.0f && std::abs(-2.5f - way * sun.x) < 1.2f);
        }
        if (!fill.empty()) CHECK(c.closed ? fill.front()->transform.translation.z > 2.0f : fill.front()->transform.translation.y < -2.5f);
        const double middle = middle_of_picture(p.scene());
        std::printf("  %s: middle %.2f, exposure %.2f\n", c.name, middle, p.scene().environment().exposure);
        CHECK(middle > 0.44 && middle < 0.64);
    }
}

void test_manners() {
    CommandProcessor p;
    json objects = room(true, true, false);
    objects["My lamp"] = {{"light", {{"type", "point"}, {"power", 40}}}, {"location", {1, 1, 1.5}}};
    run(p, "apply_scene", {{"objects", objects}, {"capture", false}});
    const Object lamp = *p.scene().find_by_name("My lamp");
    const std::size_t before = p.scene().objects().size(), undo = p.undo_depth();

    run(p, "set_environment", {{"look", "evening"}});
    const std::size_t with = p.scene().objects().size();
    CHECK(with > before);
    CHECK(p.scene().environment().sky == SkyMode::Dusk);
    CHECK(p.scene().environment().bloom > 0.0f);
    CHECK(middle_of_picture(p.scene()) < 0.5);
    run(p, "set_environment", {{"look", "evening"}});  // twice leaves nothing behind
    CHECK(p.scene().objects().size() == with);
    run(p, "set_environment", {{"look", "interior"}});
    CHECK(look_lights(p.scene(), "Look window").size() == 1);
    CHECK(p.scene().environment().sky == SkyMode::Sky);
    const Object now = *p.scene().find_by_name("My lamp");
    CHECK(now.light == lamp.light && now.transform == lamp.transform);
    CHECK(p.undo_depth() == undo + 3);
    run(p, "undo", json::object());
    run(p, "undo", json::object());
    run(p, "undo", json::object());
    CHECK(p.scene().objects().size() == before);
    CHECK(p.scene().environment() == Environment{});

    // What is given beside it holds.
    const CommandResult own = run(p, "set_environment", {{"look", "evening"}, {"exposure", -1.5}, {"sun_direction", {-1, 0, 0.1}}, {"sky", "sky"}});
    CHECK(own.data["look"].contains("sun"));  // which way the look would have aimed it
    CHECK(std::abs(p.scene().environment().exposure + 1.5f) < 1e-6f);
    CHECK(std::abs(p.scene().environment().sun_direction.y) < 1e-6f);
    CHECK(p.scene().environment().sky == SkyMode::Sky);
    run(p, "set_environment", {{"look", "none"}});
    CHECK(p.scene().objects().size() == before);
    CHECK(!p.execute("set_environment", {{"look", "noir"}}).ok);

    // No room, no camera: still an answer.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "cube"}, {"name", "Cube"}});
    const CommandResult r = run(q, "set_environment", {{"look", "interior"}});
    CHECK(r.data["look"].contains("note"));
    CHECK(look_lights(q.scene(), "Look").empty());
}

void test_dusk() {
    const glm::vec3 sun = glm::normalize(glm::vec3(1, 0, 0.05f));
    const glm::vec3 toward = dusk_sky(sun, glm::normalize(glm::vec3(1, 0.5f, 0.08f))), across = dusk_sky(sun, glm::normalize(glm::vec3(-1, 0, 0.08f)));
    const glm::vec3 higher = dusk_sky(sun, glm::normalize(glm::vec3(-1, 0, 0.5f))), overhead = dusk_sky(sun, {0, 0, 1});
    CHECK(toward.r > 2.0f * toward.g && toward.g > 2.0f * toward.b);
    CHECK(across.r > 1.4f * across.g);        // pink, not gray
    CHECK(higher.b > 1.5f * higher.g && higher.r > higher.g);  // violet
    CHECK(overhead.b > 2.0f * overhead.r);
    CHECK(toward.r > across.r);
    const glm::vec3 night = dusk_sky(glm::normalize(glm::vec3(1, 0, -0.5f)), {-1, 0, 0.1f});
    CHECK(std::max({night.r, night.g, night.b}) < 0.05f);

    CommandProcessor p;
    run(p, "set_environment", {{"sky", "dusk"}, {"bloom", 0.4}});
    CHECK(p.scene().environment().show_sky);
    const Environment loaded = io::load_scene(io::save_scene(p.scene(), "test")).scene.environment();
    CHECK(loaded.sky == SkyMode::Dusk && std::abs(loaded.bloom - 0.4f) < 1e-6f);
    const json document = run(p, "get_scene_document", json::object()).data;
    CHECK(document["environment"]["sky"] == "dusk");
    CHECK(document["environment"].contains("bloom"));
    CHECK(!p.execute("set_environment", {{"bloom", 1.5}}).ok);
}

// A dark picture with a bright disc in it.
std::vector<glm::vec3> disc(int width, int height, float x, float brightness) {
    std::vector<glm::vec3> light;
    for (int j = 0; j < height; ++j) {
        for (int i = 0; i < width; ++i) {
            const float dx = (static_cast<float>(i) + 0.5f) / static_cast<float>(height) - x, dy = (static_cast<float>(j) + 0.5f) / static_cast<float>(height) - 0.5f;
            light.push_back(std::hypot(dx, dy) < 0.05f ? glm::vec3(1.0f, 0.8f, 0.5f) * brightness : glm::vec3(0.05f));
        }
    }
    return light;
}

void test_bloom() {
    const std::vector<glm::vec3> lamp = disc(300, 200, 0.75f, 20.0f), paper = disc(300, 200, 0.75f, 0.9f);
    std::vector<glm::vec3> picture = lamp;
    render::detail::add_bloom(picture, 300, 200, 0.0f, 0.0f);
    CHECK(picture == lamp);
    picture = paper;
    render::detail::add_bloom(picture, 300, 200, 1.0f, 0.0f);
    CHECK(picture == paper);  // white paper does not glow
    render::detail::add_bloom(picture, 300, 200, 1.0f, 2.0f);
    CHECK(picture != paper);  // unless it is exposed beyond white

    picture = lamp;
    render::detail::add_bloom(picture, 300, 200, 0.5f, 0.0f);
    const auto at = [&](const std::vector<glm::vec3>& p, int width, int x, int y) { return p[static_cast<std::size_t>(y * width + x)]; };
    CHECK(at(picture, 300, 165, 100).r > at(lamp, 300, 165, 100).r + 0.05f);
    CHECK(at(picture, 300, 165, 100).r > at(picture, 300, 165, 100).b);  // in the lamp's color
    CHECK(std::abs(at(picture, 300, 150, 80).r - at(picture, 300, 150, 119).r) < 0.02f);  // even on all sides
    double added = 0.0, above = 0.0;
    for (std::size_t i = 0; i < lamp.size(); ++i) {
        added += static_cast<double>(picture[i].r - lamp[i].r);
        above += static_cast<double>(std::max(lamp[i].r - 1.0f, 0.0f));
    }
    CHECK(std::abs(added / above - 0.5) < 0.03);

    // A small draft looks like the large picture.
    std::vector<glm::vec3> large = disc(600, 400, 0.75f, 20.0f);
    render::detail::add_bloom(large, 600, 400, 0.5f, 0.0f);
    double apart = 0.0;
    for (int y = 0; y < 200; ++y) {
        for (int x = 0; x < 300; ++x) {
            const float mean = 0.25f * (at(large, 600, 2 * x, 2 * y).r + at(large, 600, 2 * x + 1, 2 * y).r + at(large, 600, 2 * x, 2 * y + 1).r + at(large, 600, 2 * x + 1, 2 * y + 1).r);
            apart += std::abs(std::min(mean, 1.0f) - std::min(at(picture, 300, x, y).r, 1.0f)) / 60000.0;
        }
    }
    std::printf("  bloom at half the size: %.2f/255 apart\n", apart * 255.0);
    CHECK(apart * 255.0 < 2.0);

    // A lamp that crosses the picture glows evenly.
    double low = 1e9, high = 0.0;
    for (int frame = 0; frame < 12; ++frame) {
        const std::vector<glm::vec3> still = disc(300, 200, 0.5f + 0.013f * static_cast<float>(frame), 20.0f);
        picture = still;
        render::detail::add_bloom(picture, 300, 200, 0.5f, 0.0f);
        double sum = 0.0, source = 0.0;
        for (std::size_t i = 0; i < still.size(); ++i) {
            sum += static_cast<double>(picture[i].r - still[i].r);
            source += still[i].r > 1.0f ? 1.0 : 0.0;
        }
        low = std::min(low, sum / source);
        high = std::max(high, sum / source);
    }
    CHECK(high / low < 1.02);

    std::vector<glm::vec3> full = disc(1920, 1080, 0.9f, 20.0f);
    const auto start = std::chrono::steady_clock::now();
    render::detail::add_bloom(full, 1920, 1080, 0.3f, 0.0f);
    std::printf("  bloom on 1920 x 1080: %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

void test_metering() {
    const std::vector<glm::vec3> grey(100, glm::vec3(0.02f));
    for (const ViewTransform view : {ViewTransform::Standard, ViewTransform::AgX}) {
        const float e = metered_exposure(grey, view, 0.5f);
        CHECK(e > 1.0f && e < 6.0f);
    }
    CHECK(metered_exposure({}, ViewTransform::AgX, 0.5f) == 0.0f);
    CHECK(metered_exposure(std::vector<glm::vec3>(10, glm::vec3(0.0f)), ViewTransform::AgX, 0.5f) == 0.0f);
}

}  // namespace

void run_room_light_tests() {
    test_dusk();
    test_bloom();
    test_metering();
    test_rooms();
    test_manners();
}
