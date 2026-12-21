// Phase 60: a PLY reader (import_mesh with a .ply file), checked against Blender's own PLY test files
// (bench/blender_io.py). ASCII and binary in either byte order; header lines ending in CRLF; binary
// data whose first byte is a line feed; faces before the vertices they name; coordinates in any
// order and of any type; the type names of both PLY dialects; triangle strips; extra elements and
// properties passed over; vertex and face colors through a palette picture; texture coordinates and
// the picture a TextureFile comment names; the file's normals; and the checks an untrusted file needs.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/io/png.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes bytes(const std::string& text) {
    return Bytes(text.begin(), text.end());
}

io::ImportResult read(const std::string& text, const io::SiblingLoader& sibling = {}) {
    return io::import_ply(bytes(text), "part", sibling);
}

// The error an import gives, or "" when it succeeds.
std::string refusal(const Bytes& file, std::size_t max_vertices = 4'000'000) {
    try {
        io::import_ply(file, "part", {}, max_vertices);
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return "";
}

double area(const Mesh& m) {
    double total = 0.0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        total += 0.5 * glm::length(glm::cross(m.positions[m.indices[t + 1]] - m.positions[m.indices[t]], m.positions[m.indices[t + 2]] - m.positions[m.indices[t]]));
    }
    return total;
}

bool has_warning(const io::ImportResult& r, const std::string& part) {
    for (const std::string& w : r.warnings) {
        if (w.find(part) != std::string::npos) return true;
    }
    return false;
}

// A binary PLY of the unit square in the XY plane, z = 0.5, with its face written before its
// vertices, the coordinates out of order (y a short), and a "confidence" before the corner list.
Bytes binary_square(bool big_endian, const char* line_end = "\n") {
    const std::string e = line_end;
    std::string header = "ply" + e + "format " + (big_endian ? "binary_big_endian" : "binary_little_endian") + " 1.0" + e +
                         "comment written by a test" + e + "element face 1" + e + "property uint16 confidence" + e +
                         "property list uint8 int32 vertex_indices" + e + "element vertex 4" + e + "property float64 x" + e +
                         "property int16 y" + e + "property float32 z" + e + "end_header" + e;
    Bytes out = bytes(header);
    const auto put = [&](const void* data, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < n; ++i) out.push_back(b[big_endian ? n - 1 - i : i]);
    };
    const std::uint16_t confidence = 10;  // 0x000a: the data begins with a line feed in little-endian files
    put(&confidence, 2);
    const std::uint8_t corners = 4;
    put(&corners, 1);
    for (const std::int32_t i : {0, 1, 2, 3}) put(&i, 4);
    const double xs[] = {0, 1, 1, 0};
    const std::int16_t ys[] = {0, 0, 1, 1};
    for (int v = 0; v < 4; ++v) {
        const float z = 0.5f;
        put(&xs[v], 8);
        put(&ys[v], 2);
        put(&z, 4);
    }
    return out;
}

void test_ascii_and_binary() {
    const io::ImportResult ascii = read(
        "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n0 -0 .5\n+1 0 5e-1\n1.0 +1 0.50\n0 1 000.5\n4 0 1 2 3\n");
    CHECK(ascii.objects.size() == 1);
    const Mesh& a = *ascii.objects[0].mesh;
    CHECK(a.triangle_count() == 2);
    CHECK(std::abs(area(a) - 1.0) < 1e-6);
    CHECK(ascii.objects[0].name == "part");
    // Z up and in meters, origin in the middle.
    CHECK(glm::length(ascii.objects[0].transform.translation - glm::vec3(0.5f, 0.5f, 0.5f)) < 1e-6f);
    for (const glm::vec3& n : a.normals) CHECK(n.z > 0.99f);

    for (const bool big : {false, true}) {
        for (const char* end : {"\n", "\r\n"}) {
            const Bytes file = binary_square(big, end);
            const io::ImportResult r = io::import_ply(file, "part", {});
            CHECK(r.objects.size() == 1);
            CHECK(r.objects[0].mesh->triangle_count() == 2);
            CHECK(std::abs(area(*r.objects[0].mesh) - 1.0) < 1e-6);
            CHECK(glm::length(r.objects[0].transform.translation - glm::vec3(0.5f, 0.5f, 0.5f)) < 1e-6f);
        }
    }
}

