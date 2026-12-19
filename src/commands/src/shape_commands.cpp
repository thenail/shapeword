// Shape keys: other shapes for a mesh (a smile, a blink, a bulge, a dent), blended in by weights that
// can be keyed and played in clips.

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument(message);
}

float round4(float v) {
    return std::round(v * 10000.0f) / 10000.0f;
}

constexpr std::size_t kMaxKeys = 1000;
constexpr float kMaxWeight = 10.0f;  // Blender's slider allows -10 to 10

// Smooth vertex normals from the faces around each vertex of an indexed mesh (vertices split at
// hard edges stay split, so the edge stays hard).
std::vector<glm::vec3> face_normals(const Mesh& mesh) {
    std::vector<glm::vec3> normals(mesh.positions.size(), glm::vec3(0.0f));
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::uint32_t a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        const glm::vec3 face = glm::cross(mesh.positions[b] - mesh.positions[a], mesh.positions[c] - mesh.positions[a]);
        normals[a] += face;
        normals[b] += face;
        normals[c] += face;
    }
    for (glm::vec3& n : normals) {
        const float length = glm::length(n);
        n = length > 1e-20f ? n / length : glm::vec3(0.0f);
    }
    return normals;
}

// A key that takes `base` to `target` (same vertices), normals included.
ShapeKey key_between(const std::string& name, const Mesh& base, const Mesh& target) {
    ShapeKey key;
    key.name = name;
    key.offsets.resize(base.positions.size());
    for (std::size_t v = 0; v < base.positions.size(); ++v) key.offsets[v] = target.positions[v] - base.positions[v];
    if (base.normals.size() == base.positions.size() && target.normals.size() == base.normals.size()) {
        key.normal_offsets.resize(base.normals.size());
        for (std::size_t v = 0; v < base.normals.size(); ++v) key.normal_offsets[v] = target.normals[v] - base.normals[v];
    }
    return key;
}

std::string key_list(const ShapeKeys* keys) {
    if (keys == nullptr || keys->keys.empty()) return "it has none";
    std::string list;
    for (std::size_t i = 0; i < keys->keys.size() && i < 20; ++i) list += (i ? ", '" : "'") + keys->keys[i].name + "'";
    return "it has " + list;
}

// The object's shape keys with one more (or one replaced), its weight `value`.
void put_key(Object& object, ShapeKey key, float value) {
    auto keys = std::make_shared<ShapeKeys>(object.shapes ? *object.shapes : ShapeKeys{});
    keys->vertices = key.offsets.size();
    std::vector<float> values = object.shape_values;
    values.resize(keys->keys.size(), 0.0f);
    const std::size_t at = keys->index_of(key.name);
    if (at < keys->keys.size()) {
        keys->keys[at] = std::move(key);
        values[at] = value;
    } else {
        if (keys->keys.size() >= kMaxKeys) fail("an object can have at most 1000 shape keys");
        keys->keys.push_back(std::move(key));
        values.push_back(value);
    }
    object.shapes = std::move(keys);
    object.shape_values = std::move(values);
}

float weight_arg(const json& value, const std::string& what) {
    if (!value.is_number()) fail(what + " must be a number");
    const float w = value.get<float>();
    if (!std::isfinite(w) || w < -kMaxWeight || w > kMaxWeight) fail(what + " must be between -10 and 10 (1 is the whole shape)");
    return w;
}

}  // namespace

