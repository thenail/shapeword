// Layout: rest objects on surfaces, line them up, spread them out, scatter copies, look and measure.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <map>
#include <unordered_set>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>

#include "args.hpp"
#include "layout.hpp"
#include "relations.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/path.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/physics.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

constexpr float kInfinity = std::numeric_limits<float>::infinity();
constexpr float kFar = 1.0e6f;            // meters: farther than anything in a scene
constexpr std::size_t kMaxContactPoints = 60000;  // vertices tested per side when resting objects
constexpr int kMaxScatter = 5000;
constexpr std::size_t kMaxScatterObjects = 50000;  // copies times the parts of each

json schema(const std::string& text) {
    return json::parse(text);
}

float number_in(const json& args, const char* key, float fallback, float low, float high) {
    const float value = optional_number(args, key).value_or(fallback);
    if (!(value >= low && value <= high)) {
        throw std::invalid_argument(std::string("'") + key + "' must be between " + std::to_string(low) + " and " + std::to_string(high));
    }
    return value;
}

bool boolean(const json& args, const char* key, bool fallback) {
    if (!args.contains(key)) return fallback;
    if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
    return args.at(key).get<bool>();
}

int axis_index(const std::string& axis) {
    if (axis == "x") return 0;
    if (axis == "y") return 1;
    if (axis == "z") return 2;
    throw std::invalid_argument("an axis must be \"x\", \"y\" or \"z\"");
}

const char* axis_name(int axis) {
    return axis == 0 ? "x" : axis == 1 ? "y" : "z";
}

}  // namespace

glm::vec3 world_location(const Scene& scene, const Object& object) {
    return glm::vec3(scene.world_matrix(object)[3]);
}

Bounds body_bounds(const Scene& scene, const Object& object) {
    Bounds bounds;
    for (const ObjectId id : ops::with_descendants(scene, object.id)) {
        const Object* o = scene.find(id);
        if (o != nullptr && o->visible) bounds.expand(scene.world_bounds(*o));
    }
    if (bounds.empty) bounds.expand(world_location(scene, object));
    return bounds;
}

void move_world(Scene& scene, Object& object, const glm::vec3& offset) {
    const glm::mat3 parent(scene.parent_matrix(object));
    if (std::abs(glm::determinant(parent)) < 1e-12f) {
        throw std::invalid_argument("'" + object.name + "' cannot be moved: its parent is scaled to zero");
    }
    object.transform.translation += glm::inverse(parent) * offset;
}

bool set_world_matrix(Scene& scene, Object& object, const glm::mat4& world) {
    const glm::mat4 parent = scene.parent_matrix(object);
    if (std::abs(glm::determinant(parent)) < 1e-12f) {
        throw std::invalid_argument("'" + object.name + "' cannot be turned: its parent is scaled to zero");
    }
    bool exact = true;
    object.transform = transform_from_matrix(glm::inverse(parent) * world, &exact);
    return exact;
}

// The turn that takes unit vector `from` onto unit vector `to`.
glm::mat4 rotation_between(const glm::vec3& from, const glm::vec3& to) {
    const float c = std::clamp(glm::dot(from, to), -1.0f, 1.0f);
    glm::vec3 axis = glm::cross(from, to);
    if (glm::length(axis) < 1e-6f) {
        if (c > 0.0f) return glm::mat4(1.0f);
        axis = glm::cross(from, std::abs(from.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0));  // opposite: any perpendicular axis
    }
    return glm::rotate(glm::mat4(1.0f), std::acos(c), glm::normalize(axis));
}

// Rounded to 0.1 mm, as a double so JSON shows 2.1 rather than 2.0999999046.
double rounded(float value) {
    const double r = std::round(static_cast<double>(value) * 1e4) / 1e4;
    return r == 0.0 ? 0.0 : r;  // no -0
}

static std::string meters(float value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.3g", static_cast<double>(value));
    return text;
}

static std::string object_name(const Scene& scene, ObjectId id) {
    const Object* o = scene.find(id);
    return o != nullptr ? o->name : std::string();
}

// ---- resting on surfaces ----

bool is_part_of(const Scene& scene, const Object& object, ObjectId target) {
    const Object* o = &object;
    while (o->id != target) {
        if (o->recipe_part.empty()) return false;
        o = scene.find(o->parent);
        if (o == nullptr) return false;
    }
    return true;
}

BodyShape body_shape(const Scene& scene, const std::vector<ObjectId>& body) {
    BodyShape shape;
    const glm::mat4 inverse = glm::inverse(scene.world_matrix(*scene.find(body.front())));
    for (const ObjectId id : body) {
        const Object& part = *scene.find(id);
        if (part.type != ObjectType::Mesh || !part.shown_mesh()) continue;
        const Bounds b = part.shown_mesh()->bounds();
        if (b.empty) continue;
        const glm::mat4 to_own = id == body.front() ? glm::mat4(1.0f) : inverse * scene.world_matrix(part);
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 corner((k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z);
            shape.box.expand(glm::vec3(to_own * glm::vec4(corner, 1.0f)));
        }
        const std::vector<glm::vec3>& vertices = part.shown_mesh()->positions;
        const std::size_t step = std::max<std::size_t>(1, vertices.size() / 512);
        for (std::size_t v = 0; v < vertices.size(); v += step) shape.points.push_back(glm::vec3(to_own * glm::vec4(vertices[v], 1.0f)));
    }
    return shape;
}

Footing footing_of(const BodyShape& shape, const glm::mat4& turned, const glm::vec3& up, bool leans) {
    Footing f;
    f.up = up;
    f.bottom = kInfinity;
    const glm::mat3 turn(turned);
    for (const glm::vec3& p : shape.points) f.bottom = std::min(f.bottom, glm::dot(turn * p, up));
    Bounds box;
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 corner((k & 1) ? shape.box.max.x : shape.box.min.x, (k & 2) ? shape.box.max.y : shape.box.min.y, (k & 4) ? shape.box.max.z : shape.box.min.z);
        box.expand(turn * corner);
    }
    f.extent = box.size();
    f.reach = 0.5f * std::max({f.extent.x, f.extent.y, f.extent.z});
    glm::vec3 across(f.extent.x, 0.0f, 0.0f), along(0.0f, f.extent.y, 0.0f);
    if (leans) {
        // "Under" is along its own up, so copies tilted to a slope or a ball are tested against it, not
        // against what lies straight below.
        const glm::vec3 side = std::abs(up.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0);
        across = glm::normalize(glm::cross(up, side)) * (2.0f * f.reach);
        along = glm::cross(up, glm::normalize(across)) * (2.0f * f.reach);
    }
    f.corners = {-0.35f * across - 0.35f * along, 0.35f * across - 0.35f * along, -0.35f * across + 0.35f * along, 0.35f * across + 0.35f * along};
    f.contact = f.corners;
    if (!leans) {
        // Its lowest twentieth is what meets the surface. As much of that as of the footprint.
        const float band = f.bottom + 0.05f * f.extent.z;
        Bounds low;
        for (const glm::vec3& p : shape.points) {
            if (const glm::vec3 q = turn * p; glm::dot(q, up) <= band) low.expand(q);
        }
        if (!low.empty) {
            for (int k = 0; k < 4; ++k) {
                f.contact[static_cast<std::size_t>(k)] = {low.center().x + ((k & 1) ? 0.35f : -0.35f) * low.size().x, low.center().y + ((k & 2) ? 0.35f : -0.35f) * low.size().y, 0.0f};
            }
        }
    }
    return f;
}

static std::optional<ops::SceneHit> under_corner(const ops::SceneGeometry& surface, const Footing& footing, const glm::vec3& at) {
    return surface.cast(at + footing.up * footing.reach, -footing.up, 2.0f * footing.reach);
}

bool held_up(const ops::SceneGeometry& surface, const Footing& footing, const glm::vec3& point) {
    return std::all_of(footing.corners.begin(), footing.corners.end(), [&](const glm::vec3& corner) { return under_corner(surface, footing, point + corner).has_value(); });
}

float sink_under(const ops::SceneGeometry& surface, const Footing& footing, const glm::vec3& point) {
    float lowest = 0.0f;
    for (const glm::vec3& corner : footing.contact) {
        if (const auto under = under_corner(surface, footing, point + corner)) lowest = std::max(lowest, under->distance - footing.reach);
    }
    return std::min(lowest, 0.5f * footing.extent.z);
}

