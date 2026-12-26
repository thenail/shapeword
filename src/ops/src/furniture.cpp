#include "furniture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <utility>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>

#include "generator_parts.hpp"
#include "random.hpp"
#include "shapeword/core/path.hpp"
#include "shapeword/ops/sweep.hpp"

namespace shapeword::ops {
using namespace parts;
namespace {

constexpr std::array<float, 2> kSides{-1.0f, 1.0f};

// ------------------------------------------------------------------------------------- shapes

// A solid from level rings of points, bottom to top, each running counter-clockwise seen from above.
Mesh rings_solid(const std::vector<std::vector<glm::vec3>>& rings, float smooth_angle = 50.0f) {
    SharedVertexMesh s;
    const auto n = static_cast<std::uint32_t>(rings.front().size()), count = static_cast<std::uint32_t>(rings.size());
    for (const std::vector<glm::vec3>& ring : rings) s.positions.insert(s.positions.end(), ring.begin(), ring.end());
    const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) { s.indices.insert(s.indices.end(), {a, b, c}); };
    const std::uint32_t top = (count - 1) * n;
    for (std::uint32_t i = 2; i < n; ++i) {
        add(0, i, i - 1);
        add(top, top + i - 1, top + i);
    }
    for (std::uint32_t k = 0; k + 1 < count; ++k) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t a = k * n + i, b = k * n + (i + 1) % n;
            add(a, b, b + n);
            add(a, b + n, a + n);
        }
    }
    return with_auto_smooth_normals(s, smooth_angle);
}

// A level outline: an ellipse for `power` 2, ever more a rectangle with rounded corners above it.
std::vector<glm::vec3> outline(const glm::vec3& middle, float half_x, float half_y, float power, int points) {
    std::vector<glm::vec3> ring;
    for (int i = 0; i < points; ++i) {
        const float a = glm::two_pi<float>() * (static_cast<float>(i) + 0.5f) / static_cast<float>(points);
        const float c = std::cos(a), s = std::sin(a);
        ring.push_back(middle + glm::vec3(std::copysign(std::pow(std::abs(c), 2.0f / power), c) * half_x,
                                          std::copysign(std::pow(std::abs(s), 2.0f / power), s) * half_y, 0.0f));
    }
    return ring;
}

// A leg from `foot` on the floor to `head`: tapered, or turned on a lathe for classic pieces.
Mesh leg(const glm::vec3& foot, const glm::vec3& head, float foot_radius, float head_radius, bool turned = false) {
    std::vector<glm::vec2> steps;  // (how far up, radius)
    if (turned) {
        for (const glm::vec2 p : {glm::vec2(0, .5f), {.02f, .68f}, {.07f, .72f}, {.10f, .5f}, {.13f, .48f}, {.3f, .72f}, {.52f, .95f}, {.64f, .8f},
                                  {.68f, .6f}, {.70f, .95f}, {.73f, 1.05f}, {.76f, .95f}, {.78f, .65f}, {.80f, 1.0f}, {1.0f, 1.0f}}) {
            steps.push_back({p.x, p.y * head_radius});
        }
    } else {
        const float edge = std::min(0.004f / (head.z - foot.z), 0.2f);
        steps = {{0.0f, foot_radius * 0.8f}, {edge, foot_radius}, {0.5f, 0.5f * (foot_radius + head_radius)}, {1.0f, head_radius}};
    }
    std::vector<std::vector<glm::vec3>> rings;
    for (const glm::vec2& p : steps) rings.push_back(outline(glm::mix(foot, head, p.x), p.y, p.y, 2.0f, 16));
    return rings_solid(rings);
}

std::vector<glm::vec2> bar_profile(float width, float height, float round) {
    round = std::min(round, 0.49f * std::min(width, height));
    std::vector<glm::vec2> p;
    const float x = 0.5f * width - round, y = 0.5f * height - round;
    for (int corner = 0; corner < 4; ++corner) {
        const glm::vec2 at(corner == 0 || corner == 3 ? x : -x, corner < 2 ? y : -y);
        for (int k = 0; k <= 2; ++k) {
            const float a = glm::half_pi<float>() * (static_cast<float>(corner) + 0.5f * static_cast<float>(k));
            p.push_back(at + round * glm::vec2(std::cos(a), std::sin(a)));
        }
    }
    return p;
}

// A bar of wood along a path, `width` across it and `height` up.
Mesh bar(const std::vector<glm::vec3>& path, float width, float height, float round = 0.006f, bool smooth = false) {
    return make_sweep(path, bar_profile(width, height, round), smooth);
}

// Something upholstered or stuffed.
struct Soft {
    glm::vec3 size{1.0f};
    float round = 0.04f;                   // of its edges
    glm::vec3 puff{0.0f};                  // how much thinner than in its middle each direction is at the edges, 0 to 1
    float puff_power = 4.0f;               // 2 for a pillow, more for a flat top with soft edges
    bool flat_bottom = false;
    float ears = 0.0f;                     // corners that stick out, for pillows, whose thin direction is y
    float wave = 0.0f;                     // meters of unevenness on top and in front
    std::uint32_t seed = 1;
    int piping = -1;                       // axis whose two faces have a cord around them, -1 none
    bool one_cord = false;                 // only around the far face
    glm::ivec3 cells{6, 6, 2};
};

