// create_body: an animal, person, creature or robot from a stick figure of joints (ops/body).
// try_values: one picture of several numbered versions of a change, to choose from by eye.

#include "body_commands.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <list>
#include <map>
#include <mutex>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "args.hpp"
#include "formula.hpp"
#include "recipes.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/frames.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/body.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

std::atomic<int> drafts{0};

[[noreturn]] void fail(const std::string& message) { throw std::invalid_argument(message); }

void only_keys(const json& value, const std::string& what, std::initializer_list<const char*> keys) {
    if (!value.is_object()) fail(what + " must be an object of fields");
    for (const auto& [key, unused] : value.items()) {
        if (std::find_if(keys.begin(), keys.end(), [&](const char* k) { return key == k; }) != keys.end()) continue;
        std::string list;
        for (const char* k : keys) list += (list.empty() ? "" : ", ") + std::string(k);
        fail(what + ": unknown field '" + key + "' (it takes " + list + ")");
    }
}

// Fields given as null count as not given.
json without_nulls(json value) {
    if (value.is_object()) std::erase_if(value.get_ref<json::object_t&>(), [](const auto& item) { return item.second.is_null(); });
    return value;
}

std::string mirrored(const std::string& name) {
    if (name.size() > 2 && name.ends_with(".L")) return name.substr(0, name.size() - 2) + ".R";
    if (name.size() > 2 && name.ends_with(".R")) return name.substr(0, name.size() - 2) + ".L";
    return name;
}

// One number for all three, or [x, y, z].
std::optional<glm::vec3> size_in(const json& value, const std::string& what) {
    if (!value.contains("size")) return {};
    const json& size = value.at("size");
    glm::vec3 out;
    if (size.is_number()) out = glm::vec3(size.get<float>());
    else out = *optional_vec3(value, "size");
    for (int a = 0; a < 3; ++a) {
        if (!(out[a] > 0.0f && out[a] <= 1000.0f)) fail(what + ": 'size' must be above 0: one number, or [x, y, z] across");
    }
    return out;
}

float number_in(const json& value, const char* key, float fallback, float low, float high, const std::string& what) {
    const float v = optional_number(value, key).value_or(fallback);
    if (!(v >= low && v <= high)) fail(what + ": '" + key + "' must be from " + json(low).dump() + " to " + json(high).dump());
    return v;
}