// How far the object and everything attached to it can move along `direction` before touching
// another shape (or the ground plane z = 0). Shapes are tested at their vertices both ways: the
// mover's vertices against the others' surfaces, and the others' vertices against the mover's.
Contact find_contact(const Scene& scene, const Object& object, const glm::vec3& direction, std::optional<ObjectId> onto, bool ground,
                     const ops::SceneGeometry* ready) {
    const std::vector<ObjectId> body = ops::with_descendants(scene, object.id);
    const std::unordered_set<ObjectId> in_body(body.begin(), body.end());
    // The mover's own vertices and box. Its triangles are only indexed if something reaches into its path.
    std::vector<glm::vec3> mover_points;
    Bounds mb;
    for (const ObjectId id : body) {
        const Object& o = *scene.find(id);
        const std::shared_ptr<const Mesh>& mesh = o.shown_mesh();
        if (o.type != ObjectType::Mesh || !o.visible || !mesh || mesh->indices.size() < 3) continue;
        const std::size_t first = mover_points.size();
        const glm::mat4 world = scene.world_matrix(o);
        for (const glm::vec3& p : mesh->positions) mover_points.emplace_back(world * glm::vec4(p, 1.0f));
        for (const std::uint32_t k : mesh->indices) mb.expand(mover_points[first + k]);
    }
    if (mb.empty) throw std::invalid_argument("'" + object.name + "' has no visible shape to rest on anything");
    std::optional<ops::SceneGeometry> made;
    if (ready == nullptr) made.emplace(scene, [&](const Object& o) { return in_body.count(o.id) == 0 && (!onto || is_part_of(scene, o, *onto)); });
    const ops::SceneGeometry& others = ready != nullptr ? *ready : *made;

    const float scale = 1.0f + std::max({std::abs(mb.min.x), std::abs(mb.min.y), std::abs(mb.min.z), std::abs(mb.max.x), std::abs(mb.max.y), std::abs(mb.max.z)});
    const float eps = 1e-4f * scale;

    // Test points move a hair toward the mover's middle, across the motion, so that rays from corners
    // that line up exactly with another shape's corners and edges (equal boxes stacked) meet its faces
    // instead of slipping along them.
    const glm::vec3 middle = mb.center();
    const auto inward = [&](const glm::vec3& point) {
        glm::vec3 across = middle - point;
        across -= direction * glm::dot(across, direction);
        return point + across * 1e-3f;
    };
    Contact best, overlap;
    overlap.move = 0.0f;
    const auto consider = [&](float move, ObjectId on, bool is_ground) {
        if (move < best.move) best = {move, on, is_ground, false};
    };
    const auto inside = [&](float move, ObjectId on, bool is_ground) {
        if (move < overlap.move) overlap = {move, on, is_ground, true};
    };
    // A ray from `start` that first meets a surface from behind starts inside a closed shape, if going
    // the other way also leaves that shape through its surface from behind. Otherwise it is just the
    // back of an open surface, which counts like any other.
    const auto test = [&](const ops::SceneGeometry& target, const glm::vec3& point, const glm::vec3& d, bool mover_is_target) {
        std::optional<ops::SceneHit> hit = target.cast(point - d * eps, d, kFar);
        // A surface the point lies on and moves away from does not hold it back.
        if (hit && !hit->front && hit->distance <= 2.0f * eps) hit = target.cast(point + d * eps, d, kFar);
        if (!hit) return;
        const ObjectId on = mover_is_target ? 0 : hit->object;
        if (!hit->front) {
            const std::optional<ops::SceneHit> out = target.cast(point + d * eps, -d, kFar);
            if (out && out->object == hit->object && !out->front) {
                inside(-(out->distance - eps), on, false);
                return;
            }
        }
        consider(hit->distance - eps, on, false);
    };
    const auto stride = [](std::size_t count) { return std::max<std::size_t>(1, count / kMaxContactPoints); };

    // A point still further from the others' box than something is known to touch cannot touch first, nor
    // be inside anything: a ray from the point furthest along tells how far that is, and most of a ball or
    // a chair needs no rays at all.
    const std::size_t step = stride(mover_points.size());
    float box_near = kInfinity;
    if (!others.empty()) {
        const Bounds b = others.bounds();
        for (int k = 0; k < 8; ++k) {
            box_near = std::min(box_near, glm::dot(direction, glm::vec3((k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z)));
        }
    }
    float reach_known = kInfinity;
    {
        std::size_t furthest = 0;
        for (std::size_t i = 0; i < mover_points.size(); i += step) {
            if (glm::dot(direction, mover_points[i]) > glm::dot(direction, mover_points[furthest])) furthest = i;
        }
        test(others, inward(mover_points[furthest]), direction, false);
        if (!overlap.was_inside) reach_known = best.move;
        best = {};  // found again below, in the order of the points
        overlap = {};
        overlap.move = 0.0f;
    }
    for (std::size_t i = 0; i < mover_points.size(); i += step) {
        if (box_near - glm::dot(direction, mover_points[i]) > std::min(reach_known, best.move) + 4.0f * eps) continue;
        test(others, inward(mover_points[i]), direction, false);
    }
    // Others' vertices reaching up into the mover's path: only those within the box it sweeps.
    if (!others.empty()) {
        const float reach = std::isfinite(best.move) ? std::max(best.move, 0.0f) + eps
                                                     : glm::length(others.bounds().size()) + glm::length(others.bounds().center() - mb.center());
        Bounds swept = mb;
        swept.expand(mb.min + direction * reach);
        swept.expand(mb.max + direction * reach);
        swept.min -= glm::vec3(eps);
        swept.max += glm::vec3(eps);
        swept.empty = false;
        std::vector<ObjectId> owner_of;
        const std::vector<glm::vec3> near = others.points_in(swept, &owner_of);
        // Rays go from the other's vertex back toward the mover; what they hit is reported as the
        // object the vertex belongs to.
        std::optional<ops::SceneGeometry> moving;
        if (!near.empty()) moving.emplace(scene, [&](const Object& o) { return in_body.count(o.id) != 0; });
        for (std::size_t i = 0; i < near.size(); i += stride(near.size())) {
            const glm::vec3 q = inward(near[i]);
            std::optional<ops::SceneHit> hit = moving->cast(q + direction * eps, -direction, kFar);
            if (hit && !hit->front && hit->distance <= 2.0f * eps) hit = moving->cast(q - direction * eps, -direction, kFar);
            if (!hit) continue;
            const ObjectId on = owner_of[i];
            if (!hit->front) {
                const std::optional<ops::SceneHit> out = moving->cast(q - direction * eps, direction, kFar);
                if (out && out->object == hit->object && !out->front) {
                    inside(-(out->distance - eps), on, false);
                    continue;
                }
            }
            consider(hit->distance - eps, on, false);
        }
    }
    // The ground plane z = 0 holds up only what has nothing else below it, so terrain that dips
    // under z = 0 is still found.
    if (ground && direction.z < -1e-6f && !std::isfinite(best.move) && !overlap.was_inside) {
        const float move = mb.min.z / -direction.z;
        if (move < 0.0f) {
            inside(move, 0, true);
        } else {
            consider(move, 0, true);
        }
    }
    if (overlap.was_inside) return overlap;
    return best;
}

// Cameras and lights have no shape to rest with: their origin goes `height` meters short of the first
// surface along the direction (eye height above the ground, a lamp above a table).
static json place_point(Scene& scene, Object& object, const glm::vec3& direction, std::optional<ObjectId> onto, bool ground, float height) {
    const glm::vec3 from = world_location(scene, object);
    const ops::SceneGeometry others(scene, [&](const Object& o) { return o.id != object.id && (!onto || o.id == *onto); });
    std::optional<ops::SceneHit> hit = others.cast(from, direction, kFar);
    if (!hit && !others.empty()) {
        // Perhaps it is below the surface (a camera under a hill): look again from beyond everything.
        const Bounds b = others.bounds();
        const float back = glm::length(b.size()) + glm::length(b.center() - from) + 1.0f;
        hit = others.cast(from - direction * back, direction, kFar);
    }
    glm::vec3 point;
    std::string on;
    if (hit) {
        point = hit->point;
        on = object_name(scene, hit->object);
    } else if (ground && direction.z < -1e-6f) {
        point = from + direction * (from.z / -direction.z);
        on = "ground";
    } else {
        throw std::invalid_argument("there is no surface " + std::string(direction.z < -0.99f ? "below" : "in that direction from") + " '" +
                                    object.name + "'");
    }
    const glm::vec3 target = point - direction * height;
    move_world(scene, object, target - from);
    return {{"name", object.name}, {"moved", rounded(glm::length(target - from))}, {"location", to_json(world_location(scene, object))},
            {"above", on}, {"height", rounded(height)}};
}

glm::mat4 tilt_to_surface(Scene& scene, Object& object, const glm::vec3& direction, std::optional<ObjectId> onto, bool ground, json& warnings) {
    // Tilt so the object's current up (against the direction) follows the surface below its middle.
    const std::vector<ObjectId> body = ops::with_descendants(scene, object.id);
    const std::unordered_set<ObjectId> in_body(body.begin(), body.end());
    const ops::SceneGeometry others(scene, [&](const Object& o) { return in_body.count(o.id) == 0 && (!onto || is_part_of(scene, o, *onto)); });
    const Bounds own = body_bounds(scene, object);
    const std::optional<ops::SceneHit> below = others.cast(own.center(), direction, kFar, true);
    glm::vec3 normal = -direction;
    if (below) {
        normal = below->normal;
    } else if (ground && direction.z < -1e-6f) {
        normal = glm::vec3(0, 0, 1);
    }
    // Over its whole footprint: the plane that best fits the surface under a 5 x 5 grid of points,
    // so a car on a bumpy road or a crate on rough ground sits on the slope, not on one bump.
    {
        const glm::vec3 d = glm::normalize(direction);
        const glm::vec3 u = glm::normalize(std::abs(d.z) < 0.9f ? glm::cross(d, glm::vec3(0, 0, 1)) : glm::cross(d, glm::vec3(1, 0, 0)));
        const glm::vec3 v = glm::cross(d, u);
        const glm::vec3 half = 0.5f * own.size();
        const float reach_u = std::abs(u.x) * half.x + std::abs(u.y) * half.y + std::abs(u.z) * half.z;
        const float reach_v = std::abs(v.x) * half.x + std::abs(v.y) * half.y + std::abs(v.z) * half.z;
        double m[3][4] = {};
        int hits = 0;
        for (int i = 0; i < 5; ++i) {
            for (int j = 0; j < 5; ++j) {
                const float s = reach_u * (static_cast<float>(i) / 2.0f - 1.0f) * 0.9f, t = reach_v * (static_cast<float>(j) / 2.0f - 1.0f) * 0.9f;
                const glm::vec3 from = own.center() + u * s + v * t;
                std::optional<ops::SceneHit> hit = others.cast(from, direction, kFar, true);
                float h = 0.0f;
                if (hit) {
                    h = -glm::dot(hit->point - own.center(), d);
                } else if (ground && d.z < -1e-6f) {
                    h = -glm::dot(from + d * ((0.0f - from.z) / d.z) - own.center(), d);
                } else {
                    continue;
                }
                const double row[3] = {s, t, 1.0};
                for (int a = 0; a < 3; ++a) {
                    for (int b = 0; b < 3; ++b) m[a][b] += row[a] * row[b];
                    m[a][3] += row[a] * h;
                }
                ++hits;
            }
        }
        bool solved = hits >= 6;
        for (int c = 0; c < 3 && solved; ++c) {  // Gauss-Jordan with partial pivoting
            int pivot = c;
            for (int r = c + 1; r < 3; ++r) {
                if (std::abs(m[r][c]) > std::abs(m[pivot][c])) pivot = r;
            }
            if (std::abs(m[pivot][c]) < 1e-12) {
                solved = false;
                break;
            }
            for (int k = 0; k < 4; ++k) std::swap(m[c][k], m[pivot][k]);
            for (int r = 0; r < 3; ++r) {
                if (r == c) continue;
                const double f = m[r][c] / m[c][c];
                for (int k = c; k < 4; ++k) m[r][k] -= f * m[c][k];
            }
        }
        if (solved) {
            const float a = static_cast<float>(m[0][3] / m[0][0]), b = static_cast<float>(m[1][3] / m[1][1]);
            const glm::vec3 fitted = glm::normalize(-d - a * u - b * v);
            if (glm::dot(fitted, -d) > 0.2f) normal = fitted;
        }
    }
    const glm::mat4 world = scene.world_matrix(object);
    const glm::vec3 pivot(world[3]);
    const glm::mat4 lean = rotation_between(-direction, normal);
    const glm::mat4 turn = glm::translate(glm::mat4(1.0f), pivot) * lean * glm::translate(glm::mat4(1.0f), -pivot);
    if (!set_world_matrix(scene, object, turn * world)) {
        warnings.push_back("'" + object.name + "' could not be tilted exactly: its parent is scaled unevenly");
    }
    return lean;
}

// `found` is what it came to rest on, and `tilt` how it was leaned.
static json place_on(Scene& scene, Object& object, const glm::vec3& direction, std::optional<ObjectId> onto, bool ground, bool align,
                     float gap, json& warnings, Contact& found, glm::mat4& tilt) {
    // Over the target first, if it is not there already: above its top, and above its middle when it
    // is beside it.
    if (onto && direction.z < -0.99f) {
        const Bounds target = body_bounds(scene, *scene.find(*onto));
        const Bounds own = body_bounds(scene, object);
        const glm::vec3 center = own.center();
        glm::vec3 offset(0.0f);
        if (center.x < target.min.x || center.x > target.max.x || center.y < target.min.y || center.y > target.max.y) {
            offset = glm::vec3(target.center().x - center.x, target.center().y - center.y, 0.0f);
        }
        if (own.min.z < target.max.z) offset.z = target.max.z - own.min.z + 0.01f * (1.0f + own.size().z);
        if (offset != glm::vec3(0.0f)) move_world(scene, object, offset);
    }
    if (align) tilt = tilt_to_surface(scene, object, direction, onto, ground, warnings);
    const Contact contact = find_contact(scene, object, direction, onto, ground);
    if (!std::isfinite(contact.move)) {
        throw std::invalid_argument("there is nothing " + std::string(direction.z < -0.99f ? "below" : "in that direction from") + " '" +
                                    object.name + "'" + (onto ? " on '" + object_name(scene, *onto) + "'" : std::string()) +
                                    (ground ? "" : "; pass ground: true to rest it on the ground"));
    }
    found = contact;
    const float move = contact.move - gap;
    move_world(scene, object, direction * move);
    const std::string on = contact.ground ? "ground" : object_name(scene, contact.on);
    if (contact.was_inside) {
        warnings.push_back("'" + object.name + "' was partly inside " + (contact.ground ? std::string("the ground") : "'" + on + "'") +
                           " and was moved out of it");
    }
    json result = {{"name", object.name}, {"moved", rounded(move)}, {"location", to_json(world_location(scene, object))}};
    if (!on.empty()) result["resting_on"] = on;
    return result;
}

namespace {

// ---- random numbers that are the same on every platform ----

struct Random {
    std::mt19937 engine;
    explicit Random(std::uint32_t seed) : engine(seed) {}
    float uniform() { return static_cast<float>(engine() >> 8) * (1.0f / 16777216.0f); }
    float between(float a, float b) { return a + (b - a) * uniform(); }
};

// ---- falling ----

constexpr std::size_t kMaxFalling = 500;
constexpr std::size_t kMaxStaticTriangles = 4'000'000;
constexpr std::size_t kMaxMovingTriangles = 200'000;

// The Euler angles for `rotation` (the same turn) closest to `previous`, so keys sampled from a
// tumbling object do not swing the long way round between them.
glm::vec3 nearest_euler(const glm::vec3& rotation, const glm::vec3& previous) {
    const auto wrap = [](glm::vec3 e, const glm::vec3& near) {
        for (int i = 0; i < 3; ++i) e[i] += 360.0f * std::round((near[i] - e[i]) / 360.0f);
        return e;
    };
    const glm::vec3 a = wrap(rotation, previous);
    const glm::vec3 b = wrap(glm::vec3(rotation.x + 180.0f, 180.0f - rotation.y, rotation.z + 180.0f), previous);
    const auto distance = [&](const glm::vec3& e) { return std::abs(e.x - previous.x) + std::abs(e.y - previous.y) + std::abs(e.z - previous.z); };
    return distance(a) <= distance(b) ? a : b;
}

// The separate pieces of a mesh (parts that share no vertex: a chair's legs as one mesh, a
// dumbbell's weights), in world positions, so each collides as its own hull. A mesh of very many
// pieces (leaves, gravel) stays one.
constexpr std::size_t kMaxPieces = 16;

void add_pieces(const Mesh& mesh, const glm::mat4& world, std::vector<std::vector<glm::vec3>>& out) {
    const ops::SharedVertexMesh welded = ops::weld(mesh);
    std::vector<std::uint32_t> group(welded.positions.size());
    for (std::uint32_t i = 0; i < group.size(); ++i) group[i] = i;
    const auto root = [&](std::uint32_t i) {
        while (group[i] != i) i = group[i] = group[group[i]];
        return i;
    };
    for (std::size_t t = 0; t + 2 < welded.indices.size(); t += 3) {
        const std::uint32_t a = root(welded.indices[t]);
        group[root(welded.indices[t + 1])] = a;
        group[root(welded.indices[t + 2])] = a;
    }
    std::unordered_map<std::uint32_t, std::size_t> piece_of;
    std::vector<std::vector<glm::vec3>> pieces;
    for (std::uint32_t i = 0; i < welded.positions.size(); ++i) {
        const auto [it, added] = piece_of.emplace(root(i), pieces.size());
        if (added) pieces.emplace_back();
        pieces[it->second].emplace_back(world * glm::vec4(welded.positions[i], 1.0f));
    }
    if (pieces.size() > kMaxPieces) {
        std::vector<glm::vec3> all;
        for (const auto& p : pieces) all.insert(all.end(), p.begin(), p.end());
        pieces = {std::move(all)};
    }
    for (auto& p : pieces) {
        if (p.size() >= 3) out.push_back(std::move(p));
    }
}

}  // namespace

CommandResult drop_objects(Scene& scene, const json& args) {
    ops::DropSettings settings;
    settings.friction = number_in(args, "friction", 0.5f, 0.0f, 2.0f);
    settings.bounce = number_in(args, "bounce", 0.0f, 0.0f, 1.0f);
    settings.rolling = number_in(args, "rolling", 0.05f, 0.0f, 0.5f);
    settings.max_time = number_in(args, "time", 10.0f, 0.1f, 60.0f);
    settings.ground = boolean(args, "ground", true);
    const bool animate = boolean(args, "animate", false);
    const float start = number_in(args, "start", 0.0f, 0.0f, 3600.0f - 60.0f);
    const float fps = number_in(args, "fps", 24.0f, 1.0f, 60.0f);
    if (!animate && args.contains("fps")) throw std::invalid_argument("'fps' goes with animate: true");
    if (animate) settings.record_rate = fps;
    const bool compound = boolean(args, "compound", true);
    const bool keep = boolean(args, "keep", false);
    if (keep) {
        for (const auto& [key, unused] : args.items()) {
            if (key != "names" && key != "collection" && key != "keep") throw std::invalid_argument("'keep' goes with the default settings: '" + key + "' would be lost when they fall again");
        }
    }
    const json each = args.contains("each") ? args.at("each") : json::object();
    if (!each.is_object()) throw std::invalid_argument("'each' must be an object of settings by object name");

    // What falls: the named objects, without those already riding on another named one.
    std::vector<ObjectId> ids = target_objects(scene, args);
    const std::unordered_set<ObjectId> named(ids.begin(), ids.end());
    json warnings = json::array();
    std::vector<Object*> falling;
    std::unordered_set<ObjectId> moving;
    ops::evaluate_modifiers(scene);
    std::vector<ops::DropBody> shapes;
    std::unordered_set<std::string> used_each;
    for (const ObjectId id : ids) {
        Object& o = *scene.find(id);
        bool riding = false;
        for (const Object* p = o.parent != 0 ? scene.find(o.parent) : nullptr; p != nullptr; p = p->parent != 0 ? scene.find(p->parent) : nullptr) {
            riding = riding || named.count(p->id) > 0;
        }
        if (riding) continue;
        if (o.animation.has_path() || o.animation.track != 0) {
            throw std::invalid_argument("'" + o.name + "' follows a path or tracks an object: remove that first (follow_path remove, track_object stop)");
        }
        ops::DropBody body;
        body.friction = settings.friction;
        body.bounce = settings.bounce;
        body.rolling = settings.rolling;
        std::vector<glm::vec3> points;
        for (const ObjectId part : ops::with_descendants(scene, id)) {
            const Object* d = scene.find(part);
            if (d == nullptr || !d->visible || d->type != ObjectType::Mesh || !d->shown_mesh()) continue;
            const glm::mat4 world = scene.world_matrix(*d);
            if (compound) add_pieces(*d->shown_mesh(), world, body.pieces);
            for (const glm::vec3& v : d->shown_mesh()->positions) points.emplace_back(world * glm::vec4(v, 1.0f));
        }
        // Too many pieces in all: one outline, which is quicker and nearly the same.
        if (!compound || body.pieces.size() > 4 * kMaxPieces || body.pieces.empty()) body.pieces = {points};
        if (each.contains(o.name)) {
            const json& own = each.at(o.name);
            if (!own.is_object()) throw std::invalid_argument("'each' for '" + o.name + "' must be an object");
            for (const auto& [key, value] : own.items()) {
                if (key != "friction" && key != "bounce" && key != "rolling" && key != "density" && key != "velocity" && key != "spin") {
                    throw std::invalid_argument("'each' for '" + o.name + "': unknown setting '" + key + "' (friction, bounce, rolling, density, velocity or spin)");
                }
            }
            body.friction = number_in(own, "friction", body.friction, 0.0f, 2.0f);
            body.bounce = number_in(own, "bounce", body.bounce, 0.0f, 1.0f);
            body.rolling = number_in(own, "rolling", body.rolling, 0.0f, 0.5f);
            body.density = number_in(own, "density", 1.0f, 0.001f, 1000.0f);
            if (auto v = optional_vec3(own, "velocity")) {
                if (glm::length(*v) > 100.0f) throw std::invalid_argument("'velocity' for '" + o.name + "' must be under 100 m/s");
                body.velocity = *v;
            }
            if (auto s = optional_vec3(own, "spin")) {
                if (glm::length(*s) > 3600.0f) throw std::invalid_argument("'spin' for '" + o.name + "' must be under 3600 degrees per second");
                body.spin = glm::radians(*s);
            }
            used_each.insert(o.name);
        }
        if (points.empty()) {
            warnings.push_back("'" + o.name + "' has no shape to fall with, so it stays where it is");
            continue;
        }
        for (const ObjectId part : ops::with_descendants(scene, id)) moving.insert(part);
        falling.push_back(&o);
        shapes.push_back(std::move(body));
    }
    for (const auto& [name, value] : each.items()) {
        if (used_each.count(name) == 0) throw std::invalid_argument("'each' names '" + name + "', which is not one of the objects that fall");
    }
    if (falling.empty()) throw std::invalid_argument("none of them has a shape that can fall");
    if (falling.size() > kMaxFalling) {
        throw std::invalid_argument("at most " + std::to_string(kMaxFalling) + " objects can fall at once");
    }

    // What moves from 'start' on (keys, a path, clips, bones: a paddle, a conveyor, a character)
    // pushes and carries them; everything else that is visible holds them up. Both collide as
    // their exact triangles.
    const Scene at_start = posed(scene, start);
    const std::vector<ObjectId> animated =
        ops::moving_objects(scene, start, settings.max_time, [&](const Object& o) { return moving.count(o.id) == 0; });
    const std::unordered_set<ObjectId> animated_ids(animated.begin(), animated.end());
    const ops::SceneGeometry moving_start(at_start, [&](const Object& o) { return animated_ids.count(o.id) != 0; });
    if (moving_start.triangle_count() > kMaxMovingTriangles) {
        throw std::invalid_argument("the moving objects have too many triangles (" + std::to_string(moving_start.triangle_count()) +
                                    ") for things to collide with");
    }
    const ops::MovingSurface pushing = ops::moving_surface(scene, start, animated);
    const ops::SceneGeometry rest(at_start, [&](const Object& o) { return moving.count(o.id) == 0 && animated_ids.count(o.id) == 0; });
    if (rest.triangle_count() > kMaxStaticTriangles) {
        throw std::invalid_argument("the scene has too many triangles (" + std::to_string(rest.triangle_count()) + ") for objects to fall onto");
    }
    std::vector<glm::vec3> corners;
    corners.reserve(rest.triangle_count() * 3);
    for (std::size_t t = 0; t < rest.triangle_count(); ++t) {
        const std::array<glm::vec3, 3> tri = rest.corners(t);
        corners.insert(corners.end(), tri.begin(), tri.end());
    }
    const ops::Bvh statics(std::move(corners));

    ops::DropResult result;
    try {
        result = ops::simulate_drop(shapes, &statics, settings, pushing.triangle_count > 0 ? &pushing : nullptr);
    } catch (const std::invalid_argument& e) {
        // "body N ..." names an object instead.
        const std::string text = e.what();
        std::size_t index = SIZE_MAX;
        if (text.rfind("body ", 0) == 0) index = static_cast<std::size_t>(std::strtoull(text.c_str() + 5, nullptr, 10));
        if (index < falling.size()) {
            throw std::invalid_argument("'" + falling[index]->name + "' cannot fall: it is too thin to have an inside");
        }
        throw;
    }

    json dropped = json::array();
    std::size_t still_moving = 0;
    std::vector<std::pair<ObjectId, glm::mat4>> starts;
    for (std::size_t i = 0; i < falling.size(); ++i) {
        Object& o = *falling[i];
        const glm::mat4 before = scene.world_matrix(o);
        if (keep && !result.fell_away[i] && !o.animation.keyed()) starts.emplace_back(o.id, before);
        const glm::mat4 parent_inverse = glm::inverse(scene.parent_matrix(o));
        if (animate) {
            const bool had = !o.animation.location.empty() || !o.animation.rotation.empty();
            o.animation.location.clear();
            o.animation.rotation.clear();
            glm::vec3 previous = o.transform.rotation;
            for (std::size_t f = 0; f < result.frame_times.size(); ++f) {
                const Transform t = transform_from_matrix(parent_inverse * result.frames[i][f] * before);
                previous = f == 0 ? o.transform.rotation : nearest_euler(t.rotation, previous);
                const float time = start + result.frame_times[f];
                set_keyframe(o.animation.location, Keyframe{time, f == 0 ? o.transform.translation : t.translation, Interpolation::Linear});
                set_keyframe(o.animation.rotation, Keyframe{time, previous, Interpolation::Linear});
            }
            if (had) warnings.push_back("'" + o.name + "' had location or rotation keys; the fall replaced them");
        } else if (o.animation.keyed()) {
            warnings.push_back("'" + o.name + "' has keyframes, which override where it settled");
        }
        const glm::vec3 rotation = o.transform.rotation;
        if (!set_world_matrix(scene, o, result.motion[i] * before)) {
            warnings.push_back("'" + o.name + "' could not keep its exact shape: its parent is scaled unevenly");
        }
        o.transform.rotation = nearest_euler(o.transform.rotation, animate && !o.animation.rotation.empty() ? o.animation.rotation.back().value : rotation);
        json entry = {{"name", o.name},
                      {"location", to_json(o.transform.translation)},
                      {"rotation", to_json(o.transform.rotation)},
                      {"moved", rounded(glm::length(glm::vec3(scene.world_matrix(o)[3]) - glm::vec3(before[3])))}};
        if (result.fell_away[i]) {
            entry["fell_away"] = true;
            warnings.push_back("'" + o.name + "' fell with nothing below to land on; it is far below the scene now");
        } else if (!result.settled[i]) {
            entry["still_moving"] = true;
            ++still_moving;
        }
        dropped.push_back(entry);
    }
    if (still_moving > 0) {
        warnings.push_back(std::to_string(still_moving) + " of them were still moving after " + meters(result.time) +
                           " s; give a longer 'time' to let them settle");
    }
    ops::evaluate_modifiers(scene);
    keep_settled(scene, starts);
    json out = {{"dropped", dropped}, {"seconds", rounded(result.time)}};
    if (!animated.empty()) {
        json names = json::array();
        for (const ObjectId id : animated) names.push_back(scene.find(id)->name);
        out["moving"] = names;
    }
    if (animate) {
        out["keys"] = result.frame_times.size();
        out["animation_end"] = scene.animation_end();
    }
    if (!warnings.empty()) out["warnings"] = warnings;
    return CommandResult::success(out);
}

namespace {

// ---- scattering ----

// What the active camera looks at, to keep copies from standing in its way and to place some where it sees them.
struct CameraView {
    glm::vec3 eye, forward, right, up;
    float wide, high;  // half the picture, at one meter from the camera

    explicit CameraView(const Scene& scene, const Object& camera) {
        const glm::mat4 m = scene.world_matrix(camera);
        eye = glm::vec3(m[3]);
        forward = -glm::normalize(glm::vec3(m[2]));
        right = glm::normalize(glm::vec3(m[0]));
        up = glm::normalize(glm::vec3(m[1]));
        wide = 18.0f / std::max(camera.camera.lens, 1.0f);
        high = wide / 1.5f;
    }

    bool holds(const glm::vec3& point) const {
        const glm::vec3 to = point - eye;
        const float away = glm::dot(to, forward);
        return away > 0.0f && std::abs(glm::dot(to, right)) < 0.95f * wide * away && std::abs(glm::dot(to, up)) < 0.95f * high * away;
    }

    // In the way: the camera stands in it, or it is in view and nearer than it is large (4 m are enough for a tree).
    bool blocked_by(const Bounds& box) const {
        const glm::vec3 size = box.size();
        const float largest = std::max({size.x, size.y, size.z});
        const float gap = glm::distance(eye, glm::clamp(eye, box.min, box.max));
        if (gap < 0.2f * std::min(largest, 1.0f)) return true;
        if (gap >= std::min(largest, 4.0f)) return false;
        const glm::vec3 to = box.center() - eye;
        const float away = glm::length(to), radius = 0.5f * glm::length(size);
        if (radius >= away) return true;
        return std::acos(glm::clamp(glm::dot(to / away, forward), -1.0f, 1.0f)) < std::atan(std::hypot(wide, high)) + std::asin(radius / away);
    }

    // Seen: its middle in the picture, not too small to notice, and not hidden behind what stands there.
    bool shows(const Bounds& box, const ops::SceneGeometry& others) const {
        const glm::vec3 middle = box.center();
        const float away = glm::dot(middle - eye, forward), tall = box.size().z;
        if (!holds(middle) || std::max({box.size().x, box.size().y, tall}) < 0.09f * high * away) return false;
        int seen = 0;
        for (const float up_to : {0.35f, 0.6f, 0.85f}) {
            const glm::vec3 to = glm::vec3(middle.x, middle.y, box.min.z + up_to * tall) - eye;
            const float far = glm::length(to);
            seen += others.cast(eye, to / far, 0.98f * far) ? 0 : 1;
        }
        return seen >= 2;
    }
};

CommandResult scatter_one(Scene& scene, const json& args) {
    ops::evaluate_modifiers(scene);
    const Object& source_object = require_object(scene, required_string(args, "source"));
    const Object& target_object = require_object(scene, required_string(args, "target"));
    if (source_object.id == target_object.id) throw std::invalid_argument("'source' and 'target' must be different objects");
    // The source with everything attached to it (a trunk with its crown, a chair with its legs).
    const std::vector<ObjectId> source_body = ops::with_descendants(scene, source_object.id);
    const BodyShape form = body_shape(scene, source_body);
    const Bounds& local = form.box;
    if (source_object.type != ObjectType::Mesh || local.empty) {
        throw std::invalid_argument("'" + source_object.name + "' has no shape to copy (nor do the objects attached to it)");
    }
    const ObjectId source_id = source_object.id, target_id = target_object.id;
    const int count = optional_integer(args, "count").value_or(0);
    if (count < 1 || count > kMaxScatter) throw std::invalid_argument("'count' must be between 1 and " + std::to_string(kMaxScatter));
    if (static_cast<std::size_t>(count) * source_body.size() > kMaxScatterObjects) {
        throw std::invalid_argument("'" + source_object.name + "' has " + std::to_string(source_body.size()) +
                                    " parts, so at most " + std::to_string(kMaxScatterObjects / source_body.size()) +
                                    " copies fit in one scatter");
    }
    const int seed = optional_integer(args, "seed").value_or(1);
    if (seed < 0) throw std::invalid_argument("'seed' must be 0 or more");
    const float min_distance = number_in(args, "min_distance", 0.0f, 0.0f, 1.0e4f);
    const float max_slope = number_in(args, "max_slope", 45.0f, 0.0f, 180.0f);
    const float rotation_random = number_in(args, "rotation_random", 360.0f, 0.0f, 360.0f);
    glm::vec2 scale_range(1.0f);
    if (args.contains("scale_range")) {
        const json& range = args.at("scale_range");
        if (!range.is_array() || range.size() != 2 || !range[0].is_number() || !range[1].is_number()) {
            throw std::invalid_argument("'scale_range' must be [smallest, largest]");
        }
        scale_range = glm::vec2(range[0].get<float>(), range[1].get<float>());
        if (!(scale_range.x > 0.0f && scale_range.y >= scale_range.x && scale_range.y <= 100.0f)) {
            throw std::invalid_argument("'scale_range' must be two factors with 0 < smallest <= largest <= 100");
        }
    }
    const bool align = boolean(args, "align_to_normal", false);
    const bool keep_apart = boolean(args, "keep_apart", true);
    const bool uncovered_only = boolean(args, "uncovered_only", true);
    // true: keep clear of every other object; a list: only of these (and their parts).
    bool avoid_objects = true;
    std::unordered_set<ObjectId> avoid_only;
    if (args.contains("avoid_objects") && args.at("avoid_objects").is_array()) {
        for (const json& name : args.at("avoid_objects")) {
            if (!name.is_string()) throw std::invalid_argument("'avoid_objects' must be true, false or a list of object names");
            for (const ObjectId id : ops::with_descendants(scene, require_object(scene, name.get<std::string>()).id)) avoid_only.insert(id);
        }
    } else {
        avoid_objects = boolean(args, "avoid_objects", true);
    }
    const bool hide_source = boolean(args, "hide_source", false);
    std::optional<CameraView> view;
    if (const Object* camera = scene.active_camera()) view.emplace(scene, *camera);
    const bool clear_view = view && boolean(args, "clear_view", true);
    const int in_view = std::min(optional_integer(args, "in_view").value_or(0), count);
    if (in_view < 0) throw std::invalid_argument("'in_view' must be 0 or more");

    // The target's surface, in the world, by area; only parts facing up enough.
    const ops::SceneGeometry surface(scene, [&](const Object& o) { return o.id == target_id; });
    if (surface.empty()) throw std::invalid_argument("'" + target_object.name + "' has no visible surface to scatter on");
    const float min_up = std::cos(glm::radians(max_slope));
    std::vector<std::size_t> faces;
    std::vector<float> cdf;
    float total = 0.0f;
    for (std::size_t t = 0; t < surface.triangle_count(); ++t) {
        const std::array<glm::vec3, 3> c = surface.corners(t);
        const glm::vec3 cross = glm::cross(c[1] - c[0], c[2] - c[0]);
        const float area = 0.5f * glm::length(cross);
        if (!(area > 0.0f) || cross.z / (2.0f * area) < min_up - 1e-6f) continue;
        total += area;
        faces.push_back(t);
        cdf.push_back(total);
    }
    if (faces.empty()) {
        throw std::invalid_argument("no part of '" + target_object.name + "' faces up within max_slope " + meters(max_slope) +
                                    " degrees; raise max_slope");
    }
    // Everything else, to see whether a spot is covered.
    const std::unordered_set<ObjectId> skip(source_body.begin(), source_body.end());
    const ops::SceneGeometry everything(scene, [&](const Object& o) { return skip.count(o.id) == 0; });
    const float top = everything.bounds().max.z + 1.0f;
    // Boxes of the other objects, for avoid_objects. One named there counts when it is hidden too: a
    // marker that keeps a clearing free.
    std::vector<Bounds> obstacles;
    std::vector<ObjectId> obstacle_ids;
    if (avoid_objects) {
        for (const Object& o : scene.objects()) {
            if (o.id == target_id || skip.count(o.id) != 0 || o.type != ObjectType::Mesh) continue;
            if (avoid_only.empty() ? !o.visible : avoid_only.count(o.id) == 0) continue;
            const Bounds b = scene.world_bounds(o);
            if (!b.empty) {
                obstacles.push_back(b);
                obstacle_ids.push_back(o.id);
            }
        }
    }
    // Their shapes too: the box of a road or path that follows hilly ground spans all its
    // heights, so a copy standing on a rise beside it would clear the box but overhang it.
    const std::unordered_set<ObjectId> obstacle_set(obstacle_ids.begin(), obstacle_ids.end());
    Scene shown = scene;  // with the hidden ones too
    for (const ObjectId id : obstacle_ids) {
        if (!shown.find(id)->visible) shown.find(id)->visible = true;
    }
    const ops::SceneGeometry obstacle_shapes(shown, [&](const Object& o) { return obstacle_set.count(o.id) != 0; });
    const float tolerance = 1e-4f * (1.0f + glm::length(everything.bounds().size()));
    // What the copies stay on when it changes: the whole thing, if the target is a part of it.
    const Object* whole = &target_object;
    while (!whole->recipe_part.empty() && scene.find(whole->parent) != nullptr) whole = scene.find(whole->parent);
    const ObjectId whole_id = whole->id;
    const ops::SceneGeometry standing(scene, [&](const Object& o) { return skip.count(o.id) == 0 && is_part_of(scene, o, whole_id); });
    // What turned spots away, to say so when copies do not fit.
    std::map<ObjectId, int> covered_by, blocked_by;
    int unsupported = 0;

    // The group the copies hang from.
    const std::string group_name = optional_string(args, "group").value_or(source_object.name + " scatter");
    if (group_name.empty()) throw std::invalid_argument("'group' must not be empty");
    ObjectId group_id = 0;
    if (const Object* existing = scene.find_by_name(group_name)) {
        if (existing->type != ObjectType::Mesh || existing->mesh || existing->parent != 0 ||
            glm::length(world_location(scene, *existing)) > 0.0f || existing->transform.rotation != glm::vec3(0.0f) ||
            existing->transform.scale != glm::vec3(1.0f)) {
            throw std::invalid_argument("'" + group_name + "' already exists and is not an unmoved scatter group; choose another 'group'");
        }
        group_id = existing->id;
    } else {
        Object group;
        group.name = group_name;
        group.kind = "group";
        group_id = scene.add(std::move(group));
    }

    // Copied: adding objects moves them. Parents come before their children.
    std::vector<Object> body;
    for (const ObjectId part_id : source_body) body.push_back(*scene.find(part_id));
    const Object& source = body.front();
    Random random(static_cast<std::uint32_t>(seed));
    std::vector<glm::vec3> spots;
    // The copies placed so far, by their base points in a grid of cells as wide as two of
    // them can reach each other: each with its footprint radius (a little under half its
    // width, so crowns may brush).
    struct Placed {
        glm::vec3 point;
        float radius;
    };
    std::vector<Placed> placed;
    const glm::vec3 local_size = local.size() * glm::abs(source.transform.scale) * scale_range.y;
    const float widest = 0.7f * glm::length(local_size);  // more than any copy's radius, however turned
    const float cell = std::max({min_distance, keep_apart ? 2.0f * widest : 0.0f, 1e-3f});
    std::unordered_map<std::int64_t, std::vector<std::uint32_t>> grid;
    const auto cell_key = [&](const glm::vec3& p, int dx, int dy, int dz) {
        const glm::ivec3 c = glm::ivec3(glm::floor(p / cell)) + glm::ivec3(dx, dy, dz);
        return (static_cast<std::int64_t>(c.x & 0x1fffff) << 42) | (static_cast<std::int64_t>(c.y & 0x1fffff) << 21) | static_cast<std::int64_t>(c.z & 0x1fffff);
    };
    const auto near_placed = [&](const glm::vec3& p, const auto& test) {
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const auto it = grid.find(cell_key(p, dx, dy, dz));
                    if (it == grid.end()) continue;
                    for (const std::uint32_t k : it->second) {
                        if (test(placed[k])) return true;
                    }
                }
            }
        }
        return false;
    };
    int crowded_out = 0, kept_clear = 0, in_sight = 0;
    std::vector<ObjectId> copies;
    json created = json::array();
    // First those that the camera is to see, if any are asked for; then the rest, anywhere.
    const int seek = view ? in_view * 1000 : 0;
    const int attempts = seek + count * 30 + 100;
    for (int attempt = 0; attempt < attempts && static_cast<int>(spots.size()) < count; ++attempt) {
        const bool seeking = attempt < seek && in_sight < in_view;
        if (attempt < seek && !seeking) attempt = seek;
        const float pick = random.uniform() * total;
        const std::size_t f = static_cast<std::size_t>(std::upper_bound(cdf.begin(), cdf.end(), pick) - cdf.begin());
        const std::array<glm::vec3, 3> c = surface.corners(faces[std::min(f, faces.size() - 1)]);
        float a = random.uniform(), b = random.uniform();
        const float yaw = random.uniform() * rotation_random;
        const float size = random.between(scale_range.x, scale_range.y);
        if (a + b > 1.0f) {
            a = 1.0f - a;
            b = 1.0f - b;
        }
        const glm::vec3 point = c[0] + a * (c[1] - c[0]) + b * (c[2] - c[0]);
        const glm::vec3 normal = glm::normalize(glm::cross(c[1] - c[0], c[2] - c[0]));
        if (seeking) {
            // Most of the ground in a picture is far away: spread them over its depth instead.
            if (!view->holds(point)) continue;
            const float largest = std::max({local_size.x, local_size.y, local_size.z}), away = glm::distance(point, view->eye);
            if (random.uniform() > std::pow(std::min(1.0f, 4.0f * largest / away), 1.5f)) continue;
        }
        if (min_distance > 0.0f && near_placed(point, [&](const Placed& p) { return glm::distance(p.point, point) < min_distance; })) continue;
        if (uncovered_only) {
            const glm::vec3 from(point.x, point.y, std::max(top, point.z + 1.0f));
            const std::optional<ops::SceneHit> first = everything.cast(from, glm::vec3(0, 0, -1), kFar);
            if (!first || first->object != target_id || std::abs(first->point.z - point.z) > tolerance * 10.0f) {
                if (first && first->object != target_id) ++covered_by[first->object];
                continue;
            }
        }
        // Turn and size it, then stand its bottom on the spot.
        Transform shape;
        shape.rotation = source.transform.rotation;
        shape.scale = source.transform.scale * size;
        const glm::mat4 turned = glm::rotate(glm::mat4(1.0f), glm::radians(yaw), glm::vec3(0, 0, 1)) * shape.matrix();
        const glm::vec3 up = align ? normal : glm::vec3(0, 0, 1);
        const glm::mat4 lean = align ? rotation_between(glm::vec3(0, 0, 1), normal) : glm::mat4(1.0f);
        const Footing footing = footing_of(form, lean * turned, up, align);
        glm::mat4 world = glm::translate(glm::mat4(1.0f), point - up * footing.bottom) * lean * turned;
        Bounds box;
        for (int k = 0; k < 8; ++k) {
            const glm::vec3 corner((k & 1) ? local.max.x : local.min.x, (k & 2) ? local.max.y : local.min.y, (k & 4) ? local.max.z : local.min.z);
            box.expand(glm::vec3(world * glm::vec4(corner, 1.0f)));
        }
        // Held up under its footprint, not hanging over an edge or perched on a rim: the
        // surface under points around it must lie near the spot's height.
        if (!held_up(everything, footing, point)) {
            ++unsupported;
            continue;
        }
        // Upright on a slope: down to where the surface falls away under what it stands with,
        // so its low side does not float (the high side sinks into the slope instead).
        if (!align) {
            const glm::vec3 sink = up * sink_under(standing, footing, point);
            world = glm::translate(glm::mat4(1.0f), -sink) * world;
            box.min -= sink;
            box.max -= sink;
        }
        if (clear_view && view->blocked_by(box)) {
            ++kept_clear;
            continue;
        }
        const bool seen = view && view->shows(box, everything);
        if (seeking && !seen) continue;
        // Clear of the copies already placed.
        const float radius = 0.4f * glm::length(glm::vec2(box.size()));
        if (keep_apart && near_placed(point, [&](const Placed& p) { return glm::distance(p.point, point) < p.radius + radius; })) {
            ++crowded_out;
            continue;
        }
        if (avoid_objects) {
            // Shrunk a little, so resting on the target or touching is not running into things.
            const glm::vec3 margin = box.size() * 0.02f;
            box.min += margin;
            box.max -= margin;
            bool blocked = false;
            for (std::size_t k = 0; k < obstacles.size(); ++k) {
                const Bounds& other = obstacles[k];
                if (glm::all(glm::lessThan(box.min, other.max)) && glm::all(glm::greaterThan(box.max, other.min))) {
                    blocked = true;
                    ++blocked_by[obstacle_ids[k]];
                    break;
                }
            }
            // Anything to avoid under or inside the copy's footprint, down to a little below
            // its base (what it would stand on or overhang), looked for with vertical rays.
            if (!blocked && !obstacle_shapes.empty()) {
                const float below = std::clamp(0.25f * box.size().z, 0.1f, 2.0f);
                const float floor_z = box.min.z - below;
                for (int i = 0; i < 6 && !blocked; ++i) {  // edges included
                    for (int j = 0; j < 6 && !blocked; ++j) {
                        const glm::vec3 from(box.min.x + (box.max.x - box.min.x) * static_cast<float>(i) / 5.0f,
                                             box.min.y + (box.max.y - box.min.y) * static_cast<float>(j) / 5.0f,
                                             box.max.z);
                        if (const auto hit = obstacle_shapes.cast(from, glm::vec3(0.0f, 0.0f, -1.0f), from.z - floor_z)) {
                            blocked = true;
                            ++blocked_by[hit->object];
                        }
                    }
                }
            }
            if (blocked) continue;
        }
        std::unordered_map<ObjectId, ObjectId> copied;  // source part -> its copy
        ObjectId id = 0;
        for (const Object& part : body) {
            Object copy = part;
            copy.relations.clear();
            copy.visible = true;
            copy.scattered_from = part.id;
            copy.scatter.reset();
            if (part.id == source_id) {
                copy.parent = group_id;
                copy.animation = {};
                copy.transform = transform_from_matrix(world);
                Relation r;  // it stays rooted where it was put when the target changes
                r.target = whole_id;
                r.rooted = true;
                r.tilt = align;
                r.turn = glm::normalize(glm::quat_cast(glm::mat3(lean)));
                copy.relations.push_back(r);
            } else {
                copy.parent = copied.at(part.parent);  // keeps its place on the copy
            }
            const ObjectId new_id = scene.add(std::move(copy));
            copied[part.id] = new_id;
            if (part.id == source_id) id = new_id;
        }
        copies.push_back(id);
        in_sight += seen ? 1 : 0;
        spots.push_back(point);
        grid[cell_key(point, 0, 0, 0)].push_back(static_cast<std::uint32_t>(placed.size()));
        placed.push_back({point, radius});
        if (created.size() < 20) created.push_back(scene.find(id)->name);
    }
    if (hide_source) {
        for (const ObjectId part_id : source_body) scene.find(part_id)->visible = false;
    }
    if (std::any_of(body.begin(), body.end(), [](const Object& part) { return !part.modifiers.empty(); })) settle_scattered(scene, copies);
    json result = {{"group", group_name}, {"placed", spots.size()}, {"requested", count}, {"first_copies", created}};
    json warnings = json::array();
    if (view) result["in_view"] = in_sight;
    if (kept_clear > 0) result["kept_clear_of_camera"] = kept_clear;
    if (in_view > 0 && !view) warnings.push_back("'in_view' was left out: there is no active camera yet");
    if (view && in_sight < in_view) {
        warnings.push_back("only " + std::to_string(in_sight) + " of the " + std::to_string(in_view) +
                           " stand where the camera sees them: other things hide the ground there, or little of it is in the picture");
    }
    if (static_cast<int>(spots.size()) < count) {
        // Name the objects that turned the most spots away.
        const auto most = [&](const std::map<ObjectId, int>& counts) {
            std::vector<std::pair<int, ObjectId>> sorted;
            for (const auto& [id, n] : counts) sorted.push_back({n, id});
            std::sort(sorted.rbegin(), sorted.rend());
            std::string names;
            for (std::size_t k = 0; k < sorted.size() && k < 3; ++k) {
                names += (k == 0 ? "'" : ", '") + object_name(scene, sorted[k].second) + "'";
            }
            return names;
        };
        std::string why;
        if (!covered_by.empty()) {
            why += "; spots were covered by " + most(covered_by) + " (uncovered_only false places copies under them)";
        }
        if (unsupported > 0) why += "; some spots were too near an edge or rim to hold a copy";
        if (crowded_out > 0) why += "; copies would run into each other (keep_apart false lets them overlap)";
        if (!blocked_by.empty()) {
            why += "; copies would run into " + most(blocked_by) + " (avoid_objects false or a list of names allows overlaps)";
        }
        warnings.push_back("only " + std::to_string(spots.size()) + " of " + std::to_string(count) +
                           " copies fit: lower min_distance or count, or raise max_slope" + why);
    }
    if (!warnings.empty()) result["warnings"] = warnings;
    return CommandResult::success(result);
}

