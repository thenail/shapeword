#include "plants.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>

#include "random.hpp"

namespace shapeword::ops {
namespace {

constexpr float kGoldenAngle = 2.3999632f;  // neighbors around a stem never line up
const glm::vec3 kUp{0.0f, 0.0f, 1.0f};

glm::vec3 around(float angle) { return {std::cos(angle), std::sin(angle), 0.0f}; }

// Any unit vector square to `v`.
glm::vec3 square_to(const glm::vec3& v) {
    return glm::normalize(glm::cross(v, std::abs(v.z) < 0.9f ? kUp : glm::vec3(1.0f, 0.0f, 0.0f)));
}

glm::vec3 any_direction(Random& random) {
    const float z = random.range(-1.0f, 1.0f);
    return around(random.range(0.0f, glm::two_pi<float>())) * std::sqrt(1.0f - z * z) + kUp * z;
}

struct Node {
    glm::vec3 at;
    float radius;
};

// The point a share `s` (0 to 1) along a path, and the way it runs there.
Node along(const std::vector<Node>& path, float s, glm::vec3* direction = nullptr) {
    const float f = std::clamp(s, 0.0f, 1.0f) * static_cast<float>(path.size() - 1);
    const std::size_t i = std::min(static_cast<std::size_t>(f), path.size() - 2);
    const float t = f - static_cast<float>(i);
    if (direction != nullptr) *direction = glm::normalize(path[i + 1].at - path[i].at);
    return {glm::mix(path[i].at, path[i + 1].at, t), glm::mix(path[i].radius, path[i + 1].radius, t)};
}

// A branch along a path: rings of `sides` corners, flat at the start and pointed at the end.
void add_branch(Mesh& mesh, const std::vector<Node>& path, int sides) {
    const auto base = static_cast<std::uint32_t>(mesh.positions.size());
    const auto n = static_cast<std::uint32_t>(sides);
    const std::size_t rings = path.size() - 1;
    glm::vec3 u{0.0f};
    for (std::size_t k = 0; k < rings; ++k) {
        const glm::vec3 t = glm::normalize(path[k + 1].at - path[k == 0 ? 0 : k - 1].at);
        // Carried along from ring to ring, so the branch does not twist.
        const glm::vec3 carried = u - t * glm::dot(u, t);
        u = glm::length(carried) > 1e-3f ? glm::normalize(carried) : square_to(t);
        const glm::vec3 v = glm::cross(t, u);
        for (std::uint32_t i = 0; i < n; ++i) {
            const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(n);
            const glm::vec3 out = u * std::cos(a) + v * std::sin(a);
            mesh.positions.push_back(path[k].at + out * path[k].radius);
            mesh.normals.push_back(out);
        }
    }
    const auto tip = static_cast<std::uint32_t>(mesh.positions.size());
    mesh.positions.push_back(path.back().at);
    mesh.normals.push_back(glm::normalize(path.back().at - path[rings - 1].at));
    const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) { mesh.indices.insert(mesh.indices.end(), {a, b, c}); };
    for (std::uint32_t i = 2; i < n; ++i) add(base, base + i, base + i - 1);
    for (std::uint32_t k = 0; k < rings; ++k) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t a = base + k * n + i, b = base + k * n + (i + 1) % n;
            if (k + 1 == rings) {
                add(a, b, tip);
            } else {
                add(a, b, b + n);
                add(a, b + n, a + n);
            }
        }
    }
}

struct Leaf {
    float length;
    float width;
    float droop = 0.15f;  // how far the tip hangs down, as a share of the length
    float fold = 0.25f;   // how far the sides stand up from the midrib, as a share of the width
};