void test_strips_and_extras() {
    // Two strips: 0 1 3 2 4 (three triangles, every second one turned) and 0 1 5.
    const io::ImportResult r = read(
        "ply\nformat ascii 1.0\nelement vertex 6\nproperty float x\nproperty float y\nproperty float z\nproperty double other\n"
        "element metadata 2\nproperty list uchar char note\nproperty float weight\n"
        "element tristrips 1\nproperty list int int vertex_indices\nend_header\n"
        "1 0 1 7\n1 0 -1 7\n-1 0 -1 7\n-1 0 1 7\n-3 0 -1 7\n-3 0 1 7\n3 65 66 67 0.5\n0 1\n9 0 1 3 2 4 -1 0 1 5 -1\n");
    const Mesh& m = *r.objects[0].mesh;
    CHECK(m.triangle_count() == 4);
    CHECK(std::abs(area(m) - 10.0) < 1e-5);
    // All facing one way.
    int forward = 0;
    for (std::size_t t = 0; t < m.indices.size(); t += 3) {
        const glm::vec3 n = glm::cross(m.positions[m.indices[t + 1]] - m.positions[m.indices[t]], m.positions[m.indices[t + 2]] - m.positions[m.indices[t]]);
        forward += n.y > 0.0f ? 1 : -1;
    }
    CHECK(forward == 4 || forward == -4);

    // Edges alone are no surface; neither are points.
    const std::string wire = refusal(bytes("ply\nformat ascii 1.0\nelement vertex 2\nproperty float x\nproperty float y\nproperty float z\n"
                                           "element face 0\nproperty list uchar int vertex_indices\nelement edge 1\nproperty int vertex1\n"
                                           "property int vertex2\nend_header\n0 0 0\n1 0 0\n0 1\n"));
    CHECK(wire.find("only edges") != std::string::npos);
    const std::string points = refusal(bytes("ply\nformat ascii 1.0\nelement vertex 2\nproperty float x\nproperty float y\nproperty float z\n"
                                             "end_header\n0 0 0\n1 0 0\n"));
    CHECK(points.find("only points") != std::string::npos);
    // Blender refuses vertices without all three coordinates too.
    const std::string flat = refusal(bytes("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float z\n"
                                           "element face 1\nproperty list uchar int vertex_indices\nend_header\n0 0\n1 0\n0 1\n3 0 1 2\n"));
    CHECK(flat.find("x, y or z") != std::string::npos);
}

