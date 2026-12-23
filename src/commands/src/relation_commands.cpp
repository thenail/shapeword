// Relations: an object stands on, beside or against another one and stays there when either changes.

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec4.hpp>

#include "args.hpp"
#include "layout.hpp"
#include "relations.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

using Kind = Relation::Kind;
using At = Relation::At;

constexpr glm::vec3 kDown{0.0f, 0.0f, -1.0f};
constexpr float kMoved = 5e-4f;             // meters: less is rounding, not a move
constexpr std::size_t kMaxNewRelated = 32;  // copies in one change that are looked at for keeping their relation
constexpr int kMaxPasses = 4;

const char* name_of(Kind kind) {
    switch (kind) {
        case Kind::On: return "on";
        case Kind::Inside: return "inside";
        case Kind::Against: return "against";
        case Kind::Beside: return "beside";
        case Kind::Between: return "between";
        case Kind::Align: return "aligned to";
        case Kind::Facing: return "facing";
        case Kind::Frames: return "framing";
        case Kind::Settle: return "settled on";
    }
    return "on";
}

// As set_relations and the document call it.
const char* key_of(Kind kind) {
    switch (kind) {
        case Kind::Align: return "aligned";
        case Kind::Frames: return "frames";
        case Kind::Settle: return "settle";
        default: return name_of(kind);
    }
}

const Relation* relation_of(const Object& o, Kind kind) {
    for (const Relation& r : o.relations) {
        if (r.kind == kind) return &r;
    }
    return nullptr;
}

std::string quoted_name(const Scene& scene, ObjectId id) {
    if (id == 0) return "the ground";
    const Object* o = scene.find(id);
    return o != nullptr ? "'" + o->name + "'" : std::string("an object that is gone");
}

std::string words(const Scene& scene, const Relation& r) {
    std::string text = std::string(name_of(r.kind)) + " " + quoted_name(scene, r.target);
    if (r.kind == Kind::Between) text += " and " + quoted_name(scene, r.second);
    if (!r.others.empty()) text += " and " + std::to_string(r.others.size()) + " more";
    return text;
}

float tolerance(const glm::vec3& p) {
    return kMoved + 1e-5f * std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)});
}

// Takes along where a settled object fell from.
void move_start(Relation& r, const glm::mat4& motion);

bool same_matrix(const glm::mat4& a, const glm::mat4& b) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (std::abs(a[c][r] - b[c][r]) > 1e-6f * (1.0f + std::abs(b[c][r]))) return false;
        }
    }
    return true;
}

glm::mat3 rotation_of(const glm::mat4& m) {
    glm::vec3 x(m[0]), y(m[1]);
    if (glm::length(x) < 1e-9f || glm::length(y) < 1e-9f) return glm::mat3(1.0f);
    x = glm::normalize(x);
    y -= x * glm::dot(x, y);
    if (glm::length(y) < 1e-9f) return glm::mat3(1.0f);
    y = glm::normalize(y);
    return glm::mat3(x, y, glm::cross(x, y));
}

void move_start(Relation& r, const glm::mat4& motion) {
    r.start = glm::vec3(motion * glm::vec4(r.start, 1.0f));
    r.start_turn = glm::normalize(glm::quat_cast(rotation_of(motion)) * r.start_turn);
}

// Turned square to the world: the corners of its box are where its box in the world is.
bool square(const glm::mat4& m) {
    for (int c = 0; c < 3; ++c) {
        const glm::vec3 a = glm::abs(glm::vec3(m[c]));
        const float largest = std::max({a.x, a.y, a.z});
        if (a.x + a.y + a.z - largest > 1e-5f * largest) return false;
    }
    return true;
}

// The exact world box of the visible shapes among `ids`: world_bounds is too large for turned ones.
Bounds exact_bounds(const Scene& scene, const std::vector<ObjectId>& ids) {
    Bounds bounds;
    for (const ObjectId id : ids) {
        const Object& o = *scene.find(id);
        if (!o.visible || !o.shown_mesh()) continue;
        const glm::mat4 world = scene.world_matrix(o);
        if (square(world)) {
            bounds.expand(scene.world_bounds(o));
        } else {
            for (const glm::vec3& p : o.shown_mesh()->positions) bounds.expand(glm::vec3(world * glm::vec4(p, 1.0f)));
        }
    }
    return bounds;
}

Bounds own_bounds(const Scene& scene, const Object& object) {
    Bounds bounds = exact_bounds(scene, ops::with_descendants(scene, object.id));
    if (bounds.empty) bounds.expand(world_location(scene, object));
    return bounds;
}

// The box of what `mover` relates to: the target with everything attached to it, or with only the
// parts it was made with; never the mover itself.
Bounds target_bounds(const Scene& scene, ObjectId target, ObjectId mover, bool parts_only) {
    const std::vector<ObjectId> body = ops::with_descendants(scene, mover);
    std::vector<ObjectId> ids = ops::with_descendants(scene, target);
    std::erase_if(ids, [&](ObjectId id) {
        return std::find(body.begin(), body.end(), id) != body.end() || (parts_only && !is_part_of(scene, *scene.find(id), target));
    });
    Bounds bounds = exact_bounds(scene, ids);
    if (bounds.empty) bounds.expand(world_location(scene, *scene.find(target)));
    return bounds;
}

bool over(const Bounds& box, const glm::vec3& point) {
    return point.x >= box.min.x && point.x <= box.max.x && point.y >= box.min.y && point.y <= box.max.y;
}

void turn_about_origin(Scene& scene, Object& object, const glm::mat4& turn) {
    const glm::mat4 world = scene.world_matrix(object);
    const glm::vec3 pivot(world[3]);
    set_world_matrix(scene, object, glm::translate(glm::mat4(1.0f), pivot) * turn * glm::translate(glm::mat4(1.0f), -pivot) * world);
}

void turn_about_z(Scene& scene, Object& object, float angle) {
    if (std::abs(angle) > 1e-5f) turn_about_origin(scene, object, glm::rotate(glm::mat4(1.0f), angle, glm::vec3(0, 0, 1)));
}

bool usable(const Scene& scene, const Relation& r) {
    if (r.kind == Kind::Settle) return true;
    if (r.kind == Kind::Frames) {  // what is hidden is left out
        bool any = false;
        r.each_target([&](ObjectId id) { any = any || (scene.find(id) != nullptr && scene.find(id)->visible); });
        return any;
    }
    for (const ObjectId id : {r.target, r.second}) {
        if (id == 0) continue;
        const Object* o = scene.find(id);
        if (o == nullptr || !o->visible) return false;
    }
    return true;
}

// If all of `target` only moved and turned about Z since `was`, that motion; nothing otherwise.
std::optional<glm::mat4> level_motion(const Scene& scene, const Scene& was, ObjectId target) {
    const glm::mat4 m0 = was.world_matrix(*was.find(target)), m1 = scene.world_matrix(*scene.find(target));
    if (std::abs(glm::determinant(glm::mat3(m0))) < 1e-12f) return std::nullopt;
    glm::mat4 motion = m1 * glm::inverse(m0);
    const float angle = std::atan2(motion[0].y, motion[0].x);
    const glm::vec3 pivot(m0[3]), to(m1[3]);
    motion = glm::translate(glm::mat4(1.0f), to) * glm::rotate(glm::mat4(1.0f), angle, glm::vec3(0, 0, 1)) * glm::translate(glm::mat4(1.0f), -pivot);
    const std::vector<ObjectId> parts = ops::with_descendants(scene, target), before = ops::with_descendants(was, target);
    const auto count = [target](const Scene& s, const std::vector<ObjectId>& ids) {
        return std::count_if(ids.begin(), ids.end(), [&](ObjectId id) { return is_part_of(s, *s.find(id), target); });
    };
    if (count(scene, parts) != count(was, before)) return std::nullopt;
    for (const ObjectId id : parts) {
        const Object& now = *scene.find(id);
        if (!is_part_of(scene, now, target)) continue;
        const Object* then = was.find(id);
        if (then == nullptr || then->shown_mesh() != now.shown_mesh() || then->visible != now.visible) return std::nullopt;
        const glm::mat4 expected = motion * was.world_matrix(*then), is = scene.world_matrix(now);
        for (int c = 0; c < 4; ++c) {
            if (glm::length(glm::vec3(expected[c] - is[c])) > 1e-5f * (1.0f + glm::length(glm::vec3(is[c])))) return std::nullopt;
        }
    }
    return motion;
}

// Nothing of the target is under a scattered copy any more.
struct NoGround : std::invalid_argument {
    using std::invalid_argument::invalid_argument;
};

// What many objects placed in one pass share: the triangles of what they stand on, who is attached to
// whom, and what the thing they stand on did since the scene they are compared with.
class Supports {
public:
    const ops::SceneGeometry* of(const Scene& scene, ObjectId target, ObjectId mover) {
        if (is_part_of(scene, *scene.find(mover), target)) return nullptr;  // it is among them itself
        auto& made = made_[target];
        if (!made) made = std::make_unique<ops::SceneGeometry>(scene, [&](const Object& o) { return is_part_of(scene, o, target); });
        return made.get();
    }
    void moved(const Scene& scene, ObjectId id) {  // it, and so whatever it or what is attached to it is part of
        const auto forget = [&](ObjectId gone) {
            made_.erase(gone);
            was_.erase(gone);
        };
        for (const ObjectId d : body(scene, id)) forget(d);
        for (const Object* o = scene.find(id); o != nullptr; o = scene.find(o->parent)) forget(o->id);
    }
    // The object and all attached to it, the object first: as ops::with_descendants, without looking through the
    // whole scene each time. Nothing changes its parent while relations are solved.
    std::vector<ObjectId> body(const Scene& scene, ObjectId id) {
        if (!indexed_) {
            for (const Object& o : scene.objects()) {
                if (o.parent != 0) children_[o.parent].push_back(o.id);
            }
            indexed_ = true;
        }
        std::vector<ObjectId> out{id};
        for (std::size_t i = 0; i < out.size(); ++i) {
            if (const auto it = children_.find(out[i]); it != children_.end()) out.insert(out.end(), it->second.begin(), it->second.end());
        }
        return out;
    }
    // The shape of a body, found once for all that look the same.
    const BodyShape& shape(const Scene& scene, const std::vector<ObjectId>& body) {
        std::string key;
        const auto add = [&](const auto& value) { key.append(reinterpret_cast<const char*>(&value), sizeof value); };
        std::unordered_map<ObjectId, std::size_t> place;
        for (std::size_t i = 0; i < body.size(); ++i) {
            const Object& o = *scene.find(body[i]);
            place.emplace(o.id, i);
            add(o.shown_mesh().get());
            if (i == 0) continue;
            add(place.at(o.parent));
            for (const glm::vec3& v : {o.transform.translation, o.transform.rotation, o.transform.scale}) {
                for (int a = 0; a < 3; ++a) add(v[a]);
            }
        }
        const auto [it, fresh] = shapes_.try_emplace(std::move(key));
        if (fresh) it->second = body_shape(scene, body);
        return it->second;
    }
    // What `target` did since `was`.
    struct Since {
        const Scene* was = nullptr;
        std::optional<glm::mat4> level;  // it only moved and turned about Z
        std::optional<glm::mat4> placed;  // how its own frame moved, however its shape changed
        Bounds before, now;
    };
    const Since& since(const Scene& scene, const Scene& was, ObjectId target) {
        std::vector<Since>& known = was_[target];
        for (const Since& s : known) {
            if (s.was == &was) return s;
        }
        Since s;
        s.was = &was;
        s.level = level_motion(scene, was, target);
        const glm::mat4 m0 = was.world_matrix(*was.find(target));
        if (std::abs(glm::determinant(glm::mat3(m0))) > 1e-12f) s.placed = scene.world_matrix(*scene.find(target)) * glm::inverse(m0);
        s.before = parts(was, target);
        s.now = parts(scene, target);
        known.push_back(s);
        return known.back();
    }

private:
    static Bounds parts(const Scene& scene, ObjectId target) {
        std::vector<ObjectId> ids = ops::with_descendants(scene, target);
        std::erase_if(ids, [&](ObjectId id) { return !is_part_of(scene, *scene.find(id), target); });
        return exact_bounds(scene, ids);
    }