// A leaf from `at`, growing along `direction` with its face to `up`. Its upper side spans from edge to
// edge and its lower side follows the midrib: a thin closed solid of 8 triangles, or of 4 for a needle.
void add_leaf(Mesh& mesh, const glm::vec3& at, const glm::vec3& direction, const glm::vec3& up, const Leaf& leaf, bool needle = false) {
    const glm::vec3 y = glm::normalize(direction);
    glm::vec3 x = glm::cross(y, up);
    x = glm::dot(x, x) > 1e-4f ? glm::normalize(x) : square_to(y);
    const glm::vec3 z = glm::cross(x, y);
    const auto point = [&](float across, float up_to) {
        const float rise = leaf.fold * leaf.width * std::abs(across) - leaf.droop * leaf.length * up_to * up_to;
        return at + x * (across * leaf.width) + y * (up_to * leaf.length) + z * rise;
    };
    // The outline, counterclockwise seen from above.
    glm::vec3 outline[6];
    std::uint32_t corners = 0;
    if (needle) {
        for (const glm::vec2& p : {glm::vec2(0.0f, 0.0f), glm::vec2(0.5f, 0.35f), glm::vec2(0.0f, 1.0f), glm::vec2(-0.5f, 0.35f)}) {
            outline[corners++] = point(p.x, p.y);
        }
    } else {
        for (const glm::vec2& p : {glm::vec2(0.0f, 0.0f), glm::vec2(0.5f, 0.33f), glm::vec2(0.38f, 0.68f), glm::vec2(0.0f, 1.0f),
                                   glm::vec2(-0.38f, 0.68f), glm::vec2(-0.5f, 0.33f)}) {
            outline[corners++] = point(p.x, p.y);
        }
    }
    // No edge inside the outline is used by both sides, or the solid would not be closed.
    static constexpr std::uint32_t kNeedleTop[] = {0, 1, 3, 3, 1, 2}, kNeedleBottom[] = {0, 2, 1, 0, 3, 2};
    static constexpr std::uint32_t kTop[] = {0, 1, 5, 5, 1, 2, 5, 2, 4, 4, 2, 3}, kBottom[] = {0, 2, 1, 0, 3, 2, 0, 4, 3, 0, 5, 4};
    const std::uint32_t* sides[2] = {needle ? kNeedleTop : kTop, needle ? kNeedleBottom : kBottom};
    const std::uint32_t count = needle ? 6 : 12;
    for (const std::uint32_t* side : sides) {
        const auto base = static_cast<std::uint32_t>(mesh.positions.size());
        glm::vec3 normal{0.0f};
        for (std::uint32_t i = 0; i < count; i += 3) {
            normal += glm::cross(outline[side[i + 1]] - outline[side[i]], outline[side[i + 2]] - outline[side[i]]);
        }
        normal = glm::normalize(normal);
        for (std::uint32_t i = 0; i < corners; ++i) {
            mesh.positions.push_back(outline[i]);
            mesh.normals.push_back(normal);
        }
        for (std::uint32_t i = 0; i < count; ++i) mesh.indices.push_back(base + side[i]);
    }
}

// A curved branch from `from` to `to` that first runs along `start`.
std::vector<Node> curve(const glm::vec3& from, const glm::vec3& start, const glm::vec3& to, float radius, int steps) {
    const glm::vec3 middle = from + glm::normalize(start) * (0.5f * glm::length(to - from));
    std::vector<Node> path;
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        path.push_back({glm::mix(glm::mix(from, middle, t), glm::mix(middle, to, t), t), radius * (1.0f - 0.85f * t)});
    }
    return path;
}

struct Foliage {
    int side_branches;  // on every bough
    int twigs;          // on every side branch
    int leaves;         // on every twig
    float reach;        // of a side branch, in meters
    float twig;         // length
    Leaf leaf;
    float lowest = -1.0f;  // no leaf below this height
};

