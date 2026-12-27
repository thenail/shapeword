#include "shapeword/ops/generators.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "furniture.hpp"
#include "generator_parts.hpp"
#include "plants.hpp"
#include "random.hpp"
#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/subdivide.hpp"

namespace shapeword::ops {
using namespace parts;
namespace {

float hash01(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    std::uint32_t h = a * 0x8da6b343u ^ b * 0xd8163841u ^ c * 0xcb1ab31fu;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

// A unit sphere made from a subdivided cube: evenly spread vertices, no poles, so noise shapes it evenly.
Mesh ball(int levels) {
    Mesh mesh = subdivide(make_cube(2.0f), levels);
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        mesh.positions[i] = glm::normalize(mesh.positions[i]);
        if (i < mesh.normals.size()) mesh.normals[i] = mesh.positions[i];
    }
    return mesh;
}

// Flattens everything below `z` onto that plane: a flat bottom to stand on.
void flatten_below(Mesh& mesh, float z) {
    for (glm::vec3& p : mesh.positions) p.z = std::max(p.z, z);
    recompute_normals(mesh);
}

void scale_all(Generated& generated, float factor) {
    for (GeneratedPart& part : generated.parts) part.mesh = scaled(part.mesh, glm::vec3(factor));
    for (GeneratedLight& light : generated.lights) light.position *= factor;
}

float top_of(const Generated& generated) {
    float top = 0.0f;
    for (const GeneratedPart& part : generated.parts) {
        const Bounds b = part.mesh.bounds();
        if (!b.empty) top = std::max(top, b.max.z);
    }
    return top;
}

// ---------------------------------------------------------------------------------------------- trees

// A lathed trunk flaring at the ground, from z = 0 up to `top`.
Mesh trunk(float radius, float top, int segments) {
    return make_lathe({{0.0f, 0.0f}, {radius * 1.35f, 0.0f}, {radius, top * 0.1f}, {radius * 0.6f, top}, {0.0f, top}}, segments);
}

// A lumpy ball for the crown of a low-poly tree: `radius` across, squashed by `squash` in z, around `center`.
Mesh crown(float radius, float squash, const glm::vec3& center, Random& random, std::uint32_t seed) {
    Mesh mesh = ball(1);
    // Drawn one by one: in one call each compiler takes them in its own order, and trees differ by machine.
    const float deep = random.range(0.9f, 1.1f);
    const float wide = random.range(0.9f, 1.1f);
    mesh = scaled(mesh, glm::vec3(radius * wide, radius * deep, radius * squash));
    mesh = displace(mesh, radius * 0.2f, radius * 0.8f, seed);
    return moved(mesh, center);
}

// Leaves or needles. Twigs are `color` or lighter: leaves shade each other, so a crown looks darker than
// the leaves it is made of. Some light passes through them, or a crown with the sun behind it turns black;
// how far it spreads inside goes with their size, or they would lose their green.
Material foliage(const glm::vec3& color, float height) {
    Material m = matte(color, 0.6f);
    m.pattern = Pattern::Noise;
    m.pattern_color = glm::min(color * 1.7f, glm::vec3(1.0f));
    m.pattern_scale = 0.09f * height;
    m.subsurface = 0.6f;
    m.subsurface_radius = 0.0011f * height;
    return m;
}

}  // namespace

Generated make_tree(const TreeOptions& options) {
    require(options.height > 0.05f && options.height <= 100.0f, "'height' must be between 0.05 and 100 meters");
    const bool low_poly = options.style == TreeStyle::LowPoly;
    Random random(options.seed);
    const float H = 1.0f;  // built 1 m tall, scaled to the height at the end
    const glm::vec3 bark = options.trunk_color.value_or(srgb(0x5b4331));

    Generated g;
    GeneratedPart wood_part{"", "tree", {}, low_poly ? matte(bark, 0.9f) : mottled(bark, 0.9f, 0.6f, 0.3f, 0.002f)};
    GeneratedPart leaves{" crown", "tree crown", {}, {}};

    switch (options.style) {
        case TreeStyle::Round: {
            Plant plant = grow_broadleaf(options.seed);
            wood_part.mesh = std::move(plant.wood);
            leaves.mesh = std::move(plant.leaves);
            leaves.material = foliage(options.leaf_color.value_or(srgb(0x5a8a3a)), options.height);
            break;
        }
        case TreeStyle::LowPoly: {
            const glm::vec3 green = options.leaf_color.value_or(srgb(0x5a9a3a));
            leaves.material = matte(green, 0.85f);
            wood_part.mesh = trunk(0.045f * H, 0.62f * H, 6);
            // A few boughs from the trunk up into the crown, so the trunk does not just stop in the
            // leaves and gaps between them show wood, as on a real tree.
            const int boughs = 3 + static_cast<int>(random.range(0.0f, 2.99f));
            const float turn0 = random.range(0.0f, glm::two_pi<float>());
            for (int i = 0; i < boughs; ++i) {
                const float turn = turn0 + glm::two_pi<float>() * (static_cast<float>(i) + random.range(-0.2f, 0.2f)) / static_cast<float>(boughs);
                const float tilt = glm::radians(random.range(35.0f, 55.0f));
                const float from = H * random.range(0.38f, 0.5f);
                const Mesh bough = trunk(0.022f * H, 0.3f * H * random.range(0.8f, 1.1f), 5);
                const glm::mat4 place = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, from}) *
                                        glm::rotate(glm::mat4(1.0f), turn, glm::vec3(0, 0, 1)) *
                                        glm::rotate(glm::mat4(1.0f), tilt, glm::vec3(0, 1, 0));
                append(wood_part.mesh, transformed(bough, place));
            }
            leaves.mesh = crown(0.3f * H, 0.85f, {0.0f, 0.0f, 0.66f * H}, random, options.seed);
            break;
        }
        case TreeStyle::Pine: {
            // Trees from 5 m on lose their lowest branches, and their needles do not grow with them.
            const float old = std::clamp((options.height - 5.0f) / 7.0f, 0.0f, 1.0f);
            const float bare = options.bare_trunk.value_or(0.12f + 0.24f * old);
            require(bare >= 0.0f && bare <= 0.8f, "'bare_trunk' must be between 0 and 0.8");
            const float fine = std::clamp(6.0f / options.height, 0.5f, 1.0f);
            Plant plant = grow_pine(options.seed, std::max(bare, 0.02f), fine);
            wood_part.mesh = std::move(plant.wood);
            leaves.mesh = std::move(plant.leaves);
            leaves.material = foliage(options.leaf_color.value_or(srgb(0x3d6b3c)), options.height);
            leaves.material.subsurface_radius *= 0.4f * fine;  // needles are narrower than leaves
            break;
        }
        case TreeStyle::Bush: {
            // One object: its thin stems are as green as its leaves.
            Plant plant = grow_bush(options.seed);
            wood_part.kind = "bush";
            wood_part.mesh = std::move(plant.wood);
            append(wood_part.mesh, plant.leaves);
            wood_part.material = foliage(options.leaf_color.value_or(srgb(0x55883d)), options.height);
            break;
        }
        case TreeStyle::Houseplant: {
            // A pot with soil in it; the stems and leaves hang from the pot.
            constexpr float kSoil = 0.205f, kInside = 0.106f;
            GeneratedPart pot{"", "houseplant", {}, matte(options.pot_color.value_or(srgb(0xb5623f)), 0.8f)};
            pot.mesh = make_lathe({{0.0f, 0.0f}, {0.092f, 0.0f}, {0.122f, 0.205f}, {0.13f, 0.207f}, {0.133f, 0.24f},
                                   {0.119f, 0.24f}, {kInside, kSoil - 0.01f}, {0.0f, kSoil - 0.01f}}, 48);
            GeneratedPart soil{" soil", "soil", post(kInside + 0.002f, 0.012f, {0.0f, 0.0f, kSoil - 0.012f}, 32),
                               mottled(srgb(0x3a2a1e), 0.95f, 0.5f, 0.02f * options.height, 0.002f)};
            Plant plant = grow_houseplant(options.seed, kSoil - 0.004f, kInside);
            wood_part = {" stems", "stems", std::move(plant.wood), mottled(options.trunk_color.value_or(srgb(0x6b7a45)), 0.7f, 0.7f, 0.1f, 0.0f)};
            leaves.kind = "leaves";
            leaves.mesh = std::move(plant.leaves);
            leaves.material = foliage(options.leaf_color.value_or(srgb(0x3f7a38)), options.height);
            leaves.material.roughness = 0.4f;
            g.parts.push_back(std::move(pot));
            g.parts.push_back(std::move(soil));
            break;
        }
    }
    if (low_poly) {
        wood_part.material.flat_shading = true;
        leaves.material.flat_shading = true;
    }
    g.parts.push_back(std::move(wood_part));
    if (!leaves.mesh.positions.empty()) g.parts.push_back(std::move(leaves));
    scale_all(g, options.height / top_of(g));
    return g;
}