// Centered on the origin.
Mesh soft(const Soft& o) {
    const glm::vec3 h = 0.5f * o.size;
    const float round = std::min(o.round, 0.95f * std::min({h.x, h.y, h.z}));
    constexpr int kEdge = 3;
    std::array<std::vector<float>, 3> at;
    for (int a = 0; a < 3; ++a) {
        const float flat = h[a] - round;
        for (int k = kEdge; k > 0; --k) at[a].push_back(-flat - round * std::tan(glm::quarter_pi<float>() * static_cast<float>(k) / kEdge));
        for (int k = 0; k <= o.cells[a]; ++k) at[a].push_back(flat * (2.0f * static_cast<float>(k) / static_cast<float>(o.cells[a]) - 1.0f));
        for (int k = 1; k <= kEdge; ++k) at[a].push_back(flat + round * std::tan(glm::quarter_pi<float>() * static_cast<float>(k) / kEdge));
    }
    Random random(o.seed);
    // One number at a time, here and below: compilers differ in the order they work out the arguments of one call.
    const float turn0 = random.range(0.0f, 6.0f), turn1 = random.range(0.0f, 6.0f), turn2 = random.range(0.0f, 6.0f), turn3 = random.range(0.0f, 6.0f);
    const glm::vec4 turn(turn0, turn1, turn2, turn3);
    const auto place = [&](const glm::ivec3& i) {
        glm::vec3 p(at[0][static_cast<std::size_t>(i.x)], at[1][static_cast<std::size_t>(i.y)], at[2][static_cast<std::size_t>(i.z)]);
        const glm::vec3 inner = glm::clamp(p, -(h - round), h - round), out = p - inner;
        if (glm::dot(out, out) > 0.0f) p = inner + glm::normalize(out) * round;
        const glm::vec3 u = p / h;
        const glm::vec3 in = 1.0f - glm::pow(glm::abs(u), glm::vec3(o.puff_power));  // 1 in the middle, 0 at the edges
        glm::vec3 q = p;
        if (!(o.flat_bottom && p.z < 0.0f)) q.z *= 1.0f - o.puff.z * (1.0f - in.x * in.y);
        q.y *= 1.0f - o.puff.y * (1.0f - in.x * in.z);
        q.x *= 1.0f - o.puff.x * (1.0f - in.y * in.z);
        q.x *= 1.0f - o.ears * (1.0f - u.z * u.z);
        q.z *= 1.0f - o.ears * (1.0f - u.x * u.x);
        const float w = 0.5f * (std::sin(13.0f * p.x + 5.0f * p.y + turn.x) + std::sin(11.0f * p.y - 7.0f * p.z + 4.0f * p.x + turn.y));
        const float v = 0.5f * (std::sin(12.0f * p.x + 6.0f * p.z + turn.z) + std::sin(10.0f * p.z - 5.0f * p.x + turn.w));
        q.z += o.wave * w * std::max(u.z, 0.0f) * in.x * in.y;
        q.y += o.wave * v * u.y * in.x * in.z;
        return q;
    };
    const glm::ivec3 n(static_cast<int>(at[0].size()) - 1, static_cast<int>(at[1].size()) - 1, static_cast<int>(at[2].size()) - 1);
    SharedVertexMesh s;
    std::vector<int> ids(static_cast<std::size_t>((n.x + 1) * (n.y + 1) * (n.z + 1)), -1);
    const auto id = [&](const glm::ivec3& i) {
        int& k = ids[static_cast<std::size_t>((i.z * (n.y + 1) + i.y) * (n.x + 1) + i.x)];
        if (k < 0) {
            k = static_cast<int>(s.positions.size());
            s.positions.push_back(place(i));
        }
        return static_cast<std::uint32_t>(k);
    };
    for (int a = 0; a < 3; ++a) {
        const int b = (a + 1) % 3, c = (a + 2) % 3;
        for (const int side : {0, n[a]}) {
            for (int j = 0; j < n[b]; ++j) {
                for (int k = 0; k < n[c]; ++k) {
                    const auto corner = [&](int dj, int dk) {
                        glm::ivec3 i(0);
                        i[a] = side;
                        i[b] = j + dj;
                        i[c] = k + dk;
                        return id(i);
                    };
                    const std::uint32_t p = corner(0, 0), q = corner(1, 0), r = corner(1, 1), t = corner(0, 1);
                    if (side == 0) s.indices.insert(s.indices.end(), {p, r, q, p, t, r});
                    else s.indices.insert(s.indices.end(), {p, q, r, p, r, t});
                }
            }
        }
    }
    Mesh mesh = with_auto_smooth_normals(s, 80.0f);
    if (o.piping >= 0) {
        const int a = o.piping, b = (a + 1) % 3, c = (a + 2) % 3;
        for (const int side : {0, n[a]}) {
            if (o.one_cord && side == 0) continue;
            std::vector<glm::vec3> path;
            const auto go = [&](int j, int k) {
                glm::ivec3 i(0);
                i[a] = side;
                i[b] = j;
                i[c] = k;
                path.push_back(place(i));
            };
            for (int j = 0; j < n[b]; ++j) go(j, 0);
            for (int k = 0; k < n[c]; ++k) go(n[b], k);
            for (int j = n[b]; j > 0; --j) go(j, n[c]);
            for (int k = n[c]; k > 0; --k) go(0, k);
            append(mesh, make_sweep(path, circle_profile(0.0035f, 5), false, true));
        }
    }
    return mesh;
}

Mesh put(const Mesh& mesh, const glm::vec3& at, float tilt = 0.0f, float turn = 0.0f, float roll = 0.0f) {
    glm::mat4 m = glm::translate(glm::mat4(1.0f), at);
    m = glm::rotate(m, glm::radians(turn), glm::vec3(0, 0, 1));
    m = glm::rotate(m, glm::radians(tilt), glm::vec3(1, 0, 0));
    m = glm::rotate(m, glm::radians(roll), glm::vec3(0, 1, 0));
    return transformed(mesh, m);
}

// Turned from lying in the XY plane to standing up and facing the front (-Y).
Mesh upright(const Mesh& mesh, const glm::vec3& at) { return put(mesh, at, 90.0f); }

Material plain(std::uint32_t color, float roughness) { return matte(srgb(color), roughness); }

Material brass() {
    Material m = plain(0xd8b060, 0.3f);
    m.metallic = 1.0f;
    return m;
}

// ------------------------------------------------------------------------------ tables and chairs

Generated table(const FurnitureOptions& options, const glm::vec3& d) {
    const bool classic = options.style == FurnitureStyle::Classic;
    const float W = d.x, D = d.y, H = d.z, small = std::min(W, D);
    const float top = std::min(classic ? 0.035f : 0.03f, 0.08f * H);
    const float r = std::clamp((classic ? 0.05f : 0.036f) * small, 0.012f, classic ? 0.042f : 0.03f);
    Mesh m = block({W, D, top}, {0, 0, H - top}, classic ? 0.012f : 0.008f);
    const float in = std::min(0.05f + r, 0.2f * small), splay = classic ? 0.0f : std::min(0.09f * H, in - r - 0.004f);
    const float x = 0.5f * W - in, y = 0.5f * D - in;
    const float rail = std::min(classic ? 0.1f : 0.07f, 0.16f * H), under = H - top;
    for (const float sx : kSides) {
        for (const float sy : kSides) append(m, leg({sx * (x + splay), sy * (y + splay), 0}, {sx * x, sy * y, under + 0.002f}, 0.55f * r, r, classic));
    }
    for (const float s : kSides) {
        append(m, block({2.0f * x, 0.02f, rail}, {0, s * y, under - rail + 0.001f}, 0.004f));
        append(m, block({0.02f, 2.0f * y, rail}, {s * x, 0, under - rail + 0.0015f}, 0.004f));
    }
    Generated g;
    g.parts.push_back({"", "table", std::move(m), wood(options.color)});
    return g;
}