ops::BodyOptions read_body(const json& args) {
    ops::BodyOptions o;
    const json& given = args.at("joints");
    if (!given.is_object() || given.empty()) fail("a body is an object of joints by name: {\"Hips\": {\"at\": [0, 0, 1], \"size\": 0.3}, \"Chest\": {\"from\": \"Hips\", \"at\": [0, 0, 1.4], \"size\": 0.35}, ...}");
    std::map<std::string, json> joints;
    for (const auto& [name, value] : given.items()) {
        if (value.is_null()) continue;
        if (name.empty()) fail("a joint needs a name");
        only_keys(value, "joint '" + name + "'", {"at", "from", "size", "round", "limb", "join", "blend", "turn", "color", "limb_color", "fade", "fur", "roughness", "metallic", "glow"});
        joints[name] = without_nulls(value);
    }
    // The other side of what is on the left, but for what is said of it.
    std::map<std::string, json> right;
    for (const auto& [name, value] : joints) {
        if (!name.ends_with(".L")) continue;
        json other = value;
        const auto flip = [&](const char* key, std::initializer_list<std::size_t> axes) {
            if (!other.contains(key) || !other[key].is_array() || other[key].size() != 3) return;
            for (const std::size_t a : axes) {
                if (other[key][a].is_number()) other[key][a] = -other[key][a].get<double>();
            }
        };
        flip("at", {0});
        flip("turn", {1, 2});
        if (other.contains("from") && other["from"].is_string()) other["from"] = mirrored(other["from"].get<std::string>());
        const std::string there = mirrored(name);
        if (joints.contains(there)) other.update(joints[there]);
        right[there] = std::move(other);
    }
    for (auto& [name, value] : right) joints[name] = std::move(value);
    if (joints.size() > ops::kMaxBodyJoints) fail("a body can have at most " + std::to_string(ops::kMaxBodyJoints) + " joints");

    // Parents first.
    std::map<std::string, int> index;
    std::vector<std::string> order, roots;
    std::map<std::string, std::vector<std::string>> below;
    for (const auto& [name, value] : joints) {
        const std::optional<std::string> from = optional_string(value, "from");
        if (!from) {
            roots.push_back(name);
            continue;
        }
        if (!joints.contains(*from)) fail("joint '" + name + "' hangs 'from' '" + *from + "', which is no joint of the body");
        below[*from].push_back(name);
    }
    if (roots.size() != 1) {
        std::string list;
        for (const std::string& r : roots) list += (list.empty() ? "'" : ", '") + r + "'";
        fail(roots.empty() ? "one joint must hang from no other: the hips" : "every joint but one says which joint it hangs 'from'; these do not: " + list);
    }
    order = roots;
    for (std::size_t k = 0; k < order.size(); ++k) {
        const std::string name = order[k];
        index[name] = static_cast<int>(k);
        for (const std::string& next : below[name]) order.push_back(next);
    }
    if (order.size() != joints.size()) fail("some joints hang from each other in a circle");
    const std::string all_join = optional_string(args, "join").value_or("soft");
    const auto is_hard = [](const std::string& join, const std::string& what) {
        if (join != "soft" && join != "hard") fail(what + ": 'join' must be \"soft\" or \"hard\"");
        return join == "hard";
    };
    for (const std::string& name : order) {
        const json& j = joints[name];
        const std::string what = "joint '" + name + "'";
        try {
            ops::BodyJoint b;
            b.name = name;
            if (j.contains("from")) b.from = index.at(j["from"].get<std::string>());
            const ops::BodyJoint* up = b.from >= 0 ? &o.joints[static_cast<std::size_t>(b.from)] : nullptr;
            if (!j.contains("at")) fail("it needs 'at': where it is");
            b.at = *optional_vec3(j, "at");
            const auto size = size_in(j, what);
            if (!size && up == nullptr) fail("it needs a 'size'");
            b.size = size ? *size : up->size;
            b.round = number_in(j, "round", 1.0f, 0.0f, 1.0f, what);
            if (const auto limb = optional_number(j, "limb")) b.limb = std::max(*limb, 0.0f);
            b.hard = is_hard(optional_string(j, "join").value_or(all_join), what) && up != nullptr;
            b.blend = number_in(j, "blend", 1.0f, 0.0f, 4.0f, what);
            b.turn = optional_vec3(j, "turn").value_or(glm::vec3(0.0f));
            b.color = optional_color(j, "color").value_or(up != nullptr ? up->color : glm::vec3(0.35f));
            b.limb_color = optional_color(j, "limb_color").value_or(b.color);
            b.fade = number_in(j, "fade", 0.6f, 0.0f, 1.0f, what);
            b.fur = number_in(j, "fur", up != nullptr ? up->fur : 0.0f, 0.0f, 100.0f, what);
            b.roughness = number_in(j, "roughness", up != nullptr ? up->roughness : 0.6f, 0.0f, 1.0f, what);
            b.metallic = number_in(j, "metallic", up != nullptr ? up->metallic : 0.0f, 0.0f, 1.0f, what);
            b.glow = optional_color(j, "glow").value_or(glm::vec3(0.0f));
            o.joints.push_back(std::move(b));
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            fail(text.starts_with(what) ? text : what + ": " + text);
        }
    }

    // What lies on a joint: once more on the other side when it is off the middle.
    const auto each = [&](const char* list, const std::function<void(const json&, int, float, const std::string&)>& add) {
        if (!args.contains(list) || args.at(list).is_null()) return;
        if (!args.at(list).is_array()) fail(std::string("'") + list + "' must be a list");
        std::size_t count = 0;
        for (const json& raw : args.at(list)) {
            const std::string what = std::string("'") + list + "' " + std::to_string(++count);
            if (count > 300) fail(std::string("'") + list + "' can have at most 300 entries");
            if (!raw.is_object()) fail(what + " must be an object of fields");
            const json entry = without_nulls(raw);
            const std::string on = optional_string(entry, "on").value_or("");
            if (!index.contains(on)) fail(what + ": 'on' must name the joint it belongs to" + (on.empty() ? "" : ", not '" + on + "'"));
            if (!entry.contains("at")) fail(what + " needs 'at': [x, y, z] as the figure is written, or a path of such points");
            const json& at = entry["at"];
            const json first = at.is_array() && !at.empty() && at[0].is_array() ? at : json::array({at});
            bool off = false;
            for (const json& p : first) off = off || (p.is_array() && p.size() == 3 && p[0].is_number() && std::abs(p[0].get<double>()) > 1e-5);
            bool twice = off;
            if (entry.contains("mirror")) {
                if (!entry["mirror"].is_boolean()) fail(what + ": 'mirror' must be true or false");
                twice = off && entry["mirror"].get<bool>();
            }
            add(entry, index.at(on), 1.0f, what);
            if (twice) {
                const auto other = index.find(mirrored(on));
                add(entry, other != index.end() ? other->second : index.at(on), -1.0f, what);
            }
        }
    };
    const auto area = [&](const json& entry, int on, float side, const std::string& what) {
        ops::BodyArea a;
        a.on = on;
        const json& at = entry["at"];
        if (at.is_array() && !at.empty() && at[0].is_array()) a.at = required_points3(entry, "at", 1);
        else a.at = {*optional_vec3(entry, "at")};
        for (glm::vec3& p : a.at) p.x *= side;
        const auto size = size_in(entry, what);
        if (!size) fail(what + " needs a 'size'");
        a.size = *size;
        a.turn = optional_vec3(entry, "turn").value_or(glm::vec3(0.0f)) * glm::vec3(1.0f, side, side);
        a.soft = number_in(entry, "soft", 0.3f, 0.0f, 1.0f, what);
        return a;
    };
    each("marks", [&](const json& entry, int on, float side, const std::string& what) {
        only_keys(entry, what, {"on", "at", "size", "turn", "soft", "color", "fur", "mirror"});
        ops::BodyArea a = area(entry, on, side, what);
        a.color = optional_color(entry, "color");
        if (entry.contains("fur")) a.fur = number_in(entry, "fur", 0.0f, 0.0f, 100.0f, what);
        if (!a.color && !a.fur) fail(what + " needs a 'color' or 'fur'");
        o.marks.push_back(std::move(a));
    });
    each("carve", [&](const json& entry, int on, float side, const std::string& what) {
        only_keys(entry, what, {"on", "at", "size", "turn", "soft", "mirror"});
        o.carve.push_back(area(entry, on, side, what));
    });
    each("eyes", [&](const json& entry, int on, float side, const std::string& what) {
        only_keys(entry, what, {"on", "at", "size", "look", "color", "iris", "open", "tilt", "pupil", "mirror"});
        ops::BodyEye e;
        e.on = on;
        e.at = *optional_vec3(entry, "at") * glm::vec3(side, 1.0f, 1.0f);
        e.size = number_in(entry, "size", 0.0f, 1e-5f, 100.0f, what + " needs a 'size', the eyeball's width");
        const float out = std::abs(e.at.x) < 1e-5f ? 0.0f : e.at.x > 0.0f ? 1.0f : -1.0f;
        e.look = entry.contains("look") ? *optional_vec3(entry, "look") * glm::vec3(side, 1.0f, 1.0f) : glm::vec3(0.3f * out, -1.0f, 0.0f);
        if (!(glm::length(e.look) > 1e-6f)) fail(what + ": 'look' must be a direction");
        e.color = optional_color(entry, "color").value_or(e.color);
        e.iris = number_in(entry, "iris", 0.8f, 0.1f, 1.5f, what);
        e.open = number_in(entry, "open", 0.7f, 0.0f, 1.5f, what);
        e.tilt = number_in(entry, "tilt", 0.0f, -90.0f, 90.0f, what);
        const std::string pupil = optional_string(entry, "pupil").value_or("round");
        if (pupil != "round" && pupil != "slit") fail(what + ": 'pupil' must be round or slit");
        e.slit = pupil == "slit";
        o.eyes.push_back(std::move(e));
    });
    if (args.contains("webs") && !args.at("webs").is_null()) {
        if (!args.at("webs").is_array() || args.at("webs").size() > 100) fail("'webs' must be a list of at most 100");
        std::size_t count = 0;
        for (const json& raw : args.at("webs")) {
            const std::string what = "'webs' " + std::to_string(++count);
            only_keys(raw, what, {"joints", "thick", "color", "mirror"});
            const json entry = without_nulls(raw);
            const std::vector<std::string> names = required_names(entry, "joints");
            if (names.size() < 3) fail(what + " needs at least three 'joints'");
            ops::BodyWeb web;
            web.thick = number_in(entry, "thick", 0.0f, 0.0f, 100.0f, what);
            web.color = optional_color(entry, "color");
            bool other = false;
            for (const std::string& name : names) {
                if (!index.contains(name)) fail(what + ": there is no joint '" + name + "'");
                web.joints.push_back(index.at(name));
                other = other || (mirrored(name) != name && index.contains(mirrored(name)));
            }
            o.webs.push_back(web);
            if (!other || entry.value("mirror", json(true)) == json(false)) continue;
            for (std::size_t k = 0; k < names.size(); ++k) {
                if (index.contains(mirrored(names[k]))) web.joints[k] = index.at(mirrored(names[k]));
            }
            o.webs.push_back(std::move(web));
        }
    }
    if (args.contains("fur") && !args.at("fur").is_null()) {
        only_keys(args.at("fur"), "'fur'", {"strands", "lift", "clump", "droop", "tips", "random", "flow_from"});
        const json fur = without_nulls(args.at("fur"));
        o.fur.strands = static_cast<std::size_t>(number_in(fur, "strands", 120'000.0f, 0.0f, 150'000.0f, "'fur'"));
        o.fur.lift = number_in(fur, "lift", o.fur.lift, 0.0f, 1.0f, "'fur'");
        o.fur.clump = number_in(fur, "clump", o.fur.clump, 0.0f, 1.0f, "'fur'");
        o.fur.droop = number_in(fur, "droop", o.fur.droop, 0.0f, 3.0f, "'fur'");
        o.fur.tips = number_in(fur, "tips", o.fur.tips, -1.0f, 1.0f, "'fur'");
        o.fur.random = number_in(fur, "random", o.fur.random, 0.0f, 2.0f, "'fur'");
        if (const auto from = optional_string(fur, "flow_from")) {
            if (!index.contains(*from)) fail("'fur': 'flow_from' must name a joint, not '" + *from + "'");
            o.fur.flow_from = index.at(*from);
        }
    }
    o.detail = number_in(args, "detail", 0.0f, 0.0f, 1000.0f, "'detail'");
    o.triangles = optional_integer(args, "triangles").value_or(0);
    if (o.triangles != 0 && (o.triangles < 100 || o.triangles > 5'000'000)) fail("'triangles' must be from 100 to 5000000");
    o.mottle = number_in(args, "mottle", 0.0f, 0.0f, 1.0f, "'mottle'");
    if (args.contains("bones")) {
        if (!args.at("bones").is_boolean()) fail("'bones' must be true or false");
        o.weights = args.at("bones").get<bool>();
    }
    o.seed = static_cast<std::uint32_t>(std::max(0, optional_integer(args, "seed").value_or(1)));
    return o;
}

