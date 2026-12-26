#include "room.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

namespace shapeword::detail {

glm::vec3 outward(int side) {
    return side == 0 ? glm::vec3(-1, 0, 0) : side == 1 ? glm::vec3(1, 0, 0) : side == 2 ? glm::vec3(0, -1, 0) : glm::vec3(0, 1, 0);
}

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

}  // namespace shapeword::detail