Generated chair(const FurnitureOptions& options, const glm::vec3& d) {
    const bool classic = options.style == FurnitureStyle::Classic;
    const float W = d.x, D = d.y, H = d.z, seat = 0.5f * H, thick = std::min(0.03f, 0.05f * H), size = std::min({W / 0.45f, D / 0.5f, 1.4f});
    const float r = 0.018f * size;
    // The back legs carry the back: they lean out both down to the floor and up to its top.
    const float back_out = 0.5f * D - r - 0.002f, back_in = back_out - 0.13f * D;
    const auto post_y = [&](float z) {
        const float t = (z - seat) / seat;
        return back_in + (back_out - back_in) * t * t;
    };
    const float post_x = 0.5f * W - 0.045f * size;
    Mesh m;
    {   // The seat: rounded corners, narrower at the back, hollowed a little.
        const float from = -0.5f * D, to = back_in + 0.02f * size, mid = 0.5f * (from + to), half = 0.5f * (to - from);
        std::vector<std::vector<glm::vec3>> rings;
        for (const glm::vec2 p : {glm::vec2(0.90f, -thick), {0.97f, -0.75f * thick}, {1.0f, -0.4f * thick}, {0.99f, -0.12f * thick}, {0.96f, 0.0f},
                                  {0.85f, -0.05f * thick}, {0.6f, -0.3f * thick}, {0.3f, -0.42f * thick}, {0.08f, -0.44f * thick}}) {
            std::vector<glm::vec3> ring = outline({0, mid, seat + p.y}, 0.5f * W * p.x, half * p.x, 5.0f, 40);
            for (glm::vec3& q : ring) q.x *= 1.0f - 0.05f * (q.y - from) / (to - from);
            rings.push_back(std::move(ring));
        }
        append(m, rings_solid(rings));
    }
    for (const float s : kSides) {
        const float fx = 0.5f * W - 0.075f * W, fy = -0.5f * D + 0.1f * D;
        const float out = classic ? 0.0f : 0.05f * size;
        append(m, leg({s * std::min(fx + out, 0.5f * W - r), std::max(fy - out, -0.5f * D + r), 0}, {s * fx, fy, seat - 0.7f * thick}, 0.6f * r, r, classic));
        std::vector<std::vector<glm::vec3>> rings;
        for (int k = 0; k <= 14; ++k) {
            const float z = H * static_cast<float>(k) / 14.0f, t = std::abs(z - seat) / seat;
            const float taper = r * (z < seat ? glm::mix(1.0f, 0.62f, t) : glm::mix(1.0f, 0.75f, t)) * (k == 14 ? 0.7f : 1.0f);
            rings.push_back(outline({s * (post_x + 0.018f * size * t * (z < seat ? 1.0f : 0.0f)), post_y(z), z}, taper, taper, 2.6f, 14));
        }
        append(m, rings_solid(rings));
        // Rails under the seat, front to back.
        append(m, bar({{s * fx, fy, seat - thick - 0.022f}, {s * post_x, post_y(seat), seat - thick - 0.022f}}, 0.016f, 0.045f * size));
    }
    append(m, bar({{-0.425f * W, -0.4f * D, seat - thick - 0.022f}, {0.425f * W, -0.4f * D, seat - thick - 0.022f}}, 0.016f, 0.045f * size));
    // Rests across the back, bowed to fit one.
    const auto rest = [&](float z, float height, float thickness) {
        std::vector<glm::vec3> path;
        const float bow = std::min(0.3f * r + 0.012f * size, 0.5f * D - post_y(z) - 0.5f * thickness);
        for (int k = 0; k <= 10; ++k) {
            const float u = static_cast<float>(k) / 5.0f - 1.0f;
            path.push_back({post_x * u, post_y(z) + bow * (1.0f - u * u) - 0.1f * r, z});
        }
        append(m, bar(path, thickness, height, 0.005f, true));
    };
    const float room = H - seat;
    rest(H - 0.16f * room, 0.24f * room, 0.014f);
    if (classic) {
        rest(seat + 0.16f * room, 0.07f * room, 0.014f);
        for (int k = 0; k < 5; ++k) {
            const float x = post_x * (static_cast<float>(k) - 2.0f) / 2.6f, z0 = seat + 0.16f * room, z1 = H - 0.2f * room;
            append(m, leg({x, post_y(z0) + 0.006f, z0}, {x, post_y(z1) + 0.006f, z1}, 0.006f * size, 0.008f * size));
        }
    } else {
        rest(seat + 0.46f * room, 0.12f * room, 0.013f);
    }
    Generated g;
    g.parts.push_back({"", "chair", std::move(m), wood(options.color)});
    if (options.accent_color) {
        Soft pad;
        pad.size = {0.86f * W, 0.72f * D, 0.04f};
        pad.round = 0.016f;
        pad.puff = {0.02f, 0.02f, 0.3f};
        pad.flat_bottom = true;
        pad.wave = 0.002f;
        pad.piping = 2;
        pad.one_cord = true;
        g.parts.push_back({" cushion", "chair cushion", put(soft(pad), {0, -0.5f * D + 0.05f * D + 0.36f * D, seat + 0.017f}), fabric(*options.accent_color)});
    }
    return g;
}

// ----------------------------------------------------------------------------- upholstered things

const std::array<std::uint32_t, 4> kThrowColors{0xc8963a, 0xb4532f, 0xe4dac6, 0x5f7a6a};

// A cushion that lies loose, standing up: `size` is [width, thickness, height].
Mesh throw_cushion(const glm::vec3& size, std::uint32_t seed) {
    Soft o;
    o.size = size;
    o.round = 0.3f * size.y;
    o.puff = {0.0f, 0.82f, 0.0f};
    o.puff_power = 2.4f;
    o.ears = 0.045f;
    o.wave = 0.03f * size.y;
    o.seed = seed;
    o.cells = {9, 1, 9};
    Mesh m = soft(o);
    // One cord along the seam, halfway between front and back.
    std::vector<glm::vec3> seam;
    const float x = 0.5f * size.x, z = 0.5f * size.z;
    const auto at = [&](float u, float w) {
        seam.push_back({u * x * (1.0f - o.ears * (1.0f - w * w)) * 0.995f, 0.0f, w * z * (1.0f - o.ears * (1.0f - u * u)) * 0.995f});
    };
    constexpr int kSteps = 10;
    for (int side = 0; side < 4; ++side) {
        for (int k = 0; k < kSteps; ++k) {
            const float t = 0.97f * (2.0f * static_cast<float>(k) / static_cast<float>(kSteps - 1) - 1.0f);
            if (side == 0) at(t, -1.0f);
            else if (side == 1) at(1.0f, t);
            else if (side == 2) at(-t, 1.0f);
            else at(-1.0f, -t);
        }
    }
    append(m, make_sweep(seam, circle_profile(0.004f, 6), false, true));
    return m;
}

