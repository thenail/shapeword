#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

// Arguments each modifier type accepts.
const std::map<std::string, std::set<std::string>>& modifier_parameters() {
    static const std::map<std::string, std::set<std::string>> parameters = {
        {"array", {"count", "offset", "angle", "axis", "center", "merge"}},
        {"mirror", {"axes", "center", "merge", "bisect"}},
        {"bevel", {"width", "segments", "angle", "profile", "along", "within"}},
        {"boolean", {"operation", "object", "hide_object"}},
        {"subdivision", {"levels", "simple", "crease", "crease_angle"}},
        {"bend", {"axis", "angle", "toward"}},
        {"twist", {"axis", "angle"}},
        {"taper", {"axis", "factor"}},
        {"displace", {"strength", "size", "seed", "axis", "midlevel"}},
        {"solidify", {"thickness"}},
        {"uv_project", {"projection", "axis", "tile_size", "seam_angle", "seams", "uv_set"}},
        {"conform", {"object", "direction", "gap"}},
        {"weld", {"distance"}},
        {"decimate", {"ratio"}},
        {"remesh", {"voxel_size"}},
    };
    return parameters;
}

ModifierType parse_type(const std::string& type) {
    if (type == "array") return ModifierType::Array;
    if (type == "mirror") return ModifierType::Mirror;
    if (type == "bevel") return ModifierType::Bevel;
    if (type == "boolean") return ModifierType::Boolean;
    if (type == "subdivision") return ModifierType::Subdivision;
    if (type == "bend") return ModifierType::Bend;
    if (type == "twist") return ModifierType::Twist;
    if (type == "taper") return ModifierType::Taper;
    if (type == "displace") return ModifierType::Displace;
    if (type == "solidify") return ModifierType::Solidify;
    if (type == "uv_project") return ModifierType::UvProject;
    if (type == "conform") return ModifierType::Conform;
    if (type == "weld") return ModifierType::Weld;
    if (type == "decimate") return ModifierType::Decimate;
    if (type == "remesh") return ModifierType::Remesh;
    throw std::invalid_argument("unknown modifier type '" + type +
                                "' (expected bevel, subdivision, array, mirror, boolean, bend, twist, taper, displace, solidify, "
                                "uv_project, conform, weld, decimate or remesh)");
}

void check_parameters_apply(const std::string& type, const json& args) {
    const auto& own = modifier_parameters().at(type);
    for (const auto& [other_type, keys] : modifier_parameters()) {
        for (const std::string& key : keys) {
            if (args.contains(key) && own.count(key) == 0) {
                std::string accepted;
                for (const std::string& k : own) accepted += (accepted.empty() ? "" : ", ") + k;
                throw std::invalid_argument("'" + key + "' does not apply to a " + type + " modifier (it takes: " + accepted + ")");
            }
        }
    }
}

std::optional<bool> optional_bool(const json& args, const char* key) {
    if (!args.contains(key)) return std::nullopt;
    if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
    return args.at(key).get<bool>();
}

int read_axis(const json& args, const char* key) {
    const std::optional<std::string> axis = optional_string(args, key);
    if (!axis || (*axis != "x" && *axis != "y" && *axis != "z")) {
        throw std::invalid_argument(std::string("'") + key + "' must be \"x\", \"y\" or \"z\"");
    }
    return (*axis)[0] - 'x';
}

