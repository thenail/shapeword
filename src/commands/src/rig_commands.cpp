// Bones: making skeletons, binding meshes to them and posing them.

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/ik.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

constexpr std::size_t kMaxBones = 1000;  // in one call, and per skin
constexpr int kMaxChain = 10;

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument(message);
}

glm::vec3 vec3_of(const json& value, const std::string& what) {
    if (!value.is_array() || value.size() != 3) fail(what + " must be [x, y, z]");
    glm::vec3 v(0.0f);
    for (int i = 0; i < 3; ++i) {
        if (!value[static_cast<std::size_t>(i)].is_number()) fail(what + " must be [x, y, z]");
        v[i] = value[static_cast<std::size_t>(i)].get<float>();
        if (!std::isfinite(v[i]) || std::abs(v[i]) > 1e6f) fail(what + " must hold finite numbers");
    }
    return v;
}

std::string bone_list(const Scene& scene) {
    std::string names;
    int shown = 0;
    for (const Object& o : scene.objects()) {
        if (o.type != ObjectType::Bone) continue;
        if (shown == 20) {
            names += ", ...";
            break;
        }
        names += (shown++ ? ", " : "") + o.name;
    }
    return names.empty() ? std::string("there are no bones; make them with create_bones") : "bones: " + names;
}

Object& require_bone(Scene& scene, const std::string& name) {
    Object* o = scene.find_by_name(name);
    if (o == nullptr) fail("there is no bone called '" + name + "' (" + bone_list(scene) + ")");
    if (o->type != ObjectType::Bone) fail("'" + name + "' is not a bone (" + bone_list(scene) + ")");
    return *o;
}

glm::vec3 head_of(const Scene& scene, const Object& bone) {
    return bone_head(scene, bone);
}

glm::vec3 tail_of(const Scene& scene, const Object& bone) {
    return bone_tail(scene, bone);
}

std::string swap_side(const std::string& name) {
    const std::pair<const char*, const char*> words[] = {{"Left", "Right"}, {"left", "right"}, {"LEFT", "RIGHT"}};
    for (const auto& [a, b] : words) {
        for (const auto& [from, to] : {std::pair{a, b}, std::pair{b, a}}) {
            const std::size_t at = name.find(from);
            if (at != std::string::npos) return name.substr(0, at) + to + name.substr(at + std::string(from).size());
        }
    }
    const std::pair<const char*, const char*> ends[] = {{".L", ".R"}, {"_L", "_R"}, {".l", ".r"}, {"_l", "_r"}};
    for (const auto& [a, b] : ends) {
        for (const auto& [from, to] : {std::pair{a, b}, std::pair{b, a}}) {
            const std::string f(from);
            if (name.size() > f.size() && name.compare(name.size() - f.size(), f.size(), f) == 0) {
                return name.substr(0, name.size() - f.size()) + to;
            }
        }
    }
    return name + ".R";
}

json bone_json(const Scene& scene, const Object& bone) {
    json b = {{"name", bone.name}, {"head", to_json(head_of(scene, bone))}, {"tail", to_json(tail_of(scene, bone))}};
    if (const Object* parent = scene.find(bone.parent)) b["parent"] = parent->name;
    const glm::vec3 r = bone.transform.rotation;
    if (r != glm::vec3(0.0f)) b["rotation"] = to_json(r);
    return b;
}

// A bone and every bone below it.
std::vector<ObjectId> bones_under(const Scene& scene, ObjectId root) {
    std::vector<ObjectId> result{root};
    for (std::size_t i = 0; i < result.size(); ++i) {
        for (const ObjectId child : scene.children(result[i])) {
            const Object* c = scene.find(child);
            if (c != nullptr && c->type == ObjectType::Bone) result.push_back(child);
        }
    }
    return result;
}

struct Reach {
    std::string bone;
    std::optional<glm::vec3> point;
    std::string object;
    int chain = 2;
    std::optional<glm::vec3> bend;
    std::string pole;
};

