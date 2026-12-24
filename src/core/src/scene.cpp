#include "shapeword/core/scene.hpp"
#include "shapeword/core/ik.hpp"

#include "shapeword/core/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

namespace shapeword {

ObjectId Scene::add(std::string_view name,
                    std::shared_ptr<const Mesh> mesh,
                    const Transform& transform,
                    const Material& material) {
    Object object;
    object.name = std::string(name);
    object.mesh = std::move(mesh);
    object.transform = transform;
    object.material = material;
    return add(std::move(object));
}

ObjectId Scene::add(Object object) {
    object.id = next_id_++;
    object.name = unique_name(object.name);
    objects_.push_back(std::move(object));
    return objects_.back().id;
}

bool Scene::remove(ObjectId id) {
    const auto it = std::find_if(objects_.begin(), objects_.end(), [id](const Object& o) { return o.id == id; });
    if (it == objects_.end()) {
        return false;
    }
    const ObjectId grandparent = it->parent;
    for (const ObjectId child : children(id)) set_parent(child, grandparent, true);
    objects_.erase(std::find_if(objects_.begin(), objects_.end(), [id](const Object& o) { return o.id == id; }));
    return true;
}

namespace {
constexpr int kMaxParentDepth = 1000;  // also stops a damaged loop of parents
}

glm::mat4 Scene::parent_matrix(const Object& object) const {
    glm::mat4 m(1.0f);
    ObjectId p = object.parent;
    for (int depth = 0; p != 0 && depth < kMaxParentDepth; ++depth) {
        const Object* parent = find(p);
        if (parent == nullptr) break;
        m = parent->transform.matrix() * m;
        p = parent->parent;
    }
    return m;
}

glm::mat4 Scene::world_matrix(const Object& object) const {
    return parent_matrix(object) * object.transform.matrix();
}

std::vector<glm::mat4> Scene::world_matrices() const {
    std::unordered_map<ObjectId, std::size_t> index;
    for (std::size_t i = 0; i < objects_.size(); ++i) index.emplace(objects_[i].id, i);
    std::vector<glm::mat4> world(objects_.size());
    std::vector<char> done(objects_.size(), 0);
    for (std::size_t i = 0; i < objects_.size(); ++i) {
        // Walk up to the nearest finished ancestor, then fill in on the way down.
        std::vector<std::size_t> chain{i};
        while (chain.size() < kMaxParentDepth && !done[chain.back()]) {
            const auto it = index.find(objects_[chain.back()].parent);
            if (it == index.end() || objects_[chain.back()].parent == 0) break;
            chain.push_back(it->second);
        }
        glm::mat4 m(1.0f);
        for (std::size_t k = chain.size(); k-- > 0;) {
            const std::size_t j = chain[k];
            if (!done[j]) {
                world[j] = m * objects_[j].transform.matrix();
                done[j] = 1;
            }
            m = world[j];
        }
    }
    return world;
}

std::vector<ObjectId> Scene::children(ObjectId id) const {
    std::vector<ObjectId> result;
    for (const Object& o : objects_) {
        if (o.parent == id && id != 0) result.push_back(o.id);
    }
    return result;
}

bool Scene::set_parent(ObjectId child_id, ObjectId parent_id, bool keep_world) {
    Object* child = find(child_id);
    if (child == nullptr) throw std::invalid_argument("no such object");
    if (parent_id != 0) {
        const Object* parent = find(parent_id);
        if (parent == nullptr) throw std::invalid_argument("no such parent object");
        for (ObjectId p = parent_id; p != 0;) {
            if (p == child_id) {
                throw std::invalid_argument("'" + parent->name + "' cannot be the parent of '" + child->name +
                                            "': it is '" + child->name + "' itself or one of its children");
            }
            const Object* up = find(p);
            p = up ? up->parent : 0;
        }
    }
    bool exact = true;
    if (keep_world) {
        const glm::mat4 world = world_matrix(*child);
        child->parent = parent_id;
        child->transform = transform_from_matrix(glm::inverse(parent_matrix(*child)) * world, &exact);
    } else {
        child->parent = parent_id;
    }
    return exact;
}

Object* Scene::find(ObjectId id) {
    return const_cast<Object*>(std::as_const(*this).find(id));
}

const Object* Scene::find(ObjectId id) const {
    // Objects stay in the order they were added, and ids only grow: search by halves.
    const auto it = std::lower_bound(objects_.begin(), objects_.end(), id, [](const Object& o, ObjectId value) { return o.id < value; });
    if (it != objects_.end() && it->id == id) return &*it;
    if (id == 0) return nullptr;
    for (const Object& o : objects_) {  // in case the order was ever broken
        if (o.id == id) return &o;
    }
    return nullptr;
}

Object* Scene::find_by_name(std::string_view name) {
    return const_cast<Object*>(std::as_const(*this).find_by_name(name));
}

const Object* Scene::find_by_name(std::string_view name) const {
    for (const Object& o : objects_) {
        if (o.name == name) {
            return &o;
        }
    }
    return nullptr;
}

Bounds Scene::world_bounds(const Object& o) const {
    Bounds result;
    if (!o.shown_mesh()) {
        return result;
    }
    const Bounds local = o.shown_mesh()->bounds();
    if (local.empty) {
        return result;
    }
    const glm::mat4 m = world_matrix(o);
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 p((corner & 1) ? local.max.x : local.min.x,
                          (corner & 2) ? local.max.y : local.min.y,
                          (corner & 4) ? local.max.z : local.min.z);
        result.expand(glm::vec3(m * glm::vec4(p, 1.0f)));
    }
    return result;
}

