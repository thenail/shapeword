// simulate_cloth: tablecloths, curtains, blankets and flags that fall, drape and blow.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/cloth.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

constexpr std::size_t kMaxClothVertices = 40000;      // over all the cloths together
constexpr std::size_t kDefaultClothVertices = 5000;   // the default resolution aims at about this many
constexpr std::size_t kMaxRecorded = 2'000'000;       // vertices times recorded frames
constexpr std::size_t kMaxStaticTriangles = 4'000'000;
constexpr std::size_t kMaxMovingTriangles = 200'000;  // posed again every frame
constexpr double kMaxWork = 500'000.0;                // vertices times seconds: about a minute and a half

float number_in(const json& args, const char* key, float fallback, float low, float high) {
    const std::optional<float> value = optional_number(args, key);
    if (!value) return fallback;
    if (!(*value >= low && *value <= high)) {
        throw std::invalid_argument("'" + std::string(key) + "' must be between " + json(low).dump() + " and " + json(high).dump());
    }
    return *value;
}

bool flag(const json& args, const char* key, bool fallback) {
    if (!args.contains(key)) return fallback;
    if (!args.at(key).is_boolean()) throw std::invalid_argument("'" + std::string(key) + "' must be true or false");
    return args.at(key).get<bool>();
}

double rounded(double v) { return std::round(v * 1000.0) / 1000.0; }

// Smooth normals over the welded particles, so seams do not show.
std::vector<glm::vec3> smooth_normals(const std::vector<glm::vec3>& particles, const std::vector<std::uint32_t>& particle_of,
                                      const std::vector<std::uint32_t>& indices) {
    std::vector<glm::vec3> sum(particles.size(), glm::vec3(0.0f));
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
        const std::uint32_t a = particle_of[indices[t]], b = particle_of[indices[t + 1]], c = particle_of[indices[t + 2]];
        const glm::vec3 n = glm::cross(particles[b] - particles[a], particles[c] - particles[a]);  // weighed by area
        sum[a] += n;
        sum[b] += n;
        sum[c] += n;
    }
    std::vector<glm::vec3> out(particle_of.size());
    for (std::size_t v = 0; v < particle_of.size(); ++v) {
        const glm::vec3 n = sum[particle_of[v]];
        const float length = glm::length(n);
        out[v] = length > 1e-20f ? n / length : glm::vec3(0.0f, 0.0f, 1.0f);
    }
    return out;
}

// The point of triangle a, b, c nearest to p, with its weights on b and c.
glm::vec3 nearest_on(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, float& u, float& v) {
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) { u = v = 0.0f; return a; }
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) { u = 1.0f; v = 0.0f; return b; }
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) { u = d1 / (d1 - d3); v = 0.0f; return a + u * ab; }
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) { u = 0.0f; v = 1.0f; return c; }
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) { u = 0.0f; v = d2 / (d2 - d6); return a + v * ac; }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const float t = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        u = 1.0f - t;
        v = t;
        return b + t * (c - b);
    }
    const float denom = 1.0f / (va + vb + vc);
    u = vb * denom;
    v = vc * denom;
    return a + ab * u + ac * v;
}

struct Cloth {
    Object* object = nullptr;
    Mesh world;                          // refined, in world space
    std::vector<std::uint32_t> particle;  // each vertex's particle in the whole system
    glm::mat4 to_local{1.0f};
    bool lifted = false;  // it hangs from something that moves: taken off it, its motion is in the cloth
};

}  // namespace

