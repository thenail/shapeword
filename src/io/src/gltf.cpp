#include "shapeword/io/gltf.hpp"

#include <algorithm>
#include <cmath>
#include <array>
#include <cstring>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/core/ik.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/material_graph.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/uv_project.hpp"

namespace shapeword::io {
namespace {

using nlohmann::json;

constexpr std::uint32_t kGlbMagic = 0x46546C67;  // "glTF"
constexpr std::uint32_t kChunkJson = 0x4E4F534A;
constexpr std::uint32_t kChunkBin = 0x004E4942;
constexpr int kArrayBuffer = 34962;
constexpr int kElementArrayBuffer = 34963;
constexpr int kFloat = 5126;
constexpr int kUnsignedInt = 5125;
constexpr int kUnsignedShort = 5123;
constexpr int kTriangles = 4;
constexpr int kNoTarget = 0;
constexpr int kLinear = 9729;
constexpr int kLinearMipmapLinear = 9987;
constexpr int kRepeat = 10497;
constexpr int kClampToEdge = 33071;
constexpr int kMirroredRepeat = 33648;
constexpr int kPatternImageSize = 512;
constexpr int kGraphAtlasSize = 1024;  // a node material baked over an object's own layout

json vec3(const glm::vec3& v) {
    return json::array({v.x, v.y, v.z});
}

class GlbBuilder {
public:
    // Appends raw bytes as a new buffer view and returns its index.
    int add_buffer_view(const void* data, std::size_t size, int target) {
        while (bin_.size() % 4 != 0) bin_.push_back(0);
        const std::size_t offset = bin_.size();
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        bin_.insert(bin_.end(), bytes, bytes + size);
        json view = {{"buffer", 0}, {"byteOffset", offset}, {"byteLength", size}};
        if (target != kNoTarget) view["target"] = target;
        buffer_views_.push_back(std::move(view));
        return static_cast<int>(buffer_views_.size() - 1);
    }

    int add_accessor(json accessor) {
        accessors_.push_back(std::move(accessor));
        return static_cast<int>(accessors_.size() - 1);
    }

