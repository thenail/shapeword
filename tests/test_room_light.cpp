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

std::string warned(const CommandResult& r) {
    std::string all;
    for (const json& w : r.data.value("warnings", json::array())) all += w.get<std::string>() + "\n";
    return all;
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
    CHECK(own.data["look"].contains("sun_direction"));  // but a sun that misses the walls in view is turned to them, and said so
    CHECK(p.scene().environment().sun_direction.y < -0.2f);
    run(p, "set_environment", {{"sun_direction", {-1, 0, 0.1}}});  // unless it is given without the look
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

// The color in the middle of a small picture, linear, from `eye` to `at`.
glm::vec3 seen_at(Scene scene, const glm::vec3& eye, const glm::vec3& at) {
    CommandProcessor p;
    p.scene() = std::move(scene);
    run(p, "create_camera", {{"name", "Probe"}, {"location", {eye.x, eye.y, eye.z}}, {"look_at", {at.x, at.y, at.z}}, {"lens", 400}, {"active", true}});
    render::RenderSettings s;
    s.width = 24;
    s.height = 24;
    s.samples = 96;
    const render::RenderResult r = render::render(p.scene(), s);
    glm::vec3 sum(0.0f);
    for (int y = 8; y < 16; ++y) {
        for (int x = 8; x < 16; ++x) {
            for (int c = 0; c < 3; ++c) {
                const float v = r.rgb[static_cast<std::size_t>((y * r.width + x) * 3 + c)] / 255.0f;
                sum[c] += (v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f)) / 64.0f;
            }
        }
    }
    return sum;
}

// In the evening a lamp as it is made shines: its shade is warm and bright without burning out, and the wall beside it
// is clearly lit by it, while the rest of the room is not drowned in the color of the sun.
void test_evening_lamps() {
    test::context = "lamps in the evening";
    CommandProcessor p;
    json objects = room(true, true, false);
    objects["Lamp"] = {{"make", {{"furniture", "floor_lamp"}}}, {"location", {1.8, 1.6}}, {"on", "Floor"}};
    run(p, "apply_scene", {{"objects", objects}, {"environment", {{"look", "evening"}, {"bloom", 0}}}, {"capture", false}});
    const glm::vec3 eye(0.5f, -4.0f, 1.5f), shade = p.scene().world_bounds(*p.scene().find_by_name("Lamp shade")).center();
    const glm::vec3 near_lamp(1.8f, 2.0f, 2.1f), away(-0.6f, 2.0f, 2.3f);
    const glm::vec3 cover = seen_at(p.scene(), eye, shade), lit = seen_at(p.scene(), eye, near_lamp), far_wall = seen_at(p.scene(), eye, away);
    run(p, "set_light", {{"name", "Lamp light"}, {"power", 0}});
    const glm::vec3 unlit = seen_at(p.scene(), eye, near_lamp);
    const auto show = [](const char* name, const glm::vec3& c) { std::printf("  %s: %.3f %.3f %.3f\n", name, c.r, c.g, c.b); };
    show("shade", cover), show("wall by the lamp", lit), show("the same without its light", unlit), show("wall far away", far_wall);
    CHECK(cover.r > lit.r && cover.r < 0.97f && cover.r > 1.25f * cover.b);
    CHECK(lit.r > 1.6f * unlit.r && lit.r > 1.6f * lit.b);
    CHECK(far_wall.r < 1.15f * far_wall.b);
}

