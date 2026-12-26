#include "room.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>

namespace shapeword::detail {
namespace {

constexpr int kAcross = 120;     // rays along the picture's width
constexpr int kSpots = 7;        // places looked at in a window, each way
constexpr float kFar = 1000.0f;  // meters

// A camera to ask where in its picture a place is, and in which direction a part of the picture lies.
struct View {
    glm::vec3 eye{0.0f};
    glm::mat3 basis{1.0f};
    float tan_half = 1.0f, aspect = 1.0f, start = 0.0f;

    View(const Scene& scene, const Object& camera, float ratio) : aspect(ratio) {
        const glm::mat4 world = scene.world_matrix(camera);
        eye = glm::vec3(world[3]);
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 a(world[axis]);
            basis[axis] = a / std::max(glm::length(a), 1e-6f);
        }
        tan_half = std::tan(vertical_fov(camera.camera, aspect) * 0.5f);
        start = camera.camera.clip_start;
    }
    glm::vec3 forward() const { return -basis[2]; }
    // From the left and from the top, 0 to 1 in the picture; none behind the camera.
    std::optional<glm::vec2> place(const glm::vec3& p) const {
        const glm::vec3 local = glm::transpose(basis) * (p - eye);
        if (-local.z < 1e-3f) return std::nullopt;
        return glm::vec2(0.5f + 0.5f * local.x / (-local.z * tan_half * aspect), 0.5f - 0.5f * local.y / (-local.z * tan_half));
    }
    static bool within(const glm::vec2& at) { return at.x >= 0.0f && at.x <= 1.0f && at.y >= 0.0f && at.y <= 1.0f; }
    glm::vec3 toward(float across, float down) const {
        return glm::normalize(basis * glm::vec3((2.0f * across - 1.0f) * tan_half * aspect, (1.0f - 2.0f * down) * tan_half, -1.0f));
    }
    // Whether a place lies in the picture with nothing before it, but for what is within `slack` of it.
    bool sees(const ops::SceneGeometry& shapes, const glm::vec3& p, float slack) const {
        const auto at = place(p);
        if (!at || !within(*at)) return false;
        const float away = glm::length(p - eye);
        const glm::vec3 d = (p - eye) / std::max(away, 1e-6f);
        const auto hit = shapes.cast(eye + d * start, d, away);
        return !hit || hit->distance + start > away - slack;
    }
};

// Where the sun's light through a window comes to lie, in shares of the window.
struct Patch {
    float upright = 0.0f;  // on walls and furniture the camera sees
    float level = 0.0f;    // on the floor and other flat things it sees
    float blocked = 0.0f;  // kept out by something outside
    float in = 0.0f;       // comes into the room at all
    ObjectId blocker = 0;
};

Patch patch_of(const Room& room, const Opening& w, const ops::SceneGeometry& shapes, const View& view, const glm::vec3& sun) {
    Patch patch;
    const glm::vec3 out = outward(w.side);
    if (glm::dot(sun, out) < 0.03f) return patch;
    const float each = 1.0f / static_cast<float>(kSpots * kSpots);
    for (int i = 0; i < kSpots; ++i) {
        for (int k = 0; k < kSpots; ++k) {
            const glm::vec3 p = on_side(room, w.side, w.from + w.width() * (static_cast<float>(i) + 0.5f) / kSpots, w.low + (w.high - w.low) * (static_cast<float>(k) + 0.5f) / kSpots);
            // From well outside the wall: the frame and the wall's own thickness are no obstacles.
            if (const auto before = shapes.cast(p + sun * (0.45f / glm::dot(sun, out)), sun, kFar)) {
                patch.blocked += each;
                patch.blocker = before->object;
                continue;
            }
            const auto lands = shapes.cast(p - sun * 0.02f, -sun, 60.0f);
            if (!lands || lands->distance < 0.4f) continue;
            patch.in += each;
            const glm::vec3 normal = glm::dot(lands->normal, sun) < 0.0f ? -lands->normal : lands->normal;
            if (!view.sees(shapes, lands->point + normal * 0.005f, 0.03f)) continue;
            (std::abs(normal.z) < 0.7f ? patch.upright : patch.level) += each;
        }
    }
    return patch;
}

std::string percent(float share) { return std::to_string(std::max(1L, std::lround(100.0f * share))) + "%"; }

std::string numbers(std::initializer_list<float> values, int digits) {
    std::string text = "[";
    for (const float v : values) {
        char one[32];
        std::snprintf(one, sizeof one, "%s%.*f", text.size() > 1 ? ", " : "", digits, std::abs(v) < 0.005f ? 0.0f : v);
        text += one;
    }
    return text + "]";
}

bool says(const std::string& name, std::initializer_list<const char*> words) {
    std::string low = name;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::any_of(words.begin(), words.end(), [&](const char* w) { return low.find(w) != std::string::npos; });
}

// How far apart two boxes stand on the floor.
float apart(const Bounds& a, const Bounds& b) {
    const float x = std::max({0.0f, a.min.x - b.max.x, b.min.x - a.max.x}), y = std::max({0.0f, a.min.y - b.max.y, b.min.y - a.max.y});
    return std::sqrt(x * x + y * y);
}

}  // namespace