Generated sofa(const FurnitureOptions& options, const glm::vec3& d) {
    const bool single = options.kind == FurnitureKind::Armchair, classic = options.style == FurnitureStyle::Classic;
    const std::string kind = single ? "armchair" : "sofa";
    const float W = d.x, D = d.y, H = d.z;
    const glm::vec3 cloth = options.color.value_or(srgb(0x6e7f8c));
    const float legs = std::min(classic ? 0.1f : 0.15f, 0.2f * H);
    const float base_top = 0.36f * H, seat_top = 0.55f * H;
    const float arm = std::clamp((single ? 0.13f : 0.075f) * W, 0.04f, classic ? 0.17f : 0.14f), arm_top = (classic ? 0.72f : 0.74f) * H;
    const float back = std::min(0.15f, 0.2f * D);

    Mesh m;
    const auto body = [&](const glm::vec3& size, const glm::vec3& bottom, float round, const glm::vec3& puff, int piping) {
        Soft o;
        o.size = size;
        o.round = round;
        o.puff = puff;
        o.piping = piping;
        o.one_cord = true;
        o.cells = {std::clamp(static_cast<int>(size.x / 0.2f), 2, 8), std::clamp(static_cast<int>(size.y / 0.2f), 2, 5), 3};
        append(m, put(soft(o), bottom + glm::vec3(0, 0, 0.5f * size.z)));
    };
    body({W - 2 * arm + 0.03f, D - 0.03f, base_top - legs}, {0, 0.005f, legs}, 0.02f, {}, -1);
    if (classic) {
        const float roll = std::min(0.62f * arm, 0.1f);
        for (const float s : kSides) {
            const float x = s * (0.5f * W - roll);
            body({1.2f * roll, D - 0.02f, arm_top - roll - legs}, {x, 0, legs}, 0.02f, {}, -1);
            // The roll along the top of the arm, with a cord around its front.
            const float z = arm_top - roll, y = 0.5f * D - 0.002f;
            std::vector<std::vector<glm::vec3>> rings;
            for (const glm::vec2 p : {glm::vec2(0, 0.86f), {0.008f, 0.95f}, {0.02f, 1.0f}, {2 * y - 0.02f, 1.0f}, {2 * y - 0.008f, 0.95f}, {2 * y, 0.86f}}) rings.push_back(outline({0, 0, p.x}, roll * p.y, roll * p.y, 2.0f, 28));
            append(m, put(rings_solid(rings), {x, y, z}, 90.0f));
            std::vector<glm::vec3> cord;
            for (int k = 0; k < 24; ++k) {
                const float a = glm::two_pi<float>() * static_cast<float>(k) / 24.0f;
                cord.push_back({x + 0.95f * roll * std::cos(a), -y + 0.006f, z + 0.95f * roll * std::sin(a)});
            }
            append(m, make_sweep(cord, circle_profile(0.004f, 5), false, true));
        }
    } else {
        for (const float s : kSides) body({arm, D, arm_top - legs}, {s * 0.5f * (W - arm), 0, legs}, 0.035f, {0.0f, 0.0f, 0.02f}, -1);
    }
    body({W - 2 * arm + 0.04f, back, H - legs}, {0, 0.5f * (D - back), legs}, 0.045f, {0.0f, 0.0f, 0.02f}, -1);

    Generated g;
    g.parts.push_back({"", kind, std::move(m), fabric(cloth)});

    Mesh feet;
    const float r = classic ? 0.032f : 0.021f;
    for (const float sx : kSides) {
        for (const float sy : kSides) {
            const float x = 0.5f * W - (classic ? 0.05f : 0.09f), y = 0.5f * D - (classic ? 0.05f : 0.09f), out = classic ? 0.0f : 0.045f;
            append(feet, leg({sx * (x + out), sy * (y + out), 0}, {sx * x, sy * y, legs + 0.03f}, 0.55f * r, r, classic));
        }
    }
    g.parts.push_back({" legs", kind + " legs", std::move(feet), wood(options.style == FurnitureStyle::Classic ? srgb(0x4e3423) : srgb(0x7a5230))});

    Mesh cushions;
    const int n = single || W < 1.2f ? 1 : W >= 2.1f ? 3 : 2;
    const float inner = W - 2 * arm, each = inner / static_cast<float>(n), front = 0.5f * D - back, thick = std::min(0.17f, 0.24f * D);
    const std::uint32_t seed = options.seed * 31u;
    for (int i = 0; i < n; ++i) {
        const float x = inner * ((static_cast<float>(i) + 0.5f) / static_cast<float>(n) - 0.5f);
        Soft seat;
        const float depth = D - back - 0.004f;
        seat.size = {each - 0.006f, depth, seat_top - base_top + 0.012f};
        seat.round = 0.032f;
        seat.puff = {0.012f, 0.012f, 0.26f};
        seat.flat_bottom = true;
        seat.wave = 0.005f;
        seat.seed = seed + static_cast<std::uint32_t>(i);
        seat.piping = 2;
        append(cushions, put(soft(seat), {x, -0.5f * D + 0.5f * depth + 0.002f, base_top + 0.5f * seat.size.z - 0.003f}));
        Soft rest;
        const float high = H - seat_top + 0.01f;
        rest.size = {each - 0.012f, thick, high};
        rest.round = 0.045f;
        rest.puff = {0.02f, 0.3f, 0.03f};
        rest.wave = 0.006f;
        rest.seed = seed + 7u + static_cast<std::uint32_t>(i);
        rest.piping = 1;
        rest.cells = {6, 2, 5};
        const float lean = 7.0f;
        append(cushions, put(soft(rest), {x, front - 0.42f * thick - 0.5f * high * std::sin(glm::radians(lean)) + 0.012f, seat_top + 0.485f * high - 0.004f}, -lean));
    }
    g.parts.push_back({" cushions", kind + " cushions", std::move(cushions), fabric(options.accent_color.value_or(cloth))});

    // Loose cushions, from the ends inward, each leaning on the back or the arm.
    Random random(options.seed * 977u + 5u);
    const int throws = std::clamp(options.throw_cushions, 0, std::max(1, static_cast<int>(inner / 0.34f)));
    for (int i = 0; i < throws; ++i) {
        const float s = std::min(0.46f, 1.05f * (H - seat_top)) * (i < 2 ? 1.0f : 0.88f), t = 0.3f * s;
        const float side = single ? 0.0f : i % 2 == 0 ? -1.0f : 1.0f;
        const float x = side * (0.5f * inner - 0.52f * s - static_cast<float>(i / 2) * 0.72f * s), forward = 0.06f * static_cast<float>(i / 2);
        const float lean = random.range(16.0f, 22.0f), turn = -side * random.range(6.0f, 16.0f);
        const float y = front - 0.8f * thick - 0.5f * t - 0.5f * s * std::sin(glm::radians(lean)) - forward;
        g.parts.push_back({" cushion " + std::to_string(i + 1), "cushion", put(throw_cushion({s, t, s}, options.seed + static_cast<std::uint32_t>(i)), {x, y, seat_top + 0.49f * s}, -lean, turn, random.range(-3.0f, 3.0f)),
                           fabric(srgb(kThrowColors[(static_cast<std::size_t>(i) + options.seed - 1u) % kThrowColors.size()]))});
    }
    return g;
}

// An open wooden frame that leans back, with loose cushions, as made since the 1950s.
Generated lounge_chair(const FurnitureOptions& options, const glm::vec3& d) {
    const float W = d.x, D = d.y, H = d.z, size = std::clamp(std::min({W / 0.7f, D / 0.78f, H / 0.8f}), 0.2f, 2.0f);
    const float r = 0.017f * size, arm_w = 0.055f * size, x = 0.5f * W - 0.5f * arm_w, arm_z = 0.68f * H;
    // Seen from the side: where things are, as shares of depth and height.
    const auto at = [&](float side, float y, float z) { return glm::vec3(side, y * D, z * H); };
    const glm::vec2 seat_front(-0.42f, 0.42f), seat_back(0.22f, 0.32f), back_top(0.455f, 0.985f);
    Mesh m;
    for (const float s : kSides) {
        const float inside = s * (x - 0.012f * size);
        append(m, leg({s * x, -0.5f * D + r, 0}, at(s * x, -0.4f, 0.665f), 0.62f * r, r));
        append(m, leg({s * x, 0.5f * D - r, 0}, at(s * x, 0.2f, 0.63f), 0.62f * r, r));
        // The arm: a flat, eased bar that dips toward the back.
        append(m, bar({{s * x, -0.485f * D, arm_z - 0.004f * size}, {s * x, -0.3f * D, arm_z}, {s * x, 0.0f, arm_z - 0.018f * H}, {s * x, 0.3f * D, arm_z - 0.06f * H}},
                      arm_w, 0.022f * size, 0.009f * size, true));
        append(m, bar({at(inside, seat_front.x, seat_front.y), at(inside, seat_back.x + 0.02f, seat_back.y - 0.003f)}, 0.02f * size, 0.045f * size));
        append(m, bar({at(inside * 0.93f, seat_back.x - 0.03f, seat_back.y - 0.05f), at(inside * 0.93f, back_top.x, back_top.y)}, 0.02f * size, 0.032f * size));
    }
    const float across = x - 0.012f * size;
    const auto rung = [&](const glm::vec2& p, float width, float height) { append(m, bar({at(-across * 0.94f, p.x, p.y), at(across * 0.94f, p.x, p.y)}, width * size, height * size)); };
    rung(seat_front, 0.022f, 0.045f);
    rung(glm::mix(seat_front, seat_back, 0.35f), 0.03f, 0.014f);
    rung(glm::mix(seat_front, seat_back, 0.7f), 0.03f, 0.014f);
    rung(seat_back, 0.022f, 0.04f);
    for (const float t : {0.3f, 0.5f, 0.7f, 0.97f}) rung(glm::mix(seat_back, back_top, t), 0.016f, 0.035f);
    Generated g;
    g.parts.push_back({"", "lounge chair", std::move(m), wood(options.color.value_or(srgb(0x6b4a32)))});

    const float wide = 2.0f * (x - 0.5f * arm_w) - 0.006f, thick = 0.105f * size;
    const auto cushion = [&](const glm::vec2& from, const glm::vec2& to, float start, float end, std::uint32_t seed) {
        // On the line between two places of the side view, on its upper side.
        const glm::vec2 a(from.x * D, from.y * H), b(to.x * D, to.y * H), along = glm::normalize(b - a), up(-along.y, along.x);
        Soft o;
        const float length = glm::length(b - a) * (end - start);
        o.size = {wide, length, thick};
        o.round = 0.03f * size;
        o.puff = {0.015f, 0.012f, 0.24f};
        o.flat_bottom = true;
        o.wave = 0.005f * size;
        o.seed = seed;
        o.piping = 2;
        const glm::vec2 middle = glm::mix(a, b, 0.5f * (start + end)) + up * (0.5f * thick + 0.02f * size);
        return put(soft(o), {0, middle.x, middle.y}, glm::degrees(std::atan2(along.y, along.x)));
    };
    Mesh cushions = cushion(seat_front, seat_back, -0.03f, 0.98f, options.seed + 1u);
    append(cushions, cushion(seat_back, back_top, 0.17f, 0.99f, options.seed + 2u));
    g.parts.push_back({" cushions", "lounge chair cushions", std::move(cushions), fabric(options.accent_color.value_or(srgb(0xc79a5b)))});
    return g;
}

