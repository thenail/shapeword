// Animation clips: named pieces of animation kept in the scene's library and played on the timeline.

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/path.hpp"

namespace shapeword::detail {
namespace {

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument(message);
}

json schema(const std::string& text) {
    return json::parse(text);
}

float round4(float v) {
    return std::round(v * 10000.0f) / 10000.0f;
}

const Clip& require_clip(const Scene& scene, const std::string& name) {
    if (const Clip* clip = scene.find_clip(name)) return *clip;
    std::string list;
    for (const Clip& c : scene.clips()) list += (list.empty() ? "'" : ", '") + c.name + "'";
    fail("there is no clip '" + name + "'" + (list.empty() ? std::string("; the scene has none (create_clip, or import_gltf a file with animations)")
                                                         : "; the scene has " + list));
}

// The objects a clip moves whose parent it does not move: what carries the rest.
std::vector<ObjectId> clip_roots(const Scene& scene, const Clip& clip) {
    std::vector<ObjectId> roots;
    for (const auto& [id, track] : clip.tracks) {
        const Object* o = scene.find(id);
        if (o != nullptr && (o->parent == 0 || !clip.tracks.count(o->parent))) roots.push_back(id);
    }
    return roots;
}

struct Gait {
    float speed = 0.0f;   // over the ground, in meters a second
    glm::vec3 direction;  // the way it goes
};

// How fast a walk or run cycle moves over the ground: how far its root goes, or for a cycle that
// walks in place the speed at which what touches the ground slides back while it is down: the
// vertices of a mesh the clip's bones bend near the lowest they get, or for bare bones the tips of
// the lowest end bones (the feet). None for clips that do not step.
std::optional<Gait> gait_of(const Scene& scene, const Clip& clip) {
    if (clip.length <= 0.0f) return std::nullopt;
    const std::vector<ObjectId> roots = clip_roots(scene, clip);
    if (roots.empty()) return std::nullopt;
    // A clip that carries its character forward goes as fast as it does.
    for (const ObjectId root : roots) {
        const ClipTrack& track = *clip.tracks.at(root);
        if (track.location.size() < 2) continue;
        const Object& o = *scene.find(root);
        glm::vec3 travel = glm::mat3(scene.parent_matrix(o)) * (track.location.back().value - track.location.front().value);
        travel.z = 0.0f;
        if (glm::length(travel) > 1e-4f) return Gait{glm::length(travel) / clip.length, glm::normalize(travel)};
    }

    // A mesh bent by the clip's bones, with its weights.
    const Object* skinned_mesh = nullptr;
    std::shared_ptr<const SkinWeights> weights;
    for (const Object& o : scene.objects()) {
        if (!o.skin.bound() || o.skin.bones.size() != o.skin.bind_bones.size()) continue;
        std::shared_ptr<const SkinWeights> w = o.skin.weights ? o.skin.weights : o.skin.given;
        if (!w || !w->base || w->joints.size() != w->base->positions.size() || w->weights.size() != w->joints.size()) continue;
        bool moved = false;
        for (const ObjectId b : o.skin.bones) moved = moved || clip.tracks.count(b) > 0;
        if (!moved) continue;
        if (skinned_mesh == nullptr || w->base->positions.size() > weights->base->positions.size()) {
            skinned_mesh = &o;
            weights = std::move(w);
        }
    }
    std::vector<ObjectId> feet;  // bare bones: the end bones
    std::vector<std::size_t> vertices;
    float mesh_height = 0.0f;
    if (skinned_mesh != nullptr) {
        // What can touch the ground: the bottom quarter of the mesh as it was bound.
        const std::vector<glm::vec3>& positions = weights->base->positions;
        float low = 1e30f, high = -1e30f;
        for (const glm::vec3& p : positions) {
            const float z = (skinned_mesh->skin.bind_mesh * glm::vec4(p, 1.0f)).z;
            low = std::min(low, z);
            high = std::max(high, z);
        }
        mesh_height = high - low;
        for (std::size_t v = 0; v < positions.size(); ++v) {
            if ((skinned_mesh->skin.bind_mesh * glm::vec4(positions[v], 1.0f)).z <= low + 0.25f * (high - low)) vertices.push_back(v);
        }
        if (vertices.size() > 1500) {
            const std::size_t stride = vertices.size() / 1500 + 1;
            std::vector<std::size_t> fewer;
            for (std::size_t i = 0; i < vertices.size(); i += stride) fewer.push_back(vertices[i]);
            vertices = std::move(fewer);
        }
    } else {
        for (const auto& [id, track] : clip.tracks) {
            const Object* o = scene.find(id);
            if (o == nullptr || o->type != ObjectType::Bone) continue;
            bool leaf = true;
            for (const ObjectId child : scene.children(id)) {
                const Object* c = scene.find(child);
                leaf = leaf && !(c != nullptr && c->type == ObjectType::Bone);
            }
            if (leaf) feet.push_back(id);
        }
        if (feet.size() < 2) return std::nullopt;
    }

    // Where each point is through the cycle, in the world, and where the body is.
    Scene pose = scene;
    const int samples = std::clamp(static_cast<int>(clip.length * 200.0f), 120, 200);
    const float dt = clip.length / static_cast<float>(samples);
    const std::size_t points = skinned_mesh != nullptr ? vertices.size() : feet.size();
    std::vector<std::vector<glm::vec3>> at(static_cast<std::size_t>(samples) + 1, std::vector<glm::vec3>(points));
    std::vector<glm::mat4> bend;
    for (int i = 0; i <= samples; ++i) {
        const float t = dt * static_cast<float>(i);
        for (const auto& [id, track] : clip.tracks) {
            const Object* rest = scene.find(id);
            Object* o = pose.find(id);
            if (rest == nullptr || o == nullptr) continue;
            ClipPlay play;
            play.track = track;
            play.length = clip.length;
            o->transform = played_transform(rest->transform, {play}, t, rest->type == ObjectType::Bone);
        }
        std::vector<glm::vec3>& now = at[static_cast<std::size_t>(i)];
        if (skinned_mesh != nullptr) {
            // Each bone takes the mesh as bound to the world now.
            const Skin& skin = skinned_mesh->skin;
            bend.resize(skin.bones.size());
            for (std::size_t b = 0; b < skin.bones.size(); ++b) {
                const Object* bone = pose.find(skin.bones[b]);
                bend[b] = (bone != nullptr ? pose.world_matrix(*bone) : skin.bind_bones[b]) * glm::inverse(skin.bind_bones[b]) * skin.bind_mesh;
            }
            for (std::size_t k = 0; k < vertices.size(); ++k) {
                const std::size_t v = vertices[k];
                const glm::vec4 p(weights->base->positions[v], 1.0f);
                glm::vec3 sum(0.0f);
                for (int j = 0; j < 4; ++j) {
                    const float w = weights->weights[v][j];
                    const std::size_t joint = weights->joints[v][static_cast<std::size_t>(j)];
                    if (w > 0.0f && joint < bend.size()) sum += w * glm::vec3(bend[joint] * p);
                }
                now[k] = sum;
            }
        } else {
            for (std::size_t f = 0; f < feet.size(); ++f) {
                const Object& bone = *pose.find(feet[f]);
                now[f] = pose.world_matrix(bone) * glm::vec4(bone.bone.tail, 1.0f);
            }
        }
    }
    float lowest = 1e30f, highest = -1e30f;
    for (const auto& now : at) {
        for (const glm::vec3& p : now) {
            lowest = std::min(lowest, p.z);
            highest = std::max(highest, p.z);
        }
    }
    const float height = highest - lowest;
    if (!(height > 1e-6f)) return std::nullopt;
    // A point is down near the lowest anything gets: within 1% of the mesh's height, and for a
    // foot bone near the bottom of its own swing.
    std::vector<float> down(points);
    for (std::size_t k = 0; k < points; ++k) {
        float low = 1e30f, high = -1e30f;
        for (const auto& now : at) {
            low = std::min(low, now[k].z);
            high = std::max(high, now[k].z);
        }
        if (skinned_mesh != nullptr) {
            down[k] = lowest + 0.01f * mesh_height;
        } else {
            down[k] = low > lowest + 0.05f * height ? -1e30f  // not a foot: it never gets near the ground
                                                    : low + 0.1f * (high - low) + 1e-5f;
        }
    }
    std::vector<glm::vec3> slides;
    glm::vec3 sum(0.0f);
    for (int i = 1; i < samples; ++i) {
        const auto& before = at[static_cast<std::size_t>(i - 1)];
        const auto& after = at[static_cast<std::size_t>(i + 1)];
        const auto& now = at[static_cast<std::size_t>(i)];
        for (std::size_t k = 0; k < points; ++k) {
            if (now[k].z > down[k] || before[k].z > down[k] || after[k].z > down[k]) continue;  // lifted
            glm::vec3 v = (after[k] - before[k]) / (2.0f * dt);  // what carries the clip stands still
            v.z = 0.0f;
            slides.push_back(v);
            sum += v;
        }
    }
    if (slides.size() < 3 || !(glm::length(sum) > 1e-6f)) return std::nullopt;
    // How fast they slide back, leaving out any sideways roll of a foot.
    const glm::vec3 back = glm::normalize(sum);
    std::vector<float> speeds;
    for (const glm::vec3& v : slides) speeds.push_back(glm::dot(v, back));
    std::nth_element(speeds.begin(), speeds.begin() + static_cast<std::ptrdiff_t>(speeds.size() / 2), speeds.end());
    const float speed = speeds[speeds.size() / 2];
    if (!(speed > 1e-3f)) return std::nullopt;
    return Gait{speed, -back};
}

// Every play on the timeline, once each (all the objects of a clip share it).
json timeline_json(const Scene& scene, const std::string& only = {}) {
    std::set<std::tuple<float, std::string, float, float, float>> seen;
    json list = json::array();
    std::vector<const ClipPlay*> plays;
    for (const Object& o : scene.objects()) {
        for (const ClipPlay& p : o.animation.plays) {
            if (!only.empty() && p.clip != only) continue;
            if (seen.insert({p.start, p.clip, p.speed, p.repeat, p.blend}).second) plays.push_back(&p);
        }
    }
    std::sort(plays.begin(), plays.end(), [](const ClipPlay* a, const ClipPlay* b) { return a->start < b->start; });
    for (const ClipPlay* p : plays) {
        json j = {{"clip", p->clip}, {"start", round4(p->start)}, {"end", round4(p->end())}, {"repeat", round4(p->repeat)}};
        if (p->speed != 1.0f) j["speed"] = round4(p->speed);
        if (p->blend > 0.0f) j["blend"] = round4(p->blend);
        list.push_back(std::move(j));
    }
    return list;
}

}  // namespace