// A jar with a lid on a backdrop, `size` times 10 cm wide, seen from the front.
// What makes a room look like a stage set is said with the look, and gone when it is put right.
void test_room_faults() {
    const auto says = [](const std::string& all, const char* what) { return all.find(what) != std::string::npos; };
    json objects = room(true, true, false);
    objects["Chair"] = {{"make", {{"furniture", "chair"}}}, {"location", {-2, -1.5}}, {"on", "Floor"}};
    objects["Cam"] = {{"camera", {{"lens", 24}, {"active", true}}}, {"location", {0.5, -3.0, 2.2}}, {"look_at", {0.5, 1.0, 0.3}}};
    CommandProcessor p;
    const json low_sun = {{"look", "evening"}, {"sun_direction", {-1, 0.3, 0.35}}};
    const std::string bad = warned(run(p, "apply_scene", {{"objects", objects}, {"environment", low_sun}, {"capture", false}}));
    std::printf("%s", bad.c_str());
    CHECK(says(bad, "Give the room a ceiling") && says(bad, "[5.00, 4.00, 0.10] at [0.00, 0.00, 2.6"));
    CHECK(says(bad, "past the end of the walls on the right"));
    CHECK(says(bad, "empty foreground"));
    CHECK(says(bad, "'Chair' stands apart") && says(bad, "from 'Sofa'"));
    CHECK(says(bad, "the ground outside ends in view"));
    CHECK(says(bad, "'Chair' is a dining chair"));
    const glm::vec3 aimed = p.scene().environment().sun_direction;  // the look turned it onto the wall behind; as asked, it is wrong
    CHECK(aimed.y < -0.3f && aimed.z < 0.2f);
    run(p, "set_environment", {{"sun_direction", {-1, 0.3, 0.35}}});
    const CommandResult again = run(p, "render_image", {{"purpose", "review"}, {"width", 60}, {"height", 40}, {"samples", 1}});
    CHECK(again.data["second_look"]["found"].dump().find("the sun falls on the floor: sun_direction") != std::string::npos);
    // and one that lies well is left alone
    run(p, "set_environment", {{"look", "evening"}, {"sun_direction", {aimed.x, aimed.y + 0.03, aimed.z}}});
    CHECK(std::abs(p.scene().environment().sun_direction.y - aimed.y) > 0.005f);

    json better;
    better["Ceiling"] = {{"make", {{"shape", "box"}, {"dimensions", {5.2, 4.2, 0.1}}}}, {"location", {0, 0, 2.65}}};
    better["Right"] = {{"make", {{"shape", "box"}, {"dimensions", {0.1, 4.2, 2.6}}}}, {"location", {2.55, 0, 1.3}}};
    better["Outside"] = {{"make", {{"shape", "box"}, {"dimensions", {300, 300, 0.1}}}}, {"location", {0, 0, -0.2}}};
    better["Chair"] = {{"location", {-1.3, 0.4}}};
    better["Cam"] = {{"location", {0.5, -3.9, 1.2}}, {"look_at", {-0.6, 1.0, 1.0}}, {"camera", {{"lens", 24}}}};
    const std::string good = warned(run(p, "apply_scene", {{"objects", better}, {"environment", {{"look", "evening"}, {"sun_direction", nullptr}}}, {"capture", false}}));
    std::printf("%s", good.c_str());
    for (const char* gone : {"the sun ", "a ceiling", "past the end", "'Chair' stands", "ground outside", "the window is cropped"}) CHECK(!says(good, gone));

    // A tree in the sun's way: the look finds a gap beside it, or says so.
    json trees;
    trees["Hedge"] = {{"make", {{"shape", "box"}, {"dimensions", {1, 60, 12}}}}, {"location", {-9, 0, 6}}};
    CHECK(says(warned(run(p, "apply_scene", {{"objects", trees}, {"environment", {{"look", "evening"}, {"sun_direction", nullptr}}}, {"capture", false}})), "'Hedge' stands outside in its way"));
    trees["Hedge"] = {{"make", {{"shape", "box"}, {"dimensions", {1, 60, 2.2}}}}, {"location", {-9, 0, 1.1}}};
    CHECK(!says(warned(run(p, "apply_scene", {{"objects", trees}, {"environment", {{"look", "evening"}, {"sun_direction", nullptr}}}, {"capture", false}})), "the sun "));

    // Half a window in the picture.
    run(p, "apply_scene", {{"objects", {{"Cam", {{"location", {0.5, -3.9, 1.2}}, {"look_at", {0.4, 1.0, 1.1}}}}, {"Hedge", nullptr}}}, {"capture", false}});
    const CommandResult looked = run(p, "render_image", {{"purpose", "review"}, {"width", 60}, {"height", 40}, {"samples", 1}});
    std::string found;
    for (const json& f : looked.data["second_look"]["found"]) found += f.get<std::string>() + "\n";
    std::printf("%s", found.c_str());
    CHECK(says(found, "the window is cropped by the picture's left edge"));

    // Nothing of a room is said of a field.
    CommandProcessor field;
    run(field, "create_primitive", {{"shape", "cube"}, {"name", "Chair"}});
    run(field, "create_camera", {{"name", "Cam"}, {"location", {0, -6, 1}}, {"look_at", {0, 0, 0}}, {"active", true}});
    CHECK(warned(run(field, "set_environment", {{"look", "evening"}})).empty());
}

