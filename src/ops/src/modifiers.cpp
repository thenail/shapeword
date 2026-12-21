#include "shapeword/ops/modifiers.hpp"

#include <cmath>
#include <exception>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "shapeword/ops/bevel.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/remesh.hpp"
#include "shapeword/ops/skin.hpp"
#include "shapeword/ops/subdivide.hpp"
#include "shapeword/ops/uv_project.hpp"

namespace shapeword::ops {
namespace {

// Mirror and array seams: vertices this close (meters) become one, as in Blender.
constexpr float kMergeDistance = 0.001f;

enum class State { Unvisited, InProgress, Done };

glm::mat4 rotation_translation(const Transform& t) {
    return glm::translate(glm::mat4(1.0f), t.translation) * glm::mat4_cast(glm::quat(glm::radians(t.rotation)));
}

void write(std::ostringstream& out, const glm::vec3& v) {
    out << v.x << ',' << v.y << ',' << v.z << ';';
}

void write(std::ostringstream& out, const Transform& t) {
    write(out, t.translation);
    write(out, t.rotation);
    write(out, t.scale);
}

void write(std::ostringstream& out, const glm::mat4& m) {
    for (int c = 0; c < 4; ++c) write(out, glm::vec3(m[c]));
}

void check_size(const Mesh& mesh) {
    if (mesh.vertex_count() > kMaxModifierVertices) {
        throw std::invalid_argument("the result would have " + std::to_string(mesh.vertex_count()) +
                                    " vertices, more than the limit of " + std::to_string(kMaxModifierVertices));
    }
}

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

class Evaluator {
public:
    explicit Evaluator(Scene& scene)
        : scene_(scene), objects_(scene.objects_for_update()), state_(objects_.size(), State::Unvisited) {
        for (std::size_t i = 0; i < objects_.size(); ++i) index_[objects_[i].id] = i;
    }

    void run() {
        for (std::size_t i = 0; i < objects_.size(); ++i) visit(i);
    }

private:
    void visit(std::size_t i) {
        if (state_[i] != State::Unvisited) return;
        state_[i] = State::InProgress;
        for (const Modifier& m : objects_[i].modifiers) {
            if ((m.type == ModifierType::Boolean || m.type == ModifierType::Conform) && m.enabled) {
                const auto it = index_.find(m.tool);
                if (it != index_.end()) visit(it->second);
            }
        }
        evaluate(objects_[i]);
        state_[i] = State::Done;
    }

    // The tool object of a boolean or the target of a conform modifier, or null with `why` set.
    const Object* tool_of(const Modifier& m, std::string& why) const {
        const auto it = index_.find(m.tool);
        if (it == index_.end()) {
            why = m.type == ModifierType::Conform ? "its target object no longer exists" : "its tool object no longer exists";
            return nullptr;
        }
        if (state_[it->second] != State::Done) {
            why = "modifiers form a loop (objects that cut or rest on each other)";
            return nullptr;
        }
        const Object& tool = objects_[it->second];
        if (!tool.shown_mesh()) {
            why = m.type == ModifierType::Conform ? "the target object has no geometry" : "the tool object has no geometry";
            return nullptr;
        }
        return &tool;
    }

