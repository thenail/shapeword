// Phase 54: fixes from comparing every feature with Blender. Checked here: rough glass keeps no more
// light than it gets (a white furnace), the default clamp no longer darkens a room lit through a
// lamp close to a wall, deformers leave no shading seam, smooth keys follow Blender's curves, an IK
// foot can stay level, get_scene shows bones where they are at the scene's time, glTF files with
// unlit, specular-glossiness and instanced meshes import, concave OBJ faces are cut right, and the
// new extrusion holes, tube radii, smooth lathes and the smart projection's stretch.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/mcp/server.hpp"
#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/uv_project.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p54";
    std::filesystem::create_directories(dir);
    return dir;
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

void write_file(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
}

// Renders the scene to a PNG and returns its mean linear light over a box of pixels.
struct Rendered {
    std::shared_ptr<const Image> image;
    float mean(int x0, int y0, int x1, int y1) const {
        double sum = 0.0;
        int count = 0;
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                const std::uint8_t* p = &image->rgba[(static_cast<std::size_t>(y) * image->width + x) * 4];
                sum += (test::from_display(p[0] / 255.0f) + test::from_display(p[1] / 255.0f) + test::from_display(p[2] / 255.0f)) / 3.0;
                ++count;
            }
        }
        return static_cast<float>(sum / std::max(count, 1));
    }
};

Rendered render(CommandProcessor& p, const json& settings) {
    const std::filesystem::path path = folder() / "render.png";
    json args = settings;
    args["path"] = path.string();
    args["overwrite"] = true;
    run(p, "render_image", args);
    return {io::decode_image(read_file(path), path.string())};
}

void test_rough_glass() {
    test::context = "render: rough glass in a white furnace";
    // A constant 0.5 panorama (RGBE 128 128 128 128) around a white ball of frosted glass: a renderer
    // that keeps energy shows the ball as bright as the background.
    std::string hdr = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n";
    for (int i = 0; i < 16 * 8; ++i) hdr += std::string(4, static_cast<char>(128));
    const std::filesystem::path sky = folder() / "even.hdr";
    write_file(sky, hdr);
    CommandProcessor p;
    run(p, "set_environment", {{"sky", "image"}, {"image", sky.string()}, {"sun_strength", 0}, {"show_sky", true}, {"ambient", 1}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"segments", 48}, {"rings", 24}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -4, 0}}, {"look_at", {0, 0, 0}}, {"active", true}});
    for (const float roughness : {0.5f, 0.8f}) {
        run(p, "set_material", {{"names", {"Ball"}}, {"color", "#ffffff"}, {"roughness", roughness}, {"metallic", 0}, {"transmission", 1}, {"ior", 1.5}});
        const Rendered r = render(p, {{"width", 48}, {"height", 36}, {"samples", 96}, {"bounces", 32}, {"clamp", 0}, {"denoise", false}});
        const float ball = r.mean(19, 13, 29, 23), around = r.mean(0, 0, 8, 6);
        std::printf("  roughness %.1f: ball %.3f of the background\n", roughness, ball / around);
        CHECK(ball / around < 1.05f && ball / around > 0.9f);  // was 1.09 and 1.89
    }
}