// ------------------------------------------------------------------------------------------ books

constexpr std::array<std::uint32_t, 6> kBookColors{0x7d2e2a, 0x2f4a63, 0x3f5d4a, 0xc0913f, 0xd8cdb6, 0x5b4457};

struct Library {
    std::array<Mesh, kBookColors.size()> covers;
    Mesh pages, ornaments;
    std::size_t last = 99;
    int stands = 0;

    // A book of thickness x, depth y and height z that stands on the origin, its spine to the front.
    void book(const glm::vec3& s, const glm::mat4& where, Random& random) {
        std::size_t color = static_cast<std::size_t>(random.range(0.0f, static_cast<float>(kBookColors.size()) - 0.01f));
        if (color == last) color = (color + 1) % kBookColors.size();
        last = color;
        constexpr float board = 0.0025f;
        Mesh cover = moved(make_box({s.x, 0.006f, s.z}, 0.002f, 1), {0, -0.5f * s.y + 0.003f, 0.5f * s.z});
        for (const float side : kSides) append(cover, block({board, s.y - 0.004f, s.z}, {side * 0.5f * (s.x - board), 0.002f, 0}));
        append(covers[color], transformed(cover, where));
        append(pages, transformed(block({s.x - 2 * board - 0.0004f, s.y - 0.01f, s.z - 0.007f}, {0, 0.001f, 0.0035f}), where));
    }

    // Books, a pile, an ornament and gaps on a shelf from x0 to x1 at height z, `clear` high, their spines at `front`.
    void shelf(float x0, float x1, float front, float z, float depth, float clear, float filled, Random& random) {
        const float all = x1 - x0;
        float used = 0.0f, x = x0;
        const float want = all * std::min(filled * random.range(0.85f, 1.12f), 0.97f);
        const bool from_right = random.next() < 0.45f;
        const float height = std::min(clear - 0.015f, 0.29f) * random.range(0.86f, 0.98f);
        const auto place = [&](float width) { return from_right ? x0 + x1 - x - width : x; };
        while (used < want && x < x1 - 0.03f) {
            const float left = x1 - x, pick = random.next();
            if (used > 0.0f && pick < 0.26f && left > 0.22f && clear > 0.14f) {
                // A few lying on each other.
                float up = z;
                const float length = std::min(random.range(0.2f, 0.25f), left - 0.02f), wide = std::min(random.range(0.15f, 0.19f), depth - 0.014f);
                const int count = 2 + static_cast<int>(random.range(0.0f, 1.99f));
                for (int k = 0; k < count && up < z + 0.6f * clear; ++k) {
                    const float t = random.range(0.018f, 0.035f), l = length * (1.0f - 0.05f * static_cast<float>(k));
                    glm::mat4 m = glm::translate(glm::mat4(1.0f), {place(length) + 0.5f * length, front + 0.5f * wide + 0.004f * static_cast<float>(k), up + 0.5f * t + 0.0003f});
                    m = glm::rotate(m, glm::radians(random.range(-3.0f, 3.0f)), glm::vec3(0, 0, 1));
                    m = glm::rotate(m, glm::half_pi<float>(), glm::vec3(0, 1, 0));
                    book({t, wide - 0.012f * static_cast<float>(k), l}, glm::translate(m, {0, 0, -0.5f * l}), random);
                    up += t + 0.0006f;
                }
                x += length + random.range(0.02f, 0.05f);
                used += length;
            } else if (used > 0.0f && pick < 0.5f && left > 0.16f && clear > 0.16f) {
                const float tall = std::min(random.range(0.12f, 0.2f), 0.75f * clear), wide = std::min({0.55f * tall, 0.4f * depth, 0.4f * left});
                const glm::vec3 at(place(2.4f * wide) + 1.2f * wide, front + 0.5f * depth, z);
                const auto turned = [&](const std::vector<glm::vec3>& through) {
                    // Half the steps of a smooth lathe: enough for a thing the size of a hand, and there can be many on one bookcase.
                    std::vector<glm::vec2> p;
                    for (const glm::vec3& q : smooth_path(through, false, 4)) p.emplace_back(std::max(q.x, 0.0f), std::max(q.z, 0.0003f));  // the curve dips below its foot
                    append(ornaments, moved(make_lathe(p, 20), at));
                };
                if (stands++ % 2 == 0) turned({{0, 0, 0}, {0.55f * wide, 0, 0.0f}, {0.98f * wide, 0, 0.32f * tall}, {0.8f * wide, 0, 0.62f * tall}, {0.36f * wide, 0, 0.84f * tall}, {0.5f * wide, 0, tall}, {0.4f * wide, 0, 0.995f * tall}, {0.26f * wide, 0, 0.84f * tall}, {0, 0, 0.8f * tall}});
                else turned({{0, 0, 0}, {0.5f * wide, 0, 0.0f}, {0.6f * wide, 0, 0.06f * tall}, {1.15f * wide, 0, 0.42f * tall}, {1.1f * wide, 0, 0.43f * tall}, {0.5f * wide, 0, 0.12f * tall}, {0, 0, 0.1f * tall}});
                x += 2.4f * wide + 0.03f;
                used += 2.4f * wide;
            } else {
                // A run of standing books; the last one may lean on the others.
                const int count = 4 + static_cast<int>(random.range(0.0f, 6.99f));
                for (int k = 0; k < count && used < want; ++k) {
                    const float thick = random.range(0.015f, 0.042f), broad = random.range(0.13f, 0.2f), tall = random.range(0.74f, 1.0f);
                    const glm::vec3 s(thick, std::min(broad, depth), height * tall);
                    if (x + s.x > x1) break;
                    book(s, glm::translate(glm::mat4(1.0f), {place(s.x) + 0.5f * s.x, front + 0.5f * s.y + random.range(0.0f, 0.006f), z + 0.0003f}), random);
                    x += s.x + 0.0008f;
                    used += s.x;
                }
                const glm::vec3 s(random.range(0.018f, 0.03f), std::min(0.16f, depth), 0.72f * height);
                const float lean = random.range(10.0f, 16.0f), sine = std::sin(glm::radians(lean)), wide = s.z * sine + s.x * std::cos(glm::radians(lean));
                if (random.next() < 0.6f && x + wide + 0.01f < x1) {
                    const float side = from_right ? -1.0f : 1.0f;
                    const float pivot = from_right ? x0 + x1 - x - s.z * sine - 0.001f : x + s.z * sine + 0.001f;
                    glm::mat4 m = glm::translate(glm::mat4(1.0f), {pivot, front + 0.5f * s.y, z + 0.0003f});
                    m = glm::rotate(m, glm::radians(-side * lean), glm::vec3(0, 1, 0));
                    book(s, glm::translate(m, {side * 0.5f * s.x, 0, 0}), random);
                    x += wide;
                    used += wide;
                }
                x += random.range(0.0f, 1.0f) < 0.5f ? random.range(0.02f, 0.06f) : 0.004f;
            }
        }
    }

