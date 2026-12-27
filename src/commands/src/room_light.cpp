#include "room_light.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "args.hpp"
#include "room.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/ops/camera_sight.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/scene_query.hpp"
#include "shapeword/render/path_tracer.hpp"

namespace shapeword::detail {
namespace {

using nlohmann::json;

const char* const kCollection = "Look";

glm::vec3 from_hex(const char* hex) { return *optional_color(json{{"color", hex}}, "color"); }

ObjectId add_light(Scene& scene, const char* name, const glm::vec3& at, const glm::vec3& toward, float width, float height, float watts, const char* color) {
    Object o;
    o.type = ObjectType::Light;
    o.name = name;
    o.kind = "area light";
    o.collection = kCollection;
    o.light.type = LightType::Area;
    o.light.color = from_hex(color);
    o.light.power = watts;
    o.light.size_x = width;
    o.light.size_y = height;
    o.transform.translation = at;
    o.transform.rotation = look_at_rotation(at, toward);
    return scene.add(std::move(o));
}

std::string meters(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", v);
    return text;
}

// A dark board far to the side that keeps the sun from shining in where a wall was left out for the camera, as
// film crews put one up. None where the sun does not reach that side, or where the camera would see it.
bool shade_open_side(Scene& scene, const Room& room, const glm::vec3& sun, const Object* camera) {
    const Opening& o = *room.open_side;
    const glm::vec3 out = outward(o.side), along = o.side < 2 ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    if (glm::dot(sun, out) < 0.02f || std::abs(glm::dot(sun, along)) < 0.15f) return false;
    // The opening moved toward the sun until it is clear of the room: what passes it would have passed the opening.
    const float away = (o.width() + 0.3f) / std::abs(glm::dot(sun, along));
    Object board;
    board.name = "Look sun shade";
    board.kind = "box";
    board.collection = kCollection;
    const float height = o.high - o.low + 0.4f;
    board.mesh = std::make_shared<Mesh>(ops::make_box(o.side < 2 ? glm::vec3(0.05f, o.width() + 0.2f, height) : glm::vec3(o.width() + 0.2f, 0.05f, height)));
    board.transform.translation = middle_of(room, o) + sun * away;
    board.material.base_color = glm::vec3(0.02f);
    board.material.roughness = 0.95f;
    const ObjectId id = scene.add(std::move(board));
    if (camera != nullptr) {
        const ops::CameraSight sight = ops::camera_sight(scene, *camera, 1.5f);
        if (std::any_of(sight.seen.begin(), sight.seen.end(), [&](const ops::SeenThing& s) { return s.object == id; })) {
            scene.remove(id);
            return false;
        }
    }
    return true;
}

// Settings of a small picture to measure the light by.
render::RenderSettings metering(const Scene& scene) {
    render::RenderSettings quick;
    quick.width = 120;
    quick.height = 80;
    quick.samples = 32;
    quick.max_seconds = 6.0;
    quick.time = scene.time();
    quick.keep_linear = true;
    return quick;
}

// The numbers of the product light: angles from the picture's front in degrees, brightness against white ground, sizes and
// places as shares of the light's height above the product.
struct ProductStrip {
    float turn, spread, brightness;
    float away, low, lean;  // distance against the usual, foot above the ground, degrees that its top leans away from the product
};
struct ProductLight {
    ProductStrip main, other;  // the brighter one and the one on the other side
    float strip_height;        // against the usual height of both
    float top_brightness, top_size, top_front, top_side;
    float front_brightness, front_rise, front_turn;
    float wall_brightness, wall_aim, wall_high, wall_tall;  // the light for the wall: where it points, how high it hangs, how tall it is
    float ambient, white;                                   // white: how bright white ground gets in the picture
};
constexpr ProductLight kFromBothSides = {{70.5f, 7.5f, 17.0f, 1.0f, 0.1f, 0.0f}, {83.0f, 5.5f, 14.0f, 1.0f, 0.1f, 0.0f}, 1.0f, 0.6f, 1.1f, 0.28f, 0.17f, 4.0f, 38.0f, 6.0f, 4.0f, 0.3f, 1.7f, 0.8f, 0.12f, 0.89f};
// Found by trying: some hundreds of lights on dark, colorful, white and metal things, ranked blind, and less for each that burnt out,
// left the backdrop uneven or drew only a short streak. The main strip stands low, near and leaning back: upright sides mirror
// it as brightly as an upright one, and the ground beside it gets less of its light.
constexpr ProductLight kFromOneSide = {{38.0f, 5.9f, 43.0f, 1.32f, 0.0f, 20.0f}, {86.0f, 1.5f, 28.4f, 2.5f, 0.14f, 0.0f}, 2.58f, 0.438f, 0.868f, 0.41f, 0.684f, 3.89f, 37.2f, 47.6f, 8.25f, 0.63f, 2.4f, 0.37f, 0.06f, 0.91f};

// Light for a product on a backdrop, as in a photo studio: a tall narrow strip on each side that draws one long crisp
// streak down whatever is glossy, a wide soft box overhead that lights the ground evenly, and a light of its own for
// the wall behind. Everything is laid out from the subject's size and the camera, all of it out of the picture.
void light_product(Scene& scene, const std::optional<Object>& camera, const json& given, json& done) {
    const auto free = [&](const char* key) { return !given.contains(key); };
    Environment& e = scene.environment();
    if (free("sky") && free("image")) e.sky = SkyMode::Studio;
    if (free("show_sky") && e.sky == SkyMode::Studio) e.show_sky = false;
    // Which side the main light comes from: left out, both sides are about as bright.
    const std::string from = optional_string(given, "light_from").value_or("");
    const float main_side = from == "right" ? -1.0f : 1.0f;
    const ProductLight& use = from.empty() ? kFromBothSides : kFromOneSide;
    if (free("ambient")) e.ambient = use.ambient;
    if (free("sun_strength")) e.sun_strength = 0.0f;
    if (free("view_transform")) e.view_transform = ViewTransform::Standard;
    if (free("bloom")) e.bloom = 0.0f;

    // The subject: what is in the picture and smaller than it. The rest (backdrop, table, walls) is its surroundings.
    const glm::mat4 lens = camera ? scene.world_matrix(*camera) : glm::mat4(1.0f);
    const glm::vec3 eye(lens[3]), view = camera ? -glm::normalize(glm::vec3(lens[2])) : glm::vec3(0, 1, 0);
    const float widening = camera ? 18.0f / std::max(camera->camera.lens, 1.0f) : 0.0f;  // half the picture's width per meter of distance
    Bounds subject;
    std::vector<ObjectId> surroundings;
    for (const Object& o : scene.objects()) {
        if (!o.visible || o.type != ObjectType::Mesh || !o.shown_mesh() || o.material.volume_only()) continue;
        const Bounds b = scene.world_bounds(o);
        if (b.empty) continue;
        bool belongs = o.kind != "backdrop";
        if (belongs && camera) {
            const glm::vec3 to = b.center() - eye;
            const float away = glm::dot(to, view), half = away * widening;
            belongs = away > 0.0f && glm::length(to - view * away) < half && std::max(b.size().x, b.size().y) < 2.2f * half;
        }
        if (belongs) {
            subject.expand(b);
        } else {
            surroundings.push_back(o.id);
        }
    }
    if (subject.empty) {
        done["note"] = camera ? "nothing smaller than the picture is in it, so there is no product to light: aim the camera at it, with 'frames', and ask again"
                              : "there is no product yet: ask for the look again when there is one";
        return;
    }
    const glm::vec3 center = subject.center();
    const float base = subject.min.z, size = std::max({subject.size().x, subject.size().y, subject.size().z, 1e-4f});
    glm::vec3 front(0, -1, 0);  // from the subject to the camera, level
    if (camera) {
        glm::vec3 level(-view.x, -view.y, 0.0f);
        if (glm::length(level) < 0.2f) level = -glm::vec3(lens[1].x, lens[1].y, 0.0f);  // from straight above: the picture's lower edge
        if (glm::length(level) > 1e-4f) front = glm::normalize(level);
    }
    const glm::vec3 left(front.y, -front.x, 0.0f);  // of the picture
    const float distance = camera ? std::max(glm::dot(center - eye, view), 0.0f) : 6.0f * size;
    const float half = camera ? distance * widening : 1.2f * size;  // of the picture's width, at the subject
    json lights = json::array();
    // What a light shines with, against white ground in this light. An area light of one watt shines with 0.2 / area.
    const auto watts = [](float brightness, float width, float height) { return 5.0f * brightness * width * height; };
    const auto strip = [&](const char* name, const ProductStrip& one, float side) {
        const float away = one.away * std::max(1.5f * size, 1.65f * half), angle = glm::radians(one.turn), lean = glm::radians(one.lean);
        const float width = 2.0f * away * std::tan(glm::radians(0.5f * one.spread)), low = base + one.low * size, high = base + use.strip_height * std::max(3.2f * size, 1.2f * away);
        const glm::vec3 up(0, 0, 1), out = front * std::cos(angle) + left * (side * std::sin(angle));
        const glm::vec3 at = glm::vec3(center.x, center.y, low) + out * away + (up * std::cos(lean) + out * std::sin(lean)) * (0.5f * (high - low));
        add_light(scene, name, at, at - out * std::cos(lean) + up * std::sin(lean), width, high - low, watts(one.brightness, width, high - low), "#ffffff");
    };
    strip(main_side > 0.0f ? "Look strip left" : "Look strip right", use.main, main_side);
    strip(main_side > 0.0f ? "Look strip right" : "Look strip left", use.other, -main_side);
    lights.push_back(from.empty() ? "a tall strip on each side, for long crisp reflections; light_from \"left\" or \"right\" makes that side the brighter one"
                                  : "the main light from the " + from + " and a weaker one from the other side, as tall strips for long crisp reflections");
    const float height = std::max(3.6f * size, 1.7f * half + size);
    const glm::vec3 above = glm::vec3(center.x, center.y, base + height) + (front * use.top_front + left * (use.top_side * main_side)) * height;
    add_light(scene, "Look top", above, glm::vec3(center.x, center.y, base), use.top_size * height, use.top_size * height, watts(use.top_brightness, use.top_size * height, use.top_size * height), "#ffffff");
    lights.push_back("a wide soft light overhead");
    // Wide and dim, from behind the camera: what faces it gets its own color, and hardly mirrors it.
    {
        const float away = std::max(1.15f * distance, 7.0f * size), rise = glm::radians(use.front_rise), turn = glm::radians(use.front_turn);
        const glm::vec3 out = (front * std::cos(turn) + left * (main_side * std::sin(turn))) * std::cos(rise) + glm::vec3(0, 0, std::sin(rise));
        const float w = 2.6f * away, h = 1.2f * away;
        add_light(scene, "Look front", center + out * away, center, w, h, watts(use.front_brightness, w, h), "#ffffff");
        lights.push_back("a wide dim one from the camera's side, so that the front keeps its color");
    }

    // The wall behind, if there is one.
    const ops::SceneGeometry behind(scene, [&](const Object& o) { return std::find(surroundings.begin(), surroundings.end(), o.id) != surroundings.end() && !see_through(o); });
    const glm::vec3 back = camera && glm::length(glm::vec3(view.x, view.y, 0.0f)) > 0.2f ? glm::normalize(glm::vec3(view.x, view.y, std::max(view.z, 0.05f))) : -front + glm::vec3(0, 0, 0.05f);
    const auto wall = behind.cast(center, back, 60.0f * size + 4.0f * distance);
    if (wall) {
        const float far = glm::length(glm::vec2(wall->point - center));
        const float wide = camera ? (distance + far) * widening : 3.0f * size;  // half the picture's width, there
        const glm::vec3 aim(wall->point.x, wall->point.y, wall->point.z + use.wall_aim * wide);
        const glm::vec3 at(glm::vec2(aim) + glm::vec2(front) * 0.65f * far, wall->point.z + use.wall_high * wide + 0.3f * far);
        const glm::vec3 way = aim - at;
        const float w = 3.6f * wide, h = use.wall_tall * wide, r2 = glm::dot(way, way), slant = std::max(0.65f * far / std::sqrt(r2), 0.2f);
        add_light(scene, "Look backdrop", at, aim, w, h, watts(use.wall_brightness * r2 / (w * h * slant), w, h), "#ffffff");
        lights.push_back("a light for the wall behind, out of the picture");
    } else {
        done["note"] = "nothing stands behind the product: create_backdrop (or make {\"backdrop\": width}) gives it a seamless ground and wall";
    }
    json others = json::array();
    for (const Object& o : scene.objects()) {
        if (o.type == ObjectType::Light && o.visible && o.collection != kCollection && o.light.power > 0.0f) others.push_back(o.name);
    }
    if (!others.empty()) done["also_lit_by"] = {{"lights", others}, {"note", "yours; delete those that only stood in for this light"}};
    if (e.sky != SkyMode::Image) e.sky_image.reset();
    done["lights"] = lights;
    if (!free("exposure")) return;
    e.exposure = -0.7f;  // right for these lights alone
    if (!camera || !wall) return;
    // Measured on the surroundings as if they were white, so that a dark backdrop stays dark.
    Scene white = scene;
    for (const ObjectId id : surroundings) {
        Material plain;
        Object& o = *white.find(id);
        // White, or as light as it is where it is lighter still, so that this does not burn out.
        const bool even = !o.material.image && !o.material.graph && o.material.pattern == Pattern::None;
        const glm::vec3 own = o.material.base_color;
        plain.base_color = glm::vec3(std::max(0.8f, even ? glm::dot(own, glm::vec3(0.2126f, 0.7152f, 0.0722f)) : 0.0f));
        plain.roughness = 1.0f;
        o.material = plain;
    }
    const render::RenderResult picture = render::render(white, metering(white));
    e.exposure = std::round(metered_exposure(picture.linear, e.view_transform, use.white) * 20.0f) / 20.0f;
    done["exposure"] = "measured through '" + camera->name + "', so that white ground shows as white; give 'exposure' to change it";
}

}  // namespace

json apply_look(Scene& scene, const std::string& look, const json& given) {
    if (look != "none" && look != "interior" && look != "evening" && look != "product") {
        throw std::invalid_argument("'look' must be interior, evening, product or none");
    }
    if (const auto from = optional_string(given, "light_from")) {
        if (look != "product") throw std::invalid_argument("'light_from' goes with look \"product\"; for a room or a street, sun_direction says where the light comes from");
        if (*from != "left" && *from != "right") throw std::invalid_argument("'light_from' must be left or right, as seen in the picture");
    }
    json done = {{"name", look}};
    std::vector<ObjectId> old;
    for (const Object& o : scene.objects()) {
        if (o.collection == kCollection && o.name.rfind("Look ", 0) == 0) old.push_back(o.id);
    }
    for (const ObjectId id : old) scene.remove(id);
    if (look == "none") {
        done["removed_lights"] = old.size();
        done["note"] = "the sky, sun and exposure stay as they are; undo brings back what was there before the look";
        return done;
    }
    // A copy: the lights added below may move the scene's objects in memory.
    std::optional<Object> camera;
    if (const Object* active = scene.active_camera()) camera = *active;
    if (look == "product") {
        light_product(scene, camera, given, done);
        return done;
    }
    const bool evening = look == "evening";
    Environment& e = scene.environment();
    const auto free = [&](const char* key) { return !given.contains(key); };
    if (free("sky") && free("image")) {
        e.sky = evening ? SkyMode::Dusk : SkyMode::Sky;
        if (free("show_sky")) e.show_sky = true;
    }
    if (free("view_transform")) e.view_transform = ViewTransform::AgX;
    if (free("sun_color")) e.sun_color = from_hex(evening ? "#ffa866" : "#fff1de");
    if (free("ambient")) e.ambient = 1.0f;
    if (free("bloom")) e.bloom = evening ? 0.3f : 0.0f;

    const glm::vec3 eye = camera ? glm::vec3(scene.world_matrix(*camera)[3]) : glm::vec3(0.0f);
    const ops::SceneGeometry shapes(scene, [](const Object& o) { return !see_through(o); });
    const std::optional<Room> room = find_room(scene, shapes);
    json lights = json::array();
    if (room) {
        const glm::vec3 center(room->floor.center().x, room->floor.center().y, room->floor.max.z + 1.0f);
        const float ground = room->floor.size().x * room->floor.size().y;
        // The sun, through the largest window and away from the camera, onto what it looks at.
        if (!room->windows.empty()) {
            const float rise = glm::radians(evening ? 4.0f : 26.0f);
            WindowSun sun;
            if (camera) sun = window_sun(scene, *room, shapes, *camera, 1.5f, rise);
            else sun.toward = sun_through(*room, room->windows.front(), eye, std::nullopt, rise, sun.on_wall);
            if (free("sun_direction")) {
                e.sun_direction = sun.toward;
                lights.push_back(sun.on_wall ? "the sun through the largest window, onto the wall the camera faces" : "the sun through the largest window");
            } else if (camera) {
                // The look is asked to aim the light. A sun that would miss the walls in view is turned to them; one that lies well is kept.
                if (free("sun_strength")) e.sun_strength = evening ? 60.0f : 35.0f;
                const auto missed = sun_missed(scene, *room, shapes, *camera, 1.5f);
                if (missed && missed->better) {
                    e.sun_direction = *missed->better;
                    char text[320];
                    std::snprintf(text, sizeof text,
                                  "turned to [%.2f, %.2f, %.2f], where it draws the window on the wall the camera looks at; the one you gave %s. To have yours all the same, give sun_direction in a call after this one, without 'look'",
                                  e.sun_direction.x, e.sun_direction.y, e.sun_direction.z, missed->what.c_str());
                    done["sun_direction"] = text;
                }
            }
        }
        if (free("sun_strength")) e.sun_strength = evening ? 60.0f : 35.0f;
        json windows = json::array();
        for (std::size_t k = 0; k < room->windows.size() && k < 6; ++k) {
            const Opening& w = room->windows[k];
            const glm::vec3 at = middle_of(*room, w) - outward(w.side) * 0.3f;
            add_light(scene, "Look window", at, at - outward(w.side), w.width(), w.high - w.low, (evening ? 38.0f : 50.0f) * w.area(), evening ? "#a2a8f5" : "#e6eeff");
            windows.push_back(meters(w.width()) + " x " + meters(w.high - w.low) + " m");
        }
        if (windows.empty()) done["note"] = "no window was found in the room, so no daylight comes in: the light is soft and from " + std::string(room->open_side ? "the open side" : "above");
        else lights.push_back("soft light in " + std::to_string(windows.size()) + (windows.size() == 1 ? " window (" : " windows (") + windows[0].get<std::string>() + (windows.size() == 1 ? ")" : " the largest)"));
        const float fill = (evening ? 6.0f : 4.0f) * ground * (windows.empty() ? 2.0f : 1.0f);
        const char* const color = evening ? "#a8adf2" : "#fbf6ee";  // cool against the warm sun and lamps
        if (room->open_side) {
            const Opening& o = *room->open_side;
            const glm::vec3 at = on_side(*room, o.side, 0.5f * (o.from + o.to), room->top * 0.9f) + outward(o.side) * 1.8f;
            add_light(scene, "Look fill", at, center, 0.6f * o.width(), 1.8f, fill, color);
            lights.push_back("a soft fill from the open side");
            if (room->ceiling && e.sun_strength > 0.0f && shade_open_side(scene, *room, glm::normalize(e.sun_direction), camera ? &*camera : nullptr)) {
                lights.push_back("a board out of view ('Look sun shade') that keeps the sun out of the open side");
            }
        } else {
            const glm::vec3 at(center.x, center.y, room->top - 0.15f);
            add_light(scene, "Look fill", at, center, 0.5f * room->floor.size().x, 0.5f * room->floor.size().y, fill, color);
            lights.push_back("a soft fill under the ceiling");
        }
    } else {
        if (free("sun_direction") && evening) {
            const float around = std::atan2(e.sun_direction.y, e.sun_direction.x), rise = glm::radians(2.0f);
            e.sun_direction = {std::cos(around) * std::cos(rise), std::sin(around) * std::cos(rise), std::sin(rise)};
        }
        if (free("sun_strength")) e.sun_strength = evening ? 1.0f : 4.0f;
        if (!evening) done["note"] = "no room was found (a floor with a wall at least 2 m high on one of its sides): only the sky and the sun were set";
    }
    if (e.sky != SkyMode::Image) e.sky_image.reset();
    done["lights"] = lights;
    if (room && camera) {
        const std::vector<std::string> faults = room_faults(scene, *camera, 1.5f);
        if (!faults.empty()) done["faults"] = faults;
    }

    if (!free("exposure")) return done;
    if (!camera) {
        done["exposure"] = "not measured: there is no camera yet. Ask for the look again when there is one";
        return done;
    }
    // Metered through the camera, as a photographer would.
    const render::RenderResult picture = render::render(scene, metering(scene));
    e.exposure = std::round(metered_exposure(picture.linear, e.view_transform, evening ? (room ? 0.44f : 0.27f) : 0.54f) * 20.0f) / 20.0f;
    done["exposure"] = "measured through '" + camera->name + "'; give 'exposure' to change it";
    return done;
}

std::optional<std::string> look_missed(const Scene& scene) {
    std::vector<std::string> own;
    bool backdrop = false;
    for (const Object& o : scene.objects()) {
        if (!o.visible) continue;
        if (o.type == ObjectType::Light) {
            if (o.collection == kCollection && o.name.rfind("Look ", 0) == 0) return std::nullopt;
            if (o.collection == "Presentation") return std::nullopt;  // present_model's own light
            if (o.light.power > 0.0f) own.push_back(o.name);
        }
        backdrop = backdrop || o.kind == "backdrop";
    }
    const Environment& e = scene.environment();
    if (e.sky == SkyMode::Image) return std::nullopt;  // light of its own
    if (backdrop) {
        std::string text = own.empty() ? "no light but the plain studio's" : "lit by hand";
        text += ": environment {\"look\": \"product\"} lights things on a backdrop as a photo studio does, with crisp long reflections and a clean "
                "background, and measures the exposure; light_from \"left\" or \"right\" says where the main light comes from";
        if (!own.empty()) {
            text += ". Take your own lights away with it: ";
            for (std::size_t i = 0; i < own.size() && i < 8; ++i) text += (i == 0 ? "'" : ", '") + own[i] + "'";
        }
        return text + ". Leave out exposure, ambient and sun_strength, which it sets";
    }
    if (e.sun_strength <= 0.0f || glm::length(e.sun_direction) <= 0.0f) return std::nullopt;  // a night of its own
    const ops::SceneGeometry shapes(scene, [](const Object& o) { return !see_through(o); });
    if (!find_room(scene, shapes)) return std::nullopt;
    const bool evening = e.sky == SkyMode::Dusk || glm::normalize(e.sun_direction).z < 0.25f;
    return std::string("a room lit by hand: environment {\"look\": \"") + (evening ? "evening" : "interior") +
           "\"} puts soft light in its windows, a fill in front and the sun through the largest window, and measures the exposure. Keep the lamps, take away "
           "lights that only stood in for daylight, and leave out what it sets: sun, sky, ambient and exposure";
}

}  // namespace shapeword::detail