void test_clamp_near_wall() {
    test::context = "render: the clamp and a softbox close to a wall";
    // A wall lit by a large area lamp 5 cm in front of it, seen only by its light bouncing off the
    // floor: points on the lamp chosen by solid angle each bring about the same light, so the
    // default clamp hardly changes the picture (it took ~15% when they were chosen by area).
    CommandProcessor p;
    run(p, "set_environment", {{"sun_strength", 0}, {"ambient", 0}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Floor"}, {"dimensions", {4, 4, 0.1}}, {"location", {0, 0, -0.05}}, {"color", "#bbbbbb"}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Wall"}, {"dimensions", {0.1, 4, 3}}, {"location", {-2.05, 0, 1.5}}, {"color", "#bbbbbb"}});
    run(p, "create_light", {{"name", "Window"}, {"type", "area"}, {"location", {-1.95, 0, 1.5}}, {"rotation", {0, 90, 0}}, {"size", 1.2}, {"power", 400}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {1.9, 0, 1.2}}, {"look_at", {0, 0, 0.6}}, {"lens", 24}, {"active", true}});
    const json base = {{"width", 32}, {"height", 24}, {"samples", 64}, {"bounces", 4}, {"denoise", false}};
    json clamped = base, open = base;
    clamped["clamp"] = 10;
    open["clamp"] = 0;
    const float with = render(p, clamped).mean(0, 0, 32, 24), without = render(p, open).mean(0, 0, 32, 24);
    std::printf("  clamp 10 keeps %.3f of the light\n", with / without);
    CHECK(with / without > 0.95f);
}

void test_deformer_seams() {
    test::context = "deformers: no shading seam";
    // Copies of a vertex split only for a texture seam end up with one normal after a bend or a
    // displace; copies split for a sharp edge (the cylinder's rim) keep theirs.
    for (int which = 0; which < 2; ++which) {
        const Mesh m = which == 0 ? ops::bend(ops::make_cylinder(0.5f, 3.0f, 24), 2, 0, 90.0f) : ops::displace(ops::make_uv_sphere(1.0f, 24, 12), 0.1f, 0.5f, 7, -1, 0.5f);
        float worst = 0.0f;
        for (std::size_t i = 0; i < m.positions.size(); ++i) {
            for (std::size_t j = i + 1; j < m.positions.size(); ++j) {
                if (glm::length(m.positions[i] - m.positions[j]) > 1e-5f) continue;
                const float angle = glm::degrees(std::acos(std::clamp(glm::dot(m.normals[i], m.normals[j]), -1.0f, 1.0f)));
                if (angle < 35.0f) worst = std::max(worst, angle);  // smooth copies; rims are ~90
            }
        }
        std::printf("  %s: worst gap %.2f degrees\n", which == 0 ? "bent cylinder" : "displaced ball", worst);
        CHECK(worst < 0.5f);  // was 11 and 33
    }
}

// The location's z of a keyed cube at `time`.
float z_at(CommandProcessor& p, float time) {
    run(p, "set_time", {{"time", time}});
    return run(p, "get_scene", json::object()).data["objects"][0]["animation"]["at_scene_time"]["location"][2].get<float>();
}

void test_smooth_keys() {
    test::context = "animation: smooth keys as Blender's continuous acceleration";
    // Values Blender 5.2 gives for the same keys (auto clamped handles, continuous acceleration).
    struct Case {
        std::vector<std::pair<double, double>> keys;
        std::vector<std::pair<double, double>> blender;
    };
    const std::vector<Case> cases = {
        {{{0, 0}, {1, 0.2f}, {2, 3}, {3, 3.1f}}, {{0.5f, 0.025f}, {1.5f, 1.638f}, {2.5f, 3.087f}}},
        {{{0, 0}, {1, 1}, {3, 3}, {4, 3.1f}}, {{0.5f, 0.319f}, {2.0f, 2.288f}, {3.5f, 3.087f}}},
    };
    for (const Case& c : cases) {
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}});
        for (const auto& [t, v] : c.keys) run(p, "set_keyframe", {{"name", "A"}, {"time", t}, {"location", {0, 0, v}}});
        for (const auto& [t, v] : c.blender) {
            const double z = z_at(p, static_cast<float>(t));
            if (std::abs(z - v) > 2e-3) std::printf("  at %.1f: %.4f, Blender %.4f\n", t, z, v);
            CHECK(std::abs(z - v) < 2e-3);
        }
    }
}