// A twig with leaves around it, facing the light more or less.
void add_twig(Plant& plant, Random& random, const glm::vec3& at, const glm::vec3& direction, float radius, const Foliage& f) {
    const float length = f.twig * random.range(0.75f, 1.2f);
    if (std::min(at.z, at.z + direction.z * length) < f.lowest + 0.2f * f.leaf.length) return;  // it would lie bare on the ground
    add_branch(plant.wood, {{at, radius}, {at + direction * length, 0.0f}}, 3);
    const glm::vec3 u = square_to(direction), v = glm::cross(direction, u);
    const float turn = random.range(0.0f, glm::two_pi<float>());
    for (int i = 0; i < f.leaves; ++i) {
        const float s = (static_cast<float>(i) + random.range(0.4f, 1.0f)) / static_cast<float>(f.leaves);
        const float a = turn + kGoldenAngle * static_cast<float>(i);
        const glm::vec3 out = u * std::cos(a) + v * std::sin(a);
        // Random numbers are drawn one by one: in one expression each compiler takes them in its own order, and plants differ by machine.
        const float onward = random.range(0.3f, 0.9f), hang = random.range(0.0f, 0.35f);
        const glm::vec3 way = glm::normalize(out + direction * onward - kUp * hang);
        Leaf leaf = f.leaf;
        const float size = random.range(0.7f, 1.15f);
        leaf.length *= size;
        leaf.width *= size;
        const glm::vec3 from = at + direction * (length * s);
        if (std::min(from.z, from.z + way.z * leaf.length) < f.lowest + 0.4f * leaf.length) continue;
        add_leaf(plant.leaves, from, way, kUp + any_direction(random) * 0.7f, leaf);
    }
}

// Side branches along the outer part of a bough, each with its twigs.
void add_foliage(Plant& plant, Random& random, const std::vector<Node>& bough, float first, const Foliage& f) {
    const float turn = random.range(0.0f, glm::two_pi<float>());
    for (int i = 0; i < f.side_branches; ++i) {
        const float s = glm::mix(first, 1.0f, (static_cast<float>(i) + random.range(0.3f, 1.0f)) / static_cast<float>(f.side_branches));
        glm::vec3 forward;
        const Node from = along(bough, s, &forward);
        const glm::vec3 u = square_to(forward), v = glm::cross(forward, u);
        const float a = turn + kGoldenAngle * static_cast<float>(i);
        const glm::vec3 out = u * std::cos(a) + v * std::sin(a);
        const glm::vec3 way = glm::normalize(forward * 0.6f + out * 0.9f + kUp * 0.25f);
        const float reach = f.reach * random.range(0.65f, 1.15f) * (1.15f - 0.4f * s);
        const float radius = std::max(from.radius * 0.6f, 0.0012f);
        const std::vector<Node> branch = curve(from.at, way, from.at + glm::normalize(way + kUp * random.range(-0.25f, 0.35f)) * reach, radius, 3);
        add_branch(plant.wood, branch, 4);
        for (int k = 0; k < f.twigs; ++k) {
            const float t = glm::mix(0.3f, 1.0f, (static_cast<float>(k) + 1.0f) / static_cast<float>(f.twigs));
            glm::vec3 on;
            const Node at = along(branch, t, &on);
            const glm::vec3 turned = glm::normalize(on * (k + 1 == f.twigs ? 1.5f : 0.5f) + any_direction(random) * 0.8f + kUp * 0.15f);
            add_twig(plant, random, at.at, turned, std::max(at.radius * 0.6f, 0.0008f), f);
        }
    }
}

// A trunk from the ground to `top`, a little crooked, and flaring where it meets the ground.
std::vector<Node> crooked_trunk(Random& random, float radius, float top, float crooked) {
    std::vector<Node> path;
    glm::vec3 aside{0.0f};
    constexpr float kHeights[] = {0.0f, 0.05f, 0.18f, 0.34f, 0.5f, 0.66f, 0.82f, 1.0f};
    constexpr float kRadii[] = {1.45f, 1.05f, 0.95f, 0.82f, 0.66f, 0.48f, 0.28f, 0.0f};
    for (int i = 0; i < 8; ++i) {
        if (i > 1) {
            const float bend = random.range(0.0f, glm::two_pi<float>()), much = random.next();
            aside += around(bend) * (crooked * much);
        }
        path.push_back({aside + kUp * (kHeights[i] * top), kRadii[i] * radius});
    }
    return path;
}

// Where a trunk is at a height.
Node trunk_at(const std::vector<Node>& trunk, float z) {
    std::size_t i = 0;
    while (i + 2 < trunk.size() && trunk[i + 1].at.z < z) ++i;
    const float t = std::clamp((z - trunk[i].at.z) / (trunk[i + 1].at.z - trunk[i].at.z), 0.0f, 1.0f);
    return {glm::mix(trunk[i].at, trunk[i + 1].at, t), glm::mix(trunk[i].radius, trunk[i + 1].radius, t)};
}

}  // namespace