// Several sources: the count shared between them, each placed in turn into one group, so
// later kinds keep clear of the copies before them (avoid_objects).
CommandResult scatter_all(Scene& scene, const json& args) {
    if (!args.contains("source") || !args.at("source").is_array()) return scatter_one(scene, args);
    const json& sources = args.at("source");
    if (sources.empty() || sources.size() > 32) throw std::invalid_argument("'source' must name 1 to 32 objects");
    std::vector<std::string> names;
    for (const json& s : sources) {
        if (!s.is_string()) throw std::invalid_argument("'source' must be a name or a list of names");
        names.push_back(s.get<std::string>());
        require_object(scene, names.back());
    }
    const int count = optional_integer(args, "count").value_or(0);
    if (count < static_cast<int>(names.size())) throw std::invalid_argument("'count' must be at least the number of sources");
    const int seed = optional_integer(args, "seed").value_or(1);
    const std::string group = optional_string(args, "group").value_or(names.front() + " scatter");
    json total = {{"group", group}, {"placed", 0}, {"requested", count}, {"first_copies", json::array()}, {"by_source", json::object()}};
    json warnings = json::array();
    const int n = static_cast<int>(names.size());
    const int in_view = optional_integer(args, "in_view").value_or(0);
    for (int i = 0; i < n; ++i) {
        json one = args;
        one["source"] = names[static_cast<std::size_t>(i)];
        one["count"] = count / n + (i < count % n ? 1 : 0);
        if (in_view > 0) one["in_view"] = in_view / n + (i < in_view % n ? 1 : 0);
        one["seed"] = seed + 7919 * i;
        one["group"] = group;
        const CommandResult r = scatter_one(scene, one);
        if (!r.ok) return r;
        total["placed"] = total["placed"].get<int>() + r.data.at("placed").get<int>();
        for (const char* key : {"in_view", "kept_clear_of_camera"}) {
            if (r.data.contains(key)) total[key] = total.value(key, 0) + r.data.at(key).get<int>();
        }
        total["by_source"][names[static_cast<std::size_t>(i)]] = r.data.at("placed");
        for (const json& name : r.data.at("first_copies")) {
            if (total["first_copies"].size() < 20) total["first_copies"].push_back(name);
        }
        if (r.data.contains("warnings")) {
            for (const json& w : r.data.at("warnings")) warnings.push_back("'" + names[static_cast<std::size_t>(i)] + "': " + w.get<std::string>());
        }
    }
    if (!warnings.empty()) total["warnings"] = warnings;
    return CommandResult::success(total);
}