void test_ik_and_bones_now() {
    test::context = "animation: a level foot and bones at the scene's time";
    for (const bool keep : {false, true}) {
        CommandProcessor p;
        run(p, "create_bones", {{"bones", json::array({{{"name", "Hip"}, {"head", {0, 0, 1.0}}, {"tail", {0, 0, 1.1}}},
                                                       {{"name", "Thigh"}, {"head", {0, 0, 1.0}}, {"tail", {0, -0.02, 0.5}}, {"parent", "Hip"}},
                                                       {{"name", "Shin"}, {"head", {0, -0.02, 0.5}}, {"tail", {0, 0, 0.05}}, {"parent", "Thigh"}},
                                                       {{"name", "Foot"}, {"head", {0, 0, 0.05}}, {"tail", {0, -0.2, 0.05}}, {"parent", "Shin"}}})}});
        run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Goal"}, {"location", {0, 0, 0.05}}, {"scale", {0.03, 0.03, 0.03}}});
        run(p, "set_ik", {{"bone", "Shin"}, {"target", "Goal"}, {"chain", 2}, {"bend", {0, -1, 0}}, {"keep_rotation", keep}});
        run(p, "set_keyframe", {{"name", "Hip"}, {"time", 0}, {"location", {0, 0, 1.0}}});
        run(p, "set_keyframe", {{"name", "Hip"}, {"time", 1}, {"location", {0, 0, 0.8}}});
        run(p, "set_time", {{"time", 1}});
        const json scene = run(p, "get_scene", json::object()).data;
        json foot, hip;
        for (const json& o : scene["objects"]) {
            if (o["name"] == "Foot") foot = o;
            if (o["name"] == "Hip") hip = o;
        }
        // The hip's head is where its keys put it now; its rest place is given too.
        CHECK(std::abs(hip["head"][2].get<float>() - 0.8f) < 1e-3f && std::abs(hip["rest_head"][2].get<float>() - 1.0f) < 1e-3f);
        const glm::vec3 d(foot["tail"][0].get<float>() - foot["head"][0].get<float>(), foot["tail"][1].get<float>() - foot["head"][1].get<float>(),
                          foot["tail"][2].get<float>() - foot["head"][2].get<float>());
        const float pitch = glm::degrees(std::atan2(d.z, -d.y));
        std::printf("  keep_rotation %s: foot pitch %.1f degrees\n", keep ? "true" : "false", pitch);
        CHECK(keep ? std::abs(pitch) < 0.5f : std::abs(pitch) > 20.0f);
        if (keep) CHECK(scene.dump().find("\"keep_rotation\":true") != std::string::npos);
    }
}

void test_gltf_extensions() {
    test::context = "gltf import: unlit, specular-glossiness, instancing";
    // A triangle placed three times by EXT_mesh_gpu_instancing with an unlit red material, and once
    // more in a gold specular-glossiness material; all three extensions required.
    std::vector<float> data = {0, 0, 0, 1, 0, 0, 0, 1, 0,   // positions
                               0, 0, 0, 2, 0, 0, 4, 0, 0};  // the copies' places
    const std::string uri = "data:application/octet-stream;base64," + mcp::base64_encode(data.data(), data.size() * sizeof(float));
    const json gltf = {
        {"asset", {{"version", "2.0"}}},
        {"extensionsUsed", {"KHR_materials_unlit", "KHR_materials_pbrSpecularGlossiness", "EXT_mesh_gpu_instancing"}},
        {"extensionsRequired", {"KHR_materials_unlit", "KHR_materials_pbrSpecularGlossiness", "EXT_mesh_gpu_instancing"}},
        {"buffers", {{{"byteLength", 72}, {"uri", uri}}}},
        {"bufferViews", {{{"buffer", 0}, {"byteOffset", 0}, {"byteLength", 36}}, {{"buffer", 0}, {"byteOffset", 36}, {"byteLength", 36}}}},
        {"accessors", {{{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
                       {{"bufferView", 1}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}}}},
        {"materials", {{{"pbrMetallicRoughness", {{"baseColorFactor", {1, 0, 0, 1}}}}, {"extensions", {{"KHR_materials_unlit", json::object()}}}},
                       {{"extensions", {{"KHR_materials_pbrSpecularGlossiness", {{"diffuseFactor", {0, 0, 0, 1}}, {"specularFactor", {1, 0.8, 0.2}}, {"glossinessFactor", 0.7}}}}}}}},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"material", 0}}}}}, {{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"material", 1}}}}}}},
        {"nodes", {{{"mesh", 0}, {"name", "Red"}, {"extensions", {{"EXT_mesh_gpu_instancing", {{"attributes", {{"TRANSLATION", 1}}}}}}}}, {{"mesh", 1}, {"name", "Gold"}, {"translation", {0, 5, 0}}}}},
        {"scenes", {{{"nodes", {0, 1}}}}},
        {"scene", 0},
    };
    const std::filesystem::path path = folder() / "extensions.gltf";
    write_file(path, gltf.dump());
    CommandProcessor p;
    run(p, "import_gltf", {{"path", path.string()}});
    const Scene& scene = p.scene();
    CHECK(scene.objects().size() == 4);
    int red = 0;
    for (const Object& o : scene.objects()) {
        if (o.name.rfind("Red", 0) == 0) {
            ++red;
            CHECK(glm::length(o.material.emission - glm::vec3(1, 0, 0)) < 1e-3f && glm::length(o.material.base_color) < 1e-3f);
        }
    }
    CHECK(red == 3);
    const Object* third = scene.find_by_name("Red.2");
    CHECK(third != nullptr && glm::length(glm::vec3(scene.world_matrix(*third)[3]) - glm::vec3(4, 0, 0)) < 1e-3f);  // glTF +X stays +X
    const Object* gold = scene.find_by_name("Gold");
    CHECK(gold != nullptr && gold->material.metallic > 0.95f && std::abs(gold->material.roughness - 0.3f) < 1e-3f &&
          glm::length(gold->material.base_color - glm::vec3(1, 0.8f, 0.2f)) < 0.02f);
    // A file that needs compression is refused with that reason; another unknown one without it.
    json draco = gltf;
    draco["extensionsRequired"] = {"KHR_draco_mesh_compression"};
    write_file(folder() / "draco.gltf", draco.dump());
    const CommandResult refused = p.execute("import_gltf", {{"path", (folder() / "draco.gltf").string()}});
    CHECK(!refused.ok && refused.data.dump().find("compression") != std::string::npos);
    draco["extensionsRequired"] = {"EXT_something_new"};
    write_file(folder() / "new.gltf", draco.dump());
    const CommandResult unknown = p.execute("import_gltf", {{"path", (folder() / "new.gltf").string()}});
    CHECK(!unknown.ok && unknown.data.dump().find("compression") == std::string::npos);
}