Plant grow_broadleaf(std::uint32_t seed) {
    Random random(seed);
    Plant plant;
    const std::vector<Node> trunk = crooked_trunk(random, 0.03f, 0.84f, 0.022f);
    add_branch(plant.wood, trunk, 12);
    const Foliage foliage{7, 5, 12, 0.15f, 0.06f, {0.032f, 0.02f}};
    const int boughs = 14 + static_cast<int>(random.range(0.0f, 2.99f));
    const float turn = random.range(0.0f, glm::two_pi<float>());
    for (int i = 0; i < boughs; ++i) {
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(boughs);
        const Node from = trunk_at(trunk, glm::mix(0.27f, 0.7f, t) + random.range(-0.015f, 0.015f));
        const glm::vec3 side = around(turn + kGoldenAngle * static_cast<float>(i) + random.range(-0.3f, 0.3f));
        // Its end lies on the crown's outline, nearer or farther, so that the outline is uneven.
        const float rise = glm::radians(glm::mix(-14.0f, 68.0f, t) + random.range(-8.0f, 8.0f));
        const float reach = random.range(0.72f, 1.02f);
        const glm::vec3 to = glm::vec3(0.0f, 0.0f, 0.59f) + (side * (std::cos(rise) * 0.32f) + kUp * (std::sin(rise) * 0.3f)) * reach;
        const std::vector<Node> bough = curve(from.at, side + kUp * glm::mix(0.5f, 1.6f, t), to, from.radius * 0.6f, 5);
        add_branch(plant.wood, bough, 7);
        add_foliage(plant, random, bough, 0.35f, foliage);
    }
    // The trunk's own top.
    add_foliage(plant, random, {trunk_at(trunk, 0.66f), trunk_at(trunk, 0.75f), trunk.back()}, 0.2f, foliage);
    return plant;
}