float Scene::animation_end() const {
    float end = 0.0f;
    for (const Object& o : objects_) end = std::max(end, o.animation.end_time());
    return end;
}

const Clip* Scene::find_clip(std::string_view name) const {
    for (const Clip& c : clips_) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

std::string Scene::add_clip(Clip clip) {
    std::string name = clip.name.empty() ? std::string("Clip") : clip.name;
    for (int n = 1; find_clip(name) != nullptr; ++n) {
        char suffix[16];
        std::snprintf(suffix, sizeof suffix, ".%03d", n);
        name = (clip.name.empty() ? std::string("Clip") : clip.name) + suffix;
    }
    clip.name = name;
    clips_.push_back(std::move(clip));
    return name;
}

bool Scene::remove_clip(std::string_view name) {
    const auto it = std::find_if(clips_.begin(), clips_.end(), [&](const Clip& c) { return c.name == name; });
    if (it == clips_.end()) return false;
    for (Object& o : objects_) {
        std::erase_if(o.animation.plays, [&](const ClipPlay& p) { return p.clip == name; });
        if (o.on_click == name) o.on_click.clear();
    }
    clips_.erase(it);
    return true;
}

std::size_t play_clip(Scene& scene, std::string_view name, const ClipPlay& settings) {
    const Clip* clip = scene.find_clip(name);
    if (clip == nullptr) throw std::invalid_argument("there is no clip '" + std::string(name) + "'");
    std::size_t count = 0;
    for (const auto& [id, track] : clip->tracks) {
        Object* o = scene.find(id);
        if (o == nullptr || !track) continue;
        ClipPlay play = settings;
        play.clip = clip->name;
        play.track = track;
        play.length = clip->length;
        std::vector<ClipPlay>& plays = o->animation.plays;
        plays.insert(std::upper_bound(plays.begin(), plays.end(), play.start, [](float t, const ClipPlay& p) { return t < p.start; }), play);
        ++count;
    }
    return count;
}

namespace {
template <typename Visit>
void for_each_dependency(const Object& o, const Visit& visit) {
    if (o.parent != 0) visit(o.parent);
    for (const Relation& r : o.relations) {
        r.each_target([&](ObjectId id) {
            if (id != 0) visit(id);
        });
    }
}
}  // namespace

std::vector<ObjectId> dependency_order(const Scene& scene, std::vector<ObjectId>& loop) {
    const std::vector<Object>& objects = scene.objects();
    std::unordered_map<ObjectId, std::size_t> index;
    for (std::size_t i = 0; i < objects.size(); ++i) index.emplace(objects[i].id, i);
    std::vector<std::vector<std::size_t>> users(objects.size());
    std::vector<std::size_t> waiting(objects.size(), 0);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        for_each_dependency(objects[i], [&](ObjectId id) {
            const auto it = index.find(id);
            if (it == index.end()) return;
            users[it->second].push_back(i);
            ++waiting[i];
        });
    }
    std::vector<std::size_t> ready;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (waiting[i] == 0) ready.push_back(i);
    }
    std::vector<ObjectId> order;
    for (std::size_t k = 0; k < ready.size(); ++k) {
        const std::size_t i = ready[k];
        order.push_back(objects[i].id);
        for (const std::size_t user : users[i]) {
            if (--waiting[user] == 0) ready.push_back(user);
        }
    }
    loop.clear();
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (waiting[i] != 0) loop.push_back(objects[i].id);
    }
    return order;
}

