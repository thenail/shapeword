// Phase 57: Draco-compressed glTF (KHR_draco_mesh_compression). A mesh encoded with Draco's own
// encoder, at the quantization exporters use, must import with its triangles, positions within the
// quantization step, normals and texture coordinates; damaged data must be refused with a reason.
// And a second set of texture coordinates (glTF TEXCOORD_1, FBX's second UV layer): pictures that
// use it are laid on by it in renders, kept through modifiers, scene files and glTF export.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <draco/compression/encode.h>
#include <draco/mesh/triangle_soup_mesh_builder.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"
#include "shapeword/mcp/server.hpp"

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

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p57";
    std::filesystem::create_directories(dir);
    return dir;
}

std::string write(const char* name, const json& doc) {
    const std::filesystem::path path = work_folder() / name;
    std::ofstream(path, std::ios::binary) << doc.dump();
    return path.string();
}

// A 2 m x 1 m grid of 8 x 4 squares in the file's x-y plane, bulged in z, with normals and
// texture coordinates: what it is, and as a Draco-compressed glTF.
struct Sheet {
    std::vector<glm::vec3> positions;
    std::vector<std::uint8_t> encoded;
    json gltf;
};

glm::vec3 sheet_point(float u, float v) { return {2.0f * u - 1.0f, v, 0.2f * std::sin(3.14159265f * u)}; }

Sheet make_sheet() {
    Sheet sheet;
    const int nu = 8, nv = 4;
    draco::TriangleSoupMeshBuilder builder;
    builder.Start(nu * nv * 2);
    const int position = builder.AddAttribute(draco::GeometryAttribute::POSITION, 3, draco::DT_FLOAT32);
    const int normal = builder.AddAttribute(draco::GeometryAttribute::NORMAL, 3, draco::DT_FLOAT32);
    const int uv = builder.AddAttribute(draco::GeometryAttribute::TEX_COORD, 2, draco::DT_FLOAT32);
    int face = 0;
    const auto corner = [&](int i, int j, glm::vec3& p, glm::vec3& n, glm::vec2& t) {
        const float u = static_cast<float>(i) / nu, v = static_cast<float>(j) / nv;
        p = sheet_point(u, v);
        const glm::vec3 du = sheet_point(u + 1e-3f, v) - sheet_point(u - 1e-3f, v);
        n = glm::normalize(glm::cross(du, glm::vec3(0, 1, 0)));
        t = {u, 1.0f - v};
    };
    for (int j = 0; j < nv; ++j) {
        for (int i = 0; i < nu; ++i) {
            const int quad[2][3][2] = {{{i, j}, {i + 1, j}, {i + 1, j + 1}}, {{i, j}, {i + 1, j + 1}, {i, j + 1}}};
            for (const auto& tri : quad) {
                glm::vec3 p[3], n[3];
                glm::vec2 t[3];
                for (int k = 0; k < 3; ++k) {
                    corner(tri[k][0], tri[k][1], p[k], n[k], t[k]);
                    sheet.positions.push_back(p[k]);
                }
                builder.SetAttributeValuesForFace(position, draco::FaceIndex(face), &p[0], &p[1], &p[2]);
                builder.SetAttributeValuesForFace(normal, draco::FaceIndex(face), &n[0], &n[1], &n[2]);
                builder.SetAttributeValuesForFace(uv, draco::FaceIndex(face), &t[0], &t[1], &t[2]);
                ++face;
            }
        }
    }
    const std::unique_ptr<draco::Mesh> mesh = builder.Finalize();
    draco::Encoder encoder;
    encoder.SetAttributeQuantization(draco::GeometryAttribute::POSITION, 14);
    encoder.SetAttributeQuantization(draco::GeometryAttribute::NORMAL, 10);
    encoder.SetAttributeQuantization(draco::GeometryAttribute::TEX_COORD, 12);
    encoder.SetSpeedOptions(3, 3);
    draco::EncoderBuffer encoded;
    CHECK(encoder.EncodeMeshToBuffer(*mesh, &encoded).ok());
    const std::size_t points = mesh->num_points();
    const auto* data = reinterpret_cast<const std::uint8_t*>(encoded.data());
    sheet.encoded.assign(data, data + encoded.size());
    sheet.gltf = {
        {"asset", {{"version", "2.0"}}},
        {"extensionsUsed", {"KHR_draco_mesh_compression"}},
        {"extensionsRequired", {"KHR_draco_mesh_compression"}},
        {"buffers", {{{"byteLength", encoded.size()}, {"uri", "data:application/octet-stream;base64," + mcp::base64_encode(data, encoded.size())}}}},
        {"bufferViews", {{{"buffer", 0}, {"byteLength", encoded.size()}}}},
        {"accessors", {{{"componentType", 5126}, {"count", points}, {"type", "VEC3"}, {"min", {-1, 0, 0}}, {"max", {1, 1, 0.2}}},
                       {{"componentType", 5126}, {"count", points}, {"type", "VEC3"}},
                       {{"componentType", 5126}, {"count", points}, {"type", "VEC2"}},
                       {{"componentType", 5125}, {"count", 3 * mesh->num_faces()}, {"type", "SCALAR"}}}},
        {"meshes", {{{"name", "Sheet"},
                     {"primitives", {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}, {"TEXCOORD_0", 2}}},
                                      {"indices", 3},
                                      {"extensions", {{"KHR_draco_mesh_compression",
                                                       {{"bufferView", 0},
                                                        {"attributes", {{"POSITION", mesh->attribute(position)->unique_id()},
                                                                        {"NORMAL", mesh->attribute(normal)->unique_id()},
                                                                        {"TEXCOORD_0", mesh->attribute(uv)->unique_id()}}}}}}}}}}}}},
        {"nodes", {{{"name", "Sheet"}, {"mesh", 0}}}},
        {"scenes", {{{"nodes", {0}}}}},
        {"scene", 0}};
    return sheet;
}