std::vector<Reach> read_reaches(const json& args) {
    std::vector<Reach> result;
    if (!args.contains("reach")) return result;
    const json& value = args.at("reach");
    const json list = value.is_array() ? value : json::array({value});
    if (list.empty() || list.size() > 8) fail("'reach' must be one goal or a list of up to 8");
    for (const json& r : list) {
        if (!r.is_object()) fail("each 'reach' goal must be an object such as {\"bone\": \"Hand.L\", \"target\": [0.3, -0.2, 1.1]}");
        for (const auto& [key, _] : r.items()) {
            if (key != "bone" && key != "target" && key != "chain" && key != "bend" && key != "pole") {
                fail("unknown key '" + key + "' in 'reach' (expected bone, target, chain, bend, pole)");
            }
        }
        Reach goal;
        if (!r.contains("bone") || !r.at("bone").is_string()) fail("each 'reach' goal needs 'bone': the bone whose tail reaches the target");
        goal.bone = r.at("bone").get<std::string>();
        if (!r.contains("target")) fail("each 'reach' goal needs 'target': [x, y, z] or an object name");
        if (r.at("target").is_string()) {
            goal.object = r.at("target").get<std::string>();
        } else {
            goal.point = vec3_of(r.at("target"), "'reach' target");
        }
        if (r.contains("chain")) {
            if (!r.at("chain").is_number_integer()) fail("'chain' must be a whole number of bones, 1 to 10");
            goal.chain = r.at("chain").get<int>();
            if (goal.chain < 1 || goal.chain > kMaxChain) fail("'chain' must be 1 to 10 bones");
        }
        if (r.contains("bend")) {
            goal.bend = vec3_of(r.at("bend"), "'bend'");
            if (glm::length(*goal.bend) < 1e-6f) fail("'bend' must be a direction, not [0, 0, 0]");
        }
        if (r.contains("pole")) {
            if (!r.at("pole").is_string()) fail("'pole' must be an object name: the middle joint points toward it");
            if (r.contains("bend")) fail("give 'bend' or 'pole', not both");
            goal.pole = r.at("pole").get<std::string>();
        }
        result.push_back(std::move(goal));
    }
    return result;
}

// Poses the chain ending at goal.bone so its tail reaches the target; returns the distance left.
float solve_reach(Scene& work, const Reach& goal, const glm::vec3& target, std::vector<ObjectId>& touched) {
    Object& tip = require_bone(work, goal.bone);
    std::optional<glm::vec3> bend = goal.bend;
    if (!goal.pole.empty()) {
        const Object* pole = work.find_by_name(goal.pole);
        if (pole == nullptr) fail("'reach' pole names no object called '" + goal.pole + "'");
        const std::vector<Object*> chain = bone_chain(work, tip, goal.chain);
        bend = glm::vec3(work.world_matrix(*pole)[3]) - head_of(work, *chain.back());
    }
    return reach_with_chain(work, tip, goal.chain, target, bend, &touched);
}

}  // namespace