Plant grow_pine(std::uint32_t seed, float bare, float fine) {
    Random random(seed);
    Plant plant;
    const std::vector<Node> trunk = crooked_trunk(random, 0.022f, 0.985f, 0.004f);
    add_branch(plant.wood, trunk, 10);
    const int whorls = std::max(6, static_cast<int>(std::lround(25.0f * (0.925f - bare) / 0.805f)));
    const float wide = 0.25f * std::min(1.0f, 1.12f - bare);  // an old tree in a wood is narrower for its height
    const Leaf needle{0.029f * fine, 0.0075f * fine, 0.1f, 0.35f};
    // A twig with needles to both sides and on top.
    const auto needles = [&](const glm::vec3& from, const glm::vec3& way, float length, float spacing) {
        const glm::vec3 side = glm::normalize(glm::cross(way, kUp));
        const glm::vec3 above = glm::cross(side, way);
        const int count = std::max(3, static_cast<int>(length / spacing));
        for (int i = 0; i <= count; ++i) {
            const float s = static_cast<float>(i) / static_cast<float>(count);
            const float a = glm::radians(i % 3 == 2 ? random.range(60.0f, 120.0f) : random.range(-25.0f, 35.0f));
            const glm::vec3 out = side * (i % 3 == 1 ? -std::cos(a) : std::cos(a)) + above * std::sin(a);
            Leaf leaf = needle;
            leaf.length *= random.range(0.75f, 1.15f) * (1.0f - 0.3f * s) * std::min(1.0f, 0.55f + 4.0f * (1.0f - from.z));
            const float onward = random.range(0.6f, 1.0f);
            add_leaf(plant.leaves, from + way * (length * s), out * 0.8f + way * onward, above + any_direction(random) * 0.4f, leaf, true);
        }
    };
    if (bare > 0.2f) {  // what is left of the lowest branches
        const int stubs = 4 + static_cast<int>(random.range(0.0f, 3.99f));
        for (int i = 0; i < stubs; ++i) {
            const float z = bare * random.range(0.45f, 0.98f), length = random.range(0.012f, 0.05f), hang = random.range(-0.35f, 0.15f);
            const Node from = trunk_at(trunk, z);
            const glm::vec3 out = around(random.range(0.0f, glm::two_pi<float>()));
            const glm::vec3 to = from.at + (out + kUp * hang) * (from.radius + length);
            add_branch(plant.wood, curve(from.at, out, to, from.radius * 0.16f, 3), 5);
        }
    }
    for (int w = 0; w < whorls; ++w) {
        const float t = static_cast<float>(w) / static_cast<float>(whorls - 1);
        const float z = glm::mix(bare, 0.925f, std::pow(t, 0.92f));
        const int branches = t > 0.7f ? 4 : 5;
        const float turn = random.range(0.0f, glm::two_pi<float>());
        for (int b = 0; b < branches; ++b) {
            const float length = (wide * std::pow(1.0f - t, 0.85f) + 0.02f) * random.range(0.68f, 1.12f);
            const glm::vec3 out = around(turn + glm::two_pi<float>() * (static_cast<float>(b) + random.range(-0.25f, 0.25f)) / static_cast<float>(branches));
            const Node from = trunk_at(trunk, z + random.range(-0.012f, 0.012f));
            // Low branches hang and lift their ends; high ones point up.
            const float pitch = std::tan(glm::radians(glm::mix(-8.0f, 48.0f, t * t) + random.range(-5.0f, 5.0f)));
            std::vector<Node> path;
            for (int i = 0; i <= 5; ++i) {
                const float s = static_cast<float>(i) / 5.0f;
                const float rise = pitch * s - (1.0f - t) * (0.42f * s * s - 0.26f * s * s * s);
                path.push_back({from.at + (out * s + kUp * rise) * length, std::max(from.radius * 0.35f, 0.0015f) * (1.0f - s)});
            }
            add_branch(plant.wood, path, 5);
            const int pairs = std::max(2, static_cast<int>(length / (0.021f * std::sqrt(fine))));
            for (int i = 0; i < pairs; ++i) {
                const float s = glm::mix(0.14f, 0.96f, (static_cast<float>(i) + random.range(0.2f, 0.8f)) / static_cast<float>(pairs));
                glm::vec3 forward;
                const glm::vec3 at = along(path, s, &forward).at;
                const glm::vec3 side = glm::normalize(glm::cross(forward, kUp));
                for (const float sign : {-1.0f, 1.0f}) {
                    const float spread = random.range(0.6f, 0.95f), hang = random.range(0.0f, 0.22f);
                    const glm::vec3 way = glm::normalize(forward * 0.75f + side * (sign * spread) - kUp * hang);
                    const float reach = (0.42f * length * (1.0f - s) + 0.018f) * random.range(0.75f, 1.15f);
                    // As green as its needles: bark on every twig would color the whole tree.
                    add_branch(plant.leaves, {{at, 0.0011f}, {at + way * reach, 0.0f}}, 3);
                    needles(at, way, reach, 0.0064f * fine);
                }
            }
            glm::vec3 forward;
            const glm::vec3 end = along(path, 0.8f, &forward).at;
            needles(end, forward, length * 0.2f, 0.005f * fine);
        }
    }
    // The leading shoot, its needles shorter and steeper toward the tip.
    for (int i = 0; i < 60; ++i) {
        const float s = static_cast<float>(i) / 59.0f;
        const glm::vec3 out = around(kGoldenAngle * static_cast<float>(i));
        Leaf leaf = needle;
        leaf.length *= 0.95f - 0.45f * s;
        add_leaf(plant.leaves, trunk_at(trunk, glm::mix(0.88f, 0.985f, s)).at, out * (1.0f - 0.75f * s) + kUp * (0.5f + s), out, leaf, true);
    }
    return plant;
}