void register_cloth_commands(CommandProcessor& processor) {
    CommandSpec c;
    c.name = "simulate_cloth";
    c.description =
        "Make objects cloth and let them fall, drape and fold over everything else: a tablecloth over a "
        "table, a blanket or sheet on a bed, a towel over a chair, a curtain hanging from its rail (pin "
        "'top'), a flag on a pole (pin the side at the pole, add wind). Start from a plane or a few planes "
        "placed above or where they hang (a curtain: a plane stood upright); the mesh is refined to "
        "'resolution' first, so a plain plane is fine. fabric sets weight and stiffness like Blender's "
        "presets: silk flows, cotton (default) drapes, denim and leather fold in wide stiff curves, rubber "
        "is heavy and springy. Everything else visible holds it up as its exact shape, as does the ground. "
        "Whatever moves in the scene from 'start' on (animated, on a path, playing clips, or bent by its "
        "bones: a walking character, a swinging door) moves through the cloth and drags it along. "
        "'pin_to' holds the pinned vertices on an object and carries them with it: a cape (a plane behind a "
        "character, its top at the shoulders) with pin 'top' and pin_to the character follows the walk (parent the "
        "cape to the character first, so it starts on its back wherever the walk has taken it at 'start'); "
        "without 'pin', the vertices touching the object are held. "
        "The objects end up draped (their modifiers applied); animate: true instead records the motion "
        "as shape keys from 'start' to play, render or export.";
    c.input_schema = json::parse(std::string(R"({
        "type": "object",
        "properties": {)") + kTargetProperties + R"(,
            "fabric": {"type": "string", "enum": ["cotton", "silk", "denim", "leather", "rubber"], "description": "What the cloth is like. Default cotton."},
            "resolution": {"type": "number", "minimum": 0.005, "maximum": 1, "description": "Spacing of the cloth's vertices in meters: smaller folds finer and takes longer. Default: about 5,000 vertices over all the cloths (a 2 m tablecloth: 3 cm)."},
            "pin": {"type": "string", "enum": ["top", "bottom", "+x", "-x", "+y", "-y"], "description": "Hold one side of each cloth where it is: 'top' for a curtain on its rail or a towel on a hook, the side at the pole for a flag. Default none."},
            "pin_to": {"type": "string", "description": "An object the pinned vertices hold on to and move with (a character for a cape or a skirt's waist, a moving pole for a flag). With 'pin', that side stays where it is beside the nearest part of it and moves with that part; without, every vertex within 'resolution' of it is held."},
            "wind": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Wind in meters per second, with gusts, e.g. [6, 0, 0]: a flag streams and ripples in 4-10."},
            "friction": {"type": "number", "minimum": 0, "maximum": 2, "description": "How much it grips what it lies on: 0 slides off, 0.5 (default), 1 sticks."},
            "thickness": {"type": "number", "minimum": 0.001, "maximum": 0.1, "description": "How far it stays from what it lies on, in meters. Default 0.008."},
            "self_collision": {"type": "boolean", "description": "Folds keep apart instead of passing through each other. Default true."},
            "time": {"type": "number", "minimum": 0.1, "maximum": 30, "description": "Seconds simulated at most; without wind it stops sooner once the cloth is still. Default 8."},
            "ground": {"type": "boolean", "description": "The ground plane z = 0 catches it. Default true."},
            "animate": {"type": "boolean", "description": "Record the motion as shape keys from 'start' instead of just ending up draped. Default false."},
            "start": {"type": "number", "minimum": 0, "description": "When the simulation begins on the scene's timeline, in seconds: animated objects are where they are then, and move on from there. With animate, the recorded motion starts there. Default 0."},
            "fps": {"type": "number", "minimum": 1, "maximum": 60, "description": "With animate: recorded shapes per second. Default 24."}
        },
        "additionalProperties": false
    })");
    c.run = [](Scene& scene, const json& args) {
        ops::ClothSettings settings;
        const std::string fabric = optional_string(args, "fabric").value_or("cotton");
        if (!ops::fabric_preset(fabric, settings.fabric)) throw std::invalid_argument("unknown fabric '" + fabric + "' (expected cotton, silk, denim, leather or rubber)");
        settings.friction = number_in(args, "friction", 0.5f, 0.0f, 2.0f);
        settings.thickness = number_in(args, "thickness", 0.008f, 0.001f, 0.1f);
        settings.max_time = number_in(args, "time", 8.0f, 0.1f, 30.0f);
        settings.ground = flag(args, "ground", true);
        settings.self_collision = flag(args, "self_collision", true);
        if (const auto wind = optional_vec3(args, "wind")) {
            if (glm::length(*wind) > 50.0f) throw std::invalid_argument("'wind' must be at most 50 m/s");
            settings.wind = *wind;
        }
        const std::optional<std::string> pin = optional_string(args, "pin");
        if (pin && *pin != "top" && *pin != "bottom" && *pin != "+x" && *pin != "-x" && *pin != "+y" && *pin != "-y") {
            throw std::invalid_argument("'pin' must be top, bottom, +x, -x, +y or -y");
        }
        const bool animate = flag(args, "animate", false);
        const float start = number_in(args, "start", 0.0f, 0.0f, 3600.0f - 30.0f);
        const float fps = number_in(args, "fps", 24.0f, 1.0f, 60.0f);
        if (!animate && args.contains("fps")) throw std::invalid_argument("'fps' goes with animate: true");
        if (animate) settings.record_rate = fps;

        ops::evaluate_modifiers(scene);
        std::vector<ObjectId> ids = target_objects(scene, args);
        json warnings = json::array();
        std::vector<Cloth> cloths;
        std::unordered_set<ObjectId> cloth_ids;
        double area = 0.0;
        // Everything as it is at 'start': a cloth hung on something that moves (a cape parented to
        // a walking character) starts where that has taken it.
        const Scene at_start = posed(scene, start);
        for (const ObjectId id : ids) {
            Object& o = *scene.find(id);
            if (o.type != ObjectType::Mesh || !o.unskinned_mesh() || o.unskinned_mesh()->indices.empty()) {
                throw std::invalid_argument("'" + o.name + "' has no surface to be cloth");
            }
            if (!o.skin.bones.empty()) throw std::invalid_argument("'" + o.name + "' is bound to bones: unbind it first (bind_skin unbind)");
            if (o.shapes && !o.shapes->keys.empty()) throw std::invalid_argument("'" + o.name + "' has shape keys: delete them first (create_shape_key delete)");
            if (!o.animation.location.empty() || !o.animation.rotation.empty() || !o.animation.scale.empty() || o.animation.has_path() ||
                o.animation.track != 0 || !o.animation.plays.empty()) {
                throw std::invalid_argument("'" + o.name + "' is animated: cloth moves by itself, so remove its keys, path or clips first");
            }
            Cloth cloth;
            cloth.object = &o;
            const glm::mat4 world = at_start.world_matrix(*at_start.find(o.id));
            for (const Object* up = scene.find(o.parent); up != nullptr && !cloth.lifted; up = scene.find(up->parent)) {
                cloth.lifted = !up->animation.empty();
            }
            if (std::abs(glm::determinant(glm::mat3(world))) < 1e-12f) throw std::invalid_argument("'" + o.name + "' is scaled to nothing");
            cloth.to_local = glm::inverse(world);
            cloth.world = *o.unskinned_mesh();
            const glm::mat3 normal_matrix = glm::transpose(glm::inverse(glm::mat3(world)));
            for (glm::vec3& p : cloth.world.positions) p = glm::vec3(world * glm::vec4(p, 1.0f));
            for (glm::vec3& nrm : cloth.world.normals) nrm = glm::normalize(normal_matrix * nrm);
            for (std::size_t t = 0; t + 2 < cloth.world.indices.size(); t += 3) {
                const glm::vec3* p = cloth.world.positions.data();
                area += 0.5 * glm::length(glm::cross(p[cloth.world.indices[t + 1]] - p[cloth.world.indices[t]], p[cloth.world.indices[t + 2]] - p[cloth.world.indices[t]]));
            }
            cloth_ids.insert(id);
            cloths.push_back(std::move(cloth));
        }
        if (!(area > 1e-8)) throw std::invalid_argument("the cloth has no area");

        // Refine to the spacing asked for (on a grid, the diagonals are longer by about 1.4).
        const float spacing = number_in(args, "resolution", std::max(0.005f, static_cast<float>(std::sqrt(area / kDefaultClothVertices))), 0.005f, 1.0f);
        std::vector<glm::vec3> particles;
        std::vector<std::uint32_t> triangles;
        std::size_t total_vertices = 0;
        for (Cloth& cloth : cloths) {
            cloth.world = ops::refine(cloth.world, 2.0f * spacing, kMaxClothVertices / cloths.size());
            total_vertices += cloth.world.positions.size();
            const ops::Welded welded = ops::weld(cloth.world.positions, 1e-5f);
            const auto first = static_cast<std::uint32_t>(particles.size());
            particles.resize(particles.size() + welded.count);
            cloth.particle.resize(welded.particle.size());
            for (std::size_t v = 0; v < welded.particle.size(); ++v) {
                cloth.particle[v] = first + welded.particle[v];
                particles[cloth.particle[v]] = cloth.world.positions[v];
            }
            for (const std::uint32_t i : cloth.world.indices) triangles.push_back(cloth.particle[i]);
        }
        if (total_vertices > kMaxClothVertices) throw std::invalid_argument("the cloth has too many vertices (" + std::to_string(total_vertices) + "); use a larger 'resolution'");
        if (static_cast<double>(total_vertices) * settings.max_time > kMaxWork) {
            throw std::invalid_argument(std::to_string(total_vertices) + " vertices for " + json(settings.max_time).dump() +
                                        " s is too much to simulate at once: use a larger 'resolution' or a shorter 'time'");
        }

        // Pinned: each cloth's side, within half a spacing.
        std::vector<bool> pinned(particles.size(), false);
        std::size_t pinned_count = 0;
        if (pin) {
            const int axis = *pin == "top" || *pin == "bottom" ? 2 : (*pin)[1] == 'x' ? 0 : 1;
            const bool high = *pin == "top" || (*pin)[0] == '+';
            for (const Cloth& cloth : cloths) {
                float extreme = high ? -1e30f : 1e30f;
                for (const glm::vec3& p : cloth.world.positions) extreme = high ? std::max(extreme, p[axis]) : std::min(extreme, p[axis]);
                for (std::size_t v = 0; v < cloth.world.positions.size(); ++v) {
                    if (std::abs(cloth.world.positions[v][axis] - extreme) <= 0.5f * spacing + 1e-4f && !pinned[cloth.particle[v]]) {
                        pinned[cloth.particle[v]] = true;
                        ++pinned_count;
                    }
                }
            }
        }

        // What moves while it falls: objects whose triangles are not where they were at 'start' at
        // one of nine moments over the time simulated.
        const auto not_cloth = [&](const Object& o) { return cloth_ids.count(o.id) == 0; };
        const std::vector<ObjectId> moving_list = ops::moving_objects(scene, start, settings.max_time, not_cloth);
        const std::set<ObjectId> moving_ids(moving_list.begin(), moving_list.end());
        const auto is_moving = [&](const Object& o) { return moving_ids.count(o.id) != 0; };
        const ops::SceneGeometry moving_start(at_start, is_moving);
        if (moving_start.triangle_count() > kMaxMovingTriangles) {
            throw std::invalid_argument("the moving objects have too many triangles (" + std::to_string(moving_start.triangle_count()) +
                                        ") for cloth to collide with");
        }
        const ops::MovingSurface moving = ops::moving_surface(scene, start, moving_list);

        // Pinned to an object: held where they are beside its nearest triangle, riding along as that moves.
        std::vector<ops::ClothAnchor> anchors;
        std::size_t anchored_count = 0;
        const std::optional<std::string> pin_to = optional_string(args, "pin_to");
        if (pin_to) {
            const Object& holder = require_object(scene, *pin_to);
            if (cloth_ids.count(holder.id) != 0) throw std::invalid_argument("'pin_to' must be another object than the cloth");
            const ObjectId holder_id = holder.id;
            const bool rides = moving_ids.count(holder_id) != 0;
            const ops::SceneGeometry holder_shape(at_start, [&](const Object& o) { return o.id == holder_id; });
            if (holder_shape.triangle_count() == 0) throw std::invalid_argument("'" + *pin_to + "' has no visible surface to hold the cloth");
            std::vector<std::uint32_t> holder_tris;  // its triangles among the moving ones
            if (rides) {
                for (std::size_t t = 0; t < moving_start.triangle_count(); ++t) {
                    if (moving_start.object_of(t) == holder_id) holder_tris.push_back(static_cast<std::uint32_t>(t));
                }
            }
            const float reach = spacing + settings.thickness;
            float closest = std::numeric_limits<float>::max();  // of the held vertices to it
            for (std::uint32_t i = 0; i < particles.size(); ++i) {
                float best = std::numeric_limits<float>::max(), bu = 0.0f, bv = 0.0f;
                glm::vec3 offset(0.0f);
                std::uint32_t best_tri = 0;
                const std::size_t count = rides ? holder_tris.size() : holder_shape.triangle_count();
                if (pin && !pinned[i]) continue;  // only the pinned side holds on
                if (!pin) {  // only vertices touching it: skip those far from its box
                    const Bounds box = holder_shape.bounds();
                    if (glm::any(glm::lessThan(particles[i], box.min - glm::vec3(reach))) ||
                        glm::any(glm::greaterThan(particles[i], box.max + glm::vec3(reach)))) {
                        continue;
                    }
                }
                for (std::size_t k = 0; k < count; ++k) {
                    const std::array<glm::vec3, 3> c = rides ? moving_start.corners(holder_tris[k]) : holder_shape.corners(k);
                    float u = 0.0f, v = 0.0f;
                    const glm::vec3 q = nearest_on(particles[i], c[0], c[1], c[2], u, v);
                    const float d = glm::length(particles[i] - q);
                    if (d < best) {
                        best = d;
                        bu = u;
                        bv = v;
                        best_tri = rides ? holder_tris[k] : static_cast<std::uint32_t>(k);
                        offset = glm::transpose(ops::anchor_frame(c[0], c[1], c[2])) * (particles[i] - q);
                    }
                }
                if (!pin && best > reach) continue;
                closest = std::min(closest, best);
                if (!pinned[i]) {
                    pinned[i] = true;
                    ++pinned_count;
                }
                if (rides) {
                    anchors.push_back({i, best_tri, bu, bv, offset});
                    ++anchored_count;
                }
            }
            if (pinned_count == 0) {
                throw std::invalid_argument("no cloth vertex is within " + json(rounded(reach)).dump() + " m of '" + *pin_to +
                                            "': place the cloth touching it, or give 'pin' to pick a side");
            }
            if (pin && closest > 0.5f && closest != std::numeric_limits<float>::max()) {
                warnings.push_back("the pinned side is " + json(rounded(closest)).dump() + " m from '" + *pin_to +
                                   "' and is carried that far from it: move the cloth beside it first, to where it is at 'start'");
            }
        }

        // Everything else that is visible and stays put holds it up.
        const ops::SceneGeometry rest(at_start, [&](const Object& o) { return cloth_ids.count(o.id) == 0 && moving_ids.count(o.id) == 0; });
        if (rest.triangle_count() > kMaxStaticTriangles) {
            throw std::invalid_argument("the scene has too many triangles (" + std::to_string(rest.triangle_count()) + ") for cloth to lie on");
        }
        std::vector<glm::vec3> corners;
        corners.reserve(rest.triangle_count() * 3);
        for (std::size_t t = 0; t < rest.triangle_count(); ++t) {
            const std::array<glm::vec3, 3> tri = rest.corners(t);
            corners.insert(corners.end(), tri.begin(), tri.end());
        }
        const ops::Bvh statics(std::move(corners));

        if (animate) {
            const std::size_t frames = static_cast<std::size_t>(std::ceil(settings.max_time * fps)) + 2;
            if (frames * total_vertices > kMaxRecorded) {
                throw std::invalid_argument("recording " + std::to_string(frames) + " shapes of " + std::to_string(total_vertices) +
                                            " vertices is too much: use a lower 'fps', a shorter 'time' or a larger 'resolution'");
            }
        }
        const ops::ClothResult result = ops::simulate_cloth(particles, triangles, pinned, statics.triangle_count() > 0 ? &statics : nullptr, settings,
                                                            moving.triangle_count > 0 ? &moving : nullptr, anchors);

        json draped = json::array();
        for (Cloth& cloth : cloths) {
            Object& o = *cloth.object;
            const auto local_mesh = [&](const std::vector<glm::vec3>& at) {
                Mesh m = cloth.world;
                const glm::mat3 normal_matrix = glm::transpose(glm::inverse(glm::mat3(cloth.to_local)));
                const std::vector<glm::vec3> normals = smooth_normals(at, cloth.particle, m.indices);
                for (std::size_t v = 0; v < m.positions.size(); ++v) {
                    m.positions[v] = glm::vec3(cloth.to_local * glm::vec4(at[cloth.particle[v]], 1.0f));
                    m.normals[v] = glm::normalize(normal_matrix * normals[v]);
                }
                if (m.normals.size() != m.positions.size()) m.normals.resize(m.positions.size(), glm::vec3(0, 0, 1));
                return m;
            };
            if (cloth.lifted) {
                const Object* holder = scene.find(o.parent);
                warnings.push_back("'" + o.name + "' was taken off '" + (holder ? holder->name : std::string("its parent")) +
                                   "', which moves: the cloth's own motion carries it along now");
                o.parent = 0;
                o.transform = transform_from_matrix(glm::inverse(cloth.to_local));
            }
            if (!o.modifiers.empty()) {
                warnings.push_back("'" + o.name + "' had modifiers; they were applied to make the cloth");
                o.modifiers.clear();
                o.evaluated.reset();
            }
            cloth.world.normals.resize(cloth.world.positions.size(), glm::vec3(0.0f, 0.0f, 1.0f));
            if (!animate) {
                o.mesh = std::make_shared<const Mesh>(local_mesh(result.positions));
            } else {
                const Mesh base = local_mesh(result.frames.front());
                auto keys = std::make_shared<ShapeKeys>();
                keys->vertices = base.positions.size();
                o.animation.shapes.clear();
                const std::size_t count = result.frames.size();
                for (std::size_t f = 1; f < count; ++f) {
                    const Mesh shape = local_mesh(result.frames[f]);
                    ShapeKey key;
                    char name[32];
                    std::snprintf(name, sizeof(name), "Cloth %03zu", f);
                    key.name = name;
                    key.offsets.resize(base.positions.size());
                    key.normal_offsets.resize(base.positions.size());
                    for (std::size_t v = 0; v < base.positions.size(); ++v) {
                        key.offsets[v] = shape.positions[v] - base.positions[v];
                        key.normal_offsets[v] = shape.normals[v] - base.normals[v];
                    }
                    // Each shape is all there at its moment and fades into the next: the motion in between.
                    std::vector<Keyframe>& weights = o.animation.shapes[key.name];
                    const float at = start + result.frame_times[f];
                    set_keyframe(weights, Keyframe{start + result.frame_times[f - 1], glm::vec3(0.0f), Interpolation::Linear});
                    set_keyframe(weights, Keyframe{at, glm::vec3(1.0f, 0.0f, 0.0f), Interpolation::Linear});
                    if (f + 1 < count) set_keyframe(weights, Keyframe{start + result.frame_times[f + 1], glm::vec3(0.0f), Interpolation::Linear});
                    keys->keys.push_back(std::move(key));
                }
                o.mesh = std::make_shared<const Mesh>(base);
                o.shape_values.assign(keys->keys.size(), 0.0f);
                o.shapes = std::move(keys);
            }
            draped.push_back({{"name", o.name}, {"vertices", o.mesh->positions.size()}});
        }
        ops::evaluate_modifiers(scene);
        json out = {{"cloth", draped}, {"seconds", rounded(result.time)}, {"fabric", fabric}, {"resolution", rounded(spacing)}};
        if (pin || pin_to) out["pinned_vertices"] = pinned_count;
        if (anchored_count > 0) out["carried_vertices"] = anchored_count;
        if (pin && pinned_count == 0) warnings.push_back("no vertex was on the pinned side");
        if (!moving_ids.empty()) {
            json names = json::array();
            for (const ObjectId id : moving_ids) {
                if (names.size() < 10) names.push_back(scene.find(id)->name);
            }
            out["moving"] = names;
        }
        if (animate) {
            out["shapes"] = result.frames.size() > 0 ? result.frames.size() - 1 : 0;
            out["animation_end"] = scene.animation_end();
        }
        if (!result.settled && glm::length(settings.wind) == 0.0f && moving_ids.empty()) {
            warnings.push_back("the cloth was still moving after " + json(rounded(result.time)).dump() + " s; give a longer 'time' to let it settle");
        }
        if (result.stretch > 0.05f) {
            warnings.push_back("the cloth stretched up to " + std::to_string(static_cast<int>(std::lround(result.stretch * 100.0f))) +
                               " % in places: it may be caught on something sharp");
        }
        if (!warnings.empty()) out["warnings"] = warnings;
        return CommandResult::success(out);
    };
    processor.add(std::move(c));
}

}  // namespace shapeword::detail