WindowSun window_sun(const Scene& scene, const Room& room, const ops::SceneGeometry& shapes, const Object& camera, float aspect, float rise) {
    const View view(scene, camera, aspect);
    const Opening& w = room.windows.front();
    WindowSun best;
    best.toward = sun_through(room, w, view.eye, view.forward(), rise, best.on_wall);
    const Patch first = patch_of(room, w, shapes, view, best.toward);
    best.seen = first.upright;
    if (!best.on_wall || first.blocked < 0.3f) return best;
    // Something outside is in the way: a little aside or higher there may be a gap.
    const float around = std::atan2(best.toward.y, best.toward.x);
    float score = best.seen;
    for (const float higher : {0.0f, 3.0f, 6.0f, 9.0f}) {
        for (const float turn : {0.0f, 7.0f, -7.0f, 14.0f, -14.0f, 21.0f, -21.0f, 28.0f, -28.0f}) {
            const float a = around + glm::radians(turn), up = rise + glm::radians(higher);
            const glm::vec3 sun(std::cos(a) * std::cos(up), std::sin(a) * std::cos(up), std::sin(up));
            const Patch there = patch_of(room, w, shapes, view, sun);
            const float worth = there.upright - 0.008f * higher - 0.003f * std::abs(turn);
            if (worth > score + 0.05f) {
                score = worth;
                best.toward = sun;
                best.seen = there.upright;
            }
        }
    }
    if (best.seen < 0.15f && first.blocked > 0.5f) best.blocker = first.blocker;
    return best;
}

std::optional<SunMissed> sun_missed(const Scene& scene, const Room& room, const ops::SceneGeometry& shapes, const Object& camera, float aspect) {
    const Environment& e = scene.environment();
    if (room.windows.empty() || e.sun_strength <= 0.0f || glm::length(e.sun_direction) <= 0.0f) return std::nullopt;
    const glm::vec3 sun = glm::normalize(e.sun_direction);
    const bool low = sun.z < 0.45f;
    const Patch now = patch_of(room, room.windows.front(), shapes, View(scene, camera, aspect), sun);
    const WindowSun better = window_sun(scene, room, shapes, camera, aspect, glm::radians(low ? 4.0f : 26.0f));
    if (better.blocker != 0 && now.upright < 0.15f && low) {
        return SunMissed{"does not come in: '" + scene.find(ops::family_of(scene, *scene.find(better.blocker)))->name + "' stands outside in its way", std::nullopt};
    }
    if (better.seen < 0.3f || (low ? now.upright > better.seen - 0.25f : now.in > 0.1f)) return std::nullopt;
    const char* const what = now.in < 0.1f                          ? (now.blocked > 0.5f ? "is kept out by what stands outside" : "does not come in through the window")
                              : now.level > std::max(now.upright, 0.2f) ? "falls on the floor"
                              : now.upright + now.level < 0.3f          ? "falls where the camera hardly sees it"
                                                                        : "hardly reaches the walls";
    return SunMissed{what, better.toward};
}

