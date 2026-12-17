#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "args.hpp"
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
    if (value == "smooth") return Interpolation::Smooth;
    if (value == "linear") return Interpolation::Linear;
    if (value == "step") return Interpolation::Step;
    if (value == "ease_in") return Interpolation::EaseIn;
    if (value == "ease_out") return Interpolation::EaseOut;
    throw std::invalid_argument("'interpolation' must be \"smooth\", \"linear\", \"step\", \"ease_in\" or \"ease_out\"");
}

json animation_summary(const Object& object) {
    json channels = json::object();
    for (const char* name : kChannels) {
        const std::vector<Keyframe>& keys = channel(object.animation, name);
        if (!keys.empty()) channels[name] = keys.size();
    }
    return {{"name", object.name}, {"keyframes", channels}, {"end", object.animation.end_time()}};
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
                "interpolation": {"type": "string", "enum": ["smooth", "linear", "step", "ease_in", "ease_out"],
                                  "description": "How values move from this key to the next. Default smooth (slow at both keys). ease_in starts slow and speeds up into the next key (falling, a car pulling away); ease_out starts fast and slows into it (thrown up, braking); linear keeps one speed; step holds, then jumps."}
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
            Transform pose = animated_transform(object.transform, object.animation, time);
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
