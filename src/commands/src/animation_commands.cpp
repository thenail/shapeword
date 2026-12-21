#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "args.hpp"
#include "shapeword/core/path.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"

namespace shapeword::detail {
namespace {

constexpr float kMaxTime = 3600.0f;           // one hour of animation is plenty
constexpr std::size_t kMaxKeysPerChannel = 10000;

const char* const kChannels[] = {"location", "rotation", "scale"};

std::vector<Keyframe>& channel(Animation& animation, std::string_view name) {
    if (name == "location") return animation.location;
    if (name == "rotation") return animation.rotation;
    return animation.scale;
}

const std::vector<Keyframe>& channel(const Animation& animation, std::string_view name) {
    return channel(const_cast<Animation&>(animation), name);
}

float read_time(const json& args, const char* key) {
    const std::optional<float> time = optional_number(args, key);
    if (!time) throw std::invalid_argument(std::string("'") + key + "' is required");
    if (!(*time >= 0.0f && *time <= kMaxTime)) {
        char message[120];
        std::snprintf(message, sizeof message, "'%s' must be between 0 and %g seconds", key, static_cast<double>(kMaxTime));
        throw std::invalid_argument(message);
    }
    return *time;
}

Interpolation read_interpolation(const json& args) {
    const std::string value = optional_string(args, "interpolation").value_or("smooth");
    return interpolation_named(value);
}

constexpr std::size_t kMaxPathPoints = 10000;

bool read_flag(const json& args, const char* key, bool fallback) {
    if (!args.contains(key)) return fallback;
    if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
    return args.at(key).get<bool>();
}

// Reads 'facing' into the animation, if given.
void read_facing(const json& args, Animation& animation) {
    const std::optional<std::string> value = optional_string(args, "facing");
    if (!value) return;
    for (Facing f : {Facing::PosX, Facing::NegX, Facing::PosY, Facing::NegY, Facing::PosZ, Facing::NegZ}) {
        if (*value == to_string(f)) {
            animation.facing = f;
            animation.facing_set = true;
            return;
        }
    }
    throw std::invalid_argument("'facing' must be \"x\", \"-x\", \"y\", \"-y\", \"z\" or \"-z\"");
}

constexpr const char* kFacingProperty = R"(
                "facing": {"type": "string", "enum": ["x", "-x", "y", "-y", "z", "-z"],
                           "description": "Which of the object's own axes is its front. Default -z for cameras and lights (the way they look) and -y for anything else (the side the front view sees, as in Blender): a car or a character modeled facing -y needs nothing. A model built facing +x takes \"x\"."})";

json animation_summary(const Object& object) {
    json channels = json::object();
    for (const char* name : kChannels) {
        const std::vector<Keyframe>& keys = channel(object.animation, name);
        if (!keys.empty()) channels[name] = keys.size();
    }
    json result = {{"name", object.name}, {"keyframes", channels}, {"end", object.animation.end_time()}};
    if (object.animation.has_path()) result["follows_path"] = true;
    if (object.animation.track != 0) result["tracks"] = true;
    return result;
}

}  // namespace