    std::unordered_map<ObjectId, std::unique_ptr<ops::SceneGeometry>> made_;
    std::unordered_map<ObjectId, std::vector<Since>> was_;
    std::unordered_map<ObjectId, std::vector<ObjectId>> children_;
    std::unordered_map<std::string, BodyShape> shapes_;
    bool indexed_ = false;
};

// ---- Scattered copies ----

const glm::vec3 kUp{0.0f, 0.0f, 1.0f};

Relation* rooted_relation(Object& o) {
    for (Relation& r : o.relations) {
        if (r.rooted) return &r;
    }
    return nullptr;
}

glm::vec3 up_of(const Relation& r) { return r.tilt ? glm::normalize(r.turn * kUp) : kUp; }

// The point of the surface a scattered copy stands on, where it is now.
glm::vec3 base_of(const Scene& scene, const Object& o, const Relation& r, Supports& supports) {
    const glm::vec3 up = up_of(r);
    const glm::mat4 world = scene.world_matrix(o);
    return glm::vec3(world[3]) + up * footing_of(supports.shape(scene, supports.body(scene, o.id)), world, up, r.tilt).bottom;
}

// Stands it on the surface nearest to `base`, straight above or below it (or along its lean, on a wall),
// the way scatter_objects does.
void seat(Scene& scene, Object& o, Relation& r, const glm::vec3& base, Supports& supports) {
    const ops::SceneGeometry* surface = supports.of(scene, r.target, o.id);
    const BodyShape& shape = supports.shape(scene, supports.body(scene, o.id));
    if (shape.points.empty()) throw std::invalid_argument("it has no shape left");
    glm::vec3 up = up_of(r);
    const glm::vec3 along = up.z > 0.5f ? kUp : up;
    std::optional<ops::SceneHit> best;
    if (surface != nullptr && !surface->empty()) {
        const Bounds b = surface->bounds();
        const float far = 1.0f + glm::length(b.size()) + glm::distance(b.center(), base);
        const float step = 1e-5f * (1.0f + far + glm::length(base));
        float gone = 0.0f, nearest = std::numeric_limits<float>::infinity();
        for (int layer = 0; layer < 64; ++layer) {
            const auto hit = surface->cast(base + along * (far - gone), -along, 2.0f * far - gone, true);
            if (!hit) break;
            gone += hit->distance + step;
            const float off = glm::distance(hit->point, base);
            if (off >= nearest) break;  // they only get further away from here
            nearest = off;
            best = hit;
        }
    }
    if (!best) throw NoGround("there is nothing of " + quoted_name(scene, r.target) + " under it");
    if (r.tilt) {
        const glm::mat4 lean = rotation_between(up, best->normal);
        turn_about_origin(scene, o, lean);
        r.turn = glm::normalize(glm::quat_cast(glm::mat3(lean)) * r.turn);
        up = best->normal;
    }
    const glm::mat4 world = scene.world_matrix(o);
    const Footing footing = footing_of(shape, world, up, r.tilt);
    float sink = 0.0f;
    if (!r.tilt) sink = std::min(drop_under(*surface, footing, best->point, false).value_or(0.0f), 0.5f * footing.extent.z);
    move_world(scene, o, best->point - up * (footing.bottom + sink) - glm::vec3(world[3]));
}

// Its parts as they were, where they were on it.
bool same_body(const Scene& scene, const Scene& was, ObjectId id, Supports& supports) {
    const std::vector<ObjectId> body = supports.body(scene, id);
    return std::all_of(body.begin(), body.end(), [&](ObjectId part) {
        const Object *then = was.find(part), *now = scene.find(part);
        return then != nullptr && then->shown_mesh() == now->shown_mesh() && (part == id || (then->transform == now->transform && then->parent == now->parent));
    });
}

// Takes a scattered copy along with what its surface did, and stands it on that again.
void root(Scene& scene, Object& o, Relation& r, const Scene* was, bool carry, Supports& supports) {
    if (!carry || was == nullptr || was->find(o.id) == nullptr || was->find(r.target) == nullptr) {
        seat(scene, o, r, base_of(scene, o, r, supports), supports);
        return;
    }
    const Supports::Since since = supports.since(scene, *was, r.target);
    glm::vec3 base = base_of(scene, *was->find(o.id), r, supports);
    base += world_location(scene, o) - world_location(scene, *was->find(o.id));
    const glm::mat4 motion = since.level ? *since.level : since.placed.value_or(glm::mat4(1.0f));
    const glm::mat3 turn = rotation_of(motion);
    const glm::vec3 from = world_location(scene, o);
    move_world(scene, o, glm::vec3(motion * glm::vec4(from, 1.0f)) - from);
    if (r.tilt) {
        turn_about_origin(scene, o, glm::mat4(turn));
        r.turn = glm::normalize(glm::quat_cast(turn) * r.turn);
    } else {
        turn_about_z(scene, o, std::atan2(turn[0].y, turn[0].x));
    }
    if (since.level && same_body(scene, *was, o.id, supports)) return;  // exactly as it stood
    // The same share of the height as before: on its own shelf, of several.
    const float height = since.before.size().z;
    const float share = height > 1e-4f ? (base.z - since.before.min.z) / height : 1.0f;
    base = glm::vec3(motion * glm::vec4(base, 1.0f));
    if (!r.tilt && !since.before.empty && !since.now.empty) base.z = since.now.min.z + share * since.now.size().z;
    // Leaves on a crown, not stones on the ground: remade larger, it has them where they were on it.
    const glm::vec3 size = since.before.size();
    if (r.tilt && since.placed && same_matrix(*since.placed, glm::mat4(1.0f)) && size.z > 0.5f * std::max(size.x, size.y)) {
        for (int a = 0; a < 3; ++a) {
            if (size[a] > 1e-4f) base[a] = since.now.min[a] + (base[a] - since.before.min[a]) / size[a] * since.now.size()[a];
        }
    }
    seat(scene, o, r, base, supports);
}

// ---- Cameras that frame objects ----

glm::vec3 direction_of(const Relation& r) {  // from what it frames toward the camera
    const float turn = glm::radians(r.view.x), up = glm::radians(r.view.y);
    return {std::cos(up) * std::cos(turn), std::cos(up) * std::sin(turn), std::sin(up)};
}