std::vector<std::string> room_faults(const Scene& scene, const Object& camera, float aspect) {
    std::vector<std::string> faults;
    const ops::SceneGeometry shapes(scene, [](const Object& o) { return !see_through(o); });
    const std::optional<Room> found = shapes.empty() ? std::nullopt : find_room(scene, shapes);
    if (!found) return faults;
    const Room& room = *found;
    const View view(scene, camera, aspect);
    const float ground = room.floor.max.z;
    if (const auto sun = sun_missed(scene, room, shapes, camera, aspect)) {
        faults.push_back("the sun " + sun->what +
                         (sun->better ? ": sun_direction " + numbers({sun->better->x, sun->better->y, sun->better->z}, 2) + " draws the window on the wall the camera looks at. Leave sun_direction out, and the look finds it"
                                      : ". Move that aside, so that the low sun draws the window on the wall"));
    }
    if (view.eye.z > room.top + 0.3f) return faults;  // looked into from above, as into a doll's house: open on purpose

    // What the picture shows past the room: over its walls, and beside them where a side is left open.
    const glm::vec2 low = glm::vec2(room.floor.min) - 0.02f, high = glm::vec2(room.floor.max) + 0.02f;
    const int width = kAcross, height = std::max(8, static_cast<int>(std::lround(static_cast<float>(kAcross) / aspect)));
    int over = 0, beside = 0, below = 0, bare_rows = 0;
    float beside_at = 0.0f, below_at = 0.0f;
    bool still_bare = true;
    std::vector<glm::vec3> standing;  // places on what stands in the room
    for (int y = height - 1; y >= 0; --y) {  // from the bottom
        int bare = 0, nothing = 0;  // of this row: floor, and past the room
        for (int x = 0; x < width; ++x) {
            const float across = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const glm::vec3 d = view.toward(across, (static_cast<float>(y) + 0.5f) / static_cast<float>(height));
            const auto hit = shapes.cast(view.eye + d * view.start, d, camera.camera.clip_end);
            const float away = hit ? hit->distance + view.start : std::numeric_limits<float>::max();
            if (!hit && d.z < -0.015f) {
                ++below;
                below_at += across;
            }
            if (hit && std::abs(hit->point.z - ground) < 0.004f && hit->normal.z > 0.7f) ++bare;
            if (hit) {
                const glm::vec3& p = hit->point;
                if (p.x > low.x + 0.15f && p.y > low.y + 0.15f && p.x < high.x - 0.15f && p.y < high.y - 0.15f && p.z > ground + 0.06f && p.z < room.top - 0.1f) standing.push_back(p);
            }
            // Where the ray leaves the room's walls.
            float enter = 0.0f, leave = std::numeric_limits<float>::max();
            int side = -1;
            for (int axis = 0; axis < 2; ++axis) {
                if (std::abs(d[axis]) < 1e-6f) {
                    if (view.eye[axis] < low[axis] || view.eye[axis] > high[axis]) leave = -1.0f;
                    continue;
                }
                const float a = (low[axis] - view.eye[axis]) / d[axis], b = (high[axis] - view.eye[axis]) / d[axis];
                enter = std::max(enter, std::min(a, b));
                if (std::max(a, b) < leave) {
                    leave = std::max(a, b);
                    side = 2 * axis + (d[axis] > 0.0f ? 1 : 0);
                }
            }
            if (leave <= enter || side < 0) {
                ++nothing;
                continue;
            }
            if (away < leave + 0.45f) continue;
            const glm::vec3 at = view.eye + d * leave;
            if (at.z < ground) continue;
            ++nothing;
            if (at.z > room.top - 0.03f) {
                ++over;
                continue;
            }
            const float along = side < 2 ? at.y : at.x;
            const bool window = std::any_of(room.windows.begin(), room.windows.end(), [&](const Opening& o) {
                return o.side == side && along > o.from - 0.2f && along < o.to + 0.2f && at.z > o.low - 0.2f && at.z < o.high + 0.2f;
            });
            if (window) continue;
            ++beside;
            beside_at += across;
        }
        if (still_bare && bare > width / 2 && static_cast<float>(bare) > 0.85f * static_cast<float>(width - nothing)) ++bare_rows;
        else still_bare = false;
    }
    const float all = static_cast<float>(width * height);
    const auto where = [](float sum, int count) {
        const float at = sum / static_cast<float>(count);
        return std::string(at < 0.36f ? " on the left" : at > 0.64f ? " on the right" : "");
    };
    const float empty = static_cast<float>(bare_rows) / static_cast<float>(height);
    if (!room.ceiling && (static_cast<float>(over) > 0.01f * all || empty > 0.14f)) {
        const glm::vec3 size = room.floor.size(), middle = room.floor.center();
        faults.push_back("open like a stage set: " +
                         (static_cast<float>(over) > 0.01f * all ? percent(static_cast<float>(over) / all) + " of the picture is sky over the walls" : std::string("without a ceiling, the camera can only look down at the floor")) +
                         ". Give the room a ceiling: a white box of " + numbers({size.x, size.y, 0.1f}, 2) + " at " + numbers({middle.x, middle.y, room.top + 0.05f}, 2) +
                         "; light still comes in from the window and the open side");
    }
    if (static_cast<float>(beside) > 0.015f * all) {
        faults.push_back(percent(static_cast<float>(beside) / all) + " of the picture looks past the end of the walls" + where(beside_at, beside) +
                         ", out of the room, as on a stage: put a wall on that side too, up to the ceiling. Every room has one, also when the request names only the others");
    }
    if (empty > 0.14f) {
        std::string text = "empty foreground: the lowest " + percent(empty) + " of the picture is bare floor. ";
        if (!standing.empty()) {
            // Lower and more level, so that the nearest things stand a little above the picture's lower edge.
            View lower = view;
            lower.eye.z = std::min(view.eye.z, ground + 1.2f);
            glm::vec2 level = glm::vec2(view.forward());
            level = glm::length(level) > 1e-3f ? glm::normalize(level) : glm::vec2(0, 1);
            float away = 0.0f;
            for (const glm::vec3& p : standing) away += glm::dot(glm::vec2(p) - glm::vec2(view.eye), level) / static_cast<float>(standing.size());
            glm::vec3 aim = lower.eye + glm::vec3(level * std::max(away, 1.0f), 0.0f);
            float best = std::numeric_limits<float>::max(), aim_z = aim.z;
            for (int step = 0; step <= 30; ++step) {
                const glm::vec3 target(aim.x, aim.y, lower.eye.z - 0.05f * static_cast<float>(step));
                const glm::vec3 back = -glm::normalize(target - lower.eye), right = glm::normalize(glm::cross(glm::vec3(0, 0, 1), back));
                lower.basis = glm::mat3(right, glm::cross(back, right), back);
                float lowest = 0.0f;
                for (const glm::vec3& p : standing) {
                    if (const auto at = lower.place(p)) lowest = std::max(lowest, at->y);
                }
                if (std::abs(lowest - 0.92f) < best) {
                    best = std::abs(lowest - 0.92f);
                    aim_z = target.z;
                }
            }
            const float now = view.forward().z / std::max(glm::length(glm::vec2(view.forward())), 1e-3f), then = (aim_z - lower.eye.z) / std::max(away, 1.0f);
            if (view.eye.z - lower.eye.z < 0.1f && std::abs(now - then) < 0.04f) text += "Step nearer, or bring";  // as low and level already
            else text += "Put the camera at " + numbers({lower.eye.x, lower.eye.y, lower.eye.z}, 2) + " with look_at " + numbers({aim.x, aim.y, aim_z}, 2) + ", or bring";
        } else {
            text += "Aim the camera higher, or bring";
        }
        faults.push_back(text + " something large to the front (a seat seen from behind, a plant, the end of a rug)");
    }
    // Windows of which the frame shows a part only.
    for (const Opening& w : room.windows) {
        int inside = 0, shown = 0, left = 0, right = 0;
        for (int i = 0; i < kSpots; ++i) {
            for (int k = 0; k < kSpots; ++k) {
                const glm::vec3 p = on_side(room, w.side, w.from + w.width() * (static_cast<float>(i) + 0.5f) / kSpots, w.low + (w.high - w.low) * (static_cast<float>(k) + 0.5f) / kSpots);
                if (glm::dot(outward(w.side), p - view.eye) <= 0.0f) continue;
                const auto at = view.place(p);
                if (at && View::within(*at)) {
                    ++inside;
                    shown += view.sees(shapes, p, 0.4f) ? 1 : 0;
                } else {
                    ++(glm::dot(p - view.eye, view.basis[0]) < 0.0f ? left : right);
                }
            }
        }
        const int cut = left + right;
        if (shown < 4 || cut < 5) continue;
        const float whole = static_cast<float>(inside + cut);
        faults.push_back("the window is cropped by the picture's " + std::string(left > right ? "left" : "right") + " edge (" + percent(static_cast<float>(inside) / whole) +
                         " of it shows): turn the camera, step back or take a shorter lens, so that it is whole, or move it along its wall");
        break;
    }
    // A seat that belongs to nothing.
    std::vector<std::pair<const Object*, Bounds>> seats, others;
    std::vector<const Object*> straight;
    bool low_seats = false, high_tables = false;
    for (const Object& o : scene.objects()) {
        if (!o.visible || o.type != ObjectType::Mesh || !o.shown_mesh() || ops::family_of(scene, o) != o.id) continue;
        const std::string made = o.recipe && o.recipe->tool == "create_furniture" ? o.recipe->arguments : "";
        // A straight chair is for a table to eat or work at; beside a sofa it looks lost.
        if (o.kind == "chair") straight.push_back(&o);
        low_seats = low_seats || o.kind == "sofa" || o.kind == "armchair" || o.kind == "lounge_chair" || o.kind == "lounge chair" || says(o.name, {"sofa", "couch"});
        high_tables = high_tables || ((says(o.name, {"table", "desk"}) || says(made, {"\"table\""})) && !says(o.name, {"lamp"}) && scene.world_bounds(o).max.z - ground > 0.62f);
        const bool seat = says(o.name, {"chair", "stool"}) || says(made, {"chair", "stool"});
        const bool other = !seat && !says(o.name, {"lamp"}) && !says(made, {"lamp"}) && (says(o.name, {"table", "sofa", "couch", "desk", "counter", "bar", "bed", "hearth", "fireplace"}) || says(made, {"table", "sofa", "counter"}));
        if (!seat && !other) continue;
        Bounds b;
        for (const ObjectId part : ops::with_descendants(scene, o.id)) b.expand(scene.world_bounds(*scene.find(part)));
        const glm::vec3 c = b.center();
        if (b.empty || c.x < low.x || c.y < low.y || c.x > high.x || c.y > high.y) continue;
        (seat ? seats : others).emplace_back(&o, b);
    }
    if (!straight.empty() && low_seats && !high_tables) {
        faults.push_back("'" + straight.front()->name + "' is a dining chair, thin and stiff beside a sofa: make it {\"furniture\": \"lounge_chair\"} or \"armchair\", unless the request asks for such a chair");
    }
    for (const auto& [seat, b] : seats) {
        const Object* nearest = nullptr;
        float gap = std::numeric_limits<float>::max();
        for (const auto& [other, c] : others) {
            if (const float d = apart(b, c); d < gap) {
                gap = d;
                nearest = other;
            }
        }
        if (nearest == nullptr || gap < 0.65f) continue;
        char text[16];
        std::snprintf(text, sizeof text, "%.1f", gap);
        faults.push_back("'" + seat->name + "' stands apart, " + text + " m from '" + nearest->name + "', the nearest thing it could belong to: bring it to 0.4 m and turn it toward it ('facing'), so that people could talk there");
    }
    if (static_cast<float>(below) > 0.003f * all) {
        faults.push_back("the ground outside ends in view" + where(below_at, below) + " (" + percent(static_cast<float>(below) / all) + " of the picture is nothing, below the horizon): make it 200 m wide, a little below the floor, all round the room");
    }
    return faults;
}

}  // namespace shapeword::detail
