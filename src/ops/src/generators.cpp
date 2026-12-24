#include "shapeword/ops/generators.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/subdivide.hpp"

namespace shapeword::ops {
namespace {

// sRGB 0xRRGGBB to linear RGB.
glm::vec3 srgb(std::uint32_t hex) {
    auto channel = [](std::uint32_t v) {
        const float c = static_cast<float>(v & 0xffu) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return {channel(hex >> 16), channel(hex >> 8), channel(hex)};
}

// Small deterministic random numbers (splitmix64).
class Random {
public:
    explicit Random(std::uint64_t seed) : state_(seed * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull) {}
    float next() {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        z ^= z >> 31;
        return static_cast<float>(z >> 40) * (1.0f / 16777216.0f);
    }
    float range(float low, float high) { return low + (high - low) * next(); }

private:
    std::uint64_t state_;
};

float hash01(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    std::uint32_t h = a * 0x8da6b343u ^ b * 0xd8163841u ^ c * 0xcb1ab31fu;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

void require(bool condition, const std::string& message) {
    if (!condition) throw std::invalid_argument(message);
}

Mesh moved(const Mesh& mesh, const glm::vec3& offset) {
    return transformed(mesh, glm::translate(glm::mat4(1.0f), offset));
}

Mesh scaled(const Mesh& mesh, const glm::vec3& factor) {
    return transformed(mesh, glm::scale(glm::mat4(1.0f), factor));
}

// A box from its size and the middle of its bottom face, with edges rounded by up to `bevel`.
Mesh block(const glm::vec3& size, const glm::vec3& bottom_center, float bevel = 0.0f) {
    const float limit = 0.45f * std::min({size.x, size.y, size.z});
    return moved(make_box(size, std::min(bevel, limit), 2), bottom_center + glm::vec3(0.0f, 0.0f, size.z * 0.5f));
}

// A cylinder standing on `bottom_center`.
Mesh post(float radius, float height, const glm::vec3& bottom_center, int segments = 16) {
    return moved(make_cylinder(radius, height, segments), bottom_center + glm::vec3(0.0f, 0.0f, height * 0.5f));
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

Material matte(const glm::vec3& color, float roughness) {
    Material m;
    m.base_color = color;
    m.roughness = roughness;
    return m;
}

// A surface with a soft mottled look (bark, leaves, stone, fabric).
Material mottled(const glm::vec3& color, float roughness, float darker, float scale, float bump) {
    Material m = matte(color, roughness);
    m.pattern = Pattern::Noise;
    m.pattern_color = color * darker;
    m.pattern_scale = scale;
    m.bump = std::min(bump, 0.1f);
    return m;
}

Material wood(const std::optional<glm::vec3>& color) {
    const glm::vec3 c = color.value_or(srgb(0xa0703c));
    Material m = matte(c, 0.55f);
    m.pattern = Pattern::Timber;
    m.pattern_color = c * 0.55f;
    m.pattern_scale = 0.6f;
    m.bump = 0.0008f;
    return m;
}

Material metal(const std::optional<glm::vec3>& color) {
    Material m = matte(color.value_or(srgb(0x2b2b2b)), 0.35f);
    m.metallic = 1.0f;
    return m;
}

Material fabric(const glm::vec3& color) {
    return mottled(color, 0.95f, 0.82f, 0.05f, 0.0006f);
}

// ---------------------------------------------------------------------------------------------- trees

// A lathed trunk flaring at the ground, from z = 0 up to `top`.
Mesh trunk(float radius, float top, int segments) {
    return make_lathe({{0.0f, 0.0f}, {radius * 1.35f, 0.0f}, {radius, top * 0.1f}, {radius * 0.6f, top}, {0.0f, top}}, segments);
}

// A lumpy ball of leaves: `radius` across, squashed by `squash` in z, around `center`.
Mesh crown(float radius, float squash, const glm::vec3& center, bool low_poly, Random& random, std::uint32_t seed) {
    Mesh mesh = ball(low_poly ? 1 : 3);
    // Drawn one by one: in one call each compiler takes them in its own order, and trees differ by machine.
    const float deep = random.range(0.9f, 1.1f);
    const float wide = random.range(0.9f, 1.1f);
    mesh = scaled(mesh, glm::vec3(radius * wide, radius * deep, radius * squash));
    if (low_poly) {
        mesh = displace(mesh, radius * 0.2f, radius * 0.8f, seed);
    } else {
        mesh = displace(mesh, radius * 0.24f, radius * 0.7f, seed);
        mesh = displace(mesh, radius * 0.06f, radius * 0.22f, seed + 7u);
    }
    return moved(mesh, center);
}

// Leaves standing out of `mound`, each a flat closed pod of four triangles: what makes a bush a bush and not
// a mossy stone. Their normals lean toward the mound's own, so the whole is lit as one soft shape.
void add_leaves(Mesh& mound, int count, float length, Random& random) {
    std::vector<float> until(mound.triangle_count());
    float area = 0.0f;
    for (std::size_t t = 0; t < until.size(); ++t) {
        const glm::vec3 a = mound.positions[mound.indices[3 * t]], b = mound.positions[mound.indices[3 * t + 1]], c = mound.positions[mound.indices[3 * t + 2]];
        until[t] = area += 0.5f * glm::length(glm::cross(b - a, c - a));
    }
    mound.uvs.clear();
    mound.uvs2.clear();
    const std::size_t faces = until.size();
    for (int i = 0; i < count; ++i) {
        const float pick = random.range(0.0f, area);
        const std::size_t t = std::min<std::size_t>(static_cast<std::size_t>(std::lower_bound(until.begin(), until.end(), pick) - until.begin()), faces - 1);
        float u = random.range(0.0f, 1.0f), v = random.range(0.0f, 1.0f);
        if (u + v > 1.0f) u = 1.0f - u, v = 1.0f - v;
        const std::uint32_t ia = mound.indices[3 * t], ib = mound.indices[3 * t + 1], ic = mound.indices[3 * t + 2];
        const glm::vec3 a = mound.positions[ia], b = mound.positions[ib], c = mound.positions[ic];
        const glm::vec3 out = glm::normalize(mound.normals[ia] * (1.0f - u - v) + mound.normals[ib] * u + mound.normals[ic] * v + glm::vec3(0.0f, 0.0f, 1e-4f));
        const float turn = random.range(0.0f, glm::two_pi<float>()), size = length * random.range(0.7f, 1.2f);
        const glm::vec3 across = glm::normalize(glm::cross(out, std::abs(out.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0)));
        const glm::vec3 around = std::cos(turn) * across + std::sin(turn) * glm::cross(out, across);
        // Along the surface and out of it, a little up toward the light.
        const glm::vec3 along = glm::normalize(around + out * random.range(0.25f, 1.0f) + glm::vec3(0.0f, 0.0f, 0.3f));
        const glm::vec3 side = glm::normalize(glm::cross(along, out) + around * 1e-4f), face = glm::cross(side, along);
        const glm::vec3 root = a + (b - a) * u + (c - a) * v + out * (size * random.range(-0.25f, 0.45f));
        const glm::vec3 middle = root + along * (size * 0.45f) - face * (size * 0.07f);
        const std::array<glm::vec3, 4> points = {root, middle + side * (size * 0.27f), root + along * size - face * (size * 0.12f), middle - side * (size * 0.27f)};
        if (std::any_of(points.begin(), points.end(), [](const glm::vec3& p) { return p.z < 0.0f; })) continue;
        const auto base = static_cast<std::uint32_t>(mound.positions.size());
        const glm::vec3 normal = glm::normalize(out + face * 0.8f);
        for (const glm::vec3& p : points) {
            mound.positions.push_back(p);
            mound.normals.push_back(normal);
        }
        // Folded along the middle on top, flat below.
        for (const std::uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u, 0u, 3u, 1u, 1u, 3u, 2u}) mound.indices.push_back(base + k);
    }
}

// A cone of branches for a pine: a tier from `bottom` to `top` with a ragged, drooping rim.
Mesh tier(float radius, float bottom, float top, int segments, std::uint32_t index, std::uint32_t seed) {
    const float h = top - bottom;
    Mesh mesh = make_lathe({{0.0f, bottom + 0.2f * h}, {radius, bottom}, {0.0f, top}}, segments);
    const float turn = hash01(index, seed, 5u) * glm::two_pi<float>();
    for (glm::vec3& p : mesh.positions) {
        const float r = std::hypot(p.x, p.y);
        if (r < radius * 0.7f) continue;
        const float angle = std::atan2(p.y, p.x);
        const int k = (static_cast<int>(std::lround(angle / glm::two_pi<float>() * segments)) % segments + segments) % segments;
        const float jag = hash01(static_cast<std::uint32_t>(k), index, seed);
        const float f = 1.0f + 0.25f * (jag - 0.5f);
        p.x *= f;
        p.y *= f;
        p.z -= 0.06f * h * jag;
        // Turn each tier so their points do not line up.
        const float c = std::cos(turn), s = std::sin(turn);
        p = glm::vec3(c * p.x - s * p.y, s * p.x + c * p.y, p.z);
    }
    recompute_normals(mesh);
    return mesh;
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
        case TreeStyle::Round:
        case TreeStyle::LowPoly: {
            const glm::vec3 green = options.leaf_color.value_or(srgb(low_poly ? 0x5a9a3a : 0x3f7a2e));
            leaves.material = low_poly ? matte(green, 0.85f) : mottled(green, 0.85f, 0.6f, 0.5f, 0.004f);
            wood_part.mesh = trunk(0.045f * H, 0.62f * H, low_poly ? 6 : 12);
            // A few boughs from the trunk up into the crown, so the trunk does not just stop in the
            // leaves and gaps between them show wood, as on a real tree.
            const int boughs = 3 + static_cast<int>(random.range(0.0f, 2.99f));
            const float turn0 = random.range(0.0f, glm::two_pi<float>());
            for (int i = 0; i < boughs; ++i) {
                const float turn = turn0 + glm::two_pi<float>() * (static_cast<float>(i) + random.range(-0.2f, 0.2f)) / static_cast<float>(boughs);
                const float tilt = glm::radians(random.range(35.0f, 55.0f));
                const float from = H * random.range(0.38f, 0.5f);
                const Mesh bough = trunk(0.022f * H, 0.3f * H * random.range(0.8f, 1.1f), low_poly ? 5 : 8);
                const glm::mat4 place = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, from}) *
                                        glm::rotate(glm::mat4(1.0f), turn, glm::vec3(0, 0, 1)) *
                                        glm::rotate(glm::mat4(1.0f), tilt, glm::vec3(0, 1, 0));
                append(wood_part.mesh, transformed(bough, place));
            }
            leaves.mesh = crown(0.3f * H, 0.85f, {0.0f, 0.0f, 0.66f * H}, low_poly, random, options.seed);
            break;
        }
        case TreeStyle::Pine: {
            const glm::vec3 green = options.leaf_color.value_or(srgb(0x2f5d34));
            leaves.material = mottled(green, 0.85f, 0.65f, 0.4f, 0.004f);
            wood_part.mesh = trunk(0.03f * H, 0.85f * H, 10);
            constexpr int kTiers = 4;
            for (int i = 0; i < kTiers; ++i) {
                const float t = static_cast<float>(i) / (kTiers - 1);
                const float bottom = H * (0.18f + 0.19f * i);
                const float radius = 0.3f * H * (1.0f - 0.6f * t) * random.range(0.92f, 1.08f);
                append(leaves.mesh, tier(radius, bottom, bottom + 0.36f * H * (1.0f - 0.3f * t), 16, static_cast<std::uint32_t>(i), options.seed));
            }
            break;
        }
        case TreeStyle::Bush: {
            const glm::vec3 green = options.leaf_color.value_or(srgb(0x46803a));
            wood_part.material = mottled(green, 0.85f, 0.6f, 0.4f, 0.004f);
            wood_part.kind = "bush";
            wood_part.mesh = crown(0.55f * H, 0.8f, {0.0f, 0.0f, 0.4f * H}, false, random, options.seed);
            flatten_below(wood_part.mesh, 0.0f);
            add_leaves(wood_part.mesh, 3000, 0.1f * H, random);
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

Generated make_rock(const RockOptions& options) {
    require(options.size > 0.01f && options.size <= 100.0f, "'size' must be between 0.01 and 100 meters");
    Random random(options.seed);
    const float S = 1.0f;
    Mesh mesh = ball(options.faceted ? 1 : 3);
    const float high = random.range(0.45f, 0.7f);  // one by one, as for crowns
    const float deep = random.range(0.65f, 0.9f);
    mesh = scaled(mesh, glm::vec3(0.5f * S, 0.5f * S * deep, 0.5f * S * high));
    mesh = transformed(mesh, glm::rotate(glm::mat4(1.0f), random.range(0.0f, glm::two_pi<float>()), glm::vec3(0, 0, 1)));
    if (options.faceted) {
        mesh = displace(mesh, 0.12f * S, 0.6f * S, options.seed);
    } else {
        mesh = displace(mesh, 0.12f * S, 0.6f * S, options.seed);
        mesh = displace(mesh, 0.035f * S, 0.18f * S, options.seed + 3u);
    }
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
    material.flat_shading = options.faceted;
    Generated g;
    g.parts.push_back({"", "rock", std::move(mesh), material});
    return g;
}

glm::vec3 default_dimensions(FurnitureKind kind) {
    switch (kind) {
        case FurnitureKind::Table: return {1.6f, 0.9f, 0.75f};
        case FurnitureKind::Chair: return {0.45f, 0.5f, 0.9f};
        case FurnitureKind::Stool: return {0.36f, 0.36f, 0.65f};
        case FurnitureKind::Bench: return {1.4f, 0.38f, 0.45f};
        case FurnitureKind::Bookcase: return {0.9f, 0.32f, 1.8f};
        case FurnitureKind::Sofa: return {2.0f, 0.9f, 0.82f};
        case FurnitureKind::Armchair: return {0.9f, 0.85f, 0.8f};
        case FurnitureKind::Crate: return {0.5f, 0.35f, 0.25f};
        case FurnitureKind::TableLamp: return {0.3f, 0.3f, 0.5f};
        case FurnitureKind::FloorLamp: return {0.4f, 0.4f, 1.6f};
    }
    return {1.0f, 1.0f, 1.0f};
}

Generated make_furniture(const FurnitureOptions& options) {
    const glm::vec3 d = options.dimensions.value_or(default_dimensions(options.kind));
    require(d.x >= 0.1f && d.y >= 0.1f && d.z >= 0.1f && d.x <= 20.0f && d.y <= 20.0f && d.z <= 20.0f,
            "'dimensions' must each be between 0.1 and 20 meters");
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
            const glm::vec3 cloth = options.accent_color.value_or(srgb(0xf0e6d2));
            Material shade_material = matte(cloth, 0.9f);
            if (options.light) {
                shade_material.emission = cloth;
                shade_material.emission_strength = 0.4f;
            }
            g.parts.push_back({" shade", "lamp shade", std::move(shade), shade_material});
            if (options.light) g.lights.push_back({" light", {0.0f, 0.0f, light_z}, floor ? 60.0f : 25.0f, {1.0f, 0.72f, 0.45f}});
            break;
        }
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