// A finished body, its shapes ready to be shared by the objects made of it.
struct Made {
    std::shared_ptr<const Mesh> skin, eyes, fur;
    std::shared_ptr<const SkinWeights> skin_weights, eye_weights, fur_weights;
    Material material, eye_material, fur_material;
    std::vector<ops::BodyBone> bones;
    std::size_t strands = 0, pieces = 0, bytes = 0;
    std::vector<std::string> warnings;
};

std::shared_ptr<const SkinWeights> weights_of(std::vector<std::array<std::uint16_t, 4>> joints, std::vector<glm::vec4> weights, const std::shared_ptr<const Mesh>& base) {
    if (joints.empty()) return nullptr;
    auto out = std::make_shared<SkinWeights>();
    out->joints = std::move(joints);
    out->weights = std::move(weights);
    out->base = base;
    out->key = "body";
    return out;
}

// The last few are kept: a recipe is asked for what it makes each time the scene is read or changed.
std::shared_ptr<const Made> made_body(const json& arguments) {
    struct Kept {
        std::string key;
        std::shared_ptr<const Made> body;
    };
    static std::mutex mutex;
    static std::list<Kept> kept;
    json shape = arguments;
    for (const char* own : {"name", "location", "rotation", "scale"}) shape.erase(own);
    const bool draft = drafts > 0;
    const std::string key = (draft ? "draft " : "") + shape.dump(-1, ' ', false, json::error_handler_t::replace);
    const std::lock_guard lock(mutex);
    for (auto it = kept.begin(); it != kept.end(); ++it) {
        if (it->key != key) continue;
        kept.splice(kept.begin(), kept, it);
        return kept.front().body;
    }
    ops::BodyOptions options = read_body(shape);
    options.draft = draft;
    ops::Body body = ops::make_body(options);
    auto made = std::make_shared<Made>();
    const auto take = [&](Mesh& mesh) {
        made->bytes += mesh.positions.size() * 56 + mesh.indices.size() * 4;
        return std::make_shared<const Mesh>(std::move(mesh));
    };
    made->skin = take(body.skin);
    if (body.eyes) made->eyes = take(*body.eyes);
    if (body.fur) made->fur = take(*body.fur);
    made->skin_weights = weights_of(std::move(body.skin_joints), std::move(body.skin_weights), made->skin);
    made->eye_weights = weights_of(std::move(body.eye_joints), std::move(body.eye_weights), made->eyes);
    made->fur_weights = weights_of(std::move(body.fur_joints), std::move(body.fur_weights), made->fur);
    made->material = std::move(body.material), made->eye_material = std::move(body.eye_material), made->fur_material = std::move(body.fur_material);
    made->bones = std::move(body.bones);
    made->strands = body.strands, made->pieces = body.pieces;
    made->warnings = std::move(body.warnings);
    kept.push_front({key, made});
    std::size_t bytes = 0;
    for (auto it = kept.begin(); it != kept.end();) {
        bytes += it->body->bytes;
        it = it != kept.begin() && bytes > 400'000'000 ? kept.erase(it) : std::next(it);
    }
    return made;
}