void test_colors_uvs_normals() {
    // Vertex colors, one per face here: the faces get a palette picture.
    const io::ImportResult colored = read(
        "ply\nformat ascii 1.0\nelement vertex 6\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\n"
        "property uchar green\nproperty uchar blue\nproperty uchar alpha\nelement face 2\nproperty list uchar int vertex_indices\nend_header\n"
        "0 0 0 255 0 0 255\n1 0 0 255 0 0 255\n0 1 0 255 0 0 255\n2 0 0 0 0 255 255\n3 0 0 0 0 255 255\n2 1 0 0 0 255 255\n3 0 1 2\n3 3 4 5\n");
    const io::ImportedObject& c = colored.objects[0];
    CHECK(c.material.image != nullptr);
    CHECK(c.mesh->uvs.size() == c.mesh->positions.size());
    if (c.material.image) {
        // Red at the first triangle's palette cell, blue at the second's.
        const Image& img = *c.material.image;
        const auto pixel = [&](const glm::vec2& uv) {
            const int x = static_cast<int>(uv.x * static_cast<float>(img.width)), y = static_cast<int>(uv.y * static_cast<float>(img.height));
            const std::uint8_t* p = &img.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(img.width) + static_cast<std::size_t>(x)) * 4];
            return glm::ivec3(p[0], p[1], p[2]);
        };
        const Mesh& m = *c.mesh;
        bool red = false, blue = false;
        for (std::size_t t = 0; t < m.indices.size(); t += 3) {
            const glm::ivec3 px = pixel(m.uvs[m.indices[t]]);
            red = red || px == glm::ivec3(255, 0, 0);
            blue = blue || px == glm::ivec3(0, 0, 255);
        }
        CHECK(red && blue);
    }
    // Colors without all of red, green and blue are left out, as Blender leaves them.
    const io::ImportResult partial = read(
        "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0 9\n1 0 0 9\n0 1 0 9\n3 0 1 2\n");
    CHECK(partial.objects[0].material.image == nullptr);
    CHECK(has_warning(partial, "red, green and blue"));
    // Face colors (Blender drops them; they color the face here), with texture coordinates per face corner passed over.
    const io::ImportResult faces = read(
        "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\nelement face 1\n"
        "property list uchar int vertex_indices\nproperty list uchar float texcoord\nproperty uchar red\nproperty uchar green\n"
        "property uchar blue\nproperty uchar alpha\nend_header\n1 0 1\n1 0 -1\n-1 0 -1\n-1 0 1\n4 0 1 2 3 4 0.2 0.3 0.4 0.5 255 128 64 255\n");
    CHECK(faces.objects[0].mesh->triangle_count() == 2);
    CHECK(faces.objects[0].material.image != nullptr);
    CHECK(has_warning(faces, "per face corner"));

    // The file's normals are kept; texture coordinates turn to glTF's way up; the picture comes along.
    const std::uint8_t rgb[] = {10, 200, 30, 10, 200, 30, 10, 200, 30, 10, 200, 30};
    const Bytes png = io::encode_png_rgb(2, 2, rgb);
    std::string asked;
    const io::ImportResult textured = read(
        "ply\nformat ascii 1.0\ncomment TextureFile skin.png\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
        "property float nx\nproperty float ny\nproperty float nz\nproperty float s\nproperty float t\n"
        "element face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0 0 0 2 0 0.25\n1 0 0 0 0 2 1 0.25\n0 1 0 1 0 0 0 1\n3 0 1 2\n",
        [&](const std::string& name) {
            asked = name;
            return png;
        });
    const io::ImportedObject& t = textured.objects[0];
    CHECK(asked == "skin.png");
    CHECK(t.material.image != nullptr);
    CHECK(t.material.image_mapping == ImageMapping::UV);
    CHECK(t.mesh->normals.size() == 3);
    if (t.mesh->normals.size() == 3) {
        CHECK(glm::length(t.mesh->normals[0] - glm::vec3(0, 0, 1)) < 1e-6f);
        CHECK(glm::length(t.mesh->normals[2] - glm::vec3(1, 0, 0)) < 1e-6f);
    }
    CHECK(t.mesh->uvs.size() == 3);
    if (t.mesh->uvs.size() == 3) {
        CHECK(std::abs(t.mesh->uvs[0].y - 0.75f) < 1e-6f);
        CHECK(std::abs(t.mesh->uvs[2].y) < 1e-6f);
    }
}