    void into(Generated& g, const std::optional<glm::vec3>& ornament) {
        int k = 0;
        for (std::size_t i = 0; i < covers.size(); ++i) {
            if (covers[i].positions.empty()) continue;
            g.parts.push_back({g.parts.empty() ? "" : " books " + std::to_string(++k), "books", std::move(covers[i]), plain(kBookColors[i], 0.6f)});
        }
        if (!pages.positions.empty()) g.parts.push_back({" pages", "book pages", std::move(pages), plain(0xe9e0cb, 0.95f)});
        if (!ornaments.positions.empty()) g.parts.push_back({" ornaments", "ornaments", std::move(ornaments), matte(ornament.value_or(srgb(0xb9654a)), 0.35f)});
    }
};

Generated bookcase(const FurnitureOptions& options, const glm::vec3& d) {
    Generated g = make_simple_furniture(options);
    if (!(options.filled > 0.0f)) return g;
    const float t = 0.02f, low = 0.06f + t, high = d.z - t;
    const int shelves = std::max(1, static_cast<int>(std::lround((high - low) / 0.34f)) - 1);
    const float step = (high - low) / static_cast<float>(shelves + 1), depth = d.y - 0.05f;
    if (step < 0.1f || depth < 0.06f || d.x < 0.15f) return g;
    Library library;
    Random random(options.seed * 7919u + 3u);
    for (int k = 0; k <= shelves; ++k) {
        const float z = low + step * static_cast<float>(k) + (k == 0 ? 0.0f : 0.5f * t);
        const float top = k == shelves ? high : low + step * static_cast<float>(k + 1) - 0.5f * t;
        library.shelf(-0.5f * d.x + t + 0.006f, 0.5f * d.x - t - 0.006f, -0.5f * d.y + random.range(0.018f, 0.032f), z, depth, top - z, options.filled, random);
    }
    library.into(g, options.accent_color);
    return g;
}

Generated books(const FurnitureOptions& options, const glm::vec3& d) {
    Library library;
    Random random(options.seed * 7919u + 3u);
    float x = -0.5f * d.x;
    while (true) {
        const float thick = random.range(0.016f, 0.042f), broad = random.range(0.8f, 1.0f), tall = x == -0.5f * d.x ? 1.0f : random.range(0.76f, 1.0f);
        const glm::vec3 s(std::min(thick, 0.5f * d.x), d.y * broad, d.z * tall);
        if (x + s.x > 0.5f * d.x) break;
        library.book(s, glm::translate(glm::mat4(1.0f), {x + 0.5f * s.x, -0.5f * d.y + 0.5f * s.y, 0}), random);
        x += s.x + 0.0008f;
    }
    // The gap that is left goes to both ends.
    const float shift = 0.5f * (0.5f * d.x - x);
    for (Mesh& cover : library.covers) cover = moved(cover, {shift, 0, 0});
    library.pages = moved(library.pages, {shift, 0, 0});
    Generated g;
    library.into(g, std::nullopt);
    return g;
}

// ------------------------------------------------------------------------------------ the kitchen

Generated counter(const FurnitureOptions& options, const glm::vec3& d) {
    const float W = d.x, D = d.y, H = d.z, wall = options.splashback > 0.0f ? 0.09f : 0.0f;
    const float top = 0.035f, kick = std::min(0.09f, 0.12f * H), front = -0.5f * D + 0.035f, rear = 0.5f * D - wall;
    Mesh m = block({W - 0.03f, rear - front - 0.02f, H - top - kick}, {0, 0.5f * (rear + front) + 0.01f, kick}, 0.002f);
    append(m, block({W - 0.06f, rear - front - 0.07f, kick + 0.002f}, {0, 0.5f * (rear + front) + 0.03f, 0}));
    // Drawers over doors, each a slab with a thin gap around it.
    const int columns = std::max(1, static_cast<int>(std::lround((W - 0.03f) / 0.5f)));
    const float wide = (W - 0.03f) / static_cast<float>(columns), gap = 0.004f, thick = 0.02f;
    const float drawer = std::min(0.16f, 0.25f * (H - top - kick)), door = H - top - kick - drawer - 0.012f;
    Mesh handles;
    for (int i = 0; i < columns; ++i) {
        const float x = -0.5f * (W - 0.03f) + wide * (static_cast<float>(i) + 0.5f), y = front + 0.5f * thick;
        const float z = H - top - 0.008f - drawer;
        append(m, block({wide - gap, thick, drawer - gap}, {x, y, z}, 0.003f));
        // A door: a frame around a panel that lies a little deeper.
        const float w = wide - gap, frame = std::min(0.06f, 0.2f * w), foot = kick + 0.002f;
        append(m, block({w - 2 * frame + 0.01f, 0.5f * thick, door - 2 * frame + 0.01f}, {x, front + 0.75f * thick, foot + frame - 0.005f}));
        for (const float s : kSides) append(m, block({frame, thick, door}, {x + s * 0.5f * (w - frame), y, foot}, 0.002f));
        for (const float at : {foot, foot + door - frame}) append(m, block({w - 2 * frame + 0.003f, thick - 0.001f, frame}, {x, y + 0.0005f, at}, 0.002f));
        const auto handle = [&](const glm::vec3& a, const glm::vec3& b) {
            const glm::vec3 out(0, -0.028f, 0), in(0, 0.004f, 0), ease = 0.12f * (b - a);
            append(handles, make_sweep({a + in, a + 0.8f * out, a + ease + out, b - ease + out, b + 0.8f * out, b + in}, circle_profile(0.0045f, 8), false));
        };
        const float half = std::min(0.06f, 0.3f * w);
        handle({x - half, front, z + 0.5f * drawer}, {x + half, front, z + 0.5f * drawer});
        const float hinge = columns == 1 ? 1.0f : i % 2 == 0 ? 1.0f : -1.0f, hx = x + hinge * 0.5f * (w - frame);
        handle({hx, front, foot + door - 0.17f}, {hx, front, foot + door - 0.05f});
    }
    Generated g;
    g.parts.push_back({"", "counter", std::move(m), matte(options.color.value_or(srgb(0x4f6b66)), 0.45f)});
    g.parts.push_back({" worktop", "worktop", block({W, rear + 0.5f * D - 0.001f, top}, {0, 0.5f * (rear - 0.5f * D), H - top + 0.0005f}, 0.005f), wood(srgb(0xa87b4f))});
    g.parts.push_back({" handles", "handles", std::move(handles), brass()});
    if (wall <= 0.0f) return g;

    const float up = options.splashback, cap = 0.022f;
    g.parts.push_back({" wall", "low wall", block({W, wall - 0.012f, H + up - cap}, {0, 0.5f * D - 0.5f * (wall - 0.012f), 0}, 0.002f), mottled(srgb(0xe8e2d8), 0.9f, 0.95f, 1.5f, 0.0012f)});
    g.parts.push_back({" cap", "cap", block({W + 0.0f, wall + 0.004f, cap}, {0, 0.5f * D - 0.5f * (wall + 0.004f), H + up - cap + 0.0005f}, 0.005f), wood(srgb(0xa87b4f))});
    // Glazed tiles by hand: no two rows of the same shade, each a hair out of true.
    std::array<Mesh, 3> tiles;
    Random random(options.seed * 131u + 11u);
    const float high = up - cap - 0.004f;
    const int nx = std::clamp(static_cast<int>(std::lround(W / 0.1f)), 1, 60), nz = std::clamp(static_cast<int>(std::lround(high / 0.1f)), 1, 20);
    const float tx = (W - 0.004f) / static_cast<float>(nx), tz = high / static_cast<float>(nz), face = rear + 0.012f;
    for (int i = 0; i < nx; ++i) {
        for (int k = 0; k < nz; ++k) {
            const glm::vec3 at(-0.5f * (W - 0.004f) + tx * (static_cast<float>(i) + 0.5f), face - 0.004f, H + 0.003f + tz * (static_cast<float>(k) + 0.5f));
            const std::size_t shade = static_cast<std::size_t>(random.range(0.0f, 2.99f));
            const float lean = random.range(-0.7f, 0.7f), turn = random.range(-0.7f, 0.7f);
            append(tiles[shade], put(make_box({tx - 0.003f, 0.01f, tz - 0.003f}, 0.002f, 1), at, lean, turn));
        }
    }
    const glm::vec3 glaze = options.accent_color.value_or(srgb(0x4f8f9c));
    const std::array<glm::vec3, 3> shades{glaze, glaze * 0.62f, glm::mix(glaze, glm::vec3(1.0f), 0.22f)};
    for (std::size_t i = 0; i < tiles.size(); ++i) {
        if (!tiles[i].positions.empty()) g.parts.push_back({i == 0 ? " tiles" : " tiles " + std::to_string(i + 1), "tiles", std::move(tiles[i]), matte(shades[i], 0.12f)});
    }
    return g;
}

