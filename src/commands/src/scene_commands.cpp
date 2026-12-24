#include "scene_commands.hpp"

#include <algorithm>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "args.hpp"
#include "layout.hpp"
#include "recipes.hpp"
#include "relations.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/material_graph.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/scene_check.hpp"

namespace shapeword::detail {
namespace {

constexpr int kMaxSegments = 1024;
const glm::vec3 kDefaultColor(0.6038f);  // sRGB #cccccc

json schema(const char* text) {
    return json::parse(text);
}

// Geometry arguments each primitive accepts.
const std::map<std::string, std::set<std::string>>& primitive_parameters() {
    static const std::map<std::string, std::set<std::string>> parameters = {
        {"box", {"dimensions", "bevel", "bevel_segments"}},
        {"cube", {"size"}},
        {"plane", {"size"}},
        {"uv_sphere", {"radius", "segments", "rings"}},
        {"cylinder", {"radius", "depth", "segments"}},
        {"cone", {"radius", "depth", "segments"}},
        {"torus", {"major_radius", "minor_radius", "major_segments", "minor_segments"}},
    };
    return parameters;
}

std::string default_name(const std::string& shape) {
    if (shape == "uv_sphere") return "Sphere";
    std::string name = shape;
    name[0] = static_cast<char>(name[0] - 'a' + 'A');
    return name;
}

int segments_arg(const json& args, const char* key, int fallback) {
    const int value = optional_integer(args, key).value_or(fallback);
    if (value > kMaxSegments) {
        throw std::invalid_argument(std::string("'") + key + "' must be at most " + std::to_string(kMaxSegments));
    }
    return value;
}

Mesh build_primitive(const std::string& shape, const json& args) {
    const auto known = primitive_parameters().find(shape);
    if (known == primitive_parameters().end()) {
        throw std::invalid_argument("unknown shape '" + shape + "' (expected box, cube, plane, uv_sphere, cylinder, cone or torus)");
    }
    std::set<std::string> all;
    for (const auto& [name, keys] : primitive_parameters()) {
        all.insert(keys.begin(), keys.end());
    }
    for (const std::string& key : all) {
        if (args.contains(key) && known->second.count(key) == 0) {
            std::string accepted;
            for (const std::string& k : known->second) {
                accepted += (accepted.empty() ? "" : ", ") + k;
            }
            throw std::invalid_argument("'" + key + "' does not apply to a " + shape + " (it takes: " + accepted + ")");
        }
    }

    if (shape == "box") {
        return ops::make_box(optional_vec3(args, "dimensions").value_or(glm::vec3(2.0f)),
                             optional_number(args, "bevel").value_or(0.0f), optional_integer(args, "bevel_segments").value_or(4));
    }
    if (shape == "cube") return ops::make_cube(optional_number(args, "size").value_or(2.0f));
    if (shape == "plane") return ops::make_plane(optional_number(args, "size").value_or(2.0f));
    if (shape == "uv_sphere") {
        return ops::make_uv_sphere(optional_number(args, "radius").value_or(1.0f), segments_arg(args, "segments", 32),
                                   segments_arg(args, "rings", 16));
    }
    if (shape == "cylinder") {
        return ops::make_cylinder(optional_number(args, "radius").value_or(1.0f),
                                  optional_number(args, "depth").value_or(2.0f), segments_arg(args, "segments", 32));
    }
    if (shape == "cone") {
        return ops::make_cone(optional_number(args, "radius").value_or(1.0f),
                              optional_number(args, "depth").value_or(2.0f), segments_arg(args, "segments", 32));
    }
    return ops::make_torus(optional_number(args, "major_radius").value_or(1.0f),
                           optional_number(args, "minor_radius").value_or(0.25f),
                           segments_arg(args, "major_segments", 48), segments_arg(args, "minor_segments", 12));
}

constexpr std::size_t kListLimit = 150;  // objects get_scene lists in full before it asks for a filter

json scene_summary(const Scene& scene, const std::vector<const Object*>* only = nullptr, bool brief = false) {
    json objects = json::array();
    std::size_t listed = 0, matching = 0;
    std::optional<Scene> shown;  // posed once, for the bones
    for (const Object& o : scene.objects()) {
        if (only != nullptr && std::find(only->begin(), only->end(), &o) == only->end()) continue;
        ++matching;
        if (brief || (only == nullptr && listed >= kListLimit)) continue;
        if (o.type == ObjectType::Bone && !shown) shown.emplace(posed(scene, scene.time()));
        objects.push_back(object_to_json(o, scene, shown ? &*shown : nullptr));
        ++listed;
    }
    json result = {{"object_count", scene.objects().size()}};
    if (!brief) result["objects"] = objects;
    if (only != nullptr) result["matching"] = matching;
    if (!brief && only == nullptr && matching > listed) {
        result["truncated"] = "only the first " + std::to_string(listed) + " of " + std::to_string(matching) +
                              " objects are listed: filter with 'collection', 'names' or 'parent', or use 'summary'";
    }
    // Collections and big groups, so a large scene can be understood at a glance.
    std::map<std::string, std::pair<std::size_t, std::size_t>> collections;  // name -> (objects, visible)
    std::map<ObjectId, std::size_t> child_counts;
    std::map<std::string, std::size_t> kinds;
    for (const Object& o : scene.objects()) {
        if (!o.collection.empty()) {
            auto& c = collections[o.collection];
            ++c.first;
            c.second += o.visible ? 1 : 0;
        }
        if (o.parent != 0) ++child_counts[o.parent];
        ++kinds[o.kind.empty() ? to_string(o.type) : o.kind];
    }
    if (!collections.empty()) {
        json list = json::array();
        for (const auto& [name, counts] : collections) list.push_back({{"name", name}, {"objects", counts.first}, {"visible", counts.second}});
        result["collections"] = list;
    }
    if (brief) {
        result["kinds"] = kinds;
        json groups = json::array();
        for (const auto& [id, count] : child_counts) {
            if (const Object* parent = scene.find(id); parent != nullptr && count >= 5) groups.push_back({{"name", parent->name}, {"children", count}});
        }
        if (!groups.empty()) result["large_groups"] = groups;
    }
    result["environment"] = environment_to_json(scene.environment());
    if (const Object* camera = scene.active_camera()) result["active_camera"] = camera->name;
    result["time"] = scene.time();
    if (const float end = scene.animation_end(); end > 0.0f) result["animation_end"] = end;
    if (!scene.clips().empty()) result["clips"] = clips_to_json(scene);
    const Bounds bounds = scene.world_bounds();
    if (!bounds.empty) {
        result["bounds"] = {{"min", to_json(bounds.min)}, {"max", to_json(bounds.max)}};
    }
    return result;
}

}  // namespace

namespace {

// A name without the number copies get, or the one its maker gave it: "Leaf.012" is one of "Leaf", "Stem 3" of "Stem".
std::string without_number(const std::string& name) {
    const std::size_t end = name.find_last_not_of("0123456789");
    if (end != std::string::npos && end > 0 && end + 1 < name.size() && (name[end] == ' ' || name[end] == '_')) return name.substr(0, end);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || name.size() - dot < 4 || name.find_first_not_of("0123456789", dot + 1) != std::string::npos) return name;
    return name.substr(0, dot);
}

}  // namespace