json jar(float size, const char* ground) {
    const auto at = [&](double v) { return v * static_cast<double>(size); };
    json o;
    if (ground != nullptr) o["Backdrop"] = {{"make", {{"backdrop", at(4)}, {"depth", at(2.4)}, {"height", at(2)}}}, {"material", {{"color", ground}, {"roughness", 0.9}}}};
    o["Jar"] = {{"make", {{"shape", "cylinder"}, {"radius", at(0.05)}, {"depth", at(0.1)}, {"segments", 96}}}, {"location", {0, 0, at(0.05)}}, {"material", {{"color", "#7a2020"}, {"roughness", 0.08}}}};
    o["Lid"] = {{"make", {{"shape", "cylinder"}, {"radius", at(0.045)}, {"depth", at(0.03)}, {"segments", 96}}}, {"location", {0, 0, at(0.115)}}, {"material", "brass"}};
    o["Cam"] = {{"camera", {{"lens", 100}, {"active", true}, {"clip_start", at(0.01)}}}, {"location", {0, at(-0.84), at(0.165)}}, {"look_at", {0, 0, at(0.065)}}};
    return o;
}

void test_product() {
    float exposure = 0.0f;
    struct Case {
        const char* name;
        float size;
        const char* ground;
    };
    for (const Case c : {Case{"white", 1.0f, "#f3f2f0"}, Case{"fifteen times as large", 15.0f, "#f3f2f0"}, Case{"black", 1.0f, "#0c0c0e"}}) {
        CommandProcessor p;
        run(p, "apply_scene", {{"objects", jar(c.size, c.ground)}, {"environment", {{"look", "product"}}}, {"capture", false}});
        CHECK(look_lights(p.scene(), "Look strip").size() == 2 && look_lights(p.scene(), "Look top").size() == 1 && look_lights(p.scene(), "Look front").size() == 1 && look_lights(p.scene(), "Look backdrop").size() == 1);
        const float e = p.scene().environment().exposure;
        if (exposure == 0.0f) exposure = e;
        CHECK(std::abs(e - exposure) < 0.45f);  // the same light at any size, and a black backdrop is not brightened
        render::RenderSettings s;
        s.width = 180;
        s.height = 120;
        s.samples = 48;
        const render::RenderResult r = render::render(p.scene(), s);
        const auto light = [&](int x, int y) {
            const std::size_t i = 3 * static_cast<std::size_t>(y * 180 + x);
            return (0.2126 * r.rgb[i] + 0.7152 * r.rgb[i + 1] + 0.0722 * r.rgb[i + 2]) / 255.0;
        };
        const auto mean = [&](int x0, int y0, int x1, int y1) {
            double sum = 0.0;
            for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) sum += light(x, y);
            return sum / ((x1 - x0) * (y1 - y0));
        };
        const double wall = mean(5, 5, 40, 40), floor = mean(5, 95, 40, 118), right = mean(140, 5, 175, 40);
        // A streak on each side of the jar, much brighter than its front.
        double left_streak = 0.0, right_streak = 0.0;
        for (int x = 60; x < 120; ++x) (x < 90 ? left_streak : right_streak) = std::max(x < 90 ? left_streak : right_streak, mean(x, 58, x + 1, 66));
        const double front = mean(86, 58, 94, 66);
        std::printf("  %s: exposure %.2f, wall %.2f and %.2f, floor %.2f, jar %.2f with streaks %.2f and %.2f\n", c.name, e, wall, right, floor, front, left_streak, right_streak);
        if (c.ground[1] == 'f') CHECK(wall > 0.75 && right > 0.75 && floor > 0.75 && std::abs(wall - floor) < 0.15);
        else CHECK(wall < 0.35 && floor < 0.35);
        CHECK(left_streak > front + 0.2 && right_streak > front + 0.15);
    }
    CommandProcessor p;
    json objects = jar(1.0f, nullptr);
    objects["Old lamp"] = {{"light", {{"type", "point"}, {"power", 0.5}}}, {"location", {0.3, -0.3, 0.4}}};
    run(p, "apply_scene", {{"objects", objects}, {"capture", false}});
    const std::size_t before = p.scene().objects().size();
    const CommandResult bare = run(p, "set_environment", {{"look", "product"}, {"ambient", 0.5}});
    CHECK(bare.data["look"].contains("note"));  // no backdrop
    CHECK(bare.data["look"]["also_lit_by"]["lights"] == json::array({"Old lamp"}));
    CHECK(std::abs(p.scene().environment().ambient - 0.5f) < 1e-6f);
    CHECK(p.scene().objects().size() == before + 4);
    run(p, "set_environment", {{"look", "none"}});
    CHECK(p.scene().objects().size() == before);
    CommandProcessor q;
    CHECK(run(q, "set_environment", {{"look", "product"}}).data["look"].contains("note"));
    CHECK(q.scene().objects().empty());
}

