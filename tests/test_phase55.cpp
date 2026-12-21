// Phase 55: rounded edges on text and extrusions, and procedural patterns without seams on curves.
// A bevelled extrusion and bevelled letters must stay closed solids with the volume a rounding
// takes away, keep their outline at the sides, and narrow the rounding only where strokes are too
// thin for it. Patterns blend their box projection by the smooth normal: one side alone on a flat
// face, an even share at 45 degrees, and no jump anywhere around a cylinder.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <glm/glm.hpp>
#include <meshoptimizer.h>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/display.hpp"
#include "shapeword/mcp/server.hpp"
#include "shapeword/ops/bevel.hpp"
#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/subdivide.hpp"
#include "shapeword/ops/uv_project.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

double volume_of(const Mesh& m) {
    double v = 0.0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        v += glm::dot(glm::dvec3(m.positions[m.indices[t]]), glm::cross(glm::dvec3(m.positions[m.indices[t + 1]]), glm::dvec3(m.positions[m.indices[t + 2]])));
    }
    return v / 6.0;
}

// Whether every edge, by position, borders exactly two triangles running opposite ways: a closed
// surface without holes or flaps.
bool closed(const Mesh& m) {
    std::map<std::tuple<float, float, float>, int> ids;
    const auto id = [&](std::uint32_t i) {
        const glm::vec3& p = m.positions[i];
        return ids.emplace(std::make_tuple(p.x, p.y, p.z), static_cast<int>(ids.size())).first->second;
    };
    std::map<std::pair<int, int>, int> edges;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        const int c[3] = {id(m.indices[t]), id(m.indices[t + 1]), id(m.indices[t + 2])};
        for (int k = 0; k < 3; ++k) {
            const int a = c[k], b = c[(k + 1) % 3];
            if (a == b) return false;
            edges[{std::min(a, b), std::max(a, b)}] += a < b ? 1 : -1;
            edges[{std::min(a, b), std::max(a, b)}] += 100;
        }
    }
    for (const auto& [edge, count] : edges) {
        if (count != 200) return false;
    }
    return true;
}