// The copies in a group: its children that scatter_objects made.
std::vector<ObjectId> copies_in(const Scene& scene, ObjectId group) {
    std::vector<ObjectId> out;
    for (const Object& o : scene.objects()) {
        if (o.parent == group && o.scattered_from != 0) out.push_back(o.id);
    }
    return out;
}

// scatter_objects: notes on the group how its copies came to be. Two scatters in one group are not one
// that can be made again: those are just objects.
CommandResult scatter_objects(Scene& scene, const json& args) {
    std::vector<ObjectId> sources;
    const json& source = args.at("source");
    for (const json& name : source.is_array() ? source : json::array({source})) {
        if (name.is_string()) sources.push_back(require_object(scene, name.get<std::string>()).id);
    }
    const std::string group_name = optional_string(args, "group").value_or(sources.empty() ? "" : scene.find(sources.front())->name + " scatter");
    const Object* had = scene.find_by_name(group_name);
    const bool first = had == nullptr || copies_in(scene, had->id).empty();
    CommandResult result = scatter_all(scene, args);
    if (!result.ok) return result;
    Object& group = *scene.find_by_name(group_name);
    if (!first) {
        group.scatter.reset();
        return result;
    }
    auto scatter = std::make_shared<Scatter>();
    json kept = args;
    for (const char* key : {"source", "target", "group", "hide_source"}) kept.erase(key);
    if (args.contains("avoid_objects") && args.at("avoid_objects").is_array()) {
        for (const json& name : args.at("avoid_objects")) scatter->avoid.push_back(require_object(scene, name.get<std::string>()).id);
        kept.erase("avoid_objects");
    }
    scatter->arguments = kept.dump();
    scatter->sources = std::move(sources);
    scatter->over = require_object(scene, required_string(args, "target")).id;
    scatter->placed = result.data.at("placed").get<std::size_t>();
    group.scatter = std::move(scatter);
    return result;
}

}  // namespace