// Stands the camera at the least distance at which everything it frames is in its picture, with the
// margin around it. The picture may be 4:3 or 16:9: across, both show the same; up and down the wider shows less.
void frame(Scene& scene, Object& camera, const Relation& r) {
    const glm::vec3 back = direction_of(r);
    const glm::vec3 right = glm::normalize(glm::cross(glm::vec3(0, 0, 1), back));
    const glm::vec3 up = glm::cross(back, right);
    const float room = 1.0f - 2.0f * r.view.z;
    const float tx = std::tan(0.5f * vertical_fov(camera.camera, 16.0f / 9.0f)) * (16.0f / 9.0f) * room, ty = tx * 9.0f / 16.0f;
    constexpr float kFar = std::numeric_limits<float>::infinity();
    // At depth e along `back`, x fits if e * tx reaches from the camera's x to every point's x + tx * its depth.
    float x_most = -kFar, x_least = kFar, y_most = -kFar, y_least = kFar, nearest = -kFar;
    const auto add = [&](const glm::vec3& p) {
        const float x = glm::dot(p, right), y = glm::dot(p, up), z = glm::dot(p, back);
        x_most = std::max(x_most, x + tx * z);
        x_least = std::min(x_least, x - tx * z);
        y_most = std::max(y_most, y + ty * z);
        y_least = std::min(y_least, y - ty * z);
        nearest = std::max(nearest, z);
    };
    r.each_target([&](ObjectId id) {
        if (scene.find(id) == nullptr || !scene.find(id)->visible) return;
        for (const ObjectId part : ops::with_descendants(scene, id)) {
            const Object& o = *scene.find(part);
            if (!o.visible || o.type != ObjectType::Mesh || !o.shown_mesh()) continue;
            const glm::mat4 world = scene.world_matrix(o);
            const std::vector<glm::vec3>& points = o.shown_mesh()->positions;
            if (points.size() <= 20000) {
                for (const glm::vec3& p : points) add(glm::vec3(world * glm::vec4(p, 1.0f)));
            } else {
                const Bounds b = o.shown_mesh()->bounds();
                for (int k = 0; k < 8; ++k) {
                    add(glm::vec3(world * glm::vec4((k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z, 1.0f)));
                }
            }
        }
    });
    if (nearest == -kFar) throw std::invalid_argument("none of what it frames has a visible shape");
    float depth = std::max((x_most - x_least) / (2.0f * tx), (y_most - y_least) / (2.0f * ty));
    depth = std::max(depth, nearest + 1.05f * camera.camera.clip_start);
    const glm::vec3 at = right * (0.5f * (x_most + x_least)) + up * (0.5f * (y_most + y_least)) + back * depth;
    set_world_matrix(scene, camera, glm::mat4(glm::vec4(right, 0.0f), glm::vec4(up, 0.0f), glm::vec4(back, 0.0f), glm::vec4(at, 1.0f)));
}

// Places one object where its relations say. With `was`, the scene before the change that made this
// necessary, it keeps its place on its support as that moves (`carry`), turns and changes size;
// without, it comes from above. Throws if a relation cannot be met.
void place(Scene& scene, ObjectId id, const Scene* was, bool carry, bool turned_by_hand, Supports& supports) {
    Object& o = *scene.find(id);  // nothing is added or removed here, so this stays valid
    if (relation_of(o, Kind::Settle) != nullptr) return;  // see settle_piles
    if (const Relation* framing = relation_of(o, Kind::Frames); framing != nullptr) {
        if (!usable(scene, *framing)) return;
        frame(scene, o, *framing);
        move_world(scene, o, o.nudge);
        return;
    }
    Relation* const scattered = rooted_relation(o);
    if (!o.visible && scattered == nullptr) return;
    if (scattered != nullptr && o.relations.size() == 1) {
        if (!usable(scene, *scattered)) return;
        move_world(scene, o, -o.nudge);
        root(scene, o, *scattered, was, carry, supports);
        move_world(scene, o, o.nudge);
        return;
    }
    json unused = json::array();
    move_world(scene, o, -o.nudge);

    Relation* rest = nullptr;
    unsigned owned = 0;
    bool several = false;
    for (Relation& r : o.relations) {
        if (!usable(scene, r)) continue;
        if (r.kind == Kind::On || r.kind == Kind::Inside) rest = &r;
        else several = true;
        owned |= r.owns();
    }

    // The support only moved or turned: so does what stands on it, exactly, with nothing to find out.
    if (carry && !several && rest != nullptr && rest->kind == Kind::On && rest->at != At::Edge && rest->target != 0 && was != nullptr &&
        was->find(id) != nullptr && was->find(rest->target) != nullptr) {
        const std::vector<ObjectId> body = ops::with_descendants(scene, id);
        // Its parts as they were, where they were on it.
        const glm::mat4 to_own = glm::inverse(scene.world_matrix(o)), to_own_then = glm::inverse(was->world_matrix(*was->find(id)));
        const bool same_shape = body.size() == ops::with_descendants(*was, id).size() && std::all_of(body.begin(), body.end(), [&](ObjectId part) {
            const Object *then = was->find(part), *now = scene.find(part);
            if (then == nullptr || then->shown_mesh() != now->shown_mesh() || then->visible != now->visible) return false;
            if (part == id) return true;
            const glm::mat4 at = to_own * scene.world_matrix(*now), at_then = to_own_then * was->world_matrix(*then);
            const float rounding = tolerance(world_location(scene, o)) / std::max(1e-3f, std::cbrt(std::abs(glm::determinant(glm::mat3(scene.world_matrix(o))))));
            for (int c = 0; c < 4; ++c) {
                if (glm::length(glm::vec3(at[c] - at_then[c])) > rounding) return false;
            }
            return true;
        });
        if (const auto motion = same_shape ? level_motion(scene, *was, rest->target) : std::nullopt) {
            const glm::vec3 from = world_location(scene, o);
            move_world(scene, o, glm::vec3(*motion * glm::vec4(from, 1.0f)) - from);
            turn_about_z(scene, o, std::atan2((*motion)[0].y, (*motion)[0].x));
            if (rest->tilt) {
                const glm::quat turn = glm::quat_cast(glm::mat3(*motion));
                rest->turn = glm::normalize(turn * rest->turn * glm::conjugate(turn));
            }
            move_world(scene, o, o.nudge);
            return;
        }
    }

    // How high it stood on its support, as a share of the support's height: a book stays on its
    // shelf when the bookcase grows.
    std::optional<float> share;
    bool resized = false;
    const Object* target_was = nullptr;
    if (rest != nullptr && rest->kind == Kind::On && rest->target != 0 && was != nullptr) {
        const Object* own_was = was->find(id);
        target_was = was->find(rest->target);
        if (own_was != nullptr && target_was != nullptr) {
            const Bounds b0 = target_bounds(*was, rest->target, id, true), b1 = target_bounds(scene, rest->target, id, true);
            const float bottom = own_bounds(*was, *own_was).min.z - own_was->nudge.z - rest->gap;
            const float height = b0.size().z;
            share = height > 1e-4f ? std::clamp((bottom - b0.min.z) / height, 0.0f, 1.0f) : 1.0f;
            resized = std::abs(height - b1.size().z) > 1e-5f;
        }
    }
    if (rest != nullptr && rest->tilt && !rest->rooted && !turned_by_hand) turn_about_origin(scene, o, glm::mat4_cast(glm::conjugate(rest->turn)));
    if (rest != nullptr && !rest->rooted) rest->turn = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (carry && share && target_was != nullptr) {
        const glm::mat4 m0 = was->world_matrix(*target_was), m1 = scene.world_matrix(*scene.find(rest->target));
        const glm::mat3 turn = rotation_of(m1) * glm::transpose(rotation_of(m0));
        const glm::vec3 from = world_location(scene, o);
        const glm::vec3 to = glm::vec3(m1[3]) + turn * (from - glm::vec3(m0[3]));
        move_world(scene, o, {to.x - from.x, to.y - from.y, 0.0f});
        turn_about_z(scene, o, std::atan2(turn[0].y, turn[0].x));
    }

    const auto shift = [&](int axis, float amount) {
        glm::vec3 offset(0.0f);
        offset[axis] = amount;
        move_world(scene, o, offset);
    };
    const auto sideways = [&](const Relation& r) {
        const Bounds own = own_bounds(scene, o);
        const glm::vec3 center = own.center();
        if (r.kind == Kind::Facing) {
            const glm::mat3 basis = rotation_of(scene.world_matrix(o));
            const glm::vec3 front = basis * axis_of(facing_of(o));
            const glm::vec3 to = aim_point(scene, *scene.find(r.target)) - world_location(scene, o);
            if (glm::length(glm::vec2(front)) < 1e-3f) throw std::invalid_argument("its front points up or down, so it cannot turn to face anything");
            if (glm::length(glm::vec2(to)) < 1e-4f) return;  // right above it: any way faces it
            turn_about_z(scene, o, std::atan2(front.x * to.y - front.y * to.x, front.x * to.x + front.y * to.y));
            return;
        }
        const Bounds target = r.target != 0 ? target_bounds(scene, r.target, id, r.kind == Kind::On || r.kind == Kind::Inside) : Bounds{};
        const int axis = r.axis;
        switch (r.kind) {
            case Kind::On: {
                if (r.target == 0 || r.rooted) break;
                if (r.at == At::Spot) {
                    const Object& t = *scene.find(r.target);
                    glm::vec3 point = target.min + r.spot * target.size();
                    if (t.shown_mesh() && !t.shown_mesh()->bounds().empty) {  // on its own axes, so the spot turns with it
                        const Bounds local = t.shown_mesh()->bounds();
                        point = glm::vec3(scene.world_matrix(t) * glm::vec4(local.min + glm::vec3(r.spot.x, r.spot.y, 1.0f) * local.size(), 1.0f));
                    }
                    move_world(scene, o, {point.x - center.x, point.y - center.y, 0.0f});
                } else if (r.at == At::Edge) {
                    const int other = 1 - axis;
                    shift(axis, r.positive ? target.max[axis] - own.max[axis] : target.min[axis] - own.min[axis]);
                    shift(other, target.center()[other] - center[other]);
                } else if (!over(target, center)) {
                    // Off its edge. From nowhere: over the middle. Because the support shrank: just inside.
                    for (int a = 0; a < 2; ++a) {
                        const float half = 0.5f * own.size()[a], low = target.min[a] + half, high = target.max[a] - half;
                        if ((owned & (1u << a)) != 0) continue;
                        shift(a, (share && low < high ? std::clamp(center[a], low, high) : target.center()[a]) - center[a]);
                    }
                }
                break;
            }
            case Kind::Inside: {
                for (int a = 0; a < 2; ++a) {
                    const float half = 0.5f * own.size()[a], low = target.min[a] + half, high = target.max[a] - half;
                    const float wanted = target.min[a] + r.spot[a] * target.size()[a];
                    shift(a, (low < high ? std::clamp(wanted, low, high) : target.center()[a]) - center[a]);
                }
                break;
            }
            case Kind::Beside: {
                shift(axis, r.positive ? target.max[axis] + r.gap - own.min[axis] : target.min[axis] - r.gap - own.max[axis]);
                if (r.centered && axis < 2 && (owned & (1u << (1 - axis))) == 0) shift(1 - axis, target.center()[1 - axis] - center[1 - axis]);
                break;
            }
            case Kind::Against: {
                const float clear = 0.01f * (1.0f + own.size()[axis]);
                shift(axis, r.positive ? target.max[axis] + clear - own.min[axis] : target.min[axis] - clear - own.max[axis]);
                glm::vec3 toward(0.0f);
                toward[axis] = r.positive ? -1.0f : 1.0f;
                const Contact contact = find_contact(scene, o, toward, r.target, false, supports.of(scene, r.target, id));
                // Level with nothing of it (hung higher, or to its side): in line with its box.
                const float move = std::isfinite(contact.move) ? contact.move : clear;
                shift(axis, toward[axis] * (move - r.gap));
                break;
            }
            case Kind::Between: {
                const glm::vec3 point = glm::mix(target.center(), target_bounds(scene, r.second, id, false).center(), r.t);
                move_world(scene, o, {point.x - center.x, point.y - center.y, 0.0f});
                break;
            }
            case Kind::Align: {
                for (int a = 0; a < 3; ++a) {
                    if ((r.axes & (1u << a)) == 0) continue;
                    shift(a, r.side < 0 ? target.min[a] - own.min[a] : r.side > 0 ? target.max[a] - own.max[a] : target.center()[a] - center[a]);
                }
                break;
            }
            case Kind::Facing:
            case Kind::Frames:
            case Kind::Settle: break;
        }
    };
    const auto settle = [&](Relation& r) {
        Bounds own = own_bounds(scene, o);
        if (r.target == 0) {
            shift(2, r.gap - own.min.z);
            return;
        }
        if (r.rooted) {
            seat(scene, o, r, base_of(scene, o, r, supports), supports);
            return;
        }
        if (own.size() == glm::vec3(0.0f)) {  // a camera or light: its origin, that far above the surface below it
            const ops::SceneGeometry* surface = supports.of(scene, r.target, id);
            const float top = target_bounds(scene, r.target, id, true).max.z, from = top + 1.0f + 0.01f * std::abs(top);
            const auto hit = surface == nullptr ? std::nullopt : surface->cast({own.min.x, own.min.y, from}, kDown, 1e6f, true);
            if (!hit) throw std::invalid_argument("there is nothing of " + quoted_name(scene, r.target) + " under it");
            shift(2, hit->point.z + r.gap - own.min.z);
            return;
        }
        const Bounds target = target_bounds(scene, r.target, id, true);
        const float above = target.max.z + 0.01f * (1.0f + own.size().z);
        const auto fall_from = [&](float height) {
            shift(2, height - own_bounds(scene, o).min.z);
            if (r.tilt) {
                // Lean afresh each time: the last lean is part of where it stands now.
                turn_about_origin(scene, o, glm::mat4_cast(glm::conjugate(r.turn)));
                r.turn = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
                r.turn = glm::normalize(glm::quat_cast(glm::mat3(tilt_to_surface(scene, o, kDown, r.target, false, unused))));
                shift(2, height - own_bounds(scene, o).min.z);
            }
            return find_contact(scene, o, kDown, r.target, false, supports.of(scene, r.target, id));
        };
        Contact contact;
        if (r.kind == Kind::Inside) {
            contact = fall_from(target.min.z + r.spot.z * target.size().z);
            own = own_bounds(scene, o);
            if (!std::isfinite(contact.move)) throw std::invalid_argument("there is nothing inside " + quoted_name(scene, r.target) + " to hold it there");
            if (contact.was_inside && own.min.z - contact.move > target.max.z - 1e-3f * (1.0f + target.size().z)) {
                throw std::invalid_argument("it does not fit inside " + quoted_name(scene, r.target) + " there");
            }
        } else {
            if (share && *share < 0.999f) {
                contact = fall_from(target.min.z + *share * target.size().z + (resized ? 0.02f * target.size().z : 0.0f));
            }
            if (!std::isfinite(contact.move)) contact = fall_from(above);
            if (!std::isfinite(contact.move)) throw std::invalid_argument("there is nothing of " + quoted_name(scene, r.target) + " under it");
        }
        shift(2, -(contact.move - r.gap));
    };

    // Where it touches depends on how high it stands, and which way it faces on where it is: settle twice more.
    const int rounds = several ? 3 : 1;
    for (int round = 0; round < rounds; ++round) {
        for (const Relation& r : o.relations) {
            if (r.kind == Kind::Facing && usable(scene, r)) sideways(r);
        }
        for (const Relation& r : o.relations) {
            if (r.kind != Kind::Facing && &r != rest && usable(scene, r)) sideways(r);
        }
        if (rest != nullptr) {
            sideways(*rest);
            settle(*rest);
        }
    }
    move_world(scene, o, o.nudge);
}

// What changed between two scenes, by object; an object also counts as changed when something
// attached to it does, as that is part of what others stand on or beside.
std::unordered_set<ObjectId> changed_objects(const Scene& scene, const Scene& before) {
    const std::vector<glm::mat4> now = scene.world_matrices(), then = before.world_matrices();
    std::unordered_map<ObjectId, std::size_t> index;
    for (std::size_t i = 0; i < before.objects().size(); ++i) index.emplace(before.objects()[i].id, i);
    std::unordered_set<ObjectId> changed;
    for (std::size_t i = 0; i < scene.objects().size(); ++i) {
        const Object& o = scene.objects()[i];
        const auto it = index.find(o.id);
        if (it != index.end()) {
            const Object& b = before.objects()[it->second];
            if (o.shown_mesh() == b.shown_mesh() && o.visible == b.visible && (o.type != ObjectType::Camera || o.camera.lens == b.camera.lens) && same_matrix(now[i], then[it->second])) continue;
        }
        for (const Object* up = &o; up != nullptr && changed.insert(up->id).second;) up = scene.find(up->parent);
    }
    return changed;
}

void mark_changed(const Scene& scene, ObjectId id, std::unordered_set<ObjectId>& changed, Supports& supports) {
    for (const ObjectId d : supports.body(scene, id)) changed.insert(d);
    for (const Object* up = scene.find(scene.find(id)->parent); up != nullptr && changed.insert(up->id).second;) up = scene.find(up->parent);
}

// Ends the relations that decided what was just changed by hand.
void release_moved(const Scene& scene, const Scene& before, Object& o, const Object& was, bool by_hand, bool& turned, std::vector<std::string>& notes) {
    const glm::mat4 now = scene.world_matrix(o), then = before.world_matrix(was);
    const glm::vec3 delta = glm::vec3(now[3]) - glm::vec3(then[3]);
    const float tol = tolerance(glm::vec3(now[3]));
    unsigned moved = 0;
    for (int a = 0; a < 3; ++a) moved |= std::abs(delta[a]) > tol ? 1u << a : 0u;
    const glm::mat3 r0 = rotation_of(then), r1 = rotation_of(now);
    turned = glm::length(r0[0] - r1[0]) + glm::length(r0[1] - r1[1]) > 1e-3f;
    if (turned) moved |= Relation::kTurn;
    if (moved == 0) return;
    const std::string name = "'" + o.name + "'";
    std::erase_if(o.relations, [&](Relation& r) {
        if (r.kind == Kind::On && r.at != At::Anywhere && by_hand && (moved & 7u & r.owns()) != 0 && (moved & Relation::kZ) == 0) {
            r.at = At::Anywhere;  // still on it, elsewhere
            notes.push_back(name + " was moved: it is no longer kept at its spot on " + quoted_name(scene, r.target));
        }
        if (by_hand && (moved & r.owns()) != 0) {
            notes.push_back(name + " was moved: it is no longer kept " + words(scene, r));
            return true;
        }
        if (by_hand && r.kind == Kind::Beside && r.axis < 2 && (moved & (1u << (1 - r.axis))) != 0) r.centered = false;
        if (r.kind == Kind::On && !r.rooted && r.at == At::Anywhere && r.target != 0 && scene.find(r.target) != nullptr &&
            !over(target_bounds(scene, r.target, o.id, true), own_bounds(scene, o).center())) {
            notes.push_back(name + " was moved off " + quoted_name(scene, r.target) + ": it is no longer kept on it");
            return true;
        }
        return false;
    });
    if (o.relations.empty()) o.nudge = glm::vec3(0.0f);
}

}  // namespace