void parts_below(const Scene& scene, ObjectId id, std::map<std::string, ObjectId>& out) {
    for (const ObjectId child : scene.children(id)) {
        const Object& o = *scene.find(child);
        if (o.recipe_part.empty()) continue;
        out[o.recipe_part] = child;
        parts_below(scene, child, out);
    }
}

// Gives the object `id` the body's skin, eyes, fur and bones; those it has already are changed in place.
void put_on(Scene& scene, ObjectId id, const Made& body) {
    std::map<std::string, ObjectId> old;
    parts_below(scene, id, old);
    const std::string name = scene.find(id)->name;
    std::set<std::string> kept;
    const auto part = [&](const std::string& key, const std::string& suffix, const char* kind, ObjectType type, ObjectId parent) {
        kept.insert(key);
        if (const auto it = old.find(key); it != old.end()) {
            scene.find(it->second)->parent = parent;
            return it->second;
        }
        Object made;
        made.name = name + suffix;
        made.kind = kind;
        made.type = type;
        made.recipe_part = key;
        made.parent = parent;
        return scene.add(std::move(made));
    };
    std::vector<ObjectId> bones;
    const glm::mat4 world = scene.world_matrix(*scene.find(id));
    std::vector<glm::mat4> bind;
    for (const ops::BodyBone& b : body.bones) {
        const bool first = b.parent < 0;
        const ObjectId bone = part("bone " + b.name, " " + b.name, "bone", ObjectType::Bone, first ? id : bones[static_cast<std::size_t>(b.parent)]);
        Object& o = *scene.find(bone);
        // Bones have no turn of their own at rest, so each lies in its parent's space by a step.
        o.transform.translation = b.head - (first ? glm::vec3(0.0f) : body.bones[static_cast<std::size_t>(b.parent)].head);
        o.bone.tail = b.tail - b.head;
        bones.push_back(bone);
        bind.push_back(world * glm::translate(glm::mat4(1.0f), b.head));
    }
    const auto dress = [&](Object& o, const std::shared_ptr<const Mesh>& mesh, const Material& material, const std::shared_ptr<const SkinWeights>& weights) {
        o.mesh = mesh;
        o.recipe_mesh = mesh;
        o.material = material;
        o.evaluated.reset();
        o.evaluation_key.clear();
        o.skinned.reset();
        o.skinned_for.clear();
        o.skin = Skin{};
        if (weights) {
            o.skin.bones = bones;
            o.skin.bind_bones = bind;
            o.skin.bind_mesh = world;
            o.skin.given = weights;
        }
    };
    dress(*scene.find(id), body.skin, body.material, body.skin_weights);
    if (body.eyes) dress(*scene.find(part("eyes", " eyes", "eyes", ObjectType::Mesh, id)), body.eyes, body.eye_material, body.eye_weights);
    if (body.fur) dress(*scene.find(part("fur", " fur", "hair", ObjectType::Mesh, id)), body.fur, body.fur_material, body.fur_weights);
    for (const auto& [key, part_id] : old) {
        if (!kept.contains(key)) scene.remove(part_id);
    }
}

json told(const Scene& scene, ObjectId id, const Made& body) {
    json out = {{"joints", json::object()}};
    out.erase("joints");
    json parts = json::array();
    for (const ObjectId child : scene.children(id)) {
        const Object& o = *scene.find(child);
        if (!o.recipe_part.empty() && o.type == ObjectType::Mesh) parts.push_back(o.name);
    }
    if (!parts.empty()) out["parts"] = std::move(parts);
    if (body.pieces > 1) out["pieces"] = body.pieces;
    if (body.strands > 0) out["fur_strands"] = body.strands;
    if (!body.bones.empty()) out["bones"] = body.bones.size();
    if (!body.warnings.empty()) out["warnings"] = body.warnings;
    return out;
}