std::vector<std::vector<const ops::SceneIssue*>> alike(const Scene& scene, const std::vector<const ops::SceneIssue*>& issues) {
    std::vector<std::vector<const ops::SceneIssue*>> groups;
    std::map<std::string, std::size_t> at;
    for (const ops::SceneIssue* issue : issues) {
        std::string key = issue->kind;
        for (const ObjectId id : issue->objects) {
            const Object* o = scene.find(id);
            key += '\n' + (o != nullptr ? without_number(o->name) : std::to_string(id));
        }
        const auto [it, fresh] = at.emplace(std::move(key), groups.size());
        if (fresh) groups.emplace_back();
        groups[it->second].push_back(issue);
    }
    return groups;
}

std::string message_of(const Scene& scene, const std::vector<const ops::SceneIssue*>& group) {
    constexpr std::size_t kNamed = 3;
    std::string out = group.front()->message;
    if (group.size() == 1) return out;
    out += ". The same goes for " + std::to_string(group.size() - 1) + " more like it: ";
    for (std::size_t i = 1; i < group.size() && i <= kNamed; ++i) {
        std::string names;
        for (const ObjectId id : group[i]->objects) {
            const Object* o = scene.find(id);
            const std::vector<ObjectId>& first = group.front()->objects;
            if (o == nullptr || std::find(first.begin(), first.end(), id) != first.end()) continue;  // in the message already
            names += (names.empty() ? "'" : " with '") + o->name + "'";
        }
        if (names.empty()) names = "the same two the other way round";
        out += (i > 1 ? ", " : "") + names;
    }
    if (group.size() - 1 > kNamed) out += " and " + std::to_string(group.size() - 1 - kNamed) + " others";
    return out;
}