json clip_to_json(const Scene& scene, const Clip& clip, bool measure) {
    json names = json::array();
    for (const auto& [id, track] : clip.tracks) {
        if (names.size() >= 20) break;
        if (const Object* o = scene.find(id)) names.push_back(o->name);
    }
    json j = {{"name", clip.name}, {"length", round4(clip.length)}, {"objects", clip.tracks.size()}, {"moves", names}};
    if (clip.tracks.size() > names.size()) j["objects_not_listed"] = clip.tracks.size() - names.size();
    if (measure) {
        if (const std::optional<Gait> gait = gait_of(scene, clip)) {
            j["ground_speed"] = round4(gait->speed);
            j["heading"] = to_json(gait->direction);
        }
    }
    const json plays = timeline_json(scene, clip.name);
    if (!plays.empty()) j["plays"] = plays;
    return j;
}

json clips_to_json(const Scene& scene) {
    json list = json::array();
    for (const Clip& clip : scene.clips()) list.push_back(clip_to_json(scene, clip, false));
    return list;
}

void register_clip_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_clip";
        c.description =
            "Make a named animation clip from keyframes, to play any number of times with play_clip: key one walk "
            "cycle (or a wave, a jump, a door swinging) once, make it a clip, then loop it, sequence it with other "
            "clips and blend between them. Takes the keys of the named objects (default: every object with keys) "
            "between start and end (default: their first and last key) and, unless keep_keys is true, moves them "
            "into the clip, so the objects stand still until the clip is played. delete: true removes a clip and "
            "its plays. Imported glTF animations are clips already. Walk and run cycles report their ground_speed "
            "(how fast their planted feet move under the body) and heading.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The clip's name, e.g. \"Walk\". A name in use gets a suffix (\"Walk.001\")."},
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                          "description": "Objects whose keys go into the clip (bones of a skeleton, parts of a machine). Default: every object with keys."},
                "collection": {"type": "string", "description": "Take the keys of this collection's objects."},
                "start": {"type": "number", "minimum": 0, "description": "Seconds: keys from here become the clip's time 0. Default: the first key."},
                "end": {"type": "number", "minimum": 0, "description": "Seconds: the clip's end. Default: the last key."},
                "keep_keys": {"type": "boolean", "description": "Leave the keys on the objects too. Default false (they move into the clip)."},
                "delete": {"type": "boolean", "description": "Delete the clip 'name' and every play of it instead."}
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::string name = required_string(args, "name");
            if (name.empty() || name.size() > 200) fail("'name' must be 1 to 200 characters");
            if (args.contains("delete")) {
                if (!args.at("delete").is_boolean()) fail("'delete' must be true or false");
                if (args.at("delete").get<bool>()) {
                    require_clip(scene, name);
                    scene.remove_clip(name);
                    return CommandResult::success({{"deleted", name}, {"clips", clips_to_json(scene)}, {"animation_end", scene.animation_end()}});
                }
            }
            std::vector<ObjectId> ids = target_objects(scene, args, false);
            if (ids.empty()) {
                for (const Object& o : scene.objects()) {
                    if (!o.animation.location.empty() || !o.animation.rotation.empty() || !o.animation.scale.empty() || !o.animation.shapes.empty()) {
                        ids.push_back(o.id);
                    }
                }
            }
            float first = 1e30f, last = -1e30f;
            for (const ObjectId id : ids) {
                const Animation& a = scene.find(id)->animation;
                std::vector<const std::vector<Keyframe>*> channels = {&a.location, &a.rotation, &a.scale};
                for (const auto& [shape, keys] : a.shapes) channels.push_back(&keys);
                for (const std::vector<Keyframe>* keys : channels) {
                    if (keys->empty()) continue;
                    first = std::min(first, keys->front().time);
                    last = std::max(last, keys->back().time);
                }
            }
            if (first > last) fail("none of those objects has keyframes to make a clip from (set_keyframe or pose_bones with 'time')");
            const float start = optional_number(args, "start").value_or(first);
            const float end = optional_number(args, "end").value_or(last);
            if (!(start >= 0.0f) || !(end <= 3600.0f)) fail("'start' and 'end' must be from 0 to 3600 seconds");
            if (!(end > start)) fail("'end' must be after 'start' (the keys run from " + std::to_string(first) + " to " + std::to_string(last) + " s)");
            bool keep = false;
            if (args.contains("keep_keys")) {
                if (!args.at("keep_keys").is_boolean()) fail("'keep_keys' must be true or false");
                keep = args.at("keep_keys").get<bool>();
            }

            constexpr float kEdge = 1e-4f;
            Clip clip;
            clip.name = name;
            clip.length = end - start;
            for (const ObjectId id : ids) {
                Object& o = *scene.find(id);
                auto track = std::make_shared<ClipTrack>();
                bool any = false;
                std::vector<std::tuple<std::vector<Keyframe>*, std::vector<Keyframe>*, glm::vec3>> channels = {
                    {&o.animation.location, &track->location, o.transform.translation},
                    {&o.animation.rotation, &track->rotation, o.transform.rotation},
                    {&o.animation.scale, &track->scale, o.transform.scale}};
                for (auto& [shape, keys] : o.animation.shapes) {
                    const std::size_t at = o.shapes ? o.shapes->index_of(shape) : 0;
                    const float rest = o.shapes && at < o.shape_values.size() ? o.shape_values[at] : 0.0f;
                    channels.emplace_back(&keys, &track->shapes[shape], glm::vec3(rest, 0.0f, 0.0f));
                }
                for (auto [keys, out, rest] : channels) {
                    if (keys->empty()) continue;
                    // The channel as it is at the clip's start and end, with every key between.
                    const auto interpolation_at = [&](float t) {
                        Interpolation i = keys->front().interpolation;
                        for (const Keyframe& k : *keys) {
                            if (k.time <= t + kEdge) i = k.interpolation;
                        }
                        return i;
                    };
                    out->push_back({0.0f, sample(*keys, start, rest), interpolation_at(start)});
                    for (const Keyframe& k : *keys) {
                        if (k.time > start + kEdge && k.time < end - kEdge) out->push_back({k.time - start, k.value, k.interpolation});
                    }
                    out->push_back({end - start, sample(*keys, end, rest), interpolation_at(end)});
                    if (!keep) {
                        std::erase_if(*keys, [&](const Keyframe& k) { return k.time >= start - kEdge && k.time <= end + kEdge; });
                    }
                    any = true;
                }
                std::erase_if(track->shapes, [](const auto& c) { return c.second.empty(); });
                std::erase_if(o.animation.shapes, [](const auto& c) { return c.second.empty(); });
                if (any) clip.tracks[id] = std::move(track);
            }
            if (clip.tracks.empty()) fail("none of those objects has keyframes between start and end");
            const std::string added = scene.add_clip(std::move(clip));
            json result = {{"clip", clip_to_json(scene, *scene.find_clip(added), true)}};
            if (!keep) result["note"] = "the keys moved into the clip: the objects hold still until it is played (play_clip)";
            result["animation_end"] = scene.animation_end();
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "play_clip";
        c.description =
            "Play an animation clip (from create_clip or an imported glTF file) on the timeline: from 'start', "
            "'repeat' times through or looped 'until' a time, at 'speed', fading in over 'blend' seconds from what "
            "played before. A walk that moves forward keeps going on each repeat. Plays without a start follow the "
            "last play on the same objects, blending in over 0.3 s, so walk, then run, then idle is three calls. "
            "pace_path: true fits a walk or run to the path its character follows (follow_path on its root bone or "
            "on what carries it): the speed is set from the clip's ground_speed so the feet do not slide, and it "
            "loops over the path's time. An object's own keys override a clip on the same channel. clear: true "
            "removes the clip's plays (all plays without 'clip'). Returns the timeline.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "clip": {"type": "string", "description": "The clip's name."},
                "start": {"type": "number", "minimum": 0, "description": "Seconds. Default: where the last play on the clip's objects ends (0 if none)."},
                "repeat": {"type": "number", "exclusiveMinimum": 0, "description": "Times through the clip; 2.5 stops halfway through the third. Default 1."},
                "until": {"type": "number", "minimum": 0, "description": "Loop until this time (seconds) instead of giving 'repeat'."},
                "speed": {"type": "number", "exclusiveMinimum": 0, "description": "Playback speed: 2 plays it twice as fast. Default 1."},
                "blend": {"type": "number", "minimum": 0, "description": "Seconds to fade in from the pose before. Default 0.3 after another play, else 0."},
                "pace_path": {"type": "boolean", "description": "Fit a walk or run to the path its character follows: speed from ground_speed, looping over the path's time."},
                "clear": {"type": "boolean", "description": "Remove the plays of 'clip' (or of every clip) instead."}
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const auto flag = [&](const char* key) {
                if (!args.contains(key)) return false;
                if (!args.at(key).is_boolean()) fail(std::string("'") + key + "' must be true or false");
                return args.at(key).get<bool>();
            };
            const std::optional<std::string> name = optional_string(args, "clip");
            if (flag("clear")) {
                std::size_t removed = 0;
                if (name) require_clip(scene, *name);
                for (Object& o : scene.objects_for_update()) {
                    removed += std::erase_if(o.animation.plays, [&](const ClipPlay& p) { return !name || p.clip == *name; });
                }
                return CommandResult::success({{"removed_from_objects", removed}, {"timeline", timeline_json(scene)}, {"animation_end", scene.animation_end()}});
            }
            if (!name) fail("'clip' is required (the scene's clips: get_scene lists them)");
            const Clip& clip = require_clip(scene, *name);
            json warnings = json::array();

            // Where the last play on these objects ends: the default start, and what there is to blend from.
            float previous_end = -1.0f;
            for (const auto& [id, track] : clip.tracks) {
                if (const Object* o = scene.find(id)) {
                    for (const ClipPlay& p : o->animation.plays) previous_end = std::max(previous_end, p.end());
                }
            }
            ClipPlay play;
            play.length = clip.length;
            play.start = optional_number(args, "start").value_or(std::max(previous_end, 0.0f));
            play.speed = optional_number(args, "speed").value_or(1.0f);
            if (!(play.speed >= 0.001f) || play.speed > 1000.0f) fail("'speed' must be from 0.001 to 1000");
            std::optional<float> until = optional_number(args, "until");

            if (flag("pace_path")) {
                const std::optional<Gait> gait = gait_of(scene, clip);
                if (!gait) fail("'" + clip.name + "' does not step like a walk or run (no feet that stay down while the body moves), so it cannot be paced to a path");
                const Object* walker = nullptr;
                for (const ObjectId root : clip_roots(scene, clip)) {
                    for (const Object* o = scene.find(root); o != nullptr && walker == nullptr; o = o->parent != 0 ? scene.find(o->parent) : nullptr) {
                        if (o->animation.has_path()) walker = o;
                    }
                }
                if (walker == nullptr) fail("nothing that carries '" + clip.name + "' follows a path: give its root bone (or what it rides on) one with follow_path first");
                const PathMotion& path = walker->animation.path;
                const float length = PathCurve(path.points, path.smooth, path.closed).length() * glm::length(glm::vec3(scene.parent_matrix(*walker)[0]));
                const float path_speed = length / std::max(path.end - path.start, 1e-3f);
                if (args.contains("speed")) warnings.push_back("'speed' was replaced by the speed that matches the path");
                play.speed = std::clamp(path_speed / gait->speed, 0.01f, 1000.0f);
                if (!args.contains("start")) play.start = path.start;
                if (!until && !args.contains("repeat")) until = path.end;
                if (path.ease) {
                    warnings.push_back("'" + walker->name + "' starts and stops gently along its path, so the feet slide a little at both ends; "
                                       "follow_path with timing \"linear\" keeps every step planted");
                }
            }
            if (until) {
                if (!(*until > play.start)) fail("'until' must be after the start (" + std::to_string(play.start) + " s)");
                if (args.contains("repeat")) fail("give 'repeat' or 'until', not both");
                play.repeat = clip.length > 0.0f ? (*until - play.start) * play.speed / clip.length : 1.0f;
            } else {
                play.repeat = optional_number(args, "repeat").value_or(1.0f);
            }
            if (!(play.repeat >= 0.001f) || play.repeat > 100000.0f) fail(until ? "'until' is too close to the start" : "'repeat' must be from 0.001 to 100000");
            // Blend in from an earlier play on the same objects, if there is one.
            bool after_another = false;
            for (const auto& [id, track] : clip.tracks) {
                if (const Object* o = scene.find(id)) {
                    for (const ClipPlay& p : o->animation.plays) after_another = after_another || p.start < play.start - 1e-4f;
                }
            }
            play.blend = optional_number(args, "blend").value_or(after_another ? std::min(0.3f, clip.length / play.speed * 0.5f) : 0.0f);
            if (!(play.blend >= 0.0f) || play.blend > 3600.0f) fail("'blend' must be from 0 to 3600 seconds");
            if (!(play.start >= 0.0f)) fail("'start' must be 0 or more");
            if (play.start > 3600.0f || play.end() > 3600.0f) fail("plays must end within an hour");

            const std::size_t count = play_clip(scene, clip.name, play);
            // Own keys on the same channels win over the clip.
            std::vector<std::string> overriding;
            for (const auto& [id, track] : clip.tracks) {
                const Object* o = scene.find(id);
                if (o == nullptr) continue;
                if ((!track->location.empty() && !o->animation.location.empty()) || (!track->rotation.empty() && !o->animation.rotation.empty()) ||
                    (!track->scale.empty() && !o->animation.scale.empty())) {
                    overriding.push_back(o->name);
                }
            }
            if (!overriding.empty()) {
                std::string list;
                for (std::size_t i = 0; i < overriding.size() && i < 5; ++i) list += (i ? ", '" : "'") + overriding[i] + "'";
                warnings.push_back(list + (overriding.size() > 5 ? " and others have" : overriding.size() > 1 ? " have" : " has") +
                                   " keyframes of their own, which override the clip on those channels (delete_keyframes to let it show)");
            }
            json result = {{"played", {{"clip", clip.name}, {"start", round4(play.start)}, {"end", round4(play.end())}, {"repeat", round4(play.repeat)},
                                       {"speed", round4(play.speed)}, {"blend", round4(play.blend)}, {"objects", count}}},
                           {"timeline", timeline_json(scene)},
                           {"animation_end", scene.animation_end()}};
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