void register_animation_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "set_keyframe";
        c.description =
            "Animate an object: record its location, rotation and/or scale at a time in seconds. Between keys the "
            "values ease smoothly (or move linearly, or hold and jump with \"step\"); before the first key and after "
            "the last they hold. A key at the same time is replaced. Typical use: a key at 0 and at 2 to move "
            "something over two seconds; three or more keys for a path. Animated values override the object's "
            "own transform (set_transform then changes only channels without keys). Cameras and lights can be "
            "aimed per key with 'look_at' (an object is aimed at where it is at that time). Modifiers such as boolean use the objects' unanimated placement. "
            "A bounce: at the top use ease_in (it falls faster and faster), at the floor ease_out (it slows as it "
            "rises). Keys set only the channels you give, so for squash and stretch key 'scale' on its own just "
            "before, at and just after the contact rather than together with every location key. "
            "Watch the result with capture_view 'time', or press Space in the viewer to play.";
        c.input_schema = json::parse(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The object to animate."},
                "time": {"type": "number", "minimum": 0, "description": "Seconds from the start, e.g. 0, 1.5, 4."},)") +
                                     kTransformProperties + "," + kLookAtProperty + R"(,
                "interpolation": {"type": "string", "enum": ["smooth", "linear", "step", "ease_in", "ease_out", "ease_in_out", "back", "bounce", "elastic"],
                                  "description": "How values move from this key to the next. Default smooth (slow at both keys). ease_in starts slow and speeds up into the next key (falling, a car pulling away); ease_out starts fast and slows into it (thrown up, braking); ease_in_out stops at both keys even mid-motion; back overshoots the next key a little and settles (a pop, a snap into place); bounce lands on the next key and bounces three times, ever lower (a dropped ball, a falling crate); elastic springs past it and wobbles in (a spring, jelly, a boing); linear keeps one speed; step holds, then jumps."}
            },
            "required": ["name", "time"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const float time = read_time(args, "time");
            const Interpolation interpolation = read_interpolation(args);
            const ObjectId id = object.id;

            // Read values with the same rules as set_transform, starting from the pose at `time`.
            Transform pose = animated_transform(object.transform, object.animation, time, object.type == ObjectType::Bone);
            if (!apply_transform_args(pose, args) && !args.contains("look_at")) {
                throw std::invalid_argument("give at least one of 'location', 'rotation', 'scale' or 'look_at'");
            }
            bool aim = false;
            if (args.contains("look_at")) {
                if (args.contains("rotation")) throw std::invalid_argument("give either 'rotation' or 'look_at', not both");
                Object posed_object = object;
                posed_object.transform = pose;
                apply_look_at(posed(scene, time), posed_object, args);  // aim where the target is then
                pose.rotation = posed_object.transform.rotation;
                aim = true;
            }

            Object& target = *scene.find(id);
            json keyed = json::array();
            for (const char* name : kChannels) {
                const bool given = args.contains(name) || (aim && std::string_view(name) == "rotation");
                if (!given) continue;
                std::vector<Keyframe>& keys = channel(target.animation, name);
                if (keys.size() >= kMaxKeysPerChannel) {
                    throw std::invalid_argument("'" + target.name + "' already has the maximum number of " + name + " keys");
                }
                const glm::vec3 value = std::string_view(name) == "location"   ? pose.translation
                                        : std::string_view(name) == "rotation" ? pose.rotation
                                                                               : pose.scale;
                set_keyframe(keys, Keyframe{time, value, interpolation});
                keyed.push_back(name);
            }
            json result = {{"keyed", keyed}, {"time", time}, {"animation", animation_summary(target)},
                           {"animation_end", scene.animation_end()}};
            if (const std::string advice = skeleton_elsewhere(scene, target); !advice.empty()) result["warnings"] = json::array({advice});
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "delete_keyframes";
        c.description =
            "Remove keyframes from an object: all of them, one channel's, or only those at one time. When a "
            "channel loses its last key the object goes back to its own (unanimated) transform for it.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The animated object."},
                "channel": {"type": "string", "enum": ["location", "rotation", "scale"], "description": "Only this channel. Default all."},
                "time": {"type": "number", "minimum": 0, "description": "Only keys at this time (within a millisecond). Default all times."}
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.destructive = true;
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const std::optional<std::string> only = optional_string(args, "channel");
            if (only && *only != "location" && *only != "rotation" && *only != "scale") {
                throw std::invalid_argument("'channel' must be \"location\", \"rotation\" or \"scale\"");
            }
            const std::optional<float> time = args.contains("time") ? std::optional<float>(read_time(args, "time")) : std::nullopt;
            std::size_t removed = 0;
            for (const char* name : kChannels) {
                if (only && *only != name) continue;
                std::vector<Keyframe>& keys = channel(object.animation, name);
                const std::size_t before = keys.size();
                if (time) {
                    std::erase_if(keys, [&](const Keyframe& k) { return std::abs(k.time - *time) <= 0.001f; });
                } else {
                    keys.clear();
                }
                removed += before - keys.size();
            }
            if (removed == 0) throw std::invalid_argument("'" + object.name + "' has no matching keyframes");
            return CommandResult::success({{"removed", removed}, {"animation", animation_summary(object)},
                                           {"animation_end", scene.animation_end()}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "follow_path";
        c.description =
            "Animate an object along a path: from 'start' to 'end' seconds it travels once along a curve through "
            "the points (a car on a road, a train on its track, a bird circling, a camera fly-through) and turns "
            "to face the way it goes, upright unless 'bank' leans it into the turns (a bike, a plane, a bobsleigh) "
            "or 'follow_up' lets it roll with the path (a roller coaster through a loop, a plane in a barrel roll). Before 'start' it waits at the first point, "
            "after 'end' it stays at the last; closed: true makes one lap back to the start. Points are in the "
            "parent's space if the object has a parent, else in the world. The path replaces the object's "
            "location keys, and while it faces along the path its rotation keys; scale keys still apply. Point a "
            "camera that follows a path at something with track_object. remove: true takes the path away.";
        c.input_schema = json::parse(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The object that moves."},
                "points": {"type": "array", "minItems": 2,
                           "items": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                           "description": "Where the path goes, [[x, y, z], ...] in meters, at least two."},
                "smooth": {"type": "boolean", "description": "A smooth curve through the points. false goes straight from point to point and turns at each. Default true."},
                "closed": {"type": "boolean", "description": "Come back to the first point at the end: a lap. Default false."},
                "start": {"type": "number", "minimum": 0, "description": "When it sets off, in seconds. Default 0."},
                "end": {"type": "number", "minimum": 0, "description": "When it arrives, in seconds. Default 'start' + 5."},
                "timing": {"type": "string", "enum": ["smooth", "linear"], "description": "smooth speeds up from the start and slows into the end; linear keeps one speed all the way (a lap that loops). Default smooth, or linear for a closed path."},
                "orient": {"type": "boolean", "description": "Turn to face the way it travels. false keeps its own rotation (or its rotation keys). Default true."},
                "bank": {"type": "number", "minimum": -80, "maximum": 80, "description": "Lean into the turns: the most it leans, in degrees, at the path's sharpest turn, less on gentler ones (a bike 20-40, a plane 30-60, a car 2-5 for body roll; negative leans outward). Default 0: upright."},
                "follow_up": {"type": "boolean", "description": "Let its up turn with the path (carried along without twisting), so it goes upside down through a loop or a corkscrew. Default false: it stays upright and only turns about the vertical."},)") +
                                     kFacingProperty + R"(,
                "remove": {"type": "boolean", "description": "Take the path away instead; the object goes back to its own location (or its location keys)."}
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            Animation& animation = object.animation;
            if (read_flag(args, "remove", false)) {
                if (!animation.has_path()) throw std::invalid_argument("'" + object.name + "' does not follow a path");
                for (const char* key : {"points", "smooth", "closed", "start", "end", "timing", "orient", "facing", "bank", "follow_up"}) {
                    if (args.contains(key)) throw std::invalid_argument(std::string("'") + key + "' does not go with 'remove'");
                }
                animation.path = PathMotion{};
                return CommandResult::success({{"removed", true}, {"animation", animation_summary(object)},
                                               {"animation_end", scene.animation_end()}});
            }
            PathMotion path;
            path.points = required_points3(args, "points", 2);
            if (path.points.size() > kMaxPathPoints) {
                throw std::invalid_argument("'points' can have at most " + std::to_string(kMaxPathPoints) + " points");
            }
            path.smooth = read_flag(args, "smooth", true);
            path.closed = read_flag(args, "closed", false);
            path.start = args.contains("start") ? read_time(args, "start") : 0.0f;
            path.end = args.contains("end") ? read_time(args, "end") : std::min(path.start + 5.0f, kMaxTime);
            if (!(path.end > path.start)) throw std::invalid_argument("'end' must be later than 'start'");
            const std::string timing = optional_string(args, "timing").value_or(path.closed ? "linear" : "smooth");
            if (timing != "smooth" && timing != "linear") throw std::invalid_argument("'timing' must be \"smooth\" or \"linear\"");
            path.ease = timing == "smooth";
            path.orient = read_flag(args, "orient", true);
            if (args.contains("bank")) {
                if (!args.at("bank").is_number()) throw std::invalid_argument("'bank' must be a number of degrees, -80 to 80");
                path.bank = args.at("bank").get<float>();
                if (!(std::abs(path.bank) <= 80.0f)) throw std::invalid_argument("'bank' must be -80 to 80 degrees");
            }
            path.follow_up = read_flag(args, "follow_up", false);
            if ((path.bank != 0.0f || path.follow_up) && !path.orient) {
                throw std::invalid_argument("'bank' and 'follow_up' turn it along the path, so they need 'orient' true");
            }
            const PathCurve curve(path.points, path.smooth, path.closed);
            if (!(curve.length() > 1e-6f)) throw std::invalid_argument("the path has no length: its points are all in one place");
            read_facing(args, animation);
            animation.path = std::move(path);

            json result = {{"animation", animation_summary(object)},
                           {"length", std::round(curve.length() * 1000.0f) / 1000.0f},
                           {"average_speed", std::round(curve.length() / (animation.path.end - animation.path.start) * 1000.0f) / 1000.0f},
                           {"animation_end", scene.animation_end()}};
            json notes = json::array();
            if (!animation.location.empty()) notes.push_back("its location keys are ignored while it follows the path");
            if (animation.path.orient && !animation.rotation.empty() && animation.track == 0) {
                notes.push_back("its rotation keys are ignored while it faces along the path (orient: false keeps them)");
            }
            if (animation.track != 0) notes.push_back("it tracks an object, so it faces that object rather than along the path");
            if (const std::string advice = skeleton_elsewhere(scene, object); !advice.empty()) result["warnings"] = json::array({advice});
            if (!notes.empty()) result["notes"] = notes;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "track_object";
        c.description =
            "Keep objects facing another object all the time, wherever either of them moves: a camera that "
            "keeps a moving car in the frame, a spotlight following a dancer, heads or turrets turning to "
            "watch something. They aim at the middle of the target's shape and stay upright. This replaces "
            "their rotation (and rotation keys) while it lasts; combine it with follow_path or location keys "
            "for a moving camera that keeps looking at its subject. stop: true ends it.";
        c.input_schema = json::parse(std::string(R"({
            "type": "object",
            "properties": {)") + kTargetProperties + R"(,
                "target": {"type": "string", "description": "The object to keep facing."},)" +
                                     kFacingProperty + R"(,
                "stop": {"type": "boolean", "description": "Stop tracking instead; they keep their own rotation (or rotation keys) again."}
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::vector<ObjectId> ids = target_objects(scene, args);
            json updated = json::array();
            if (read_flag(args, "stop", false)) {
                if (args.contains("target") || args.contains("facing")) {
                    throw std::invalid_argument("'target' and 'facing' do not go with 'stop'");
                }
                for (const ObjectId id : ids) {
                    Object& o = *scene.find(id);
                    if (o.animation.track == 0) throw std::invalid_argument("'" + o.name + "' does not track anything");
                }
                for (const ObjectId id : ids) {
                    Object& o = *scene.find(id);
                    o.animation.track = 0;
                    updated.push_back(o.name);
                }
                return CommandResult::success({{"stopped", updated}, {"animation_end", scene.animation_end()}});
            }
            const ObjectId target = require_object(scene, required_string(args, "target")).id;
            for (const ObjectId id : ids) {
                if (id == target) throw std::invalid_argument("'" + scene.find(id)->name + "' cannot track itself");
            }
            for (const ObjectId id : ids) {
                Object& o = *scene.find(id);
                o.animation.track = target;
                read_facing(args, o.animation);
                updated.push_back({{"name", o.name}, {"facing", to_string(facing_of(o))}});
            }
            json result = {{"tracking", updated}, {"target", scene.find(target)->name}};
            json notes = json::array();
            for (const ObjectId id : ids) {
                const Object& o = *scene.find(id);
                if (!o.animation.rotation.empty()) notes.push_back("'" + o.name + "' has rotation keys, which tracking overrides");
            }
            if (!notes.empty()) result["notes"] = notes;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_time";
        c.description =
            "Move the scene to a moment of its animation, in seconds: the viewer and capture_view show it, and "
            "get_scene reports animated objects where they are then. Not an undo step.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "time": {"type": "number", "minimum": 0, "description": "Seconds from the start."}
            },
            "required": ["time"],
            "additionalProperties": false
        })");
        c.undoable = false;
        c.run = [](Scene& scene, const json& args) {
            scene.set_time(read_time(args, "time"));
            return CommandResult::success({{"time", scene.time()}, {"animation_end", scene.animation_end()}});
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
