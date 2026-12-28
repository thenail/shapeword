// make_body: a field of distances built from the figure's joints, its zero surface as a mesh (surface nets over the
// cells near it, every point then moved onto the surface), a picture painted from the joints' colors and the marks,
// eyes set into their lids, and strands of fur whose length, color and lie change over the skin.

#include "shapeword/ops/body.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "random.hpp"
#include "shapeword/core/cores.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/remesh.hpp"
#include "shapeword/ops/uv_project.hpp"

namespace shapeword::ops {
namespace {

constexpr float kFar = 1e9f;

void in_parallel(std::size_t count, const std::function<void(std::size_t)>& work) {
    const std::size_t threads = std::min<std::size_t>(usable_cores(), count);
    if (threads <= 1) {
        for (std::size_t i = 0; i < count; ++i) work(i);
        return;
    }
    std::atomic<std::size_t> next{0};
    const auto run = [&] {
        for (std::size_t i = next++; i < count; i = next++) work(i);
    };
    std::vector<std::thread> pool;
    for (std::size_t t = 1; t < threads; ++t) pool.emplace_back(run);
    run();
    for (std::thread& t : pool) t.join();
}

float hash01(int x, int y, int z, std::uint32_t seed) {
    std::uint32_t h = seed * 374761393u + static_cast<std::uint32_t>(x) * 668265263u + static_cast<std::uint32_t>(y) * 2147483647u + static_cast<std::uint32_t>(z) * 1274126177u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<float>(h & 0xffffffu) / 16777215.0f;
}

// Smooth noise from -1 to 1.
float noise(const glm::vec3& p, std::uint32_t seed) {
    const glm::vec3 f = glm::floor(p), t = p - f, s = t * t * (3.0f - 2.0f * t);
    const int x = static_cast<int>(f.x), y = static_cast<int>(f.y), z = static_cast<int>(f.z);
    float sum = 0.0f;
    for (int k = 0; k < 8; ++k) {
        const int i = k & 1, j = (k >> 1) & 1, l = (k >> 2) & 1;
        sum += hash01(x + i, y + j, z + l, seed) * (i ? s.x : 1.0f - s.x) * (j ? s.y : 1.0f - s.y) * (l ? s.z : 1.0f - s.z);
    }
    return 2.0f * sum - 1.0f;
}

float to_srgb(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }
std::uint8_t byte_of(float v) { return static_cast<std::uint8_t>(std::lround(255.0f * std::clamp(v, 0.0f, 1.0f))); }

glm::quat turned(const glm::vec3& degrees) {
    const glm::vec3 r = glm::radians(degrees);
    return glm::angleAxis(r.z, glm::vec3(0, 0, 1)) * glm::angleAxis(r.y, glm::vec3(0, 1, 0)) * glm::angleAxis(r.x, glm::vec3(1, 0, 0));
}

// A place on the figure: an ellipsoid (or a softened box) with its middle, half sizes and turn.
struct Node {
    glm::vec3 at{0.0f};
    glm::vec3 half{0.05f};
    glm::quat turn{1, 0, 0, 0};
    float power = 2.0f;
};

float power_of(float round) { return 2.0f / std::clamp(round, 0.16f, 1.0f); }

// About how far p is from an ellipsoid's surface, below 0 inside; exact to first order near it.
float ellipsoid(const glm::vec3& q, const glm::vec3& s, float power) {
    const glm::vec3 a = glm::abs(q) / s;
    if (power == 2.0f) {
        const float k0 = glm::length(a), k1 = glm::length(a / s);
        return k1 > 1e-9f ? k0 * (k0 - 1.0f) / k1 : -std::min({s.x, s.y, s.z});
    }
    const float most = std::max({a.x, a.y, a.z});
    if (most < 1e-6f) return -std::min({s.x, s.y, s.z});
    const glm::vec3 b = a / most;  // the powers of large numbers stay small
    const float sum = std::pow(b.x, power) + std::pow(b.y, power) + std::pow(b.z, power), k0 = most * std::pow(sum, 1.0f / power);
    const glm::vec3 g = glm::vec3(std::pow(b.x, power - 1.0f), std::pow(b.y, power - 1.0f), std::pow(b.z, power - 1.0f)) / s * std::pow(sum, 1.0f / power - 1.0f);
    return (k0 - 1.0f) / std::max(glm::length(g), 1e-9f);
}

// The part between a joint (at its end) and the one it hangs from: an ellipsoid that runs along a curve and changes
// its size on the way, or, for a ball, only the ellipsoid at its end.
struct Stretch {
    Node a, b;
    glm::vec3 c[4]{}, h[4]{};         // the curve and the half sizes along it: h[0] + h[1] t + ...
    glm::vec3 least{0.0f};            // the size goes no lower
    int joint = 0;                    // whose part this is
    bool ball = false, turns = false, twists = false;
    float thick = 0.0f;               // the largest half size
    int web = -1;                     // a skin stretched between three joints: which web's
    glm::vec3 corner[3]{};
    int corners[3]{};
    glm::vec3 low{0.0f}, high{0.0f};  // the box around it