void settle_scattered(Scene& scene, const std::vector<ObjectId>& copies) {
    ops::evaluate_modifiers(scene);
    Supports supports;
    for (const ObjectId id : copies) {
        Object& o = *scene.find(id);
        Relation* r = rooted_relation(o);
        if (r == nullptr) continue;
        const Transform transform = o.transform;
        const Relation relation = *r;
        const glm::vec3 at = world_location(scene, o);
        try {
            seat(scene, o, *r, base_of(scene, o, *r, supports), supports);
            if (glm::distance(world_location(scene, o), at) > tolerance(at)) continue;
        } catch (const std::invalid_argument&) {
        }
        o.transform = transform;  // as it was, not even rounding
        *r = relation;
    }
}

namespace {

void solve_placements(Scene& scene, const Scene& before, SolveReport& report) {
    if (std::none_of(scene.objects().begin(), scene.objects().end(), [](const Object& o) { return !o.relations.empty(); })) return;

    // A copy keeps standing on what it stands on; whatever else was said of the original is not true of it.
    std::vector<ObjectId> fresh;
    for (Object& o : scene.objects_for_update()) {
        if (!o.relations.empty() && before.find(o.id) == nullptr) fresh.push_back(o.id);
    }
    Supports standing;
    std::size_t looked_at = 0;
    for (const ObjectId fresh_id : fresh) {
        Object& o = *scene.find(fresh_id);
        if (Relation* r = rooted_relation(o); r != nullptr) {  // scattered just now, or a copy of one that was
            const Transform transform = o.transform;
            Relation kept_rooted = *r;
            const glm::vec3 at = world_location(scene, o);
            bool stands = usable(scene, *r);
            try {
                if (stands) seat(scene, o, *r, base_of(scene, o, *r, standing), standing);
                stands = stands && glm::distance(world_location(scene, o), at) < 2e-3f + tolerance(at);
            } catch (const std::exception&) {
                stands = false;
            }
            o.transform = transform;
            o.relations.clear();
            if (stands) o.relations.push_back(kept_rooted);
            o.nudge = glm::vec3(0.0f);
            continue;
        }
        const std::size_t i = looked_at++;
        std::vector<Relation> kept;
        for (Relation r : o.relations) {
            if (i >= kMaxNewRelated || r.kind != Kind::On || !o.visible || !usable(scene, r) || o.type != ObjectType::Mesh) continue;
            const Bounds own = own_bounds(scene, o);
            if (own.size() == glm::vec3(0.0f)) continue;
            const float off = r.target == 0 ? own.min.z - r.gap : find_contact(scene, o, kDown, r.target, false).move - r.gap;
            r.at = At::Anywhere;
            if (std::abs(off) < 2e-3f) kept.push_back(r);
        }
        o.relations = std::move(kept);
        o.nudge = glm::vec3(0.0f);
    }

    // Scattered copies are told of together, not one by one.
    std::map<ObjectId, int> gone, followed, off;  // by what they stood on, by their group, by what they stand on
    const auto copies = [](int count) { return std::to_string(count) + (count == 1 ? " scattered copy" : " scattered copies"); };

    // Relations to what was deleted end.
    for (Object& o : scene.objects_for_update()) {
        std::erase_if(o.relations, [&](Relation& r) {
            if (r.kind == Kind::Settle) {  // falls again: see settle_piles
                if (r.target != 0 && scene.find(r.target) == nullptr) r.target = 0;
                return false;
            }
            if (r.kind == Kind::Frames) {  // it frames what is left
                std::erase_if(r.others, [&](ObjectId id) { return scene.find(id) == nullptr; });
                if (scene.find(r.target) == nullptr && !r.others.empty()) {
                    r.target = r.others.front();
                    r.others.erase(r.others.begin());
                }
            }
            for (const ObjectId id : {r.target, r.second}) {
                if (id == 0 || scene.find(id) != nullptr) continue;
                if (r.rooted) {
                    ++gone[id];
                    return true;
                }
                const Object* deleted = before.find(id);
                report.notes.push_back("'" + o.name + "' was " + name_of(r.kind) + " '" + (deleted != nullptr ? deleted->name : std::string("?")) +
                                       "', which is gone: it stays where it is");
                return true;
            }
            return false;
        });
        if (o.relations.empty()) o.nudge = glm::vec3(0.0f);
    }

    for (const auto& [id, count] : gone) {
        const Object* deleted = before.find(id);
        report.notes.push_back(copies(count) + " stood on '" + (deleted != nullptr ? deleted->name : std::string("?")) + "', which is gone: they stay where they are");
    }

    std::vector<ObjectId> loop;
    std::vector<ObjectId> order = dependency_order(scene, loop);
    if (!loop.empty()) {
        std::string names;
        for (std::size_t i = 0; i < loop.size() && i < 8; ++i) names += (i > 0 ? ", " : "") + quoted_name(scene, loop[i]);
        throw std::invalid_argument("these would each have to be placed before the other: " + names +
                                    "; remove a relation (set_relations 'remove') or a parent first");
    }
    std::erase_if(order, [&](ObjectId id) { return scene.find(id)->relations.empty(); });
    if (order.empty()) return;

    std::unordered_set<ObjectId> changed = changed_objects(scene, before);
    // What lost a part it may have stood on is set down anew.
    for (const Object& was : before.objects()) {
        if (was.parent == 0 || scene.find(was.id) != nullptr) continue;
        for (const Object* o = scene.find(was.parent); o != nullptr && changed.insert(o->id).second;) o = scene.find(o->parent);
    }
    const auto touched = [&](ObjectId id) {
        const Object& o = *scene.find(id);
        return changed.count(id) != 0 || std::any_of(o.relations.begin(), o.relations.end(), [&](const Relation& r) {
                   bool any = false;
                   r.each_target([&](ObjectId target) { any = any || changed.count(target) != 0; });
                   return any;
               });
    };
    if (std::none_of(order.begin(), order.end(), touched)) return;  // most changes: nothing to copy or solve
    const Scene start = scene;  // as the command left it
    Scene last = before;        // what the current pass compares with
    std::unordered_set<ObjectId> told;
    for (int pass = 0; pass < kMaxPasses && !changed.empty(); ++pass) {
        Supports supports;
        std::unordered_set<ObjectId> solved;  // moved in this pass, with what is attached to them
        for (const ObjectId id : order) {
            Object& o = *scene.find(id);
            // A tool that sets relations has placed the object itself: only what moves after that counts.
            const Object* was = before.find(id);
            const bool set_now = pass == 0 && (was == nullptr || was->relations != start.find(id)->relations || was->nudge != o.nudge);
            const std::unordered_set<ObjectId>& dirt = set_now ? solved : changed;
            bool dirty = dirt.count(id) != 0;
            for (const Relation& r : o.relations) r.each_target([&](ObjectId target) { dirty = dirty || dirt.count(target) != 0; });
            if (!dirty) continue;
            Relation* settled = nullptr;
            for (Relation& r : o.relations) settled = r.kind == Kind::Settle ? &r : settled;
            if (settled != nullptr) {  // settle_piles lets it fall again; here only what was done to it by hand
                if (pass > 0 || set_now || was == nullptr) continue;
                bool turned = false;
                if (o.parent != was->parent || !(o.transform == was->transform)) release_moved(scene, before, o, *was, true, turned, report.notes);
                else if (!same_matrix(scene.world_matrix(o), before.world_matrix(*was))) move_start(*settled, scene.world_matrix(o) * glm::inverse(before.world_matrix(*was)));
                continue;
            }

            const Relation* scattered = rooted_relation(o);
            if ((scattered != nullptr || relation_of(o, Kind::Frames) != nullptr) && (o.animation.has_path() || !o.animation.location.empty())) continue;  // its keys decide where it is
            const ObjectId ground = scattered != nullptr ? scattered->target : 0;
            bool put = false;  // moved by hand, or with its group
            const Scene& reference = set_now ? start : last;
            bool carry = pass == 0, turned = false;
            if (pass == 0 && !set_now) {
                const bool reparented = o.parent != was->parent;
                const bool by_hand = reparented || o.transform.translation != was->transform.translation || o.transform.rotation != was->transform.rotation ||
                                     o.transform.scale != was->transform.scale;
                const bool with_parent = !reparented && o.parent != 0 && !same_matrix(scene.parent_matrix(o), before.parent_matrix(*was));
                carry = !by_hand && !with_parent;
                put = by_hand || with_parent;
                if (put) release_moved(scene, before, o, *was, by_hand, turned, report.notes);
                if (o.relations.empty()) continue;
            }
            const Transform transform = o.transform;
            const std::vector<Relation> relations = o.relations;
            const glm::mat4 world = scene.world_matrix(o);
            try {
                place(scene, id, &reference, carry, turned, supports);
            } catch (const NoGround&) {
                o.transform = transform;
                o.relations = relations;
                if (put) {
                    std::erase_if(o.relations, [](const Relation& r) { return r.rooted; });
                    report.notes.push_back("'" + o.name + "' was moved off " + quoted_name(scene, ground) + ": it is no longer kept on it");
                } else {
                    ++off[ground];
                }
                continue;
            } catch (const std::exception& e) {
                o.transform = transform;
                o.relations = relations;
                std::string text = "'" + o.name + "' could not be kept " + words(scene, o.relations.front()) + ": " + e.what() + "; it stays where it was";
                if (std::find(report.warnings.begin(), report.warnings.end(), text) == report.warnings.end()) report.warnings.push_back(std::move(text));
                continue;
            }
            if (same_matrix(world, scene.world_matrix(o))) {
                o.transform = transform;  // not even rounding
                continue;
            }
            supports.moved(scene, id);
            mark_changed(scene, id, solved, supports);
            mark_changed(scene, id, changed, supports);
            if (!told.insert(id).second) continue;
            if (ground != 0 && o.parent != 0) ++followed[o.parent];
            else report.followed.push_back(o.name);
        }
        if (solved.empty()) break;
        // Moving them may have changed shapes cut by or fitted to them, which others stand on in turn.
        last = scene;
        ops::evaluate_modifiers(scene);
        changed = changed_objects(scene, last);
        if (pass + 1 == kMaxPasses && !changed.empty()) report.warnings.push_back("some objects keep moving each other through their modifiers; check where they stand");
    }
    for (const auto& [id, count] : followed) report.followed.push_back(copies(count) + " in " + quoted_name(scene, id));
    for (const auto& [id, count] : off) {
        report.warnings.push_back(copies(count) + (count == 1 ? " has" : " have") + " nothing of " + quoted_name(scene, id) +
                                  " under them any more and stay where they were: delete them, or scatter again");
    }
}

// ---- Things that fell and settled ----

struct Fallen {
    ObjectId id = 0;
    Bounds region;  // where it fell from and where it lies
    bool dirty = false;    // it changed itself
    bool fresh = false;    // it has not fallen yet
    bool carried = false;  // it came along with its parent
    std::size_t pile = 0;
};

bool meet(const Bounds& a, const Bounds& b, float room) {
    return !a.empty && !b.empty && glm::all(glm::lessThanEqual(a.min - room, b.max)) && glm::all(glm::greaterThanEqual(a.max + room, b.min));
}

// Where an object with this relation stands before it falls.
glm::mat4 start_matrix(const Scene& scene, const Object& o, const Relation& r) {
    const glm::mat4 now = scene.world_matrix(o);
    const glm::mat3 turn = glm::mat3_cast(r.start_turn) * glm::transpose(rotation_of(now));
    return glm::translate(glm::mat4(1.0f), r.start) * glm::mat4(turn) * glm::translate(glm::mat4(1.0f), -glm::vec3(now[3])) * now;
}

// Notes what a pile that has come to rest lies in or on: what most of it is above.
void note_base(Scene& scene, const std::vector<ObjectId>& pile) {
    std::unordered_set<ObjectId> own;
    for (const Object& o : scene.objects()) {
        if (relation_of(o, Kind::Settle) == nullptr) continue;
        for (const ObjectId part : ops::with_descendants(scene, o.id)) own.insert(part);
    }
    const ops::SceneGeometry under(scene, [&](const Object& o) { return own.count(o.id) == 0; });
    std::map<ObjectId, int> votes;
    for (const ObjectId id : pile) {
        const auto hit = under.cast(own_bounds(scene, *scene.find(id)).center(), kDown, 1e6f, true);
        const Object* on = hit ? scene.find(hit->object) : nullptr;
        while (on != nullptr && !on->recipe_part.empty() && scene.find(on->parent) != nullptr) on = scene.find(on->parent);
        ++votes[on != nullptr ? on->id : 0];
    }
    const auto most = std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    for (const ObjectId id : pile) {
        for (Relation& r : scene.find(id)->relations) {
            if (r.kind != Kind::Settle) continue;
            r.fallen = true;
            r.target = most->first != 0 && !depends_on(scene, most->first, id) ? most->first : 0;
        }
    }
}

// Lets piles whose surroundings or members changed since `before` fall again from where they started.
// Those that only came along with what they lie in stay as they lay. Returns whether anything moved.
bool settle_piles(Scene& scene, const Scene& before, SolveReport& report) {
    std::vector<Fallen> bodies;
    std::unordered_set<ObjectId> falling;
    for (const Object& o : scene.objects()) {
        const Relation* r = relation_of(o, Kind::Settle);
        if (r == nullptr || !o.visible || o.animation.has_path() || !o.animation.location.empty()) continue;
        Fallen body;
        body.id = o.id;
        const Bounds own = own_bounds(scene, o);
        body.region = own;
        const glm::mat4 back = start_matrix(scene, o, *r) * glm::inverse(scene.world_matrix(o));
        for (int k = 0; k < 8; ++k) {
            body.region.expand(glm::vec3(back * glm::vec4((k & 1) ? own.max.x : own.min.x, (k & 2) ? own.max.y : own.min.y, (k & 4) ? own.max.z : own.min.z, 1.0f)));
        }
        const Object* was = before.find(o.id);
        body.fresh = !r->fallen;
        body.dirty = body.fresh || was == nullptr || was->transform.scale != o.transform.scale || !was->visible;
        body.carried = !body.fresh && was != nullptr && !same_matrix(scene.world_matrix(o), before.world_matrix(*was));
        for (const ObjectId part : ops::with_descendants(scene, o.id)) {
            falling.insert(part);
            const Object* then = before.find(part);
            body.dirty = body.dirty || then == nullptr || then->shown_mesh() != scene.find(part)->shown_mesh();
        }
        bodies.push_back(body);
    }
    if (bodies.empty()) return false;

    // Those that can meet on the way fall together.
    for (std::size_t i = 0; i < bodies.size(); ++i) bodies[i].pile = i;
    const auto root_of = [&](std::size_t i) {
        while (bodies[i].pile != i) i = bodies[i].pile;
        return i;
    };
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            if (meet(bodies[i].region, bodies[j].region, 0.02f)) bodies[root_of(j)].pile = root_of(i);
        }
    }
    std::map<std::size_t, std::vector<std::size_t>> piles;
    for (std::size_t i = 0; i < bodies.size(); ++i) piles[root_of(i)].push_back(i);

    // What else changed: its box before and now.
    struct Other {
        const Object* now = nullptr;
        const Object* was = nullptr;
        Bounds before, after;
    };
    std::vector<Other> others;
    const std::vector<glm::mat4> worlds = scene.world_matrices();
    const auto solid = [](const Object* o) { return o != nullptr && o->visible && o->type == ObjectType::Mesh && o->shown_mesh(); };
    for (std::size_t i = 0; i < scene.objects().size(); ++i) {
        const Object& o = scene.objects()[i];
        const Object* was = before.find(o.id);
        if (falling.count(o.id) != 0 || (!solid(&o) && !solid(was))) continue;
        if (was != nullptr && was->shown_mesh() == o.shown_mesh() && was->visible == o.visible && same_matrix(worlds[i], before.world_matrix(*was))) continue;
        Other other{&o, was, {}, {}};
        if (solid(was)) other.before = before.world_bounds(*was);
        if (solid(&o)) other.after = scene.world_bounds(o);
        others.push_back(other);
    }
    for (const Object& was : before.objects()) {
        if (scene.find(was.id) == nullptr && solid(&was)) others.push_back({nullptr, &was, before.world_bounds(was), {}});
    }

    bool any = false;
    for (const auto& [unused, members] : piles) {
        bool dirty = false, disturbed = false, carried = true, any_carried = false;
        ObjectId base = relation_of(*scene.find(bodies[members.front()].id), Kind::Settle)->target;
        for (const std::size_t i : members) {
            dirty = dirty || bodies[i].dirty;
            carried = carried && bodies[i].carried;
            any_carried = any_carried || bodies[i].carried;
            if (relation_of(*scene.find(bodies[i].id), Kind::Settle)->target != base) base = 0;
        }
        const bool same_base = base != 0 && scene.find(base) != nullptr && before.find(base) != nullptr;
        const std::optional<glm::mat4> level = same_base ? level_motion(scene, before, base) : std::nullopt;
        bool together = level.has_value();
        for (const Other& other : others) {
            const bool near = std::any_of(members.begin(), members.end(), [&](std::size_t i) { return meet(bodies[i].region, other.before, 0.02f) || meet(bodies[i].region, other.after, 0.02f); });
            if (!near) continue;
            disturbed = true;
            // Moved along with what they lie in (the table under the bowl), nothing among them changes.
            together = together && other.now != nullptr && other.was != nullptr && other.now->shown_mesh() == other.was->shown_mesh() && other.now->visible == other.was->visible;
            if (!together) continue;
            const glm::mat4 expected = *level * before.world_matrix(*other.was), is = scene.world_matrix(*other.now);
            for (int c = 0; c < 4; ++c) together = together && glm::length(glm::vec3(expected[c] - is[c])) < 1e-4f * (1.0f + glm::length(glm::vec3(is[c])));
        }
        if (!dirty && !disturbed && !any_carried) continue;
        if (!dirty && carried && (together || !disturbed)) continue;  // already where they belong
        std::vector<std::pair<Transform, std::vector<Relation>>> kept;
        for (const std::size_t i : members) kept.emplace_back(scene.find(bodies[i].id)->transform, scene.find(bodies[i].id)->relations);
        const auto settle_of = [&](Object& o) -> Relation& { return *std::find_if(o.relations.begin(), o.relations.end(), [](const Relation& r) { return r.kind == Kind::Settle; }); };
        if (!dirty && together && !any_carried) {
            for (const std::size_t i : members) {
                Object& o = *scene.find(bodies[i].id);
                set_world_matrix(scene, o, *level * scene.world_matrix(o));
                move_start(settle_of(o), *level);
                report.followed.push_back(o.name);
            }
            any = true;
            continue;
        }
        // It moved or was remade: they fall from as far above it as before.
        glm::mat4 along(1.0f);
        if (same_base) {
            const glm::mat4 m0 = before.world_matrix(*before.find(base)), m1 = scene.world_matrix(*scene.find(base));
            if (level) {
                along = *level;
            } else if (same_matrix(m0, m1)) {
                along = glm::translate(along, {0.0f, 0.0f, own_bounds(scene, *scene.find(base)).max.z - own_bounds(before, *before.find(base)).max.z});
            } else {
                along = glm::translate(glm::mat4(1.0f), glm::vec3(m1[3])) * glm::mat4(rotation_of(m1) * glm::transpose(rotation_of(m0))) * glm::translate(glm::mat4(1.0f), -glm::vec3(m0[3]));
            }
        }
        json names = json::array();
        for (const std::size_t i : members) {
            Object& o = *scene.find(bodies[i].id);
            // One told to fall just now does from where it is, above the thing as it now is.
            if (!bodies[i].fresh && !bodies[i].carried) move_start(settle_of(o), along);
            set_world_matrix(scene, o, start_matrix(scene, o, settle_of(o)));
            names.push_back(o.name);
        }
        json data;
        try {
            data = drop_objects(scene, {{"names", names}}).data;
        } catch (const std::exception& e) {
            for (std::size_t k = 0; k < members.size(); ++k) {
                Object& o = *scene.find(bodies[members[k]].id);
                o.transform = kept[k].first;
                o.relations = kept[k].second;
                settle_of(o).fallen = true;  // not tried again at every change
            }
            report.warnings.push_back("'" + scene.find(bodies[members.front()].id)->name + "' and what fell with it could not fall again: " + e.what() + "; they stay where they were");
            continue;
        }
        for (const json& w : data.value("warnings", json::array())) report.warnings.push_back(w.get<std::string>());
        std::vector<ObjectId> ids;
        for (std::size_t k = 0; k < members.size(); ++k) {
            const Object& o = *scene.find(bodies[members[k]].id);
            ids.push_back(o.id);
            if (glm::distance(o.transform.translation, kept[k].first.translation) > kMoved) report.followed.push_back(o.name);
        }
        note_base(scene, ids);
        any = true;
    }
    return any;
}

}  // namespace