void test_draco_import() {
    test::context = "import: Draco-compressed glTF";
    const Sheet sheet = make_sheet();
    CommandProcessor p;
    run(p, "import_gltf", {{"path", write("draco.gltf", sheet.gltf)}});
    const Object* object = p.scene().find_by_name("Sheet");
    CHECK(object != nullptr && object->mesh != nullptr);
    if (object == nullptr || object->mesh == nullptr) return;
    const Mesh& m = *object->mesh;
    std::printf("    %zu triangles, %zu vertices\n", m.triangle_count(), m.positions.size());
    CHECK(m.triangle_count() == 64);
    CHECK(m.normals.size() == m.positions.size() && m.uvs.size() == m.positions.size());
    // Every corner of every triangle is one of the sheet's, within the 14-bit quantization step
    // (2 m / 16383), and the uvs and normals belong to it.
    float worst = 0.0f, worst_normal = 0.0f, worst_uv = 0.0f;
    for (std::size_t t = 0; t < m.indices.size(); ++t) {
        const std::uint32_t v = m.indices[t];
        const glm::vec3 at = m.positions[v];
        const float u = (at.x + 1.0f) / 2.0f;
        worst = std::max(worst, glm::distance(at, sheet_point(u, at.y)));
        const glm::vec3 du = sheet_point(u + 1e-3f, at.y) - sheet_point(u - 1e-3f, at.y);
        worst_normal = std::max(worst_normal, glm::distance(m.normals[v], glm::normalize(glm::cross(du, glm::vec3(0, 1, 0)))));
        worst_uv = std::max(worst_uv, glm::distance(m.uvs[v], glm::vec2(u, 1.0f - at.y)));
    }
    std::printf("    off the sheet by %.6f m, normals by %.4f, uvs by %.5f\n", worst, worst_normal, worst_uv);
    CHECK(worst < 2e-4f);
    CHECK(worst_normal < 0.01f);
    CHECK(worst_uv < 1e-3f);
    // Wound the same way as the file: the bulge's normals point up (+z) and so do its faces.
    int facing = 0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        const glm::vec3 a = m.positions[m.indices[t]], b = m.positions[m.indices[t + 1]], c = m.positions[m.indices[t + 2]];
        if (glm::dot(glm::cross(b - a, c - a), m.normals[m.indices[t]]) > 0.0f) ++facing;
    }
    CHECK(facing == 64);
}