    Node node(float t) const {
        Node n;
        n.at = c[0] + t * (c[1] + t * (c[2] + t * c[3]));
        n.half = glm::max(h[0] + t * (h[1] + t * (h[2] + t * h[3])), least);
        n.turn = twists ? glm::slerp(a.turn, b.turn, t) : b.turn;
        n.power = a.power + (b.power - a.power) * t;
        return n;
    }
    float distance(const glm::vec3& p, float t) const {
        const Node n = node(t);
        return ellipsoid(turns ? glm::conjugate(n.turn) * (p - n.at) : p - n.at, n.half, n.power);
    }
    // Ready to be asked: after a, b (and c and h, if it is not straight) are set.
    void finish() {
        const glm::quat none(1, 0, 0, 0);
        turns = !(a.turn == none && b.turn == none);
        twists = !(a.turn == b.turn);
        low = glm::vec3(kFar), high = glm::vec3(-kFar);
        if (web >= 0) {
            for (const glm::vec3& q : corner) low = glm::min(low, q - 1.02f * thick), high = glm::max(high, q + 1.02f * thick);
            return;
        }
        thick = std::max({a.half.x, a.half.y, a.half.z, b.half.x, b.half.y, b.half.z});
        for (int k = ball ? 8 : 0; k <= 8; ++k) {
            const Node n = ball ? b : node(static_cast<float>(k) / 8.0f);
            const float r = std::max({n.half.x, n.half.y, n.half.z}) * (n.power > 2.0f ? 1.45f : 1.0f);
            const glm::vec3 reach = turns || n.power > 2.0f ? glm::vec3(r) : n.half;
            low = glm::min(low, n.at - 1.02f * reach), high = glm::max(high, n.at + 1.02f * reach);
        }
    }
    void straight() {
        c[0] = a.at, c[1] = b.at - a.at, h[0] = a.half, h[1] = b.half - a.half;
        least = glm::min(a.half, b.half);
    }
};

struct Near {
    float distance = kFar;
    float share = 1.0f;  // of the way from the joint above
    glm::vec3 corners{0.0f};  // a web's: how near each is
};

// How far p is from the triangle's plane piece, and where on it: the shares of its three corners.
Near near_web(const Stretch& s, const glm::vec3& p) {
    const glm::vec3 &a = s.corner[0], &b = s.corner[1], &c = s.corner[2];
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d00 = glm::dot(ab, ab), d01 = glm::dot(ab, ac), d11 = glm::dot(ac, ac), d20 = glm::dot(ap, ab), d21 = glm::dot(ap, ac);
    const float area = d00 * d11 - d01 * d01;
    float v = area > 1e-14f ? (d11 * d20 - d01 * d21) / area : -1.0f, w = area > 1e-14f ? (d00 * d21 - d01 * d20) / area : -1.0f;
    if (v < 0.0f || w < 0.0f || v + w > 1.0f) {  // beside it: on the nearest edge
        float best = kFar;
        const auto edge = [&](const glm::vec3& from, const glm::vec3& to, const glm::vec2& vw0, const glm::vec2& vw1) {
            const glm::vec3 e = to - from;
            const float t = std::clamp(glm::dot(p - from, e) / std::max(glm::dot(e, e), 1e-14f), 0.0f, 1.0f), d = glm::length(p - from - e * t);
            if (d < best) best = d, v = glm::mix(vw0.x, vw1.x, t), w = glm::mix(vw0.y, vw1.y, t);
        };
        edge(a, b, {0, 0}, {1, 0}), edge(b, c, {1, 0}, {0, 1}), edge(c, a, {0, 1}, {0, 0});
    }
    Near n;
    n.corners = glm::vec3(1.0f - v - w, v, w);
    n.distance = glm::length(p - a - ab * v - ac * w) - s.thick;
    return n;
}

// Farther than `limit` is not worked out closely.
Near near_stretch(const Stretch& s, const glm::vec3& p, float limit = kFar) {
    if (s.web >= 0) return near_web(s, p);
    if (s.ball) return {ellipsoid(s.turns ? glm::conjugate(s.b.turn) * (p - s.b.at) : p - s.b.at, s.b.half, s.b.power), 1.0f, {}};
    // The place on it that comes closest: looked for in five places, then closer and closer around the best.
    float best = kFar, t = 0.0f;
    for (int k = 0; k < 5; ++k) {
        const float d = s.distance(p, 0.25f * static_cast<float>(k));
        if (d < best) best = d, t = 0.25f * static_cast<float>(k);
    }
    if (best > limit + s.thick) return {best, t, {}};
    float step = 0.125f;
    for (int k = 0; k < 4; ++k, step *= 0.4f) {
        const float t0 = std::max(t - step, 0.0f), t1 = std::min(t + step, 1.0f), at = t, there = best;
        const float d0 = t0 < at ? s.distance(p, t0) : there, d1 = t1 > at ? s.distance(p, t1) : there;
        if (d0 < best) best = d0, t = t0;
        if (d1 < best) best = d1, t = t1;
        if (t0 >= at || t1 <= at) continue;
        // The bottom of the parabola through the three.
        const float x0 = t0 - at, x1 = t1 - at, y0 = (d0 - there) / x0, y1 = (d1 - there) / x1, bend = (y1 - y0) / (x1 - x0);
        if (!(bend > 1e-12f)) continue;
        const float to = std::clamp(at - 0.5f * (y0 - bend * x0) / bend, t0, t1), d = s.distance(p, to);
        if (d < best) best = d, t = to;
    }
    return {best, t, {}};
}

float box_distance(const glm::vec3& p, const glm::vec3& low, const glm::vec3& high) {
    return glm::length(glm::max(glm::max(low - p, p - high), glm::vec3(0.0f)));
}

float soft_least(float a, float b, float k) {
    if (!(k > 0.0f)) return std::min(a, b);
    const float h = std::max(k - std::abs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}
float soft_most(float a, float b, float k) { return -soft_least(-a, -b, k); }

// Joints that run on from each other without a branch: one tube.
struct Chain {
    std::vector<Stretch> stretches;
    int above = -1;           // the chain it leaves
    glm::vec3 branch{0.0f};   // where
    float reach = 0.0f;       // how thick it is there
    float blend = 0.0f;       // meters
    glm::vec3 low{0.0f}, high{0.0f};
};

struct Cut {
    std::vector<Stretch> stretches;
    float blend = 0.0f;
    glm::vec3 low{0.0f}, high{0.0f};
};

struct Socket {
    glm::vec3 at{0.0f}, look{0, -1, 0}, side{1, 0, 0}, up{0, 0, 1};
    float radius = 0.01f, open = 0.7f;
};

// A small thing that needs a finer grid.
struct Fine {
    glm::vec3 low{0.0f}, high{0.0f};
    float cell = 0.0f;
};

struct Piece {
    std::vector<Fine> fine;
    std::vector<Chain> chains;
    std::vector<Cut> cuts;
    std::vector<Socket> sockets;
    glm::vec3 low{0.0f}, high{0.0f};

    float distance(const glm::vec3& p) const {
        float all = kFar;
        for (const Chain& c : chains) {
            if (all < kFar && box_distance(p, c.low, c.high) > std::max(all, 0.0f) + c.blend) continue;
            float d = kFar;
            for (const Stretch& s : c.stretches) {
                if (box_distance(p, s.low, s.high) <= std::max(d, 0.0f)) d = std::min(d, near_stretch(s, p, d).distance);
            }
            if (all == kFar) {
                all = d;
                continue;
            }
            // It flows into what it leaves around the branch only: two legs side by side stay two.
            const float off = glm::length(p - c.branch) / std::max(c.reach, 1e-6f);
            const float k = c.reach > 0.0f ? c.blend * std::clamp(2.0f - 0.8f * off, 0.06f, 1.0f) : c.blend;
            all = soft_least(all, d, k);
        }
        for (const Socket& e : sockets) {
            const float to = glm::length(p - e.at);
            if (to > 3.0f * e.radius) continue;
            const float r = e.radius;
            all = soft_least(all, to - 1.13f * r, 0.7f * r);  // the lids
            const glm::vec3 q(glm::dot(p - e.at, e.side), glm::dot(p - e.at, e.look), glm::dot(p - e.at, e.up));
            // An almond: narrower toward its corners.
            const float width = 1.02f * r, height = std::max(width * e.open, 0.05f * r);
            const float corner = std::clamp(1.0f - 0.45f * (q.x / width) * (q.x / width), 0.3f, 1.0f);
            const float hole = ellipsoid(q - glm::vec3(0, 1.05f * r, 0), glm::vec3(width, 1.0f * r, height * corner), 2.0f);
            all = soft_most(all, -hole, 0.10f * r);
        }
        for (const Cut& c : cuts) {
            if (box_distance(p, c.low, c.high) > c.blend + 0.02f * glm::length(high - low)) continue;
            float d = kFar;
            for (const Stretch& s : c.stretches) d = std::min(d, near_stretch(s, p).distance);
            all = soft_most(all, -d, c.blend);
        }
        return all;
    }
    // At least so far from it, on the safe side.
    float at_least(const glm::vec3& p) const {
        float least = kFar;
        for (const Chain& c : chains) {
            for (const Stretch& s : c.stretches) least = std::min(least, box_distance(p, s.low, s.high) - 0.25f * c.blend);
        }
        for (const Socket& e : sockets) least = std::min(least, glm::length(p - e.at) - 1.4f * e.radius);
        return least;
    }
    // Its slope at p, from four points around it; `value` gets the distance there.
    glm::vec3 gradient(const glm::vec3& p, float h, float* value = nullptr) const {
        static const glm::vec3 k[4] = {{1, -1, -1}, {-1, -1, 1}, {-1, 1, -1}, {1, 1, 1}};
        glm::vec3 g(0.0f);
        float sum = 0.0f;
        for (const glm::vec3& e : k) {
            const float d = distance(p + h * e);
            g += e * d, sum += d;
        }
        if (value != nullptr) *value = 0.25f * sum;
        return g / (4.0f * h);
    }
};

// The figure as it stands, each joint turned with what it hangs from.
struct Figure {
    const BodyOptions& o;
    std::vector<glm::mat4> place;      // from rest to where it is now
    std::vector<glm::quat> turn;
    std::vector<Node> nodes;
    std::vector<std::vector<int>> below;
    std::vector<int> on_from;          // the joint a joint runs on from without a branch, or -1
    std::vector<int> piece_of;
    std::vector<Piece> pieces;
    std::vector<std::vector<const Stretch*>> parts;  // of each piece: all of its stretches
    std::vector<glm::vec3> flow;       // of each joint: which way fur lies on its part
    float scale = 1.0f;                // the whole body's longest side

    explicit Figure(const BodyOptions& options) : o(options) {
        const std::size_t n = o.joints.size();
        place.resize(n), turn.resize(n), nodes.resize(n), below.resize(n), on_from.assign(n, -1), piece_of.assign(n, 0), flow.assign(n, glm::vec3(0.0f));
        for (std::size_t j = 0; j < n; ++j) {
            const BodyJoint& joint = o.joints[j];
            const glm::mat4 up = joint.from >= 0 ? place[static_cast<std::size_t>(joint.from)] : glm::mat4(1.0f);
            const glm::quat own = turned(joint.turn);
            place[j] = up * glm::translate(glm::mat4(1.0f), joint.at) * glm::mat4_cast(own) * glm::translate(glm::mat4(1.0f), -joint.at);
            turn[j] = (joint.from >= 0 ? turn[static_cast<std::size_t>(joint.from)] : glm::quat(1, 0, 0, 0)) * own;
            nodes[j] = {glm::vec3(place[j] * glm::vec4(joint.at, 1.0f)), 0.5f * joint.size, turn[j], power_of(joint.round)};
            if (joint.from >= 0) below[static_cast<std::size_t>(joint.from)].push_back(static_cast<int>(j));
        }
        // Where a joint has several others below it, one of them runs on: the one that goes straightest on, and is about as thick.
        for (std::size_t j = 0; j < n; ++j) {
            int best = -1;
            float most = -2.0f;
            const int up = o.joints[j].from;
            for (const int c : below[j]) {
                const BodyJoint& child = o.joints[static_cast<std::size_t>(c)];
                if (child.hard || child.limb) continue;
                const glm::vec3 on = child.at - o.joints[j].at;
                const glm::vec3 before = up >= 0 ? o.joints[j].at - o.joints[static_cast<std::size_t>(up)].at : on;
                const float straight = glm::length(on) > 1e-9f && glm::length(before) > 1e-9f ? glm::dot(glm::normalize(on), glm::normalize(before)) : 0.0f;
                const float a = glm::length(child.size), b = glm::length(o.joints[j].size);
                const float score = 0.5f * straight + std::min(a, b) / std::max({a, b, 1e-9f}) - (std::abs(child.at.x) > 1e-4f && std::abs(o.joints[j].at.x) < 1e-4f ? 0.7f : 0.0f);
                if (score > most) most = score, best = c;
            }
            if (best >= 0) on_from[static_cast<std::size_t>(best)] = static_cast<int>(j);
        }
        build();
        lay_fur();
    }

    void build() {
        std::vector<int> chain_of(o.joints.size(), 0);
        for (std::size_t j = 0; j < o.joints.size(); ++j) {
            const BodyJoint& joint = o.joints[j];
            const Node& here = nodes[j];
            const int up = joint.from;
            const bool starts = up < 0 || joint.hard;
            if (starts) {
                piece_of[j] = static_cast<int>(pieces.size());
                pieces.emplace_back();
                pieces.back().chains.emplace_back();
                chain_of[j] = 0;
            } else {
                piece_of[j] = piece_of[static_cast<std::size_t>(up)];
            }
            Piece& piece = pieces[static_cast<std::size_t>(piece_of[j])];
            if (!starts) {
                if (on_from[j] == up) {
                    chain_of[j] = chain_of[static_cast<std::size_t>(up)];
                } else {
                    chain_of[j] = static_cast<int>(piece.chains.size());
                    Chain chain;
                    chain.above = chain_of[static_cast<std::size_t>(up)];
                    piece.chains.push_back(chain);
                }
            }
            Chain& chain = piece.chains[static_cast<std::size_t>(chain_of[j])];
            Stretch ball;
            ball.a = ball.b = here;
            ball.ball = true;
            ball.joint = static_cast<int>(j);
            ball.finish();
            chain.stretches.push_back(ball);
            if (up < 0) continue;
            const Node& above = nodes[static_cast<std::size_t>(up)];
            if (glm::length(here.at - above.at) < 1e-6f) continue;
            if (joint.limb || joint.hard) {
                if (joint.limb && *joint.limb > 0.0f) {
                    Stretch s;
                    s.a = above, s.b = here;
                    s.a.turn = s.b.turn = turn[static_cast<std::size_t>(up)];
                    s.a.half = s.b.half = glm::vec3(0.5f * *joint.limb);
                    s.a.power = s.b.power = 2.0f;
                    s.joint = static_cast<int>(j);
                    s.straight();
                    s.finish();
                    chain.stretches.push_back(s);
                    chain.branch = above.at, chain.reach = 0.5f * *joint.limb, chain.blend = joint.blend * 0.5f * *joint.limb;
                }
                continue;
            }
            Node start = above;
            const bool runs_on = on_from[j] == up;
            if (!runs_on) {
                start.half = glm::min(above.half, 1.25f * here.half);  // a branch starts about as thick as it goes on
                const float r = std::cbrt(start.half.x * start.half.y * start.half.z);
                const float into = std::min({above.half.x, above.half.y, above.half.z});
                chain.branch = above.at + glm::normalize(here.at - above.at) * into;
                chain.reach = 1.4f * r;
                chain.blend = joint.blend * 0.9f * r;
            }
            // Curved through the joints before and after where they run on, in short stretches.
            const int before = runs_on ? o.joints[static_cast<std::size_t>(up)].from : -1;
            const bool earlier = before >= 0 && on_from[static_cast<std::size_t>(up)] == before && piece_of[static_cast<std::size_t>(before)] == piece_of[j];
            int after = -1;
            for (const int c : below[j]) {
                if (on_from[static_cast<std::size_t>(c)] == static_cast<int>(j)) after = c;
            }
            const Node first = earlier ? nodes[static_cast<std::size_t>(before)] : start, last = after >= 0 ? nodes[static_cast<std::size_t>(after)] : here;
            const glm::vec3 p0 = earlier ? first.at : 2.0f * start.at - here.at, p3 = after >= 0 ? last.at : 2.0f * here.at - start.at;
            Stretch s;
            s.a = start, s.b = here;
            s.joint = static_cast<int>(j);
            const auto curve = [](const glm::vec3& q0, const glm::vec3& q1, const glm::vec3& q2, const glm::vec3& q3, glm::vec3 (&out)[4]) {
                out[0] = q1, out[1] = 0.5f * (q2 - q0), out[2] = 0.5f * (2.0f * q0 - 5.0f * q1 + 4.0f * q2 - q3), out[3] = 0.5f * (3.0f * q1 - q0 - 3.0f * q2 + q3);
            };
            curve(p0, start.at, here.at, p3, s.c);
            curve(first.half, start.half, here.half, last.half, s.h);
            s.least = 0.8f * glm::min(start.half, here.half);
            s.finish();
            chain.stretches.push_back(s);
        }
        for (std::size_t w = 0; w < o.webs.size(); ++w) {
            const BodyWeb& web = o.webs[w];
            Chain chain;
            const float thick = web.thick > 0.0f ? web.thick : 0.02f * glm::length(nodes[static_cast<std::size_t>(web.joints[1])].at - nodes[static_cast<std::size_t>(web.joints[0])].at);
            chain.blend = 1.5f * thick;
            for (std::size_t k = 1; k + 1 < web.joints.size(); ++k) {
                Stretch s;
                s.web = static_cast<int>(w);
                s.thick = 0.5f * thick;
                for (int c = 0; c < 3; ++c) {
                    s.corners[c] = web.joints[c == 0 ? 0 : k + static_cast<std::size_t>(c) - 1];
                    s.corner[c] = nodes[static_cast<std::size_t>(s.corners[c])].at;
                }
                s.joint = s.corners[0];
                s.finish();
                chain.stretches.push_back(s);
            }
            pieces[static_cast<std::size_t>(piece_of[static_cast<std::size_t>(web.joints[0])])].chains.push_back(std::move(chain));
        }
        for (Piece& piece : pieces) {
            for (Chain& c : piece.chains) {
                c.low = glm::vec3(kFar), c.high = glm::vec3(-kFar);
                for (const Stretch& s : c.stretches) c.low = glm::min(c.low, s.low), c.high = glm::max(c.high, s.high);
            }
        }
        for (const BodyArea& c : o.carve) {
            Cut cut;
            cut.stretches = area(c);
            float least = kFar;
            cut.low = glm::vec3(kFar), cut.high = glm::vec3(-kFar);
            for (const Stretch& s : cut.stretches) {
                least = std::min({least, s.b.half.x, s.b.half.y, s.b.half.z});
                cut.low = glm::min(cut.low, s.low), cut.high = glm::max(cut.high, s.high);
            }
            cut.blend = c.soft * least;
            pieces[static_cast<std::size_t>(piece_of[static_cast<std::size_t>(c.on)])].fine.push_back({cut.low, cut.high, 0.6f * least});
            pieces[static_cast<std::size_t>(piece_of[static_cast<std::size_t>(c.on)])].cuts.push_back(std::move(cut));
        }
        for (std::size_t j = 0; j < o.joints.size(); ++j) {
            const Node& n = nodes[j];
            const float least = std::min({n.half.x, n.half.y, n.half.z});
            pieces[static_cast<std::size_t>(piece_of[j])].fine.push_back({n.at - n.half, n.at + n.half, 0.28f * least});
        }
        for (const BodyEye& e : o.eyes) {
            if (e.open > 0.0f) {
                Piece& piece = pieces[static_cast<std::size_t>(piece_of[static_cast<std::size_t>(e.on)])];
                const Socket s = socket(e);
                piece.fine.push_back({s.at - 1.2f * s.radius, s.at + 1.2f * s.radius, 0.09f * s.radius});
                piece.sockets.push_back(s);
            }
        }
        glm::vec3 low(kFar), high(-kFar);
        parts.resize(pieces.size());
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            Piece& piece = pieces[i];
            piece.low = glm::vec3(kFar), piece.high = glm::vec3(-kFar);
            for (const Chain& c : piece.chains) {
                for (const Stretch& s : c.stretches) {
                    piece.low = glm::min(piece.low, s.low), piece.high = glm::max(piece.high, s.high);
                    parts[i].push_back(&s);
                }
            }
            for (const Socket& e : piece.sockets) piece.low = glm::min(piece.low, e.at - 1.3f * e.radius), piece.high = glm::max(piece.high, e.at + 1.3f * e.radius);
            low = glm::min(low, piece.low), high = glm::max(high, piece.high);
        }
        const glm::vec3 size = high - low;
        scale = std::max({size.x, size.y, size.z});
    }

    std::vector<Stretch> area(const BodyArea& a) const {
        std::vector<Stretch> out;
        const std::size_t j = static_cast<std::size_t>(a.on);
        std::vector<Node> along;
        for (const glm::vec3& p : a.at) along.push_back({glm::vec3(place[j] * glm::vec4(p, 1.0f)), 0.5f * a.size, turn[j] * turned(a.turn), 2.0f});
        for (std::size_t k = 0; k + 1 < along.size() || k == 0; ++k) {
            Stretch s;
            s.a = along[k], s.b = along[std::min(k + 1, along.size() - 1)];
            s.ball = along.size() == 1;
            s.straight();
            s.finish();
            out.push_back(s);
        }
        return out;
    }

    Socket socket(const BodyEye& e) const {
        const std::size_t j = static_cast<std::size_t>(e.on);
        Socket s;
        s.at = glm::vec3(place[j] * glm::vec4(e.at, 1.0f));
        const glm::vec3 look = glm::normalize(e.look);
        glm::vec3 side = glm::cross(look, glm::vec3(0, 0, 1));
        side = glm::length(side) > 1e-4f ? glm::normalize(side) : glm::vec3(1, 0, 0);
        if (side.x < 0.0f) side = -side;
        // The outer corner up by `tilt`: outward is away from the body's middle.
        const float out = e.at.x < 0.0f ? -1.0f : 1.0f, a = glm::radians(e.tilt) * out;
        const glm::vec3 up = glm::normalize(glm::cross(side, look)) * (glm::cross(side, look).z < 0.0f ? -1.0f : 1.0f);
        s.look = turn[j] * look;
        s.side = turn[j] * (side * std::cos(a) + up * std::sin(a));
        s.up = turn[j] * (up * std::cos(a) - side * std::sin(a));
        s.radius = 0.5f * e.size;
        s.open = e.open;
        return s;
    }

    // Fur lies away from one joint, along the figure.
    void lay_fur() {
        const std::size_t n = o.joints.size(), start = static_cast<std::size_t>(o.fur.flow_from.value_or(0));
        std::vector<float> way(n, kFar);
        way[start] = 0.0f;
        std::vector<std::size_t> open{start};
        for (std::size_t k = 0; k < open.size(); ++k) {
            const std::size_t j = open[k];
            std::vector<int> next = below[j];
            if (o.joints[j].from >= 0) next.push_back(o.joints[j].from);
            for (const int c : next) {
                const std::size_t i = static_cast<std::size_t>(c);
                if (way[i] < kFar) continue;
                way[i] = way[j] + glm::length(nodes[i].at - nodes[j].at);
                open.push_back(i);
            }
        }
        for (std::size_t j = 0; j < n; ++j) {
            const int up = o.joints[j].from;
            if (up < 0) continue;
            const glm::vec3 d = nodes[j].at - nodes[static_cast<std::size_t>(up)].at;
            if (glm::length(d) > 1e-6f) flow[j] = glm::normalize(d) * (way[j] >= way[static_cast<std::size_t>(up)] ? 1.0f : -1.0f);
        }
        if (o.joints[0].from < 0 && !below[0].empty()) flow[0] = flow[static_cast<std::size_t>(below[0].front())];
    }
};

// What the skin is at a place: a mix of the parts near it.
struct Look {
    glm::vec3 color{0.0f}, glow{0.0f}, flow{0.0f};
    float roughness = 0.0f, metallic = 0.0f, fur = 0.0f;
};

// A part near a place, with its weight there.
struct Pull {
    const Stretch* part = nullptr;
    float weight = 0.0f, share = 1.0f;
    glm::vec3 corners{0.0f};
};

class Painter {
public:
    explicit Painter(const Figure& figure) : f_(figure) {
        for (const BodyArea& m : f_.o.marks) marks_.push_back({&m, f_.area(m), f_.piece_of[static_cast<std::size_t>(m.on)]});
        for (Mark& m : marks_) {
            m.low = glm::vec3(kFar), m.high = glm::vec3(-kFar);
            for (const Stretch& s : m.stretches) m.low = glm::min(m.low, s.low), m.high = glm::max(m.high, s.high);
            m.reach = 0.5f * std::max({m.area->size.x, m.area->size.y, m.area->size.z});
        }
    }