void test_untrusted() {
    const std::string head = "ply\nformat binary_little_endian 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                             "element face 1\nproperty list uchar int vertex_indices\nend_header\n";
    Bytes good = bytes(head);
    for (const float f : {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}) {
        std::uint8_t b[4];
        std::memcpy(b, &f, 4);
        good.insert(good.end(), b, b + 4);
    }
    good.push_back(3);
    for (const std::int32_t i : {0, 1, 2}) {
        std::uint8_t b[4];
        std::memcpy(b, &i, 4);
        good.insert(good.end(), b, b + 4);
    }
    CHECK(refusal(good).empty());
    // Every cut short is refused, not read past.
    for (std::size_t n = head.size(); n < good.size(); ++n) {
        CHECK(!refusal(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n))).empty());
    }
    // A list that claims more than the file holds.
    Bytes long_list = good;
    long_list[head.size() + 36] = 255;
    CHECK(refusal(long_list).find("ends before") != std::string::npos);
    // Counts far beyond the file or the limit.
    CHECK(refusal(bytes("ply\nformat binary_little_endian 1.0\nelement vertex 4000000000\nproperty float x\nproperty float y\n"
                        "property float z\nend_header\n")).find("ends before") != std::string::npos);
    CHECK(refusal(bytes("ply\nformat binary_little_endian 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                        "element face 99999999999\nproperty list uchar int vertex_indices\nend_header\n")) != "");
    CHECK(refusal(bytes("ply\nformat ascii 1.0\nelement nothing 99999999999999\nelement vertex 1\nproperty float x\n"
                        "property float y\nproperty float z\nend_header\n0 0 0\n")).find("only points") != std::string::npos);
    CHECK(refusal(bytes("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nend_header\n0 0 0\n1 0 0\n0 1 0\n"), 2)
              .find("limit") != std::string::npos);
    // Not PLY, or a header that makes no sense.
    CHECK(refusal(bytes("solid x\n")).find("not a PLY") != std::string::npos);
    CHECK(refusal(bytes("ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\n")).find("end_header") != std::string::npos);
    CHECK(refusal(bytes("ply\nformat ascii 1.0\nproperty float x\nend_header\n")).find("before any element") != std::string::npos);
    CHECK(refusal(bytes("ply\nformat ascii 1.0\nelement vertex 1\nproperty quaternion x\nend_header\n")).find("unknown type") != std::string::npos);
    CHECK(refusal(bytes("ply\nformat ebcdic 1.0\nend_header\n")).find("unknown format") != std::string::npos);
    // A face naming a vertex the file lacks is skipped; the rest comes in.
    const io::ImportResult r = read(
        "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
        "element face 2\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n1 0 0\n0 1 0\n3 0 1 7\n3 0 1 2\n");
    CHECK(r.objects[0].mesh->triangle_count() == 1);
    CHECK(has_warning(r, "does not have"));
    CHECK(r.objects[0].mesh->validate().empty());
}

void test_import_mesh() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p60";
    std::filesystem::create_directories(dir);
    const std::filesystem::path path = dir / "Tile.ply";
    std::ofstream(path, std::ios::binary)
        << "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\n"
           "element face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n2 0 0\n2 3 0\n0 3 0\n4 0 1 2 3\n";
    CommandProcessor p;
    const CommandResult r = p.execute("import_mesh", {{"path", path.string()}, {"location", {0, 0, 1}}});
    CHECK(r.ok);
    if (!r.ok) std::printf("    import_mesh %s\n", r.data.dump().c_str());
    const Object* tile = p.scene().find_by_name("Tile");
    CHECK(tile != nullptr);
    if (tile) {
        // Meters unless told otherwise.
        const Bounds b = p.scene().world_bounds(*tile);
        CHECK(glm::length(b.size() - glm::vec3(2, 3, 0)) < 1e-5f);
        CHECK(glm::length(b.center() - glm::vec3(1, 1.5f, 1)) < 1e-5f);
    }
    const CommandResult scaled = p.execute("import_mesh", {{"path", path.string()}, {"scale", 0.01}});
    CHECK(scaled.ok && std::abs(scaled.data["size"][1].get<double>() - 0.03) < 1e-6);
}

}  // namespace

void run_phase60_tests() {
    test_ascii_and_binary();
    test_strips_and_extras();
    test_colors_uvs_normals();
    test_untrusted();
    test_import_mesh();
}