// ------------------------------------------------------------------------------- windows and walls

// Cloth that hangs in folds from x0 to x1, from height z1 down to the floor.
Mesh hanging(float x0, float x1, float top, float depth, Random& random) {
    const float wide = x1 - x0;
    const int folds = std::max(2, static_cast<int>(std::lround(wide / 0.085f))), across = folds * 10, down = 12;
    const float phase = random.range(0.0f, 6.0f), half = 0.0016f;
    const auto middle = [&](float s, float t) {  // s across, t down
        const float drift = 0.35f * std::sin(5.0f * s + phase) * t, a = glm::two_pi<float>() * static_cast<float>(folds) * s + drift;
        const float deep = depth * (0.62f + 0.38f * t) * (0.82f + 0.18f * std::sin(9.0f * s + 2.0f * phase));
        // Pulled in a little where the folds are drawn together at the top.
        return glm::vec2(x0 + wide * s + 0.012f * std::sin(2.0f * a) * t, deep * std::sin(a));
    };
    SharedVertexMesh m;
    const auto row = static_cast<std::uint32_t>(across + 1), layer = row * static_cast<std::uint32_t>(down + 1);
    for (const float side : kSides) {
        for (int k = 0; k <= down; ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(down);
            for (int i = 0; i <= across; ++i) {
                const float s = static_cast<float>(i) / static_cast<float>(across), e = 0.2f / static_cast<float>(across);
                const glm::vec2 along = glm::normalize(middle(s + e, t) - middle(s - e, t)), p = middle(s, t) + side * half * glm::vec2(along.y, -along.x);
                m.positions.push_back({p.x, p.y, top * (1.0f - t)});
            }
        }
    }
    const auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) { m.indices.insert(m.indices.end(), {a, b, c, a, c, d}); };
    for (std::uint32_t k = 0; k < static_cast<std::uint32_t>(down); ++k) {
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(across); ++i) {
            const std::uint32_t a = k * row + i, b = a + 1, c = b + row, e = a + row;  // a top left, seen from the front
            quad(layer + e, layer + c, layer + b, layer + a);
            quad(a, b, c, e);
        }
        const std::uint32_t l = k * row, r = l + row - 1;
        quad(l, l + row, layer + l + row, layer + l);
        quad(r, layer + r, layer + r + row, r + row);
    }
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(across); ++i) {
        const std::uint32_t b = static_cast<std::uint32_t>(down) * row + i;
        quad(i, layer + i, layer + i + 1, i + 1);
        quad(b, b + 1, layer + b + 1, layer + b);
    }
    return with_auto_smooth_normals(m, 60.0f);
}

Generated curtains(const FurnitureOptions& options, const glm::vec3& d) {
    const float W = d.x, D = d.y, H = d.z, knob = std::min(0.02f, 0.2f * D), rod_z = H - knob, hang = rod_z - 0.016f;
    Random random(options.seed * 71u + 1u);
    const float edge = 0.06f, share = glm::mix(0.2f, 0.5f, std::clamp(options.drawn, 0.0f, 1.0f)), wide = std::max(share * (W - 2 * edge) - 0.002f, 0.05f);
    Mesh cloth = hanging(-0.5f * W + edge, -0.5f * W + edge + wide, hang, 0.36f * D, random);
    append(cloth, hanging(0.5f * W - edge - wide, 0.5f * W - edge, hang, 0.36f * D, random));
    Material linen = mottled(options.color.value_or(srgb(0xd9c9b2)), 0.95f, 0.9f, 0.02f, 0.0003f);
    linen.subsurface = 0.35f;  // the sun behind it shines through
    linen.subsurface_radius = 0.004f;
    Mesh rod = make_sweep({{-0.5f * W + knob, 0, rod_z}, {0.5f * W - knob, 0, rod_z}}, circle_profile(0.009f, 16), false);
    for (const float s : kSides) {
        append(rod, moved(make_uv_sphere(knob, 20, 12), {s * (0.5f * W - knob), 0, rod_z}));
        append(rod, make_sweep({{s * (0.5f * W - 0.045f), 0, rod_z}, {s * (0.5f * W - 0.045f), 0.5f * D - 0.001f, rod_z}}, circle_profile(0.006f, 10), false));
        append(rod, put(make_cylinder(0.018f, 0.005f, 20), {s * (0.5f * W - 0.045f), 0.5f * D - 0.0026f, rod_z}, 90.0f));
        const int rings = std::max(3, static_cast<int>(std::lround(wide / 0.09f)));
        for (int k = 0; k < rings; ++k) {
            const float x = s * (0.5f * W - edge - wide * (static_cast<float>(k) + 0.5f) / static_cast<float>(rings));
            append(rod, put(make_torus(0.0145f, 0.0018f, 20, 6), {x, 0, rod_z - 0.004f}, 0.0f, 0.0f, 90.0f));
        }
    }
    Generated g;
    g.parts.push_back({"", "curtains", std::move(cloth), linen});
    Material metal_rod = brass();
    if (options.accent_color) metal_rod.base_color = *options.accent_color;
    g.parts.push_back({" rod", "curtain rod", std::move(rod), metal_rod});
    return g;
}