    // The parts near p with their weights, adding up to 1.
    void near(std::size_t piece, const glm::vec3& p, float softness, std::vector<Pull>& out) const {
        out.clear();
        float least = kFar;
        for (const Stretch* s : f_.parts[piece]) {
            if (box_distance(p, s->low, s->high) > std::max(least, 0.0f) + 4.0f * softness * f_.scale) continue;
            const Near n = near_stretch(*s, p, least + 4.0f * softness * f_.scale);
            least = std::min(least, n.distance);
            out.push_back({s, n.distance, n.share, n.corners});
        }
        float sum = 0.0f;
        for (Pull& n : out) {
            const float r = n.part->web >= 0 ? n.part->thick : std::min({n.part->b.half.x, n.part->b.half.y, n.part->b.half.z});
            n.weight = std::exp(-(n.weight - least) / std::max(softness * std::min(8.0f * r, f_.scale), 1e-7f));
            sum += n.weight;
        }
        for (Pull& n : out) n.weight /= sum;
    }

    Look look(std::size_t piece, const glm::vec3& p, std::vector<Pull>& scratch) const {
        Look out;
        near(piece, p, 0.02f, scratch);
        for (const auto& [s, w, share, corners] : scratch) {
            if (s->web >= 0) {
                const BodyWeb& web = f_.o.webs[static_cast<std::size_t>(s->web)];
                for (int c = 0; c < 3; ++c) {
                    const BodyJoint& j = f_.o.joints[static_cast<std::size_t>(s->corners[c])];
                    const float part = w * corners[c];
                    out.color += part * web.color.value_or(j.color);
                    out.roughness += part * j.roughness, out.metallic += part * j.metallic;
                }
                continue;
            }
            const BodyJoint& j = f_.o.joints[static_cast<std::size_t>(s->joint)];
            float t = 1.0f;
            const BodyJoint* up = nullptr;
            if (!j.hard && !j.limb && j.from >= 0) {
                up = &f_.o.joints[static_cast<std::size_t>(j.from)];
                t = glm::smoothstep(0.5f - 0.5f * j.fade - 1e-3f, 0.5f + 0.5f * j.fade + 1e-3f, share);
            }
            const glm::vec3 own = !s->ball && (j.limb || j.hard) ? j.limb_color : j.color;
            out.color += w * (up != nullptr ? glm::mix(up->color, own, t) : own);
            out.glow += w * (up != nullptr ? glm::mix(up->glow, j.glow, t) : j.glow);
            out.roughness += w * (up != nullptr ? glm::mix(up->roughness, j.roughness, t) : j.roughness);
            out.metallic += w * (up != nullptr ? glm::mix(up->metallic, j.metallic, t) : j.metallic);
            out.fur += w * (up != nullptr ? glm::mix(up->fur, j.fur, t) : j.fur);
            out.flow += w * f_.flow[static_cast<std::size_t>(s->joint)];
        }
        for (const Mark& m : marks_) {
            if (m.piece != static_cast<int>(piece)) continue;
            const float soft = m.area->soft;
            if (box_distance(p, m.low, m.high) > m.reach * (soft + 0.3f)) continue;
            // How far out it is, 1 on the edge; the edge is a little uneven where it is soft.
            float k = kFar;
            for (const Stretch& s : m.stretches) k = std::min(k, share_of(s, p));
            const float ragged = soft > 0.0f ? 0.35f * soft * noise(p * (7.0f / std::max(m.reach, 1e-5f)), f_.o.seed + 7u) : 0.0f;
            const float a = 1.0f - glm::smoothstep(1.0f - soft - 0.02f, 1.0f + soft + 0.02f, k + ragged);
            if (a <= 0.0f) continue;
            if (m.area->color) out.color = glm::mix(out.color, *m.area->color, a);
            if (m.area->fur) out.fur = glm::mix(out.fur, *m.area->fur, a);
        }
        if (f_.o.mottle > 0.0f) {
            const float size = 14.0f / f_.scale;
            const float n = 0.6f * noise(p * size, f_.o.seed) + 0.4f * noise(p * (3.1f * size), f_.o.seed + 3u);
            out.color *= 1.0f + 0.35f * f_.o.mottle * n;
        }
        return out;
    }

private:
    struct Mark {
        const BodyArea* area = nullptr;
        std::vector<Stretch> stretches;
        int piece = 0;
        glm::vec3 low{0.0f}, high{0.0f};
        float reach = 0.0f;
    };
    static float share_of(const Stretch& s, const glm::vec3& p) {
        const glm::quat back = glm::conjugate(s.b.turn);
        glm::vec3 q = back * (p - s.a.at) / s.b.half;
        if (!s.ball) {
            const glm::vec3 d = back * (s.b.at - s.a.at) / s.b.half;
            const float dd = glm::dot(d, d);
            q -= d * (dd > 1e-12f ? std::clamp(glm::dot(q, d) / dd, 0.0f, 1.0f) : 0.0f);
        }
        return glm::length(q);
    }
    const Figure& f_;
    std::vector<Mark> marks_;
};

// Where the lines of a grid lie along one axis: `cell` apart, and closer together through the small things there.
std::vector<float> lines_along(int axis, const Piece& piece, float cell, float finest, float ease) {
    const float low = piece.low[axis] - 3.0f * cell, high = piece.high[axis] + 3.0f * cell;
    constexpr int kSteps = 2048;
    const float step = (high - low) / kSteps;
    std::vector<float> wanted(kSteps + 1, cell);
    for (const Fine& f : piece.fine) {
        const float h = std::clamp(f.cell * ease, finest, cell);
        if (h >= cell) continue;
        const int a = std::clamp(static_cast<int>((f.low[axis] - low) / step), 0, kSteps), b = std::clamp(static_cast<int>((f.high[axis] - low) / step) + 1, 0, kSteps);
        for (int k = a; k <= b; ++k) wanted[static_cast<std::size_t>(k)] = std::min(wanted[static_cast<std::size_t>(k)], h);
    }
    // Growing slowly away from there.
    for (int k = 1; k <= kSteps; ++k) wanted[static_cast<std::size_t>(k)] = std::min(wanted[static_cast<std::size_t>(k)], wanted[static_cast<std::size_t>(k - 1)] + 0.2f * step);
    for (int k = kSteps; k-- > 0;) wanted[static_cast<std::size_t>(k)] = std::min(wanted[static_cast<std::size_t>(k)], wanted[static_cast<std::size_t>(k + 1)] + 0.2f * step);
    std::vector<float> lines{low};
    while (lines.back() < high) {
        const float at = (lines.back() - low) / step;
        lines.push_back(lines.back() + wanted[static_cast<std::size_t>(std::clamp(static_cast<int>(at + 0.5f), 0, kSteps))]);
    }
    return lines;
}

// The zero surface of one piece on a grid of about `cell` meters: one point in each cell it passes through, moved onto it.
Mesh skin_of(const Piece& piece, float cell, double most) {
    std::vector<float> lines[3];
    for (float ease = 1.0f;; ease *= 1.3f) {
        double count = 1.0;
        for (int a = 0; a < 3; ++a) lines[a] = lines_along(a, piece, cell, 0.1f * cell, ease), count *= static_cast<double>(lines[a].size());
        if (count <= most) break;
        if (ease > 20.0f) cell *= 1.1f;
    }
    const glm::ivec3 n(static_cast<int>(lines[0].size()), static_cast<int>(lines[1].size()), static_cast<int>(lines[2].size()));
    const auto place = [&](int x, int y, int z) { return glm::vec3(lines[0][static_cast<std::size_t>(x)], lines[1][static_cast<std::size_t>(y)], lines[2][static_cast<std::size_t>(z)]); };
    const auto at = [&](int x, int y, int z) { return (static_cast<std::size_t>(z) * static_cast<std::size_t>(n.y) + static_cast<std::size_t>(y)) * static_cast<std::size_t>(n.x) + static_cast<std::size_t>(x); };
    std::vector<float> values(static_cast<std::size_t>(n.x) * static_cast<std::size_t>(n.y) * static_cast<std::size_t>(n.z), kFar);
    constexpr int kBlock = 8;
    const glm::ivec3 blocks = (n + kBlock - 1) / kBlock;
    in_parallel(static_cast<std::size_t>(blocks.x) * static_cast<std::size_t>(blocks.y) * static_cast<std::size_t>(blocks.z), [&](std::size_t b) {
        const glm::ivec3 k(static_cast<int>(b % static_cast<std::size_t>(blocks.x)), static_cast<int>(b / static_cast<std::size_t>(blocks.x) % static_cast<std::size_t>(blocks.y)),
                           static_cast<int>(b / (static_cast<std::size_t>(blocks.x) * static_cast<std::size_t>(blocks.y))));
        const glm::ivec3 first = k * kBlock, last = glm::min(first + kBlock, n);
        const glm::vec3 from = place(first.x, first.y, first.z), to = place(last.x - 1, last.y - 1, last.z - 1), middle = 0.5f * (from + to);
        const float half = 0.5f * glm::length(to - from) + cell;
        if (piece.at_least(middle) > half) return;  // nothing of it here
        const float deep = piece.distance(middle);
        if (deep > 3.0f * half) return;
        const auto fill = [&](const glm::ivec3& low, const glm::ivec3& high, float all) {
            for (int z = low.z; z < high.z; ++z) {
                for (int y = low.y; y < high.y; ++y) {
                    for (int x = low.x; x < high.x; ++x) values[at(x, y, z)] = all != 0.0f ? all : piece.distance(place(x, y, z));
                }
            }
        };
        if (deep < -3.0f * half) {
            fill(first, last, deep);
            return;
        }
        // The same again in eighths.
        for (int e = 0; e < 8; ++e) {
            const glm::ivec3 low = first + glm::ivec3(e & 1, (e >> 1) & 1, (e >> 2) & 1) * (kBlock / 2), high = glm::min(low + kBlock / 2, last);
            if (glm::any(glm::greaterThanEqual(low, high))) continue;
            const glm::vec3 p0 = place(low.x, low.y, low.z), p1 = place(high.x - 1, high.y - 1, high.z - 1);
            const float reach = 0.5f * glm::length(p1 - p0) + 1.2f * std::max({p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}) / 3.0f, there = piece.distance(0.5f * (p0 + p1));
            fill(low, high, std::abs(there) > 2.5f * reach ? there : 0.0f);
        }
    });
    std::vector<float> sizes;  // of the cell each point is in
    Mesh mesh;
    std::vector<std::uint32_t> point(values.size(), UINT32_MAX);
    for (int z = 0; z + 1 < n.z; ++z) {
        for (int y = 0; y + 1 < n.y; ++y) {
            for (int x = 0; x + 1 < n.x; ++x) {
                float v[8];
                int inside = 0;
                for (int c = 0; c < 8; ++c) {
                    v[c] = values[at(x + (c & 1), y + ((c >> 1) & 1), z + ((c >> 2) & 1))];
                    inside += v[c] < 0.0f;
                }
                if (inside == 0 || inside == 8) continue;
                glm::vec3 sum(0.0f);
                int crossings = 0;
                for (int c = 0; c < 8; ++c) {
                    for (int a = 0; a < 3; ++a) {
                        const int d = c | (1 << a);
                        if (d == c || (v[c] < 0.0f) == (v[d] < 0.0f)) continue;
                        const float t = std::clamp(v[c] / (v[c] - v[d]), 0.0f, 1.0f);
                        glm::vec3 q(static_cast<float>(c & 1), static_cast<float>((c >> 1) & 1), static_cast<float>((c >> 2) & 1));
                        q[a] = t;
                        sum += q;
                        ++crossings;
                    }
                }
                point[at(x, y, z)] = static_cast<std::uint32_t>(mesh.positions.size());
                const glm::vec3 corner = place(x, y, z), side = place(x + 1, y + 1, z + 1) - corner;
                mesh.positions.push_back(corner + side * (sum / static_cast<float>(crossings)));
                sizes.push_back(std::min({side.x, side.y, side.z}));
            }
        }
    }
    const auto side = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d, bool flip) {
        if (a == UINT32_MAX || b == UINT32_MAX || c == UINT32_MAX || d == UINT32_MAX) return;
        if (flip) std::swap(b, d);
        // The shorter diagonal.
        if (glm::length(mesh.positions[a] - mesh.positions[c]) <= glm::length(mesh.positions[b] - mesh.positions[d])) mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
        else mesh.indices.insert(mesh.indices.end(), {b, c, d, b, d, a});
    };
    for (int z = 1; z + 1 < n.z; ++z) {
        for (int y = 1; y + 1 < n.y; ++y) {
            for (int x = 1; x + 1 < n.x; ++x) {
                const bool here = values[at(x, y, z)] < 0.0f;
                if (here != (values[at(x + 1, y, z)] < 0.0f)) side(point[at(x, y - 1, z - 1)], point[at(x, y, z - 1)], point[at(x, y, z)], point[at(x, y - 1, z)], !here);
                if (here != (values[at(x, y + 1, z)] < 0.0f)) side(point[at(x - 1, y, z - 1)], point[at(x - 1, y, z)], point[at(x, y, z)], point[at(x, y, z - 1)], !here);
                if (here != (values[at(x, y, z + 1)] < 0.0f)) side(point[at(x - 1, y - 1, z)], point[at(x, y - 1, z)], point[at(x, y, z)], point[at(x - 1, y, z)], !here);
            }
        }
    }
    mesh.normals.resize(mesh.positions.size());
    constexpr std::size_t kSome = 2048;
    in_parallel((mesh.positions.size() + kSome - 1) / kSome, [&](std::size_t b) {
        for (std::size_t i = b * kSome; i < std::min(mesh.positions.size(), (b + 1) * kSome); ++i) {
            glm::vec3& p = mesh.positions[i];
            const glm::vec3 was = p;
            const float own = sizes[i];
            glm::vec3 g(0, 0, 1);
            for (int k = 0; k < 2; ++k) {
                float d = 0.0f;
                g = piece.gradient(p, 0.15f * own, &d);
                const float gg = glm::dot(g, g);
                if (gg < 1e-6f) break;
                glm::vec3 step = -g * (d / gg);
                if (glm::length(step) > 0.5f * own) step *= 0.5f * own / glm::length(step);
                p += step;
            }
            if (glm::length(p - was) > own) p = was;
            g = piece.gradient(p, 0.5f * own);
            mesh.normals[i] = glm::length(g) > 1e-6f ? glm::normalize(g) : glm::vec3(0, 0, 1);
        }
    });
    return mesh;
}

std::shared_ptr<Image> picture(int width, int height, const char* source) {
    auto image = std::make_shared<Image>();
    image->width = width, image->height = height;
    image->rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
    image->mime_type = "image/png";
    image->source = source;
    return image;
}

// Paints over all triangles' places in the picture, and a little beyond their edges.
void paint(const Mesh& mesh, const std::vector<int>& piece_of_face, int size, const std::function<void(std::size_t pixel, std::size_t piece, const glm::vec3& p, std::size_t thread)>& put, std::vector<std::uint8_t>& done) {
    done.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
    const std::size_t faces = mesh.indices.size() / 3;
    // By rows of the picture, so that no two threads write one pixel.
    constexpr int kRows = 32;
    const int bands = (size + kRows - 1) / kRows;
    std::vector<std::vector<std::uint32_t>> in_band(static_cast<std::size_t>(bands));
    for (std::size_t t = 0; t < faces; ++t) {
        float low = kFar, high = -kFar;
        for (std::size_t c = 0; c < 3; ++c) low = std::min(low, mesh.uvs[mesh.indices[3 * t + c]].y), high = std::max(high, mesh.uvs[mesh.indices[3 * t + c]].y);
        const int a = std::clamp(static_cast<int>(low * static_cast<float>(size) - 2.0f) / kRows, 0, bands - 1), b = std::clamp(static_cast<int>(high * static_cast<float>(size) + 2.0f) / kRows, 0, bands - 1);
        for (int k = a; k <= b; ++k) in_band[static_cast<std::size_t>(k)].push_back(static_cast<std::uint32_t>(t));
    }
    in_parallel(static_cast<std::size_t>(bands), [&](std::size_t band) {
        for (int pass = 0; pass < 2; ++pass) {  // first what lies inside, then the rims
            const float over = pass == 0 ? 1e-4f : 1.6f;
            for (const std::uint32_t t : in_band[band]) {
                glm::vec2 q[3];
                glm::vec3 p[3];
                for (std::size_t c = 0; c < 3; ++c) q[c] = mesh.uvs[mesh.indices[3 * t + c]] * static_cast<float>(size) - 0.5f, p[c] = mesh.positions[mesh.indices[3 * t + c]];
                const glm::vec2 e1 = q[1] - q[0], e2 = q[2] - q[0];
                const float area = e1.x * e2.y - e1.y * e2.x;
                if (std::abs(area) < 1e-9f) continue;
                const float longest = std::max({glm::length(e1), glm::length(e2), glm::length(q[2] - q[1])});
                const float slack = over * longest / std::abs(area);
                const int x0 = std::max(0, static_cast<int>(std::floor(std::min({q[0].x, q[1].x, q[2].x}) - over))), x1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({q[0].x, q[1].x, q[2].x}) + over)));
                const int y0 = std::max(static_cast<int>(band) * kRows, static_cast<int>(std::floor(std::min({q[0].y, q[1].y, q[2].y}) - over)));
                const int y1 = std::min({size - 1, static_cast<int>(band + 1) * kRows - 1, static_cast<int>(std::ceil(std::max({q[0].y, q[1].y, q[2].y}) + over))});
                for (int y = y0; y <= y1; ++y) {
                    for (int x = x0; x <= x1; ++x) {
                        const std::size_t pixel = static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x);
                        if (done[pixel]) continue;
                        const glm::vec2 d = glm::vec2(x, y) - q[0];
                        const float u = (d.x * e2.y - d.y * e2.x) / area, v = (e1.x * d.y - e1.y * d.x) / area;
                        if (u < -slack || v < -slack || u + v > 1.0f + slack) continue;
                        const float cu = std::clamp(u, 0.0f, 1.0f), cv = std::clamp(v, 0.0f, 1.0f - cu);
                        put(pixel, static_cast<std::size_t>(piece_of_face[t]), p[0] + (p[1] - p[0]) * cu + (p[2] - p[0]) * cv, band);
                        done[pixel] = 1;
                    }
                }
            }
        }
    });
}