namespace {

// A rock as it lies in the ground: flat faces that meet in worn edges, where pieces broke off, finer chips and
// ledges on them, and the widest part at the ground, so that it seems to go on below.
Generated broken_rock(const RockOptions& options, Random& random) {
    Mesh mesh = ball(5);
    const float high = random.range(0.62f, 0.95f);  // one by one, as for crowns
    const float deep = random.range(0.62f, 0.9f);
    struct Face {
        glm::vec3 normal;
        float at;
    };
    std::vector<Face> faces;
    const auto add_faces = [&](int count, float nearest, float farthest) {
        const float turn = random.range(0.0f, glm::two_pi<float>());
        for (int i = 0; i < count; ++i) {
            // Spread over the sphere, then moved at random: no two edges run alike.
            const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
            const float around = turn + 2.3999632f * static_cast<float>(i) + random.range(-0.45f, 0.45f);
            const float up = std::clamp(z + random.range(-0.22f, 0.22f), -1.0f, 1.0f), across = std::sqrt(1.0f - up * up);
            faces.push_back({{std::cos(around) * across, std::sin(around) * across, up}, random.range(nearest, farthest)});
        }
    };
    add_faces(11, 0.62f, 0.92f);  // the block it was
    add_faces(16, 0.84f, 1.02f);  // corners knocked off
    const float worn = random.range(0.012f, 0.03f);
    for (glm::vec3& p : mesh.positions) {
        // How far out the faces let this direction go; near an edge both have a say, which rounds it a little.
        float reach = 1.05f;
        for (const Face& f : faces) {
            const float facing = glm::dot(p, f.normal);
            if (facing < 0.05f) continue;
            const float d = f.at / facing, h = std::max(worn - std::abs(reach - d), 0.0f) / worn;
            reach = std::min(reach, d) - 0.25f * h * h * worn;
        }
        p *= reach;
        p = {0.5f * p.x, 0.5f * p.y * deep, 0.5f * p.z * high};
    }
    mesh = transformed(mesh, glm::rotate(glm::mat4(1.0f), glm::radians(random.range(-14.0f, 14.0f)), glm::vec3(1, 0, 0)));
    mesh = transformed(mesh, glm::rotate(glm::mat4(1.0f), random.range(0.0f, glm::two_pi<float>()), glm::vec3(0, 0, 1)));
    recompute_normals(mesh);
    mesh = displace(mesh, 0.035f, 0.35f, options.seed);
    mesh = displace(mesh, 0.018f, 0.085f, options.seed + 3u);
    mesh = displace(mesh, 0.007f, 0.03f, options.seed + 7u);
    // The lower half, nearly, lies in the ground.
    Bounds b = mesh.bounds();
    flatten_below(mesh, b.min.z + random.range(0.4f, 0.5f) * (b.max.z - b.min.z));
    b = mesh.bounds();
    mesh = moved(mesh, {-(b.min.x + b.max.x) * 0.5f, -(b.min.y + b.max.y) * 0.5f, -b.min.z});
    mesh = scaled(mesh, glm::vec3(options.size / std::max(b.max.x - b.min.x, b.max.y - b.min.y)));
    Generated g;
    g.parts.push_back({"", "rock", std::move(mesh), mottled(options.color.value_or(srgb(0x8c8780)), 0.9f, 0.55f, 0.22f * options.size, 0.006f * options.size)});
    return g;
}

}  // namespace

