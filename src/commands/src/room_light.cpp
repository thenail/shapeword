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

}  // namespace

json apply_look(Scene& scene, const std::string& look, const json& given) {
    if (look != "none" && look != "interior" && look != "evening") throw std::invalid_argument("'look' must be interior, evening or none");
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
    const bool evening = look == "evening";
    Environment& e = scene.environment();
    const auto free = [&](const char* key) { return !given.contains(key); };
    if (free("sky") && free("image")) {
        e.sky = evening ? SkyMode::Dusk : SkyMode::Sky;
        if (free("show_sky")) e.show_sky = true;
    }
    if (free("view_transform")) e.view_transform = ViewTransform::AgX;
    if (free("sun_color")) e.sun_color = from_hex(evening ? "#ff8f45" : "#fff1de");
    if (free("ambient")) e.ambient = 1.0f;
    if (free("bloom")) e.bloom = evening ? 0.3f : 0.0f;

    // A copy: the lights added below may move the scene's objects in memory.
    std::optional<Object> camera;
    if (const Object* active = scene.active_camera()) camera = *active;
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
        if (free("sun_strength")) e.sun_strength = evening ? 30.0f : 35.0f;
        json windows = json::array();
        for (std::size_t k = 0; k < room->windows.size() && k < 6; ++k) {
            const Opening& w = room->windows[k];
            const glm::vec3 at = middle_of(*room, w) - outward(w.side) * 0.3f;
            add_light(scene, "Look window", at, at - outward(w.side), w.width(), w.high - w.low, (evening ? 14.0f : 50.0f) * w.area(), evening ? "#b9b6ea" : "#e6eeff");
            windows.push_back(meters(w.width()) + " x " + meters(w.high - w.low) + " m");
        }
        if (windows.empty()) done["note"] = "no window was found in the room, so no daylight comes in: the light is soft and from " + std::string(room->open_side ? "the open side" : "above");
        else lights.push_back("soft light in " + std::to_string(windows.size()) + (windows.size() == 1 ? " window (" : " windows (") + windows[0].get<std::string>() + (windows.size() == 1 ? ")" : " the largest)"));
        const float fill = (evening ? 2.6f : 4.0f) * ground * (windows.empty() ? 2.0f : 1.0f);
        const char* const color = evening ? "#cdc6ee" : "#fbf6ee";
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
    render::RenderSettings quick;
    quick.width = 120;
    quick.height = 80;
    quick.samples = 32;
    quick.max_seconds = 6.0;
    quick.time = scene.time();
    quick.keep_linear = true;
    const render::RenderResult picture = render::render(scene, quick);
    e.exposure = std::round(metered_exposure(picture.linear, e.view_transform, evening ? (room ? 0.40f : 0.27f) : 0.54f) * 20.0f) / 20.0f;
    done["exposure"] = "measured through '" + camera->name + "'; give 'exposure' to change it";
    return done;
}

}  // namespace shapeword::detail