json scatter_arguments(const Scene& scene, const Object& group) {
    if (!group.scatter) return nullptr;
    const auto names = [&](const std::vector<ObjectId>& ids, json& out) {
        for (const ObjectId id : ids) {
            const Object* o = scene.find(id);
            if (o == nullptr) return false;
            out.push_back(o->name);
        }
        return true;
    };
    json arguments = json::parse(group.scatter->arguments), sources = json::array(), avoid = json::array();
    const Object* over = scene.find(group.scatter->over);
    if (over == nullptr || !names(group.scatter->sources, sources) || !names(group.scatter->avoid, avoid)) return nullptr;
    arguments["source"] = sources.size() == 1 ? sources[0] : std::move(sources);
    arguments["target"] = over->name;
    if (!avoid.empty()) arguments["avoid_objects"] = std::move(avoid);
    return arguments;
}

ObjectId scatter_group_of(const Scene& scene, const Object& object) {
    const Object* o = &object;
    for (int depth = 0; depth < 1000 && o != nullptr && o->scattered_from != 0; ++depth) o = scene.find(o->parent);
    if (o == nullptr || o->id == object.id || !o->scatter || scene.find(o->scatter->over) == nullptr) return 0;
    const auto there = [&](ObjectId id) { return scene.find(id) != nullptr; };
    const Scatter& s = *o->scatter;
    return std::all_of(s.sources.begin(), s.sources.end(), there) && std::all_of(s.avoid.begin(), s.avoid.end(), there) ? o->id : 0;
}

CommandResult scatter_again(Scene& scene, ObjectId group, const json& arguments) {
    for (const ObjectId copy : copies_in(scene, group)) {
        // With its parts; what was attached to it since stays where it is, in the group.
        std::vector<ObjectId> body = ops::with_descendants(scene, copy);
        std::reverse(body.begin(), body.end());
        for (const ObjectId id : body) {
            if (id == copy || scene.find(id)->scattered_from != 0) scene.remove(id);
        }
    }
    json args = arguments;
    args["group"] = scene.find(group)->name;
    // Copies are placed in the world: a group that was moved is put back under them afterwards.
    const Transform placed = scene.find(group)->transform;
    const ObjectId parent = scene.find(group)->parent;
    const std::vector<ObjectId> guests = scene.children(group);
    std::vector<glm::mat4> guest_worlds;
    for (const ObjectId id : guests) guest_worlds.push_back(scene.world_matrix(*scene.find(id)));
    scene.find(group)->transform = Transform{};
    scene.find(group)->parent = 0;
    CommandResult result = scatter_objects(scene, args);
    if (!result.ok) return result;
    std::vector<ObjectId> moved = copies_in(scene, group);
    std::vector<glm::mat4> worlds;
    for (const ObjectId id : moved) worlds.push_back(scene.find(id)->transform.matrix());
    scene.find(group)->transform = placed;
    scene.find(group)->parent = parent;
    if (parent != 0 || !(placed == Transform{})) {
        for (std::size_t i = 0; i < moved.size(); ++i) set_world_matrix(scene, *scene.find(moved[i]), worlds[i]);
        for (std::size_t i = 0; i < guests.size(); ++i) set_world_matrix(scene, *scene.find(guests[i]), guest_worlds[i]);
    }
    return result;
}