Generated make_rock(const RockOptions& options) {
    require(options.size > 0.01f && options.size <= 100.0f, "'size' must be between 0.01 and 100 meters");
    Random random(options.seed);
    const float S = 1.0f;
    if (!options.faceted) return broken_rock(options, random);
    Mesh mesh = ball(1);
    const float high = random.range(0.45f, 0.7f);  // one by one, as for crowns
    const float deep = random.range(0.65f, 0.9f);
    mesh = scaled(mesh, glm::vec3(0.5f * S, 0.5f * S * deep, 0.5f * S * high));
    mesh = transformed(mesh, glm::rotate(glm::mat4(1.0f), random.range(0.0f, glm::two_pi<float>()), glm::vec3(0, 0, 1)));
    mesh = displace(mesh, 0.12f * S, 0.6f * S, options.seed);
    // Two or three split faces, as where a rock broke off: flat planes across its sides at random
    // turns, cut a little into it.
    {
        const Bounds whole = mesh.bounds();
        const glm::vec3 middle = whole.center(), half = 0.5f * whole.size();
        const int cuts = 2 + static_cast<int>(random.range(0.0f, 1.99f));
        for (int i = 0; i < cuts; ++i) {
            const float turn = random.range(0.0f, glm::two_pi<float>());
            const float rise = random.range(-0.3f, 0.6f);
            const glm::vec3 n = glm::normalize(glm::vec3(std::cos(turn), std::sin(turn), rise));
            const float reach = std::abs(n.x) * half.x + std::abs(n.y) * half.y + std::abs(n.z) * half.z;
            const float at = reach * random.range(0.72f, 0.85f);
            for (glm::vec3& p : mesh.positions) {
                const float d = glm::dot(p - middle, n) - at;
                if (d > 0.0f) p -= n * d;
            }
        }
        recompute_normals(mesh);
    }
    // Sink the bottom sixth into a flat base, then stand it on the origin.
    Bounds b = mesh.bounds();
    const float cut = b.min.z + 0.15f * (b.max.z - b.min.z);
    flatten_below(mesh, cut);
    b = mesh.bounds();
    mesh = moved(mesh, {-(b.min.x + b.max.x) * 0.5f, -(b.min.y + b.max.y) * 0.5f, -b.min.z});
    const float longest = std::max(b.max.x - b.min.x, b.max.y - b.min.y);
    mesh = scaled(mesh, glm::vec3(options.size / longest));

    const glm::vec3 color = options.color.value_or(srgb(0x8c8780));
    Material material = mottled(color, 0.85f, 0.65f, 0.4f * options.size, 0.004f * options.size);
    material.flat_shading = true;
    Generated g;
    g.parts.push_back({"", "rock", std::move(mesh), material});
    return g;
}