// What no triangle covers takes the color next to it, so that smaller versions of the picture show no seams.
void fill_gaps(std::vector<std::uint8_t>& done, int size, std::initializer_list<Image*> pictures) {
    std::vector<std::uint32_t> now, next;
    for (std::size_t i = 0; i < done.size(); ++i) {
        if (done[i]) now.push_back(static_cast<std::uint32_t>(i));
    }
    while (!now.empty()) {
        next.clear();
        for (const std::uint32_t i : now) {
            const int x = static_cast<int>(i) % size, y = static_cast<int>(i) / size;
            for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                if (x + dx < 0 || x + dx >= size || y + dy < 0 || y + dy >= size) continue;
                const std::size_t to = static_cast<std::size_t>((y + dy) * size + x + dx);
                if (done[to]) continue;
                done[to] = 1;
                for (Image* image : pictures) {
                    if (image != nullptr) std::copy_n(image->rgba.begin() + 4 * static_cast<std::ptrdiff_t>(i), 4, image->rgba.begin() + 4 * static_cast<std::ptrdiff_t>(to));
                }
                next.push_back(static_cast<std::uint32_t>(to));
            }
        }
        std::swap(now, next);
    }
}

void check(const BodyOptions& o) {
    const auto fail = [](const std::string& what) { throw std::invalid_argument(what); };
    if (o.joints.empty()) fail("a body needs at least one joint");
    if (o.joints.size() > kMaxBodyJoints) fail("a body can have at most " + std::to_string(kMaxBodyJoints) + " joints");
    for (std::size_t j = 0; j < o.joints.size(); ++j) {
        const BodyJoint& b = o.joints[j];
        if (j == 0 ? b.from != -1 : (b.from < 0 || b.from >= static_cast<int>(j))) fail("joint '" + b.name + "' must hang from one listed before it");
        for (int k = 0; k < 3; ++k) {
            if (!(b.size[k] > 0.0f && b.size[k] <= 1000.0f)) fail("joint '" + b.name + "': 'size' must be greater than 0");
        }
    }
}