    std::string key_for(const Object& o) const {
        std::ostringstream key;
        key.precision(9);
        key << static_cast<const void*>(o.mesh.get()) << '|';
        // The stack works in the object's own sized space. Only mirror planes, boolean cutters and
        // conform targets are placed in the world, so only with one of those does moving or turning
        // the object (or its parent) change the result; otherwise its scale is all that counts, and
        // moving a subdivided or beveled object costs nothing.
        bool placed = false;
        for (const Modifier& m : o.modifiers) {
            placed = placed || (m.enabled && (m.type == ModifierType::Mirror || m.type == ModifierType::Boolean || m.type == ModifierType::Conform ||
                                              (m.type == ModifierType::Array && m.radial_angle != 0.0f)));
        }
        if (placed) {
            write(key, o.transform);
            if (o.parent != 0) write(key, scene_.parent_matrix(o));
        } else {
            write(key, o.transform.scale);
        }
        for (const Modifier& m : o.modifiers) {
            key << '|' << static_cast<int>(m.type) << m.enabled << ':';
            if (!m.enabled) continue;
            switch (m.type) {
                case ModifierType::Array:
                    key << m.count << ';' << m.radial_angle << ';' << m.radial_axis << ';' << m.array_merge << ';';
                    write(key, m.offset);
                    write(key, m.center);
                    break;
                case ModifierType::Mirror:
                    key << m.axes[0] << m.axes[1] << m.axes[2] << ';' << m.mirror_merge << m.bisect << ';';
                    write(key, m.center);
                    break;
                case ModifierType::Bevel:
                    key << m.width << ';' << m.segments << ';' << m.angle << ';' << m.profile << ';' << m.bevel_along << ';' << m.bevel_within;
                    if (m.bevel_within) {
                        write(key, m.within_low);
                        write(key, m.within_high);
                    }
                    break;
                case ModifierType::Subdivision:
                    key << m.levels << ';' << m.simple << ';' << m.crease << ';' << m.crease_angle;
                    break;
                case ModifierType::Bend:
                case ModifierType::Twist:
                case ModifierType::Taper:
                    key << m.deform_axis << ';' << m.deform_angle << ';' << m.bend_toward << ';' << m.taper;
                    break;
                case ModifierType::Displace:
                    key << m.strength << ';' << m.noise_size << ';' << m.seed << ';' << m.displace_axis << ';' << m.midlevel;
                    break;
                case ModifierType::Solidify:
                    key << m.thickness;
                    break;
                case ModifierType::Weld:
                    key << m.merge_distance;
                    break;
                case ModifierType::Decimate:
                    key << m.ratio;
                    break;
                case ModifierType::Remesh:
                    key << m.voxel_size;
                    break;
                case ModifierType::UvProject:
                    key << m.uv_projection << ';' << m.deform_axis << ';' << m.uv_tile << ';' << m.uv_seam_angle << ';' << m.uv_set << ';';
                    for (const std::vector<glm::vec3>& path : m.uv_seams) {
                        for (const glm::vec3& p : path) write(key, p);
                        key << '|';
                    }
                    break;
                case ModifierType::Conform:
                    write(key, m.direction);
                    key << m.gap << ';';
                    [[fallthrough]];
                case ModifierType::Boolean: {
                    key << static_cast<int>(m.operation) << ';' << m.tool << ';';
                    std::string why;
                    if (const Object* tool = tool_of(m, why)) {
                        key << static_cast<const void*>(tool->shown_mesh().get()) << ';';
                        write(key, scene_.world_matrix(*tool));
                    } else {
                        key << why;
                    }
                    break;
                }
            }
        }
        return key.str();
    }