void test_bevelled_extrusion() {
    test::context = "modeling: bevelled extrusion";
    // A 2 x 2 x 0.4 block rounded by 0.1 at top and bottom, in 16 steps. Its volume, integrated
    // over the height of a quarter circle profile with mitred corners, is 1.56643.
    float used = -1.0f;
    const Mesh block = ops::make_extrusion({{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, 0.4f, {}, 0.1f, 16, &used);
    CHECK(closed(block));
    CHECK(std::abs(used - 0.1f) < 1e-6f);
    std::printf("  block volume %.5f (1.56643 with a true quarter circle)\n", volume_of(block));
    CHECK(std::abs(volume_of(block) - 1.56643) < 0.0015);
    // The sides keep the outline; the top and bottom are inset by the rounding.
    float top_extent = 0.0f, side_extent = 0.0f;
    for (const glm::vec3& q : block.positions) {
        if (std::abs(q.z - 0.2f) < 1e-5f) top_extent = std::max(top_extent, q.x);
        if (std::abs(q.z) < 0.1001f) side_extent = std::max(side_extent, q.x);
    }
    std::printf("  top reaches %.4f, sides %.4f\n", top_extent, side_extent);
    CHECK(std::abs(top_extent - 0.9f) < 1e-4f && std::abs(side_extent - 1.0f) < 1e-4f);
    // With a hole, and a chamfer (1 step).
    const Mesh frame = ops::make_extrusion({{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}, 0.3f, {{{-0.4f, -0.4f}, {0.4f, -0.4f}, {0.4f, 0.4f}, {-0.4f, 0.4f}}}, 0.05f, 1, &used);
    CHECK(closed(frame) && std::abs(used - 0.05f) < 1e-6f);
    CHECK(std::abs(volume_of(frame) - 0.98) < 1e-3);  // integrated as for the block
    // A bar 0.1 wide cannot take a 0.2 rounding (its top would vanish): it gets less, and says so.
    CommandProcessor p;
    const CommandResult bar = run(p, "create_extrusion", {{"points", {{0, 0}, {2, 0}, {2, 0.1}, {0, 0.1}}}, {"height", 1}, {"bevel", 0.2}});
    CHECK(bar.data["bevel"].get<float>() < 0.05f && bar.data["bevel"].get<float>() > 0.01f);
    CHECK(bar.data.dump().find("instead of") != std::string::npos);
    CHECK(!p.execute("create_extrusion", {{"points", {{0, 0}, {1, 0}, {1, 1}}}, {"height", 1}, {"bevel", 0.1}, {"bevel_segments", 40}}).ok);
}

void test_bevelled_text() {
    test::context = "text: bevelled letters";
    CommandProcessor p;
    const CommandResult r = run(p, "create_text", {{"text", "Bevel 80%"}, {"size", 1}, {"depth", 0.2}, {"bevel", 0.02}, {"name", "Sign"}});
    if (!r.ok) return;
    const Mesh& mesh = *p.scene().find_by_name("Sign")->mesh;
    CHECK(closed(mesh));
    // Regular strokes take it whole: in Arial (Windows, macOS). Other fonts may have a narrower part
    // somewhere (Liberation Sans, the default on Linux, takes 0.014).
    const std::string font = r.data.value("font", std::string());
    const float bevel = r.data["bevel"].get<float>();
    if (font == "Arial") {
        CHECK(std::abs(bevel - 0.02f) < 1e-6f);
    } else {
        std::printf("  %s: bevel %.4f (the whole 0.02 is checked with Arial)\n", font.c_str(), bevel);
        CHECK(bevel > 0.01f && bevel <= 0.02f);
    }
    const CommandResult flat = run(p, "create_text", {{"text", "Bevel 80%"}, {"size", 1}, {"depth", 0.2}, {"name", "Flat"}});
    const double v_bevel = volume_of(mesh), v_flat = volume_of(*p.scene().find_by_name("Flat")->mesh);
    std::printf("  letters keep %.3f of their volume\n", v_bevel / v_flat);
    CHECK(v_bevel < v_flat && v_bevel > 0.9 * v_flat);
    CHECK(!flat.data.contains("bevel"));
}

void test_pattern_blend() {
    test::context = "patterns: blended box projection";
    ops::PatternProjection sides[3];
    // A face along an axis: that side alone.
    CHECK(ops::pattern_projections({0.3f, 0.2f, 0.1f}, {0, 0, 1}, 1.0f, false, sides) == 1 && std::abs(sides[0].weight - 1.0f) < 1e-6f);
    // 45 degrees between X and Y: half each.
    CHECK(ops::pattern_projections({0, 0, 0}, {1, 1, 0}, 1.0f, false, sides) == 2 && std::abs(sides[0].weight - 0.5f) < 1e-6f);
    // Around a cylinder of a smooth pattern the color never jumps: at every tenth of a degree, a
    // thousandth of a degree further on it is nearly the same.
    Material m;
    m.pattern = Pattern::Noise;
    m.base_color = {0.5f, 0.1f, 0.05f};
    m.pattern_color = {0.8f, 0.8f, 0.8f};
    float worst = 0.0f;
    const auto color_at = [&](float degrees) {
        const float a = glm::radians(degrees);
        const glm::vec3 n(std::cos(a), std::sin(a), 0.0f), at = n * 0.5f + glm::vec3(0, 0, 0.37f);
        const int count = ops::pattern_projections(at, n, 0.5f, false, sides);
        glm::vec3 color(0.0f);
        for (int k = 0; k < count; ++k) color += sides[k].weight * ops::pattern_color(m, sides[k].uv.x, sides[k].uv.y);
        return color;
    };
    for (int step = 0; step <= 900; ++step) {
        const float a = step * 0.1f;
        worst = std::max(worst, glm::length(color_at(a + 0.001f) - color_at(a - 0.001f)));
    }
    std::printf("  largest step around the cylinder %.3f\n", worst);
    CHECK(worst < 0.02f);  // one projection alone jumped where it switched sides
}

void test_sliced_deformers() {
    test::context = "deformers: sliced, not halved";
    // A cube is cut by 31 planes into 32 slices: 4 sides x 32 slices x 4 triangles and the two
    // ends, where halving edges made 1,948 triangles. It stays closed, and the slices are even.
    const Mesh cube = ops::make_box({2, 2, 2});
    for (int which = 0; which < 3; ++which) {
        const Mesh m = which == 0 ? ops::bend(cube, 2, 0, 90.0f) : which == 1 ? ops::twist(cube, 2, 180.0f) : ops::taper(cube, 2, 0.3f);
        const std::size_t triangles = m.indices.size() / 3;
        std::printf("  %s: %zu triangles\n", which == 0 ? "bend" : which == 1 ? "twist" : "taper", triangles);
        CHECK(triangles <= 4 * 32 * 4 + 4 && closed(m));
    }
    const Mesh twisted = ops::twist(cube, 2, 0.0f);
    std::map<int, int> rings;
    for (const glm::vec3& q : twisted.positions) ++rings[static_cast<int>(std::lround((q.z + 1.0f) * 16.0f))];
    CHECK(rings.size() == 33);  // the ends and 31 planes, 1/16 apart
}

void test_bone_turns() {
    test::context = "animation: bones turn as quaternions";
    // Blender 5.2, a pose bone in quaternion mode keyed with these turns (smooth keys): its
    // normalized rotation at in-between times, (w, x, y, z).
    const std::vector<std::pair<float, glm::quat>> blender = {
        {0.25f, {0.98750770f, 0.06068193f, 0.10049561f, 0.10510419f}},
        {0.5f, {0.82678306f, 0.21595895f, 0.36038414f, 0.37405190f}},
        {1.5f, {0.55733603f, 0.27423784f, 0.71627122f, 0.31800255f}},
        {2.5f, {0.94614869f, 0.00971852f, 0.32277936f, -0.02284023f}},
        {2.8f, {0.99772370f, 0.00062314f, 0.06726409f, -0.00475969f}},
    };
    CommandProcessor p;
    run(p, "create_bones", {{"bones", {{{"name", "B"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 1}}}}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    const std::vector<std::pair<float, glm::vec3>> keys = {{0.0f, {0, 0, 0}}, {1.0f, {90, 0, 120}}, {2.0f, {20, 80, 10}}, {3.0f, {0, 0, 0}}};
    for (const auto& [t, e] : keys) {
        for (const char* name : {"B", "Box"}) run(p, "set_keyframe", {{"name", name}, {"time", t}, {"rotation", {e.x, e.y, e.z}}});
    }
    float bone = 0.0f, box = 0.0f;
    for (const auto& [t, q] : blender) {
        const Scene now = posed(p.scene(), t);
        const auto off = [&](const char* name) {
            const glm::quat ours(glm::radians(now.find_by_name(name)->transform.rotation));
            return glm::degrees(2.0f * std::acos(std::min(1.0f, std::abs(glm::dot(ours, q)))));
        };
        bone = std::max(bone, off("B"));
        box = std::max(box, off("Box"));
    }
    std::printf("  from Blender's bone: ours %.3f degrees; keyed per angle (objects, as in Blender) %.1f\n", bone, box);
    CHECK(bone < 0.05f);
    CHECK(box > 10.0f);  // objects keep Euler keys, as Blender's objects do
}

// The closest point on triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
glm::vec3 closest_on_triangle(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = 1.0f / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

void test_fur_on_bones() {
    test::context = "hair: fur follows the bones";
    // A 4 m limb of two bones, bound, furred, then bent 90 degrees at the elbow: every strand still
    // grows out of the bent skin.
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Body"}, {"radius", 1}, {"segments", 32}, {"rings", 64}, {"scale", {0.3, 0.3, 2}}});
    run(p, "create_bones", {{"bones", json::array({{{"name", "Lower"}, {"head", {0, 0, -2}}, {"tail", {0, 0, 0}}},
                                                   {{"name", "Upper"}, {"head", {0, 0, 0}}, {"tail", {0, 0, 2}}, {"parent", "Lower"}}})}});
    run(p, "bind_skin", {{"names", {"Body"}}});
    const CommandResult fur = run(p, "grow_hair", {{"target", "Body"}, {"style", "fur"}, {"max_strands", 1500}});
    CHECK(fur.data.value("follows_bones", false));
    run(p, "pose_bones", {{"pose", {{"Upper", {90, 0, 0}}}}});
    const Scene& scene = p.scene();
    const Object& body = *scene.find_by_name("Body");
    const Object& hair = *scene.find_by_name("Body fur");
    const glm::mat4 bw = scene.world_matrix(body), hw = scene.world_matrix(hair);
    const Mesh& skin = *body.shown_mesh();
    const Mesh& strands = *hair.shown_mesh();
    const std::size_t per = 3 * 3 + 1;  // fur: 3 segments
    float worst = 0.0f, moved = 0.0f;
    for (std::size_t s = 0; s + per <= strands.positions.size(); s += per * 7) {
        const glm::vec3 root(hw * glm::vec4((strands.positions[s] + strands.positions[s + 1] + strands.positions[s + 2]) / 3.0f, 1.0f));
        const glm::vec3 rest(hw * glm::vec4((hair.mesh->positions[s] + hair.mesh->positions[s + 1] + hair.mesh->positions[s + 2]) / 3.0f, 1.0f));
        moved = std::max(moved, glm::length(root - rest));
        float nearest = 1e9f;
        for (std::size_t t = 0; t + 2 < skin.indices.size(); t += 3) {
            const glm::vec3 a(bw * glm::vec4(skin.positions[skin.indices[t]], 1.0f)), b(bw * glm::vec4(skin.positions[skin.indices[t + 1]], 1.0f)),
                c(bw * glm::vec4(skin.positions[skin.indices[t + 2]], 1.0f));
            nearest = std::min(nearest, glm::length(closest_on_triangle(root, a, b, c) - root));
        }
        worst = std::max(worst, nearest);
    }
    std::printf("  fur roots moved up to %.2f m with the arm, and stay within %.1f mm of its skin\n", moved, worst * 1000.0f);
    CHECK(moved > 1.0f && worst < 0.008f);  // at the bent joint; less on finer skin (19 mm at half these rings)
}

void test_agx() {
    test::context = "display: AgX as Blender shows it";
    // Linear colors and the 8-bit sRGB values Blender 5.2's AgX view gives them (none of them among
    // the colors the transform was fitted to). The minimal AgX used before was 8/255 off on average
    // and lifted the darks (55 here came out 70).
    struct Sample {
        glm::vec3 linear;
        glm::vec3 blender;
    };
    const Sample samples[] = {
        {{0.000907847f, 0.000907847f, 0.000907847f}, {0, 0, 0}},
        {{0.04668f, 0.04668f, 0.04668f}, {55, 55, 55}},
        {{0.64547f, 0.64547f, 0.64547f}, {180, 180, 181}},
        {{4.62844f, 4.62844f, 4.62844f}, {236, 236, 236}},
        {{33.189f, 33.189f, 33.189f}, {255, 255, 255}},
        {{0.00250679f, 0.00183885f, 6.70733e-06f}, {3, 2, 0}},
        {{0.594701f, 6.02878f, 7.21732f}, {218, 241, 245}},
        {{0.00413855f, 5.40526e-05f, 0.00853133f}, {6, 0, 15}},
        {{2.13466f, 0.00477888f, 6.24278f}, {214, 191, 249}},
        {{0.00170611f, 0.00158642f, 0.0045167f}, {1, 2, 7}},
        {{2.76845e-06f, 0.00119819f, 0.00220509f}, {0, 1, 2}},
        {{0.0f, 0.015625f, 0.0f}, {1, 23, 0}},
    };
    float sum = 0.0f, worst = 0.0f;
    for (const Sample& s : samples) {
        const glm::vec3 ours = display_color(s.linear, ViewTransform::AgX, 0.0f) * 255.0f;
        const glm::vec3 off = glm::abs(ours - s.blender);
        const float most = std::max({off.x, off.y, off.z});
        sum += most;
        worst = std::max(worst, most);
    }
    std::printf("  off by %.2f/255 on average, %.1f at most\n", sum / std::size(samples), worst);
    CHECK(sum / std::size(samples) < 2.0f && worst < 8.0f);
}

}  // namespace

void test_bevel_filters() {
    test::context = "modifiers: bevel edge filters";
    // A table top 2 x 1.2 x 0.3 with only its upper edges chamfered by 0.12: the four mitred
    // prisms taken away have a 0.0072 m^2 section and a 6.08 m centre line, so 0.72 - 0.043776.
    const Mesh top = ops::make_box({2.0f, 1.2f, 0.3f});
    ops::BevelEdges upper;
    upper.boxed = true;
    upper.low = {-2.0f, -2.0f, 0.0f};
    upper.high = {2.0f, 2.0f, 1.0f};
    const ops::BevelResult chamfered = ops::bevel(top, 0.12f, 1, 30.0f, 0.5f, upper);
    CHECK(closed(chamfered.mesh));
    CHECK(std::abs(chamfered.used_width - 0.12f) < 1e-6f);
    std::printf("  table top volume %.6f (0.676224)\n", volume_of(chamfered.mesh));
    CHECK(std::abs(volume_of(chamfered.mesh) - 0.676224) < 1e-4);
    // The upright and lower edges stay sharp: the sides are flat up to the chamfer, the bottom
    // keeps its corners, and the top is inset by the width on every side.
    bool bottom_corner = false, high_side = false, top_inset = true;
    for (const glm::vec3& p : chamfered.mesh.positions) {
        if (glm::distance(p, glm::vec3(-1.0f, -0.6f, -0.15f)) < 1e-5f) bottom_corner = true;
        if (std::abs(std::abs(p.x) - 1.0f) < 1e-5f && p.z > 0.0301f) high_side = true;
        if (std::abs(p.z - 0.15f) < 1e-5f && (std::abs(p.x) > 0.8801f || std::abs(p.y) > 0.4801f)) top_inset = false;
    }
    CHECK(bottom_corner);
    CHECK(!high_side);
    CHECK(top_inset);

    // A 1 x 1 x 2 post with only its upright edges chamfered by 0.2: 2 x (1 - 4 x 0.02).
    ops::BevelEdges upright;
    upright.along = 2;
    const ops::BevelResult post = ops::bevel(ops::make_box({1.0f, 1.0f, 2.0f}), 0.2f, 1, 30.0f, 0.5f, upright);
    CHECK(closed(post.mesh));
    std::printf("  post volume %.6f (1.84)\n", volume_of(post.mesh));
    CHECK(std::abs(volume_of(post.mesh) - 1.84) < 1e-4);
    // Rounded, the top keeps its outline's straight sides: every vertex stays inside the box.
    const ops::BevelResult round_post = ops::bevel(ops::make_box({1.0f, 1.0f, 2.0f}), 0.2f, 4, 30.0f, 0.5f, upright);
    CHECK(closed(round_post.mesh));
    for (const glm::vec3& p : round_post.mesh.positions) CHECK(std::abs(p.z) < 1.00001f);

    // A can with only its top rim rounded: the bottom rim keeps its full radius.
    const Mesh can = ops::make_cylinder(1.0f, 2.0f, 48);
    ops::BevelEdges rim;
    rim.boxed = true;
    rim.low = {-2.0f, -2.0f, 0.5f};
    rim.high = {2.0f, 2.0f, 2.0f};
    const ops::BevelResult rounded = ops::bevel(can, 0.15f, 3, 30.0f, 0.5f, rim);
    CHECK(closed(rounded.mesh));
    float bottom_widest = 0.0f, top_widest = 0.0f;
    for (const glm::vec3& p : rounded.mesh.positions) {
        const float r = glm::length(glm::vec2(p.x, p.y));
        if (p.z < -0.9999f) bottom_widest = std::max(bottom_widest, r);
        if (p.z > 0.9999f) top_widest = std::max(top_widest, r);
    }
    std::printf("  can: bottom rim %.4f, top face out to %.4f\n", bottom_widest, top_widest);
    CHECK(bottom_widest > 0.999f);
    CHECK(top_widest < 0.86f);
    // A filter that picks nothing leaves the mesh as it was.
    ops::BevelEdges nowhere;
    nowhere.boxed = true;
    nowhere.low = glm::vec3(5.0f);
    nowhere.high = glm::vec3(6.0f);
    const ops::BevelResult untouched = ops::bevel(top, 0.12f, 3, 30.0f, 0.5f, nowhere);
    CHECK(untouched.mesh.indices.size() == top.indices.size());

    // Through the modifier: reported back, and wrong values refused.
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Top"}, {"dimensions", {2, 1.2, 0.3}}});
    run(p, "add_modifier", {{"name", "Top"}, {"type", "bevel"}, {"width", 0.12}, {"along", "x"}, {"within", {{-2, -2, 0}, {2, 2, 1}}}});
    const json object = run(p, "get_scene", {{"names", {"Top"}}}).data["objects"][0];
    const json& m = object["modifiers"][0];
    CHECK(m.value("along", "") == "x");
    CHECK(m.contains("within") && m["within"][1][2].get<float>() == 1.0f);
    // Only the two long upper edges: 12 box triangles plus 2 strips of 3 segments and their ends.
    std::printf("  long upper edges only: %d triangles\n", object.value("triangles", 0));
    CHECK(object.value("triangles", 0) > 12 && object.value("triangles", 0) < 60);
    CHECK(!p.execute("set_modifier", {{"name", "Top"}, {"modifier", "Bevel"}, {"along", "w"}}).ok);
    CHECK(!p.execute("set_modifier", {{"name", "Top"}, {"modifier", "Bevel"}, {"within", {1, 2, 3}}}).ok);
    CHECK(p.execute("set_modifier", {{"name", "Top"}, {"modifier", "Bevel"}, {"within", nullptr}, {"along", "any"}}).ok);
}

void test_solidify_uvs() {
    test::context = "modifiers: solidify keeps texture coordinates";
    // A textured 2 x 2 plane, 0.1 thick: a closed slab of 0.4 whose top and bottom carry the
    // plane's coordinates.
    const Mesh plane = ops::project_uvs(ops::make_plane(2.0f), ops::UvProjection::Plane);
    CHECK(plane.uvs.size() == plane.positions.size());
    const Mesh slab = ops::solidify(plane, 0.1f);
    CHECK(slab.uvs.size() == slab.positions.size());
    CHECK(slab.normals.size() == slab.positions.size());
    CHECK(closed(slab));
    CHECK(std::abs(volume_of(slab) - 0.4) < 1e-3);
    // Every point of the slab's top and bottom has the coordinate the plane has above it.
    std::map<std::pair<float, float>, glm::vec2> above;
    for (std::size_t i = 0; i < plane.positions.size(); ++i) above[{plane.positions[i].x, plane.positions[i].y}] = plane.uvs[i];
    int matched = 0;
    bool faces_right = true;
    for (std::size_t i = 0; i < slab.positions.size(); ++i) {
        const glm::vec3& q = slab.positions[i];
        const bool top = std::abs(q.z) < 1e-5f, bottom = std::abs(q.z + 0.1f) < 1e-5f;
        if (!top && !bottom) continue;
        const auto it = above.find({q.x, q.y});
        if (it == above.end()) continue;
        if (glm::distance(it->second, slab.uvs[i]) < 1e-6f) ++matched;
        // Shells face up and down; rim vertices on the outline face sideways.
        if (std::abs(slab.normals[i].z) > 0.5f && slab.normals[i].z * (top ? 1.0f : -1.0f) < 0.99f) faces_right = false;
    }
    std::printf("  slab: %d of its corners carry the plane's coordinates\n", matched);
    CHECK(matched >= static_cast<int>(2 * plane.positions.size()));
    CHECK(faces_right);

    // A lampshade wrapped by a cylinder projection, with its seam: still closed, coordinates
    // everywhere, and the rim's normals point out across the open edges, not along the shells.
    const Mesh shade = ops::project_uvs(ops::make_lathe({{0.5f, 0.0f}, {0.3f, 0.5f}}, 32), ops::UvProjection::Cylinder);
    const Mesh wall = ops::solidify(shade, 0.03f);
    CHECK(wall.uvs.size() == wall.positions.size());
    CHECK(closed(wall));
    CHECK(volume_of(wall) > 0.0);
    int rim_down = 0;
    for (std::size_t i = 0; i < wall.positions.size(); ++i) {
        if (std::abs(wall.positions[i].z - shade.bounds().min.z) < 1e-4f && wall.normals[i].z < -0.9f) ++rim_down;
    }
    CHECK(rim_down >= 64);  // the bottom rim faces down at both of its edges
    // Without coordinates, the shape is the same.
    Mesh bare = shade;
    bare.uvs.clear();
    CHECK(std::abs(volume_of(ops::solidify(bare, 0.03f)) - volume_of(wall)) < 1e-5);
}

void test_subdivision_like_blender() {
    test::context = "modifiers: subdivision on the limit surface";
    // Blender 5.2's Subdivision Surface (limit surface on, its default) on a 2 m cube: 0.839506
    // (68/81) across at every level, volume 2.57691 at level 3.
    for (int levels = 1; levels <= 3; ++levels) {
        const Mesh cube = ops::subdivide(ops::make_cube(2.0f), levels);
        CHECK(std::abs(cube.bounds().max.x - 0.839506f) < 2e-4f);
        if (levels == 3) {
            std::printf("  cube at level 3: volume %.5f (Blender 2.57691)\n", volume_of(cube));
            CHECK(std::abs(volume_of(cube) - 2.57691) < 2e-3);
        }
    }
    // Its 32-sided cylinder (radius 1, depth 2) at level 2, whose caps are single polygons: 768
    // quads, 0.941037 across, 0.960960 tall, volume 3.43619. Ours has fan caps, which come back as
    // those polygons.
    const Mesh can = ops::subdivide(ops::make_cylinder(1.0f, 2.0f, 32), 2);
    const Bounds b = can.bounds();
    std::printf("  cylinder at level 2: %zu triangles, %.5f across, %.5f tall, volume %.5f (Blender 1536, 0.94104, 0.96096, 3.43619)\n",
                can.triangle_count(), b.max.x, b.max.z, volume_of(can));
    CHECK(can.triangle_count() == 1536);
    CHECK(std::abs(b.max.x - 0.941037f) < 2e-4f);
    CHECK(std::abs(b.max.z - 0.960960f) < 2e-4f);
    CHECK(std::abs(volume_of(can) - 3.43619) < 0.01);
    CHECK(closed(can));
    // An L-shaped extrusion's ends are one six-sided polygon each: one level makes 6 quads of each
    // end and 4 of each of the 6 sides, 36 quads.
    const Mesh ell = ops::subdivide(ops::make_extrusion({{0, 0}, {2, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 2}}, 1.0f), 1);
    CHECK(ell.triangle_count() == 2 * 36);
    CHECK(closed(ell));
    // Simple subdivision keeps the shape.
    ops::SubdivisionOptions simple;
    simple.simple = true;
    CHECK(std::abs(ops::subdivide(ops::make_cube(2.0f), 2, simple).bounds().max.x - 1.0f) < 1e-6f);
}

void test_place_along_path() {
    test::context = "layout: copies along a path";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Post"}, {"dimensions", {0.1, 0.2, 1.0}}, {"location", {0, -20, 3}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Cap"}, {"dimensions", {0.2, 0.2, 0.05}}, {"location", {0, -20, 3.52}}});
    run(p, "set_parent", {{"names", {"Cap"}}, {"parent", "Post"}});
    // A straight 10 m fence along +y with a post every 2.5 m: 5 posts, the first and last at the ends,
    // standing on the path (their bottoms at z 0), turned so their x (the thin side) runs along y.
    const json r = run(p, "place_along_path", {{"source", "Post"}, {"points", {{0, 0, 0}, {0, 10, 0}}}, {"spacing", 2.5}, {"smooth", false}}).data;
    CHECK(r.value("placed", 0) == 5);
    CHECK(std::abs(r.value("path_length", 0.0) - 10.0) < 1e-3);
    const json scene = run(p, "get_scene", {}).data;
    int posts = 0, caps = 0;
    for (const json& o : scene["objects"]) {
        const std::string name = o.value("name", "");
        if (name.rfind("Post.", 0) == 0) {
            ++posts;
            const json& d = o["dimensions"];
            const json& at = o["location"];
            // Turned a quarter about z, so its x runs along the path's y.
            CHECK(std::abs(o["rotation"][2].get<double>() - 90.0) < 1e-3 && std::abs(d[0].get<double>() - 0.1) < 1e-3);
            CHECK(std::abs(at[0].get<double>()) < 1e-4 && std::abs(at[2].get<double>() - 0.5) < 1e-4);
            const double y = at[1].get<double>();
            CHECK(std::abs(y / 2.5 - std::round(y / 2.5)) < 1e-3 && y > -1e-3 && y < 10.001);
        }
        if (name.rfind("Cap.", 0) == 0) ++caps;
    }
    CHECK(posts == 5);
    CHECK(caps == 5);  // attached parts come along
    // Offset to the right of the travel direction (+y): toward +x.
    run(p, "place_along_path", {{"source", "Post"}, {"points", {{0, 0, 0}, {0, 10, 0}}}, {"count", 2}, {"offset", -1.5}, {"group", "Right"}});
    const json right = run(p, "get_scene", {{"names", {"Post.006"}}}).data["objects"][0];
    CHECK(std::abs(right["location"][0].get<double>() - 1.5) < 1e-4);
    // A closed ring of radius 5 with 0.8 m spacing: 39 copies, evenly 0.8055 apart.
    std::vector<std::array<double, 3>> ring;
    for (int k = 0; k < 64; ++k) ring.push_back({5.0 * std::cos(k * 2.0 * 3.14159265358979 / 64), 5.0 * std::sin(k * 2.0 * 3.14159265358979 / 64), 0.0});
    const json closed_ring = run(p, "place_along_path", {{"source", "Post"}, {"points", ring}, {"closed", true}, {"spacing", 0.8}, {"group", "Ring"}}).data;
    std::printf("  ring: %d copies %.4f m apart on %.3f m\n", closed_ring.value("placed", 0), closed_ring.value("spacing", 0.0), closed_ring.value("path_length", 0.0));
    CHECK(closed_ring.value("placed", 0) == 39);
    CHECK(std::abs(closed_ring.value("spacing", 0.0) * 39 - closed_ring.value("path_length", 0.0)) < 0.01);  // spacing is rounded to 0.1 mm
    // Wrong requests.
    CHECK(!p.execute("place_along_path", {{"source", "Post"}, {"points", {{0, 0, 0}, {1, 0, 0}}}}).ok);
    CHECK(!p.execute("place_along_path", {{"source", "Post"}, {"points", {{0, 0, 0}, {1, 0, 0}}}, {"count", 2}, {"spacing", 1}}).ok);
    CHECK(!p.execute("place_along_path", {{"source", "Post"}, {"points", {{1, 1, 1}, {1, 1, 1}}}, {"count", 2}}).ok);
    CHECK(!p.execute("place_along_path", {{"source", "Post"}, {"points", {{0, 0, 0}, {100, 0, 0}}}, {"spacing", 0.001}}).ok);
}

void test_meshopt_import() {
    test::context = "import: meshopt-compressed glTF";
    // A 2 x 1 quad, compressed as gltfpack does: positions with the exponent filter, normals with
    // the octahedral one (8 bits), texture coordinates as they are, triangles as 16-bit indices.
    const float positions[4][3] = {{-1, 0, 0}, {1, 0, 0}, {1, 1, 0}, {-1, 1, 0}};
    const float normal[3] = {0.6f, 0.0f, 0.8f};
    const float uvs[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
    const unsigned int indices[6] = {0, 1, 2, 0, 2, 3};
    std::vector<std::uint8_t> packed;  // the compressed buffer
    json views = json::array();
    std::uint64_t fallback_at = 0;     // where each view would sit uncompressed
    const auto add = [&](const std::vector<std::uint8_t>& encoded, std::size_t count, std::size_t stride, const char* mode, const char* filter) {
        while (packed.size() % 4 != 0) packed.push_back(0);
        json view = {{"buffer", 1}, {"byteOffset", fallback_at}, {"byteLength", count * stride}};
        if (std::string(mode) == "ATTRIBUTES") view["byteStride"] = stride;
        view["extensions"]["EXT_meshopt_compression"] = {{"buffer", 0}, {"byteOffset", packed.size()}, {"byteLength", encoded.size()},
                                                         {"byteStride", stride}, {"count", count}, {"mode", mode}, {"filter", filter}};
        packed.insert(packed.end(), encoded.begin(), encoded.end());
        fallback_at += (count * stride + 3) / 4 * 4;
        views.push_back(view);
    };
    const auto vertices = [](const void* data, std::size_t count, std::size_t stride) {
        std::vector<std::uint8_t> out(meshopt_encodeVertexBufferBound(count, stride));
        out.resize(meshopt_encodeVertexBuffer(out.data(), out.size(), data, count, stride));
        return out;
    };
    std::uint32_t exp_positions[4][3];
    meshopt_encodeFilterExp(exp_positions, 4, 12, 15, &positions[0][0], meshopt_EncodeExpSeparate);
    add(vertices(exp_positions, 4, 12), 4, 12, "ATTRIBUTES", "EXPONENTIAL");
    float normals[4][4];
    for (auto& n : normals) n[0] = normal[0], n[1] = normal[1], n[2] = normal[2], n[3] = 0.0f;
    std::int8_t oct[4][4];
    meshopt_encodeFilterOct(oct, 4, 4, 8, &normals[0][0]);
    add(vertices(oct, 4, 4), 4, 4, "ATTRIBUTES", "OCTAHEDRAL");
    add(vertices(uvs, 4, 8), 4, 8, "ATTRIBUTES", "NONE");
    std::vector<std::uint8_t> triangles(meshopt_encodeIndexBufferBound(6, 4));
    triangles.resize(meshopt_encodeIndexBuffer(triangles.data(), triangles.size(), indices, 6));
    add(triangles, 6, 2, "TRIANGLES", "NONE");

    json gltf = {
        {"asset", {{"version", "2.0"}}},
        {"extensionsUsed", {"EXT_meshopt_compression", "KHR_mesh_quantization"}},
        {"extensionsRequired", {"EXT_meshopt_compression", "KHR_mesh_quantization"}},
        {"buffers", {{{"byteLength", packed.size()}, {"uri", "data:application/octet-stream;base64," + mcp::base64_encode(packed.data(), packed.size())}},
                     {{"byteLength", fallback_at}, {"extensions", {{"EXT_meshopt_compression", {{"fallback", true}}}}}}}},
        {"bufferViews", views},
        {"accessors", {{{"bufferView", 0}, {"componentType", 5126}, {"count", 4}, {"type", "VEC3"}, {"min", {-1, 0, 0}}, {"max", {1, 1, 0}}},
                       {{"bufferView", 1}, {"componentType", 5120}, {"normalized", true}, {"count", 4}, {"type", "VEC3"}},
                       {{"bufferView", 2}, {"componentType", 5126}, {"count", 4}, {"type", "VEC2"}},
                       {{"bufferView", 3}, {"componentType", 5123}, {"count", 6}, {"type", "SCALAR"}}}},
        {"meshes", {{{"name", "Quad"}, {"primitives", {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}, {"TEXCOORD_0", 2}}}, {"indices", 3}}}}}}},
        {"nodes", {{{"name", "Quad"}, {"mesh", 0}}}},
        {"scenes", {{{"nodes", {0}}}}},
        {"scene", 0}};
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p55";
    std::filesystem::create_directories(dir);
    const auto write = [&](const char* name, const json& doc) {
        std::ofstream(dir / name, std::ios::binary) << doc.dump();
        return (dir / name).string();
    };
    for (const char* name : {"EXT_meshopt_compression", "KHR_meshopt_compression"}) {
        json doc = gltf;
        if (std::string(name) != "EXT_meshopt_compression") {
            doc["extensionsUsed"][0] = name;
            doc["extensionsRequired"][0] = name;
            for (json& view : doc["bufferViews"]) {
                view["extensions"][name] = view["extensions"]["EXT_meshopt_compression"];
                view["extensions"].erase("EXT_meshopt_compression");
            }
        }
        CommandProcessor p;
        run(p, "import_gltf", {{"path", write("meshopt.gltf", doc)}});
        const Object* quad = p.scene().find_by_name("Quad");
        CHECK(quad != nullptr && quad->mesh != nullptr);
        if (quad == nullptr || quad->mesh == nullptr) continue;
        const Mesh& m = *quad->mesh;
        CHECK(m.triangle_count() == 2 && m.uvs.size() == m.positions.size());
        // The mesh keeps the file's axes (the object turns glTF's +Y up to +Z): 2 wide, 1 tall.
        const Bounds b = m.bounds();
        std::printf("  %s: %zu triangles, %.4f x %.4f x %.4f\n", name, m.triangle_count(), b.size().x, b.size().y, b.size().z);
        CHECK(std::abs(b.size().x - 2.0f) < 1e-4f && std::abs(b.size().y - 1.0f) < 1e-4f && std::abs(b.size().z) < 1e-4f);
        bool normals_right = !m.normals.empty();
        for (const glm::vec3& n : m.normals) normals_right = normals_right && glm::distance(n, glm::vec3(normal[0], normal[1], normal[2])) < 0.02f;
        CHECK(normals_right);
        float u_high = 0.0f;
        for (const glm::vec2& uv : m.uvs) u_high = std::max(u_high, uv.x);
        CHECK(std::abs(u_high - 1.0f) < 1e-6f);
    }
    // Damaged data is refused with a reason, and so is an unknown mode.
    {
        json doc = gltf;
        std::vector<std::uint8_t> broken = packed;
        broken[0] = 0x00;  // the vertex stream's header
        doc["buffers"][0]["uri"] = "data:application/octet-stream;base64," + mcp::base64_encode(broken.data(), broken.size());
        CommandProcessor p;
        const CommandResult r = p.execute("import_gltf", {{"path", write("damaged.gltf", doc)}});
        CHECK(!r.ok && r.data.dump().find("damaged") != std::string::npos);
        doc = gltf;
        doc["bufferViews"][0]["extensions"]["EXT_meshopt_compression"]["mode"] = "MAGIC";
        CHECK(!p.execute("import_gltf", {{"path", write("mode.gltf", doc)}}).ok);
        doc = gltf;
        doc["bufferViews"][0]["extensions"]["EXT_meshopt_compression"]["count"] = 1'000'000'000;
        CHECK(!p.execute("import_gltf", {{"path", write("huge.gltf", doc)}}).ok);
    }
}

void run_phase55_tests() {
    test_meshopt_import();
    test_place_along_path();
    test_subdivision_like_blender();
    test_solidify_uvs();
    test_bevel_filters();
    test_agx();
    test_fur_on_bones();
    test_bone_turns();
    test_sliced_deformers();
    test_bevelled_extrusion();
    test_bevelled_text();
    test_pattern_blend();
}