bool depends_on(const Scene& scene, ObjectId object, ObjectId other) {
    std::vector<ObjectId> todo{object};
    std::unordered_map<ObjectId, bool> seen{{object, true}};
    for (std::size_t i = 0; i < todo.size(); ++i) {
        if (todo[i] == other) return true;
        const Object* o = scene.find(todo[i]);
        if (o == nullptr) continue;
        for_each_dependency(*o, [&](ObjectId id) {
            if (seen.emplace(id, true).second) todo.push_back(id);
        });
    }
    return false;
}

Facing facing_of(const Object& object) {
    if (object.animation.facing_set) return object.animation.facing;
    return object.type == ObjectType::Mesh || object.type == ObjectType::Bone ? Facing::NegY : Facing::NegZ;
}

glm::vec3 aim_point(const Scene& scene, const Object& target) {
    const Bounds bounds = scene.world_bounds(target);
    if (!bounds.empty) return (bounds.min + bounds.max) * 0.5f;
    return glm::vec3(scene.world_matrix(target)[3]);
}

namespace {

// Turns `object` so its front faces the object it tracks, in the scene as posed so far.
void aim_tracker(Scene& scene, Object& object) {
    const Object* target = scene.find(object.animation.track);
    if (target == nullptr || target == &object) return;
    const glm::vec3 from(scene.world_matrix(object)[3]);
    const glm::mat3 world = aim_basis(aim_point(scene, *target) - from, facing_of(object));
    // Into the parent's space: undo the parent's turn (its scale and any shear are left alone).
    glm::mat3 parent(scene.parent_matrix(object));
    for (int i = 0; i < 3; ++i) {
        const float length = glm::length(parent[i]);
        parent[i] = length > 1e-12f ? parent[i] / length : glm::vec3(0.0f);
    }
    const glm::mat3 local = glm::transpose(parent) * world;
    object.transform.rotation = transform_from_matrix(glm::mat4(local)).rotation;
}

// Keys and path, without tracking.
Transform own_pose(const Object& o, float time) {
    const Animation& a = o.animation;
    Transform t = a.keyed() ? animated_transform(o.transform, a, time, o.type == ObjectType::Bone) : o.transform;
    if (a.has_path()) {
        const PathCurve curve(a.path.points, a.path.smooth, a.path.closed);
        const float distance = path_distance(a.path, curve.length(), time);
        t.translation = curve.point_at(distance);
        if (a.path.orient) {
            const glm::vec3 forward = curve.direction_at(distance);
            if (a.path.bank == 0.0f && !a.path.follow_up) {
                t.rotation = aim_rotation(forward, facing_of(o));
            } else {
                const glm::vec3 up = a.path.follow_up ? curve.transported_up_at(distance) : glm::vec3(0, 0, 1);
                glm::mat3 basis = aim_basis(forward, facing_of(o), up);
                if (a.path.bank != 0.0f) {
                    // Lean into the turn (the top toward its inside), the most at the sharpest turn.
                    const float sharpest = curve.sharpest_turn(a.path.follow_up);
                    const float turn = curve.turn_at(distance, up);
                    const float lean = sharpest > 1e-9f ? glm::radians(a.path.bank) * std::clamp(turn / sharpest, -1.0f, 1.0f) : 0.0f;
                    basis = glm::mat3(glm::rotate(glm::mat4(1.0f), -lean, forward)) * basis;
                }
                t.rotation = transform_from_matrix(glm::mat4(basis)).rotation;
            }
        }
    }
    return t;
}

}  // namespace