// Reads the type-specific arguments present in `args` into `m`. Returns true if any were given.
bool read_parameters(Modifier& m, const json& args, Scene& scene, const Object& owner) {
    bool changed = false;
    switch (m.type) {
        case ModifierType::Array:
            if (auto count = optional_integer(args, "count")) {
                if (*count < 2 || *count > 1000) throw std::invalid_argument("'count' must be between 2 and 1000");
                m.count = *count;
                changed = true;
            }
            if (auto offset = optional_vec3(args, "offset")) {
                m.offset = *offset;
                changed = true;
            }
            if (auto angle = optional_number(args, "angle")) {
                if (*angle < -3600.0f || *angle > 3600.0f) throw std::invalid_argument("'angle' must be between -3600 and 3600 degrees");
                m.radial_angle = *angle;
                changed = true;
            }
            if (args.contains("axis")) {
                m.radial_axis = read_axis(args, "axis");
                changed = true;
            }
            if (auto center = optional_vec3(args, "center")) {
                m.center = *center;
                changed = true;
            }
            if (auto merge = optional_bool(args, "merge")) {
                m.array_merge = *merge;
                changed = true;
            }
            break;
        case ModifierType::Mirror:
            if (args.contains("axes")) {
                const json& axes = args.at("axes");
                if (!axes.is_array() || axes.empty()) throw std::invalid_argument("'axes' must be a non-empty array such as [\"x\"]");
                m.axes = {false, false, false};
                for (const json& a : axes) {
                    const std::string axis = a.is_string() ? a.get<std::string>() : std::string();
                    if (axis != "x" && axis != "y" && axis != "z") {
                        throw std::invalid_argument("'axes' may contain only \"x\", \"y\" and \"z\"");
                    }
                    m.axes[static_cast<std::size_t>(axis[0] - 'x')] = true;
                }
                changed = true;
            }
            if (auto center = optional_vec3(args, "center")) {
                m.center = *center;
                changed = true;
            }
            if (auto merge = optional_bool(args, "merge")) {
                m.mirror_merge = *merge;
                changed = true;
            }
            if (auto bisect = optional_bool(args, "bisect")) {
                m.bisect = *bisect;
                changed = true;
            }
            break;
        case ModifierType::Bevel:
            if (auto width = optional_number(args, "width")) {
                if (*width <= 0.0f) throw std::invalid_argument("'width' must be greater than 0");
                m.width = *width;
                changed = true;
            }
            if (auto segments = optional_integer(args, "segments")) {
                if (*segments < 1 || *segments > 32) throw std::invalid_argument("'segments' must be between 1 and 32");
                m.segments = *segments;
                changed = true;
            }
            if (auto angle = optional_number(args, "angle")) {
                if (*angle < 1.0f || *angle > 179.0f) throw std::invalid_argument("'angle' must be between 1 and 179 degrees");
                m.angle = *angle;
                changed = true;
            }
            if (auto profile = optional_number(args, "profile")) {
                if (*profile < 0.0f || *profile > 1.0f) throw std::invalid_argument("'profile' must be between 0 and 1");
                m.profile = *profile;
                changed = true;
            }
            if (args.contains("along")) {
                m.bevel_along = args.at("along").is_string() && args.at("along").get<std::string>() == "any" ? -1 : read_axis(args, "along");
                changed = true;
            }
            if (args.contains("within")) {
                const json& box = args.at("within");
                if (box.is_null()) {
                    m.bevel_within = false;
                } else {
                    if (!box.is_array() || box.size() != 2) throw std::invalid_argument("'within' must be two corners [[x, y, z], [x, y, z]], or null for everywhere");
                    const glm::vec3 a = *optional_vec3(json{{"a", box[0]}}, "a"), b = *optional_vec3(json{{"b", box[1]}}, "b");
                    m.bevel_within = true;
                    m.within_low = glm::min(a, b);
                    m.within_high = glm::max(a, b);
                }
                changed = true;
            }
            break;
        case ModifierType::Subdivision:
            if (auto levels = optional_integer(args, "levels")) {
                if (*levels < 1 || *levels > 5) throw std::invalid_argument("'levels' must be between 1 and 5");
                m.levels = *levels;
                changed = true;
            }
            if (auto simple = optional_bool(args, "simple")) {
                m.simple = *simple;
                changed = true;
            }
            if (auto crease = optional_number(args, "crease")) {
                if (*crease < 0.0f || *crease > 1.0f) throw std::invalid_argument("'crease' must be between 0 and 1");
                m.crease = *crease;
                changed = true;
            }
            if (auto crease_angle = optional_number(args, "crease_angle")) {
                if (*crease_angle < 1.0f || *crease_angle > 179.0f) throw std::invalid_argument("'crease_angle' must be between 1 and 179 degrees");
                m.crease_angle = *crease_angle;
                changed = true;
            }
            break;
        case ModifierType::Bend:
        case ModifierType::Twist:
        case ModifierType::Taper:
            if (args.contains("axis")) {
                m.deform_axis = read_axis(args, "axis");
                changed = true;
            }
            if (m.type != ModifierType::Taper) {
                if (auto angle = optional_number(args, "angle")) {
                    if (*angle < -3600.0f || *angle > 3600.0f) throw std::invalid_argument("'angle' must be between -3600 and 3600 degrees");
                    m.deform_angle = *angle;
                    changed = true;
                }
            }
            if (m.type == ModifierType::Bend && args.contains("toward")) {
                m.bend_toward = read_axis(args, "toward");
                changed = true;
            }
            if (m.type == ModifierType::Bend && m.bend_toward == m.deform_axis) {
                if (args.contains("toward")) throw std::invalid_argument("'toward' must be a different axis than 'axis'");
                m.bend_toward = m.deform_axis == 2 ? 0 : 2;  // the axis changed under it: pick a sensible one
            }
            if (auto factor = optional_number(args, "factor")) {
                if (*factor < 0.0f || *factor > 100.0f) throw std::invalid_argument("'factor' must be between 0 and 100");
                m.taper = *factor;
                changed = true;
            }
            break;
        case ModifierType::Displace:
            if (auto strength = optional_number(args, "strength")) {
                if (std::abs(*strength) > 1e4f) throw std::invalid_argument("'strength' must be between -10000 and 10000 meters");
                m.strength = *strength;
                changed = true;
            }
            if (auto size = optional_number(args, "size")) {
                if (!(*size > 0.0f && *size <= 1e6f)) throw std::invalid_argument("'size' must be greater than 0");
                m.noise_size = *size;
                changed = true;
            }
            if (auto seed = optional_integer(args, "seed")) {
                if (*seed < 0) throw std::invalid_argument("'seed' must be 0 or more");
                m.seed = *seed;
                changed = true;
            }
            if (args.contains("axis")) {
                m.displace_axis = optional_string(args, "axis") == std::optional<std::string>("normal") ? -1 : read_axis(args, "axis");
                changed = true;
            }
            if (auto midlevel = optional_number(args, "midlevel")) {
                if (*midlevel < 0.0f || *midlevel > 1.0f) throw std::invalid_argument("'midlevel' must be between 0 and 1");
                m.midlevel = *midlevel;
                changed = true;
            }
            break;
        case ModifierType::UvProject:
            if (auto projection = optional_string(args, "projection")) {
                static const char* const names[] = {"box", "plane", "cylinder", "sphere", "smart", "unwrap"};
                const auto it = std::find(std::begin(names), std::end(names), *projection);
                if (it == std::end(names)) throw std::invalid_argument("'projection' must be box, plane, cylinder, sphere, smart or unwrap");
                m.uv_projection = static_cast<int>(it - std::begin(names));
                changed = true;
            }
            if (args.contains("axis")) {
                m.deform_axis = read_axis(args, "axis");
                changed = true;
            }
            if (auto tile = optional_number(args, "tile_size")) {
                if (!(*tile >= 0.0f && *tile <= 1e6f)) throw std::invalid_argument("'tile_size' must be 0 or more");
                m.uv_tile = *tile;
                changed = true;
            }
            if (args.contains("uv_set")) {
                const json& set = args.at("uv_set");
                if (!set.is_number_integer() || (set.get<int>() != 1 && set.get<int>() != 2)) throw std::invalid_argument("'uv_set' must be 1 or 2");
                m.uv_set = set.get<int>();
                changed = true;
            }
            if (auto seam_angle = optional_number(args, "seam_angle")) {
                if (!(*seam_angle >= 0.0f && *seam_angle <= 180.0f)) throw std::invalid_argument("'seam_angle' must be between 0 and 180");
                m.uv_seam_angle = *seam_angle;
                changed = true;
            }
            if (args.contains("seams")) {
                // Paths given in the world where the object is now, kept in its own coordinates.
                const json& paths = args.at("seams");
                if (!paths.is_array() || paths.size() > 64) throw std::invalid_argument("'seams' must be a list of at most 64 paths");
                const glm::mat4 to_own = glm::inverse(scene.world_matrix(owner));
                std::vector<std::vector<glm::vec3>> seams;
                std::size_t points = 0;
                for (const json& path : paths) {
                    if (!path.is_array() || path.size() < 2 || path.size() > 1000) throw std::invalid_argument("each seam must be a list of 2 to 1000 points [x, y, z]");
                    points += path.size();
                    if (points > 1000) throw std::invalid_argument("'seams' may have at most 1000 points in all");
                    seams.emplace_back();
                    for (const json& point : path) {
                        if (!point.is_array() || point.size() != 3 || !point[0].is_number() || !point[1].is_number() || !point[2].is_number()) {
                            throw std::invalid_argument("each seam point must be [x, y, z]");
                        }
                        const glm::vec3 p(point[0].get<float>(), point[1].get<float>(), point[2].get<float>());
                        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) throw std::invalid_argument("seam points must be finite");
                        seams.back().push_back(glm::vec3(to_own * glm::vec4(p, 1.0f)));
                    }
                }
                m.uv_seams = std::move(seams);
                changed = true;
            }
            break;
        case ModifierType::Solidify:
            if (auto thickness = optional_number(args, "thickness")) {
                if (!(*thickness > 0.0f && *thickness <= 1e6f)) throw std::invalid_argument("'thickness' must be greater than 0");
                m.thickness = *thickness;
                changed = true;
            }
            break;
        case ModifierType::Weld:
            if (auto distance = optional_number(args, "distance")) {
                if (!(*distance >= 0.0f && *distance <= 1e6f)) throw std::invalid_argument("'distance' must be 0 or more");
                m.merge_distance = *distance;
                changed = true;
            }
            break;
        case ModifierType::Decimate:
            if (auto ratio = optional_number(args, "ratio")) {
                if (!(*ratio >= 1e-4f && *ratio <= 1.0f)) throw std::invalid_argument("'ratio' must be between 0.0001 and 1");
                m.ratio = *ratio;
                changed = true;
            }
            break;
        case ModifierType::Remesh:
            if (auto voxel = optional_number(args, "voxel_size")) {
                if (!(*voxel > 0.0f && *voxel <= 1e6f)) throw std::invalid_argument("'voxel_size' must be greater than 0");
                m.voxel_size = *voxel;
                changed = true;
            }
            break;
        case ModifierType::Conform:
            if (auto name = optional_string(args, "object")) {
                Object& target = require_object(scene, *name);
                if (target.id == owner.id) throw std::invalid_argument("an object cannot conform to itself");
                m.tool = target.id;
                changed = true;
            }
            if (auto direction = optional_vec3(args, "direction")) {
                if (!(glm::length(*direction) > 1e-6f)) throw std::invalid_argument("'direction' must not be [0, 0, 0]");
                m.direction = glm::normalize(*direction);
                changed = true;
            }
            if (auto gap = optional_number(args, "gap")) {
                if (std::abs(*gap) > 1e4f) throw std::invalid_argument("'gap' must be between -10000 and 10000 meters");
                m.gap = *gap;
                changed = true;
            }
            break;
        case ModifierType::Boolean:
            if (auto operation = optional_string(args, "operation")) {
                if (*operation == "union") m.operation = BooleanMode::Union;
                else if (*operation == "difference") m.operation = BooleanMode::Difference;
                else if (*operation == "intersect") m.operation = BooleanMode::Intersect;
                else throw std::invalid_argument("'operation' must be \"difference\", \"union\" or \"intersect\"");
                changed = true;
            }
            if (auto name = optional_string(args, "object")) {
                Object& tool = require_object(scene, *name);
                if (tool.id == owner.id) throw std::invalid_argument("an object cannot be its own boolean tool");
                m.tool = tool.id;
                changed = true;
            }
            break;
    }
    return changed;
}