void register_shape_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_shape_key";
        c.description =
            "Give a mesh another shape it can blend into: a smile, a blink, a breath, a bulge, a dent, a door "
            "panel pushed in. Shape keys (Blender's name; glTF calls them morph targets) are offsets of the "
            "mesh's vertices, blended in by a weight (set_shape_key; 1 is the whole shape, 0.5 half, keys add "
            "up) that can be keyed and played in clips. Make one from deformer modifiers (from_modifiers: "
            "add a displace, bend, twist or taper modifier, then turn it into a key: the modifier is set to "
            "do nothing and the key, at weight 1, keeps the look), from another object with the same vertices "
            "(from_object: a duplicate reshaped with edit_faces move or scale, or any change that keeps "
            "the vertex count), or by pulling the surface near a point "
            "(pull: a soft bulge or dent, like Blender's proportional editing). Keys are made for the shape "
            "after the modifiers and before bones bend it, so they work on skinned characters too. "
            "delete: true removes a key.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The mesh."},
                "key": {"type": "string", "description": "The shape key's name, e.g. \"Smile\". An existing key of that name is replaced."},
                "from_modifiers": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                                   "description": "Deformer modifiers (bend, twist, taper, displace; by name, as get_scene lists them) whose change becomes the key; they stay, set to do nothing."},
                "from_object": {"type": "string", "description": "Another mesh with the same number of vertices: its shape (in its own space, as Blender's Join as Shapes) is the key."},
                "pull": {"type": "object",
                         "properties": {
                             "at": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Center, in the world."},
                             "radius": {"type": "number", "exclusiveMinimum": 0, "description": "How far the pull reaches, in meters; it fades smoothly to nothing there."},
                             "by": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "How far the center moves, in the world (meters)."}
                         },
                         "required": ["at", "radius", "by"], "additionalProperties": false,
                         "description": "Move the surface near a point: vertices at 'at' move by 'by', those further away less, those beyond 'radius' not at all."},
                "value": {"type": "number", "minimum": -10, "maximum": 10, "description": "The key's weight to start with. Default 1 from_modifiers (the object looks the same), else 0."},
                "delete": {"type": "boolean", "description": "Remove the key 'key' instead, with its keyframes."}
            },
            "required": ["name", "key"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& target = require_object(scene, required_string(args, "name"));
            const ObjectId id = target.id;
            const std::string key_name = required_string(args, "key");
            if (key_name.empty() || key_name.size() > 200) fail("'key' must be 1 to 200 characters");
            if (target.type != ObjectType::Mesh) fail("'" + target.name + "' is not a mesh, so it has no shape keys");
            if (args.contains("delete")) {
                if (!args.at("delete").is_boolean()) fail("'delete' must be true or false");
                if (args.at("delete").get<bool>()) {
                    if (!target.shapes || target.shapes->index_of(key_name) >= target.shapes->keys.size()) {
                        fail("'" + target.name + "' has no shape key '" + key_name + "'; " + key_list(target.shapes.get()));
                    }
                    auto keys = std::make_shared<ShapeKeys>(*target.shapes);
                    const std::size_t at = keys->index_of(key_name);
                    keys->keys.erase(keys->keys.begin() + static_cast<std::ptrdiff_t>(at));
                    std::vector<float> values = target.shape_values;
                    values.resize(target.shapes->keys.size(), 0.0f);
                    values.erase(values.begin() + static_cast<std::ptrdiff_t>(at));
                    target.animation.shapes.erase(key_name);
                    if (keys->keys.empty()) {
                        target.shapes.reset();
                        values.clear();
                    } else {
                        target.shapes = std::move(keys);
                    }
                    target.shape_values = std::move(values);
                    return CommandResult::success({{"deleted", key_name}, {"updated", describe(scene, *scene.find(id))}});
                }
            }
            const int sources = static_cast<int>(args.contains("from_modifiers")) + static_cast<int>(args.contains("from_object")) +
                                static_cast<int>(args.contains("pull"));
            if (sources != 1) fail("give one of 'from_modifiers', 'from_object' or 'pull'");

            ops::evaluate_modifiers(scene);
            Object& o = *scene.find(id);
            if (!o.unskinned_mesh() || o.unskinned_mesh()->positions.empty()) fail("'" + o.name + "' has no shape");
            const auto base = o.unskinned_mesh();
            json result = json::object();
            float value = 0.0f;

            if (args.contains("from_modifiers")) {
                const std::vector<std::string> names = required_names(args, "from_modifiers");
                std::vector<std::size_t> remove;
                for (const std::string& name : names) {
                    std::size_t found = o.modifiers.size();
                    for (std::size_t m = 0; m < o.modifiers.size(); ++m) {
                        if (o.modifiers[m].name == name) found = m;
                    }
                    if (found == o.modifiers.size()) {
                        std::string list;
                        for (const Modifier& m : o.modifiers) list += (list.empty() ? "'" : ", '") + m.name + "'";
                        fail("'" + o.name + "' has no modifier '" + name + "'" + (list.empty() ? std::string("; it has none") : "; it has " + list));
                    }
                    if (std::find(remove.begin(), remove.end(), found) == remove.end()) remove.push_back(found);
                }
                // The shape with them doing nothing, worked out on a copy. They stay that way (rather
                // than go) because bend, twist and taper add rows of vertices to curve smoothly, which
                // the key needs to keep.
                Scene without = scene;
                Object& copy = *without.find(id);
                for (const std::size_t m : remove) {
                    Modifier& mod = copy.modifiers[m];
                    switch (mod.type) {
                        case ModifierType::Bend:
                        case ModifierType::Twist: mod.deform_angle = 0.0f; break;
                        case ModifierType::Taper: mod.taper = 1.0f; break;
                        case ModifierType::Displace: mod.strength = 0.0f; break;
                        default:
                            fail("'" + mod.name + "' is a " + to_string(mod.type) +
                                 " modifier; only the deformers bend, twist, taper and displace can become shape keys");
                    }
                }
                ops::evaluate_modifiers(without);
                const auto plain = without.find(id)->unskinned_mesh();
                if (!plain || plain->positions.size() != base->positions.size()) {
                    fail("with those modifiers doing nothing '" + o.name + "' has " + std::to_string(plain ? plain->positions.size() : 0) +
                         " vertices instead of " + std::to_string(base->positions.size()) +
                         ", so the change cannot be a shape key (a modifier after them adds or cuts geometry depending on the shape)");
                }
                ShapeKey key = key_between(key_name, *plain, *base);
                value = 1.0f;
                o.modifiers = copy.modifiers;
                ops::evaluate_modifiers(scene);
                Object& now = *scene.find(id);
                if (now.shapes && !now.shapes->fits(*plain)) {
                    now.shapes.reset();
                    now.shape_values.clear();
                    result["note"] = "its earlier shape keys no longer fitted and were removed";
                }
                if (args.contains("value")) value = weight_arg(args.at("value"), "'value'");
                put_key(now, std::move(key), value);
                result["modifiers_at_zero"] = names;
                result["note_on_modifiers"] = "those modifiers now do nothing (the key does it); leave them, as they keep the vertices the key needs";
            } else if (args.contains("from_object")) {
                const Object& source = require_object(scene, required_string(args, "from_object"));
                if (source.id == id) fail("'from_object' must be another object");
                const auto shape = source.unskinned_mesh();
                if (!shape || shape->positions.size() != base->positions.size()) {
                    fail("'" + source.name + "' has " + std::to_string(shape ? shape->positions.size() : 0) + " vertices and '" + o.name +
                         "' has " + std::to_string(base->positions.size()) +
                         ": a shape key needs the same vertices (a duplicate changed only by moving, scaling or deforming)");
                }
                if (args.contains("value")) value = weight_arg(args.at("value"), "'value'");
                put_key(o, key_between(key_name, *base, *shape), value);
                if (source.visible) result["note"] = "'" + source.name + "' is still in the scene: hide or delete it if it was only the shape";
            } else {
                const json& pull = args.at("pull");
                if (!pull.is_object()) fail("'pull' must be an object with 'at', 'by' and 'radius'");
                const std::optional<glm::vec3> at_arg = optional_vec3(pull, "at"), by_arg = optional_vec3(pull, "by");
                const std::optional<float> radius_arg = optional_number(pull, "radius");
                if (!at_arg || !by_arg || !radius_arg) fail("'pull' needs 'at', 'by' and 'radius'");
                const glm::vec3 at = *at_arg, by = *by_arg;
                const float radius = *radius_arg;
                if (!(radius > 0.0f) || !std::isfinite(radius)) fail("'radius' must be more than 0");
                const glm::mat4 world = scene.world_matrix(o);
                const glm::mat3 linear(world);
                if (std::abs(glm::determinant(linear)) < 1e-12f) fail("'" + o.name + "' is scaled to nothing");
                const glm::vec3 local_by = glm::inverse(linear) * by;
                Mesh moved = *base;
                std::size_t touched = 0;
                for (glm::vec3& p : moved.positions) {
                    const float d = glm::length(glm::vec3(world * glm::vec4(p, 1.0f)) - at);
                    if (d >= radius) continue;
                    const float t = 1.0f - d / radius;
                    p += (t * t * (3.0f - 2.0f * t)) * local_by;  // smooth falloff, as Blender's
                    ++touched;
                }
                if (touched == 0) fail("no vertex of '" + o.name + "' is within " + std::to_string(radius) + " m of 'at'");
                // The normals turn as the faces around them do.
                const std::vector<glm::vec3> before = face_normals(*base), after = face_normals(moved);
                for (std::size_t v = 0; v < moved.normals.size() && v < before.size(); ++v) moved.normals[v] = base->normals[v] + (after[v] - before[v]);
                if (args.contains("value")) value = weight_arg(args.at("value"), "'value'");
                put_key(o, key_between(key_name, *base, moved), value);
                result["moved_vertices"] = touched;
            }
            result["key"] = key_name;
            result["value"] = round4(value);
            result["updated"] = describe(scene, *scene.find(id));
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_shape_key";
        c.description =
            "Set how much of each shape key a mesh shows: 0 none, 1 the whole shape (a full smile), "
            "0.5 half; keys add up, and values beyond 0..1 exaggerate or reverse a shape. With 'time' the "
            "weights are keyframed instead (like set_keyframe), to make a blink, lip sync or a breathing "
            "chest; such keys go into clips with create_clip. Without 'time' they are the weights the mesh "
            "rests with. remove_keys deletes the keyframes of those keys.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The mesh."},
                "values": {"type": "object", "additionalProperties": {"type": "number", "minimum": -10, "maximum": 10},
                           "description": "Key name -> weight, e.g. {\"Smile\": 1, \"Blink\": 0}."},
                "time": {"type": "number", "minimum": 0, "description": "Keyframe the weights at this time in seconds."},
                "interpolation": {"type": "string", "enum": ["smooth", "linear", "step", "ease_in", "ease_out"], "description": "With 'time': how the weights move to the next key. Default smooth."},
                "remove_keys": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Delete the keyframes of these shape keys."}
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& o = require_object(scene, required_string(args, "name"));
            const ObjectId id = o.id;
            if (!o.shapes || o.shapes->keys.empty()) fail("'" + o.name + "' has no shape keys (create_shape_key makes them)");
            if (!args.contains("values") && !args.contains("remove_keys")) fail("give 'values' or 'remove_keys'");
            const auto require_key = [&](const std::string& name) {
                const std::size_t at = o.shapes->index_of(name);
                if (at >= o.shapes->keys.size()) fail("'" + o.name + "' has no shape key '" + name + "'; " + key_list(o.shapes.get()));
                return at;
            };
            json result = json::object();
            json warnings = json::array();
            if (args.contains("remove_keys")) {
                std::size_t removed = 0;
                for (const std::string& name : required_names(args, "remove_keys")) {
                    require_key(name);
                    const auto it = o.animation.shapes.find(name);
                    if (it == o.animation.shapes.end()) continue;
                    removed += it->second.size();
                    o.animation.shapes.erase(it);
                }
                result["removed_keyframes"] = removed;
            }
            if (args.contains("values")) {
                const json& values = args.at("values");
                if (!values.is_object() || values.empty()) fail("'values' must name at least one key with its weight");
                std::optional<float> time;
                if (args.contains("time")) {
                    time = optional_number(args, "time");
                    if (!(*time >= 0.0f) || *time > 3600.0f) fail("'time' must be from 0 to 3600 seconds");
                }
                Interpolation interpolation = Interpolation::Smooth;
                if (const std::optional<std::string> i = optional_string(args, "interpolation")) {
                    if (!time) fail("'interpolation' needs 'time'");
                    if (*i == "linear") interpolation = Interpolation::Linear;
                    else if (*i == "step") interpolation = Interpolation::Step;
                    else if (*i == "ease_in") interpolation = Interpolation::EaseIn;
                    else if (*i == "ease_out") interpolation = Interpolation::EaseOut;
                    else if (*i != "smooth") fail("'interpolation' must be smooth, linear, step, ease_in or ease_out");
                }
                o.shape_values.resize(o.shapes->keys.size(), 0.0f);
                for (const auto& [name, v] : values.items()) {
                    const std::size_t at = require_key(name);
                    const float w = weight_arg(v, "the weight of '" + name + "'");
                    if (time) {
                        std::vector<Keyframe>& keys = o.animation.shapes[name];
                        if (keys.size() >= 1'000'000) fail("too many keyframes");
                        set_keyframe(keys, Keyframe{*time, glm::vec3(w, 0.0f, 0.0f), interpolation});
                    } else {
                        o.shape_values[at] = w;
                        if (o.animation.shapes.count(name)) {
                            warnings.push_back("'" + name + "' has keyframes, which override this weight (remove_keys to drop them)");
                        }
                    }
                }
                if (time) result["animation_end"] = scene.animation_end();
            }
            if (!o.shapes_fit()) {
                warnings.push_back("the shape keys do not fit the shape any more (a modifier changed its vertices), so they do nothing");
            }
            if (!warnings.empty()) result["warnings"] = warnings;
            result["updated"] = describe(scene, *scene.find(id));
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