float area_of(const Mesh& m) {
    float a = 0.0f;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        a += 0.5f * glm::length(glm::cross(m.positions[m.indices[t + 1]] - m.positions[m.indices[t]], m.positions[m.indices[t + 2]] - m.positions[m.indices[t]]));
    }
    return a;
}

float volume_of(const Mesh& m) {
    double v = 0.0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        v += glm::dot(glm::dvec3(m.positions[m.indices[t]]), glm::cross(glm::dvec3(m.positions[m.indices[t + 1]]), glm::dvec3(m.positions[m.indices[t + 2]])));
    }
    return static_cast<float>(v / 6.0);
}

void test_obj_concave() {
    test::context = "obj import: concave faces";
    // One L-shaped face of area 3 (a fan from its first corner would cover 4).
    write_file(folder() / "L.obj", "o L\nv 2 0 0\nv 2 1 0\nv 1 1 0\nv 1 2 0\nv 0 2 0\nv 0 0 0\nf 1 2 3 4 5 6\n");
    CommandProcessor p;
    run(p, "import_mesh", {{"path", (folder() / "L.obj").string()}, {"scale", 1}});
    const Object* l = p.scene().find_by_name("L");
    CHECK(l != nullptr && std::abs(area_of(*l->mesh) - 3.0f) < 1e-4f);
}