// A glossy cream cylinder with upright sides, seen from 10 degrees above: a streak down more than half its side, ground that is
// white but not burnt out, its own color, and no light in the picture, whatever the lens.
void test_glaze() {
    for (const float lens : {35.0f, 85.0f, 135.0f}) {
        CommandProcessor p;
        const float away = 0.3f * lens / 13.0f;  // so that it fills the same part of the picture
        const float rise = glm::radians(10.0f);
        json objects;
        objects["Backdrop"] = {{"make", {{"backdrop", 4}, {"color", "#ffffff"}}}};
        objects["Jar"] = {{"make", {{"shape", "cylinder"}, {"radius", 0.1}, {"depth", 0.3}, {"segments", 128}}}, {"on", "ground"}, {"material", {{"color", "#f1e4c8"}, {"roughness", 0.06}}}};
        objects["Cam"] = {{"camera", {{"lens", lens}, {"active", true}, {"look_at", {0, 0, 0.15}}}}, {"location", {0, -away * std::cos(rise), 0.15 + away * std::sin(rise)}}};
        run(p, "apply_scene", {{"objects", objects}, {"environment", {{"look", "product"}, {"light_from", "left"}}}, {"capture", false}});
        // Every corner of every light lies outside the picture.
        const Object& cam = *p.scene().find_by_name("Cam");
        const glm::mat4 to_camera = glm::inverse(p.scene().world_matrix(cam));
        const float half = 18.0f / lens;
        for (const Object* o : look_lights(p.scene(), "Look")) {
            bool inside = false;
            for (int i = 0; i <= 8; ++i) {
                for (int k = 0; k <= 8; ++k) {
                    const glm::vec3 at = glm::vec3(to_camera * p.scene().world_matrix(*o) * glm::vec4((i / 8.0f - 0.5f) * o->light.size_x, (k / 8.0f - 0.5f) * o->light.size_y, 0, 1));
                    inside = inside || (at.z < -0.01f && std::abs(at.x / -at.z) < half && std::abs(at.y / -at.z) < half / 1.5f);
                }
            }
            if (inside) std::printf("    %s is in the picture at %.0f mm\n", o->name.c_str(), lens);
            CHECK(!inside);
        }
        render::RenderSettings s;
        s.width = 240;
        s.height = 160;
        s.samples = 48;
        const render::RenderResult r = render::render(p.scene(), s);
        const auto color = [&](float x, float y) {  // of the picture, as a mean of 5 x 5 pixels
            glm::vec3 sum(0.0f);
            for (int j = -2; j <= 2; ++j) {
                for (int i = -2; i <= 2; ++i) {
                    const std::size_t at = 3 * static_cast<std::size_t>((static_cast<int>(y * 160.0f) + j) * 240 + static_cast<int>(x * 240.0f) + i);
                    sum += glm::vec3(r.rgb[at], r.rgb[at + 1], r.rgb[at + 2]) / 255.0f;
                }
            }
            return sum / 25.0f;
        };
        // How far down the left half some column is clearly brighter than what lies between the two streaks.
        const float top = 0.5f - 0.15f / (2.0f * half / 1.5f * away), bottom = 1.0f - top;
        int streaked = 0, rows = 0;
        for (int y = static_cast<int>((top + 0.03f) * 160.0f); y < static_cast<int>((bottom - 0.03f) * 160.0f); ++y, ++rows) {
            const auto blue = [&](int x) { return r.rgb[3 * static_cast<std::size_t>(y * 240 + x) + 2] / 255.0; };  // where cream is darkest
            const int side = static_cast<int>(240.0f * 0.1f / (2.0f * half * away));
            double most = 0.0, middle = 0.0;
            for (int x = 120 - side * 8 / 10; x < 120 - side / 4; ++x) most = std::max(most, blue(x));
            for (int x = 118; x < 122; ++x) middle += blue(x) / 4.0;
            streaked += most > middle + 0.1 ? 1 : 0;
        }
        const glm::vec3 wall = color(0.1f, 0.15f), ground = color(0.12f, 0.6f), front = color(0.5f, 0.6f);
        const float shown = 1.0f - front.b / front.r, asked = 1.0f - 200.0f / 241.0f;
        std::printf("  %.0f mm: wall %.2f, ground %.2f, streak on %d of %d rows, cream %.2f %.2f %.2f, saturation %.2f of %.2f\n", lens, wall.g, ground.g, streaked, rows, front.r, front.g, front.b, shown, asked);
        CHECK(wall.g > 0.88f && wall.g < 0.985f && ground.g > 0.88f);
        CHECK(2 * streaked > rows);
        // No patch of the ground burns out, in the corners beside the strips either.
        float brightest = 0.0f;
        for (float y = 0.6f; y < 0.97f; y += 0.04f) {
            for (const float x : {0.03f, 0.1f, 0.2f, 0.3f, 0.7f, 0.8f, 0.9f, 0.97f}) brightest = std::max(brightest, color(x, y).g);
        }
        std::printf("    brightest ground %.3f\n", brightest);
        CHECK(brightest < 0.985f);
        CHECK(shown < asked + 0.05f);
    }
}