void pose_clip(Scene& scene, const Clip& clip, float time) {
    for (const auto& [id, track] : clip.tracks) {
        Object* o = scene.find(id);
        if (o == nullptr || !track) continue;
        ClipPlay play;
        play.clip = clip.name;
        play.track = track;
        play.length = clip.length;
        o->transform = played_transform(o->transform, {play}, time, o->type == ObjectType::Bone);
        if (!o->shapes) continue;
        for (const auto& [name, keys] : track->shapes) {
            const std::size_t at = o->shapes->index_of(name);
            if (at < o->shape_values.size()) o->shape_values[at] = played_shape(name, o->shape_values[at], {play}, time);
        }
    }
}

bool comes_around(const Clip& clip) {
    const auto same = [](const std::vector<Keyframe>& keys, bool angles) {
        if (keys.empty()) return true;
        const glm::vec3 d = keys.back().value - keys.front().value;
        for (int k = 0; k < 3; ++k) {
            const float off = angles ? std::remainder(d[k], 360.0f) : d[k];
            if (std::abs(off) > (angles ? 0.05f : 1e-4f)) return false;
        }
        return true;
    };
    for (const auto& [id, track] : clip.tracks) {
        if (!track) continue;
        if (!same(track->location, false) || !same(track->rotation, true) || !same(track->scale, false)) return false;
        for (const auto& [name, keys] : track->shapes) {
            if (!same(keys, false)) return false;
        }
    }
    return true;
}

Transform posed_transform(const Scene& scene, const Object& object, float time) {
    if (object.animation.track != 0 || (object.type == ObjectType::Bone && ik_driven(scene).count(object.id))) {
        const Scene pose = posed(scene, time);
        if (const Object* o = pose.find(object.id)) return o->transform;
    }
    return object.animation.empty() ? object.transform : own_pose(object, time);
}

std::vector<float> shape_values_at(const Object& object, float time) {
    std::vector<float> values(object.shapes ? object.shapes->keys.size() : 0, 0.0f);
    for (std::size_t i = 0; i < values.size(); ++i) {
        const std::string& name = object.shapes->keys[i].name;
        float v = i < object.shape_values.size() ? object.shape_values[i] : 0.0f;
        if (!object.animation.plays.empty()) v = played_shape(name, v, object.animation.plays, time);
        const auto keys = object.animation.shapes.find(name);
        if (keys != object.animation.shapes.end()) v = sample(keys->second, time, glm::vec3(v)).x;
        values[i] = v;
    }
    return values;
}

Scene posed(const Scene& scene, float time) {
    Scene result = scene;
    bool tracking = false, reaching = false;
    for (Object& o : result.objects_for_update()) {
        if (o.animation.empty()) continue;
        if (o.shapes) o.shape_values = shape_values_at(o, time);
        o.transform = own_pose(o, time);
        tracking = tracking || o.animation.track != 0;
        reaching = reaching || o.animation.ik.target != 0;
    }
    // Trackers last, as they look at where everything else is. Twice, so one that looks at another
    // tracker's child (or rides on a tracker) settles. Live reaches go after the first pass (a hand
    // reaching for a tracked lamp) and before the second (a camera tracking the hand).
    for (int pass = 0; (tracking || reaching) && pass < 2; ++pass) {
        for (Object& o : result.objects_for_update()) {
            if (o.animation.track != 0) aim_tracker(result, o);
        }
        if (pass == 0 && reaching) solve_live_ik(result);
    }
    update_skins(result);
    result.set_time(time);
    return result;
}