std::string unique_modifier_name(const Object& o, const std::string& wanted) {
    auto taken = [&](const std::string& name) {
        return std::any_of(o.modifiers.begin(), o.modifiers.end(), [&](const Modifier& m) { return m.name == name; });
    };
    if (!taken(wanted)) return wanted;
    for (int i = 1;; ++i) {
        char suffix[8];
        std::snprintf(suffix, sizeof suffix, ".%03d", i);
        if (!taken(wanted + suffix)) return wanted + suffix;
    }
}

std::size_t require_modifier(const Object& o, const std::string& name) {
    for (std::size_t i = 0; i < o.modifiers.size(); ++i) {
        if (o.modifiers[i].name == name) return i;
    }
    std::string names;
    for (const Modifier& m : o.modifiers) names += (names.empty() ? "" : ", ") + m.name;
    throw std::invalid_argument("'" + o.name + "' has no modifier named '" + name + "'" +
                                (names.empty() ? std::string(" (it has no modifiers)") : " (it has: " + names + ")"));
}

// Evaluates, then fails the command if the given modifier could not be applied, so a bad
// setting is reported (and rolled back) instead of silently doing nothing.
void require_working(Scene& scene, ObjectId id, const std::string& modifier) {
    ops::evaluate_modifiers(scene);
    const Object* o = scene.find(id);
    for (const Modifier& m : o->modifiers) {
        if (m.name == modifier && !m.error.empty()) {
            throw std::invalid_argument("the " + std::string(to_string(m.type)) + " modifier could not be applied: " + m.error);
        }
    }
}