    void evaluate(Object& o) {
        if (o.modifiers.empty() || !o.mesh) {
            o.evaluation_key.clear();
            o.evaluation_inputs.clear();
            for (Modifier& m : o.modifiers) {
                m.error = o.mesh ? "" : "the object has no geometry";
            }
            // Flat shading alone: one faceted mesh shared by all copies of the shape.
            if (o.mesh && o.material.flat_shading) {
                o.evaluated = flat_shaded(o.mesh);
                o.evaluation_inputs = {o.mesh};
            } else if (o.mesh && o.material.smooth_angle > 0.0f) {
                o.evaluated = smooth_shaded(o.mesh, o.material.smooth_angle);
                o.evaluation_inputs = {o.mesh};
            } else {
                o.evaluated.reset();
            }
            return;
        }
        std::string key = key_for(o) + (o.material.flat_shading ? "|flat" : "") +
                          (o.material.smooth_angle > 0.0f ? "|smooth" + std::to_string(o.material.smooth_angle) : "");
        if (o.evaluated && key == o.evaluation_key) return;

        std::vector<std::shared_ptr<const Mesh>> inputs{o.mesh};
        const glm::vec3 scale = o.transform.scale;
        const bool flat = std::abs(scale.x) < 1e-8f || std::abs(scale.y) < 1e-8f || std::abs(scale.z) < 1e-8f;
        const glm::mat4 placed = scene_.parent_matrix(o) * rotation_translation(o.transform);
        const glm::mat4 to_sized = glm::inverse(placed);
        Mesh sized = flat ? *o.mesh : transformed(*o.mesh, glm::scale(glm::mat4(1.0f), scale));

        // Booleans in a row with one operation (a hole per modifier) are cut together.
        std::size_t batched_until = 0;
        for (std::size_t position = 0; position < o.modifiers.size(); ++position) {
            Modifier& m = o.modifiers[position];
            m.error.clear();
            m.used_width = 0.0f;
            if (!m.enabled || position < batched_until) continue;
            if (!flat && m.type == ModifierType::Boolean) {
                const std::size_t end = boolean_run(o, position, to_sized, sized, inputs);
                if (end > position) {
                    batched_until = end;
                    continue;
                }
            }
            if (flat) {
                m.error = "the object has a zero scale on some axis";
                continue;
            }
            try {
                switch (m.type) {
                    case ModifierType::Array: {
                        if (sized.vertex_count() * static_cast<std::size_t>(std::max(m.count, 1)) > kMaxModifierVertices) {
                            throw std::invalid_argument("the result would have more than " +
                                                        std::to_string(kMaxModifierVertices) + " vertices");
                        }
                        if (m.radial_angle == 0.0f) {
                            sized = array(sized, m.count, m.offset);
                        } else {
                            // Turned about a world axis: a closed ring spaces count copies over the
                            // whole turn, an open arc puts the last one at its end.
                            const bool ring = std::abs(std::fmod(std::abs(m.radial_angle), 360.0f)) < 1e-3f;
                            const float step = m.radial_angle / static_cast<float>(ring ? m.count : m.count - 1);
                            glm::vec3 axis(0.0f);
                            axis[m.radial_axis] = 1.0f;
                            const Mesh original = std::move(sized);
                            sized = Mesh{};
                            for (int i = 0; i < m.count; ++i) {
                                const glm::mat4 turn = glm::translate(glm::mat4(1.0f), m.center) *
                                                       glm::rotate(glm::mat4(1.0f), glm::radians(step * static_cast<float>(i)), axis) *
                                                       glm::translate(glm::mat4(1.0f), -m.center);
                                const glm::mat4 shift = glm::translate(glm::mat4(1.0f), m.offset * static_cast<float>(i));
                                append(sized, transformed(original, to_sized * turn * placed * shift));
                            }
                        }
                        if (m.array_merge) merge_close(sized, kMergeDistance);
                        break;
                    }
                    case ModifierType::Mirror: {
                        for (int axis = 0; axis < 3; ++axis) {
                            if (!m.axes[static_cast<std::size_t>(axis)]) continue;
                            if (m.bisect) {
                                // Keep the side of the plane with more of the surface.
                                std::vector<float> distance(sized.positions.size());
                                for (std::size_t v = 0; v < distance.size(); ++v) {
                                    distance[v] = glm::vec3(placed * glm::vec4(sized.positions[v], 1.0f))[axis] - m.center[axis];
                                }
                                double area_above = 0.0, area_below = 0.0;
                                for (std::size_t t = 0; t + 2 < sized.indices.size(); t += 3) {
                                    const glm::vec3 &a = sized.positions[sized.indices[t]], &b = sized.positions[sized.indices[t + 1]], &c = sized.positions[sized.indices[t + 2]];
                                    const double area = glm::length(glm::cross(b - a, c - a));
                                    const float middle = distance[sized.indices[t]] + distance[sized.indices[t + 1]] + distance[sized.indices[t + 2]];
                                    (middle >= 0.0f ? area_above : area_below) += area;
                                }
                                if (area_below > area_above) {
                                    for (float& d : distance) d = -d;
                                }
                                sized = keep_above(sized, distance);
                            }
                            const std::size_t before = sized.positions.size();
                            glm::vec3 flip(1.0f);
                            flip[axis] = -1.0f;
                            const glm::mat4 world_mirror = glm::translate(glm::mat4(1.0f), m.center) *
                                                           glm::scale(glm::mat4(1.0f), flip) *
                                                           glm::translate(glm::mat4(1.0f), -m.center);
                            Mesh copy = transformed(sized, to_sized * world_mirror * placed);
                            append(sized, copy);
                            if (m.mirror_merge && before > 0) merge_close(sized, kMergeDistance);
                            check_size(sized);
                        }
                        break;
                    }
                    case ModifierType::Bevel: {
                        BevelEdges edges;
                        edges.along = m.bevel_along;
                        edges.boxed = m.bevel_within;
                        edges.low = m.within_low;
                        edges.high = m.within_high;
                        BevelResult result = bevel(sized, m.width, m.segments, m.angle, m.profile, edges);
                        sized = std::move(result.mesh);
                        m.used_width = result.used_width;
                        break;
                    }
                    case ModifierType::Subdivision: {
                        sized = subdivide(sized, m.levels, SubdivisionOptions{m.simple, m.crease, m.crease_angle});
                        check_size(sized);
                        break;
                    }
                    case ModifierType::Bend:
                        sized = bend(sized, m.deform_axis, m.bend_toward, m.deform_angle);
                        break;
                    case ModifierType::Twist:
                        sized = twist(sized, m.deform_axis, m.deform_angle);
                        break;
                    case ModifierType::Taper:
                        sized = taper(sized, m.deform_axis, m.taper);
                        break;
                    case ModifierType::Displace:
                        sized = displace(sized, m.strength, m.noise_size, static_cast<std::uint32_t>(m.seed), m.displace_axis, m.midlevel);
                        break;
                    case ModifierType::Solidify:
                        sized = solidify(sized, m.thickness);
                        check_size(sized);
                        break;
                    case ModifierType::Weld:
                        sized = merge_by_distance(sized, m.merge_distance).mesh;
                        break;
                    case ModifierType::Decimate:
                        sized = decimate(sized, m.ratio);
                        break;
                    case ModifierType::Remesh:
                        sized = voxel_remesh(sized, m.voxel_size);
                        check_size(sized);
                        break;
                    case ModifierType::UvProject:
                    {
                        UnwrapOptions unwrap;
                        unwrap.seam_angle = m.uv_seam_angle;
                        for (const std::vector<glm::vec3>& path : m.uv_seams) {
                            unwrap.seams.emplace_back();
                            for (const glm::vec3& p : path) unwrap.seams.back().push_back(p * scale);
                        }
                        sized = project_uvs(sized, static_cast<UvProjection>(m.uv_projection), m.deform_axis, m.uv_tile, unwrap, m.uv_set);
                    }
                        check_size(sized);
                        break;
                    case ModifierType::Conform: {
                        std::string why;
                        const Object* target = tool_of(m, why);
                        if (!target) throw std::invalid_argument(why);
                        inputs.push_back(target->shown_mesh());
                        const Mesh surface = transformed(*target->shown_mesh(), to_sized * scene_.world_matrix(*target));
                        std::vector<glm::vec3> triangles;
                        triangles.reserve(surface.indices.size());
                        for (const std::uint32_t index : surface.indices) triangles.push_back(surface.positions[index]);
                        sized = conform(sized, triangles, glm::mat3(to_sized) * m.direction, m.gap);
                        check_size(sized);
                        break;
                    }
                    case ModifierType::Boolean: {
                        std::string why;
                        const Object* tool = tool_of(m, why);
                        if (!tool) throw std::invalid_argument(why);
                        inputs.push_back(tool->shown_mesh());
                        const Mesh cutter = transformed(*tool->shown_mesh(), to_sized * scene_.world_matrix(*tool));
                        const BooleanOp op = m.operation == BooleanMode::Union        ? BooleanOp::Union
                                             : m.operation == BooleanMode::Difference ? BooleanOp::Difference
                                                                                       : BooleanOp::Intersection;
                        try {
                            sized = boolean(sized, cutter, op, true);
                        } catch (const std::invalid_argument& e) {
                            std::string message = replace_all(e.what(), "the first object", "this object (as shaped by the modifiers above)");
                            message = replace_all(message, "the second object", "the tool object '" + tool->name + "'");
                            throw std::invalid_argument(message);
                        }
                        check_size(sized);
                        break;
                    }
                }
            } catch (const std::exception& e) {
                m.error = e.what();
            }
        }

        Mesh shown = flat ? std::move(sized) : transformed(sized, glm::scale(glm::mat4(1.0f), 1.0f / scale));
        o.evaluated = std::make_shared<const Mesh>(o.material.flat_shading         ? flat_shaded(shown)
                                                   : o.material.smooth_angle > 0.0f ? smooth_shaded(shown, o.material.smooth_angle)
                                                                                    : std::move(shown));
        o.evaluation_key = std::move(key);
        o.evaluation_inputs = std::move(inputs);
    }