void test_draco_refusals() {
    test::context = "import: damaged Draco data";
    const Sheet sheet = make_sheet();
    CommandProcessor p;
    {
        // The header's magic word broken.
        json doc = sheet.gltf;
        const std::string prefix = "data:application/octet-stream;base64,";
        std::vector<std::uint8_t> bytes = sheet.encoded;
        CHECK(bytes.size() > 8);
        bytes[0] = 'X';
        doc["buffers"][0]["uri"] = prefix + mcp::base64_encode(bytes.data(), bytes.size());
        const CommandResult r = p.execute("import_gltf", {{"path", write("damaged.gltf", doc)}});
        CHECK(!r.ok && r.data.dump().find("Draco") != std::string::npos);
        // Cut short.
        bytes[0] = 'D';
        bytes.resize(bytes.size() / 2);
        doc["buffers"][0]["uri"] = prefix + mcp::base64_encode(bytes.data(), bytes.size());
        doc["buffers"][0]["byteLength"] = bytes.size();
        doc["bufferViews"][0]["byteLength"] = bytes.size();
        CHECK(!p.execute("import_gltf", {{"path", write("short.gltf", doc)}}).ok);
    }
    {
        json doc = sheet.gltf;  // an attribute id the data does not have
        doc["meshes"][0]["primitives"][0]["extensions"]["KHR_draco_mesh_compression"]["attributes"]["NORMAL"] = 99;
        CHECK(!p.execute("import_gltf", {{"path", write("id.gltf", doc)}}).ok);
    }
    {
        json doc = sheet.gltf;  // the accessors' counts must be the decoded ones
        doc["accessors"][0]["count"] = 3;
        CHECK(!p.execute("import_gltf", {{"path", write("count.gltf", doc)}}).ok);
    }
    {
        json doc = sheet.gltf;  // no indices
        doc["meshes"][0]["primitives"][0].erase("indices");
        CHECK(!p.execute("import_gltf", {{"path", write("indices.gltf", doc)}}).ok);
    }
    CHECK(p.scene().objects().empty());
}