// Framed as an AI frames a product, small on a wide backdrop: the backdrop is even from top to bottom beside the
// product, without bands, and no corner of the ground burns out.
void test_even_backdrop() {
    for (const float lens : {100.0f, 120.0f}) {
        CommandProcessor p;
        json objects;
        objects["Backdrop"] = {{"make", {{"backdrop", 3}, {"color", "#ffffff"}}}};
        objects["Jar"] = {{"make", {{"shape", "cylinder"}, {"radius", 0.035}, {"depth", 0.08}, {"segments", 96}}}, {"on", "ground"}, {"material", {{"color", "#f1e4c8"}, {"roughness", 0.1}}}};
        objects["Cam"] = {{"camera", {{"lens", lens}, {"active", true}}}, {"frames", {"Jar"}}, {"from", "front"}, {"elevation", 9}, {"margin", 0.12}};
        run(p, "apply_scene", {{"objects", objects}, {"environment", {{"look", "product"}, {"light_from", "left"}}}, {"capture", false}});
        render::RenderSettings s;
        s.width = 240;
        s.height = 160;
        s.samples = 48;
        const render::RenderResult r = render::render(p.scene(), s);
        const auto mean = [&](int left, int right, int top) {  // of eight rows of the picture
            double sum = 0.0;
            for (int y = top; y < top + 8; ++y) {
                for (int x = left; x < right; ++x) sum += r.rgb[3 * static_cast<std::size_t>(y * 240 + x) + 1] / 255.0;
            }
            return sum / (8.0 * (right - left));
        };
        double spread[2] = {}, corner = 0.0;
        for (int side = 0; side < 2; ++side) {
            const int left = side == 0 ? 6 : 194;
            double low = 1.0, high = 0.0;
            for (int y = 0; y < 160; y += 8) {
                low = std::min(low, mean(left, left + 40, y));
                high = std::max(high, mean(left, left + 40, y));
            }
            spread[side] = high - low;
            for (int y = 96; y < 160; y += 8) corner = std::max(corner, mean(side == 0 ? 0 : 224, side == 0 ? 16 : 240, y));
        }
        std::printf("  framed at %.0f mm: backdrop varies by %.3f on the left and %.3f on the right, brightest corner %.3f\n", lens, spread[0], spread[1], corner);
        CHECK(spread[0] < 0.09 && spread[1] < 0.12);
        CHECK(corner < 0.975);
    }
}

