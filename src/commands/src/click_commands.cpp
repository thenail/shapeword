// What a click in the window sets moving, and models taken apart.

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/explode.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

[[noreturn]] void fail(const std::string& message) { throw std::invalid_argument(message); }

float number_in(const json& args, const char* key, float fallback, float low, float high) {
    const float v = optional_number(args, key).value_or(fallback);
    if (!(v >= low && v <= high)) fail(std::string("'") + key + "' must be from " + json(low).dump() + " to " + json(high).dump());
    return v;
}

std::string names_of(const Scene& scene, const std::vector<ObjectId>& ids) {
    std::string out;
    for (std::size_t i = 0; i < ids.size() && i < 5; ++i) out += (i ? ", '" : "'") + scene.find(ids[i])->name + "'";
    if (ids.size() > 5) out += " and " + std::to_string(ids.size() - 5) + " more";
    return out;
}

glm::vec3 read_axis(const json& turn) {
    if (!turn.contains("axis")) return {0.0f, 0.0f, 1.0f};
    if (turn["axis"].is_string()) {
        const std::string name = turn["axis"].get<std::string>();
        if (name == "x") return {1.0f, 0.0f, 0.0f};
        if (name == "y") return {0.0f, 1.0f, 0.0f};
        if (name == "z") return {0.0f, 0.0f, 1.0f};
        fail("turn: 'axis' must be x, y, z or a direction [x, y, z]");
    }
    const glm::vec3 axis = *optional_vec3(turn, "axis");
    if (!(glm::length(axis) > 1e-6f)) fail("turn: 'axis' must not be [0, 0, 0]");
    return glm::normalize(axis);
}

// A clip that turns and slides the objects as one, from where they are.
Clip motion_clip(const Scene& scene, const std::vector<ObjectId>& moved, const json& args, float seconds, Interpolation easing) {
    const glm::vec3 slide = optional_vec3(args, "slide").value_or(glm::vec3(0.0f));
    const bool turns = args.contains("turn");
    float angle = 0.0f;
    glm::vec3 axis(0.0f, 0.0f, 1.0f);
    glm::vec3 pivot(scene.world_matrix(*scene.find(moved.front()))[3]);
    if (turns) {
        const json& turn = args["turn"];
        const auto degrees = optional_number(turn, "angle");
        if (!degrees || !(std::abs(*degrees) > 0.0f) || !(std::abs(*degrees) <= 3600.0f)) fail("turn needs an 'angle' in degrees, up to 3600 either way");
        angle = *degrees;
        axis = read_axis(turn);
        if (const auto at = optional_vec3(turn, "pivot")) pivot = *at;
    }
    // A turn around a point away from the object is an arc, which takes keys along the way.
    const int steps = turns ? std::clamp(static_cast<int>(std::ceil(std::abs(angle) / 5.0f)), 12, 360) : 1;
    Clip clip;
    clip.length = seconds;
    for (const ObjectId id : moved) {
        const Object& o = *scene.find(id);
        const glm::mat4 world = scene.world_matrix(o), parent = scene.parent_matrix(o);
        if (!(std::abs(glm::determinant(parent)) > 1e-18f)) fail("'" + o.name + "' cannot be moved: its parent is flattened to nothing");
        const glm::mat4 back = glm::inverse(parent);
        auto track = std::make_shared<ClipTrack>();
        glm::vec3 before = o.transform.rotation;
        for (int i = 0; i <= steps; ++i) {
            const float part = static_cast<float>(i) / static_cast<float>(steps);
            const float along = turns ? eased(easing, part) : part;
            const Interpolation next = turns ? Interpolation::Linear : easing;
            const glm::mat4 turned = glm::translate(glm::mat4(1.0f), pivot + slide * along) * glm::rotate(glm::mat4(1.0f), glm::radians(angle * along), axis) *
                                     glm::translate(glm::mat4(1.0f), -pivot) * world;
            const glm::mat4 local = back * turned;
            track->location.push_back({part * seconds, i == 0 ? o.transform.translation : glm::vec3(local[3]), next});
            if (turns) {
                if (i > 0) before = nearest_angles(transform_from_matrix(local).rotation, before);
                track->rotation.push_back({part * seconds, before, next});
            }
        }
        clip.tracks[id] = std::move(track);
    }
    return clip;
}

}  // namespace