bool refresh_copies(Scene& scene, const Scene& before, ObjectId group) {
    struct Change {
        const Object* was;
        const Object* now;
        bool root;
    };
    std::unordered_map<ObjectId, Change> changes;
    const std::shared_ptr<const Scatter> scatter = scene.find(group)->scatter;
    for (const ObjectId source : scatter->sources) {
        if (before.find(source) == nullptr) return false;
        const std::vector<ObjectId> now = ops::with_descendants(scene, source), then = ops::with_descendants(before, source);
        if (now.size() != then.size()) return false;
        for (const ObjectId id : now) {
            const Object *n = scene.find(id), *w = before.find(id);
            if (w == nullptr || (id != source && w->parent != n->parent)) return false;
            const bool same = w->mesh == n->mesh && w->material == n->material && w->modifiers == n->modifiers &&
                              (id == source ? w->transform.scale == n->transform.scale : w->transform == n->transform);
            if (!same) changes.emplace(id, Change{w, n, id == source});
        }
    }
    if (changes.empty()) return true;
    std::vector<ObjectId> copies;
    for (const ObjectId copy : copies_in(scene, group)) {
        const std::vector<ObjectId> body = ops::with_descendants(scene, copy);
        copies.insert(copies.end(), body.begin(), body.end());
    }
    for (const ObjectId id : copies) {
        Object& copy = *scene.find(id);
        const auto it = changes.find(copy.scattered_from);
        if (it == changes.end()) continue;
        const auto& [was, now, root] = it->second;
        if (copy.mesh == was->mesh) {
            copy.mesh = now->mesh;
            copy.recipe = now->recipe;
            copy.recipe_mesh = now->recipe_mesh;
            copy.kind = now->kind;
        }
        if (copy.material == was->material) copy.material = now->material;
        if (copy.modifiers == was->modifiers) copy.modifiers = now->modifiers;
        copy.evaluated.reset();
        if (!root && copy.transform == was->transform) copy.transform = now->transform;
        if (!root) continue;
        for (int a = 0; a < 3; ++a) {
            if (std::abs(was->transform.scale[a]) > 1e-9f) copy.transform.scale[a] *= now->transform.scale[a] / was->transform.scale[a];
        }
    }
    ops::evaluate_modifiers(scene);
    return true;
}