// ---- try_values ----

constexpr int kTile = 340;
constexpr int kDrawn = 850;  // drawn larger, to show closely what differs

// The square of the pictures in which they differ, with some room around it: {left, top, side}.
std::array<int, 3> where_they_differ(const std::vector<std::vector<std::uint8_t>>& pictures, int size) {
    // By the average colors of small squares: strands of fur lie otherwise in each.
    constexpr int kSquare = 10;
    const int n = size / kSquare;
    const auto average = [&](const std::vector<std::uint8_t>& rgb, int x, int y, int c) {
        int sum = 0;
        for (int v = y * kSquare; v < (y + 1) * kSquare; ++v) {
            for (int u = x * kSquare; u < (x + 1) * kSquare; ++u) sum += rgb[static_cast<std::size_t>((v * size + u) * 3 + c)];
        }
        return sum / (kSquare * kSquare);
    };
    int x0 = n, x1 = -1, y0 = n, y1 = -1;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            int most = 0;
            for (int c = 0; c < 3; ++c) {
                int low = 255, high = 0;
                for (const std::vector<std::uint8_t>& picture : pictures) {
                    const int v = average(picture, x, y, c);
                    low = std::min(low, v), high = std::max(high, v);
                }
                most = std::max(most, high - low);
            }
            if (most > 45) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
    }
    if (x1 < 0) return {0, 0, size};
    x0 *= kSquare, y0 *= kSquare, x1 = (x1 + 1) * kSquare, y1 = (y1 + 1) * kSquare;
    const int side = std::clamp(static_cast<int>(1.4f * static_cast<float>(std::max(x1 - x0, y1 - y0))), kTile, size);
    return {std::clamp((x0 + x1 - side) / 2, 0, size - side), std::clamp((y0 + y1 - side) / 2, 0, size - side), side};
}

// That square at the size of a tile.
std::vector<std::uint8_t> cut_out(const std::vector<std::uint8_t>& rgb, int size, const std::array<int, 3>& square) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kTile * kTile * 3));
    for (int y = 0; y < kTile; ++y) {
        for (int x = 0; x < kTile; ++x) {
            const int x0 = square[0] + x * square[2] / kTile, x1 = std::max(square[0] + (x + 1) * square[2] / kTile, x0 + 1);
            const int y0 = square[1] + y * square[2] / kTile, y1 = std::max(square[1] + (y + 1) * square[2] / kTile, y0 + 1);
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int v = y0; v < y1; ++v) {
                    for (int u = x0; u < x1; ++u) sum += rgb[static_cast<std::size_t>((v * size + u) * 3 + c)];
                }
                out[static_cast<std::size_t>((y * kTile + x) * 3 + c)] = static_cast<std::uint8_t>(sum / ((x1 - x0) * (y1 - y0)));
            }
        }
    }
    return out;
}

// A number in the corner of a small picture.
void write_number(std::vector<std::uint8_t>& rgb, int width, int height, int number) {
    static const std::uint8_t digits[10][7] = {{14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14}, {14, 17, 1, 2, 4, 8, 31}, {31, 2, 4, 2, 1, 17, 14}, {2, 6, 10, 18, 31, 2, 2},
                                               {31, 16, 30, 1, 1, 17, 14}, {6, 8, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8}, {14, 17, 17, 14, 17, 17, 14}, {14, 17, 17, 15, 1, 2, 12}};
    const int s = 4, w = 9 * s, h = 11 * s;
    for (int y = 0; y < std::min(h, height); ++y) {
        for (int x = 0; x < std::min(w, width); ++x) {
            const int cx = x / s - 2, cy = y / s - 2;
            const bool on = cx >= 0 && cx < 5 && cy >= 0 && cy < 7 && ((digits[number % 10][cy] >> (4 - cx)) & 1) != 0;
            for (int c = 0; c < 3; ++c) rgb[static_cast<std::size_t>((y * width + x) * 3 + c)] = on ? 255 : 24;
        }
    }
}

std::vector<std::uint8_t> pixels_of(const ImageResult& picture, int& width, int& height) {
    const std::shared_ptr<const Image> image = io::decode_image(picture.bytes, "picture");
    width = image->width, height = image->height;
    std::vector<std::uint8_t> rgb;
    rgb.reserve(image->rgba.size() / 4 * 3);
    for (std::size_t i = 0; i + 3 < image->rgba.size(); i += 4) rgb.insert(rgb.end(), {image->rgba[i], image->rgba[i + 1], image->rgba[i + 2]});
    return rgb;
}

json between(const json& a, const json& b, double t) {
    if (a.is_number() && b.is_number()) {
        const double v = a.get<double>() + (b.get<double>() - a.get<double>()) * t;
        const double size = std::max({std::abs(v), std::abs(b.get<double>() - a.get<double>()), 1e-9});
        const double step = std::pow(10.0, std::floor(std::log10(size)) - 3.0);
        return std::stod(json(std::round(v / step) * step).dump().substr(0, 12));
    }
    if (a.is_array() && b.is_array() && a.size() == b.size()) {
        json out = json::array();
        for (std::size_t i = 0; i < a.size(); ++i) out.push_back(between(a[i], b[i], t));
        return out;
    }
    if (a.is_string() && b.is_string()) {
        const auto x = optional_color(json{{"c", a}}, "c"), y = optional_color(json{{"c", b}}, "c");
        return color_to_hex(glm::mix(*x, *y, static_cast<float>(t)));
    }
    fail("'from' and 'to' must both be numbers, colors, or lists of as many numbers");
}