void register_click_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "set_on_click";
        c.description =
            "Make something move when the user clicks it in the Shapeword window: a lid that opens, a drawer that slides out, a wheel "
            "that spins. The next click plays it backward (a full turn just plays again). Give the motion as 'turn' (around a hinge) and/or "
            "'slide', or an existing 'clip' to play. 'names' move together, with all their children; clicking any of them or a child "
            "starts it, or with 'clicked' other objects do (a button, a handle, a light switch). The motion is kept as a clip, so play_clip "
            "shows the same in renders. Clicking only moves things in the window: the scene stays as it is. clip null takes it away.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "What moves. With 'clip': what is clicked."},
                "turn": {"type": "object", "description": "Turn around a hinge.", "properties": {
                    "angle": {"type": "number", "description": "Degrees, counterclockwise seen from the tip of the axis. 360 or more spins."},
                    "axis": {"description": "x, y, z (default) or a direction [x, y, z] in the world."},
                    "pivot": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "A point on the hinge, in world coordinates. Default: the first object's origin, which is the middle of most things, so give the edge for a door or lid."}
                }, "required": ["angle"], "additionalProperties": false},
                "slide": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Move by [x, y, z] meters in the world."},
                "seconds": {"type": "number", "minimum": 0.05, "maximum": 60, "description": "How long it takes. Default 1."},
                "easing": {"type": "string", "enum": ["linear", "ease_in", "ease_out", "ease_in_out", "back", "bounce", "elastic"], "description": "Default ease_in_out."},
                "clicked": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Click these instead to start the motion."},
                "clip": {"type": ["string", "null"], "description": "Play this clip instead of a new motion; null: a click no longer moves anything."}
            },
            "required": ["names"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            std::vector<ObjectId> named;
            for (const std::string& name : required_names(args, "names")) named.push_back(require_object(scene, name).id);
            const bool motion = args.contains("turn") || args.contains("slide");
            if (motion == args.contains("clip")) fail("give 'turn' and/or 'slide', or a 'clip'");
            if (args.contains("clip")) {
                for (const char* key : {"seconds", "easing", "clicked"}) {
                    if (args.contains(key)) fail(std::string("'") + key + "' goes with 'turn' or 'slide', not with a clip");
                }
                std::string clip;
                if (!args["clip"].is_null()) {
                    clip = args["clip"].get<std::string>();
                    if (scene.find_clip(clip) == nullptr) fail("there is no clip '" + clip + "'");
                }
                for (const ObjectId id : named) scene.find(id)->on_click = clip;
                return CommandResult::success({{"clicked", args["names"]}, {"plays", clip.empty() ? json(nullptr) : json(clip)}});
            }
            // What hangs on another one of them goes along already.
            const std::unordered_set<ObjectId> all(named.begin(), named.end());
            std::vector<ObjectId> moved;
            for (const ObjectId id : named) {
                bool carried = std::find(moved.begin(), moved.end(), id) != moved.end();
                std::size_t steps = 0;
                for (const Object* up = scene.find(scene.find(id)->parent); up != nullptr && !carried && steps < scene.objects().size(); ++steps) {
                    carried = all.count(up->id) > 0;
                    up = scene.find(up->parent);
                }
                if (!carried) moved.push_back(id);
            }
            const float seconds = number_in(args, "seconds", 1.0f, 0.05f, 60.0f);
            const Interpolation easing = interpolation_named(optional_string(args, "easing").value_or("ease_in_out"));
            Clip clip = motion_clip(scene, moved, args, seconds, easing);
            clip.name = scene.find(moved.front())->name + (args.contains("turn") ? " turn" : " slide");
            std::vector<ObjectId> clicked = moved;
            if (args.contains("clicked")) {
                clicked.clear();
                for (const std::string& name : required_names(args, "clicked")) clicked.push_back(require_object(scene, name).id);
            }
            const std::string added = scene.add_clip(std::move(clip));
            json clicked_names = json::array(), moved_names = json::array();
            for (const ObjectId id : clicked) {
                scene.find(id)->on_click = added;
                clicked_names.push_back(scene.find(id)->name);
            }
            for (const ObjectId id : moved) moved_names.push_back(scene.find(id)->name);
            return CommandResult::success({{"clicked", clicked_names}, {"moves", moved_names}, {"clip", added}, {"seconds", seconds},
                                           {"note", "clicking it in the Shapeword window plays this, and the next click plays it back; play_clip puts it on the timeline"}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "explode_objects";
        c.description =
            "Animate an exploded view: the parts of a model glide apart so that each can be seen, and with back: true together again. "
            "Name the model (any of its parts will do: all under its topmost parent, or else in its collection, are taken) or several parts. "
            "They go away from the middle and up, never into the ground, as location keys to play, render or export. Frame the camera for the "
            "wider model. The user can also do this just to look, without changing the scene: click a model in the Shapeword window and press E.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "One part or parent for a whole model, or the parts themselves."},
                "distance": {"type": "number", "minimum": 0.05, "maximum": 20, "description": "How far apart: 1 (default) puts each part twice as far from the middle as it is."},
                "start": {"type": "number", "minimum": 0, "maximum": 3000, "description": "Seconds on the timeline. Default 0."},
                "seconds": {"type": "number", "minimum": 0.05, "maximum": 60, "description": "How long they take. Default 1.5."},
                "back": {"type": "boolean", "description": "Put them together again after 'hold'. Default false."},
                "hold": {"type": "number", "minimum": 0, "maximum": 300, "description": "With back: seconds they stay apart. Default 1."}
            },
            "required": ["names"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            std::vector<ObjectId> parts;
            for (const std::string& name : required_names(args, "names")) parts.push_back(require_object(scene, name).id);
            if (parts.size() == 1) parts = ops::model_parts(scene, parts.front());
            if (parts.size() < 2) fail("there is only one part to move: name the parts, or give them a common parent or collection");
            const float distance = number_in(args, "distance", 1.0f, 0.05f, 20.0f);
            const float start = number_in(args, "start", 0.0f, 0.0f, 3000.0f);
            const float seconds = number_in(args, "seconds", 1.5f, 0.05f, 60.0f);
            const bool back = args.value("back", false);
            if (!back && args.contains("hold")) fail("'hold' goes with back: true");
            const float hold = number_in(args, "hold", 1.0f, 0.0f, 300.0f);
            std::vector<ObjectId> led;
            for (const ObjectId id : parts) {
                if (scene.find(id)->animation.has_path()) led.push_back(id);
            }
            if (!led.empty()) fail(names_of(scene, led) + " follows a path, which decides where it is: take it off the path first (follow_path)");

            ops::evaluate_modifiers(scene);
            const Scene together = posed(scene, start);
            const std::vector<ops::PartOffset> offsets = ops::explode(together, parts, distance);
            Scene apart = together;
            ops::move_parts(apart, offsets, 1.0f);
            for (const ops::PartOffset& p : offsets) {
                const glm::vec3 from = together.find(p.object)->transform.translation, to = apart.find(p.object)->transform.translation;
                std::vector<Keyframe>& keys = scene.find(p.object)->animation.location;
                set_keyframe(keys, {start, from, Interpolation::EaseInOut});
                set_keyframe(keys, {start + seconds, to, Interpolation::EaseInOut});
                if (back) {
                    set_keyframe(keys, {start + seconds + hold, to, Interpolation::EaseInOut});
                    set_keyframe(keys, {start + 2.0f * seconds + hold, from, Interpolation::EaseInOut});
                }
            }
            const Bounds bounds = apart.world_bounds();
            json result = {{"parts", offsets.size()}, {"apart_at", start + seconds}, {"animation_end", scene.animation_end()}};
            if (!bounds.empty) result["scene_bounds_apart"] = {{"min", to_json(bounds.min)}, {"max", to_json(bounds.max)}};
            if (back) result["together_at"] = start + 2.0f * seconds + hold;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