using Joints = std::array<std::uint16_t, 4>;

}  // namespace

Body make_body(const BodyOptions& options) {
    check(options);
    const Figure figure(options);
    const Painter painter(figure);
    Body body;
    body.pieces = figure.pieces.size();

    // How fine: from the whole, and finer where the figure has something thin or an eye.
    float cell = options.detail > 0.0f ? options.detail : figure.scale / 260.0f;
    if (options.draft) cell = std::max(cell * 1.6f, figure.scale / 130.0f);
    std::vector<int> piece_of_face;
    for (std::size_t i = 0; i < figure.pieces.size(); ++i) {
        const Piece& piece = figure.pieces[i];
        const glm::vec3 size = piece.high - piece.low;
        const float longest = std::max({size.x, size.y, size.z});
        const float own = std::min(cell, longest / (options.draft ? 14.0f : 28.0f));  // a small piece is round too
        Mesh part = skin_of(piece, own, options.draft ? 3e6 : 2.5e7);
        if (part.indices.empty()) {
            body.warnings.push_back("a part of the body has nothing left of it");
            continue;
        }
        piece_of_face.insert(piece_of_face.end(), part.indices.size() / 3, static_cast<int>(i));
        append(body.skin, part);
    }
    if (body.skin.indices.empty()) throw std::invalid_argument("nothing is left of the body: look at 'carve' and the sizes");
    if (options.triangles > 0 && body.skin.triangle_count() > static_cast<std::size_t>(options.triangles)) {
        // Piece by piece, so that each keeps its share and stays closed.
        const float keep = static_cast<float>(options.triangles) / static_cast<float>(body.skin.triangle_count());
        Mesh lighter;
        std::vector<int> faces;
        std::size_t first = 0;
        while (first < piece_of_face.size()) {
            std::size_t last = first;
            while (last < piece_of_face.size() && piece_of_face[last] == piece_of_face[first]) ++last;
            Mesh one;
            std::unordered_map<std::uint32_t, std::uint32_t> seen;
            for (std::size_t c = 3 * first; c < 3 * last; ++c) {
                const std::uint32_t v = body.skin.indices[c];
                const auto [it, fresh] = seen.try_emplace(v, static_cast<std::uint32_t>(one.positions.size()));
                if (fresh) one.positions.push_back(body.skin.positions[v]), one.normals.push_back(body.skin.normals[v]);
                one.indices.push_back(it->second);
            }
            Mesh less = decimate(one, std::max(keep, 12.0f / static_cast<float>(one.triangle_count())));
            faces.insert(faces.end(), less.indices.size() / 3, piece_of_face[first]);
            append(lighter, less);
            first = last;
        }
        body.skin = std::move(lighter);
        piece_of_face = std::move(faces);
    }

    // One color picture; others only where the joints differ.
    bool rough = false, glows = false;
    const BodyJoint& first = options.joints.front();
    for (const BodyJoint& j : options.joints) {
        rough = rough || j.roughness != first.roughness || j.metallic != first.metallic;
        glows = glows || j.glow != glm::vec3(0.0f);
    }
    body.skin = project_uvs(body.skin, UvProjection::Smart);
    const bool furry = std::any_of(options.joints.begin(), options.joints.end(), [](const BodyJoint& j) { return j.fur > 0.0f; }) ||
                       std::any_of(options.marks.begin(), options.marks.end(), [](const BodyArea& m) { return m.fur.value_or(0.0f) > 0.0f; });
    const int size = options.draft ? 1024 : 2048;
    const auto colors = picture(size, size, "body colors");
    const auto surface = rough ? picture(size, size, "body surface") : nullptr;
    const auto light = glows ? picture(size, size, "body glow") : nullptr;
    std::vector<std::uint8_t> done;
    paint(body.skin, piece_of_face, size, [&](std::size_t pixel, std::size_t piece, const glm::vec3& p, std::size_t) {
        thread_local std::vector<Pull> scratch;
        const Look look = painter.look(piece, p, scratch);
        for (int k = 0; k < 3; ++k) {
            const std::size_t at = 4 * pixel + static_cast<std::size_t>(k);
            colors->rgba[at] = byte_of(to_srgb(std::clamp(look.color[k], 0.0f, 1.0f)));
            if (light) light->rgba[at] = byte_of(to_srgb(std::clamp(look.glow[k], 0.0f, 1.0f)));
        }
        if (surface) surface->rgba[4 * pixel] = 255, surface->rgba[4 * pixel + 1] = byte_of(look.roughness), surface->rgba[4 * pixel + 2] = byte_of(look.metallic);
    }, done);
    fill_gaps(done, size, {colors.get(), surface.get(), light.get()});
    body.material.image = colors;
    body.material.image_mapping = ImageMapping::UV;
    body.material.image_wrap = ImageWrap::Clamp;
    body.material.base_color = glm::vec3(1.0f);
    body.material.roughness = rough ? 1.0f : first.roughness;
    body.material.metallic = rough ? 1.0f : first.metallic;
    if (surface) body.material.roughness_map = body.material.metallic_map = surface;
    if (light) body.material.emission_map = light, body.material.emission = glm::vec3(1.0f), body.material.emission_strength = 3.0f;

    // Bones: one from each joint toward the next, so that turning it does what the joint's own turn does.
    if (options.weights) {
        for (std::size_t j = 0; j < options.joints.size(); ++j) {
            const int up = options.joints[j].from;
            const glm::vec3 head = figure.nodes[j].at;
            glm::vec3 on(0.0f);
            for (const int c : figure.below[j]) {
                if (figure.on_from[static_cast<std::size_t>(c)] == static_cast<int>(j) || glm::length(on) < 1e-4f) on = figure.nodes[static_cast<std::size_t>(c)].at - head;
            }
            if (glm::length(on) < 1e-4f && up >= 0) {  // the last one: a little farther the same way
                on = head - figure.nodes[static_cast<std::size_t>(up)].at;
                if (glm::length(on) > 1e-4f) on *= std::max(0.5f * std::cbrt(options.joints[j].size.x * options.joints[j].size.y * options.joints[j].size.z), 1e-3f) / glm::length(on);
            }
            if (glm::length(on) < 1e-4f) on = glm::vec3(0, 0, std::max(0.5f * options.joints[j].size.z, 1e-3f));
            body.bones.push_back({options.joints[j].name, up, head, head + on});
        }
    }
    const auto pull = [&](std::size_t piece, const glm::vec3& p, Joints& joints, glm::vec4& weights) {
        thread_local std::vector<Pull> scratch;
        painter.near(piece, p, 0.05f, scratch);
        thread_local std::vector<float> by_bone;
        by_bone.assign(body.bones.size(), 0.0f);
        for (const auto& [s, weight, share, corners] : scratch) {
            if (s->web >= 0) {
                for (int c = 0; c < 3; ++c) by_bone[static_cast<std::size_t>(s->corners[c])] += weight * corners[c];
                continue;
            }
            // The part between two joints goes with the first of them, a joint's own shape with the joint.
            const BodyJoint& j = options.joints[static_cast<std::size_t>(s->joint)];
            by_bone[static_cast<std::size_t>(s->ball || j.from < 0 ? s->joint : j.from)] += weight * (s->ball && !j.hard ? 0.5f : 1.0f);
        }
        if (options.joints[static_cast<std::size_t>(scratch.front().part->joint)].hard) {  // stiff: with one bone only
            const auto most = std::max_element(by_bone.begin(), by_bone.end());
            for (auto it = by_bone.begin(); it != by_bone.end(); ++it) *it = it == most ? 1.0f : 0.0f;
        }
        joints = {}, weights = glm::vec4(0.0f);
        float sum = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const std::size_t b = static_cast<std::size_t>(std::max_element(by_bone.begin(), by_bone.end()) - by_bone.begin());
            if (by_bone[b] <= 0.02f && k > 0) break;
            joints[static_cast<std::size_t>(k)] = static_cast<std::uint16_t>(b), weights[k] = by_bone[b], sum += by_bone[b];
            by_bone[b] = 0.0f;
        }
        weights /= std::max(sum, 1e-9f);
    };
    if (options.weights) {
        body.skin_joints.resize(body.skin.positions.size()), body.skin_weights.resize(body.skin.positions.size());
        std::vector<int> piece_of_vertex(body.skin.positions.size(), 0);
        for (std::size_t c = 0; c < body.skin.indices.size(); ++c) piece_of_vertex[body.skin.indices[c]] = piece_of_face[c / 3];
        constexpr std::size_t kSome = 2048;
        in_parallel((body.skin.positions.size() + kSome - 1) / kSome, [&](std::size_t b) {
            for (std::size_t i = b * kSome; i < std::min(body.skin.positions.size(), (b + 1) * kSome); ++i) {
                pull(static_cast<std::size_t>(piece_of_vertex[i]), body.skin.positions[i], body.skin_joints[i], body.skin_weights[i]);
            }
        });
    }

    if (!options.eyes.empty()) {
        // Balls that look along -Y of their picture's middle: iris, darker ring, pupil, white. Each kind of eye is a tile.
        Mesh all;
        const int tile = 256, count = static_cast<int>(options.eyes.size());
        const auto image = picture(tile * count, tile, "eyes");
        for (int e = 0; e < count; ++e) {
            const BodyEye& eye = options.eyes[static_cast<std::size_t>(e)];
            const Socket s = figure.socket(eye);
            constexpr int kAround = 32, kDown = 20;
            Mesh ball;
            for (int i = 0; i <= kDown; ++i) {
                const float a = glm::pi<float>() * static_cast<float>(i) / kDown;  // from where it looks to the back
                for (int k = 0; k <= kAround; ++k) {
                    const float b = glm::two_pi<float>() * static_cast<float>(k % kAround) / kAround;
                    const glm::vec3 d = i == kDown ? -s.look : s.look * std::cos(a) + (s.side * std::cos(b) + s.up * std::sin(b)) * std::sin(a);
                    ball.positions.push_back(s.at + d * s.radius);
                    ball.normals.push_back(d);
                    const float r = 0.49f * std::min(1.0f, a / (0.5f * glm::pi<float>()));
                    ball.uvs.emplace_back((static_cast<float>(e) + 0.5f + r * std::cos(b)) / static_cast<float>(count), 0.5f - r * std::sin(b));
                }
            }
            for (int i = 0; i < kDown; ++i) {
                for (int k = 0; k < kAround; ++k) {
                    const std::uint32_t a = static_cast<std::uint32_t>(i * (kAround + 1) + k), b = a + 1, c = a + kAround + 1, d = c + 1;
                    const bool right = glm::dot(glm::cross(s.side, s.up), s.look) > 0.0f;
                    if (i > 0) ball.indices.insert(ball.indices.end(), right ? std::initializer_list<std::uint32_t>{a, c, b} : std::initializer_list<std::uint32_t>{a, b, c});
                    if (i + 1 < kDown) ball.indices.insert(ball.indices.end(), right ? std::initializer_list<std::uint32_t>{b, c, d} : std::initializer_list<std::uint32_t>{b, d, c});
                }
            }
            if (options.weights) {
                body.eye_joints.insert(body.eye_joints.end(), ball.positions.size(), Joints{static_cast<std::uint16_t>(eye.on), 0, 0, 0});
                body.eye_weights.insert(body.eye_weights.end(), ball.positions.size(), glm::vec4(1, 0, 0, 0));
            }
            append(all, ball);
            for (int y = 0; y < tile; ++y) {
                for (int x = 0; x < tile; ++x) {
                    const glm::vec2 q = (glm::vec2(x, y) + 0.5f) / static_cast<float>(tile) * 2.0f - 1.0f;
                    const float r = glm::length(q) / 0.98f, turn = std::atan2(q.y, q.x);
                    const float iris = 0.62f * eye.iris;
                    const float hole = eye.slit ? glm::length(glm::vec2(q.x / 0.32f, q.y / 0.9f)) / iris : r / (0.45f * iris);
                    const float streaks = noise(glm::vec3(std::cos(turn) * 9.0f, std::sin(turn) * 9.0f, 3.0f * r), 11u);
                    glm::vec3 c = eye.color * (0.75f + 0.55f * r / std::max(iris, 1e-3f) + 0.25f * streaks);
                    c = glm::mix(c, eye.color * 0.12f, glm::smoothstep(0.80f * iris, 0.97f * iris, r));                 // the dark ring
                    c = glm::mix(c, glm::vec3(0.80f, 0.77f, 0.72f), glm::smoothstep(0.98f * iris, 1.06f * iris, r));    // the white
                    c = glm::mix(glm::vec3(0.004f), c, glm::smoothstep(0.92f, 1.06f, hole));
                    for (int k = 0; k < 3; ++k) {
                        image->rgba[4 * (static_cast<std::size_t>(y) * static_cast<std::size_t>(tile * count) + static_cast<std::size_t>(e * tile + x)) + static_cast<std::size_t>(k)] =
                            byte_of(to_srgb(std::clamp(c[k], 0.0f, 1.0f)));
                    }
                }
            }
        }
        body.eyes = std::move(all);
        body.eye_material.image = image;
        body.eye_material.image_mapping = ImageMapping::UV;
        body.eye_material.image_wrap = ImageWrap::Clamp;
        body.eye_material.base_color = glm::vec3(1.0f);
        body.eye_material.roughness = 0.04f;
    }

    if (furry && options.fur.strands > 0) {
        // Roots spread by area and by how much fur a place has.
        const Mesh& skin = body.skin;
        const std::size_t faces = skin.indices.size() / 3;
        std::vector<double> until(faces);
        double area = 0.0;
        for (std::size_t t = 0; t < faces; ++t) {
            const glm::vec3 a = skin.positions[skin.indices[3 * t]], b = skin.positions[skin.indices[3 * t + 1]], c = skin.positions[skin.indices[3 * t + 2]];
            area += 0.5 * static_cast<double>(glm::length(glm::cross(b - a, c - a)));
            until[t] = area;
        }
        const std::size_t wanted = options.draft ? std::min<std::size_t>(options.fur.strands / 4, 30'000) : options.fur.strands;
        struct Strand {
            glm::vec3 root, normal, flow;
            glm::vec3 color;
            float length = 0.0f;
            std::size_t piece = 0;
        };
        std::vector<Strand> strands(wanted);
        constexpr std::size_t kSome = 1024;
        in_parallel((wanted + kSome - 1) / kSome, [&](std::size_t b) {
            std::vector<Pull> scratch;
            for (std::size_t i = b * kSome; i < std::min(wanted, (b + 1) * kSome); ++i) {
                const auto dice = [&](int k) { return hash01(static_cast<int>(i), k, 5, options.seed + 101u); };
                const double pick = (static_cast<double>(i) + dice(0)) / static_cast<double>(wanted) * area;
                const std::size_t t = std::min<std::size_t>(static_cast<std::size_t>(std::lower_bound(until.begin(), until.end(), pick) - until.begin()), faces - 1);
                float u = dice(1), v = dice(2);
                if (u + v > 1.0f) u = 1.0f - u, v = 1.0f - v;
                const std::uint32_t i0 = skin.indices[3 * t], i1 = skin.indices[3 * t + 1], i2 = skin.indices[3 * t + 2];
                Strand& s = strands[i];
                s.piece = static_cast<std::size_t>(piece_of_face[t]);
                s.root = skin.positions[i0] * (1.0f - u - v) + skin.positions[i1] * u + skin.positions[i2] * v;
                s.normal = glm::normalize(skin.normals[i0] * (1.0f - u - v) + skin.normals[i1] * u + skin.normals[i2] * v);
                const Look look = painter.look(s.piece, s.root, scratch);
                s.length = look.fur * (1.0f - 0.55f * options.fur.random * dice(3));
                s.color = look.color;
                s.flow = look.flow;
            }
        });
        std::erase_if(strands, [&](const Strand& s) { return s.length < 0.0015f * figure.scale; });
        if (!strands.empty()) {
            double sum = 0.0;
            for (const Strand& s : strands) sum += s.length;
            const float mean = static_cast<float>(sum / static_cast<double>(strands.size()));
            const float covered = static_cast<float>(area * static_cast<double>(strands.size()) / static_cast<double>(wanted));
            // Wide enough that the strands cover the skin several times over.
            const float width = std::min(6.0f * covered / (static_cast<float>(strands.size()) * mean), 0.06f * mean);
            constexpr int kSegments = 4;
            std::vector<std::array<glm::vec3, kSegments + 1>> lines(strands.size());
            for (std::size_t i = 0; i < strands.size(); ++i) {
                const Strand& s = strands[i];
                const auto dice = [&](int k) { return 2.0f * hash01(static_cast<int>(i), k, 9, options.seed + 211u) - 1.0f; };
                glm::vec3 lie = s.flow - s.normal * glm::dot(s.flow, s.normal);
                if (glm::length(lie) < 0.15f) lie += 0.15f * (glm::vec3(0, 0, -1) + s.normal * s.normal.z);  // where the figure ends: downward
                lie = glm::length(lie) > 1e-5f ? glm::normalize(lie) : glm::vec3(0.0f);
                const glm::vec3 across = glm::cross(s.normal, lie);
                // Tufts lean together: a slow noise over the skin, and a little of each strand's own.
                const float tuft = noise(s.root * (1.6f / std::max(mean, 1e-5f)), options.seed + 31u), own = dice(0);
                const float up = std::clamp(options.fur.lift + options.fur.random * (0.18f * dice(1) + 0.15f * noise(s.root * (1.1f / std::max(mean, 1e-5f)), options.seed + 37u)), 0.04f, 1.0f);
                glm::vec3 d = glm::normalize(s.normal * up + lie * (1.0f - 0.75f * up) + across * (options.fur.random * (0.45f * tuft + 0.22f * own)));
                const float step = s.length / kSegments;
                lines[i][0] = s.root - s.normal * (0.3f * width);
                for (int k = 1; k <= kSegments; ++k) {
                    lines[i][static_cast<std::size_t>(k)] = lines[i][static_cast<std::size_t>(k - 1)] + d * step;
                    d = glm::normalize(d + lie * 0.10f + glm::vec3(0, 0, -1) * (0.35f * options.fur.droop));
                    if (const float down = glm::dot(d, s.normal); down < 0.05f) d = glm::normalize(d + s.normal * (0.05f - down));
                }
            }
            if (options.fur.clump > 0.0f) {
                // Tips gather into pointed locks.
                const float reach = std::max(0.16f * mean, 3.0f * std::sqrt(covered / static_cast<float>(strands.size())));
                struct Lock {
                    glm::vec3 sum{0.0f};
                    float count = 0.0f;
                };
                const auto key = [&](const Strand& s) {
                    const glm::ivec3 k(glm::floor((s.root + 0.35f * reach * glm::vec3(noise(s.root * (0.9f / reach), 3u), noise(s.root * (0.9f / reach), 5u), noise(s.root * (0.9f / reach), 8u))) / reach));
                    return static_cast<std::uint64_t>(k.x & 0x1fffff) | (static_cast<std::uint64_t>(k.y & 0x1fffff) << 21) | (static_cast<std::uint64_t>(k.z & 0x1fffff) << 42);
                };
                std::unordered_map<std::uint64_t, Lock> locks;
                for (std::size_t i = 0; i < strands.size(); ++i) {
                    Lock& l = locks[key(strands[i])];
                    l.sum += lines[i][kSegments], l.count += 1.0f;
                }
                for (std::size_t i = 0; i < strands.size(); ++i) {
                    const Lock& l = locks.at(key(strands[i]));
                    const glm::vec3 shift = (l.sum / l.count - lines[i][kSegments]) * options.fur.clump;
                    for (int k = 1; k <= kSegments; ++k) {
                        const float t = static_cast<float>(k) / kSegments;
                        lines[i][static_cast<std::size_t>(k)] += shift * (t * t);
                    }
                }
            }
            // The colors: a row for each of a few hundred, from root to tip.
            constexpr int kLevels = 32;
            std::unordered_map<int, int> row_of;
            std::vector<glm::vec3> rows;
            std::vector<int> row(strands.size());
            for (std::size_t i = 0; i < strands.size(); ++i) {
                const float vary = 1.0f + 0.16f * options.fur.random * (hash01(static_cast<int>(i), 1, 21, options.seed) - 0.5f) * 2.0f;
                int code = 0;
                glm::vec3 c(0.0f);
                for (int k = 0; k < 3; ++k) {
                    const int q = std::clamp(static_cast<int>(std::lround(to_srgb(std::clamp(strands[i].color[k] * vary, 0.0f, 1.0f)) * (kLevels - 1))), 0, kLevels - 1);
                    code = code * kLevels + q;
                    const float s = static_cast<float>(q) / (kLevels - 1);
                    c[k] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
                }
                const auto [it, fresh] = row_of.try_emplace(code, static_cast<int>(rows.size()));
                if (fresh) rows.push_back(c);
                row[i] = it->second;
            }
            constexpr int kWide = 16, kTall = 4;
            const int per_column = 512, columns = (static_cast<int>(rows.size()) + per_column - 1) / per_column;
            const auto shades = picture(kWide * columns, kTall * per_column, "fur colors");
            for (std::size_t r = 0; r < rows.size(); ++r) {
                for (int x = 0; x < kWide; ++x) {
                    const float t = static_cast<float>(x) / (kWide - 1), tips = options.fur.tips;
                    const glm::vec3 base = rows[r] * 0.72f;
                    const glm::vec3 tip = tips >= 0.0f ? glm::mix(rows[r], glm::sqrt(rows[r]), 0.55f * tips) * (1.0f + 0.25f * tips) : rows[r] * (1.0f + tips);
                    const glm::vec3 c = t < 0.4f ? glm::mix(base, rows[r], t / 0.4f) : glm::mix(rows[r], tip, (t - 0.4f) / 0.6f);
                    for (int y = 0; y < kTall; ++y) {
                        const std::size_t at = 4 * ((r % static_cast<std::size_t>(per_column) * kTall + static_cast<std::size_t>(y)) * static_cast<std::size_t>(kWide * columns) + r / static_cast<std::size_t>(per_column) * kWide + static_cast<std::size_t>(x));
                        for (int k = 0; k < 3; ++k) shades->rgba[at + static_cast<std::size_t>(k)] = byte_of(to_srgb(std::clamp(c[k], 0.0f, 1.0f)));
                    }
                }
            }
            Mesh fur;
            const std::size_t per_strand = kSegments * 3 + 1;
            fur.positions.reserve(strands.size() * per_strand), fur.normals.reserve(strands.size() * per_strand), fur.uvs.reserve(strands.size() * per_strand);
            for (std::size_t i = 0; i < strands.size(); ++i) {
                const std::uint32_t base = static_cast<std::uint32_t>(fur.positions.size());
                const int r = row[i];
                const float v = (static_cast<float>(r % per_column) + 0.5f) / per_column;
                const auto u = [&](float t) { return (static_cast<float>(r / per_column) * kWide + 0.5f + t * (kWide - 1)) / static_cast<float>(kWide * columns); };
                const float thick = width * std::clamp(strands[i].length / mean, 0.45f, 1.5f);
                for (int k = 0; k < kSegments; ++k) {
                    const float t = static_cast<float>(k) / kSegments;
                    const glm::vec3 along = glm::normalize(lines[i][static_cast<std::size_t>(k + 1)] - lines[i][static_cast<std::size_t>(k)]);
                    glm::vec3 side = glm::cross(along, strands[i].normal);
                    side = glm::length(side) > 1e-4f ? glm::normalize(side) : glm::normalize(glm::cross(along, glm::vec3(0.31f, 0.82f, 0.47f)));
                    const glm::vec3 face = glm::cross(side, along);
                    for (int c = 0; c < 3; ++c) {
                        const float a = glm::two_pi<float>() * static_cast<float>(c) / 3.0f;
                        const glm::vec3 out = std::cos(a) * side + std::sin(a) * face;
                        fur.positions.push_back(lines[i][static_cast<std::size_t>(k)] + out * (0.5f * thick * (1.0f - 0.8f * t * t)));
                        // Lit mostly like the skin beneath: single hairs would glitter.
                        fur.normals.push_back(glm::normalize(out + 0.9f * strands[i].normal));
                        fur.uvs.emplace_back(u(t), v);
                    }
                }
                fur.positions.push_back(lines[i][kSegments]);
                fur.normals.push_back(strands[i].normal);
                fur.uvs.emplace_back(u(1.0f), v);
                for (std::uint32_t k = 0; k < kSegments; ++k) {
                    for (std::uint32_t c = 0; c < 3; ++c) {
                        const std::uint32_t a = base + 3 * k + c, b = base + 3 * k + (c + 1) % 3;
                        if (k + 1 < kSegments) fur.indices.insert(fur.indices.end(), {b, a, a + 3, b, a + 3, b + 3});
                        else fur.indices.insert(fur.indices.end(), {b, a, base + static_cast<std::uint32_t>(kSegments) * 3});
                    }
                }
                if (options.weights) {
                    Joints joints{};
                    glm::vec4 weights(0.0f);
                    pull(strands[i].piece, strands[i].root, joints, weights);
                    body.fur_joints.insert(body.fur_joints.end(), per_strand, joints);
                    body.fur_weights.insert(body.fur_weights.end(), per_strand, weights);
                }
            }
            body.strands = strands.size();
            body.fur = std::move(fur);
            body.fur_material.image = shades;
            body.fur_material.image_mapping = ImageMapping::UV;
            body.fur_material.image_wrap = ImageWrap::Clamp;
            body.fur_material.base_color = glm::vec3(1.0f);
            body.fur_material.roughness = 0.65f;
        }
    }
    return body;
}

}  // namespace shapeword::ops