std::size_t update_skins(Scene& scene) {
    bool any = false;
    for (const Object& o : scene.objects()) any = any || o.skin.bound() || o.skinned || o.shapes;
    if (!any) return 0;
    const std::vector<glm::mat4> world = scene.world_matrices();
    std::unordered_map<ObjectId, std::size_t> index;
    for (std::size_t i = 0; i < scene.objects().size(); ++i) index[scene.objects()[i].id] = i;
    std::size_t bent = 0;
    std::vector<Object>& objects = scene.objects_for_update();
    for (std::size_t i = 0; i < objects.size(); ++i) {
        Object& o = objects[i];
        const auto clear = [&] {
            o.skinned.reset();
            o.skinned_for.clear();
            o.shaped_for.clear();
        };
        const bool shaping = o.shapes_fit() && shapes_move(*o.shapes, o.shape_values);
        // The bones, if they can bend it.
        const std::shared_ptr<const SkinWeights>& weights = o.skin.weights;
        bool bending = o.skin.bound() && weights && o.unskinned_mesh() && weights->base == o.unskinned_mesh();
        std::vector<glm::mat4> placement;
        if (bending) {
            placement.push_back(world[i]);
            for (const ObjectId bone : o.skin.bones) {
                const auto it = index.find(bone);
                if (it == index.end()) {
                    bending = false;
                    break;
                }
                placement.push_back(world[it->second]);
            }
            if (!bending) placement.clear();
        }
        if (!shaping && !bending) {
            clear();
            continue;
        }
        std::vector<float> values = shaping ? o.shape_values : std::vector<float>{};
        if (o.skinned && placement == o.skinned_for && values == o.shaped_for) continue;
        if (shaping && bending) {
            const std::vector<glm::mat4> bones(placement.begin() + 1, placement.end());
            o.skinned = std::make_shared<const Mesh>(
                skinned(shaped(*o.unskinned_mesh(), *o.shapes, values), *weights, skin_matrices(o.skin, world[i], bones), o.skin.preserve_volume));
        } else if (bending) {
            const std::vector<glm::mat4> bones(placement.begin() + 1, placement.end());
            o.skinned = std::make_shared<const Mesh>(skinned(*weights->base, *weights, skin_matrices(o.skin, world[i], bones), o.skin.preserve_volume));
        } else {
            o.skinned = std::make_shared<const Mesh>(shaped(*o.unskinned_mesh(), *o.shapes, values));
        }
        o.skinned_for = std::move(placement);
        o.shaped_for = std::move(values);
        ++bent;
    }
    return bent;
}

const Object* Scene::active_camera() const {
    const Object* chosen = find(active_camera_);
    if (chosen != nullptr && chosen->type == ObjectType::Camera) return chosen;
    for (const Object& o : objects_) {
        if (o.type == ObjectType::Camera) return &o;
    }
    return nullptr;
}

float vertical_fov(const Camera& camera, float aspect) {
    const float half_sensor = 18.0f;  // mm: half of a 36 mm sensor
    const float half_wide = std::atan(half_sensor / std::max(camera.lens, 0.1f));
    return aspect >= 1.0f ? 2.0f * std::atan(std::tan(half_wide) / aspect) : 2.0f * half_wide;
}

Bounds Scene::world_bounds() const {
    Bounds result;
    for (const Object& o : objects_) {
        if (!o.visible) {
            continue;
        }
        const Bounds b = world_bounds(o);
        if (!b.empty) {
            result.expand(b.min);
            result.expand(b.max);
        }
    }
    return result;
}