    std::vector<std::uint8_t> finish(json document) {
        while (bin_.size() % 4 != 0) bin_.push_back(0);
        document["buffers"] = json::array({{{"byteLength", bin_.size()}}});
        document["bufferViews"] = buffer_views_;
        document["accessors"] = accessors_;

        std::string text = document.dump(-1, ' ', false, json::error_handler_t::replace);
        while (text.size() % 4 != 0) text.push_back(' ');

        std::vector<std::uint8_t> out;
        const auto put32 = [&out](std::uint32_t v) {
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        };
        const auto total = static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + bin_.size());
        put32(kGlbMagic);
        put32(2);
        put32(total);
        put32(static_cast<std::uint32_t>(text.size()));
        put32(kChunkJson);
        out.insert(out.end(), text.begin(), text.end());
        put32(static_cast<std::uint32_t>(bin_.size()));
        put32(kChunkBin);
        out.insert(out.end(), bin_.begin(), bin_.end());
        return out;
    }

private:
    std::vector<std::uint8_t> bin_;
    json buffer_views_ = json::array();
    json accessors_ = json::array();
};

constexpr float kBakeRate = 30.0f;  // samples per second for smooth animation channels

// Keyframes as glTF samples. Channels with only step keys export exactly as STEP; the others are
// sampled at 30 fps plus every key time, LINEAR, which reproduces smooth Euler curves well.
struct ChannelSamples {
    std::vector<float> times;
    std::vector<glm::vec3> values;
    bool step = false;
};

// `quaternion`: a bone's rotation, sampled along the shortest arc as the scene plays it.
ChannelSamples sample_channel(const std::vector<Keyframe>& keys, const glm::vec3& rest, bool quaternion = false) {
    ChannelSamples out;
    out.step = std::all_of(keys.begin(), keys.end() - 1, [](const Keyframe& k) { return k.interpolation == Interpolation::Step; });
    if (out.step || keys.size() == 1) {
        out.step = true;
        for (const Keyframe& k : keys) {
            out.times.push_back(k.time);
            out.values.push_back(k.value);
        }
        return out;
    }
    std::vector<float> times;
    const float start = keys.front().time;
    const float end = keys.back().time;
    const auto steps = static_cast<long>(std::floor((end - start) * kBakeRate));
    for (long i = 0; i <= steps; ++i) times.push_back(start + static_cast<float>(i) / kBakeRate);
    for (std::size_t i = 0; i < keys.size(); ++i) {
        times.push_back(keys[i].time);
        // Hold a step key until just before the next one, so the jump stays sharp.
        if (i + 1 < keys.size() && keys[i].interpolation == Interpolation::Step) {
            times.push_back(std::max(keys[i].time, keys[i + 1].time - 0.0005f));
        }
        // A bounce's landings are sharp corners: sample each one, and its springs and overshoots
        // at 120 fps, so a player that blends linearly shows the same motion.
        if (i + 1 < keys.size()) {
            const Interpolation kind = keys[i].interpolation;
            const float a = keys[i].time, span = keys[i + 1].time - keys[i].time;
            if (kind == Interpolation::Bounce) {
                for (const float f : {1.0f / 2.75f, 2.0f / 2.75f, 2.5f / 2.75f}) times.push_back(a + f * span);
            }
            if (kind == Interpolation::Bounce || kind == Interpolation::Elastic || kind == Interpolation::Back) {
                const auto dense = static_cast<long>(std::min(std::floor(span * 120.0f), 20000.0f));
                for (long s = 1; s < dense; ++s) times.push_back(a + span * static_cast<float>(s) / static_cast<float>(dense));
            }
        }
    }
    std::sort(times.begin(), times.end());
    for (const float t : times) {
        if (!out.times.empty() && t - out.times.back() < 1e-5f) continue;
        out.times.push_back(t);
        out.values.push_back(quaternion ? sample_rotation(keys, t, rest, true) : sample(keys, t, rest));
    }
    return out;
}

// Builds one glTF animation for the exported nodes; returns null if none is animated.
// Objects that follow a path, track another or play clips have no keys of their own to export as
// they are: they are sampled from the posed scene instead, 30 times a second over the whole animation.
// Each clip of the library is also written as an animation of its own, named after it, after this one.
json export_animation(GlbBuilder& builder, const Scene& scene, const std::vector<std::pair<const Object*, int>>& nodes,
                      const std::map<ObjectId, int>& node_of, json& clip_animations) {
    json samplers = json::array();
    json channels = json::array();
    const auto add_floats = [&builder](const float* data, std::size_t count, int components, json extra) {
        json accessor = {{"bufferView", builder.add_buffer_view(data, count * components * sizeof(float), kNoTarget)},
                         {"componentType", kFloat},
                         {"count", count},
                         {"type", components == 1 ? "SCALAR" : components == 3 ? "VEC3" : "VEC4"}};
        accessor.update(extra);
        return builder.add_accessor(std::move(accessor));
    };
    const auto add_quaternions = [&](const std::vector<glm::vec3>& eulers) {
        std::vector<glm::vec4> quats;
        glm::quat previous(1, 0, 0, 0);
        for (const glm::vec3& euler : eulers) {
            glm::quat q(glm::radians(euler));
            if (!quats.empty() && glm::dot(q, previous) < 0.0f) q = -q;  // take the short way between samples
            previous = q;
            quats.emplace_back(q.x, q.y, q.z, q.w);
        }
        return add_floats(&quats[0].x, quats.size(), 4, json::object());
    };
    // Bones turned by live reaches are baked too, though they may have no animation of their own.
    const std::unordered_set<ObjectId> driven = ik_driven(scene);
    const auto baked = [&driven](const Object& o) {
        return o.animation.has_path() || o.animation.track != 0 || !o.animation.plays.empty() || driven.count(o.id) > 0;
    };
    // Clips may scale: then the scale is sampled too (lamps and cameras are not scaled).
    const auto sampled_scale = [](const Object& o) {
        if (o.type == ObjectType::Light || o.type == ObjectType::Camera) return false;
        return std::any_of(o.animation.plays.begin(), o.animation.plays.end(), [](const ClipPlay& p) { return p.track && !p.track->scale.empty(); });
    };

    // Sampled objects: every frame of the posed scene at once.
    std::vector<std::pair<const Object*, int>> sampled;
    for (const auto& entry : nodes) {
        if (baked(*entry.first)) sampled.push_back(entry);
    }
    if (!sampled.empty()) {
        std::vector<float> times;
        const auto steps = static_cast<long>(std::floor(scene.animation_end() * kBakeRate));
        for (long i = 0; i <= steps; ++i) times.push_back(static_cast<float>(i) / kBakeRate);
        if (times.back() < scene.animation_end() - 1e-5f) times.push_back(scene.animation_end());
        std::vector<std::vector<Transform>> poses(sampled.size());
        // Trackers need the whole scene posed; the others only their own motion (no bending of skins).
        const bool tracking = !driven.empty() ||
                              std::any_of(sampled.begin(), sampled.end(), [](const auto& e) { return e.first->animation.track != 0; });
        for (const float t : times) {
            if (tracking) {
                const Scene pose = posed(scene, t);
                for (std::size_t i = 0; i < sampled.size(); ++i) {
                    const Object* o = pose.find(sampled[i].first->id);
                    poses[i].push_back(o != nullptr ? o->transform : sampled[i].first->transform);
                }
            } else {
                for (std::size_t i = 0; i < sampled.size(); ++i) poses[i].push_back(posed_transform(scene, *sampled[i].first, t));
            }
        }
        const int input = add_floats(times.data(), times.size(), 1,
                                     {{"min", json::array({times.front()})}, {"max", json::array({times.back()})}});
        for (std::size_t i = 0; i < sampled.size(); ++i) {
            std::vector<glm::vec3> locations, rotations, scales;
            for (const Transform& t : poses[i]) {
                locations.push_back(t.translation);
                rotations.push_back(t.rotation);
                scales.push_back(t.scale);
            }
            const int node = sampled[i].second;
            const int location = add_floats(&locations[0].x, locations.size(), 3, json::object());
            samplers.push_back({{"input", input}, {"output", location}, {"interpolation", "LINEAR"}});
            channels.push_back({{"sampler", static_cast<int>(samplers.size() - 1)}, {"target", {{"node", node}, {"path", "translation"}}}});
            samplers.push_back({{"input", input}, {"output", add_quaternions(rotations)}, {"interpolation", "LINEAR"}});
            channels.push_back({{"sampler", static_cast<int>(samplers.size() - 1)}, {"target", {{"node", node}, {"path", "rotation"}}}});
            if (sampled_scale(*sampled[i].first)) {
                samplers.push_back({{"input", input}, {"output", add_floats(&scales[0].x, scales.size(), 3, json::object())}, {"interpolation", "LINEAR"}});
                channels.push_back({{"sampler", static_cast<int>(samplers.size() - 1)}, {"target", {{"node", node}, {"path", "scale"}}}});
            }
        }
    }

    // Shape key weights: one channel per mesh for all its keys, sampled 30 times a second and at
    // every key over the whole animation (with clips) or over its own keys.
    const auto shaped = [](const Object& o) { return o.type == ObjectType::Mesh && o.shapes_fit() && !o.shapes->keys.empty(); };
    for (const auto& [object, node] : nodes) {
        if (!shaped(*object)) continue;
        const bool from_clips = std::any_of(object->animation.plays.begin(), object->animation.plays.end(),
                                            [](const ClipPlay& p) { return p.track && !p.track->shapes.empty(); });
        if (object->animation.shapes.empty() && !from_clips) continue;
        float first = from_clips ? 0.0f : 1e30f, last = from_clips ? scene.animation_end() : -1e30f;
        std::vector<float> times;
        for (const auto& [name, keys] : object->animation.shapes) {
            if (keys.empty()) continue;
            first = std::min(first, keys.front().time);
            last = std::max(last, keys.back().time);
            for (const Keyframe& k : keys) times.push_back(k.time);
        }
        if (first > last) continue;
        const auto steps = static_cast<long>(std::floor((last - first) * kBakeRate));
        for (long i = 0; i <= steps; ++i) times.push_back(first + static_cast<float>(i) / kBakeRate);
        times.push_back(last);
        std::sort(times.begin(), times.end());
        std::vector<float> kept, weights;
        for (const float t : times) {
            if (!kept.empty() && t - kept.back() < 1e-5f) continue;
            kept.push_back(t);
            const std::vector<float> w = shape_values_at(*object, t);
            weights.insert(weights.end(), w.begin(), w.end());
        }
        const int input = add_floats(kept.data(), kept.size(), 1, {{"min", json::array({kept.front()})}, {"max", json::array({kept.back()})}});
        samplers.push_back({{"input", input}, {"output", add_floats(weights.data(), weights.size(), 1, json::object())}, {"interpolation", "LINEAR"}});
        channels.push_back({{"sampler", static_cast<int>(samplers.size() - 1)}, {"target", {{"node", node}, {"path", "weights"}}}});
    }

    for (const auto& [object, node] : nodes) {
        const Animation& animation = object->animation;
        const Transform& rest = object->transform;
        for (auto [path, keys, rest_value] : {std::tuple{"translation", &animation.location, rest.translation},
                                              std::tuple{"rotation", &animation.rotation, rest.rotation},
                                              std::tuple{"scale", &animation.scale, rest.scale}}) {
            if (keys->empty()) continue;
            if (baked(*object) && (std::string_view(path) != "scale" || sampled_scale(*object))) continue;  // sampled above
            if (object->type != ObjectType::Mesh && std::string_view(path) == "scale") continue;  // lamps and cameras are not scaled
            const ChannelSamples s = sample_channel(*keys, rest_value, object->type == ObjectType::Bone && std::string_view(path) == "rotation");
            const int input = add_floats(s.times.data(), s.times.size(), 1,
                                         {{"min", json::array({s.times.front()})}, {"max", json::array({s.times.back()})}});
            int output = 0;
            if (std::string_view(path) == "rotation") {
                output = add_quaternions(s.values);
            } else {
                output = add_floats(&s.values[0].x, s.values.size(), 3, json::object());
            }
            samplers.push_back({{"input", input}, {"output", output}, {"interpolation", s.step ? "STEP" : "LINEAR"}});
            channels.push_back({{"sampler", static_cast<int>(samplers.size() - 1)}, {"target", {{"node", node}, {"path", path}}}});
        }
    }

    // The clips, each its own animation: their keys as they are, from 0 to the clip's length.
    for (const Clip& clip : scene.clips()) {
        json clip_samplers = json::array();
        json clip_channels = json::array();
        for (const auto& [id, track] : clip.tracks) {
            const auto node = node_of.find(id);
            const Object* object = scene.find(id);
            if (node == node_of.end() || object == nullptr || !track) continue;
            for (auto [path, keys, rest_value] : {std::tuple{"translation", &track->location, object->transform.translation},
                                                  std::tuple{"rotation", &track->rotation, object->transform.rotation},
                                                  std::tuple{"scale", &track->scale, object->transform.scale}}) {
                if (keys->empty()) continue;
                if ((object->type == ObjectType::Light || object->type == ObjectType::Camera) && std::string_view(path) == "scale") continue;
                const ChannelSamples s = sample_channel(*keys, rest_value, object->type == ObjectType::Bone && std::string_view(path) == "rotation");
                const int input = add_floats(s.times.data(), s.times.size(), 1,
                                             {{"min", json::array({s.times.front()})}, {"max", json::array({s.times.back()})}});
                const int output = std::string_view(path) == "rotation" ? add_quaternions(s.values)
                                                                         : add_floats(&s.values[0].x, s.values.size(), 3, json::object());
                clip_samplers.push_back({{"input", input}, {"output", output}, {"interpolation", s.step ? "STEP" : "LINEAR"}});
                clip_channels.push_back({{"sampler", static_cast<int>(clip_samplers.size() - 1)}, {"target", {{"node", node->second}, {"path", path}}}});
            }
        }
        for (const auto& [id, track] : clip.tracks) {
            const auto node = node_of.find(id);
            const Object* object = scene.find(id);
            if (node == node_of.end() || object == nullptr || !track || track->shapes.empty() || !shaped(*object)) continue;
            std::vector<float> times;
            const auto steps = static_cast<long>(std::floor(clip.length * kBakeRate));
            for (long i = 0; i <= steps; ++i) times.push_back(static_cast<float>(i) / kBakeRate);
            times.push_back(clip.length);
            for (const auto& [name, keys] : track->shapes) {
                for (const Keyframe& k : keys) times.push_back(std::clamp(k.time, 0.0f, clip.length));
            }
            std::sort(times.begin(), times.end());
            std::vector<float> kept, weights;
            for (const float t : times) {
                if (!kept.empty() && t - kept.back() < 1e-5f) continue;
                kept.push_back(t);
                for (std::size_t k = 0; k < object->shapes->keys.size(); ++k) {
                    const float rest = k < object->shape_values.size() ? object->shape_values[k] : 0.0f;
                    const auto channel = track->shapes.find(object->shapes->keys[k].name);
                    weights.push_back(channel == track->shapes.end() ? rest : sample(channel->second, t, glm::vec3(rest)).x);
                }
            }
            const int input = add_floats(kept.data(), kept.size(), 1, {{"min", json::array({kept.front()})}, {"max", json::array({kept.back()})}});
            clip_samplers.push_back({{"input", input}, {"output", add_floats(weights.data(), weights.size(), 1, json::object())}, {"interpolation", "LINEAR"}});
            clip_channels.push_back({{"sampler", static_cast<int>(clip_samplers.size() - 1)}, {"target", {{"node", node->second}, {"path", "weights"}}}});
        }
        if (!clip_channels.empty()) {
            clip_animations.push_back({{"name", clip.name}, {"samplers", clip_samplers}, {"channels", clip_channels}});
        }
    }
    if (channels.empty()) return nullptr;
    return {{"name", "Animation"}, {"samplers", samplers}, {"channels", channels}};
}

struct GeometryAccessors {
    int position;
    int normal;
    int texcoord;  // -1 when the geometry has no UVs
    int texcoord2 = -1;  // the second set, or -1
    int indices;
    bool closed;
};

// Copy of a mesh with the box-projection UVs the viewer uses for patterns. A vertex is split
// wherever triangles around it project along different axes, since its UV differs between them.
struct TexturedMesh {
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> uvs;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> source;  // the vertex of the original mesh each one copies
};

// Copies a mesh with texture coordinates from `project(sized position, face normal)`. A vertex is
// split wherever triangles around it face different ways, since its coordinates differ between them.
template <typename Project>
TexturedMesh with_projected_uvs(const Mesh& mesh, const glm::vec3& scale, Project project) {
    TexturedMesh out;
    out.indices.reserve(mesh.indices.size());
    std::map<std::pair<std::uint32_t, int>, std::uint32_t> split;  // (vertex, facing) -> new vertex
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t corners[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const glm::vec3 p0 = mesh.positions[corners[0]] * scale, p1 = mesh.positions[corners[1]] * scale,
                        p2 = mesh.positions[corners[2]] * scale;
        const glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
        const glm::vec3 a = glm::abs(n);
        const int axis = a.x >= a.y && a.x >= a.z ? 0 : (a.y >= a.z ? 1 : 2);
        const int facing = axis * 2 + (n[axis] >= 0.0f ? 1 : 0);
        for (std::uint32_t c : corners) {
            auto [it, inserted] = split.try_emplace({c, facing}, static_cast<std::uint32_t>(out.positions.size()));
            if (inserted) {
                out.positions.push_back(mesh.positions[c]);
                out.normals.push_back(mesh.normals[c]);
                out.uvs.push_back(project(mesh.positions[c] * scale, n, c));
                out.source.push_back(c);
            }
            out.indices.push_back(it->second);
        }
    }
    return out;
}

// What an object's surface needs from its geometry.
// GraphTile: a node material that repeats, laid on as patterns are; GraphAtlas: any other node
// material, baked over a packed layout of the object's own.
enum class Surface { Plain, Pattern, ImageTile, ImageFit, ImageUV, GraphTile, GraphAtlas };

}  // namespace