void test_shapes() {
    test::context = "modeling: holes, radii, smooth lathe";
    CommandProcessor p;
    // A 2 x 2 x 0.2 plate with a 1 x 1 hole and two overlapping ones that count once.
    run(p, "create_extrusion", {{"name", "Washer"}, {"points", {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}}, {"height", 0.2},
                                {"holes", {{{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}, {{-0.5, -0.5}, {0.5, -0.5}, {0.5, 0.5}, {-0.5, 0.5}}}}});
    CHECK(std::abs(volume_of(*p.scene().find_by_name("Washer")->mesh) - 0.6f) < 1e-3f);
    const CommandResult outside = p.execute("create_extrusion", {{"points", {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}}, {"height", 0.2}, {"holes", {{{-3, -3}, {3, -3}, {0, 3}}}}});
    CHECK(!outside.ok && outside.data.dump().find("not inside") != std::string::npos);
    // A horn: thick at its root, thin at its tip.
    run(p, "create_tube", {{"name", "Horn"}, {"points", {{0, 0, 0}, {0, 0, 1}, {0.5, 0, 1.8}}}, {"radii", {0.4, 0.2, 0.02}}});
    const Mesh& horn = *p.scene().find_by_name("Horn")->mesh;
    float root = 0.0f, tip = 1.0f;
    const Object& h = *p.scene().find_by_name("Horn");
    for (const glm::vec3& q : horn.positions) {
        const glm::vec3 w = glm::vec3(p.scene().world_matrix(h) * glm::vec4(q, 1.0f));
        if (std::abs(w.z) < 1e-4f) root = std::max(root, glm::length(glm::vec2(w)));
    }
    tip = glm::length(glm::vec3(0.5f, 0, 1.8f) - glm::vec3(p.scene().world_matrix(h) * glm::vec4(horn.positions.back(), 1.0f)));
    CHECK(std::abs(root - 0.4f) < 1e-3f && tip < 0.03f);
    CHECK(!p.execute("create_tube", {{"points", {{0, 0, 0}, {0, 0, 1}}}, {"radii", {0.1}}}).ok);
    // A smooth lathe still passes through its points, with more rings between them.
    const std::vector<glm::vec2> profile = {{0, 0}, {0.4f, 0}, {0.6f, 0.5f}, {0.3f, 1.1f}, {0, 1.2f}};
    const Mesh plain = ops::make_lathe(profile, 32), smooth = ops::make_lathe(profile, 32, true);
    CHECK(smooth.positions.size() > 3 * plain.positions.size());
    bool passes = false;
    for (const glm::vec3& q : smooth.positions) passes = passes || glm::length(q - glm::vec3(0.6f, 0, 0.5f)) < 1e-4f;
    CHECK(passes);
}

void test_smart_stretch() {
    test::context = "uv: smart projection stretch";
    // Area-weighted mean of each face's longer / shorter stretch: Blender's smart project gives 1.25
    // on this sphere; patches projected along their first face's normal gave 1.42.
    const Mesh m = ops::project_uvs(ops::make_uv_sphere(1.0f, 32, 16), ops::UvProjection::Smart);
    double sum = 0.0, total = 0.0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        const glm::vec3 e1 = m.positions[m.indices[t + 1]] - m.positions[m.indices[t]], e2 = m.positions[m.indices[t + 2]] - m.positions[m.indices[t]];
        const glm::vec2 d1 = m.uvs[m.indices[t + 1]] - m.uvs[m.indices[t]], d2 = m.uvs[m.indices[t + 2]] - m.uvs[m.indices[t]];
        const float area = 0.5f * glm::length(glm::cross(e1, e2));
        if (area < 1e-9f) continue;
        const glm::vec3 x = glm::normalize(e1), y = glm::normalize(glm::cross(glm::cross(e1, e2), e1));
        const glm::mat2 from(glm::dot(e1, x), glm::dot(e1, y), glm::dot(e2, x), glm::dot(e2, y));
        const glm::mat2 to(d1.x, d1.y, d2.x, d2.y);
        const glm::mat2 j = to * glm::inverse(from);
        // Singular values of the 2 x 2 map.
        const float a = j[0][0], b = j[1][0], c = j[0][1], d = j[1][1];
        const float s1 = std::sqrt((a + d) * (a + d) + (b - c) * (b - c)), s2 = std::sqrt((a - d) * (a - d) + (b + c) * (b + c));
        const float big = 0.5f * (s1 + s2), small = 0.5f * std::abs(s1 - s2);
        if (small <= 1e-12f) continue;
        sum += area * big / small;
        total += area;
    }
    const double stretch = sum / total;
    std::printf("  sphere stretch %.3f (Blender 1.25)\n", stretch);
    CHECK(stretch < 1.3);
}

}  // namespace

void run_phase54_tests() {
    test_deformer_seams();
    test_smooth_keys();
    test_ik_and_bones_now();
    test_gltf_extensions();
    test_obj_concave();
    test_shapes();
    test_smart_stretch();
    test_rough_glass();
    test_clamp_near_wall();
}