void register_scene_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "check_scene";
        c.description =
            "Look for mistakes that are hard to see: faces of two objects in the same plane (they flicker, "
            "'z-fighting', in viewers and in Blender), objects floating a little above what they should stand on, "
            "objects hidden completely inside others or partly buried under terrain, lights and cameras inside "
            "objects (a lamp inside an opaque shade or bulb gives no light), glass without thickness, two objects that run deep into each other ("
            "'intersecting'), something standing on legs or a base that would tip over ('tips_over'), a stem, straw or spoon that goes through "
            "the side of what it stands in ('pierces'), and an "
            "active camera whose view is mostly filled by one object right in front of it. Each issue names the "
            "objects and how to fix it. apply_scene (with its picture), capture_view, render_image and export_gltf report these as warnings too, each the first time only; "
            "call this after building a scene, or to see the full list.";
        c.input_schema = schema(R"({"type": "object", "properties": {}, "additionalProperties": false})");
        c.read_only = true;
        c.run = [](Scene& scene, const json&) {
            ops::SceneCheck check = ops::check_scene(scene, kCheckedIssues);
            if (const Object* camera = scene.active_camera()) {
                if (auto issue = ops::check_view(scene, *camera, 4.0f / 3.0f)) check.issues.push_back(std::move(*issue));
            }
            json issues = json::array();
            std::vector<const ops::SceneIssue*> all;
            for (const ops::SceneIssue& issue : check.issues) all.push_back(&issue);
            for (const auto& group : alike(scene, all)) {
                json objects = json::array();
                for (const ObjectId id : group.front()->objects) {
                    if (const Object* o = scene.find(id)) objects.push_back(o->name);
                }
                json entry = {{"kind", group.front()->kind}, {"objects", objects}, {"message", message_of(scene, group)}};
                if (group.size() > 1) entry["times"] = group.size();
                issues.push_back(std::move(entry));
            }
            json result = {{"issues", issues}, {"count", all.size()}};
            if (!check.complete) result["note"] = "the scene is large: only part of it was checked";
            if (issues.empty()) result["message"] = "no problems found";
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "get_scene";
        c.description =
            "List every object in the scene with its name, kind, location, rotation, scale, material and "
            "world-space dimensions, plus the bounds of the whole scene. Call this first to see what exists, "
            "and whenever you need exact positions or sizes. In large scenes list only what you need: "
            "'collection', 'names' or 'parent' (an object's children) filter the list, and 'summary' gives "
            "just counts by collection, kind and group. Without a filter at most 150 objects are listed.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "List only these objects, each with the recipe that made it and its relations (see set_recipe, set_relations)."},
                "collection": {"type": "string", "description": "List only the objects in this collection."},
                "parent": {"type": "string", "description": "List only this object's children."},
                "summary": {"type": "boolean", "description": "Counts only, no object details. Default false."}
            },
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [&processor](Scene& scene, const json& args) {
            std::vector<const Object*> only;
            const bool filtered = args.contains("names") || args.contains("collection") || args.contains("parent");
            if (args.contains("names") || args.contains("collection")) {
                for (const ObjectId id : target_objects(scene, args, false)) only.push_back(scene.find(id));
            }
            if (auto parent = optional_string(args, "parent")) {
                const Object& p = require_object(scene, *parent);
                for (const ObjectId id : scene.children(p.id)) {
                    const Object* child = scene.find(id);
                    if (std::find(only.begin(), only.end(), child) == only.end()) only.push_back(child);
                }
            }
            bool brief = false;
            if (args.contains("summary")) {
                if (!args.at("summary").is_boolean()) throw std::invalid_argument("'summary' must be true or false");
                brief = args.at("summary").get<bool>();
            }
            json summary = scene_summary(scene, filtered ? &only : nullptr, brief);
            if (args.contains("names") && summary.contains("objects") && summary["objects"].is_array()) {
                for (json& listed : summary["objects"]) {
                    const Object* object = scene.find_by_name(listed.value("name", ""));
                    if (object != nullptr && object->recipe_holds()) listed["recipe"] = recipe_to_json(*object);
                    if (object != nullptr && object->scatter) {
                        if (json arguments = scatter_arguments(scene, *object); !arguments.is_null()) listed["recipe"] = {{"tool", "scatter_objects"}, {"arguments", std::move(arguments)}};
                    }
                    if (object != nullptr && !object->relations.empty()) listed["relations"] = relations_to_json(scene, *object);
                }
            }
            if (!processor.scene_file().empty()) {
                const std::u8string file = processor.scene_file().u8string();
                summary["file"] = std::string(file.begin(), file.end());
            }
            summary["unsaved_changes"] = processor.unsaved_changes();
            return CommandResult::success(summary);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_primitive";
        c.description =
            "Add a primitive shape to the scene. Shapes are centered on their location and use Blender's default "
            "sizes: cube and plane size 2 (so a default cube spans -1..1), sphere radius 1, cylinder and cone "
            "radius 1 and depth 2 along Z, torus major radius 1 and minor radius 0.25 lying in the XY plane. "
            "A box has separate X, Y and Z dimensions and can have rounded edges (bevel), which looks far more "
            "realistic for furniture, devices and buildings than a sharp cube. "
            "To rest it on the ground or on an object use set_relations 'on' or place_on; do not work out z. Pass only the size "
            "arguments that belong to the chosen shape. Returns the created object; its name may get a suffix "
            "such as .001 if the name is taken.";
        c.input_schema = schema((std::string(R"({
            "type": "object",
            "properties": {
                "shape": {"type": "string", "enum": ["box", "cube", "plane", "uv_sphere", "cylinder", "cone", "torus"]},
                "name": {"type": "string", "description": "Object name. Defaults to the shape name, e.g. \"Cube\"."},
                "dimensions": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                               "description": "box: [x, y, z] size in meters. Default [2, 2, 2]."},
                "bevel": {"type": "number", "description": "box: radius of the rounded edges in meters, at most half the smallest dimension. Default 0 (sharp)."},
                "bevel_segments": {"type": "integer", "description": "box: smoothness of the rounding, 1 gives a chamfer. Default 4."},
                "size": {"type": "number", "description": "cube, plane: edge length in meters. Default 2."},
                "radius": {"type": "number", "description": "uv_sphere, cylinder, cone: radius in meters. Default 1."},
                "depth": {"type": "number", "description": "cylinder, cone: height along Z in meters. Default 2."},
                "segments": {"type": "integer", "description": "uv_sphere, cylinder, cone: divisions around Z. Default 32."},
                "rings": {"type": "integer", "description": "uv_sphere: divisions from pole to pole. Default 16."},
                "major_radius": {"type": "number", "description": "torus: distance from center to tube center. Default 1."},
                "minor_radius": {"type": "number", "description": "torus: tube radius. Default 0.25."},
                "major_segments": {"type": "integer", "description": "torus: divisions around the ring. Default 48."},
                "minor_segments": {"type": "integer", "description": "torus: divisions around the tube. Default 12."},
                )") + kCreationMaterialProperties + "," +
                                 kTransformProperties + R"(
            },
            "required": ["shape"],
            "additionalProperties": false
        })")
                                    .c_str());
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            const std::string shape = required_string(args, "shape");
            Object object;
            object.mesh = std::make_shared<const Mesh>(build_primitive(shape, args));
            object.kind = shape;
            object.name = optional_string(args, "name").value_or(default_name(shape));
            if (object.name.empty()) {
                throw std::invalid_argument("'name' must not be empty");
            }
            object.material.base_color = kDefaultColor;
            apply_material_args(object.material, args);
            apply_transform_args(object.transform, args);
            const ObjectId id = scene.add(std::move(object));
            return CommandResult::success({{"created", describe(scene, *scene.find(id))}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_transform";
        c.description =
            "Set an object's location, rotation and/or scale. Values are absolute, not relative; arguments you "
            "leave out keep their current value. Aim lights and cameras with 'look_at'.";
        c.input_schema = schema((std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Name of the object to change."},)") +
                                 kTransformProperties + "," + kLookAtProperty + R"(
            },
            "required": ["name"],
            "additionalProperties": false
        })")
                                    .c_str());
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const bool moved = apply_transform_args(object.transform, args);
            if (!apply_look_at(scene, object, args) && !moved) {
                throw std::invalid_argument("give at least one of 'location', 'rotation', 'scale' or 'look_at'");
            }
            CommandResult result = CommandResult::success({{"updated", describe(scene, object)}});
            json warnings = json::array();
            if (const std::string advice = skeleton_elsewhere(scene, object); !advice.empty()) warnings.push_back(advice);
            for (auto [name, keys] : {std::pair{"location", &object.animation.location},
                                      std::pair{"rotation", &object.animation.rotation},
                                      std::pair{"scale", &object.animation.scale}}) {
                const bool changed = args.contains(name) || (std::string_view(name) == "rotation" && args.contains("look_at"));
                if (changed && !keys->empty()) {
                    warnings.push_back("'" + object.name + "' has " + name +
                                       " keyframes, which override this value; use set_keyframe to change the animation");
                }
            }
            const Animation& a = object.animation;
            if (args.contains("location") && a.has_path()) {
                warnings.push_back("'" + object.name + "' follows a path, which sets its location; change the path with follow_path");
            }
            const bool turned = args.contains("rotation") || args.contains("look_at");
            if (turned && a.track != 0) {
                warnings.push_back("'" + object.name + "' tracks an object, which sets its rotation; stop it with track_object stop: true");
            } else if (turned && a.has_path() && a.path.orient) {
                warnings.push_back("'" + object.name + "' faces along its path, which sets its rotation; follow_path orient: false keeps its own");
            }
            if (!warnings.empty()) result.data["warnings"] = warnings;
            return result;
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_material";
        c.description =
            "Set the surface of one or more objects: base color, roughness, metallic, a pattern (wood, "
            "marble, bricks, tiles, checker, stripes, noise), a glow (emission) and/or glass (transmission, ior). "
            "Arguments you leave out keep their current value. Typical values: polished metal roughness 0.2 "
            "metallic 1; brushed metal 0.4 / 1; glossy plastic or paint 0.25 / 0; wood 0.6 / 0; rubber or "
            "fabric 0.9 / 0; clear glass transmission 1 roughness 0.02 ior 1.5; water transmission 1 ior 1.33; "
            "a light panel emission '#FFF4E0' emission_strength 10. volume_density turns an object into smoke, a "
            "cloud, mist or fire (a ball with volume_noise 1 is a cloud), or with transmission into glass filled with a "
            "tinted liquid.";
        c.input_schema = schema((std::string(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                          "description": "Names of the objects to change."},)") +
                                 kMaterialProperties + R"(
            },
            "required": ["names"],
            "additionalProperties": false
        })")
                                    .c_str());
        c.run = [](Scene& scene, const json& args) {
            const std::vector<std::string> names = required_names(args, "names");
            json updated = json::array();
            json warnings = json::array();
            for (const std::string& name : names) {
                Object& object = require_object(scene, name);
                if (object.type != ObjectType::Mesh) {
                    throw std::invalid_argument("'" + name + "' is a " + to_string(object.type) +
                                                " and has no surface; use set_light or set_camera");
                }
                if (!apply_material_args(object.material, args)) {
                    throw std::invalid_argument("give at least one of 'material', 'graph', 'color', 'roughness', 'metallic', 'emission', 'transmission' or the pattern settings");
                }
                if (object.material.is_volume() && object.shown_mesh() && !ops::is_closed(*object.shown_mesh())) {
                    warnings.push_back("'" + name + "' is open (like a plane), so it has no inside to fill: give a volume a closed "
                                       "shape such as a cube or a ball");
                }
                updated.push_back(describe(scene, object));
            }
            json result = {{"updated", updated}};
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "get_material";
        c.description =
            "Open a material as a node graph to change and give back with set_material 'graph': an object's (name) or a "
            "preset's (material: brick, oak, marble, ...). Every preset is a graph you can start from. A graph is "
            "{\"coordinates\": box|object|world|uv, \"scale\": meters per repeat (box), \"nodes\": {name: {\"type\": ..., inputs}}, "
            "\"output\": {...}}. box (default) lays the graph on each side of the object as patterns are, tiling every 'scale' "
            "meters (noise, voronoi and patterns tile with it); object and world are positions in meters (object moves with it); "
            "uv the mesh's own texture coordinates. A node input is a number, a color (\"#rrggbb\" or linear [r, g, b]) or "
            "another node's name, \"node\" for its first output or \"node.output\"; a vector input left out reads the "
            "coordinates. Outputs: base_color, roughness, metallic, bump (a height 0..1: 1 top, 0 grooves) with bump_depth in "
            "meters, emission (times emission_strength), alpha (with alpha_mode mask or blend); as plain numbers also "
            "transmission, ior, subsurface, subsurface_radius. Example, weathered stone: {\"coordinates\": \"object\", "
            "\"nodes\": {\"n\": {\"type\": \"noise\", \"scale\": 3, \"detail\": 5}, \"c\": {\"type\": \"color_ramp\", "
            "\"fac\": \"n\", \"stops\": [[0.35, \"#4a4640\"], [0.65, \"#a09a90\"]]}}, \"output\": {\"base_color\": \"c\", "
            "\"roughness\": 0.8, \"bump\": \"n\", \"bump_depth\": 0.004}}. Nodes:\n" +
            ops::material_graph_reference();
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "An object whose material to open."},
                "material": {"type": "string", "description": "A preset to open instead (the names set_material's 'material' takes)."}
            },
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [](Scene& scene, const json& args) {
            const std::optional<std::string> name = optional_string(args, "name");
            const std::optional<std::string> preset = optional_string(args, "material");
            if (name.has_value() == preset.has_value()) throw std::invalid_argument("give either 'name' (an object) or 'material' (a preset)");
            if (preset) return CommandResult::success({{"material", *preset}, {"graph", material_graph_json(preset_material(*preset))}});
            const Object& object = require_object(scene, *name);
            if (object.type != ObjectType::Mesh) throw std::invalid_argument("'" + *name + "' is a " + to_string(object.type) + " and has no surface");
            json result = {{"name", object.name}, {"graph", material_graph_json(object.material)}};
            const Material& m = object.material;
            if (m.image || m.has_maps()) {
                result["note"] = "its pictures (image and maps) are not part of the graph: they stay when the graph is given back, "
                                 "but an image gives way to a graph that drives base_color";
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "rename_object";
        c.description = "Give an object a new name. Fails if another object already uses that name.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Current name."},
                "new_name": {"type": "string", "description": "New name."}
            },
            "required": ["name", "new_name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::string name = required_string(args, "name");
            const std::string new_name = required_string(args, "new_name");
            Object& object = require_object(scene, name);
            if (new_name != name && scene.find_by_name(new_name) != nullptr) {
                throw std::invalid_argument("an object named '" + new_name + "' already exists");
            }
            object.name = new_name;
            return CommandResult::success({{"renamed", {{"from", name}, {"to", new_name}}}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "duplicate_object";
        c.description =
            "Copy an object, including its shape, transform and color. Optionally place the copy with location, "
            "rotation or scale (absolute values). Use it for repeated parts such as table legs.";
        c.input_schema = schema((std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Name of the object to copy."},
                "new_name": {"type": "string", "description": "Name for the copy. Defaults to the original name plus a suffix like .001."},)") +
                                 kTransformProperties + R"(
            },
            "required": ["name"],
            "additionalProperties": false
        })")
                                    .c_str());
        c.run = [](Scene& scene, const json& args) {
            Object copy = require_object(scene, required_string(args, "name"));  // copied before add() moves things
            if (auto new_name = optional_string(args, "new_name")) {
                if (new_name->empty()) {
                    throw std::invalid_argument("'new_name' must not be empty");
                }
                copy.name = *new_name;
            }
            apply_transform_args(copy.transform, args);
            copy.scatter.reset();  // it is not the group of those copies, nor one of them
            copy.scattered_from = 0;
            const ObjectId id = scene.add(std::move(copy));
            return CommandResult::success({{"created", describe(scene, *scene.find(id))}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_collection";
        c.description =
            "Put objects into a named collection to organize the scene (\"Furniture\", \"Trees\", \"Walls\"), "
            "or take them out with an empty name. An object is in at most one collection. Collections are "
            "separate from parenting: they do not move anything. Other commands take 'collection' to act on "
            "all of its objects: set_visibility, delete_objects, export_gltf and get_scene.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Objects to move into the collection."},
                "collection": {"type": "string", "description": "The collection's name; empty to take them out of any."},
                "with_children": {"type": "boolean", "description": "Also put their children (and theirs) in it. Default true."}
            },
            "required": ["names", "collection"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::optional<std::string> named = optional_string(args, "collection");
            if (!named) throw std::invalid_argument("'collection' must be a name, or \"\" to take the objects out of their collection");
            const std::string collection = *named;
            bool with_children = true;
            if (args.contains("with_children")) {
                if (!args.at("with_children").is_boolean()) throw std::invalid_argument("'with_children' must be true or false");
                with_children = args.at("with_children").get<bool>();
            }
            std::vector<ObjectId> ids;
            for (const std::string& name : required_names(args, "names")) {
                const ObjectId id = require_object(scene, name).id;
                std::vector<ObjectId> todo{id};
                for (std::size_t k = 0; k < todo.size(); ++k) {
                    if (std::find(ids.begin(), ids.end(), todo[k]) == ids.end()) ids.push_back(todo[k]);
                    if (with_children) {
                        for (const ObjectId child : scene.children(todo[k])) todo.push_back(child);
                    }
                }
            }
            for (const ObjectId id : ids) scene.find(id)->collection = collection;
            std::size_t total = 0;
            for (const Object& o : scene.objects()) total += (!collection.empty() && o.collection == collection) ? 1 : 0;
            json result = {{"changed", ids.size()}};
            if (!collection.empty()) result["collection"] = {{"name", collection}, {"objects", total}};
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_parent";
        c.description =
            "Attach objects to a parent so they move, turn, scale and animate with it: a shade on its lamp, "
            "wheels on a car, a camera on a moving rig, everything on a table. By default the children stay "
            "where they are. Afterwards a child's location, rotation and scale are relative to its parent "
            "(get_scene also shows its world_location); a child at location [0, 0, 1] sits 1 m above its "
            "parent's origin, along the parent's own up axis. 'parent' null detaches them, keeping their place. "
            "Deleting a parent keeps its children where they are.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "The objects to attach (or detach)."},
                "parent": {"type": ["string", "null"], "description": "The new parent's name, or null for none."},
                "keep_transform": {"type": "boolean", "description": "true (default): keep the children's place in the world. false: keep their location, rotation and scale values, now taken relative to the parent."}
            },
            "required": ["names", "parent"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::vector<std::string> names = required_names(args, "names");
            ObjectId parent = 0;
            if (!args.at("parent").is_null()) {
                if (!args.at("parent").is_string()) throw std::invalid_argument("'parent' must be an object name or null");
                parent = require_object(scene, args.at("parent").get<std::string>()).id;
            }
            bool keep = true;
            if (args.contains("keep_transform")) {
                if (!args.at("keep_transform").is_boolean()) throw std::invalid_argument("'keep_transform' must be true or false");
                keep = args.at("keep_transform").get<bool>();
            }
            std::vector<ObjectId> ids;
            for (const std::string& name : names) ids.push_back(require_object(scene, name).id);
            json warnings = json::array();
            for (const ObjectId id : ids) {
                if (!scene.set_parent(id, parent, keep)) {
                    warnings.push_back("'" + scene.find(id)->name + "' could not keep its exact shape: its new parent is scaled "
                                       "unevenly and turned relative to it, which a child's transform cannot express");
                }
                const Animation& animation = scene.find(id)->animation;
                if ((animation.keyed() || animation.has_path()) && keep) {
                    warnings.push_back("'" + scene.find(id)->name + "' has " + (animation.has_path() ? "a path" : "keyframes") +
                                       ", which " + (animation.has_path() ? "is" : "are") + " now relative to its new parent");
                }
            }
            json updated = json::array();
            for (const ObjectId id : ids) updated.push_back(describe(scene, *scene.find(id)));
            json result = {{"updated", updated}};
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "delete_objects";
        c.description = "Delete objects by name, or a whole collection. Nothing is deleted if any name is wrong.";
        c.input_schema = schema((std::string(R"({
            "type": "object",
            "properties": {)") + kTargetProperties + R"(
            },
            "additionalProperties": false
        })").c_str());
        c.destructive = true;
        c.run = [](Scene& scene, const json& args) {
            const std::vector<ObjectId> ids = target_objects(scene, args);
            json deleted = json::array();
            for (const ObjectId id : ids) {
                if (deleted.size() < 50) deleted.push_back(scene.find(id)->name);
            }
            for (ObjectId id : ids) {
                scene.remove(id);
            }
            return CommandResult::success({{"deleted", deleted}, {"count", ids.size()}, {"object_count", scene.objects().size()}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "clear_scene";
        c.description = "Delete every object to start over. Can be undone.";
        c.input_schema = schema(R"({"type": "object", "properties": {}, "additionalProperties": false})");
        c.destructive = true;
        c.run = [](Scene& scene, const json&) {
            const std::size_t count = scene.objects().size();
            scene = Scene();
            return CommandResult::success({{"deleted_count", count}});
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