std::string modifier_properties() {
    return R"(
        "count": {"type": "integer", "minimum": 2, "maximum": 1000, "description": "array: total number of copies. Default 2."},
        "offset": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                   "description": "array: step between copies in meters along the object's own axes (it turns with the object; its scale does not change it). Default: the object's width along X, so copies touch."},
        "axes": {"type": "array", "items": {"type": "string", "enum": ["x", "y", "z"]}, "minItems": 1,
                 "description": "mirror: world axes to mirror across, e.g. [\"x\", \"y\"] for four table legs from one. Default [\"x\"]."},
        "center": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                   "description": "mirror: world point the mirror planes pass through. array with angle: world point the copies turn around. Default [0, 0, 0]."},
        "merge": {"type": "boolean", "description": "mirror: join the two halves where they meet the plane, so the seam shades smoothly (default true). array: join copies where they touch (default false)."},
        "bisect": {"type": "boolean", "description": "mirror: first cut away the smaller part of the shape that lies across the mirror plane, so a model built a bit past the middle mirrors cleanly. Default false."},
        "width": {"type": "number", "description": "bevel: rounding radius in meters. Default 5% of the object's smallest dimension. Reduced automatically if it does not fit."},
        "segments": {"type": "integer", "minimum": 1, "maximum": 32, "description": "bevel: smoothness of the rounding; 1 gives a flat chamfer. Default 3."},
        "profile": {"type": "number", "minimum": 0, "maximum": 1, "description": "bevel: shape of the rounding: 0.5 (default) a round fillet, 0.25 a straight chamfer, 0.7-0.9 a squarer, machined look, below 0.25 hollowed in like a cove molding."},
        "along": {"type": "string", "enum": ["x", "y", "z", "any"], "description": "bevel: only edges running along this axis of the object, such as \"z\" for a box's upright corners. Default \"any\"."},
        "within": {"type": ["array", "null"], "items": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}, "minItems": 2, "maxItems": 2,
                   "description": "bevel: only edges inside this box, two opposite corners [[x, y, z], [x, y, z]] in the object's own space in meters (scaled), such as only a table top's upper edges; null for everywhere."},
        "angle": {"type": "number", "description": "bevel: only edges whose faces meet at more than this many degrees are beveled (default 30). bend: total bend in degrees, negative bends the other way (default 45; 90 makes an L, 180 a U, 360 a ring). twist: turn of the top end in degrees (default 90). array: turns the copies about 'axis' through 'center' over this many degrees in all, for a ring of chairs, petals or spokes (360 closes the ring; offset then defaults to 0, and with an offset along the axis it makes a spiral stair)."},
        "axis": {"type": "string", "enum": ["x", "y", "z", "normal"], "description": "bend, twist, taper: the object's own axis the shape runs along; its low end stays put. uv_project plane, cylinder, sphere: the axis to look along or wrap around. array with angle: the world axis the copies turn about. Default \"z\". displace: \"normal\" (default) moves the surface in and out; an axis moves it only along that axis of the object (\"z\" for terrain heights)."},
        "toward": {"type": "string", "enum": ["x", "y", "z"], "description": "bend: the axis the shape curves toward (positive side for a positive angle). Default \"x\" (\"z\" when axis is x)."},
        "factor": {"type": "number", "minimum": 0, "maximum": 100, "description": "taper: width at the high end compared with the low end: 0.5 halves it, 0 comes to a point, 2 flares out. Default 0.5."},
        "strength": {"type": "number", "description": "displace: how far the surface moves in and out, in meters. Default 5% of the object's largest dimension."},
        "size": {"type": "number", "description": "displace: size of the bumps in meters. Default 30% of the object's largest dimension."},
        "seed": {"type": "integer", "minimum": 0, "description": "displace: picks another bump pattern. Default 0."},
        "midlevel": {"type": "number", "minimum": 0, "maximum": 1, "description": "displace: the noise level that stays put: 0.5 (default) moves the surface both in and out, 0 only out (bumps on a flat floor), 1 only in (dents)."},
        "projection": {"type": "string", "enum": ["smart", "box", "plane", "cylinder", "sphere", "unwrap"], "description": "uv_project: smart (default) lays the surface flat in patches facing about the same way, for any shape; unwrap cuts the surface along seams and flattens it in as few, large pieces as lie flat with little stretch, like a sewing pattern (characters, animals, organic and curved shapes; textures painted or baked onto it); box projects each face from its side; plane one image along 'axis'; cylinder wraps around 'axis' (labels on bottles and cans); sphere wraps like a globe."},
        "seam_angle": {"type": "number", "minimum": 0, "maximum": 180, "description": "uv_project unwrap: edges whose faces meet at more than this many degrees become seams. Default 60; 180 cuts only where needed to lie flat."},
        "seams": {"type": "array", "items": {"type": "array", "items": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}, "minItems": 2}, "description": "uv_project unwrap: extra seams, each a path of world points [x, y, z] on the surface where the object is now; the cut runs along the edges between the vertices nearest them and moves with the object. Put them where they will not be seen: under the arms, down the back, round the base. [] removes them."},
        "tile_size": {"type": "number", "minimum": 0, "description": "uv_project box and plane: repeat the image every this many meters. Default 0: stretched once over the object."},
        "uv_set": {"type": "integer", "enum": [1, 2], "description": "uv_project: which set of texture coordinates it makes, keeping the other: 1 (default) the one pictures use, 2 a second layout for maps that ask for it (a lightmap or occlusion map: set_material 'second_uv'), as Blender's second UV map."},
        "thickness": {"type": "number", "description": "solidify: wall thickness in meters, growing inward from the surface. Default 2% of the object's largest dimension."},
        "levels": {"type": "integer", "minimum": 1, "maximum": 5, "description": "subdivision: smoothing steps; each multiplies the face count by 4. Default 2."},
        "simple": {"type": "boolean", "description": "subdivision: only split the faces, keeping the shape and its flat sides (for displace or bend to work on). Default false."},
        "crease": {"type": "number", "minimum": 0, "maximum": 1, "description": "subdivision: keeps edges sharper than crease_angle from rounding off: 1 keeps them sharp (a smooth body with crisp seams), 0.5 rounds them a little, 0 (default) rounds everything."},
        "crease_angle": {"type": "number", "minimum": 1, "maximum": 179, "description": "subdivision: edges whose faces meet at more than this many degrees are creased. Default 30."},
        "distance": {"type": "number", "minimum": 0, "description": "weld: vertices closer than this many meters become one. Default 0.0001."},
        "ratio": {"type": "number", "minimum": 0.0001, "maximum": 1, "description": "decimate: share of the triangles to keep, e.g. 0.1 for a tenth. Default 0.5."},
        "voxel_size": {"type": "number", "description": "remesh: size of the cells the surface is rebuilt from, in meters; detail smaller than this is lost. Default 1% of the object's largest dimension."},
        "operation": {"type": "string", "enum": ["difference", "union", "intersect"], "description": "boolean: default \"difference\"."},
        "object": {"type": "string", "description": "boolean: name of the tool object (a closed solid). conform: the object to lay this one onto (terrain, a table, a bottle). It stays a normal object you can move, resize or edit; the result follows."},
        "direction": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "conform: world direction from this object toward the surface. Default [0, 0, -1] (down onto what is below)."},
        "gap": {"type": "number", "description": "conform: meters to stay off the surface (a few millimeters keeps a label from flickering into it). Default 0."})";
}