struct Trial {
    json vary, change, view;
    std::vector<json> versions;  // the values of each, from number 2 on
};

json scene_vars(const Scene& scene) {
    if (!scene.rules()) return json::object();
    const json rules = json::parse(*scene.rules(), nullptr, false);
    return rules.is_object() ? rules.value("vars", json::object()) : json::object();
}

// apply_scene's arguments for one version.
json document_for(const Trial& trial, const json& values, const Scene& scene) {
    const json vars = scene_vars(scene);
    json document = trial.change;
    const bool rules = document.dump().find("\"repeat\"") != std::string::npos || document.contains("parts");
    FormulaBudget budget;
    FormulaScope scope(budget);
    json known = vars;
    known.update(values);
    scope.define(known, "vary");
    for (auto& [key, part] : document.items()) {
        if (key != "vars" && key != "parts" && !(rules && key == "objects")) part = scope.fill(part, key);
    }
    for (const auto& [name, value] : values.items()) {
        if (rules || vars.contains(name)) document["vars"][name] = value;
    }
    return document;
}

std::vector<json> versions_of(const json& vary, int count) {
    if (!vary.is_object() || vary.empty() || vary.size() > 8) fail("'vary' must name 1 to 8 values: {\"ear\": {\"from\": 0.05, \"to\": 0.12}, \"coat\": [\"#a4501c\", \"#8a3a10\"]}");
    int n = count - 1;
    if (vary.size() == 1 && vary.begin()->is_array()) n = std::min<int>(n, static_cast<int>(vary.begin()->size()));
    // Each value takes each of its steps once, in an order of its own.
    std::vector<int> strides;
    for (int s = 1; s < std::max(n, 2); ++s) {
        if (std::gcd(s, n) == 1) strides.push_back(s);
    }
    std::vector<json> out(static_cast<std::size_t>(n), json::object());
    std::size_t which = 0;
    for (const auto& [name, range] : vary.items()) {
        const int stride = strides[which % strides.size()], shift = static_cast<int>(which / strides.size());
        ++which;
        for (int k = 0; k < n; ++k) {
            const int step = ((k + shift) * stride + (which > 1 ? n / 2 : 0)) % n;
            json& value = out[static_cast<std::size_t>(k)][name];
            if (range.is_array() && !range.empty()) {
                value = range[static_cast<std::size_t>(step) % range.size()];
            } else if (range.is_object() && range.contains("from") && range.contains("to")) {
                value = between(range["from"], range["to"], n > 1 ? static_cast<double>(step) / (n - 1) : 0.5);
            } else {
                fail("'vary': '" + name + "' must be a list of values to choose from, or {\"from\": ..., \"to\": ...}");
            }
        }
    }
    return out;
}

}  // namespace

DraftBodies::DraftBodies() { ++drafts; }
DraftBodies::~DraftBodies() { --drafts; }

void merge_figure(json& kept, const json& given) {
    if (!kept.is_object() || !given.is_object()) {
        kept = given;
        return;
    }
    for (const auto& [key, value] : given.items()) {
        if (value.is_null()) kept.erase(key);
        else if (kept.contains(key)) merge_figure(kept[key], value);
        else kept[key] = value;
    }
}

CommandResult rebuild_body(Scene& scene, ObjectId id, const json& arguments) {
    const std::shared_ptr<const Made> body = made_body(arguments);
    std::optional<Material> mine;  // a look given to it since stays, with the new pictures
    {
        Object& o = *scene.find(id);
        if (o.recipe_holds() && o.recipe->tool == "create_body") {
            const std::shared_ptr<const Made> was = made_body(json::parse(o.recipe->arguments));
            if (!(o.material == was->material) && o.material.image == was->material.image) {
                mine = o.material;
                mine->image = body->material.image, mine->emission_map = body->material.emission_map;
                mine->roughness_map = body->material.roughness_map, mine->metallic_map = body->material.metallic_map;
            }
        }
    }
    put_on(scene, id, *body);
    Object& o = *scene.find(id);
    if (mine) o.material = *mine;
    o.kind = "body";
    Recipe recipe;
    recipe.tool = "create_body";
    recipe.arguments = arguments.dump(-1, ' ', false, json::error_handler_t::replace);
    o.recipe = std::make_shared<const Recipe>(std::move(recipe));
    json result = told(scene, id, *body);
    result["updated"] = describe(scene, *scene.find(id));
    return CommandResult::success(std::move(result));
}