std::optional<glm::mat4> settle_start(const Scene& scene, const Object& object) {
    const Relation* r = relation_of(object, Kind::Settle);
    if (r == nullptr) return std::nullopt;
    return start_matrix(scene, object, *r);
}

void keep_settled(Scene& scene, const std::vector<std::pair<ObjectId, glm::mat4>>& starts) {
    std::vector<ObjectId> ids;
    for (const auto& [id, from] : starts) {
        Object& o = *scene.find(id);
        o.relations.clear();
        o.nudge = glm::vec3(0.0f);
        Relation r;
        r.kind = Kind::Settle;
        r.start = glm::vec3(from[3]);
        r.start_turn = glm::normalize(glm::quat_cast(rotation_of(from)));
        o.relations.push_back(r);
        ids.push_back(id);
    }
    if (!ids.empty()) note_base(scene, ids);
}

SolveReport solve_relations(Scene& scene, const Scene& before) {
    SolveReport report;
    solve_placements(scene, before, report);
    if (std::any_of(scene.objects().begin(), scene.objects().end(), [](const Object& o) { return relation_of(o, Kind::Settle) != nullptr; })) {
        const Scene placed = scene;
        if (settle_piles(scene, before, report)) {
            ops::evaluate_modifiers(scene);
            // What stands by them or frames them, as they now lie. They themselves were not moved by hand.
            Scene reference = placed;
            for (Object& o : reference.objects_for_update()) {
                const Object* now = scene.find(o.id);
                if (now == nullptr || relation_of(*now, Kind::Settle) == nullptr) continue;
                o.relations.clear();  // as if only now told to settle, which leaves them alone
            }
            solve_placements(scene, reference, report);
        }
    }
    std::vector<std::string> once;
    for (std::string& name : report.followed) {
        if (std::find(once.begin(), once.end(), name) == once.end()) once.push_back(std::move(name));
    }
    report.followed = std::move(once);
    return report;
}