void register_layout_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "drop_objects";
        c.description =
            "Let objects fall under gravity and settle where they come to rest, tumbling, sliding and piling "
            "onto each other and onto everything else: fruit into a bowl, a heap of rocks, books tipped over on a shelf, dice on a table. Raise or turn them first "
            "(set_transform, scatter_objects) so they fall from where you want; they start at rest unless 'each' "
            "throws them. Each one (with everything attached to it) collides as the convex outlines of its parts "
            "and separate pieces, so a chair stands on four legs, but a cup cannot catch anything inside it; "
            "everything else that is visible stays put and collides as its exact shape, so things can land "
            "inside a bowl or under a table. Whatever moves from 'start' on (keyframes, a path, clips, a character bent by its bones: "
            "a swinging paddle, a moving platform, a kicking foot) pushes and carries them, and is not pushed back. 'each' sets per object how it grips, bounces and weighs, and "
            "how it is thrown. animate: true "
            "also records the fall as keyframes from 'start', to play or render. keep: true lets them fall again from the same "
            "places when what they lie in or on changes. For neat placement on one "
            "surface place_on is quicker.";
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {)") + kTargetProperties + R"(,
                "friction": {"type": "number", "minimum": 0, "maximum": 2, "description": "How much they grip what they touch: 0 ice, 0.5 (default) wood or plastic, 1 rubber."},
                "bounce": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much speed a hit gives back: 0 (default) lands dead, 0.5 a lively ball."},
                "rolling": {"type": "number", "minimum": 0, "maximum": 0.5, "description": "Rolling resistance: how soon rolled or spun things stop turning. 0.005 a ball that should roll far (bowling, billiards), 0.05 (default) settles within seconds like a wooden floor, 0.2 carpet, grass or sand."},
                "time": {"type": "number", "minimum": 0.1, "maximum": 60, "description": "Seconds of falling at most; it stops sooner once everything is still. Default 10."},
                "ground": {"type": "boolean", "description": "The ground plane z = 0 catches them. Default true."},
                "animate": {"type": "boolean", "description": "Record the fall as location and rotation keys (replacing those they have), from 'start'. Default false: they just end up settled."},
                "start": {"type": "number", "minimum": 0, "description": "When the fall begins on the scene's timeline, in seconds: animated objects are where they are then and move on from there; with animate, the keys start there. Default 0."},
                "fps": {"type": "number", "minimum": 1, "maximum": 60, "description": "With animate: keys per second. Default 24."},
                "keep": {"type": "boolean", "description": "Keep them settled: they fall again whenever what they lie in, on or among moves or changes shape (a fuller bowl, a wider shelf). Default false."},
                "compound": {"type": "boolean", "description": "Each part and separate piece of an object collides as its own outline (default true). false: one outline around all of it, as Blender's default convex hull."},
                "each": {"type": "object", "description": "Per object, by name: {\"friction\", \"bounce\", \"rolling\" (as above, instead of the shared values), \"density\" (relative weight, default 1: 8 for iron among wooden blocks, 0.1 for a balloon), \"velocity\" [x, y, z] m/s and \"spin\" [x, y, z] degrees per second at the start (a throw, a rolled die)}. Where two meet, friction is between theirs and bounce the livelier.",
                         "additionalProperties": {"type": "object", "properties": {
                             "friction": {"type": "number", "minimum": 0, "maximum": 2},
                             "bounce": {"type": "number", "minimum": 0, "maximum": 1},
                             "rolling": {"type": "number", "minimum": 0, "maximum": 0.5},
                             "density": {"type": "number", "minimum": 0.001, "maximum": 1000},
                             "velocity": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                             "spin": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}},
                             "additionalProperties": false}}
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) { return drop_objects(scene, args); };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "place_on";
        c.description =
            "Move objects straight down until they rest on whatever is below them: another object or the "
            "ground. Use it instead of computing heights: a cup on a table, books on a shelf, a car on a road, "
            "a lamp on a desk. Cameras and lights go 'height' above the surface (a camera at eye height on "
            "hilly ground; aim it afterwards with set_transform look_at). 'onto' rests them on one object only (and first moves them over it if they are "
            "beside it). 'align' also tilts them to the surface (rocks on a slope, a sign on a ramp). "
            "'direction' pushes another way instead, e.g. [1, 0, 0] against a wall. Objects are placed one "
            "after another, so later ones can rest on earlier ones (stacking). Children move along with their "
            "parent. Contact is found at vertices, so a very coarse shape resting on a single sharp edge may "
            "sink in slightly. They stay on it from then on: when it moves or changes size they follow (see "
            "set_relations).";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Objects to move, in order."},
                "onto": {"type": "string", "description": "Rest only on this object, ignoring everything else."},
                "direction": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Direction to move in, world space. Default [0, 0, -1] (down)."},
                "ground": {"type": "boolean", "description": "The ground plane z = 0 holds up what has nothing else below it. Default true, or false when 'onto' is given."},
                "align": {"type": "boolean", "description": "Tilt each object so its up axis follows the surface under its middle. Default false."},
                "gap": {"type": "number", "description": "Stop this many meters short of the surface. Default 0."},
                "height": {"type": "number", "description": "Cameras and lights: meters above the surface to put them. Default 1.6 (eye height)."},
                "keep": {"type": "boolean", "description": "Stay on it when it changes later. Default true; false moves them just this once."}
            },
            "required": ["names"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::vector<std::string> names = required_names(args, "names");
            ops::evaluate_modifiers(scene);
            std::optional<ObjectId> onto;
            if (auto target = optional_string(args, "onto")) onto = require_object(scene, *target).id;
            glm::vec3 direction = optional_vec3(args, "direction").value_or(glm::vec3(0, 0, -1));
            if (!(glm::length(direction) > 1e-6f)) throw std::invalid_argument("'direction' must not be zero");
            direction = glm::normalize(direction);
            const bool ground = boolean(args, "ground", !onto.has_value());
            const bool align = boolean(args, "align", false);
            const float gap = number_in(args, "gap", 0.0f, -1000.0f, 1000.0f);
            const bool keep = boolean(args, "keep", true) && direction.z < -0.9999f;
            json placed = json::array(), warnings = json::array();
            for (const std::string& name : names) {
                Object& object = require_object(scene, name);
                if (onto && *onto == object.id) throw std::invalid_argument("'" + name + "' cannot rest on itself");
                if (onto) {
                    for (const ObjectId id : ops::with_descendants(scene, object.id)) {
                        if (id == *onto) throw std::invalid_argument("'" + name + "' cannot rest on its own child");
                    }
                }
                if (object.type != ObjectType::Mesh) {
                    placed.push_back(place_point(scene, object, direction, onto, ground, number_in(args, "height", 1.6f, -1000.0f, 1000.0f)));
                    continue;
                }
                // What rests on it or is fixed to it higher up (plates on a table, a roof on a house)
                // and is not being placed: it stays behind unless it is a child.
                const Bounds before = body_bounds(scene, object);
                const glm::vec3 was = world_location(scene, object);
                std::vector<const Object*> attached;
                {
                    const std::vector<ObjectId> body = ops::with_descendants(scene, object.id);
                    const std::unordered_set<ObjectId> in_body(body.begin(), body.end());
                    const glm::vec3 size = before.size();
                    const float tol = 0.002f + 0.001f * glm::length(size);
                    const float largest = std::max({size.x, size.y, size.z});
                    for (const Object& o : scene.objects()) {
                        if (in_body.count(o.id) != 0 || !o.visible || o.type != ObjectType::Mesh || !o.mesh) continue;
                        if (std::find(names.begin(), names.end(), o.name) != names.end()) continue;
                        if (std::any_of(o.relations.begin(), o.relations.end(), [&](const Relation& r) { return in_body.count(r.target) != 0; })) continue;  // follows
                        const Bounds b = scene.world_bounds(o);
                        if (b.empty || b.min.z < before.min.z + 0.1f * size.z) continue;  // beside it or under it
                        const glm::vec3 other = b.size();
                        if (std::max({other.x, other.y, other.z}) > largest) continue;    // what it leans on
                        if (glm::all(glm::lessThan(b.min, before.max + tol)) && glm::all(glm::greaterThan(b.max, before.min - tol))) {
                            attached.push_back(&o);
                        }
                    }
                }
                Contact contact;
                glm::mat4 tilt(1.0f);
                placed.push_back(place_on(scene, object, direction, onto, ground, align, gap, warnings, contact, tilt));
                if (keep && !object.animation.has_path() && object.animation.location.empty()) {
                    Relation r;
                    r.kind = Relation::Kind::On;
                    r.gap = gap;
                    r.tilt = align && !contact.ground;
                    if (r.tilt) r.turn = glm::normalize(glm::quat_cast(glm::mat3(tilt)));
                    // On a cushion is on the sofa: the parts of one thing are remade with it.
                    const Object* on = contact.ground ? nullptr : scene.find(contact.on);
                    while (on != nullptr && !on->recipe_part.empty() && scene.find(on->parent) != nullptr) on = scene.find(on->parent);
                    r.target = on != nullptr ? on->id : 0;
                    const glm::vec3 now = world_location(scene, object);
                    if (glm::length(glm::vec2(now) - glm::vec2(was)) > 1e-3f) {  // taken over it: its place across is new too
                        std::erase_if(object.relations, [](const Relation& old) { return old.kind != Relation::Kind::On && (old.owns() & (Relation::kX | Relation::kY)) != 0; });
                    }
                    keep_relation(scene, object.id, r, warnings);
                }
                ops::evaluate_modifiers(scene);  // booleans cut by this object change with it
                if (!attached.empty() && glm::length(world_location(scene, object) - was) > 0.01f) {
                    std::string list;
                    for (std::size_t k = 0; k < attached.size() && k < 4; ++k) list += (k > 0 ? ", '" : "'") + attached[k]->name + "'";
                    if (attached.size() > 4) list += " and " + std::to_string(attached.size() - 4) + " more";
                    warnings.push_back(list + (attached.size() == 1 ? " rests on or is fixed to '" : " rest on or are fixed to '") + object.name +
                                       "' and stayed where " + (attached.size() == 1 ? "it was" : "they were") +
                                       ": place_on " + (attached.size() == 1 ? "it" : "them") + " again, or set_parent " +
                                       (attached.size() == 1 ? "it" : "them") + " to '" + object.name + "' first so they move together");
                }
            }
            json result = {{"placed", placed}};
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "align_objects";
        c.description =
            "Line objects up along world axes by their bounding boxes: same bottom (side 'min' on 'z'), centered "
            "on each other ('center'), flush right edges ('max' on 'x'). They line up with 'to' (an object), with "
            "'value' (a coordinate), or by default with the box around all of them. Each object moves as a "
            "whole, with its children. With 'to' they stay lined up when that object changes later.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Objects to move."},
                "axes": {"type": "array", "items": {"type": "string", "enum": ["x", "y", "z"]}, "minItems": 1, "description": "World axes to align along, e.g. [\"x\", \"y\"] to center in plan."},
                "side": {"type": "string", "enum": ["min", "center", "max"], "description": "Which part of each box lines up: min (left/front/bottom), center, or max (right/back/top)."},
                "to": {"type": "string", "description": "Line up with this object's box (it does not move)."},
                "value": {"type": "number", "description": "Line up with this world coordinate instead."},
                "keep": {"type": "boolean", "description": "With 'to': stay in line with it. Default true."}
            },
            "required": ["names", "axes", "side"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::vector<std::string> names = required_names(args, "names");
            ops::evaluate_modifiers(scene);
            std::vector<int> axes;
            for (const json& a : args.at("axes")) {
                if (!a.is_string()) throw std::invalid_argument("'axes' must list \"x\", \"y\" or \"z\"");
                axes.push_back(axis_index(a.get<std::string>()));
            }
            const std::string side = required_string(args, "side");
            if (side != "min" && side != "center" && side != "max") throw std::invalid_argument("'side' must be min, center or max");
            if (args.contains("to") && args.contains("value")) throw std::invalid_argument("give 'to' or 'value', not both");
            const auto pick = [&](const Bounds& b, int axis) {
                return side == "min" ? b.min[axis] : side == "max" ? b.max[axis] : b.center()[axis];
            };
            std::vector<Object*> objects;
            for (const std::string& name : names) objects.push_back(&require_object(scene, name));
            Bounds reference;
            ObjectId keep_to = 0;
            const bool keep = boolean(args, "keep", true);
            const std::optional<float> value = optional_number(args, "value");
            if (auto to = optional_string(args, "to")) {
                const Object& target = require_object(scene, *to);
                reference = body_bounds(scene, target);
                if (keep && target.visible) keep_to = target.id;
            } else {
                for (Object* o : objects) reference.expand(body_bounds(scene, *o));
            }
            json moved = json::array(), notes = json::array();
            for (const std::string& name : names) {
                Object& object = require_object(scene, name);
                const Bounds b = body_bounds(scene, object);
                glm::vec3 offset(0.0f);
                for (const int axis : axes) offset[axis] = (value ? *value : pick(reference, axis)) - pick(b, axis);
                move_world(scene, object, offset);
                if (keep_to != 0 && keep_to != object.id && !object.animation.has_path() && object.animation.location.empty()) {
                    Relation r;
                    r.kind = Relation::Kind::Align;
                    r.target = keep_to;
                    for (const int axis : axes) r.axes = static_cast<std::uint8_t>(r.axes | (1u << axis));
                    r.side = side == "min" ? -1 : side == "max" ? 1 : 0;
                    keep_relation(scene, object.id, r, notes);
                }
                moved.push_back({{"name", object.name}, {"moved", to_json(offset)}, {"location", to_json(world_location(scene, object))}});
            }
            json result = {{"moved", moved}};
            if (!notes.empty()) result["warnings"] = notes;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "distribute_objects";
        c.description =
            "Space objects evenly along a world axis by their bounding boxes, in their current order along it. "
            "Without 'gap' the first and last stay put and the ones between get equal gaps (needs 3 or more). "
            "With 'gap' they are lined up from the first one with exactly that space between neighbors (a "
            "row of chairs 0.3 m apart; 0 makes them touch), and each keeps that distance to the one before it.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 2, "description": "Objects to space out."},
                "axis": {"type": "string", "enum": ["x", "y", "z"], "description": "World axis to space them along."},
                "gap": {"type": "number", "description": "Meters between neighboring boxes. Default: equal gaps between the first and last."},
                "keep": {"type": "boolean", "description": "With 'gap': keep the distance when one of them moves or changes size. Default true."}
            },
            "required": ["names", "axis"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::vector<std::string> names = required_names(args, "names");
            ops::evaluate_modifiers(scene);
            const int axis = axis_index(required_string(args, "axis"));
            struct Item {
                ObjectId id;
                Bounds bounds;
            };
            std::vector<Item> items;
            std::unordered_set<ObjectId> seen;
            for (const std::string& name : names) {
                const Object& o = require_object(scene, name);
                if (!seen.insert(o.id).second) throw std::invalid_argument("'" + name + "' is listed twice");
                items.push_back({o.id, body_bounds(scene, o)});
            }
            std::stable_sort(items.begin(), items.end(), [axis](const Item& a, const Item& b) { return a.bounds.center()[axis] < b.bounds.center()[axis]; });
            std::optional<float> gap = optional_number(args, "gap");
            const bool keep = boolean(args, "keep", true) && gap && std::abs(*gap) <= 1000.0f;
            ObjectId previous = 0;
            json warnings = json::array();
            if (!gap) {
                if (items.size() < 3) throw std::invalid_argument("give 'gap', or at least 3 objects to spread between the first and last");
                float sizes = 0.0f;
                for (const Item& item : items) sizes += item.bounds.size()[axis];
                gap = (items.back().bounds.max[axis] - items.front().bounds.min[axis] - sizes) / static_cast<float>(items.size() - 1);
                if (*gap < 0.0f) warnings.push_back("there is not enough room between the first and last: neighbors overlap by " + meters(-*gap) + " m");
            }
            float cursor = items.front().bounds.min[axis];
            json moved = json::array();
            for (const Item& item : items) {
                glm::vec3 offset(0.0f);
                offset[axis] = cursor - item.bounds.min[axis];
                Object& object = *scene.find(item.id);
                move_world(scene, object, offset);
                cursor += item.bounds.size()[axis] + *gap;
                if (keep && previous != 0 && scene.find(previous)->visible && !object.animation.has_path() && object.animation.location.empty()) {
                    Relation r;
                    r.kind = Relation::Kind::Beside;
                    r.target = previous;
                    r.axis = static_cast<std::uint8_t>(axis);
                    r.gap = *gap;
                    keep_relation(scene, object.id, r, warnings);
                }
                previous = item.id;
                moved.push_back({{"name", object.name}, {"location", to_json(world_location(scene, object))}});
            }
            json result = {{"order", moved}, {"axis", axis_name(axis)}, {"gap", rounded(*gap)}};
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "scatter_objects";
        c.description =
            "Scatter copies of an object over the surface of another: trees on terrain, flowers in a bed, crowds on a square. Copies rest on the surface with their "
            "bottom, get random turns about their up axis and random sizes, keep 'min_distance' apart, and by "
            "default only go where the surface faces up within 'max_slope' and is not covered by other objects, "
            "and only where the surface holds them up. "
            "The same 'seed' gives the same result. Objects attached to the source (set_parent: a crown on a "
            "trunk, a shade on a lamp) are copied with it, so build multi-part things as a parent with children "
            "and scatter the parent. Copies share the original's meshes and are attached to a "
            "group object ('group'), which you can move or hide (set_visibility) as one, and stay on the surface when "
            "it is reshaped, moved or resized: no need to scatter again. To change the scatter itself (count, seed, spacing) use set_recipe "
            "on the group. "
            "Make the camera first: copies keep out of its way, and the result says how many it sees.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "source": {"anyOf": [{"type": "string"}, {"type": "array", "items": {"type": "string"}, "minItems": 1, "maxItems": 32}], "description": "The object to copy, or a list of them to mix (oak, birch and pine; three kinds of rock): the count is shared evenly, all go into one group, and later kinds keep clear of earlier copies."},
                "target": {"type": "string", "description": "The object whose surface receives the copies."},
                "count": {"type": "integer", "minimum": 1, "maximum": 5000, "description": "How many copies to place."},
                "seed": {"type": "integer", "minimum": 0, "description": "Change it for a different arrangement. Default 1."},
                "min_distance": {"type": "number", "minimum": 0, "description": "Least distance in meters between copies' base points. Default 0. Fewer copies are placed if they do not fit."},
                "keep_apart": {"type": "boolean", "description": "Copies do not run into each other: each keeps its footprint clear of the others (trees, rocks, crates). Default true; false lets them overlap freely (grass tufts, leaves, pebbles)."},
                "max_slope": {"type": "number", "minimum": 0, "maximum": 180, "description": "Steepest surface in degrees from flat to use. Default 45: only ground-like parts; 90 includes walls; 180 everything."},
                "rotation_random": {"type": "number", "minimum": 0, "maximum": 360, "description": "Random turn about the up axis, up to this many degrees. Default 360."},
                "scale_range": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2, "description": "[smallest, largest] size factor applied to the original's scale. Default [1, 1]."},
                "align_to_normal": {"type": "boolean", "description": "Tilt copies to the surface (rocks, grass on a slope). Default false: they stand upright (trees, people)."},
                "uncovered_only": {"type": "boolean", "description": "Skip spots with another object above them (under a house or a table). Default true."},
                "avoid_objects": {"anyOf": [{"type": "boolean"}, {"type": "array", "items": {"type": "string"}, "minItems": 1}], "description": "Skip spots where a copy's bounding box would run into another object's (a tree through a table or a wall): true for every object, a list of names (a path, a house) for only those, false for none. Default true."},
                "group": {"type": "string", "description": "Name of the group object the copies are attached to. Default: '<source> scatter'. An existing empty group is reused."},
                "in_view": {"type": "integer", "minimum": 0, "description": "Place at least this many of them where the active camera sees them well. Default 0: by chance, often one in ten."},
                "clear_view": {"type": "boolean", "description": "Keep copies from standing right in front of the active camera. Default true."},
                "hide_source": {"type": "boolean", "description": "Hide the original (it stays where it is). Default false."}
            },
            "required": ["source", "target", "count"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) { return scatter_objects(scene, args); };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "place_along_path";
        c.description =
            "Place copies of an object at even steps along a path: fence posts and rails, street lamps beside a "
            "road, trees along an avenue, stepping stones, columns around a curved colonnade, sleepers under a "
            "track. The path runs through 'points' in world meters, smoothly by default. Give 'count' (copies "
            "from end to end, the first at the start and on an open path the last at the end) or 'spacing' in "
            "meters. Each copy stands with its lowest point on the path (its origin's x and y on it) and by "
            "default turns about the vertical to face along it ('follow'): its 'forward' axis, as the source "
            "stands now, runs along the path. 'offset' moves copies sideways, to the left of the direction of "
            "travel (negative: right), for lamps beside a road given by its centre line. Objects attached to "
            "the source come with it; copies share its meshes and hang from a group object ('group') that "
            "moves or hides them as one. The original stays where it is (hide it with 'hide_source').";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "source": {"type": "string", "description": "The object to copy."},
                "points": {"type": "array", "minItems": 2, "maxItems": 1000,
                           "items": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                           "description": "The path, in world meters: [[x, y, z], ...]. Give ground height in z for things standing on the ground."},
                "count": {"type": "integer", "minimum": 1, "maximum": 5000, "description": "How many copies. Give this or 'spacing'."},
                "spacing": {"type": "number", "exclusiveMinimum": 0, "description": "Meters between copies along the path. On a closed path it is adjusted a little so the copies close the loop evenly."},
                "smooth": {"type": "boolean", "description": "A smooth curve through the points (default true), or straight lines from point to point (false: a fence with corners)."},
                "closed": {"type": "boolean", "description": "The path returns to its first point (a ring of columns, a fence round a field). Default false."},
                "follow": {"type": "string", "enum": ["upright", "tilt", "none"], "description": "upright (default): turn about the vertical to face along the path; tilt: also lean with its slope and banking (rails, sleepers on a hill); none: keep the source's turn."},
                "forward": {"type": "string", "enum": ["x", "y", "-x", "-y"], "description": "The source's axis that runs along the path, as it stands now: the one it is long along (a rail, a bench) or faces. Default \"x\"."},
                "offset": {"type": "number", "description": "Meters to the left of the path (negative: right). Default 0."},
                "group": {"type": "string", "description": "Name of the group object the copies hang from. Default '<source> along path'. An existing empty group is reused."},
                "hide_source": {"type": "boolean", "description": "Hide the original afterwards. Default false."}
            },
            "required": ["source", "points"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            ops::evaluate_modifiers(scene);
            const Object& source_object = require_object(scene, required_string(args, "source"));
            // Its id and name now: adding the group below can move the scene's objects.
            const ObjectId source_id = source_object.id;
            const std::string source_name = source_object.name;
            const std::vector<ObjectId> source_body = ops::with_descendants(scene, source_id);
            const glm::mat4 source_inverse = glm::inverse(scene.world_matrix(source_object));
            std::vector<glm::vec3> local_points;  // some of its vertices in its own frame, to find its bottom once turned
            for (const ObjectId part_id : source_body) {
                const Object& part = *scene.find(part_id);
                if (part.type != ObjectType::Mesh || !part.shown_mesh()) continue;
                const glm::mat4 to_source = part_id == source_object.id ? glm::mat4(1.0f) : source_inverse * scene.world_matrix(part);
                const std::vector<glm::vec3>& vertices = part.shown_mesh()->positions;
                const std::size_t step = std::max<std::size_t>(1, vertices.size() / 512);
                for (std::size_t v = 0; v < vertices.size(); v += step) local_points.push_back(glm::vec3(to_source * glm::vec4(vertices[v], 1.0f)));
                const Bounds b = part.shown_mesh()->bounds();
                if (b.empty) continue;
                for (int k = 0; k < 8; ++k) {
                    const glm::vec3 corner((k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z);
                    local_points.push_back(glm::vec3(to_source * glm::vec4(corner, 1.0f)));
                }
            }
            if (source_object.type != ObjectType::Mesh || local_points.empty()) {
                throw std::invalid_argument("'" + source_object.name + "' has no shape to copy (nor do the objects attached to it)");
            }
            const std::vector<glm::vec3> points = required_points3(args, "points", 2);
            if (points.size() > 1000) throw std::invalid_argument("'points' may have at most 1000 points");
            const bool smooth = boolean(args, "smooth", true);
            const bool closed = boolean(args, "closed", false);
            const PathCurve path(points, smooth, closed);
            const float length = path.length();
            if (!(length > 0.0f)) throw std::invalid_argument("the path has no length: its points are all in one place");

            const std::optional<int> count_given = optional_integer(args, "count");
            const std::optional<float> spacing_given = optional_number(args, "spacing");
            if (count_given.has_value() == spacing_given.has_value()) throw std::invalid_argument("give either 'count' or 'spacing'");
            int count = 0;
            float step = 0.0f;
            if (count_given) {
                count = *count_given;
                if (count < 1 || count > kMaxScatter) throw std::invalid_argument("'count' must be between 1 and " + std::to_string(kMaxScatter));
                step = closed ? length / static_cast<float>(count) : count > 1 ? length / static_cast<float>(count - 1) : 0.0f;
            } else {
                if (!(*spacing_given > 0.0f) || !std::isfinite(*spacing_given)) throw std::invalid_argument("'spacing' must be greater than 0");
                const float fit = length / *spacing_given;
                if (fit > static_cast<float>(kMaxScatter)) {
                    throw std::invalid_argument("'spacing' " + meters(*spacing_given) + " m along " + meters(length) +
                                                " m makes more than " + std::to_string(kMaxScatter) + " copies; use a wider spacing");
                }
                if (closed) {
                    count = std::max(1, static_cast<int>(std::lround(fit)));
                    step = length / static_cast<float>(count);
                } else {
                    count = static_cast<int>(std::floor(fit + 1e-4f)) + 1;
                    step = *spacing_given;
                }
            }
            if (static_cast<std::size_t>(count) * source_body.size() > kMaxScatterObjects) {
                throw std::invalid_argument("'" + source_name + "' has " + std::to_string(source_body.size()) + " parts, so at most " +
                                            std::to_string(kMaxScatterObjects / source_body.size()) + " copies fit along one path");
            }
            const std::string follow = optional_string(args, "follow").value_or("upright");
            if (follow != "upright" && follow != "tilt" && follow != "none") throw std::invalid_argument("'follow' must be upright, tilt or none");
            const std::string forward = optional_string(args, "forward").value_or("x");
            float forward_turn = 0.0f;  // degrees from the source's +x to its forward axis, about its up
            if (forward == "x") forward_turn = 0.0f;
            else if (forward == "y") forward_turn = 90.0f;
            else if (forward == "-x") forward_turn = 180.0f;
            else if (forward == "-y") forward_turn = -90.0f;
            else throw std::invalid_argument("'forward' must be x, y, -x or -y");
            const float offset = optional_number(args, "offset").value_or(0.0f);
            if (!std::isfinite(offset)) throw std::invalid_argument("'offset' must be a number");
            const bool hide_source = boolean(args, "hide_source", false);

            const std::string group_name = optional_string(args, "group").value_or(source_name + " along path");
            if (group_name.empty()) throw std::invalid_argument("'group' must not be empty");
            ObjectId group_id = 0;
            if (const Object* existing = scene.find_by_name(group_name)) {
                if (existing->type != ObjectType::Mesh || existing->mesh || existing->parent != 0 ||
                    glm::length(world_location(scene, *existing)) > 0.0f || existing->transform.rotation != glm::vec3(0.0f) ||
                    existing->transform.scale != glm::vec3(1.0f)) {
                    throw std::invalid_argument("'" + group_name + "' already exists and is not an unmoved group; choose another 'group'");
                }
                group_id = existing->id;
            } else {
                Object group;
                group.name = group_name;
                group.kind = "group";
                group_id = scene.add(std::move(group));
            }

            std::vector<Object> body;  // copied: adding objects moves them; parents come first
            for (const ObjectId part_id : source_body) body.push_back(*scene.find(part_id));
            Transform shape;
            shape.rotation = body.front().transform.rotation;
            shape.scale = body.front().transform.scale;
            const glm::mat4 own = shape.matrix();
            json created = json::array();
            float steepest = 0.0f;
            for (int i = 0; i < count; ++i) {
                const float at = std::min(static_cast<float>(i) * step, length);
                const glm::vec3 point = path.point_at(at);
                const glm::vec3 direction = path.direction_at(at);
                // The turn the path gives: none, about the vertical, or the whole frame of the path.
                glm::mat4 turn(1.0f);
                glm::vec3 up(0.0f, 0.0f, 1.0f);
                if (follow == "tilt") {
                    up = path.transported_up_at(at);
                    const glm::vec3 left = glm::normalize(glm::cross(up, direction));
                    turn = glm::mat4(glm::vec4(direction, 0.0f), glm::vec4(left, 0.0f), glm::vec4(up, 0.0f), glm::vec4(0, 0, 0, 1));
                } else if (follow == "upright") {
                    const glm::vec2 flat(direction.x, direction.y);
                    if (glm::length(flat) > 1e-6f) turn = glm::rotate(glm::mat4(1.0f), std::atan2(flat.y, flat.x), glm::vec3(0, 0, 1));
                }
                if (follow != "none") turn = turn * glm::rotate(glm::mat4(1.0f), glm::radians(-forward_turn), glm::vec3(0, 0, 1));
                steepest = std::max(steepest, glm::degrees(std::asin(std::clamp(std::abs(direction.z), 0.0f, 1.0f))));
                const glm::mat4 turned = turn * own;
                glm::vec3 side = glm::cross(follow == "tilt" ? up : glm::vec3(0, 0, 1), direction);
                side = glm::length(side) > 1e-6f ? glm::normalize(side) : glm::vec3(0.0f);
                // Its lowest point along the up in use stands on the path.
                float bottom = std::numeric_limits<float>::infinity();
                for (const glm::vec3& p : local_points) bottom = std::min(bottom, glm::dot(glm::vec3(turned * glm::vec4(p, 1.0f)), up));
                const glm::mat4 world = glm::translate(glm::mat4(1.0f), point + side * offset - up * bottom) * turned;
                std::unordered_map<ObjectId, ObjectId> copied;  // source part -> its copy
                ObjectId id = 0;
                for (const Object& part : body) {
                    Object copy = part;
                    copy.relations.clear();  // scattered copies stand where they were put
                    copy.visible = true;
                    if (part.id == source_id) {
                        copy.parent = group_id;
                        copy.animation = {};
                        copy.transform = transform_from_matrix(world);
                    } else {
                        copy.parent = copied.at(part.parent);  // keeps its place on the copy
                    }
                    const ObjectId new_id = scene.add(std::move(copy));
                    copied[part.id] = new_id;
                    if (part.id == source_id) id = new_id;
                }
                if (created.size() < 20) created.push_back(scene.find(id)->name);
            }
            if (hide_source) {
                for (const ObjectId part_id : source_body) scene.find(part_id)->visible = false;
            }
            json result = {{"group", group_name}, {"placed", count}, {"path_length", rounded(length)}, {"spacing", rounded(step)},
                           {"first_copies", created}};
            if (follow == "upright" && steepest > 30.0f) {
                result["warnings"] = json::array({"the path climbs up to " + meters(steepest) +
                                                  " degrees; copies stay upright (follow 'tilt' leans them with it)"});
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "raycast";
        c.description =
            "Find the first surface along a line: what is below a point (the default direction is straight "
            "down), how high the ground or a table is at a spot, whether a path is clear, what a camera looks "
            "at. Returns the object, the point, the surface normal and the distance. The ground plane z = 0 "
            "counts where the line meets nothing else, unless 'ground' is false.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "origin": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Start point [x, y, z]."},
                "direction": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Direction [x, y, z]. Default [0, 0, -1]."},
                "to": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Instead of a direction: look toward this point, and no farther."},
                "ignore": {"type": "array", "items": {"type": "string"}, "description": "Objects (and their children) to look through."},
                "ground": {"type": "boolean", "description": "The ground plane z = 0 counts where the line meets nothing else. Default true."}
            },
            "required": ["origin"],
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [](Scene& scene, const json& args) {
            ops::evaluate_modifiers(scene);
            const glm::vec3 origin = *optional_vec3(args, "origin");
            if (args.contains("to") && args.contains("direction")) throw std::invalid_argument("give 'direction' or 'to', not both");
            glm::vec3 direction = optional_vec3(args, "direction").value_or(glm::vec3(0, 0, -1));
            float max_distance = kFar;
            if (auto to = optional_vec3(args, "to")) {
                direction = *to - origin;
                max_distance = glm::length(direction);
            }
            if (!(glm::length(direction) > 1e-9f)) throw std::invalid_argument("the direction must not be zero");
            direction = glm::normalize(direction);
            std::unordered_set<ObjectId> skip;
            if (args.contains("ignore")) {
                for (const std::string& name : required_names(args, "ignore")) {
                    for (const ObjectId id : ops::with_descendants(scene, require_object(scene, name).id)) skip.insert(id);
                }
            }
            const ops::SceneGeometry geometry(scene, [&](const Object& o) { return skip.count(o.id) == 0; });
            std::optional<ops::SceneHit> hit = geometry.cast(origin, direction, max_distance);
            bool on_ground = false;
            if (boolean(args, "ground", true) && std::abs(direction.z) > 1e-9f) {
                const float t = -origin.z / direction.z;
                // Only where nothing else is in the way, so terrain that dips below z = 0 is found.
                if (t >= 0.0f && t <= max_distance && !hit) {
                    hit = ops::SceneHit{0, origin + direction * t, glm::vec3(0, 0, origin.z >= 0.0f ? 1.0f : -1.0f), t, true};
                    on_ground = true;
                }
            }
            if (!hit) return CommandResult::success({{"hit", false}});
            json result = {{"hit", true},
                           {"point", to_json(hit->point)},
                           {"normal", to_json(hit->normal)},
                           {"distance", rounded(hit->distance)}};
            if (on_ground) {
                result["ground"] = true;
            } else {
                result["object"] = object_name(scene, hit->object);
                if (!hit->front) result["from_inside"] = true;
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "measure";
        c.description =
            "Measure between two objects (each with its children) by their bounding boxes: the gap along each "
            "world axis (negative where they overlap), the shortest distance between the boxes (0 when they "
            "touch or overlap), and the distance between their centers. Use it to check clearances and "
            "whether things touch or float.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "from": {"type": "string", "description": "First object."},
                "to": {"type": "string", "description": "Second object."}
            },
            "required": ["from", "to"],
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [](Scene& scene, const json& args) {
            ops::evaluate_modifiers(scene);
            const Object& a = require_object(scene, required_string(args, "from"));
            const Object& b = require_object(scene, required_string(args, "to"));
            const Bounds ba = body_bounds(scene, a), bb = body_bounds(scene, b);
            glm::vec3 gap;
            for (int axis = 0; axis < 3; ++axis) gap[axis] = std::max(ba.min[axis] - bb.max[axis], bb.min[axis] - ba.max[axis]);
            const float distance = glm::length(glm::max(gap, glm::vec3(0.0f)));
            const float touch = 1e-3f;
            const bool overlap = gap.x < -touch && gap.y < -touch && gap.z < -touch;
            json result = {{"from", a.name},
                           {"to", b.name},
                           {"gap", json::array({rounded(gap.x), rounded(gap.y), rounded(gap.z)})},
                           {"distance", rounded(distance)},
                           {"center_distance", rounded(glm::distance(ba.center(), bb.center()))},
                           {"boxes_overlap", overlap}};
            // A plain-words summary of how they sit vertically, the most common question.
            if (gap.x < touch && gap.y < touch) {
                if (std::abs(ba.min.z - bb.max.z) <= touch) {
                    result["relation"] = "'" + a.name + "' sits on top of '" + b.name + "'";
                } else if (std::abs(bb.min.z - ba.max.z) <= touch) {
                    result["relation"] = "'" + b.name + "' sits on top of '" + a.name + "'";
                } else if (ba.min.z > bb.max.z) {
                    result["relation"] = "'" + a.name + "' floats " + meters(ba.min.z - bb.max.z) + " m above '" + b.name + "'";
                } else if (bb.min.z > ba.max.z) {
                    result["relation"] = "'" + b.name + "' floats " + meters(bb.min.z - ba.max.z) + " m above '" + a.name + "'";
                }
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