    // Applies the boolean modifiers from `first` on with the same operation in one cut, when there
    // are at least two and all their tools are there: returns the index after the last one, or
    // `first` when nothing was cut (then each runs on its own and reports its own trouble).
    std::size_t boolean_run(const Object& o, std::size_t first, const glm::mat4& to_sized, Mesh& sized,
                            std::vector<std::shared_ptr<const Mesh>>& inputs) {
        const BooleanMode mode = o.modifiers[first].operation;
        std::vector<const Object*> tools;
        std::size_t end = first;
        for (; end < o.modifiers.size(); ++end) {
            const Modifier& m = o.modifiers[end];
            if (!m.enabled) continue;
            if (m.type != ModifierType::Boolean || m.operation != mode) break;
            std::string why;
            const Object* tool = tool_of(m, why);
            if (!tool) break;
            tools.push_back(tool);
        }
        if (tools.size() < 2) return first;
        std::vector<Mesh> cutters;
        cutters.reserve(tools.size());
        for (const Object* tool : tools) cutters.push_back(transformed(*tool->shown_mesh(), to_sized * scene_.world_matrix(*tool)));
        const BooleanOp op = mode == BooleanMode::Union ? BooleanOp::Union : mode == BooleanMode::Difference ? BooleanOp::Difference : BooleanOp::Intersection;
        try {
            Mesh cut = boolean(sized, cutters, op, true);
            check_size(cut);
            sized = std::move(cut);
        } catch (const std::exception&) {
            return first;
        }
        for (const Object* tool : tools) inputs.push_back(tool->shown_mesh());
        return end;
    }

    const Scene& scene_;
    std::vector<Object>& objects_;
    std::vector<State> state_;
    std::unordered_map<ObjectId, std::size_t> index_;
};

}  // namespace

void evaluate_modifiers(Scene& scene) {
    Evaluator(scene).run();
    update_skin_weights(scene);
    update_skins(scene);
}

}  // namespace shapeword::ops