std::string Scene::unique_name(std::string_view requested) const {
    const std::string base = requested.empty() ? std::string("Object") : std::string(requested);
    // One pass: is the name free, and which numbered versions ("Name.001", ...) are taken?
    bool taken = false;
    std::vector<bool> numbers;
    for (const Object& o : objects_) {
        const std::string& name = o.name;
        if (name.size() < base.size() || name.compare(0, base.size(), base) != 0) continue;
        if (name.size() == base.size()) {
            taken = true;
            continue;
        }
        if (name[base.size()] != '.' || name.size() - base.size() < 4 || name.size() - base.size() > 10) continue;
        std::size_t n = 0;
        bool digits = true;
        for (std::size_t i = base.size() + 1; i < name.size(); ++i) {
            if (name[i] < '0' || name[i] > '9') {
                digits = false;
                break;
            }
            n = n * 10 + static_cast<std::size_t>(name[i] - '0');
        }
        if (!digits || n == 0 || n > objects_.size() + 1) continue;
        if (n >= 1000 && name.size() - base.size() - 1 != std::to_string(n).size()) continue;  // "Name.0001" is not 1
        if (n < 1000 && name.size() - base.size() - 1 != 3) continue;
        if (numbers.size() <= n) numbers.resize(n + 1, false);
        numbers[n] = true;
    }
    if (!taken) return base;
    for (std::size_t n = 1;; ++n) {
        if (n < numbers.size() && numbers[n]) continue;
        char suffix[24];
        std::snprintf(suffix, sizeof suffix, ".%03zu", n);
        return base + suffix;
    }
}

const char* to_string(ModifierType type) {
    switch (type) {
        case ModifierType::Array: return "array";
        case ModifierType::Mirror: return "mirror";
        case ModifierType::Bevel: return "bevel";
        case ModifierType::Boolean: return "boolean";
        case ModifierType::Subdivision: return "subdivision";
        case ModifierType::Bend: return "bend";
        case ModifierType::Twist: return "twist";
        case ModifierType::Taper: return "taper";
        case ModifierType::Displace: return "displace";
        case ModifierType::Solidify: return "solidify";
        case ModifierType::UvProject: return "uv_project";
        case ModifierType::Conform: return "conform";
        case ModifierType::Weld: return "weld";
        case ModifierType::Decimate: return "decimate";
        case ModifierType::Remesh: return "remesh";
    }
    return "unknown";
}

const char* to_string(ObjectType type) {
    switch (type) {
        case ObjectType::Mesh: return "mesh";
        case ObjectType::Light: return "light";
        case ObjectType::Camera: return "camera";
        case ObjectType::Bone: return "bone";
    }
    return "mesh";
}

const char* to_string(LightType type) {
    switch (type) {
        case LightType::Point: return "point";
        case LightType::Spot: return "spot";
        case LightType::Area: return "area";
    }
    return "point";
}

const char* to_string(ImageMapping mapping) {
    switch (mapping) {
        case ImageMapping::Tile: return "tile";
        case ImageMapping::Fit: return "fit";
        case ImageMapping::UV: return "uv";
    }
    return "tile";
}

const char* to_string(ImageWrap wrap) {
    switch (wrap) {
        case ImageWrap::Repeat: return "repeat";
        case ImageWrap::Clamp: return "clamp";
        case ImageWrap::Mirror: return "mirror";
    }
    return "repeat";
}

const char* to_string(ViewTransform view) {
    return view == ViewTransform::AgX ? "agx" : "standard";
}

const char* to_string(SkyMode mode) {
    switch (mode) {
        case SkyMode::Studio: return "studio";
        case SkyMode::Sky: return "sky";
        case SkyMode::Image: return "image";
    }
    return "studio";
}

const char* to_string(Pattern pattern) {
    switch (pattern) {
        case Pattern::None: return "none";
        case Pattern::Checker: return "checker";
        case Pattern::Stripes: return "stripes";
        case Pattern::Bricks: return "bricks";
        case Pattern::Tiles: return "tiles";
        case Pattern::Wood: return "wood";
        case Pattern::Marble: return "marble";
        case Pattern::Noise: return "noise";
        case Pattern::Timber: return "timber";
        case Pattern::Grass: return "grass";
    }
    return "none";
}

const char* to_string(BooleanMode mode) {
    switch (mode) {
        case BooleanMode::Union: return "union";
        case BooleanMode::Difference: return "difference";
        case BooleanMode::Intersect: return "intersect";
    }
    return "unknown";
}

}  // namespace shapeword
