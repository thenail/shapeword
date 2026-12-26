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
#include "shapeword/core/exposure.hpp"
#include "shapeword/ops/camera_sight.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/scene_query.hpp"
#include "shapeword/render/path_tracer.hpp"

namespace shapeword::detail {
namespace {

using nlohmann::json;

const char* const kCollection = "Look";

// A hole in one side of a room: along the side from `from` to `to`, `low` to `high` above z = 0.
struct Opening {
    int side = 0;  // 0 -x, 1 +x, 2 -y, 3 +y
    float from = 0.0f, to = 0.0f, low = 0.0f, high = 0.0f;
    float width() const { return to - from; }
    float area() const { return width() * (high - low); }
};

struct Room {
    Bounds floor;
    float top = 0.0f;  // of its walls
    bool ceiling = false;
    std::array<float, 4> walled{};     // how much of each side has a wall
    std::vector<Opening> windows;      // largest first
    std::optional<Opening> open_side;  // a wall left out, for the camera
};

glm::vec3 outward(int side) {
    return side == 0 ? glm::vec3(-1, 0, 0) : side == 1 ? glm::vec3(1, 0, 0) : side == 2 ? glm::vec3(0, -1, 0) : glm::vec3(0, 1, 0);
}

// The place on a side of the room, `along` it and at height `z`.
glm::vec3 on_side(const Room& room, int side, float along, float z) {
    const Bounds& f = room.floor;
    switch (side) {
        case 0: return {f.min.x, along, z};
        case 1: return {f.max.x, along, z};
        case 2: return {along, f.min.y, z};
        default: return {along, f.max.y, z};
    }
}

glm::vec3 middle_of(const Room& room, const Opening& o) { return on_side(room, o.side, 0.5f * (o.from + o.to), 0.5f * (o.low + o.high)); }

glm::vec3 from_hex(const char* hex) { return *optional_color(json{{"color", hex}}, "color"); }

bool see_through(const Object& o) { return o.material.transmission > 0.5f || o.material.volume_only(); }

// The room the scene is about: the smallest floor with walls round it. Its sides are those of the floor's box.
std::optional<Room> find_room(const Scene& scene, const ops::SceneGeometry& shapes) {
    std::vector<Bounds> floors;
    for (const Object& o : scene.objects()) {
        if (!o.visible || o.type != ObjectType::Mesh || !o.shown_mesh() || see_through(o)) continue;
        const Bounds b = scene.world_bounds(o);
        if (b.empty) continue;
        const glm::vec3 size = b.size();
        if (size.z < 0.4f && size.x > 1.5f && size.y > 1.5f && size.x * size.y > 4.0f && size.x < 40.0f && size.y < 40.0f) floors.push_back(b);
    }
    std::sort(floors.begin(), floors.end(), [](const Bounds& a, const Bounds& b) { return a.size().x * a.size().y < b.size().x * b.size().y; });
    for (const Bounds& floor : floors) {
        Room room;
        room.floor = floor;
        // Whether a wall stands on this place of a side at this height: looked for from a little inside it.
        const auto wall = [&](int side, float along, float z) {
            const glm::vec3 out = outward(side);
            return shapes.cast(on_side(room, side, along, z) - out * 0.9f, out, 1.5f).has_value();
        };
        const float ground = floor.max.z;
        const auto length = [&](int side) { return side < 2 ? std::pair(floor.min.y, floor.max.y) : std::pair(floor.min.x, floor.max.x); };
        // Walls: most of at least one side, high enough to be no furniture.
        std::array<float, 4>& walled = room.walled;
        for (int side = 0; side < 4; ++side) {
            const auto [a, b] = length(side);
            for (int k = 0; k < 20; ++k) walled[static_cast<std::size_t>(side)] += wall(side, a + (b - a) * (static_cast<float>(k) + 0.5f) / 20.0f, ground + 2.05f) ? 0.05f : 0.0f;
        }
        const int best = static_cast<int>(std::max_element(walled.begin(), walled.end()) - walled.begin());
        if (walled[static_cast<std::size_t>(best)] < 0.7f) continue;
        const glm::vec3 middle(floor.center().x, floor.center().y, ground + 0.05f);
        const auto up = shapes.cast(middle, {0, 0, 1}, 8.0f);
        const auto up_clear = shapes.cast(middle + glm::vec3(0.3f * floor.size().x, 0.3f * floor.size().y, 0.0f), {0, 0, 1}, 8.0f);
        room.ceiling = up && up_clear && up->point.z > ground + 1.9f && up_clear->point.z > ground + 1.9f;
        if (room.ceiling) {
            room.top = std::max(up->point.z, up_clear->point.z);
        } else {
            const auto [a, b] = length(best);
            room.top = ground + 2.05f;
            while (room.top < ground + 8.0f && (wall(best, a + 0.3f * (b - a), room.top + 0.1f) || wall(best, a + 0.7f * (b - a), room.top + 0.1f))) room.top += 0.1f;
        }
        // Where a side has holes, on a grid of about 10 cm.
        for (int side = 0; side < 4; ++side) {
            const auto [a, b] = length(side);
            const int across = std::clamp(static_cast<int>(std::lround((b - a) / 0.1f)), 8, 200);
            const int upward = std::clamp(static_cast<int>(std::lround((room.top - ground) / 0.1f)), 8, 60);
            const float dx = (b - a) / static_cast<float>(across), dz = (room.top - ground) / static_cast<float>(upward);
            std::vector<int> first(static_cast<std::size_t>(across), upward), last(static_cast<std::size_t>(across), -1);  // open cells per column
            for (int x = 0; x < across; ++x) {
                for (int z = 0; z < upward; ++z) {
                    if (wall(side, a + dx * (static_cast<float>(x) + 0.5f), ground + dz * (static_cast<float>(z) + 0.5f))) continue;
                    first[static_cast<std::size_t>(x)] = std::min(first[static_cast<std::size_t>(x)], z);
                    last[static_cast<std::size_t>(x)] = z;
                }
            }
            const auto open = [&](int x) { return last[static_cast<std::size_t>(x)] >= 0; };
            for (int x = 0; x < across;) {
                if (!open(x)) {
                    ++x;
                    continue;
                }
                int end = x + 1;  // the bars of a window are bridged
                for (int next = end; next < across && next <= end + 2; ++next) {
                    if (open(next)) end = next + 1;
                }
                Opening o;
                o.side = side;
                o.from = a + dx * static_cast<float>(x);
                o.to = a + dx * static_cast<float>(end);
                int low = upward, high = -1;
                for (int k = x; k < end; ++k) {
                    low = std::min(low, first[static_cast<std::size_t>(k)]);
                    high = std::max(high, last[static_cast<std::size_t>(k)]);
                }
                o.low = ground + dz * static_cast<float>(low);
                o.high = ground + dz * static_cast<float>(high + 1);
                x = end;
                if (o.width() < 0.25f || o.high - o.low < 0.25f) continue;
                if (o.width() > 0.5f * (b - a) && o.low < ground + 0.4f) {
                    if (!room.open_side || room.open_side->area() < o.area()) room.open_side = o;
                } else if (o.low < ground + 0.4f && o.high > room.top - 0.3f && (o.from < a + 0.05f || o.to > b - 0.05f)) {
                    // the wall is shorter than the floor there: no window
                } else {
                    room.windows.push_back(o);
                }
            }
        }
        std::sort(room.windows.begin(), room.windows.end(), [](const Opening& l, const Opening& r) { return l.area() > r.area(); });
        return room;
    }
    return std::nullopt;
}

// Toward a low sun that draws the window on a wall in the camera's view, as photographers wait for: on the wall
// beside the window that the camera faces, a little before its middle. Else slanting in, away from the camera.
glm::vec3 sun_through(const Room& room, const Opening& w, const glm::vec3& eye, const std::optional<glm::vec3>& view, float rise, bool& on_wall) {
    const glm::vec3 out = outward(w.side), along = w.side < 2 ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), from = middle_of(room, w);
    float turn = 0.0f;  // of the way in, along the window's wall
    on_wall = false;
    if (view) {
        turn = std::tan(glm::radians(24.0f)) * (glm::dot(eye - from, along) < 0.0f ? 1.0f : -1.0f);
        const int beside = (w.side < 2 ? 2 : 0) + (glm::dot(*view, along) > 0.0f ? 1 : 0);
        if (std::abs(glm::dot(*view, along)) > 0.5f && room.walled[static_cast<std::size_t>(beside)] > 0.6f) {
            const float inward = 0.42f * std::abs(glm::dot(room.floor.size(), out));
            const float there = glm::dot(on_side(room, beside, 0.0f, 0.0f) - from, along);
            const float most = std::tan(glm::radians(65.0f)), least = std::tan(glm::radians(12.0f));
            turn = std::copysign(std::clamp(std::abs(there) / inward, least, most), there);
            on_wall = true;
        }
    }
    const glm::vec3 toward = glm::normalize(out - along * turn);
    return toward * std::cos(rise) + glm::vec3(0, 0, std::sin(rise));
}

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

// Light for a product on a backdrop, as in a photo studio: a tall narrow strip on each side that draws one long crisp
// streak down whatever is glossy, a wide soft box overhead that lights the ground evenly, and a light of its own for
// the wall behind. Everything is laid out from the subject's size and the camera, all of it out of the picture.
void light_product(Scene& scene, const std::optional<Object>& camera, const json& given, json& done) {
    const auto free = [&](const char* key) { return !given.contains(key); };
    Environment& e = scene.environment();
    if (free("sky") && free("image")) e.sky = SkyMode::Studio;
    if (free("show_sky") && e.sky == SkyMode::Studio) e.show_sky = false;
    if (free("ambient")) e.ambient = 0.12f;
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
    // Which side the main light comes from: left out, both sides are about as bright.
    const std::string from = optional_string(given, "light_from").value_or("");
    const float main_side = from == "right" ? -1.0f : 1.0f;
    json lights = json::array();
    // What a light shines with, against white ground in this light. An area light of one watt shines with 0.2 / area.
    const auto watts = [](float brightness, float width, float height) { return 5.0f * brightness * width * height; };
    const auto strip = [&](const char* name, float turn, float spread, float side, float brightness) {
        const float away = std::max(2.5f * size, 1.25f * half + 0.5f * size), angle = glm::radians(turn);
        const float width = 2.0f * away * std::tan(glm::radians(0.5f * spread)), low = base + 0.03f * size, high = base + std::max(3.2f * size, 1.2f * away);
        const glm::vec3 out = front * std::cos(angle) + left * (side * std::sin(angle));
        const glm::vec3 at = glm::vec3(center.x, center.y, 0.5f * (low + high)) + out * away;
        add_light(scene, name, at, at - out, width, high - low, watts(brightness, width, high - low), "#ffffff");
    };
    if (from.empty()) {
        strip("Look strip left", 70.5f, 7.5f, 1.0f, 17.0f);
        strip("Look strip right", 83.0f, 5.5f, -1.0f, 14.0f);
        lights.push_back("a tall strip on each side, for long crisp reflections; light_from \"left\" or \"right\" makes that side the brighter one");
    } else {
        const bool left_main = from == "left";
        strip(left_main ? "Look strip left" : "Look strip right", 66.0f, 11.0f, main_side, 19.0f);
        strip(left_main ? "Look strip right" : "Look strip left", 83.0f, 5.5f, -main_side, 7.0f);
        lights.push_back("the main light from the " + from + " and a weaker one from the other side, as tall strips for long crisp reflections");
    }
    const float height = std::max(3.6f * size, 1.7f * half + size);
    const glm::vec3 above = glm::vec3(center.x, center.y, base + height) + (front * 0.28f + left * (from.empty() ? 0.17f : 0.42f * main_side)) * height;
    add_light(scene, "Look top", above, glm::vec3(center.x, center.y, base), 1.1f * height, 1.1f * height, watts(0.6f, 1.1f * height, 1.1f * height), "#ffffff");
    lights.push_back("a wide soft light overhead");
    // Wide and dim, from behind the camera: what faces it gets its own color, and hardly mirrors it.
    {
        const float away = std::max(1.15f * distance, 4.0f * size), rise = glm::radians(38.0f), turn = glm::radians(from.empty() ? 6.0f : 20.0f);
        const glm::vec3 out = (front * std::cos(turn) + left * (main_side * std::sin(turn))) * std::cos(rise) + glm::vec3(0, 0, std::sin(rise));
        const float w = 2.6f * away, h = 1.2f * away;
        add_light(scene, "Look front", center + out * away, center, w, h, watts(4.0f, w, h), "#ffffff");
        lights.push_back("a wide dim one from the camera's side, so that the front keeps its color");
    }

    // The wall behind, if there is one.
    const ops::SceneGeometry behind(scene, [&](const Object& o) { return std::find(surroundings.begin(), surroundings.end(), o.id) != surroundings.end() && !see_through(o); });
    const glm::vec3 back = camera && glm::length(glm::vec3(view.x, view.y, 0.0f)) > 0.2f ? glm::normalize(glm::vec3(view.x, view.y, std::max(view.z, 0.05f))) : -front + glm::vec3(0, 0, 0.05f);
    const auto wall = behind.cast(center, back, 60.0f * size + 4.0f * distance);
    if (wall) {
        const float far = glm::length(glm::vec2(wall->point - center));
        const float wide = camera ? (distance + far) * widening : 3.0f * size;  // half the picture's width, there
        const glm::vec3 aim(wall->point.x, wall->point.y, wall->point.z + 0.3f * wide);
        const glm::vec3 at(glm::vec2(aim) + glm::vec2(front) * 0.65f * far, wall->point.z + 1.7f * wide + 0.3f * far);
        const glm::vec3 way = aim - at;
        const float w = 3.6f * wide, h = 0.8f * wide, r2 = glm::dot(way, way), slant = std::max(0.65f * far / std::sqrt(r2), 0.2f);
        add_light(scene, "Look backdrop", at, aim, w, h, watts(4.0f * r2 / (w * h * slant), w, h), "#ffffff");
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
        plain.base_color = glm::vec3(0.8f);
        plain.roughness = 1.0f;
        white.find(id)->material = plain;
    }
    const render::RenderResult picture = render::render(white, metering(white));
    e.exposure = std::round(metered_exposure(picture.linear, e.view_transform, 0.88f) * 20.0f) / 20.0f;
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
            std::optional<glm::vec3> view;
            if (camera) view = -glm::normalize(glm::vec3(scene.world_matrix(*camera)[2]));
            bool on_wall = false;
            const glm::vec3 sun = sun_through(*room, room->windows.front(), eye, view, glm::radians(evening ? 4.0f : 26.0f), on_wall);
            if (free("sun_direction")) {
                e.sun_direction = sun;
                lights.push_back(on_wall ? "the sun through the largest window, onto the wall the camera faces" : "the sun through the largest window");
            } else if (glm::dot(glm::normalize(e.sun_direction), sun) < 0.985f) {
                char text[200];
                std::snprintf(text, sizeof text, "your sun_direction is used; left out, it would be [%.2f, %.2f, %.2f], which puts the window's light %s", sun.x, sun.y, sun.z,
                              on_wall ? "on the wall the camera faces" : "into the room, away from the camera");
                done["sun"] = text;
            }
        }
        if (free("sun_strength")) e.sun_strength = evening ? 38.0f : 35.0f;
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

    if (!free("exposure")) return done;
    if (!camera) {
        done["exposure"] = "not measured: there is no camera yet. Ask for the look again when there is one";
        return done;
    }
    // Metered through the camera, as a photographer would.
    const render::RenderResult picture = render::render(scene, metering(scene));
    e.exposure = std::round(metered_exposure(picture.linear, e.view_transform, evening ? (room ? 0.40f : 0.27f) : 0.54f) * 20.0f) / 20.0f;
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