bool keep_relation(Scene& scene, ObjectId object, const Relation& relation, json& notes) {
    std::vector<ObjectId> targets;
    relation.each_target([&](ObjectId id) { targets.push_back(id); });
    for (const ObjectId id : targets) {
        if (id != 0 && depends_on(scene, id, object)) {
            notes.push_back("'" + scene.find(object)->name + "' is not kept " + words(scene, relation) + ", because " + quoted_name(scene, id) +
                            " is itself placed by or attached to it");
            return false;
        }
    }
    Object& o = *scene.find(object);
    std::erase_if(o.relations, [&](const Relation& r) {
        if ((r.owns() & relation.owns()) == 0) return false;
        const bool same = r.kind == relation.kind || (r.kind == Kind::On && relation.kind == Kind::Inside) || (r.kind == Kind::Inside && relation.kind == Kind::On);
        if (!same) notes.push_back("'" + o.name + "' is no longer kept " + words(scene, r));
        return true;
    });
    for (Relation& r : o.relations) {
        if (r.kind == Kind::Beside && r.axis < 2 && (relation.owns() & (1u << (1 - r.axis))) != 0) r.centered = false;
    }
    o.relations.push_back(relation);
    o.nudge = glm::vec3(0.0f);
    return true;
}

namespace {
struct Side {
    const char* name;
    float degrees;
};
constexpr Side kSides[] = {{"front", -90.0f}, {"back", 90.0f}, {"left", 180.0f}, {"right", 0.0f}};
}  // namespace

json relations_to_json(const Scene& scene, const Object& object) {
    if (object.relations.empty()) return nullptr;
    json out = json::object();
    const auto name = [&](ObjectId id) { return id == 0 ? std::string("ground") : scene.find(id) != nullptr ? scene.find(id)->name : std::string(); };
    const auto side = [](const Relation& r) { return std::string(r.positive ? "+" : "-") + "xyz"[r.axis]; };
    for (const Relation& r : object.relations) {
        switch (r.kind) {
            case Kind::On:
            case Kind::Inside:
                if (r.rooted) {
                    out["rooted"] = name(r.target);
                    if (r.tilt) out["rooted"] = {{"object", name(r.target)}, {"up", to_json(up_of(r))}};
                    break;
                }
                out[name_of(r.kind)] = name(r.target);
                if (r.kind == Kind::Inside) out["at"] = {rounded(r.spot.x), rounded(r.spot.y), rounded(r.spot.z)};
                else if (r.at == At::Spot) out["at"] = {rounded(r.spot.x), rounded(r.spot.y)};
                else if (r.at == At::Edge) out["at"] = side(r);
                if (r.tilt) out["tilt"] = true;
                if (r.gap != 0.0f) out["gap"] = rounded(r.gap);
                break;
            case Kind::Against:
            case Kind::Beside: {
                json entry = {{"object", name(r.target)}, {"side", side(r)}};
                if (r.gap != 0.0f) entry["gap"] = rounded(r.gap);
                if (r.kind == Kind::Beside && r.axis < 2) entry["centered"] = r.centered;
                json& slot = out[name_of(r.kind)];
                if (slot.is_null()) slot = std::move(entry);
                else if (slot.is_array()) slot.push_back(std::move(entry));
                else slot = json::array({slot, std::move(entry)});
                break;
            }
            case Kind::Between:
                out["between"] = {name(r.target), name(r.second)};
                out["t"] = rounded(r.t);
                break;
            case Kind::Align: {
                std::string axes;
                for (int a = 0; a < 3; ++a) {
                    if ((r.axes & (1u << a)) != 0) axes += "xyz"[a];
                }
                json entry = {{"object", name(r.target)}, {"axes", axes}, {"side", r.side < 0 ? "min" : r.side > 0 ? "max" : "center"}};
                out["aligned"].push_back(std::move(entry));  // by align_objects
                break;
            }
            case Kind::Facing: out["facing"] = name(r.target); break;
            case Kind::Frames: {
                json names = json::array();
                r.each_target([&](ObjectId id) { names.push_back(name(id)); });
                out["frames"] = std::move(names);
                const float turn = glm::radians(r.view.x);
                json from = {rounded(std::cos(turn)), rounded(std::sin(turn))};
                for (const Side& s : kSides) {
                    if (std::abs(std::remainder(r.view.x - s.degrees, 360.0f)) < 0.01f) from = s.name;
                }
                out["from"] = std::move(from);
                out["elevation"] = rounded(r.view.y);
                out["margin"] = rounded(r.view.z);
                break;
            }
            case Kind::Settle: out["settle"] = true; break;
        }
    }
    if (object.nudge != glm::vec3(0.0f)) out["nudge"] = to_json(object.nudge);
    return out;
}