std::vector<std::uint8_t> export_glb(const Scene& scene, const std::vector<ObjectId>& objects, float camera_aspect) {
    if (!(camera_aspect > 0.0f) || !std::isfinite(camera_aspect)) throw std::invalid_argument("the camera aspect ratio must be positive");
    std::vector<const Object*> selected;
    if (objects.empty()) {
        for (const Object& o : scene.objects()) {
            if (o.visible) selected.push_back(&o);  // hidden helpers such as boolean cutters stay out
        }
    } else {
        for (ObjectId id : objects) {
            const Object* o = scene.find(id);
            if (o == nullptr) throw std::invalid_argument("object " + std::to_string(id) + " does not exist");
            selected.push_back(o);
        }
    }

    // A skinned mesh needs its bones, which are exported as plain nodes for it to follow.
    {
        std::set<ObjectId> chosen;
        for (const Object* o : selected) chosen.insert(o->id);
        const std::size_t count = selected.size();
        for (std::size_t i = 0; i < count; ++i) {
            if (!selected[i]->skin.bound() || !selected[i]->skin.weights) continue;
            for (const ObjectId bone : selected[i]->skin.bones) {
                const Object* b = scene.find(bone);
                if (b != nullptr && chosen.insert(bone).second) selected.push_back(b);
            }
        }
    }

    GlbBuilder builder;
    json nodes = json::array();
    json meshes = json::array();
    json materials = json::array();
    // Rotate -90 degrees about X: Shapeword's Z-up becomes glTF's Y-up.
    nodes.push_back({{"name", "Shapeword scene (Z-up)"},
                     {"rotation", json::array({-0.70710678, 0.0, 0.0, 0.70710678})},
                     {"children", json::array()}});

    // Geometry is shared between objects showing the same mesh; patterned objects get their own
    // copy with UVs, keyed by everything the projection depends on.
    using GeometryKey = std::tuple<const Mesh*, Surface, float, float, float, float, float, int>;
    std::map<GeometryKey, GeometryAccessors> geometry;
    std::map<std::string, int> material_index;
    std::set<std::string> material_extensions;
    std::map<std::pair<GeometryKey, int>, int> mesh_index;
    json images = json::array();
    json textures = json::array();
    std::map<std::tuple<int, float, float, float, float, float, float>, int> texture_index;
    std::map<std::pair<const Image*, int>, int> image_texture_index;
    int widest_sampler = 0;  // samplers 0 repeat, 1 clamp, 2 mirror: written up to the last one used

    const auto add_geometry = [&builder](const std::vector<glm::vec3>& positions, const std::vector<glm::vec3>& normals,
                                         const std::vector<glm::vec2>* uvs, const std::vector<std::uint32_t>& indices,
                                         const std::vector<glm::vec2>* uvs2 = nullptr) {
        Bounds bounds;
        for (const glm::vec3& p : positions) bounds.expand(p);
        GeometryAccessors a{};
        a.position = builder.add_accessor({
            {"bufferView", builder.add_buffer_view(positions.data(), positions.size() * sizeof(glm::vec3), kArrayBuffer)},
            {"componentType", kFloat},
            {"count", positions.size()},
            {"type", "VEC3"},
            {"min", vec3(bounds.min)},
            {"max", vec3(bounds.max)},
        });
        a.normal = builder.add_accessor({
            {"bufferView", builder.add_buffer_view(normals.data(), normals.size() * sizeof(glm::vec3), kArrayBuffer)},
            {"componentType", kFloat},
            {"count", normals.size()},
            {"type", "VEC3"},
        });
        a.texcoord = -1;
        if (uvs != nullptr) {
            a.texcoord = builder.add_accessor({
                {"bufferView", builder.add_buffer_view(uvs->data(), uvs->size() * sizeof(glm::vec2), kArrayBuffer)},
                {"componentType", kFloat},
                {"count", uvs->size()},
                {"type", "VEC2"},
            });
        }
        a.texcoord2 = -1;
        if (uvs2 != nullptr) {
            a.texcoord2 = builder.add_accessor({
                {"bufferView", builder.add_buffer_view(uvs2->data(), uvs2->size() * sizeof(glm::vec2), kArrayBuffer)},
                {"componentType", kFloat},
                {"count", uvs2->size()},
                {"type", "VEC2"},
            });
        }
        // Meshes of up to 65,535 vertices are indexed with 16-bit numbers: half the size.
        int view = 0;
        const bool narrow = positions.size() <= 65535;
        if (narrow) {
            std::vector<std::uint16_t> small(indices.begin(), indices.end());
            view = builder.add_buffer_view(small.data(), small.size() * sizeof(std::uint16_t), kElementArrayBuffer);
        } else {
            view = builder.add_buffer_view(indices.data(), indices.size() * sizeof(std::uint32_t), kElementArrayBuffer);
        }
        a.indices = builder.add_accessor({
            {"bufferView", view},
            {"componentType", narrow ? kUnsignedShort : kUnsignedInt},
            {"count", indices.size()},
            {"type", "SCALAR"},
        });
        return a;
    };

    // One embedded PNG per distinct pattern, baked by the same code the viewer uses.
    const auto texture_for = [&](const Material& m) {
        const auto key = std::make_tuple(static_cast<int>(m.pattern), m.base_color.r, m.base_color.g, m.base_color.b,
                                         m.pattern_color.r, m.pattern_color.g, m.pattern_color.b);
        if (auto found = texture_index.find(key); found != texture_index.end()) return found->second;
        const ops::PatternImage image = ops::bake_pattern(m, kPatternImageSize);
        const std::vector<std::uint8_t> png = encode_png_rgba(image.size, image.size, image.rgba.data());
        images.push_back({{"name", std::string(to_string(m.pattern))},
                          {"mimeType", "image/png"},
                          {"bufferView", builder.add_buffer_view(png.data(), png.size(), kNoTarget)}});
        textures.push_back({{"source", static_cast<int>(images.size() - 1)}, {"sampler", 0}});
        const int index = static_cast<int>(textures.size() - 1);
        texture_index.emplace(key, index);
        return index;
    };
    // A tangent-space normal map of the pattern's relief (Material::bump), for the same UVs. Blender
    // and glTF read green as "up" in the picture, which is toward smaller v here.
    std::map<std::pair<int, float>, int> normal_texture_index;
    const auto normal_texture_for = [&](const Material& m) {
        const float k = m.bump / std::max(m.pattern_scale, 0.001f);  // meters of height per meter, per unit of slope
        const auto key = std::make_pair(static_cast<int>(m.pattern), k);
        if (auto found = normal_texture_index.find(key); found != normal_texture_index.end()) return found->second;
        const int size = kPatternImageSize;
        std::vector<float> height(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                height[static_cast<std::size_t>(y) * size + x] =
                    ops::pattern_height(m, (static_cast<float>(x) + 0.5f) / size, (static_cast<float>(y) + 0.5f) / size);
            }
        }
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4);
        const auto at = [&](int x, int y) { return height[static_cast<std::size_t>((y + size) % size) * size + (x + size) % size]; };
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const float du = (at(x + 1, y) - at(x - 1, y)) * 0.5f * static_cast<float>(size);  // per repeat
                const float dv = (at(x, y + 1) - at(x, y - 1)) * 0.5f * static_cast<float>(size);
                glm::vec3 n(-du * k, dv * k, 1.0f);
                n = glm::normalize(n);
                std::uint8_t* p = &rgba[(static_cast<std::size_t>(y) * size + x) * 4];
                for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(std::lround((n[c] * 0.5f + 0.5f) * 255.0f));
                p[3] = 255;
            }
        }
        const std::vector<std::uint8_t> png = encode_png_rgba(size, size, rgba.data());
        images.push_back({{"name", std::string(to_string(m.pattern)) + " relief"},
                          {"mimeType", "image/png"},
                          {"bufferView", builder.add_buffer_view(png.data(), png.size(), kNoTarget)}});
        textures.push_back({{"source", static_cast<int>(images.size() - 1)}, {"sampler", 0}});
        const int index = static_cast<int>(textures.size() - 1);
        normal_texture_index.emplace(key, index);
        return index;
    };
    // Pictures are embedded as their original PNG or JPEG files, once per sampler (fit uses clamped edges).
    const auto image_texture_for = [&](const std::shared_ptr<const Image>& image, int wrap) {
        const auto key = std::make_pair(image.get(), wrap);
        if (auto found = image_texture_index.find(key); found != image_texture_index.end()) return found->second;
        int source = -1;
        for (const auto& [other, index] : image_texture_index) {
            if (other.first == image.get()) source = textures[index]["source"].get<int>();
        }
        if (source < 0) {
            if (image->encoded.empty()) {  // made here (a packed map): written as PNG
                const std::vector<std::uint8_t> png = encode_png_rgba(image->width, image->height, image->rgba.data());
                images.push_back({{"name", image->source},
                                  {"mimeType", "image/png"},
                                  {"bufferView", builder.add_buffer_view(png.data(), png.size(), kNoTarget)}});
            } else {
                images.push_back({{"name", image->source},
                                  {"mimeType", image->mime_type},
                                  {"bufferView", builder.add_buffer_view(image->encoded.data(), image->encoded.size(), kNoTarget)}});
            }
            source = static_cast<int>(images.size() - 1);
        }
        widest_sampler = std::max(widest_sampler, wrap);
        textures.push_back({{"source", source}, {"sampler", wrap}});
        const int index = static_cast<int>(textures.size() - 1);
        image_texture_index.emplace(key, index);
        return index;
    };

    // Node materials baked to pictures, once per graph and shape (and place, for world graphs).
    std::map<const Mesh*, Mesh> atlases;
    const auto atlas_mesh = [&atlases](const Mesh& mesh) -> const Mesh& {
        auto it = atlases.find(&mesh);
        if (it == atlases.end()) it = atlases.emplace(&mesh, ops::project_uvs(mesh, ops::UvProjection::Smart, 2, 0.0f, {}, 2)).first;
        return it->second;
    };
    struct GraphTextures {
        int color = -1, metal_rough = -1, emission = -1, normal = -1;
    };
    std::map<std::string, GraphTextures> graph_texture_index;
    const auto embed_png = [&](const std::vector<std::uint8_t>& rgba, int size, const std::string& name) {
        if (rgba.empty()) return -1;
        const std::vector<std::uint8_t> png = encode_png_rgba(size, size, rgba.data());
        images.push_back({{"name", name}, {"mimeType", "image/png"}, {"bufferView", builder.add_buffer_view(png.data(), png.size(), kNoTarget)}});
        textures.push_back({{"source", static_cast<int>(images.size() - 1)}, {"sampler", 0}});
        return static_cast<int>(textures.size() - 1);
    };
    const auto graph_textures_for = [&](const Object& object, const Mesh& mesh, bool tile) {
        const Material& m = object.material;
        const glm::vec3 scale = object.transform.scale;
        char key[320];
        const bool placed = m.graph->coordinates == MaterialGraph::Coordinates::World;
        const glm::mat4 world = scene.world_matrix(object);
        std::snprintf(key, sizeof key, "%p %d %p %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.6g %.9g", static_cast<const void*>(m.graph.get()), tile ? 1 : 0,
                      tile ? nullptr : static_cast<const void*>(&mesh), tile ? 0.0f : scale.x, tile ? 0.0f : scale.y, tile ? 0.0f : scale.z,
                      m.bump, m.roughness, m.metallic, m.base_color.r, m.base_color.g, m.base_color.b,
                      placed ? static_cast<double>(world[3][0] + 7.0f * world[3][1] + 13.0f * world[3][2] + world[0][0] + 3.0f * world[1][1] + 5.0f * world[2][2] + 11.0f * world[0][1]) : 0.0);
        if (auto found = graph_texture_index.find(key); found != graph_texture_index.end()) return found->second;
        const ops::GraphBake bake = tile ? ops::bake_graph_tile(*m.graph, m, kPatternImageSize)
                                         : ops::bake_graph_atlas(*m.graph, m, atlas_mesh(mesh), scale, world, kGraphAtlasSize);
        GraphTextures t;
        t.color = embed_png(bake.color, bake.size, object.name + " color");
        t.metal_rough = embed_png(bake.metal_rough, bake.size, object.name + " roughness and metallic");
        t.emission = embed_png(bake.emission, bake.size, object.name + " emission");
        t.normal = embed_png(bake.normal, bake.size, object.name + " relief");
        graph_texture_index.emplace(key, t);
        return t;
    };

    // glTF keeps roughness (green) and metallic (blue) in one picture. Two separate maps are packed into
    // one, at the larger size; a missing one is white (the factor alone).
    std::map<std::pair<const Image*, const Image*>, std::shared_ptr<const Image>> packed_maps;
    const auto metal_rough_for = [&](const Material& m) -> std::shared_ptr<const Image> {
        if (!m.roughness_map && !m.metallic_map) return nullptr;
        if (m.roughness_map == m.metallic_map) return m.roughness_map;
        const auto key = std::make_pair(m.roughness_map.get(), m.metallic_map.get());
        if (auto found = packed_maps.find(key); found != packed_maps.end()) return found->second;
        auto packed = std::make_shared<Image>();
        for (const Image* source : {m.roughness_map.get(), m.metallic_map.get()}) {
            if (source == nullptr) continue;
            packed->width = std::max(packed->width, source->width);
            packed->height = std::max(packed->height, source->height);
        }
        packed->rgba.assign(static_cast<std::size_t>(packed->width) * static_cast<std::size_t>(packed->height) * 4, 255);
        const auto copy = [&](const Image* source, int channel) {
            if (source == nullptr || source->width <= 0 || source->height <= 0) return;
            for (int y = 0; y < packed->height; ++y) {
                const int sy = y * source->height / packed->height;
                for (int x = 0; x < packed->width; ++x) {
                    const int sx = x * source->width / packed->width;
                    packed->rgba[(static_cast<std::size_t>(y) * packed->width + x) * 4 + channel] =
                        source->rgba[(static_cast<std::size_t>(sy) * source->width + sx) * 4 + channel];
                }
            }
        };
        copy(m.roughness_map.get(), 1);
        copy(m.metallic_map.get(), 2);
        packed->source = "metallic roughness";
        packed->mime_type = "image/png";
        packed_maps.emplace(key, packed);
        return packed;
    };

    json cameras = json::array();
    json lights = json::array();
    std::vector<std::pair<const Object*, int>> animated;  // exported objects with keyframes, and their nodes
    const std::unordered_set<ObjectId> reached = ik_driven(scene);
    const auto add_node = [&nodes](json node) {
        nodes.push_back(std::move(node));
        nodes[0]["children"].push_back(static_cast<int>(nodes.size() - 1));
    };
    // Each exported object's node; it is attached under its parent's node at the end.
    std::vector<std::pair<const Object*, int>> placed;
    std::map<ObjectId, int> node_of;
    const auto place = [&](const Object& object, json node) {
        nodes.push_back(std::move(node));
        const int index = static_cast<int>(nodes.size() - 1);
        placed.emplace_back(&object, index);
        node_of.emplace(object.id, index);
        if (!object.animation.empty() || reached.count(object.id) > 0) animated.emplace_back(&object, index);
    };
    const auto rigid_node = [&scene](const Object& object) {
        const glm::quat q(glm::radians(object.transform.rotation));
        json node{{"name", object.name},
                  {"translation", vec3(object.transform.translation)},
                  {"rotation", json::array({q.x, q.y, q.z, q.w})}};
        // Lamps and cameras are not scaled, but their children are.
        if (!scene.children(object.id).empty()) node["scale"] = vec3(object.transform.scale);
        return node;
    };

    json skins = json::array();
    std::vector<std::pair<const Object*, int>> skinned_nodes;  // skinned objects and their nodes, for their skins
    for (const Object* object : selected) {
        if (object->type == ObjectType::Bone) {
            json node = rigid_node(*object);
            node["extras"] = {{"shapeword_bone", {{"tail", vec3(object->bone.tail)}}}};
            place(*object, std::move(node));
            continue;
        }
        if (object->type == ObjectType::Camera) {
            const Camera& c = object->camera;
            const float kAspect = camera_aspect;
            cameras.push_back({{"name", object->name},
                               {"type", "perspective"},
                               {"perspective",
                                {{"yfov", vertical_fov(c, kAspect)}, {"aspectRatio", kAspect}, {"znear", c.clip_start}, {"zfar", c.clip_end}}}});
            json node = rigid_node(*object);
            node["camera"] = static_cast<int>(cameras.size() - 1);
            place(*object, std::move(node));
            continue;
        }
        if (object->type == ObjectType::Light) {
            const Light& l = object->light;
            // Watts of radiant power to candela, with 683 lm/W, spread over the whole sphere.
            json light = {{"name", object->name},
                          {"type", l.type == LightType::Point ? "point" : "spot"},
                          {"color", vec3(l.color)},
                          {"intensity", l.power * 683.0f / (4.0f * glm::pi<float>())}};
            if (l.type == LightType::Spot) {
                const float outer = glm::radians(std::clamp(l.spot_size, 1.0f, 180.0f) * 0.5f);
                light["spot"] = {{"outerConeAngle", outer}, {"innerConeAngle", outer * (1.0f - std::clamp(l.spot_blend, 0.0f, 1.0f))}};
            } else if (l.type == LightType::Area) {
                // glTF has no area lights: a spot over the whole front half, as bright straight ahead
                // as the rectangle (power / pi candela-watts), fading to its sides.
                light["intensity"] = l.power * 683.0f / glm::pi<float>();
                light["spot"] = {{"outerConeAngle", glm::half_pi<float>()}, {"innerConeAngle", 0.0f}};
            }
            lights.push_back(std::move(light));
            json node = rigid_node(*object);
            node["extensions"] = {{"KHR_lights_punctual", {{"light", static_cast<int>(lights.size() - 1)}}}};
            if (l.type == LightType::Area) {
                // The real shape, for tools that read it (Blender keeps extras as custom properties).
                node["extras"] = {{"shapeword_area_light", {{"size_x", l.size_x}, {"size_y", l.size_y}, {"power", l.power}}}};
            }
            place(*object, std::move(node));
            continue;
        }
        // A skinned mesh is written unbent, with the weights that let its bones bend it.
        const SkinWeights* skin = object->skin.bound() && object->skin.weights &&
                                          object->skin.weights->base == object->unskinned_mesh()
                                      ? object->skin.weights.get()
                                      : nullptr;
        // So is one with shape keys, which become its morph targets.
        const ShapeKeys* shapes = object->shapes_fit() && !object->shapes->keys.empty() ? object->shapes.get() : nullptr;
        const std::shared_ptr<const Mesh>& shown = skin != nullptr || shapes != nullptr ? object->unskinned_mesh() : object->shown_mesh();
        if (!shown || shown->indices.empty()) continue;
        const Mesh& mesh = *shown;
        // Timber as it shows on this shape: solid, its grain along each piece, or as floorboards.
        std::optional<Material> shown_material;
        ops::MeshParts parts;
        if (object->material.pattern == Pattern::Timber && !object->material.graph) {
            parts = ops::mesh_parts(mesh);
            shown_material = object->material;
            shown_material->pattern = ops::shown_pattern(Pattern::Timber, parts, object->transform.scale);
        }
        const Material& m = shown_material ? *shown_material : object->material;
        Surface surface = Surface::Plain;
        if (m.image || (m.has_maps() && m.pattern == Pattern::None)) {
            surface = m.image_mapping == ImageMapping::Tile ? Surface::ImageTile
                      : m.image_mapping == ImageMapping::UV && !mesh.uvs.empty() ? Surface::ImageUV
                                                                                  : Surface::ImageFit;
        } else if (m.pattern != Pattern::None) {
            surface = Surface::Pattern;
        }
        const bool deforms = skin != nullptr || shapes != nullptr;
        if (m.graph && (m.graph->drives_color() || m.graph->roughness >= 0 || m.graph->metallic >= 0 || m.graph->emission >= 0 ||
                        m.graph->alpha >= 0 || (m.graph->height >= 0 && m.bump > 0.0f && !ops::graph_relief_too_fine(*m.graph)))) {
            // A bent mesh keeps its vertices as they are, so it cannot be given an atlas of its own.
            surface = ops::graph_tiles(*m.graph) ? Surface::GraphTile : deforms ? Surface::Plain : Surface::GraphAtlas;
        }

        const glm::vec3 scale = object->transform.scale;
        const Bounds local = mesh.bounds();
        Bounds sized;
        sized.expand(local.min * scale);
        sized.expand(local.max * scale);
        const Image* first_picture = m.first_picture();
        const float aspect = first_picture != nullptr ? static_cast<float>(first_picture->height) / static_cast<float>(std::max(first_picture->width, 1)) : 1.0f;
        const float pattern_scale = std::max(m.pattern_scale, 0.001f);
        const float image_scale = std::max(m.image_scale, 0.001f);
        const bool swap_xy = (surface == Surface::Pattern && ops::grain_along_x(m, local.size() * glm::abs(scale))) ||
                             (surface == Surface::GraphTile && ops::graph_swap_xy(*m.graph, local.size() * glm::abs(scale)));
        const bool timber = surface == Surface::Pattern && m.pattern == Pattern::Timber;
        const auto turn_of = [&](std::uint32_t vertex) {
            if (!timber) return swap_xy ? 1 : 0;
            return ops::timber_turn((parts.of_vertex.empty() ? local.size() : parts.of_vertex[vertex]) * scale);
        };
        const float graph_scale = m.graph ? std::max(m.graph->scale, 1e-4f) : 1.0f;
        GeometryKey geometry_key{&mesh, surface, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0};
        switch (surface) {
            case Surface::Plain:
            case Surface::ImageUV:
                break;
            case Surface::Pattern:
                geometry_key = GeometryKey{&mesh, surface, scale.x, scale.y, scale.z, pattern_scale, 0.0f, timber ? 3 : swap_xy ? 1 : 0};
                break;
            case Surface::GraphTile:
                geometry_key = GeometryKey{&mesh, surface, scale.x, scale.y, scale.z, graph_scale, 0.0f, swap_xy ? 1 : 0};
                break;
            case Surface::GraphAtlas:
                geometry_key = GeometryKey{&mesh, surface, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0};
                break;
            case Surface::ImageTile:
            case Surface::ImageFit:
                geometry_key = GeometryKey{&mesh, surface, scale.x, scale.y, scale.z, image_scale, aspect, 0};
                break;
        }
        auto geo = geometry.find(geometry_key);
        std::vector<std::uint32_t> skin_source;  // with a skin or shape keys: the mesh vertex behind each written vertex
        if ((skin != nullptr || shapes != nullptr) && (surface == Surface::Pattern || surface == Surface::ImageTile || surface == Surface::ImageFit)) {
            geo = geometry.end();  // its split vertices are needed again to weight them
        }
        if (geo == geometry.end()) {
            GeometryAccessors a{};
            TexturedMesh textured;
            switch (surface) {
                case Surface::Plain:
                    a = add_geometry(mesh.positions, mesh.normals, nullptr, mesh.indices);
                    break;
                case Surface::ImageUV:
                    a = add_geometry(mesh.positions, mesh.normals, &mesh.uvs, mesh.indices,
                                     mesh.uvs2.size() == mesh.positions.size() && !mesh.uvs2.empty() ? &mesh.uvs2 : nullptr);
                    break;
                case Surface::Pattern:
                case Surface::GraphTile:
                    textured = with_projected_uvs(mesh, scale, [&](const glm::vec3& p, const glm::vec3& n, std::uint32_t vertex) {
                        return ops::pattern_uv(p, n, surface == Surface::Pattern ? pattern_scale : graph_scale, turn_of(vertex));
                    });
                    a = add_geometry(textured.positions, textured.normals, &textured.uvs, textured.indices);
                    break;
                case Surface::GraphAtlas: {
                    // Its own layout in the second set (the first stays for uv graphs to read), written as the first.
                    const Mesh& laid = atlas_mesh(mesh);
                    a = add_geometry(laid.positions, laid.normals, &laid.uvs2, laid.indices);
                    break;
                }
                case Surface::ImageTile:
                case Surface::ImageFit:
                    textured = with_projected_uvs(mesh, scale, [&](const glm::vec3& p, const glm::vec3& n, std::uint32_t) {
                        return ops::image_uv(p, n, m.image_mapping == ImageMapping::Tile ? ImageMapping::Tile : ImageMapping::Fit,
                                             image_scale, aspect, sized);
                    });
                    a = add_geometry(textured.positions, textured.normals, &textured.uvs, textured.indices);
                    break;
            }
            a.closed = ops::is_closed(mesh);
            skin_source = std::move(textured.source);
            geo = geometry.insert_or_assign(geometry_key, a).first;
        }

        const bool pictured = surface == Surface::ImageUV || surface == Surface::ImageTile || surface == Surface::ImageFit;
        // Fit stretches one copy to the edges; the model's own coordinates wrap as the material says.
        const int clamp = surface == Surface::ImageFit ? 1 : surface == Surface::ImageUV ? static_cast<int>(m.image_wrap) : 0;
        const bool graphed = surface == Surface::GraphTile || surface == Surface::GraphAtlas;
        GraphTextures baked;
        if (graphed) baked = graph_textures_for(*object, mesh, surface == Surface::GraphTile);
        int texture = surface == Surface::Pattern ? texture_for(m) : pictured && m.image ? image_texture_for(m.image, clamp) : -1;
        if (graphed) texture = baked.color;
        int normal_texture = surface == Surface::Pattern && m.bump > 0.0f ? normal_texture_for(m) : -1;
        if (graphed) normal_texture = baked.normal;
        if (pictured && m.normal_map) normal_texture = image_texture_for(m.normal_map, clamp);
        const std::shared_ptr<const Image> metal_rough = pictured ? metal_rough_for(m) : nullptr;
        const int metal_rough_texture = graphed ? baked.metal_rough : metal_rough ? image_texture_for(metal_rough, clamp) : -1;
        const int occlusion_texture = pictured && m.occlusion_map ? image_texture_for(m.occlusion_map, clamp) : -1;
        const int emissive_texture = graphed ? (m.emits() ? baked.emission : -1)
                                             : pictured && m.emission_map && m.emits() ? image_texture_for(m.emission_map, clamp) : -1;
        const glm::vec3 tint = pictured && m.image ? m.image_tint : glm::vec3(1.0f);
        // Maps laid out by the mesh's second set of uvs say so (texCoord 1).
        const int second = surface == Surface::ImageUV && geo->second.texcoord2 >= 0 ? m.second_uv_maps : 0;
        const auto reference = [&](int index, int bit) {
            json r = {{"index", index}};
            if ((second & bit) != 0) r["texCoord"] = 1;
            return r;
        };
        // glTF has no volumes: one shows as a see-through stand-in, as in the viewer, and its settings
        // go in the material's extras for Shapeword (and Blender's custom properties).
        float volume_alpha = 1.0f;
        if (m.volume_only()) {
            const glm::vec3 s = mesh.bounds().size() * glm::abs(scale);
            const float faces = s.x * s.y + s.y * s.z + s.z * s.x;
            const float depth = faces > 0.0f ? 2.0f * s.x * s.y * s.z / faces : 0.0f;
            volume_alpha = 1.0f - std::exp(-m.volume_density * (1.0f - 0.9f * m.volume_noise) * depth);
        }
        char material_key[720];
        std::snprintf(material_key, sizeof material_key,
                      "%.9g %.9g %.9g %.9g %.9g %d %d %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %.9g %.9g %.9g %.9g %.9g %d %.9g %.9g "
                      "%.9g %.9g %.9g %.9g %.9g %d",
                      m.base_color.r, m.base_color.g, m.base_color.b, m.roughness, m.metallic, geo->second.closed ? 0 : 1,
                      texture, m.emits() ? m.emission.r : 0.0f, m.emits() ? m.emission.g : 0.0f, m.emits() ? m.emission.b : 0.0f,
                      m.emits() ? m.emission_strength : 0.0f, m.transmission, m.ior, normal_texture, metal_rough_texture,
                      occlusion_texture, emissive_texture, m.normal_strength, m.occlusion_strength, tint.r, tint.g, tint.b,
                      static_cast<int>(m.alpha_mode), m.alpha_cutoff, m.alpha_mode == AlphaMode::Opaque ? 1.0f : m.opacity,
                      m.volume_density, m.volume_anisotropy, m.volume_noise, m.volume_noise_size, volume_alpha, second);
        std::string full_key = material_key;
        if (graphed) full_key += " graph " + std::to_string(texture) + " " + std::to_string(metal_rough_texture) + " " + std::to_string(baked.emission);
        auto mat = material_index.find(full_key);
        if (mat == material_index.end()) {
            const float opacity = m.volume_only() ? volume_alpha : m.alpha_mode == AlphaMode::Opaque ? 1.0f : std::clamp(m.opacity, 0.0f, 1.0f);
            json pbr = {{"baseColorFactor", json::array({m.base_color.r, m.base_color.g, m.base_color.b, opacity})},
                        {"metallicFactor", m.metallic},
                        {"roughnessFactor", m.roughness}};
            if (graphed && metal_rough_texture >= 0) {
                // The baked picture holds the whole numbers.
                pbr["metallicFactor"] = 1.0f;
                pbr["roughnessFactor"] = 1.0f;
            }
            if (texture >= 0) {
                // The colors are in the texture (a pattern's are baked into it); a picture keeps its tint.
                pbr["baseColorFactor"] = json::array({tint.r, tint.g, tint.b, opacity});
                pbr["baseColorTexture"] = reference(texture, Material::kImageMap);
            }
            if (metal_rough_texture >= 0) pbr["metallicRoughnessTexture"] = reference(metal_rough_texture, Material::kRoughnessMap | Material::kMetallicMap);
            json material = {
                {"name", object->name},
                {"pbrMetallicRoughness", pbr},
                {"doubleSided", !geo->second.closed},  // open surfaces such as planes are seen from both sides
            };
            if (m.alpha_mode == AlphaMode::Mask) {
                material["alphaMode"] = "MASK";
                if (m.alpha_cutoff != 0.5f) material["alphaCutoff"] = m.alpha_cutoff;
            } else if (m.alpha_mode == AlphaMode::Blend) {
                material["alphaMode"] = "BLEND";
            }
            if (m.is_volume()) {
                if (m.volume_only()) material["alphaMode"] = "BLEND";
                material["extras"] = {{"shapeword_volume", {{"density", m.volume_density}, {"anisotropy", m.volume_anisotropy},
                                                             {"noise", m.volume_noise}, {"noise_size", m.volume_noise_size}}}};
            }
            if (normal_texture >= 0) {
                material["normalTexture"] = reference(normal_texture, pictured ? Material::kNormalMap : 0);
                if (pictured && m.normal_map && m.normal_strength != 1.0f) material["normalTexture"]["scale"] = m.normal_strength;
            }
            if (occlusion_texture >= 0) {
                material["occlusionTexture"] = reference(occlusion_texture, Material::kOcclusionMap);
                if (m.occlusion_strength != 1.0f) material["occlusionTexture"]["strength"] = m.occlusion_strength;
            }
            if (emissive_texture >= 0) material["emissiveTexture"] = reference(emissive_texture, Material::kEmissionMap);
            if (m.emits()) {
                material["emissiveFactor"] = vec3(glm::clamp(m.emission, 0.0f, 1.0f));
                if (m.emission_strength != 1.0f) {
                    material["extensions"]["KHR_materials_emissive_strength"] = {{"emissiveStrength", m.emission_strength}};
                    material_extensions.insert("KHR_materials_emissive_strength");
                }
            }
            if (m.transmission > 0.0f) {
                material["extensions"]["KHR_materials_transmission"] = {{"transmissionFactor", m.transmission}};
                material["extensions"]["KHR_materials_ior"] = {{"ior", m.ior}};
                material_extensions.insert("KHR_materials_transmission");
                material_extensions.insert("KHR_materials_ior");
            }
            materials.push_back(std::move(material));
            mat = material_index.emplace(full_key, static_cast<int>(materials.size() - 1)).first;
        }

        auto mesh_it = mesh_index.find({geometry_key, mat->second});
        if (skin != nullptr || shapes != nullptr) {
            // Its own glTF mesh: the joints and weights, or the morph targets, are its alone.
            const std::size_t count = skin_source.empty() ? mesh.positions.size() : skin_source.size();
            const auto from = [&](std::size_t v) { return skin_source.empty() ? v : static_cast<std::size_t>(skin_source[v]); };
            json attributes = {{"POSITION", geo->second.position}, {"NORMAL", geo->second.normal}};
            if (geo->second.texcoord >= 0) attributes["TEXCOORD_0"] = geo->second.texcoord;
            if (geo->second.texcoord2 >= 0) attributes["TEXCOORD_1"] = geo->second.texcoord2;
            if (skin != nullptr) {
                std::vector<std::array<std::uint16_t, 4>> joints;
                std::vector<glm::vec4> weights;
                joints.reserve(count);
                weights.reserve(count);
                for (std::size_t v = 0; v < count; ++v) {
                    const std::size_t f = from(v);
                    joints.push_back(f < skin->joints.size() ? skin->joints[f] : std::array<std::uint16_t, 4>{0, 0, 0, 0});
                    weights.push_back(f < skin->weights.size() ? skin->weights[f] : glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
                }
                attributes["JOINTS_0"] = builder.add_accessor({
                    {"bufferView", builder.add_buffer_view(joints.data(), joints.size() * sizeof(joints[0]), kArrayBuffer)},
                    {"componentType", kUnsignedShort},
                    {"count", joints.size()},
                    {"type", "VEC4"},
                });
                attributes["WEIGHTS_0"] = builder.add_accessor({
                    {"bufferView", builder.add_buffer_view(weights.data(), weights.size() * sizeof(glm::vec4), kArrayBuffer)},
                    {"componentType", kFloat},
                    {"count", weights.size()},
                    {"type", "VEC4"},
                });
            }
            json primitive = {{"attributes", attributes}, {"indices", geo->second.indices}, {"material", mat->second}, {"mode", kTriangles}};
            json gltf_mesh = {{"name", object->name}};
            if (shapes != nullptr) {
                const bool normals = std::any_of(shapes->keys.begin(), shapes->keys.end(), [](const ShapeKey& k) { return !k.normal_offsets.empty(); });
                json targets = json::array();
                json names = json::array();
                json defaults = json::array();
                for (std::size_t k = 0; k < shapes->keys.size(); ++k) {
                    const ShapeKey& key = shapes->keys[k];
                    std::vector<glm::vec3> offsets(count, glm::vec3(0.0f)), normal_offsets;
                    for (std::size_t v = 0; v < count; ++v) {
                        if (from(v) < key.offsets.size()) offsets[v] = key.offsets[from(v)];
                    }
                    Bounds bounds;
                    for (const glm::vec3& d : offsets) bounds.expand(d);
                    json target = {{"POSITION", builder.add_accessor({
                                                    {"bufferView", builder.add_buffer_view(offsets.data(), offsets.size() * sizeof(glm::vec3), kArrayBuffer)},
                                                    {"componentType", kFloat},
                                                    {"count", offsets.size()},
                                                    {"type", "VEC3"},
                                                    {"min", vec3(bounds.min)},
                                                    {"max", vec3(bounds.max)},
                                                })}};
                    if (normals) {
                        normal_offsets.assign(count, glm::vec3(0.0f));
                        for (std::size_t v = 0; v < count; ++v) {
                            if (from(v) < key.normal_offsets.size()) normal_offsets[v] = key.normal_offsets[from(v)];
                        }
                        target["NORMAL"] = builder.add_accessor({
                            {"bufferView", builder.add_buffer_view(normal_offsets.data(), normal_offsets.size() * sizeof(glm::vec3), kArrayBuffer)},
                            {"componentType", kFloat},
                            {"count", normal_offsets.size()},
                            {"type", "VEC3"},
                        });
                    }
                    targets.push_back(std::move(target));
                    names.push_back(key.name);
                    defaults.push_back(k < object->shape_values.size() ? object->shape_values[k] : 0.0f);
                }
                primitive["targets"] = std::move(targets);
                gltf_mesh["weights"] = std::move(defaults);
                gltf_mesh["extras"] = {{"targetNames", std::move(names)}};
            }
            gltf_mesh["primitives"] = json::array({std::move(primitive)});
            meshes.push_back(std::move(gltf_mesh));
            const glm::quat q(glm::radians(object->transform.rotation));
            place(*object, {
                               {"name", object->name},
                               {"mesh", static_cast<int>(meshes.size() - 1)},
                               {"translation", vec3(object->transform.translation)},
                               {"rotation", json::array({q.x, q.y, q.z, q.w})},
                               {"scale", vec3(object->transform.scale)},
                           });
            if (skin != nullptr) skinned_nodes.emplace_back(object, static_cast<int>(nodes.size() - 1));
            continue;
        }
        if (mesh_it == mesh_index.end()) {
            json attributes = {{"POSITION", geo->second.position}, {"NORMAL", geo->second.normal}};
            if (geo->second.texcoord >= 0) attributes["TEXCOORD_0"] = geo->second.texcoord;
            if (geo->second.texcoord2 >= 0) attributes["TEXCOORD_1"] = geo->second.texcoord2;
            meshes.push_back({
                {"name", object->name},
                {"primitives", json::array({{
                                   {"attributes", attributes},
                                   {"indices", geo->second.indices},
                                   {"material", mat->second},
                                   {"mode", kTriangles},
                               }})},
            });
            mesh_it = mesh_index.emplace(std::make_pair(geometry_key, mat->second), static_cast<int>(meshes.size() - 1)).first;
        }

        const glm::quat q(glm::radians(object->transform.rotation));
        place(*object, {
                           {"name", object->name},
                           {"mesh", mesh_it->second},
                           {"translation", vec3(object->transform.translation)},
                           {"rotation", json::array({q.x, q.y, q.z, q.w})},
                           {"scale", vec3(object->transform.scale)},
                       });
    }

    // Hang each node under its parent's. A parent that is not exported itself (hidden, not chosen,
    // or without geometry) becomes an empty node, so its children keep their place and motion.
    for (std::size_t i = 0; i < placed.size(); ++i) {  // grows while parents are added
        const auto [object, index] = placed[i];
        const Object* parent = object->parent != 0 ? scene.find(object->parent) : nullptr;
        if (parent == nullptr) {
            nodes[0]["children"].push_back(index);
            continue;
        }
        auto it = node_of.find(parent->id);
        if (it == node_of.end()) {
            const glm::quat q(glm::radians(parent->transform.rotation));
            place(*parent, {{"name", parent->name},
                            {"translation", vec3(parent->transform.translation)},
                            {"rotation", json::array({q.x, q.y, q.z, q.w})},
                            {"scale", vec3(parent->transform.scale)}});
            it = node_of.find(parent->id);
        }
        nodes[it->second]["children"].push_back(index);
    }

    // Skins: each joint is a bone's node; the inverse bind matrices take the mesh, as it was when
    // bound, into each bone's space at that time.
    for (const auto& [object, index] : skinned_nodes) {
        json joints = json::array();
        std::vector<glm::mat4> inverse_bind;
        for (std::size_t j = 0; j < object->skin.bones.size(); ++j) {
            const auto it = node_of.find(object->skin.bones[j]);
            joints.push_back(it != node_of.end() ? it->second : 0);
            inverse_bind.push_back(glm::inverse(object->skin.bind_bones[j]) * object->skin.bind_mesh);
        }
        const int matrices = builder.add_accessor({
            {"bufferView", builder.add_buffer_view(inverse_bind.data(), inverse_bind.size() * sizeof(glm::mat4), kNoTarget)},
            {"componentType", kFloat},
            {"count", inverse_bind.size()},
            {"type", "MAT4"},
        });
        skins.push_back({{"name", object->name}, {"joints", std::move(joints)}, {"inverseBindMatrices", matrices}});
        nodes[index]["skin"] = static_cast<int>(skins.size() - 1);
    }

    if (meshes.empty() && cameras.empty() && lights.empty()) {
        throw std::invalid_argument("there is nothing to export: no objects with geometry, lights or cameras were selected");
    }

    // The sun becomes a directional light when the whole scene is exported. It shines along its
    // node's -Z axis, so that axis is turned away from the sun.
    const Environment& environment = scene.environment();
    if (objects.empty() && environment.sun_strength > 0.0f) {
        lights.push_back({{"name", "Sun"}, {"type", "directional"}, {"color", vec3(environment.sun_color)},
                          {"intensity", environment.sun_strength}});
        const glm::vec3 toward_sun = glm::normalize(environment.sun_direction);
        const glm::quat q(glm::radians(look_at_rotation(toward_sun, glm::vec3(0.0f))));
        add_node({{"name", "Sun"},
                  {"translation", vec3(toward_sun * 10.0f)},
                  {"rotation", json::array({q.x, q.y, q.z, q.w})},
                  {"extensions", {{"KHR_lights_punctual", {{"light", static_cast<int>(lights.size() - 1)}}}}}});
    }

    json document = {
        {"asset", {{"version", "2.0"}, {"generator", "Shapeword"}}},
        {"scene", 0},
        {"scenes", json::array({{{"name", "Scene"}, {"nodes", json::array({0})}}})},
        {"nodes", nodes},
    };
    json clip_animations = json::array();
    json animations = json::array();
    if (json animation = export_animation(builder, scene, animated, node_of, clip_animations); !animation.is_null()) {
        animations.push_back(std::move(animation));
    }
    for (json& clip : clip_animations) animations.push_back(std::move(clip));
    if (!animations.empty()) document["animations"] = std::move(animations);
    if (!meshes.empty()) document["meshes"] = meshes;
    if (!skins.empty()) document["skins"] = skins;
    if (!materials.empty()) document["materials"] = materials;
    for (const std::string& extension : material_extensions) document["extensionsUsed"].push_back(extension);
    if (!cameras.empty()) document["cameras"] = cameras;
    if (!lights.empty()) {
        document["extensionsUsed"].push_back("KHR_lights_punctual");
        document["extensions"] = {{"KHR_lights_punctual", {{"lights", lights}}}};
    }
    if (!textures.empty()) {
        document["images"] = images;
        document["textures"] = textures;
        document["samplers"] = json::array({{{"magFilter", kLinear},
                                             {"minFilter", kLinearMipmapLinear},
                                             {"wrapS", kRepeat},
                                             {"wrapT", kRepeat}}});
        for (int wrap = 1; wrap <= widest_sampler; ++wrap) {
            const int mode = wrap == 1 ? kClampToEdge : kMirroredRepeat;
            document["samplers"].push_back({{"magFilter", kLinear}, {"minFilter", kLinearMipmapLinear}, {"wrapS", mode}, {"wrapT", mode}});
        }
    }
    return builder.finish(std::move(document));
}

}  // namespace shapeword::io