Generated picture(const FurnitureOptions& options, const glm::vec3& d) {
    const float W = d.x, D = d.y, H = d.z, small = std::min(W, H), rim = std::clamp(0.035f * small, 0.008f, 0.03f);
    const auto rect = [](float w, float h) { return std::vector<glm::vec2>{{-0.5f * w, -0.5f * h}, {0.5f * w, -0.5f * h}, {0.5f * w, 0.5f * h}, {-0.5f * w, 0.5f * h}}; };
    const glm::vec3 middle(0, 0, 0.5f * H);
    Generated g;
    g.parts.push_back({"", "picture", upright(make_extrusion(rect(W, H), D, {rect(W - 2 * rim, H - 2 * rim)}, 0.002f, 2), middle), wood(options.color.value_or(srgb(0x4a3222)))});
    // Each layer a little before the one behind it, all set back from the rim.
    const float back = 0.5f * D, deep = 0.35f * D, step = 0.11f * D;
    const auto layer = [&](const std::vector<glm::vec2>& shape, int level, const char* suffix, const char* kind, const glm::vec3& color) {
        g.parts.push_back({suffix, kind, upright(make_extrusion(shape, 1.3f * step), {0, back - deep - step * (static_cast<float>(level) - 0.65f), 0.5f * H}), matte(color, 0.9f)});
    };
    const float mount = 0.11f * small, w = W - 2 * rim - 2 * mount, h = H - 2 * rim - 2 * mount;
    g.parts.push_back({" mount", "mount", upright(make_extrusion(rect(W - 2 * rim + 0.004f, H - 2 * rim + 0.004f), deep), {0, back - 0.5f * deep, 0.5f * H}), plain(0xf3efe6, 0.95f)});
    Random random(options.seed * 53u + 17u);
    layer(rect(w, h), 1, " print", "print", srgb(options.seed % 3 == 0 ? 0xe9d8c0 : 0xefe4d2));
    const auto disc = [&](float x, float y, float r, float from, float to) {
        std::vector<glm::vec2> p;
        for (int k = 0; k <= 40; ++k) {
            const float a = glm::radians(glm::mix(from, to, static_cast<float>(k) / 40.0f));
            p.push_back({x + r * std::cos(a), y + r * std::sin(a)});
        }
        if (to - from > 359.0f) p.pop_back();
        return p;
    };
    const float unit = std::min(w, h);
    if (options.seed % 3 == 1) {
        // Hills under a sun.
        const float side = random.next() < 0.5f ? -1.0f : 1.0f;
        layer(disc(side * 0.2f * w, 0.2f * h, 0.15f * unit, 0.0f, 360.0f), 2, " sun", "print", srgb(0xc4512d));
        const std::array<std::uint32_t, 3> colors{0xd9a35c, 0x5f7f7c, 0x2c4654};
        for (int i = 0; i < 3; ++i) {
            const float base = (0.02f - 0.17f * static_cast<float>(i)) * h, rise = 0.11f * h, turn = random.range(0.0f, 6.0f), tight = random.range(3.0f, 4.6f);
            std::vector<glm::vec2> p{{0.5f * w, -0.5f * h}};
            for (int k = 32; k >= 0; --k) {
                const float x = static_cast<float>(k) / 32.0f;
                p.push_back({(x - 0.5f) * w, base + rise * std::sin(tight * x + turn)});
            }
            p.push_back({-0.5f * w, -0.5f * h});
            layer(p, 3 + i, i == 0 ? " far hills" : i == 1 ? " hills" : " near hills", "print", srgb(colors[static_cast<std::size_t>(i)]));
        }
    } else if (options.seed % 3 == 2) {
        // Arches, one inside the other.
        const std::array<std::uint32_t, 4> colors{0x2f5561, 0xd08a4a, 0xb4482f, 0xefe4d2};
        for (int i = 0; i < 4; ++i) {
            const float r = unit * (0.4f - 0.09f * static_cast<float>(i));
            std::vector<glm::vec2> p = disc(0.0f, 0.0f, r, 0.0f, 180.0f);
            p.push_back({-r, -0.4f * h});
            p.push_back({r, -0.4f * h});
            static const char* const kNames[] = {" outer arch", " middle arch", " inner arch", " opening"};
            layer(p, 2 + i, kNames[i], "print", srgb(colors[static_cast<std::size_t>(i)]));
        }
    } else {
        // Plain shapes that balance.
        layer(disc(-0.16f * w, 0.08f * h, 0.26f * unit, 0.0f, 360.0f), 2, " circle", "print", srgb(0xcf8f45));
        layer(disc(0.16f * w, -0.06f * h, 0.3f * unit, -90.0f, 90.0f), 3, " half circle", "print", srgb(0x2f4d5c));
        layer(disc(-0.02f * w, -0.4f * h, 0.24f * unit, 0.0f, 180.0f), 4, " hill", "print", srgb(0xa9482f));
    }
    return g;
}

// Exactly as large as asked for: what was drawn is that but for a few millimeters, by its curves and leaning parts.
Generated fitted(Generated g, const glm::vec3& d) {
    Bounds all;
    for (const GeneratedPart& part : g.parts) all.expand(part.mesh.bounds());
    const glm::vec3 scale = d / all.size(), from(all.center().x, all.center().y, all.min.z);
    const glm::mat4 m = glm::translate(glm::scale(glm::mat4(1.0f), scale), -from);
    for (GeneratedPart& part : g.parts) part.mesh = transformed(part.mesh, m);
    return g;
}

}  // namespace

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
        case FurnitureKind::LoungeChair: return {0.7f, 0.78f, 0.8f};
        case FurnitureKind::Counter: return {1.5f, 0.62f, 0.9f};
        case FurnitureKind::Curtains: return {2.2f, 0.14f, 2.3f};
        case FurnitureKind::Cushion: return {0.45f, 0.15f, 0.45f};
        case FurnitureKind::Picture: return {0.8f, 0.03f, 0.55f};
        case FurnitureKind::Books: return {0.3f, 0.17f, 0.24f};
    }
    return {1.0f, 1.0f, 1.0f};
}

Generated make_furniture(const FurnitureOptions& options) {
    const glm::vec3 d = options.dimensions.value_or(default_dimensions(options.kind));
    const float least = options.kind == FurnitureKind::Picture ? 0.01f : options.kind == FurnitureKind::Cushion || options.kind == FurnitureKind::Curtains || options.kind == FurnitureKind::Books ? 0.05f : 0.1f;
    require(d.x >= 0.1f && d.y >= least && d.z >= 0.1f && d.x <= 20.0f && d.y <= 20.0f && d.z <= 20.0f,
            "'dimensions' must each be between 0.1 and 20 meters (the depth of a picture from 0.01, of curtains, cushions and books from 0.05)");
    require(options.filled >= 0.0f && options.filled <= 1.0f, "'filled' must be between 0 and 1");
    require(options.drawn >= 0.0f && options.drawn <= 1.0f, "'drawn' must be between 0 and 1");
    require(options.throw_cushions >= 0 && options.throw_cushions <= 12, "'cushions' must be between 0 and 12");
    require(options.splashback == 0.0f || (options.splashback >= 0.1f && options.splashback <= 3.0f), "'splashback' must be between 0.1 and 3 meters, or 0 for none");
    const bool simple = options.style == FurnitureStyle::Simple;
    switch (options.kind) {
        case FurnitureKind::Table: return simple ? make_simple_furniture(options) : fitted(table(options, d), d);
        case FurnitureKind::Chair: return simple ? make_simple_furniture(options) : fitted(chair(options, d), d);
        case FurnitureKind::Sofa:
        case FurnitureKind::Armchair: return simple ? make_simple_furniture(options) : fitted(sofa(options, d), d);
        case FurnitureKind::Bookcase: return bookcase(options, d);
        case FurnitureKind::LoungeChair: return fitted(lounge_chair(options, d), d);
        case FurnitureKind::Counter: return fitted(counter(options, d), d + glm::vec3(0, 0, options.splashback));
        case FurnitureKind::Curtains: return fitted(curtains(options, d), d);
        case FurnitureKind::Books: return fitted(books(options, d), d);
        case FurnitureKind::Picture: return fitted(picture(options, d), d);
        case FurnitureKind::Cushion: {
            Generated g;
            Mesh m = throw_cushion(d, options.seed);
            g.parts.push_back({"", "cushion", std::move(m), fabric(options.color.value_or(srgb(kThrowColors[(options.seed - 1u) % kThrowColors.size()])))});
            return fitted(std::move(g), d);
        }
        default: return make_simple_furniture(options);
    }
}

}  // namespace shapeword::ops