// The main light from one side: brighter there, on the jar and in its strips, and the other way round.
void test_light_from() {
    double sides[2][2] = {};
    for (int k = 0; k < 2; ++k) {
        CommandProcessor p;
        run(p, "apply_scene", {{"objects", jar(1.0f, "#f3f2f0")}, {"environment", {{"look", "product"}, {"light_from", k == 0 ? "left" : "right"}}}, {"capture", false}});
        CHECK(look_lights(p.scene(), "Look strip").size() == 2);
        render::RenderSettings s;
        s.width = 180;
        s.height = 120;
        s.samples = 48;
        const render::RenderResult r = render::render(p.scene(), s);
        CHECK(!exposure_warning(r.rgb.data(), r.rgb.size() / 3));
        for (int y = 50; y < 74; ++y) {
            for (int x = 70; x < 110; ++x) sides[k][x < 90 ? 0 : 1] += r.rgb[3 * static_cast<std::size_t>(y * 180 + x)] / (255.0 * 24 * 20);
        }
        double ground = 0.0;
        for (int y = 96; y < 118; ++y) for (int x = 5; x < 175; ++x) ground += r.rgb[3 * static_cast<std::size_t>(y * 180 + x)] / (255.0 * 22 * 170);
        std::printf("  light from the %s: jar %.2f and %.2f, floor %.2f\n", k == 0 ? "left" : "right", sides[k][0], sides[k][1], ground);
        CHECK(ground > 0.72);
    }
    CHECK(sides[0][0] > sides[0][1] + 0.05 && sides[1][1] > sides[1][0] + 0.05);
    CommandProcessor p;
    CHECK(!p.execute("set_environment", {{"look", "product"}, {"light_from", "behind"}}).ok);
    CHECK(!p.execute("set_environment", {{"look", "evening"}, {"light_from", "left"}}).ok);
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
    test_evening_lamps();
    test_room_faults();
}

void run_product_light_tests() {
    test_product();
    test_light_from();
    test_glaze();
    test_even_backdrop();
}