Plant grow_bush(std::uint32_t seed) {
    Random random(seed);
    Plant plant;
    const Foliage foliage{6, 4, 8, 0.15f, 0.065f, {0.046f, 0.029f}, 0.0f};
    constexpr int kStems = 34;
    const float turn = random.range(0.0f, glm::two_pi<float>());
    for (int i = 0; i < kStems; ++i) {
        // Spread evenly over a dome, from nearly level to straight up.
        const float up = glm::mix(0.0f, 0.98f, (static_cast<float>(i) + 0.5f) / kStems);
        const glm::vec3 side = around(turn + kGoldenAngle * static_cast<float>(i));
        const float reach = random.range(0.88f, 1.0f);
        const glm::vec3 to = (side * (std::sqrt(1.0f - up * up) * 0.42f) + kUp * (up * 0.62f + 0.06f)) * reach;
        const std::vector<Node> stem = curve(side * random.range(0.03f, 0.16f), side * glm::mix(1.6f, 0.2f, up) + kUp, to, 0.008f, 4);
        add_branch(plant.wood, stem, 5);
        add_foliage(plant, random, stem, 0.08f, foliage);
    }
    // Stems start on the ground, not a corner of them below it.
    for (glm::vec3& p : plant.wood.positions) p.z = std::max(p.z, 0.0f);
    return plant;
}

Plant grow_houseplant(std::uint32_t seed, float soil, float radius) {
    Random random(seed);
    Plant plant;
    const Leaf large{0.15f, 0.078f, 0.45f, 0.35f};
    // Leaves on short stalks around a stem, larger low down, reaching out and hanging over.
    const auto leaves = [&](const std::vector<Node>& stem, float first, int count) {
        const float turn = random.range(0.0f, glm::two_pi<float>());
        for (int i = 0; i < count; ++i) {
            const float s = glm::mix(first, 1.0f, (static_cast<float>(i) + 0.5f) / static_cast<float>(count));
            glm::vec3 forward;
            const Node from = along(stem, s, &forward);
            const glm::vec3 out = around(turn + kGoldenAngle * static_cast<float>(i));
            const float onward = glm::mix(0.5f, 1.6f, s) + random.range(-0.35f, 0.35f);
            const glm::vec3 way = glm::normalize(out + forward * onward + any_direction(random) * 0.3f);
            const glm::vec3 at = from.at + way * 0.03f;
            add_branch(plant.wood, {{from.at, 0.0022f}, {at + way * 0.01f, 0.0f}}, 3);
            Leaf leaf = large;
            const float size = random.range(0.75f, 1.1f) * (1.1f - 0.35f * s);
            leaf.length *= size;
            leaf.width *= size;
            leaf.droop *= random.range(0.4f, 1.6f);
            add_leaf(plant.leaves, at, way, kUp + out * 0.2f + any_direction(random) * 0.5f, leaf);
        }
    };
    constexpr int kStems = 7;
    const float turn = random.range(0.0f, glm::two_pi<float>());
    for (int i = 0; i < kStems; ++i) {
        const glm::vec3 side = around(turn + kGoldenAngle * static_cast<float>(i));
        const float tall = i == 0 ? 1.0f : random.range(0.4f, 0.92f);
        const glm::vec3 from = side * (radius * (i == 0 ? 0.1f : random.range(0.25f, 0.6f))) + kUp * soil;
        const glm::vec3 to = side * ((1.05f - tall) * random.range(0.35f, 0.5f) + 0.02f) + kUp * glm::mix(soil, 0.93f, tall);
        const std::vector<Node> stem = curve(from, side * 0.15f + kUp, to, 0.0075f, 6);
        add_branch(plant.wood, stem, 6);
        leaves(stem, 0.14f, 15);
        for (int k = 0; k < 2; ++k) {
            glm::vec3 forward;
            const Node fork = along(stem, random.range(0.35f, 0.65f), &forward);
            const glm::vec3 out = around(random.range(0.0f, glm::two_pi<float>()));
            const std::vector<Node> shoot = curve(fork.at, out + forward, fork.at + glm::normalize(out * 0.8f + kUp) * random.range(0.13f, 0.22f), fork.radius * 0.7f, 4);
            add_branch(plant.wood, shoot, 5);
            leaves(shoot, 0.35f, 7);
        }
    }
    return plant;
}

}  // namespace shapeword::ops