void register_rig_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_bones";
        c.description =
            "Make a skeleton for posing and animating: bones from a head point to a tail point, in world "
            "meters, each joined to a parent bone so it turns with it (a forearm with the upper arm). Then "
            "bind one smooth mesh (a subdivided body, a tail, a snake, a tentacle) to them with bind_skin so "
            "it bends with them, or hang rigid parts on a bone with 'parts' (a head ball on the head bone, a "
            "wheel arm on a crane bone): parts are parented and turn with the bone. Pose with pose_bones. "
            "Bones are made with no rotation, so a pose of [0, 0, 45] means 45 degrees from how they were "
            "made, about the axes of their parent bone. Put joints where things bend: a bone runs from one "
            "joint to the next (upper arm from shoulder to elbow, forearm from elbow to wrist), inside the "
            "mesh. 'mirror' makes the other side too: give the left limbs (+x, names with Left, .L or _L) and "
            "the right ones are made with the names swapped. Bones are not drawn in renders.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "bones": {"type": "array", "minItems": 1, "maxItems": 1000,
                          "description": "Parents before their children.",
                          "items": {"type": "object",
                                    "properties": {
                                        "name": {"type": "string"},
                                        "head": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Where the bone starts (its joint with the parent), world meters."},
                                        "tail": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Where it ends (the next joint)."},
                                        "parent": {"type": "string", "description": "The bone (or any object) it hangs from; it turns with it."},
                                        "parts": {"type": "array", "items": {"type": "string"}, "description": "Rigid objects that move with this bone (parented, keeping their place)."}
                                    },
                                    "required": ["name", "head", "tail"],
                                    "additionalProperties": false}},
                "mirror": {"type": "boolean", "description": "Also make the mirror image across x = 0 of every bone off the middle, named with Left/Right, .L/.R or _L/_R swapped. Its parts are the objects with the swapped names, if they exist."}
            },
            "required": ["bones"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const json& list = args.at("bones");
            if (!list.is_array() || list.empty()) fail("'bones' must be a non-empty list");
            if (list.size() > kMaxBones) fail("at most 1000 bones at once");
            bool mirror = false;
            if (args.contains("mirror")) {
                if (!args.at("mirror").is_boolean()) fail("'mirror' must be true or false");
                mirror = args.at("mirror").get<bool>();
            }
            struct Made {
                ObjectId id;
                std::string given;
                glm::vec3 head, tail;
                std::string parent;
                std::vector<std::string> parts;
            };
            std::vector<Made> made;
            std::unordered_map<std::string, ObjectId> by_given;  // names in this call come first
            json warnings = json::array();

            const auto parent_id = [&](const std::string& name, const std::string& of) -> ObjectId {
                if (name.empty()) return 0;
                if (const auto it = by_given.find(name); it != by_given.end()) return it->second;
                const Object* p = scene.find_by_name(name);
                if (p == nullptr) fail("bone '" + of + "': there is no parent called '" + name + "' (list parents before their children)");
                return p->id;
            };
            const auto make = [&](const std::string& name, const glm::vec3& head, const glm::vec3& tail, ObjectId parent) {
                if (glm::length(tail - head) < 1e-4f) fail("bone '" + name + "' has its head and tail at the same point");
                Object bone;
                bone.type = ObjectType::Bone;
                bone.name = name;
                bone.kind = "bone";
                bone.parent = parent;
                const Object* p = scene.find(parent);
                const glm::mat4 parent_world = p ? scene.world_matrix(*p) : glm::mat4(1.0f);
                bone.transform.translation = glm::vec3(glm::inverse(parent_world) * glm::vec4(head, 1.0f));
                const glm::mat4 world = parent_world * bone.transform.matrix();
                bone.bone.tail = glm::vec3(glm::inverse(world) * glm::vec4(tail, 1.0f));
                return scene.add(std::move(bone));
            };

            for (const json& entry : list) {
                if (!entry.is_object()) fail("each bone must be an object with name, head and tail");
                for (const auto& [key, _] : entry.items()) {
                    if (key != "name" && key != "head" && key != "tail" && key != "parent" && key != "parts") {
                        fail("unknown key '" + key + "' in a bone (expected name, head, tail, parent, parts)");
                    }
                }
                if (!entry.contains("name") || !entry.at("name").is_string() || entry.at("name").get<std::string>().empty()) {
                    fail("each bone needs a 'name'");
                }
                Made m;
                m.given = entry.at("name").get<std::string>();
                if (by_given.count(m.given)) fail("two bones are called '" + m.given + "'");
                if (!entry.contains("head") || !entry.contains("tail")) fail("bone '" + m.given + "' needs 'head' and 'tail'");
                m.head = vec3_of(entry.at("head"), "bone '" + m.given + "' head");
                m.tail = vec3_of(entry.at("tail"), "bone '" + m.given + "' tail");
                if (entry.contains("parent")) {
                    if (!entry.at("parent").is_string()) fail("bone '" + m.given + "': 'parent' must be a name");
                    m.parent = entry.at("parent").get<std::string>();
                }
                if (entry.contains("parts")) {
                    const json& parts = entry.at("parts");
                    if (!parts.is_array()) fail("bone '" + m.given + "': 'parts' must be a list of object names");
                    for (const json& p : parts) {
                        if (!p.is_string()) fail("bone '" + m.given + "': 'parts' must be a list of object names");
                        m.parts.push_back(p.get<std::string>());
                    }
                }
                m.id = make(m.given, m.head, m.tail, parent_id(m.parent, m.given));
                by_given[m.given] = m.id;
                made.push_back(std::move(m));
            }

            if (mirror) {
                const float eps = 1e-4f;
                std::unordered_map<std::string, std::string> mirrored;  // given name -> mirrored given name
                const std::size_t originals = made.size();
                for (std::size_t i = 0; i < originals; ++i) {
                    const Made m = made[i];
                    if (std::abs(m.head.x) <= eps && std::abs(m.tail.x) <= eps) continue;  // in the middle
                    Made copy;
                    copy.given = swap_side(m.given);
                    if (by_given.count(copy.given)) fail("mirroring '" + m.given + "' gives '" + copy.given + "', which is also in the list");
                    copy.head = glm::vec3(-m.head.x, m.head.y, m.head.z);
                    copy.tail = glm::vec3(-m.tail.x, m.tail.y, m.tail.z);
                    const auto parent = mirrored.find(m.parent);
                    copy.parent = parent != mirrored.end() ? parent->second : m.parent;
                    for (const std::string& part : m.parts) {
                        const std::string other = swap_side(part);
                        if (scene.find_by_name(other)) copy.parts.push_back(other);
                    }
                    copy.id = make(copy.given, copy.head, copy.tail, parent_id(copy.parent, copy.given));
                    by_given[copy.given] = copy.id;
                    mirrored[m.given] = copy.given;
                    made.push_back(std::move(copy));
                }
            }

            for (const Made& m : made) {
                for (const std::string& part : m.parts) {
                    Object& object = require_object(scene, part);
                    if (object.type == ObjectType::Bone) fail("'" + part + "' is a bone; give bones a 'parent' instead");
                    if (!scene.set_parent(object.id, m.id, true)) {
                        warnings.push_back("'" + part + "' could not keep its exact shape on bone '" + scene.find(m.id)->name + "'");
                    }
                }
            }

            json bones = json::array();
            for (const Made& m : made) {
                const Object& bone = *scene.find(m.id);
                json b = bone_json(scene, bone);
                if (!m.parts.empty()) b["parts"] = m.parts;
                if (bone.name != m.given) b["renamed_from"] = m.given;
                bones.push_back(std::move(b));
            }
            json result = {{"bones", std::move(bones)},
                           {"next", "bind_skin binds a mesh to these bones; pose_bones turns them or reaches for a point"}};
            if (!warnings.empty()) result["warnings"] = std::move(warnings);
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "bind_skin";
        c.description =
            "Bind meshes to bones so they bend with them, with automatic weights as Blender's: each part "
            "follows the bones nearest to it that it can reach without leaving the mesh (one leg does not "
            "pull the other), blending smoothly at the joints. The shape after its modifiers is what bends, "
            "so subdivision and bevels bend too. The mesh then follows only its bones: move the root bone to "
            "move the character. Bind with the bones in their rest pose (as made). The result counts the "
            "vertices each bone moves; a bone that moves none is outside the mesh or hidden by nearer ones. "
            "'preserve_volume' bends with dual quaternions (Blender's Preserve Volume): twisted wrists and sharply "
            "bent elbows and knees keep their thickness instead of pinching. 'smooth' blurs the weights over the "
            "surface for softer joints (also on imported weights). On meshes already bound, 'preserve_volume' or "
            "'smooth' alone changes just that and keeps the binding. 'unbind' frees the meshes again.";
        c.input_schema = json::parse(std::string(R"({
            "type": "object",
            "properties": {)") + kTargetProperties + R"(,
                "bones": {"type": "array", "items": {"type": "string"}, "description": "The bones to follow. Default every bone under 'root', or every bone in the scene."},
                "root": {"type": "string", "description": "A bone: it and every bone below it."},
                "preserve_volume": {"type": "boolean", "description": "Dual quaternion skinning: joints keep their volume when bent or twisted. Default false (linear, as glTF players bend)."},
                "smooth": {"type": "integer", "minimum": 0, "maximum": 20, "description": "Rounds of weight smoothing over the surface (0 none, 2-5 softer joints)."},
                "unbind": {"type": "boolean", "description": "Free the meshes from their bones; they keep their unbent shape."}
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::vector<ObjectId> targets = target_objects(scene, args);
            const bool unbind = args.contains("unbind") && args.at("unbind").is_boolean() && args.at("unbind").get<bool>();
            std::optional<bool> preserve;
            if (args.contains("preserve_volume")) {
                if (!args.at("preserve_volume").is_boolean()) fail("'preserve_volume' must be true or false");
                preserve = args.at("preserve_volume").get<bool>();
            }
            std::optional<int> smooth;
            if (args.contains("smooth")) {
                if (!args.at("smooth").is_number_integer() || args.at("smooth").get<int>() < 0 || args.at("smooth").get<int>() > 20) {
                    fail("'smooth' must be a whole number of rounds, 0 to 20");
                }
                smooth = args.at("smooth").get<int>();
            }
            const auto settings = [&](Object& o) {
                if (preserve) o.skin.preserve_volume = *preserve;
                if (smooth) o.skin.smooth = *smooth;
                o.skinned.reset();
                o.skinned_for.clear();
            };
            if (!unbind && (preserve || smooth) && !args.contains("bones") && !args.contains("root")) {
                bool all_bound = !targets.empty();
                for (const ObjectId id : targets) all_bound = all_bound && scene.find(id)->skin.bound();
                if (all_bound) {
                    json changed = json::array();
                    for (const ObjectId id : targets) {
                        Object& o = *scene.find(id);
                        settings(o);
                        changed.push_back({{"name", o.name}, {"preserve_volume", o.skin.preserve_volume}, {"smooth", o.skin.smooth}});
                    }
                    ops::evaluate_modifiers(scene);
                    return CommandResult::success({{"changed", std::move(changed)}});
                }
            }
            if (unbind) {
                if (args.contains("bones") || args.contains("root") || preserve || smooth) fail("'unbind' takes no 'bones', 'root', 'preserve_volume' or 'smooth'");
                json freed = json::array();
                for (const ObjectId id : targets) {
                    Object& o = *scene.find(id);
                    if (!o.skin.bound()) fail("'" + o.name + "' is not bound to bones");
                    o.skin = Skin{};
                    o.skinned.reset();
                    o.skinned_for.clear();
                    freed.push_back(o.name);
                }
                return CommandResult::success({{"unbound", freed}});
            }
            std::vector<ObjectId> bones;
            if (args.contains("bones") && args.contains("root")) fail("give 'bones' or 'root', not both");
            if (args.contains("bones")) {
                for (const std::string& name : required_names(args, "bones")) bones.push_back(require_bone(scene, name).id);
            } else if (args.contains("root")) {
                bones = bones_under(scene, require_bone(scene, required_string(args, "root")).id);
            } else {
                for (const Object& o : scene.objects()) {
                    if (o.type == ObjectType::Bone) bones.push_back(o.id);
                }
                if (bones.empty()) fail("there are no bones; make them with create_bones first");
            }
            std::sort(bones.begin(), bones.end());
            bones.erase(std::unique(bones.begin(), bones.end()), bones.end());
            if (bones.size() > kMaxBones) fail("at most 1000 bones per skin");
            // Stable order: as the bones appear in the scene.
            std::unordered_set<ObjectId> wanted(bones.begin(), bones.end());
            bones.clear();
            for (const Object& o : scene.objects()) {
                if (wanted.count(o.id)) bones.push_back(o.id);
            }

            json warnings = json::array();
            bool posed_now = false;
            for (const ObjectId id : bones) posed_now = posed_now || scene.find(id)->transform.rotation != glm::vec3(0.0f);
            if (posed_now) warnings.push_back("some bones are turned: their pose now is taken as the rest pose");

            for (const ObjectId id : targets) {
                Object& o = *scene.find(id);
                if (o.type != ObjectType::Mesh || !o.mesh) fail("'" + o.name + "' is not a mesh with a shape; only meshes bend with bones");
                if (std::find(bones.begin(), bones.end(), o.parent) != bones.end()) {
                    fail("'" + o.name + "' is a part of bone '" + scene.find(o.parent)->name + "' (parented); unparent it before binding it");
                }
                o.skin = Skin{};
                o.skin.bones = bones;
                for (const ObjectId b : bones) o.skin.bind_bones.push_back(scene.world_matrix(*scene.find(b)));
                o.skin.bind_mesh = scene.world_matrix(o);
                settings(o);
            }
            ops::evaluate_modifiers(scene);

            json meshes = json::array();
            for (const ObjectId id : targets) {
                const Object& o = *scene.find(id);
                json m = {{"name", o.name}};
                if (!o.skin.error.empty()) {
                    m["error"] = o.skin.error;
                } else if (o.skin.weights) {
                    std::vector<std::size_t> most(bones.size(), 0);
                    for (std::size_t i = 0; i < o.skin.weights->joints.size(); ++i) {
                        const glm::vec4& w = o.skin.weights->weights[i];
                        int top = 0;
                        for (int k = 1; k < 4; ++k) {
                            if (w[k] > w[top]) top = k;
                        }
                        ++most[o.skin.weights->joints[i][static_cast<std::size_t>(top)]];
                    }
                    json per_bone = json::object();
                    json idle = json::array();
                    for (std::size_t j = 0; j < bones.size(); ++j) {
                        const std::string& name = scene.find(bones[j])->name;
                        if (most[j] == 0) {
                            idle.push_back(name);
                        } else if (per_bone.size() < 40) {
                            per_bone[name] = most[j];
                        }
                    }
                    // Triangles that reach from one bone well into another cannot bend at the joint
                    // between them: they stay flat and stretch like a sheet.
                    {
                        const SkinWeights& w = *o.skin.weights;
                        const Mesh& base = *w.base;
                        const glm::mat4 world = o.skin.bind_mesh;
                        std::vector<float> length(bones.size());
                        for (std::size_t j = 0; j < bones.size(); ++j) {
                            const Object& bone = *scene.find(bones[j]);
                            length[j] = glm::length(glm::vec3(o.skin.bind_bones[j] * glm::vec4(bone.bone.tail, 0.0f)));
                        }
                        const auto dominant = [&](std::uint32_t v) {
                            int top = 0;
                            for (int k = 1; k < 4; ++k) {
                                if (w.weights[v][k] > w.weights[v][top]) top = k;
                            }
                            return w.joints[v][static_cast<std::size_t>(top)];
                        };
                        std::size_t stiff = 0;
                        for (std::size_t t = 0; t + 2 < base.indices.size(); t += 3) {
                            for (int e = 0; e < 3; ++e) {
                                const std::uint32_t a = base.indices[t + static_cast<std::size_t>(e)];
                                const std::uint32_t b = base.indices[t + static_cast<std::size_t>((e + 1) % 3)];
                                const std::uint16_t ja = dominant(a), jb = dominant(b);
                                if (ja == jb) continue;
                                const float edge = glm::length(glm::vec3(world * glm::vec4(base.positions[a] - base.positions[b], 0.0f)));
                                if (edge > 0.5f * std::min(length[ja], length[jb])) {
                                    ++stiff;
                                    break;
                                }
                            }
                        }
                        if (stiff > 0) {
                            m["triangles_across_joints"] = stiff;
                            warnings.push_back("'" + o.name + "' has " + std::to_string(stiff) +
                                               " long triangles reaching across joints: they cannot bend and stretch like sheets. "
                                               "Give it more rows where it bends (a subdivision or remesh modifier, not decimate)");
                        }
                    }
                    m["vertices"] = o.skin.weights->joints.size();
                    m["vertices_per_bone"] = std::move(per_bone);
                    if (!idle.empty()) {
                        m["bones_moving_nothing"] = idle;
                        if (idle.size() < bones.size()) {
                            warnings.push_back("in '" + o.name + "' some bones move no vertex most: they are outside it or nearer bones cover them");
                        }
                    }
                }
                meshes.push_back(std::move(m));
            }
            json result = {{"bound", std::move(meshes)}, {"bones", bones.size()}};
            if (!warnings.empty()) result["warnings"] = std::move(warnings);
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "pose_bones";
        c.description =
            "Pose a skeleton: turn bones by XYZ Euler degrees from their rest pose (about their parent bone's "
            "axes, so a forearm bends the same way however the upper arm is turned), and/or let a hand or foot "
            "reach for a point or an object ('reach': the chain of bones above it turns so its tail gets there; "
            "an arm or leg is 2 bones, 'bend' says which way the elbow or knee points). Bound meshes bend and "
            "parts follow. With 'time' the pose is keyframed (as set_keyframe rotation keys) to make an "
            "animation; keys hold before the first and after the last, so key the starting pose too. Without "
            "'time' the pose is the bones' still pose. 'rest' first puts every bone back as it was made.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "pose": {"type": "object", "additionalProperties": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                         "description": "Bone name -> rotation [x, y, z] in degrees from rest, e.g. {\"Forearm.L\": [-90, 0, 0], \"Head\": [0, 0, 30]}."},
                "reach": {"description": "A goal or a list of up to 8: {\"bone\": the last bone of the chain (a hand, a foot), \"target\": [x, y, z] or an object name, \"chain\": bones that turn (default 2: an arm or leg; 1 aims just this bone), \"bend\": [x, y, z] a direction for the middle joint (default: the way it bends now; a straight limb bends toward +y, backward for a figure facing -y: give [0, -1, 0] for knees), or \"pole\": an object the middle joint points toward}. For a reach that holds while things move (a foot planted on a moving marker) use set_ik."},
                "rest": {"type": "boolean", "description": "First put every bone in the scene back to its rest pose (rotation [0, 0, 0])."},
                "time": {"type": "number", "minimum": 0, "description": "Keyframe the pose at this time in seconds instead of setting the still pose."},
                "interpolation": {"type": "string", "enum": ["smooth", "linear", "step", "ease_in", "ease_out", "ease_in_out", "back", "bounce", "elastic"], "description": "With 'time': how the keys move to the next one. Default smooth."}
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            const std::optional<float> time = optional_number(args, "time");
            if (time && !(*time >= 0.0f && *time <= 3600.0f)) fail("'time' must be between 0 and 3600 seconds");
            Interpolation interpolation = Interpolation::Smooth;
            if (const std::optional<std::string> value = optional_string(args, "interpolation")) {
                if (!time) fail("'interpolation' needs 'time'");
                interpolation = interpolation_named(*value);
            }
            const bool rest = args.contains("rest") && args.at("rest").is_boolean() && args.at("rest").get<bool>();
            std::vector<std::pair<ObjectId, glm::vec3>> pose;
            if (args.contains("pose")) {
                const json& map = args.at("pose");
                if (!map.is_object()) fail("'pose' must map bone names to rotations, e.g. {\"Head\": [0, 0, 30]}");
                for (const auto& [name, value] : map.items()) {
                    pose.emplace_back(require_bone(scene, name).id, vec3_of(value, "the rotation of '" + name + "'"));
                }
            }
            const std::vector<Reach> reaches = read_reaches(args);
            if (pose.empty() && reaches.empty() && !rest) fail("give 'pose', 'reach' or 'rest'");
            for (const Reach& r : reaches) require_bone(scene, r.bone);

            // Work out the pose on a copy as it is at `time`, then write rotations or keys.
            Scene work = time ? posed(scene, *time) : scene;
            std::vector<ObjectId> touched;
            if (rest) {
                for (Object& o : work.objects_for_update()) {
                    if (o.type != ObjectType::Bone) continue;
                    o.transform.rotation = glm::vec3(0.0f);
                    touched.push_back(o.id);
                }
            }
            for (const auto& [id, rotation] : pose) {
                work.find(id)->transform.rotation = rotation;
                touched.push_back(id);
            }
            json reached = json::array();
            std::vector<ObjectId> posed_directly = touched;  // rotations given as numbers stay as given
            std::sort(posed_directly.begin(), posed_directly.end());
            for (const Reach& r : reaches) {
                glm::vec3 target(0.0f);
                if (r.point) {
                    target = *r.point;
                } else {
                    const Object* goal = work.find_by_name(r.object);
                    if (goal == nullptr) fail("'reach' target names no object called '" + r.object + "'");
                    target = aim_point(work, *goal);
                }
                const float left = solve_reach(work, r, target, touched);
                json g = {{"bone", r.bone}, {"distance_left", std::round(static_cast<double>(left) * 1e4) / 1e4}};
                if (left > 1e-3f) g["note"] = "out of reach: the chain points at the target as far as it goes";
                reached.push_back(std::move(g));
            }

            std::sort(touched.begin(), touched.end());
            touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
            json warnings = json::array();
            for (const ObjectId id : touched) {
                Object& bone = *scene.find(id);
                glm::vec3 rotation = work.find(id)->transform.rotation;
                if (!std::binary_search(posed_directly.begin(), posed_directly.end(), id)) {
                    // A solved turn continues the short way from the bone's rotation then.
                    const glm::vec3 before = time ? animated_transform(bone.transform, bone.animation, *time, true).rotation : bone.transform.rotation;
                    rotation = nearest_angles(rotation, before);
                }
                const bool clip_turns = std::any_of(bone.animation.plays.begin(), bone.animation.plays.end(),
                                                    [](const ClipPlay& p) { return p.track && !p.track->rotation.empty(); });
                if (time) {
                    const bool first = bone.animation.rotation.empty();
                    set_keyframe(bone.animation.rotation, Keyframe{*time, rotation, interpolation});
                    if (first && clip_turns) {
                        warnings.push_back("'" + bone.name + "' plays a clip; its own rotation keys now override the clip's turning of it");
                    }
                } else {
                    bone.transform.rotation = rotation;
                    if (!bone.animation.rotation.empty()) {
                        warnings.push_back("'" + bone.name + "' has rotation keys, which override its still pose; give 'time' to key this pose");
                    } else if (clip_turns) {
                        warnings.push_back("'" + bone.name + "' plays a clip that turns it, which overrides its still pose; give 'time' to key this pose over the clip");
                    }
                }
            }
            ops::evaluate_modifiers(scene);
            const Scene shown = time ? posed(scene, *time) : posed(scene, scene.time());
            json bones = json::array();
            for (const ObjectId id : touched) {
                if (bones.size() == 40) break;
                const Object& bone = *shown.find(id);
                json b = {{"name", bone.name}, {"rotation", to_json(bone.transform.rotation)}, {"tail", to_json(tail_of(shown, bone))}};
                bones.push_back(std::move(b));
            }
            json result = {{"bones", std::move(bones)}, {"posed", touched.size()}};
            if (time) {
                result["time"] = *time;
                result["animation_end"] = scene.animation_end();
            }
            if (!reached.empty()) result["reach"] = std::move(reached);
            if (!warnings.empty()) result["warnings"] = std::move(warnings);
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_ik";
        c.description =
            "Give a bone a live reach (inverse kinematics, Blender's IK constraint): at every moment of the "
            "animation the chain of bones ending at it turns so its tail touches the target object's origin, "
            "wherever the target is then. Key or path the target (an empty-like small object, often hidden) "
            "and the limb follows: feet that stay planted while the body moves, a hand that holds a moving "
            "handle, a tail or tentacle reaching for something. 'pole' names an object the elbow or knee "
            "points toward (put one in front of each knee); without it 'bend' gives that direction, kept "
            "relative to the body so it turns with the character. keep_rotation: true keeps the bones hanging "
            "from it (the foot below a shin) turned as in the keyed pose, so a foot stays flat while the knee "
            "bends. 'influence' mixes it with the keyed pose. "
            "Bound meshes bend with it in the viewer, renders and exports (baked into the glTF's keys). "
            "remove: true takes it away.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "bone": {"type": "string", "description": "The last bone of the chain: a hand, a foot, the tip of a tail."},
                "target": {"type": "string", "description": "The object whose origin it reaches for."},
                "chain": {"type": "integer", "minimum": 1, "maximum": 10, "description": "How many bones turn, from this one up: 2 for an arm or leg (default), 1 aims just this bone, more for a spine or tail."},
                "pole": {"type": "string", "description": "An object the middle joints point toward (knee or elbow direction); it may move too."},
                "bend": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Without 'pole': the world direction the middle joints point now, e.g. [0, -1, 0] for knees of a figure facing -y. Kept relative to the body. Default: the way the limb bends in its keyed pose."},
                "influence": {"type": "number", "minimum": 0, "maximum": 1, "description": "1 (default) reaches fully, 0 keeps the keyed pose, between mixes them."},
                "keep_rotation": {"type": "boolean", "description": "true: the bones hanging from this one (a foot below the shin, a hand below the forearm) keep the way they face in the world in the keyed pose, instead of tilting as the chain bends. Default false."},
                "remove": {"type": "boolean", "description": "Take the reach away; the bones go back to their own pose and keys."}
            },
            "required": ["bone"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& tip = require_bone(scene, required_string(args, "bone"));
            IkConstraint& ik = tip.animation.ik;
            if (args.contains("remove") && args.at("remove").is_boolean() && args.at("remove").get<bool>()) {
                for (const char* key : {"target", "chain", "pole", "bend", "influence", "keep_rotation"}) {
                    if (args.contains(key)) fail(std::string("'") + key + "' does not go with 'remove'");
                }
                if (ik.target == 0) fail("'" + tip.name + "' has no reach to remove");
                ik = IkConstraint{};
                ops::evaluate_modifiers(scene);
                return CommandResult::success({{"removed", tip.name}});
            }
            IkConstraint next = ik;
            if (args.contains("target")) {
                const Object* target = scene.find_by_name(required_string(args, "target"));
                if (target == nullptr) fail("there is no object called '" + required_string(args, "target") + "' to reach for");
                next.target = target->id;
            }
            if (next.target == 0) fail("give 'target': the object whose origin the bone reaches for");
            if (args.contains("chain")) {
                if (!args.at("chain").is_number_integer() || args.at("chain").get<int>() < 1 || args.at("chain").get<int>() > kMaxChain) {
                    fail("'chain' must be 1 to 10 bones");
                }
                next.chain = args.at("chain").get<int>();
            }
            const std::vector<Object*> chain = bone_chain(scene, tip, next.chain);
            if (static_cast<int>(chain.size()) < next.chain) fail("'" + tip.name + "' has only " + std::to_string(chain.size()) + " bones above it (itself included); give a shorter 'chain'");
            // A target or pole that hangs from the chain would move as the chain reaches: no fixed goal.
            const auto hangs_from_chain = [&](ObjectId id) {
                for (const Object* o = scene.find(id); o != nullptr; o = scene.find(o->parent)) {
                    if (std::any_of(chain.begin(), chain.end(), [&](const Object* b) { return b->id == o->id; })) return true;
                }
                return false;
            };
            if (hangs_from_chain(next.target)) fail("the target hangs from the bones that reach for it; give an object outside the chain");
            if (args.contains("pole") && args.contains("bend")) fail("give 'pole' or 'bend', not both");
            if (args.contains("pole")) {
                const Object* pole = scene.find_by_name(required_string(args, "pole"));
                if (pole == nullptr) fail("there is no object called '" + required_string(args, "pole") + "' for the pole");
                if (hangs_from_chain(pole->id)) fail("the pole hangs from the bones it steers; give an object outside the chain");
                next.pole = pole->id;
                next.bend_set = false;
            }
            if (args.contains("bend")) {
                const glm::vec3 bend = vec3_of(args.at("bend"), "'bend'");
                if (glm::length(bend) < 1e-6f) fail("'bend' must be a direction, not [0, 0, 0]");
                // Into the space of the top bone's parent, so it turns with the body.
                next.bend = glm::transpose(turn_of(scene.parent_matrix(*chain.back()))) * glm::normalize(bend);
                next.bend_set = true;
                next.pole = 0;
            }
            if (args.contains("influence")) {
                const std::optional<float> v = optional_number(args, "influence");
                if (!v || !(*v >= 0.0f && *v <= 1.0f)) fail("'influence' must be 0 to 1");
                next.influence = *v;
            }
            if (args.contains("keep_rotation")) {
                if (!args.at("keep_rotation").is_boolean()) fail("'keep_rotation' must be true or false");
                next.keep_rotation = args.at("keep_rotation").get<bool>();
            }
            ik = next;
            ops::evaluate_modifiers(scene);
            const Scene shown = posed(scene, scene.time());
            json bones = json::array();
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) bones.push_back((*it)->name);
            const Object& posed_tip = *shown.find(tip.id);
            const glm::vec3 goal(shown.world_matrix(*shown.find(ik.target))[3]);
            const float left = glm::length(tail_of(shown, posed_tip) - goal);
            json result = {{"bone", tip.name}, {"target", scene.find(ik.target)->name}, {"chain", bones},
                           {"tail_now", to_json(tail_of(shown, posed_tip))}, {"distance_left", std::round(left * 10000.0f) / 10000.0f}};
            if (ik.pole != 0) result["pole"] = scene.find(ik.pole)->name;
            if (left > 1e-3f && ik.influence >= 1.0f) result["note"] = "out of reach at the scene's time: the chain points at the target as far as it goes";
            json warnings = json::array();
            for (const Object* b : chain) {
                if (!b->animation.rotation.empty() && ik.influence >= 1.0f) {
                    warnings.push_back("'" + b->name + "' has rotation keys, which the reach overrides (they still decide which way it bends)");
                }
            }
            if (!warnings.empty()) result["warnings"] = std::move(warnings);
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