Generated make_simple_furniture(const FurnitureOptions& options) {
    const glm::vec3 d = options.dimensions.value_or(default_dimensions(options.kind));
    const float W = d.x, D = d.y, H = d.z;
    Generated g;
    Mesh m;
    switch (options.kind) {
        case FurnitureKind::Table: {
            const float top = std::min(0.04f, 0.06f * H), leg = std::clamp(0.06f * std::min(W, D), 0.03f, 0.08f), inset = 0.05f;
            append(m, block({W, D, top}, {0, 0, H - top}, 0.006f));
            const float lx = W * 0.5f - inset - leg * 0.5f, ly = D * 0.5f - inset - leg * 0.5f;
            for (const float sx : {-1.0f, 1.0f}) {
                for (const float sy : {-1.0f, 1.0f}) append(m, block({leg, leg, H - top}, {sx * lx, sy * ly, 0}, 0.004f));
            }
            // Aprons joining the legs under the top.
            const float apron = std::min(0.08f, 0.15f * H);
            for (const float s : {-1.0f, 1.0f}) {
                append(m, block({2.0f * lx - leg, 0.02f, apron}, {0, s * ly, H - top - apron}));
                append(m, block({0.02f, 2.0f * ly - leg, apron}, {s * lx, 0, H - top - apron}));
            }
            g.parts.push_back({"", "table", std::move(m), wood(options.color)});
            break;
        }
        case FurnitureKind::Chair: {
            const float seat = 0.5f * H, leg = 0.035f, thick = 0.04f;
            append(m, block({W, D, thick}, {0, 0, seat - thick}, 0.008f));
            const float lx = W * 0.5f - leg * 0.5f - 0.01f, ly = D * 0.5f - leg * 0.5f - 0.01f;
            for (const float sx : {-1.0f, 1.0f}) {
                append(m, block({leg, leg, seat - thick}, {sx * lx, -ly, 0}, 0.004f));
                append(m, block({leg, leg, H}, {sx * lx, ly, 0}, 0.004f));  // the back legs carry the backrest
            }
            const float rail = std::min(0.07f, 0.15f * (H - seat));
            for (const float z : {H - rail - 0.01f, H - 2.6f * rail - 0.01f}) append(m, block({2.0f * lx - leg, 0.02f, rail}, {0, ly, z}, 0.005f));
            g.parts.push_back({"", "chair", std::move(m), wood(options.color)});
            break;
        }
        case FurnitureKind::Stool: {
            const float r = 0.5f * std::min(W, D), thick = 0.035f;
            append(m, post(r, thick, {0, 0, H - thick}, 32));
            const float at = 0.68f * r;
            for (int i = 0; i < 4; ++i) {
                const float a = glm::quarter_pi<float>() + i * glm::half_pi<float>();
                append(m, post(0.014f, H - thick, {at * std::cos(a), at * std::sin(a), 0}, 12));
            }
            append(m, moved(make_torus(at, 0.008f, 32, 8), {0, 0, 0.3f * H}));
            g.parts.push_back({"", "stool", std::move(m), wood(options.color)});
            break;
        }
        case FurnitureKind::Bench: {
            const float thick = 0.05f, leg = 0.05f, lx = W * 0.5f - 0.12f;
            append(m, block({W, D, thick}, {0, 0, H - thick}, 0.01f));
            for (const float s : {-1.0f, 1.0f}) append(m, block({leg, D * 0.9f, H - thick}, {s * lx, 0, 0}, 0.006f));
            append(m, block({2.0f * lx - leg, 0.04f, 0.05f}, {0, 0, 0.35f * H}, 0.006f));
            g.parts.push_back({"", "bench", std::move(m), wood(options.color)});
            break;
        }
        case FurnitureKind::Bookcase: {
            const float t = 0.02f, plinth = 0.06f, inner = W - 2 * t - 0.002f;  // boards clear the sides by 1 mm
            for (const float s : {-1.0f, 1.0f}) append(m, block({t, D, H}, {s * (W - t) * 0.5f, 0, 0}, 0.003f));
            append(m, block({inner, D - 0.009f, t}, {0, -0.0045f, H - t}));  // stopping 1 mm before the back panel
            append(m, block({inner, D - 0.009f, t}, {0, -0.0045f, plinth}));
            append(m, block({inner, t, plinth}, {0, -D * 0.5f + t * 0.5f + 0.01f, 0}));
            append(m, block({inner, 0.008f, H - plinth}, {0, D * 0.5f - 0.004f, plinth}));
            const float low = plinth + t, high = H - t;
            const int shelves = std::max(1, static_cast<int>(std::lround((high - low) / 0.34f)) - 1);
            for (int k = 1; k <= shelves; ++k) {
                const float z = low + (high - low) * k / (shelves + 1);
                append(m, block({inner, D - 0.012f, t}, {0, -0.006f, z - t * 0.5f}));
            }
            g.parts.push_back({"", "bookcase", std::move(m), wood(options.color)});
            break;
        }
        case FurnitureKind::Sofa:
        case FurnitureKind::Armchair: {
            const bool single = options.kind == FurnitureKind::Armchair;
            const glm::vec3 cloth = options.color.value_or(srgb(0x6e7f8c));
            const float legs = 0.08f, base_top = std::max(legs + 0.1f, 0.42f * H), arm = std::min(0.2f, 0.12f * W);
            const float back = std::min(0.2f, 0.25f * D);
            append(m, block({W, D, base_top - legs}, {0, 0, legs}, 0.03f));
            for (const float s : {-1.0f, 1.0f}) append(m, block({arm, D, 0.76f * H - legs}, {s * (W - arm) * 0.5f, 0, legs}, 0.06f));
            append(m, block({W - 2 * arm + 0.04f, back, H - legs}, {0, (D - back) * 0.5f, legs}, 0.06f));
            g.parts.push_back({"", single ? "armchair" : "sofa", std::move(m), fabric(cloth)});

            Mesh feet;
            for (const float sx : {-1.0f, 1.0f}) {
                for (const float sy : {-1.0f, 1.0f}) append(feet, post(0.025f, legs, {sx * (W * 0.5f - 0.08f), sy * (D * 0.5f - 0.08f), 0}, 12));
            }
            g.parts.push_back({" legs", single ? "armchair legs" : "sofa legs", std::move(feet), wood(std::nullopt)});

            Mesh cushions;
            const int n = single || W < 1.2f ? 1 : W >= 1.7f ? 3 : 2;
            const float inner = W - 2 * arm, cw = inner / n - 0.01f, seat_depth = D - back - 0.02f;
            const float seat_h = std::min(0.15f, 0.18f * H), back_h = std::min(0.45f, H - base_top - seat_h - 0.02f);
            for (int i = 0; i < n; ++i) {
                const float x = -inner * 0.5f + inner * (i + 0.5f) / n;
                append(cushions, block({cw, seat_depth, seat_h}, {x, -D * 0.5f + seat_depth * 0.5f + 0.01f, base_top}, 0.05f));
                if (back_h > 0.1f) {
                    append(cushions, block({cw, 0.16f, back_h}, {x, D * 0.5f - back - 0.08f, base_top + seat_h}, 0.05f));
                }
            }
            g.parts.push_back({" cushions", single ? "armchair cushions" : "sofa cushions", std::move(cushions), fabric(options.accent_color.value_or(cloth))});
            break;
        }
        case FurnitureKind::Crate: {
            // An open crate of slats with gaps between them, around a floor raised a little inside.
            const float t = 0.012f, gap = 0.012f;
            const int rows = H < 0.3f ? 2 : 3;
            const float slat = (H - gap * (rows - 1)) / rows;
            for (int i = 0; i < rows; ++i) {
                const float z = i * (slat + gap);
                for (const float s : {-1.0f, 1.0f}) {
                    append(m, block({W, t, slat}, {0, s * (D - t) * 0.5f, z}, 0.002f));
                    append(m, block({t, D - 2 * t - 0.002f, slat}, {s * (W - t) * 0.5f, 0, z}, 0.002f));
                }
            }
            append(m, block({W - 2 * t - 0.002f, D - 2 * t - 0.002f, t}, {0, 0, 0.004f}));
            Material crate_wood = wood(options.color.value_or(srgb(0xd6b88a)));
            crate_wood.pattern_scale = 0.4f;
            g.parts.push_back({"", "crate", std::move(m), crate_wood});
            break;
        }
        case FurnitureKind::TableLamp:
        case FurnitureKind::FloorLamp: {
            const bool floor = options.kind == FurnitureKind::FloorLamp;
            const float r = 0.5f * std::min(W, D);
            float shade_bottom = 0.0f, shade_top = H, light_z = 0.0f;
            Material base;
            if (floor) {
                base = metal(options.color);
                append(m, post(0.8f * r, 0.025f, {0, 0, 0}, 32));
                shade_bottom = 0.78f * H;
                light_z = shade_bottom + 0.4f * (H - shade_bottom);
                append(m, post(0.012f, light_z - 0.06f, {0, 0, 0}, 12));
            } else {
                base = matte(options.color.value_or(srgb(0xc8c0b0)), 0.35f);
                const float bh = 0.56f * H;
                append(m, make_lathe({{0, 0}, {0.4f * r, 0}, {0.57f * r, 0.16f * H}, {0.47f * r, 0.4f * H}, {0.17f * r, bh}, {0, bh}}, 32));
                shade_bottom = 0.54f * H;
                light_z = shade_bottom + 0.4f * (H - shade_bottom);
                append(m, post(0.008f, light_z - 0.04f - bh, {0, 0, bh}, 12));
            }
            g.parts.push_back({"", floor ? "floor lamp" : "table lamp", std::move(m), base});

            // An open shade, wide at the bottom, with real walls.
            Mesh shade = make_lathe({{r, shade_bottom}, {0.66f * r, shade_top}}, 40);
            shade = solidify(shade, 0.004f);
            const glm::vec3 linen = srgb(0xf0e6d2), cloth = options.accent_color.value_or(linen);
            Material shade_material = matte(cloth, 0.9f);
            if (options.light) {
                // The bulb's light seen through the cloth: warm in the usual linen, tinted by a cloth of another color.
                shade_material.emission = glm::min(srgb(0xffc27a) * cloth / linen, glm::vec3(1.0f));
                shade_material.emission_strength = 2.5f;
            }
            g.parts.push_back({" shade", "lamp shade", std::move(shade), shade_material});
            if (options.light) g.lights.push_back({" light", {0.0f, 0.0f, light_z}, floor ? 140.0f : 60.0f, srgb(0xffb868)});
            break;
        }
        default: break;  // made in furniture.cpp only
    }
    return g;
}