namespace {

// ---- set_relations ----

ObjectId read_target(const Scene& scene, const json& value, const char* key, bool ground = false) {
    if (!value.is_string()) throw std::invalid_argument(std::string("'") + key + "' must name an object");
    const std::string name = value.get<std::string>();
    if (ground && name == "ground" && scene.find_by_name(name) == nullptr) return 0;
    const Object* o = scene.find_by_name(name);
    if (o == nullptr) throw std::invalid_argument(std::string("'") + key + "': there is no object named '" + name + "'");
    if (!o->visible) throw std::invalid_argument(std::string("'") + key + "': '" + name + "' is hidden");
    return o->id;
}

void read_side(const json& value, Relation& r) {
    static const std::array<std::string, 4> sides = {"+x", "-x", "+y", "-y"};
    const std::string text = value.is_string() ? value.get<std::string>() : std::string();
    const auto it = std::find(sides.begin(), sides.end(), text);
    if (it == sides.end()) throw std::invalid_argument("a side must be \"+x\", \"-x\", \"+y\" or \"-y\"");
    r.axis = static_cast<std::uint8_t>((it - sides.begin()) / 2);
    r.positive = text[0] == '+';
}

float read_gap(const json& from) {
    const float gap = optional_number(from, "gap").value_or(0.0f);
    if (std::abs(gap) > 1000.0f) throw std::invalid_argument("'gap' must be between -1000 and 1000");
    return gap;
}

// The side of the target the object is on now.
void nearest_side(const Scene& scene, const Object& object, Relation& r) {
    const Bounds own = own_bounds(scene, object), target = target_bounds(scene, r.target, object.id, false);
    const glm::vec3 apart = own.center() - target.center(), room = 0.5f * (own.size() + target.size()) + 1e-4f;
    r.axis = std::abs(apart.y) / room.y > std::abs(apart.x) / room.x ? 1 : 0;
    r.positive = apart[r.axis] >= 0.0f;
}

std::vector<Relation> read_sided(const Scene& scene, const Object& object, const json& value, Kind kind) {
    const char* key = name_of(kind);
    const json list = value.is_array() ? value : json::array({value});
    if (list.empty() || list.size() > 2) throw std::invalid_argument(std::string("'") + key + "' takes one object, or a list of two on different axes");
    std::vector<Relation> out;
    for (const json& entry : list) {
        Relation r;
        r.kind = kind;
        r.centered = kind == Kind::Beside;
        if (entry.is_object()) {
            for (const auto& [name, unused] : entry.items()) {
                if (name != "object" && name != "side" && name != "gap" && (name != "centered" || kind != Kind::Beside)) {
                    throw std::invalid_argument(std::string("'") + key + "': unknown key '" + name + "' (expected object, side, gap" +
                                                (kind == Kind::Beside ? ", centered)" : ")"));
                }
            }
            if (!entry.contains("object")) throw std::invalid_argument(std::string("'") + key + "' needs an 'object'");
            r.target = read_target(scene, entry.at("object"), key);
            r.gap = read_gap(entry);
            if (entry.contains("centered")) {
                if (!entry.at("centered").is_boolean()) throw std::invalid_argument("'centered' must be true or false");
                r.centered = entry.at("centered").get<bool>();
            }
        } else {
            r.target = read_target(scene, entry, key);
        }
        if (entry.is_object() && entry.contains("side")) read_side(entry.at("side"), r);
        else nearest_side(scene, object, r);
        out.push_back(r);
    }
    return out;
}

void read_spot(const json& at, Relation& r) {
    if (at.is_string() && r.kind == Kind::On) {
        read_side(at, r);
        r.at = At::Edge;
        return;
    }
    const std::size_t wanted = r.kind == Kind::Inside ? 3 : 2;
    if (!at.is_array() || at.size() < 2 || at.size() > wanted) {
        throw std::invalid_argument(r.kind == Kind::Inside ? "'at' must be [x, y] or [x, y, z] fractions of the box, 0 to 1"
                                                           : "'at' must be [x, y] fractions of its top, 0 to 1, or an edge such as \"+y\"");
    }
    for (std::size_t i = 0; i < at.size(); ++i) {
        if (!at[i].is_number() || !(at[i].get<float>() >= 0.0f && at[i].get<float>() <= 1.0f)) throw std::invalid_argument("'at' fractions must be between 0 and 1");
        r.spot[static_cast<int>(i)] = at[i].get<float>();
    }
    r.at = At::Spot;
}

}  // namespace

Relation read_rooted(const Scene& scene, const json& value) {
    Relation r;
    r.rooted = true;
    if (!value.is_object()) {
        r.target = read_target(scene, value, "rooted");
        return r;
    }
    if (!value.contains("object") || value.size() != (value.contains("up") ? 2u : 1u)) throw std::invalid_argument("'rooted' must be a name or {\"object\", \"up\"}");
    r.target = read_target(scene, value.at("object"), "rooted");
    if (const auto up = optional_vec3(value, "up")) {
        const float length = glm::length(*up);
        if (!(length > 1e-3f) || !std::isfinite(length)) throw std::invalid_argument("'up' must point somewhere");
        r.tilt = true;
        r.turn = glm::normalize(glm::quat_cast(glm::mat3(rotation_between(kUp, *up / length))));
    }
    return r;
}

namespace {

// 'frames' with 'from', 'elevation' and 'margin'; those not given stay as they were, or as the camera stands.
Relation read_frames(const Scene& scene, const Object& camera, const json& args) {
    if (camera.type != ObjectType::Camera) throw std::invalid_argument("'frames' is for cameras, and '" + camera.name + "' is none");
    const Relation* had = relation_of(camera, Kind::Frames);
    if (had == nullptr && !args.contains("frames")) throw std::invalid_argument("'from', 'elevation' and 'margin' go with 'frames'");
    Relation r;
    if (had != nullptr) r = *had;
    r.kind = Kind::Frames;
    if (args.contains("frames")) {
        const json list = args.at("frames").is_array() ? args.at("frames") : json::array({args.at("frames")});
        if (list.empty() || list.size() > 1000) throw std::invalid_argument("'frames' must name 1 to 1000 objects");
        r.others.clear();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const ObjectId id = read_target(scene, list[i], "frames");
            if (i == 0) r.target = id;
            else if (id != r.target && std::find(r.others.begin(), r.others.end(), id) == r.others.end()) r.others.push_back(id);
        }
    }
    if (had == nullptr) {  // seen as from where it is
        Bounds all;
        r.each_target([&](ObjectId id) { all.expand(own_bounds(scene, *scene.find(id))); });
        const glm::vec3 from = world_location(scene, camera) - all.center();
        const float across = glm::length(glm::vec2(from));
        r.view = {across > 1e-3f ? glm::degrees(std::atan2(from.y, from.x)) : -60.0f, 0.0f, 0.08f};
        const float up = glm::degrees(std::atan2(from.z, std::max(across, 1e-3f)));
        r.view.y = up < 2.0f ? 15.0f : std::min(up, 85.0f);
    }
    if (args.contains("from")) {
        const json& from = args.at("from");
        bool known = false;
        for (const Side& s : kSides) {
            if (from != json(s.name)) continue;
            r.view.x = s.degrees;
            known = true;
        }
        if (!known) {
            if (!from.is_array() || from.size() != 2 || !from[0].is_number() || !from[1].is_number() || !(std::hypot(from[0].get<float>(), from[1].get<float>()) > 1e-4f)) {
                throw std::invalid_argument("'from' must be front, back, left, right or a direction [x, y] from the objects to the camera");
            }
            r.view.x = glm::degrees(std::atan2(from[1].get<float>(), from[0].get<float>()));
        }
    }
    if (const auto elevation = optional_number(args, "elevation")) {
        if (!(std::abs(*elevation) <= 89.0f)) throw std::invalid_argument("'elevation' must be between -89 and 89 degrees");
        r.view.y = *elevation;
    }
    if (const auto margin = optional_number(args, "margin")) {
        if (!(*margin >= 0.0f && *margin <= 0.45f)) throw std::invalid_argument("'margin' must be between 0 and 0.45, a share of the picture");
        r.view.z = *margin;
    }
    return r;
}