// A 1 m square in the file's x-y plane (facing the scene's -y), its picture half red and half blue.
// Its first texture coordinates all point at the red half, its second at the blue half; the base
// color and occlusion textures read the second set.
std::vector<std::uint8_t> two_set_square() {
    json doc = {{"asset", {{"version", "2.0"}}}};
    std::vector<std::uint8_t> bin;
    const auto view = [&](const void* data, std::size_t bytes) {
        while (bin.size() % 4) bin.push_back(0);
        const std::size_t offset = bin.size();
        bin.insert(bin.end(), static_cast<const std::uint8_t*>(data), static_cast<const std::uint8_t*>(data) + bytes);
        doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}});
        return static_cast<int>(doc["bufferViews"].size() - 1);
    };
    const std::vector<float> positions{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
    const std::vector<float> uv0{0.25f, 0.5f, 0.25f, 0.5f, 0.25f, 0.5f, 0.25f, 0.5f};
    const std::vector<float> uv1{0.75f, 0.5f, 0.75f, 0.5f, 0.75f, 0.5f, 0.75f, 0.5f};
    const std::vector<std::uint16_t> indices{0, 1, 2, 0, 2, 3};
    doc["accessors"] = json::array({{{"bufferView", view(positions.data(), 48)}, {"componentType", 5126}, {"count", 4}, {"type", "VEC3"},
                                     {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
                                    {{"bufferView", view(uv0.data(), 32)}, {"componentType", 5126}, {"count", 4}, {"type", "VEC2"}},
                                    {{"bufferView", view(uv1.data(), 32)}, {"componentType", 5126}, {"count", 4}, {"type", "VEC2"}},
                                    {{"bufferView", view(indices.data(), 12)}, {"componentType", 5123}, {"count", 6}, {"type", "SCALAR"}}});
    const std::uint8_t rgba[] = {255, 0, 0, 255, 0, 0, 255, 255};  // red | blue
    const std::vector<std::uint8_t> png = io::encode_png_rgba(2, 1, rgba);
    doc["images"] = json::array({{{"bufferView", view(png.data(), png.size())}, {"mimeType", "image/png"}}});
    doc["samplers"] = json::array({{{"magFilter", 9728}, {"minFilter", 9728}}});
    doc["textures"] = json::array({{{"source", 0}, {"sampler", 0}}});
    doc["materials"] = json::array({{{"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}, {"texCoord", 1}}}, {"metallicFactor", 0}}},
                                     {"occlusionTexture", {{"index", 0}, {"texCoord", 1}}},
                                     {"doubleSided", true}}});
    doc["meshes"] = json::array({{{"primitives", json::array({{{"attributes", {{"POSITION", 0}, {"TEXCOORD_0", 1}, {"TEXCOORD_1", 2}}},
                                                               {"indices", 3},
                                                               {"material", 0}}})}}});
    doc["nodes"] = json::array({{{"mesh", 0}, {"name", "Square"}}});
    doc["scenes"] = json::array({{{"nodes", {0}}}});
    doc["scene"] = 0;
    while (bin.size() % 4) bin.push_back(0);
    doc["buffers"] = json::array({{{"byteLength", bin.size()}}});
    std::string text = doc.dump();
    while (text.size() % 4) text.push_back(' ');
    std::vector<std::uint8_t> out;
    const auto put = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    };
    put(0x46546C67);
    put(2);
    put(static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + bin.size()));
    put(static_cast<std::uint32_t>(text.size()));
    put(0x4E4F534A);
    out.insert(out.end(), text.begin(), text.end());
    put(static_cast<std::uint32_t>(bin.size()));
    put(0x004E4942);
    out.insert(out.end(), bin.begin(), bin.end());
    return out;
}

void write_bytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

json glb_json(const std::vector<std::uint8_t>& glb) {
    const std::uint32_t length = glb[12] | (glb[13] << 8) | (glb[14] << 16) | (static_cast<std::uint32_t>(glb[15]) << 24);
    return json::parse(std::string(glb.begin() + 20, glb.begin() + 20 + length));
}

// The middle pixel of a small render looking at the square, red and blue.
glm::ivec3 square_color(Scene& scene) {
    ops::evaluate_modifiers(scene);
    render::RenderSettings s;
    s.width = 16;
    s.height = 16;
    s.samples = 8;
    s.denoise = false;
    s.adaptive = false;
    s.threads = 2;
    const render::RenderResult r = render::render(scene, s);
    const std::uint8_t* c = &r.rgb[(static_cast<std::size_t>(8) * 16 + 8) * 3];
    return {c[0], c[1], c[2]};
}

void test_second_uv_import() {
    test::context = "second texture coordinates from glTF";
    write_bytes(work_folder() / "two_sets.glb", two_set_square());
    CommandProcessor p;
    p.set_export_directory(work_folder());
    CommandResult r = run(p, "import_gltf", {{"path", "two_sets.glb"}});
    CHECK(!r.data.contains("warnings"));
    if (r.data.contains("warnings")) std::printf("    %s\n", r.data["warnings"].dump().c_str());
    const Object* square = p.scene().find_by_name("Square");
    CHECK(square && square->mesh && square->mesh->uvs2.size() == square->mesh->positions.size());
    if (!square || !square->mesh || square->mesh->uvs2.empty()) return;
    CHECK(std::abs(square->mesh->uvs[0].x - 0.25f) < 1e-6f && std::abs(square->mesh->uvs2[0].x - 0.75f) < 1e-6f);
    CHECK(square->material.second_uv_maps == (Material::kImageMap | Material::kOcclusionMap));

    // The picture is laid on by the second set (blue); [] puts it back on the first (red).
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0.5, -3, 0.5}}, {"look_at", {0.5, 0, 0.5}}, {"lens", 80}});
    run(p, "set_environment", {{"ambient", 1}, {"sun_strength", 0}});
    const glm::ivec3 second = square_color(p.scene());
    run(p, "set_material", {{"name", "Square"}, {"second_uv", json::array()}});
    const glm::ivec3 first = square_color(p.scene());
    std::printf("    by the second set %d %d %d, by the first %d %d %d\n", second.x, second.y, second.z, first.x, first.y, first.z);
    CHECK(second.z > 40 && second.x < second.z / 4);
    CHECK(first.x > 40 && first.z < first.x / 4);
    run(p, "set_material", {{"name", "Square"}, {"second_uv", json::array({"image", "occlusion"})}});
    CHECK(p.scene().find_by_name("Square")->material.second_uv_maps == (Material::kImageMap | Material::kOcclusionMap));
    CHECK(!p.execute("set_material", {{"name", "Square"}, {"second_uv", json::array({"lightmap"})}}).ok);
    CHECK(!p.execute("set_material", {{"name", "Square"}, {"second_uv", "image"}}).ok);
    const json info = run(p, "get_scene", {{"names", {"Square"}}}).data["objects"][0];
    CHECK(info.contains("maps") && info["maps"].value("second_uv", json::array()) == json::array({"image", "occlusion"}));

    // Export writes both sets and points the textures at the second; it comes back the same.
    const std::vector<std::uint8_t> glb = io::export_glb(p.scene());
    const json doc = glb_json(glb);
    const json& attributes = doc["meshes"][0]["primitives"][0]["attributes"];
    CHECK(attributes.contains("TEXCOORD_0") && attributes.contains("TEXCOORD_1"));
    const json& m = doc["materials"][0];
    CHECK(m["pbrMetallicRoughness"]["baseColorTexture"].value("texCoord", 0) == 1);
    CHECK(m["occlusionTexture"].value("texCoord", 0) == 1);
    write_bytes(work_folder() / "two_sets_out.glb", glb);
    CommandProcessor q;
    q.set_export_directory(work_folder());
    run(q, "import_gltf", {{"path", "two_sets_out.glb"}});
    const Object* back = q.scene().find_by_name("Square");
    CHECK(back && back->mesh && back->mesh->uvs2.size() == back->mesh->positions.size());
    CHECK(back && back->material.second_uv_maps == (Material::kImageMap | Material::kOcclusionMap));
    if (back && back->mesh && !back->mesh->uvs2.empty()) CHECK(std::abs(back->mesh->uvs2[0].x - 0.75f) < 1e-6f);

    // A scene file keeps both.
    const Scene reopened = io::load_scene(io::save_scene(p.scene(), "test")).scene;
    const Object* saved = reopened.find_by_name("Square");
    square = p.scene().find_by_name("Square");  // the camera added since moved the objects
    CHECK(saved && saved->mesh && saved->mesh->uvs2 == square->mesh->uvs2);
    CHECK(saved && saved->material.second_uv_maps == square->material.second_uv_maps);

    // A file whose second set is missing: its textures use the first, with a warning.
    std::vector<std::uint8_t> bytes = two_set_square();
    std::string text(bytes.begin() + 20, bytes.begin() + 20 + (bytes[12] | (bytes[13] << 8)));
    const std::size_t at = text.find(",\"TEXCOORD_1\":2");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) {
        text.replace(at, 15, std::string(15, ' '));
        std::copy(text.begin(), text.end(), bytes.begin() + 20);
        write_bytes(work_folder() / "one_set.glb", bytes);
        CommandProcessor w;
        w.set_export_directory(work_folder());
        r = run(w, "import_gltf", {{"path", "one_set.glb"}});
        CHECK(r.data.contains("warnings"));
        const Object* one = w.scene().find_by_name("Square");
        CHECK(one && one->mesh && one->mesh->uvs2.empty() && one->material.second_uv_maps == 0);
    }
}