Generated make_backdrop(const BackdropOptions& options) {
    const float W = options.width, D = options.depth, H = options.height, R = options.radius;
    require(W > 0.1f && W <= 200.0f && D > 0.1f && D <= 200.0f && H > 0.1f && H <= 200.0f,
            "'width', 'depth' and 'height' must be between 0.1 and 200 meters");
    require(R > 0.0f && R < D && R < H, "'radius' must be greater than 0 and smaller than 'depth' and 'height'");
    // The profile across Y: floor from the front, a quarter circle, the wall up at the back.
    std::vector<glm::vec2> points;  // (y, z)
    std::vector<glm::vec2> normals;
    const float y0 = -0.5f * D, y1 = 0.5f * D - R;
    points.push_back({y0, 0.0f});
    normals.push_back({0.0f, 1.0f});
    constexpr int kArc = 16;
    for (int i = 0; i <= kArc; ++i) {
        const float a = -glm::half_pi<float>() + glm::half_pi<float>() * i / kArc;
        points.push_back({y1 + R * std::cos(a), R + R * std::sin(a)});
        normals.push_back({-std::cos(a), -std::sin(a)});
    }
    points.push_back({0.5f * D, H});
    normals.push_back({-1.0f, 0.0f});

    Mesh sheet;
    for (std::size_t i = 0; i < points.size(); ++i) {
        for (const float x : {-0.5f * W, 0.5f * W}) {
            sheet.positions.push_back({x, points[i].x, points[i].y});
            sheet.normals.push_back({0.0f, normals[i].x, normals[i].y});
        }
    }
    for (std::uint32_t i = 0; i + 1 < points.size(); ++i) {
        const std::uint32_t l = 2 * i, r = l + 1, nl = l + 2, nr = l + 3;
        sheet.indices.insert(sheet.indices.end(), {l, r, nr, l, nr, nl});
    }
    Mesh mesh = solidify(sheet, std::min(0.02f, 0.05f * R));
    Generated g;
    g.parts.push_back({"", "backdrop", std::move(mesh), matte(options.color.value_or(srgb(0xdcdcdc)), 0.8f)});
    return g;
}

}  // namespace shapeword::ops