void register_body_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_body";
        c.makes_object = true;
        c.description =
            "Make any animal, person, creature, robot or figure from a stick figure: joints with a place and a size, each hanging from another, become one closed, "
            "finished body with soft-edged color areas, fur, carved mouth and ears, real eyes and bones. Joints flow into each other (join soft) or are pieces of their own (join hard: a robot). "
            "In apply_scene: \"make\": {\"body\": joints, ...}. Read tool_help topic 'bodies' first.";
        c.input_schema = json::parse(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Body\"."},
                "joints": {"type": "object", "description": "By name, all at rest: {\"Hips\": {\"at\": [0, 0, 1], \"size\": [0.34, 0.24, 0.2], \"color\": \"#c0392b\"}, \"Knee.L\": {\"from\": \"Hips\", \"at\": [0.1, 0, 0.5], \"size\": 0.11}}. at: its middle [x, y, z]; from: the joint it hangs from (all but one); size: how thick it is there, across [x, y, z] or one number; the body runs from joint to joint and from size to size. Names ending in .L are made on the right too; say \"Knee.R\" only for what differs. Also: turn [x, y, z] degrees, turns all that hangs from it (poses); color, fur (length in meters), roughness, metallic: go on to the joints that hang from it until another is given; fade: how softly its color takes over, 0 a sharp edge (a sleeve) to 1; glow; round 1 to 0 (box); join soft or hard; limb: thickness of a straight part from the joint before (rods, robots); limb_color; blend: how widely it flows into a joint it branches from, default 1."},
                "marks": {"type": "array", "items": {"type": "object"}, "description": "Areas of other color or fur, painted in order: {\"on\": joint, \"at\": [x, y, z] or a path of points, \"size\", \"turn\", \"soft\": edge 0 to 1, \"color\", \"fur\"}. All within that ellipsoid of the skin takes it. Off the middle it is on both sides (mirror false: not)."},
                "carve": {"type": "array", "items": {"type": "object"}, "description": "Hollows, the same way: mouth, nostrils, ears, panel gaps: {\"on\", \"at\", \"size\", \"turn\", \"soft\"}."},
                "eyes": {"type": "array", "items": {"type": "object"}, "description": "{\"on\": \"Head\", \"at\": the eyeball's middle, \"size\": its width, \"look\": direction, \"color\", \"iris\": share 0.8, \"open\": 0.7 (0: a bare ball without lids), \"tilt\": degrees the outer corner is up, \"pupil\": round or slit}; the other side is made too."},
                "webs": {"type": "array", "items": {"type": "object"}, "description": "Thin skin stretched between joints, a fan from the first: wings, fins, webbed feet: {\"joints\": [\"Wrist.L\", \"Finger 1.L\", \"Finger 2.L\", \"Hips\"], \"thick\": meters, \"color\"}; the other side is made too."},
                "fur": {"type": "object", "description": "How it lies where joints or marks have fur: strands (to 150000), lift 0 flat to 1 up, clump, droop, tips (lighter, below 0 darker), random, flow_from: the joint it lies away from (the nose)."},
                "join": {"type": "string", "enum": ["soft", "hard"], "description": "For joints that do not say. Default soft."},
                "bones": {"type": "boolean", "description": "Also a bone for each joint, \"<name> <joint>\", that turns what hangs from it: for pose_bones, clips and games. Default false: joints' 'turn' poses it without."},
                "detail": {"type": "number", "description": "Meters between points of the skin. Default 1/330 of its length."},
                "triangles": {"type": "integer", "description": "At most so many in the skin, for games."},
                "mottle": {"type": "number", "description": "Uneven color, 0 to 1. Default 0."},
                "seed": {"type": "integer"},)") +
                                      kTransformProperties + R"(
            },
            "required": ["joints"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::string name = optional_string(args, "name").value_or("Body");
            if (name.empty()) fail("'name' must not be empty");
            const std::shared_ptr<const Made> body = made_body(args);
            Object root;
            root.name = name;
            root.kind = "body";
            root.mesh = body->skin;
            apply_transform_args(root.transform, args);
            const ObjectId id = scene.add(std::move(root));
            put_on(scene, id, *body);
            json result = told(scene, id, *body);
            result["created"] = describe(scene, *scene.find(id));
            return CommandResult::success(std::move(result));
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "try_values";
        c.description =
            "Choose by eye instead of guessing numbers: one picture of up to nine numbered small versions of the scene with other values, for proportions, a face, a pose, colors, light, a camera. "
            "Number 1 is the scene as it is. The scene stays as it is until you pick.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "vary": {"type": "object", "description": "The values to try, by a name of your own: {\"ear\": {\"from\": 0.05, \"to\": 0.12}, \"coat\": [\"#a4501c\", \"#8a3a10\"]}. from and to can be numbers, colors or [x, y, z]. A name in apply_scene's 'vars' changes that. One to three at once are easiest to judge."},
                "change": {"type": "object", "description": "apply_scene's arguments with formulas of those names: {\"objects\": {\"Fox\": {\"make\": {\"body\": {\"Ear.L\": {\"size\": [\"=ear\", 0.02, \"=ear*1.6\"]}}}}}, \"environment\": {\"exposure\": \"=e\"}}. Not needed when they are 'vars'."},
                "view": {"type": "object", "description": "capture_view's arguments: {\"view\": \"front\", \"focus\": [\"Fox eyes\"]}. Default: the scene's camera, or perspective."},
                "count": {"type": "integer", "minimum": 2, "maximum": 9, "description": "Versions in the picture. Default 9."},
                "pick": {"type": "integer", "minimum": 1, "maximum": 9, "description": "Apply this number of the last picture (1: leave the scene as it is)."},
                "narrow": {"type": "boolean", "description": "With pick: then show the same values again, closer around the picked ones."}
            },
            "additionalProperties": false
        })");
        c.solves = true;
        const auto last = std::make_shared<Trial>();
        c.run = [&processor, last](Scene& scene, const json& args) {
            const CommandSpec* apply = processor.find("apply_scene");
            const CommandSpec* look = processor.find("capture_view");
            if (apply == nullptr || look == nullptr) return CommandResult::failure("there is no window to draw in");
            CommandResult result = CommandResult::success(json::object());
            Trial trial;
            const bool narrow = args.value("narrow", false);
            bool changed = false;
            if (const auto pick = optional_integer(args, "pick")) {
                if (last->versions.empty()) fail("there is no picture to pick from yet: give 'vary' and 'change'");
                if (*pick < 1 || *pick > static_cast<int>(last->versions.size()) + 1) fail("'pick' must be a number of the last picture, 1 to " + std::to_string(last->versions.size() + 1));
                result.data["picked"] = *pick;
                trial = *last;
                if (*pick > 1) {
                    const json values = last->versions[static_cast<std::size_t>(*pick) - 2];
                    json document = document_for(*last, values, scene);
                    document["capture"] = !narrow && !args.contains("vary") ? (last->view.empty() ? json(true) : last->view) : json(false);
                    CommandResult applied = apply->run(scene, document);
                    if (!applied.ok) return applied;
                    for (const auto& [key, value] : applied.data.items()) result.data[key] = value;
                    result.images = std::move(applied.images);
                    result.data["values"] = values;
                    changed = true;
                    // Half as far to each side of what was picked.
                    for (auto& [name, range] : trial.vary.items()) {
                        if (!range.is_object()) {
                            range = json::array({values[name]});
                            continue;
                        }
                        const json a = range["from"], b = range["to"], v = values[name];
                        range["from"] = between(v, between(v, a, 0.5), 1.0);
                        range["to"] = between(v, between(v, b, 0.5), 1.0);
                    }
                }
                if (!narrow && !args.contains("vary")) {
                    result.unchanged = !changed;
                    last->versions.clear();
                    return result;
                }
            }
            if (args.contains("vary")) {
                trial = {};
                trial.vary = args.at("vary");
                trial.change = args.value("change", json::object());
                trial.view = args.value("view", json::object());
            } else if (!args.contains("pick")) {
                fail("give 'vary' (and 'change'), or 'pick' a number of the last picture");
            }
            if (args.contains("view")) trial.view = args.at("view");
            const json vars = scene_vars(scene);
            for (const auto& [name, unused] : trial.vary.items()) {
                if (trial.change.empty() && !vars.contains(name)) fail("'" + name + "' is not one of the scene's 'vars': say in 'change' what it changes, with formulas such as \"=" + name + "\"");
            }
            trial.versions = versions_of(trial.vary, optional_integer(args, "count").value_or(9));
            json view = trial.view;
            if (!view.contains("view") && !view.contains("camera")) view["view"] = scene.active_camera() != nullptr && !view.contains("focus") ? "camera" : "perspective";
            view["width"] = view["height"] = kDrawn;
            if (const std::string problem = check_arguments(look->input_schema, view, look->quiet_properties); !problem.empty()) fail("'view': " + problem);

            // What is looked at stays in one place, however it changes: all pictures frame the box it fills now.
            std::shared_ptr<const Mesh> frame;
            if (view.contains("focus") && view["focus"].is_array()) {
                Bounds all;
                for (const json& name : view["focus"]) {
                    const Object* o = name.is_string() ? scene.find_by_name(name.get<std::string>()) : nullptr;
                    if (o == nullptr) fail("'view': 'focus' names no object " + name.dump());
                    if (const Bounds b = scene.world_bounds(*o); !b.empty) all.expand(b);
                }
                if (!all.empty) {
                    auto box = std::make_shared<Mesh>();
                    box->positions = {all.min, all.max, {all.min.x, all.max.y, all.max.z}};
                    box->normals.assign(3, glm::vec3(0, 0, 1));
                    box->indices = {0, 1, 2};
                    frame = box;
                }
            }

            json table = json::array({{{"number", 1}, {"values", "as it is"}}});
            std::vector<std::vector<std::uint8_t>> pictures;
            const DraftBodies draft;
            const auto draw = [&](Scene& shown) {
                json seen = view;
                if (frame) {
                    Object box;
                    box.name = "what is looked at";
                    box.mesh = frame;
                    box.visible = false;
                    seen["focus"] = json::array({shown.find(shown.add(std::move(box)))->name});
                }
                CommandResult picture = look->run(shown, seen);
                if (!picture.ok) fail(picture.data.value("error", "it could not be drawn"));
                int w = 0, h = 0;
                std::vector<std::uint8_t> rgb = pixels_of(picture.images.at(0), w, h);
                pictures.push_back(std::move(rgb));
            };
            {
                Scene now = scene;
                ops::evaluate_modifiers(now);
                draw(now);
            }
            for (const json& values : trial.versions) {
                Scene version = scene;
                json document = document_for(trial, values, version);
                document["capture"] = false;
                if (const std::string problem = check_arguments(apply->input_schema, document, apply->quiet_properties); !problem.empty()) fail("'change': " + problem);
                const CommandResult applied = apply->run(version, document);
                if (!applied.ok) fail(applied.data.value("error", "a version could not be made"));
                draw(version);
                table.push_back({{"number", pictures.size()}, {"values", values}});
            }
            // Shown closely where the versions differ; the first is drawn finer, so only the others say where.
            const std::vector<std::vector<std::uint8_t>> others(pictures.begin() + 1, pictures.end());
            const std::array<int, 3> square = others.size() > 1 ? where_they_differ(others, kDrawn) : std::array<int, 3>{0, 0, kDrawn};
            for (std::size_t k = 0; k < pictures.size(); ++k) {
                pictures[k] = cut_out(pictures[k], kDrawn, square);
                write_number(pictures[k], kTile, kTile, static_cast<int>(k) + 1);
            }
            int w = 0, h = 0;
            const std::vector<std::uint8_t> sheet = contact_sheet(pictures, kTile, kTile, w, h);
            result.images = {{"image/png", io::encode_png_rgb(w, h, sheet.data())}};
            result.data["versions"] = std::move(table);
            result.data["next"] = "look at them, then {\"pick\": number}, with \"narrow\": true to go on closer around it, or other 'vary' if none is right";
            result.unchanged = !changed;
            *last = std::move(trial);
            return result;
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