void test_second_uv_kept() {
    test::context = "second texture coordinates through modifiers";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Drill"}, {"dimensions", {0.5, 0.5, 3}}});
    // A box projection on the second set over a cylinder projection on the first, which it keeps.
    run(p, "add_modifier", {{"name", "Box"}, {"type", "uv_project"}, {"projection", "cylinder"}});
    ops::evaluate_modifiers(p.scene());
    const std::vector<glm::vec2> own = p.scene().find_by_name("Box")->evaluated->uvs;
    CHECK(!own.empty());
    run(p, "add_modifier", {{"name", "Box"}, {"type", "uv_project"}, {"projection", "box"}, {"uv_set", 2}});
    CHECK(!p.execute("add_modifier", {{"name", "Box"}, {"type", "uv_project"}, {"uv_set", 3}}).ok);
    ops::evaluate_modifiers(p.scene());
    const Object* box = p.scene().find_by_name("Box");
    CHECK(box->evaluated && box->evaluated->uvs2.size() == box->evaluated->positions.size());
    CHECK(box->evaluated && box->evaluated->uvs.size() == box->evaluated->positions.size());
    if (box->evaluated) {
        // Each corner's first coordinates are ones the cylinder projection made.
        bool kept = true;
        for (const glm::vec2& uv : box->evaluated->uvs) kept = kept && std::find(own.begin(), own.end(), uv) != own.end();
        CHECK(kept);
        CHECK(box->evaluated->uvs != box->evaluated->uvs2);
    }
    // A shape with no coordinates gets the projection on both sets.
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"location", {5, 0, 0}}});
    run(p, "add_modifier", {{"name", "Ball"}, {"type", "uv_project"}, {"projection", "sphere"}, {"uv_set", 2}});
    ops::evaluate_modifiers(p.scene());
    const Object* ball = p.scene().find_by_name("Ball");
    CHECK(ball->evaluated && !ball->evaluated->uvs2.empty() && ball->evaluated->uvs.size() == ball->evaluated->uvs2.size());
    // Then a boolean and a subdivision keep both sets.
    run(p, "add_modifier", {{"name", "Box"}, {"type", "boolean"}, {"operation", "difference"}, {"object", "Drill"}});
    run(p, "add_modifier", {{"name", "Box"}, {"type", "subdivision"}, {"levels", 1}});
    ops::evaluate_modifiers(p.scene());
    box = p.scene().find_by_name("Box");
    CHECK(box->evaluated && box->evaluated->uvs2.size() == box->evaluated->positions.size());
    CHECK(box->evaluated && box->evaluated->uvs.size() == box->evaluated->positions.size());
    if (box->evaluated) {
        float lo = 1e9f, hi = -1e9f;
        for (const glm::vec2& uv : box->evaluated->uvs2) {
            lo = std::min({lo, uv.x, uv.y});
            hi = std::max({hi, uv.x, uv.y});
        }
        std::printf("    %zu corners, second set from %.3f to %.3f\n", box->evaluated->positions.size(), lo, hi);
        CHECK(hi > lo + 0.1f);
        CHECK(box->evaluated->validate().empty());
    }
}

}  // namespace

void run_phase57_tests() {
    test_draco_import();
    test_draco_refusals();
    test_second_uv_import();
    test_second_uv_kept();
}