CommandResult set_relations(Scene& scene, const json& args) {
    const std::vector<std::string> names = required_names(args, "names");
    ops::evaluate_modifiers(scene);
    const Scene was = scene;
    const bool rests = args.contains("on") || args.contains("inside");
    if (args.contains("on") && args.contains("inside")) throw std::invalid_argument("give 'on' or 'inside', not both");
    std::vector<ObjectId> ids;
    json notes = json::array();
    std::unordered_set<ObjectId> from_above;
    for (const std::string& name : names) {
        Object& o = require_object(scene, name);
        if (!o.visible) throw std::invalid_argument("'" + name + "' is hidden");
        ids.push_back(o.id);
        std::vector<Relation> added;
        if (rests) {
            Relation r;
            r.kind = args.contains("on") ? Kind::On : Kind::Inside;
            r.target = args.contains("on") ? read_target(scene, args.at("on"), "on", true) : read_target(scene, args.at("inside"), "inside");
            r.gap = read_gap(args);
            if (own_bounds(scene, o).size() == glm::vec3(0.0f) && (r.kind == Kind::Inside || r.gap <= 0.0f)) {
                throw std::invalid_argument("'" + name + "' has no shape to rest with: give 'on' with 'gap', its height above it");
            }
            if (args.contains("at")) {
                if (r.target == 0) throw std::invalid_argument("'at' needs an object to be on, not the ground");
                read_spot(args.at("at"), r);
            }
            if (args.contains("tilt")) {
                if (!args.at("tilt").is_boolean()) throw std::invalid_argument("'tilt' must be true or false");
                r.tilt = args.at("tilt").get<bool>() && r.kind == Kind::On && r.target != 0;
            }
            added.push_back(r);
            from_above.insert(o.id);
        } else {
            Relation* rest = nullptr;
            for (Relation& r : o.relations) {
                if (r.kind == Kind::On || r.kind == Kind::Inside) rest = &r;
            }
            for (const char* key : {"at", "tilt", "gap"}) {
                if (args.contains(key) && rest == nullptr) throw std::invalid_argument(std::string("'") + key + "' goes with 'on' or 'inside', and '" + name + "' has neither");
            }
            if (rest != nullptr) {
                if (args.contains("at") || args.contains("gap") || args.contains("tilt")) rest->rooted = false;  // set down like anything else
                if (args.contains("at")) {
                    if (rest->target == 0) throw std::invalid_argument("'at' needs an object to be on, not the ground");
                    read_spot(args.at("at"), *rest);
                }
                if (args.contains("gap")) rest->gap = read_gap(args);
                if (args.contains("tilt")) {
                    if (!args.at("tilt").is_boolean()) throw std::invalid_argument("'tilt' must be true or false");
                    if (rest->tilt) turn_about_origin(scene, o, glm::mat4_cast(glm::conjugate(rest->turn)));
                    rest->turn = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
                    rest->tilt = args.at("tilt").get<bool>() && rest->kind == Kind::On && rest->target != 0;
                }
            }
        }
        for (const Kind kind : {Kind::Against, Kind::Beside}) {
            if (!args.contains(name_of(kind))) continue;
            for (const Relation& r : read_sided(scene, o, args.at(name_of(kind)), kind)) added.push_back(r);
        }
        if (args.contains("between")) {
            const json& pair = args.at("between");
            if (!pair.is_array() || pair.size() != 2) throw std::invalid_argument("'between' must list two objects");
            Relation r;
            r.kind = Kind::Between;
            r.target = read_target(scene, pair[0], "between");
            r.second = read_target(scene, pair[1], "between");
            r.t = optional_number(args, "t").value_or(0.5f);
            if (!(r.t >= 0.0f && r.t <= 1.0f)) throw std::invalid_argument("'t' must be between 0 and 1");
            added.push_back(r);
        } else if (args.contains("t")) {
            throw std::invalid_argument("'t' goes with 'between'");
        }
        if (args.contains("facing")) {
            Relation r;
            r.kind = Kind::Facing;
            r.target = read_target(scene, args.at("facing"), "facing");
            added.push_back(r);
        }
        if (args.contains("frames") || args.contains("from") || args.contains("elevation") || args.contains("margin")) added.push_back(read_frames(scene, o, args));
        if (args.contains("settle")) {
            if (!args.at("settle").is_boolean()) throw std::invalid_argument("'settle' must be true or false");
            std::erase_if(o.relations, [](const Relation& r) { return r.kind == Kind::Settle; });
            if (args.at("settle").get<bool>()) {
                if (own_bounds(scene, o).size() == glm::vec3(0.0f)) throw std::invalid_argument("'" + name + "' has no shape to fall with");
                Relation r;
                r.kind = Kind::Settle;
                const glm::mat4 world = scene.world_matrix(o);
                r.start = glm::vec3(world[3]);
                r.start_turn = glm::normalize(glm::quat_cast(rotation_of(world)));
                added.push_back(r);
            }
        }
        // Removed ones first, then those given again replace the ones of their kind.
        if (args.contains("remove")) {
            const json list = args.at("remove").is_array() ? args.at("remove") : json::array({args.at("remove")});
            for (const json& entry : list) {
                const std::string what = entry.is_string() ? entry.get<std::string>() : std::string();
                const std::size_t count = std::erase_if(o.relations, [&](const Relation& r) {
                    return what == "all" || what == key_of(r.kind);
                });
                if (count == 0 && what != "all") throw std::invalid_argument("'" + name + "' has no relation '" + what + "' to remove");
            }
        }
        for (const Relation& r : added) {
            std::erase_if(o.relations, [&](const Relation& old) {
                return old.kind == r.kind || r.whole() || old.whole() || (rests && (old.kind == Kind::On || old.kind == Kind::Inside));
            });
        }
        for (const Relation& r : added) {
            for (const Relation& other : o.relations) {
                if (const unsigned both = r.owns() & other.owns(); both != 0) {
                    std::string axes;
                    for (int a = 0; a < 3; ++a) {
                        if ((both & (1u << a)) != 0) axes += std::string(axes.empty() ? "" : ", ") + "xyz"[a];
                    }
                    throw std::invalid_argument("'" + name + "' cannot be both " + words(scene, other) + " and " + words(scene, r) + ": both decide its " +
                                                (axes.empty() ? "direction" : axes) + " (use 'remove' to give one up, or another side)");
                }
            }
            std::vector<ObjectId> targets;
            r.each_target([&](ObjectId id) { targets.push_back(id); });
            for (const ObjectId id : targets) {
                if (id != 0 && depends_on(scene, id, o.id)) {
                    throw std::invalid_argument("'" + name + "' cannot be " + words(scene, r) + ": " +
                                                (id == o.id ? "that is the object itself" : quoted_name(scene, id) + " is itself placed by or attached to '" + name + "'"));
                }
            }
            o.relations.push_back(r);
        }
        if (const auto nudge = optional_vec3(args, "nudge")) {
            if (o.relations.empty()) throw std::invalid_argument("'nudge' needs a relation to be off from; use set_transform");
            if (relation_of(o, Kind::Settle) != nullptr) throw std::invalid_argument("'nudge' does not go with 'settle': move what it falls from");
            move_world(scene, o, *nudge - o.nudge);
            o.nudge = *nudge;
        }
        if (o.relations.empty()) o.nudge = glm::vec3(0.0f);
        if (o.animation.has_path() || !o.animation.location.empty()) {
            notes.push_back("'" + name + "' has location keys or a path, which decide where it is while the animation plays");
        }
    }
    std::vector<ObjectId> loop;
    json placed = json::array();
    for (const ObjectId id : dependency_order(scene, loop)) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) continue;
        Object& o = *scene.find(id);
        if (!o.relations.empty()) {
            try {
                Supports supports;
                place(scene, id, from_above.count(id) != 0 ? nullptr : &was, false, false, supports);
            } catch (const std::exception& e) {
                throw std::invalid_argument("'" + o.name + "' cannot be placed: " + e.what());
            }
            ops::evaluate_modifiers(scene);
        }
        json entry = {{"name", o.name}, {"location", to_json(world_location(scene, o))}};
        if (!o.relations.empty()) entry["relations"] = relations_to_json(scene, o);
        placed.push_back(std::move(entry));
    }
    json result = {{"placed", placed}};
    if (!notes.empty()) result["warnings"] = notes;
    return CommandResult::success(result);
}

}  // namespace

void register_relation_commands(CommandProcessor& processor) {
    CommandSpec c;
    c.name = "set_relations";
    c.description =
        "Say where objects stand relative to others, instead of giving coordinates, and keep it true: a vase on a "
        "table, a sofa against a wall, a lamp beside the sofa, a chair facing the desk. When the other object "
        "moves, turns or changes size, they follow. Give several at once as long as each decides something else: "
        "'on' the height (with 'at' also where on it), 'against' and 'beside' one horizontal axis, 'between' x and y, 'facing' "
        "the turn about Z; the rest stays as it is. Given ones replace those of the same kind. place_on, "
        "align_objects with 'to' and distribute_objects with 'gap' set relations too. set_transform on something a relation decides ends "
        "that relation; get_scene with 'names' shows them. Over time, in animations, use set_parent instead.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Objects to place; each gets the same relations."},
            "on": {"type": "string", "description": "Rest on top of this object, or \"ground\" for z = 0. Beside it, they are first moved over its middle."},
            "at": {"description": "Where on it: [x, y] as fractions of its top ([0.5, 0.5] the middle, [0, 0] its left front corner), or \"+x\", \"-x\", \"+y\", \"-y\" flush with that edge. With 'inside': [x, y, z], z the height to settle down from. Default: where they are; inside, the middle."},
            "tilt": {"type": "boolean", "description": "Lean with the surface under them (rocks on a slope). Default false."},
            "gap": {"type": "number", "description": "Meters kept clear of what they are on or inside. Default 0. For a camera or light, its height above it: needed."},
            "inside": {"type": "string", "description": "Rest within this object: liquid in a glass, a book on a shelf of a bookcase."},
            "against": {"description": "Touch this object's surface from the side: a name, {\"object\", \"side\", \"gap\"}, or two of them for a corner. side is which side of it they stand on: \"+x\", \"-x\", \"+y\", \"-y\" (default: the one they are on)."},
            "beside": {"description": "Next to this object's box and centered on it: a name or {\"object\", \"side\", \"gap\", \"centered\"}."},
            "between": {"type": "array", "items": {"type": "string"}, "minItems": 2, "maxItems": 2, "description": "Between the middles of two objects, seen from above."},
            "t": {"type": "number", "minimum": 0, "maximum": 1, "description": "With 'between': 0 at the first, 1 at the second. Default 0.5."},
            "facing": {"type": "string", "description": "Turn about Z so their front (-Y, see track_object) faces this object."},
            "frames": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "A camera: stand where all of these fill its picture, and keep it so when they move or change."},
            "from": {"description": "With 'frames', the side it looks from: front (-Y), back, left, right, or a direction [x, y]. Default: the side it is on."},
            "elevation": {"type": "number", "description": "With 'frames': degrees above level it looks down from. Default: as it stands."},
            "margin": {"type": "number", "minimum": 0, "maximum": 0.45, "description": "With 'frames': the share of the picture kept free on each side. Default 0.08."},
            "settle": {"type": "boolean", "description": "Fall from where it is and come to rest, as drop_objects does; it and what fell with it fall again when what they lie in changes. false ends it."},
            "nudge": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Meters off from where the relations put them, in the world."},
            "remove": {"type": "array", "items": {"type": "string", "enum": ["on", "inside", "against", "beside", "between", "aligned", "facing", "frames", "settle", "all"]}, "description": "Relations to end; they stay where they are."}
        },
        "required": ["names"],
        "additionalProperties": false
    })");
    c.run = [](Scene& scene, const json& args) { return set_relations(scene, args); };
    processor.add(std::move(c));
}

}  // namespace shapeword::detail