json schema(const std::string& text) {
    return json::parse(text);
}

}  // namespace

void register_modifier_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "add_modifier";
        c.description =
            "Add a non-destructive modifier to the end of an object's modifier stack. The object's own shape is "
            "kept; modifiers are re-applied automatically whenever anything they depend on changes, and can be "
            "adjusted (set_modifier), reordered, removed or applied later. Prefer this over the one-off boolean, "
            "array_object and mirror_object commands when the design may still change. Types: 'bevel' rounds "
            "the sharp edges of any solid (after booleans too: put bevel last); 'array' repeats the shape; "
            "'mirror' adds the mirror image across world planes; 'subdivision' smooths a blocky shape into an "
            "organic one (start from a box, then subdivide: a cube becomes a rounded pebble; add a bevel or more "
            "geometry first to keep parts tighter); 'boolean' cuts, merges or intersects with another "
            "object, which is hidden by default and can still be moved to move the hole. Deformers: 'bend' curves "
            "a shape along an axis (a bent pipe, a horn, an arch, a ring with angle 360), 'twist' turns it "
            "(twisted columns, drill bits, candy), 'taper' narrows or flares one end (table legs, vases, "
            "spires), 'displace' roughens the surface with noise (rocks, terrain, bark; subdivide first so "
            "there are vertices to move), 'solidify' gives open surfaces a wall thickness (a lampshade from an "
            "open cylinder, a bowl from a half sphere, a slab from a plane), 'conform' lays a shape onto another "
            "object's surface like a sheet (a path or road following hills, a rug over steps, a label or "
            "lettering hugging a curved bottle: put it in front and give 'direction' toward the bottle); it "
            "keeps the shape's thickness. Bend, twist and taper add the slices "
            "they need by themselves, so a plain box bends smoothly. 'uv_project' gives the shape texture "
            "coordinates (put it last) so an image set with image_mapping 'uv' wraps around it: a label "
            "around a bottle (cylinder), a map on a globe (sphere), any texture on any shape (smart), and for "
            "characters, animals and curved organic shapes 'unwrap', which cuts seams and flattens the surface "
            "in a few large pieces with little stretch, like a sewing pattern (add 'seams' paths to choose where "
            "it is cut); it is switched to 'uv' mapping for you. Mesh cleanup: 'weld' merges vertices that lie on top of each other (an "
            "imported STL made of loose triangles becomes one surface), 'decimate' keeps a share of the triangles "
            "for a lighter model of nearly the same shape, 'remesh' rebuilds the surface from a grid of small "
            "cells into one closed, watertight shell (overlapping parts merge, holes and cracks close: ready for "
            "3D printing; detail smaller than voxel_size is lost). Pass only the arguments of the chosen type.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object to modify."},
                "type": {"type": "string", "enum": ["bevel", "subdivision", "array", "mirror", "boolean", "bend", "twist", "taper", "displace", "solidify", "uv_project", "conform", "weld", "decimate", "remesh"]},
                "modifier_name": {"type": "string", "description": "Name for the modifier. Defaults to the type, e.g. \"Bevel\"."},)" +
                                modifier_properties() + R"(,
                "hide_object": {"type": "boolean", "description": "boolean: hide the tool object. Default true."}
            },
            "required": ["name", "type"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            if (object.type != ObjectType::Mesh) {
                throw std::invalid_argument("'" + object.name + "' is a " + to_string(object.type) + "; modifiers shape meshes");
            }
            const std::string type_name = required_string(args, "type");
            Modifier m;
            m.type = parse_type(type_name);
            check_parameters_apply(type_name, args);

            const Bounds bounds = object.shown_mesh() ? object.shown_mesh()->bounds() : Bounds{};
            const glm::vec3 size = bounds.empty ? glm::vec3(0.0f) : bounds.size() * glm::abs(object.transform.scale);
            if (m.type == ModifierType::Array) m.offset = glm::vec3(size.x, 0.0f, 0.0f);
            if (m.type == ModifierType::Bevel) {
                const float smallest = std::min({size.x, size.y, size.z});
                m.width = smallest > 0.0f ? 0.05f * smallest : 0.02f;
            }
            const float largest = std::max({size.x, size.y, size.z, 1e-3f});
            if (m.type == ModifierType::Bend) m.deform_angle = 45.0f;
            if (m.type == ModifierType::Displace) {
                m.strength = 0.05f * largest;
                m.noise_size = 0.3f * largest;
            }
            if (m.type == ModifierType::Solidify) m.thickness = 0.02f * largest;
            if (m.type == ModifierType::Remesh) m.voxel_size = 0.01f * largest;
            read_parameters(m, args, scene, object);
            if (m.type == ModifierType::Array && m.radial_angle != 0.0f && !args.contains("offset")) m.offset = glm::vec3(0.0f);
            if (m.type == ModifierType::Boolean && m.tool == 0) {
                throw std::invalid_argument("a boolean modifier needs 'object': the name of the tool object");
            }
            if (m.type == ModifierType::Conform && m.tool == 0) {
                throw std::invalid_argument("a conform modifier needs 'object': the name of the object to lay it onto");
            }
            std::string name = optional_string(args, "modifier_name").value_or(std::string(1, static_cast<char>(type_name[0] - 'a' + 'A')) + type_name.substr(1));
            if (name.empty()) throw std::invalid_argument("'modifier_name' must not be empty");
            m.name = unique_modifier_name(object, name);

            json note;
            if (m.type == ModifierType::Boolean && optional_bool(args, "hide_object").value_or(true)) {
                Object* tool = scene.find(m.tool);
                tool->visible = false;
                note = "'" + tool->name + "' is now hidden; it still shapes the result, so move or resize it to adjust";
            }
            if (m.type == ModifierType::UvProject && object.material.image_mapping != ImageMapping::UV) {
                object.material.image_mapping = ImageMapping::UV;
                note = "image_mapping is now 'uv', so images follow these texture coordinates";
            }
            const ObjectId id = object.id;
            const std::string modifier_name = m.name;
            object.modifiers.push_back(std::move(m));
            require_working(scene, id, modifier_name);
            json result = {{"updated", describe(scene, *scene.find(id))}};
            if (!note.is_null()) result["note"] = note;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_modifier";
        c.description =
            "Change settings of an existing modifier: any of its type's arguments, 'enabled' to switch it off and "
            "on, or 'new_name'. Arguments you leave out keep their value; add_modifier explains each.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object that has the modifier."},
                "modifier": {"type": "string", "description": "Name of the modifier, as get_scene lists it."},
                "enabled": {"type": "boolean"},
                "new_name": {"type": "string"},)" +
                                modifier_properties() + R"(
            },
            "required": ["name", "modifier"],
            "additionalProperties": false
        })");
        // add_modifier describes these arguments: here only their names and types.
        const json shared = json::parse("{" + modifier_properties() + "}");
        for (const auto& [key, unused] : shared.items()) c.input_schema["properties"][key].erase("description");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const std::size_t index = require_modifier(object, required_string(args, "modifier"));
            Modifier& m = object.modifiers[index];
            check_parameters_apply(to_string(m.type), args);
            bool changed = read_parameters(m, args, scene, object);
            if (auto enabled = optional_bool(args, "enabled")) {
                m.enabled = *enabled;
                changed = true;
            }
            if (auto new_name = optional_string(args, "new_name")) {
                if (new_name->empty()) throw std::invalid_argument("'new_name' must not be empty");
                if (*new_name != m.name) {
                    for (const Modifier& other : object.modifiers) {
                        if (other.name == *new_name) throw std::invalid_argument("'" + object.name + "' already has a modifier named '" + *new_name + "'");
                    }
                    m.name = *new_name;
                }
                changed = true;
            }
            if (!changed) throw std::invalid_argument("give at least one setting to change");
            const ObjectId id = object.id;
            const std::string modifier_name = m.name;
            require_working(scene, id, modifier_name);
            return CommandResult::success({{"updated", describe(scene, *scene.find(id))}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "remove_modifier";
        c.description =
            "Remove a modifier from an object's stack. Removing a boolean modifier shows its tool object again "
            "unless another boolean modifier still uses it.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object that has the modifier."},
                "modifier": {"type": "string", "description": "Name of the modifier to remove."}
            },
            "required": ["name", "modifier"],
            "additionalProperties": false
        })");
        c.destructive = true;
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const std::size_t index = require_modifier(object, required_string(args, "modifier"));
            const Modifier removed = object.modifiers[index];
            object.modifiers.erase(object.modifiers.begin() + static_cast<std::ptrdiff_t>(index));
            const ObjectId id = object.id;
            json result = json::object();
            if (removed.type == ModifierType::Boolean) {
                bool still_used = false;
                for (const Object& o : scene.objects()) {
                    for (const Modifier& m : o.modifiers) still_used = still_used || (m.type == ModifierType::Boolean && m.tool == removed.tool);
                }
                Object* tool = scene.find(removed.tool);
                if (tool && !still_used && !tool->visible) {
                    tool->visible = true;
                    result["note"] = "'" + tool->name + "' is visible again";
                }
            }
            result["updated"] = describe(scene, *scene.find(id));
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "move_modifier";
        c.description = "Move a modifier to another position in the stack (0 = applied first). Order matters: a bevel after a boolean also rounds the cut edges.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object that has the modifier."},
                "modifier": {"type": "string", "description": "Name of the modifier to move."},
                "index": {"type": "integer", "minimum": 0, "description": "New position, 0-based."}
            },
            "required": ["name", "modifier", "index"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const std::size_t from = require_modifier(object, required_string(args, "modifier"));
            const int to = *optional_integer(args, "index");
            if (to < 0 || static_cast<std::size_t>(to) >= object.modifiers.size()) {
                throw std::invalid_argument("'index' must be between 0 and " + std::to_string(object.modifiers.size() - 1));
            }
            Modifier m = std::move(object.modifiers[from]);
            object.modifiers.erase(object.modifiers.begin() + static_cast<std::ptrdiff_t>(from));
            object.modifiers.insert(object.modifiers.begin() + to, std::move(m));
            return CommandResult::success({{"updated", describe(scene, object)}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "apply_modifiers";
        c.description =
            "Make the object's current modified shape its own shape and clear its modifier stack. Only needed "
            "before operations that should see the final shape as a fixed starting point; exporting and "
            "rendering already use the modified shape. Boolean tool objects are left in the scene, hidden.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {"name": {"type": "string", "description": "Object whose modifiers to apply."}},
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            ops::evaluate_modifiers(scene);
            Object& object = require_object(scene, required_string(args, "name"));
            if (object.modifiers.empty()) throw std::invalid_argument("'" + object.name + "' has no modifiers");
            json skipped = json::array();
            for (const Modifier& m : object.modifiers) {
                if (!m.error.empty()) skipped.push_back(m.name + ": " + m.error);
            }
            object.mesh = object.unskinned_mesh();  // bones still bend it afterwards
            object.modifiers.clear();
            object.kind = "mesh";
            json result = {{"updated", describe(scene, object)}};
            if (!skipped.empty()) result["skipped_modifiers"] = skipped;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_visibility";
        c.description =
            "Show or hide objects, by name or a whole collection. Hidden objects are not drawn, captured or "
            "exported, but still work as boolean tools. get_scene lists them with \"visible\": false.";
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {)") + kTargetProperties + R"(,
                "visible": {"type": "boolean"}
            },
            "required": ["visible"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::optional<bool> visible = optional_bool(args, "visible");
            if (!visible) throw std::invalid_argument("'visible' must be true or false");
            json updated = json::array();
            for (const ObjectId id : target_objects(scene, args)) {
                Object& object = *scene.find(id);
                object.visible = *visible;
                if (updated.size() < 50) updated.push_back(object.name);
            }
            return CommandResult::success({{"updated", updated}, {"count", updated.size()}, {"visible", *visible}});
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
