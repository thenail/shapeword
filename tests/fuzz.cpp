#include "fuzz.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/io/zip.hpp"
#include "shapeword/mcp/server.hpp"
#include "shapeword/ops/modifiers.hpp"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <stb_image_write.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

namespace fuzz {
namespace {

// ---- randomness: SplitMix64, one stream per iteration ----

struct Random {
    std::uint64_t state;
    explicit Random(std::uint64_t seed) : state(seed) {}
    std::uint64_t next() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    std::size_t below(std::size_t n) { return n == 0 ? 0 : static_cast<std::size_t>(next() % n); }
    bool chance(double p) { return static_cast<double>(next() >> 11) * 0x1.0p-53 < p; }
    template <typename T>
    const T& pick(const std::vector<T>& items) { return items[below(items.size())]; }
};

std::uint64_t iteration_seed(std::uint64_t seed, std::size_t iteration) {
    return Random(seed * 0x2545F4914F6CDD1Dull + iteration).next();
}

// ---- seeds: valid inputs with as many features as possible ----

void write_file(const std::filesystem::path& path, const Bytes& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

Bytes small_rgba(int w, int h) {
    Bytes rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    for (std::size_t i = 0; i < rgba.size(); ++i) rgba[i] = static_cast<std::uint8_t>((i * 37) ^ (i >> 3));
    return rgba;
}

Bytes png_seed() {
    const Bytes rgba = small_rgba(12, 8);
    return shapeword::io::encode_png_rgba(12, 8, rgba.data());
}

void append_bytes(void* context, void* data, int size) {
    auto* out = static_cast<Bytes*>(context);
    out->insert(out->end(), static_cast<std::uint8_t*>(data), static_cast<std::uint8_t*>(data) + size);
}

Bytes jpeg_seed() {
    const Bytes rgba = small_rgba(16, 16);
    Bytes out;
    stbi_write_jpg_to_func(append_bytes, &out, 16, 16, 4, rgba.data(), 80);
    return out;
}

Bytes hdr_seed() {
    // Wide enough that the writer uses run-length rows.
    std::vector<float> rgb(64 * 32 * 3);
    for (std::size_t i = 0; i < rgb.size(); ++i) rgb[i] = static_cast<float>(i % 97) * 0.37f;
    rgb[(5 * 64 + 9) * 3] = 5000.0f;
    Bytes out;
    stbi_write_hdr_to_func(append_bytes, &out, 64, 32, 3, rgb.data());
    return out;
}

// A scene using most features, built through the commands as an agent would.
std::unique_ptr<shapeword::CommandProcessor> rich_scene(const std::filesystem::path& work) {
    write_file(work / "seed.png", png_seed());
    write_file(work / "seed.hdr", hdr_seed());
    auto p = std::make_unique<shapeword::CommandProcessor>();
    p->set_export_directory(work);
    const json calls = json::parse(R"([
        ["create_primitive", {"shape": "box", "name": "Table", "dimensions": [2, 1, 0.1], "location": [0, 0, 1], "bevel": 0.02, "color": "#a06030", "pattern": "wood"}],
        ["create_primitive", {"shape": "uv_sphere", "name": "Ball", "radius": 0.3, "location": [0.3, 0, 1.4], "metallic": 1, "roughness": 0.1}],
        ["create_primitive", {"shape": "cylinder", "name": "Can", "radius": 0.2, "depth": 0.5, "location": [-0.5, 0, 1.3]}],
        ["set_material", {"names": ["Can"], "image": "seed.png", "image_mapping": "uv"}],
        ["add_modifier", {"name": "Can", "type": "uv_project", "projection": "cylinder"}],
        ["set_material", {"names": ["Can"], "normal_map": "seed.png", "normal_strength": 0.5, "roughness_map": "seed.png", "metallic_map": "seed.png", "occlusion_map": "seed.png", "emission_map": "seed.png"}],
        ["create_primitive", {"shape": "torus", "name": "Ring", "location": [0, 0.4, 1.2], "emission": "#ff8000", "emission_strength": 4}],
        ["create_primitive", {"shape": "cube", "name": "Glass", "size": 0.3, "location": [0.6, 0.3, 1.2], "transmission": 1, "ior": 1.5}],
        ["edit_faces", {"name": "Glass", "facing": "up", "inset": 0.03, "extrude": -0.05}],
        ["set_material", {"names": ["Glass"], "normal_map": "seed.png", "image_mapping": "tile", "image_scale": 0.2}],
        ["add_modifier", {"name": "Table", "type": "bevel", "width": 0.01}],
        ["add_modifier", {"name": "Ball", "type": "displace", "strength": 0.02}],
        ["add_modifier", {"name": "Ring", "type": "twist", "angle": 30}],
        ["add_modifier", {"name": "Table", "type": "boolean", "operation": "difference", "object": "Can"}],
        ["set_parent", {"names": ["Ball", "Can"], "parent": "Table"}],
        ["set_collection", {"names": ["Table"], "collection": "Furniture"}],
        ["create_text", {"text": "Hi", "name": "Sign", "size": 0.2, "location": [0, -0.6, 1.1]}],
        ["set_material", {"names": ["Sign"], "alpha_mode": "mask", "alpha_cutoff": 0.3, "opacity": 0.8}],
        ["set_material", {"names": ["Ring"], "opacity": 0.5}],
        ["create_loft", {"name": "Hull", "sections": [{"at": [0, 0, 0], "size": [0, 0]}, {"at": [0, 1, 0], "size": [1, 0.5], "round": 0.4}, {"at": [0, 2, 0.1], "points": [[0.4, 0], [0, 0.3], [-0.4, 0], [0, -0.2]]}], "sides": 12}],
        ["create_terrain", {"name": "Hill", "size": [8, 6], "height": 1, "detail": 12, "style": "island", "peaks": [{"at": [1, 1], "radius": 2, "height": 1}], "flats": [{"at": [0, 0], "radius": 1}]}],
        ["create_tube", {"name": "Pipe", "points": [[0, 0, 0], [1, 0, 0.5], [1, 1, 1]], "radius": 0.05}],
        ["create_bones", {"bones": [{"name": "Root", "head": [0, 0, 0], "tail": [1, 0, 0.5]}, {"name": "Tip", "head": [1, 0, 0.5], "tail": [1, 1, 1], "parent": "Root"}]}],
        ["bind_skin", {"names": ["Pipe"]}],
        ["pose_bones", {"time": 1, "pose": {"Tip": [30, 0, 0]}, "reach": {"bone": "Tip", "target": [0.5, 0.5, 1], "chain": 2}}],
        ["create_shape_key", {"name": "Pipe", "key": "Bulge", "pull": {"at": [1, 0, 0.5], "radius": 0.3, "by": [0, 0, 0.1]}}],
        ["create_shape_key", {"name": "Ball", "key": "Rough", "from_modifiers": ["Displace"]}],
        ["set_shape_key", {"name": "Pipe", "values": {"Bulge": 0}, "time": 0}],
        ["set_shape_key", {"name": "Pipe", "values": {"Bulge": 1}, "time": 1, "interpolation": "linear"}],
        ["create_light", {"name": "Lamp", "type": "spot", "location": [2, -2, 3], "look_at": "Table", "power": 800}],
        ["create_camera", {"name": "Cam", "location": [3, -4, 2.5], "look_at": "Table", "fstop": 2.8, "focus_on": "Ball"}],
        ["set_keyframe", {"name": "Ring", "time": 0, "location": [0, 0.4, 1.2]}],
        ["set_keyframe", {"name": "Ring", "time": 1, "location": [0, 0.4, 2.0], "rotation": [0, 0, 90], "interpolation": "linear"}],
        ["create_clip", {"name": "Rise", "names": ["Ring"]}],
        ["play_clip", {"clip": "Rise", "repeat": 2.5}],
        ["play_clip", {"clip": "Rise", "speed": 2, "blend": 0.2}],
        ["follow_path", {"name": "Lamp", "points": [[2, -2, 3], [0, -3, 3], [-2, -2, 3]], "end": 2, "facing": "-z"}],
        ["track_object", {"names": ["Cam"], "target": "Ring"}],
        ["set_environment", {"look": "evening", "bloom": 0.4, "sky": "dusk"}],
        ["set_environment", {"image": "seed.hdr", "sky_rotation": 45, "fog": 0.05, "fog_height": 2, "fog_anisotropy": 0.3}],
        ["create_primitive", {"shape": "uv_sphere", "name": "Cloud", "radius": 0.5, "location": [0, 0, 3]}],
        ["set_material", {"names": ["Cloud"], "volume_density": 3, "volume_noise": 1, "volume_anisotropy": 0.5, "emission": "#ff8000"}],
        ["create_primitive", {"shape": "plane", "name": "Ground", "size": 6}],
        ["create_primitive", {"shape": "cone", "name": "Tree", "radius": 0.2, "depth": 0.6, "location": [0, 0, 5]}],
        ["scatter_objects", {"source": "Tree", "target": "Ground", "count": 6, "uncovered_only": false}]
    ])");
    for (const json& call : calls) {
        const shapeword::CommandResult r = p->execute(call[0].get<std::string>(), call[1]);
        if (!r.ok) throw std::logic_error("fuzz seed command " + call[0].dump() + " failed: " + r.data.dump());
    }
    shapeword::ops::evaluate_modifiers(p->scene());
    return p;
}

struct Seeds {
    Bytes glb, gltf_json, gltf_bin, scene, png, jpeg, hdr, obj, mtl, stl, stl_ascii, ply_ascii, ply_binary, three_mf, three_mf_model, three_mf_part;
};

const Seeds& seeds(const std::filesystem::path& work) {
    static std::map<std::filesystem::path, Seeds> made;
    auto it = made.find(work);
    if (it != made.end()) return it->second;
    Seeds s;
    const auto p = rich_scene(work);
    s.glb = shapeword::io::export_glb(p->scene());
    s.scene = shapeword::io::save_scene(p->scene(), "fuzz");
    s.png = png_seed();
    s.jpeg = jpeg_seed();
    s.hdr = hdr_seed();
    // A .gltf: the GLB's JSON with its binary chunk as an external buffer.
    const std::uint32_t json_length = s.glb[12] | s.glb[13] << 8 | s.glb[14] << 16 | static_cast<std::uint32_t>(s.glb[15]) << 24;
    json document = json::parse(s.glb.begin() + 20, s.glb.begin() + 20 + json_length);
    document["buffers"][0]["uri"] = "data.bin";
    const std::string text = document.dump();
    s.gltf_json.assign(text.begin(), text.end());
    s.gltf_bin.assign(s.glb.begin() + 20 + json_length + 8, s.glb.end());
    const shapeword::io::ObjFiles obj = shapeword::io::export_obj(p->scene(), {}, 1.0f, "fuzz");
    s.obj.assign(obj.obj.begin(), obj.obj.end());
    s.mtl.assign(obj.mtl.begin(), obj.mtl.end());
    s.stl = shapeword::io::export_stl(p->scene(), {}, 1000.0f);
    const std::string ascii =
        "solid part\n facet normal 0 0 1\n  outer loop\n   vertex 0 0 0\n   vertex 10 0 0\n   vertex 0 10 0\n  endloop\n endfacet\n"
        " facet normal 0 0 1\n  outer loop\n   vertex 10 0 0\n   vertex 10 10 0\n   vertex 0 10 0\n  endloop\n endfacet\nendsolid part\n";
    s.stl_ascii.assign(ascii.begin(), ascii.end());
    const std::string ply =
        "ply\nformat ascii 1.0\ncomment TextureFile fuzz.png\nelement vertex 5\nproperty float x\nproperty float y\n"
        "property float z\nproperty float nx\nproperty float ny\nproperty float nz\nproperty float s\nproperty float t\n"
        "property uchar red\nproperty uchar green\nproperty uchar blue\nelement face 2\nproperty list uchar int vertex_indices\n"
        "property uchar red\nproperty uchar green\nproperty uchar blue\nelement tristrips 1\nproperty list int int vertex_indices\n"
        "element edge 1\nproperty int vertex1\nproperty int vertex2\nend_header\n"
        "0 0 0 0 0 1 0 0 255 0 0\n1 0 0 0 0 1 1 0 0 255 0\n1 1 0 0 0 1 1 1 0 0 255\n0 1 0 0 0 1 0 1 255 255 0\n2 2 0 0 0 1 1 1 9 9 9\n"
        "4 0 1 2 3 200 100 50\n3 1 4 2 10 20 30\n5 0 1 2 -1 4\n0 1\n";
    s.ply_ascii.assign(ply.begin(), ply.end());
    // 3MF: a whole package as written, and model files by hand with what readers must follow:
    // colors per triangle, components with transforms, a part in its own file (production extension).
    s.three_mf = shapeword::io::export_3mf(p->scene(), {}, "mm");
    const std::string model =
        "<?xml version=\"1.0\"?>\n<model unit=\"millimeter\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" "
        "xmlns:p=\"http://schemas.microsoft.com/3dmanufacturing/production/2015/06\">\n<resources>\n"
        "<basematerials id=\"5\"> <base name=\"A &amp; B\" displaycolor=\"#808080\" /> <base displaycolor=\"#FF0000FF\" /> </basematerials>\n"
        "<m:colorgroup id=\"6\"> <m:color color=\"#00FF00\" /> </m:colorgroup>\n"
        "<object id=\"1\" type=\"model\" name=\"Tetra\" pid=\"5\" pindex=\"0\"> <mesh> <vertices>\n"
        "<vertex x=\"0\" y=\"0\" z=\"0\" /> <vertex x=\"10\" y=\"0\" z=\"0\" /> <vertex x=\"0\" y=\"10\" z=\"0\" /> <vertex x=\"0\" y=\"0\" z=\"10\" />\n"
        "</vertices> <triangles>\n<triangle v1=\"0\" v2=\"2\" v3=\"1\" /> <triangle v1=\"0\" v2=\"1\" v3=\"3\" pid=\"5\" p1=\"1\" paint_color=\"1C080043\" />\n"
        "<triangle v1=\"1\" v2=\"2\" v3=\"3\" pid=\"6\" p1=\"0\" /> <triangle v1=\"0\" v2=\"3\" v3=\"2\" />\n</triangles> </mesh> </object>\n"
        "<object id=\"2\" name=\"Pair\"> <components> <component objectid=\"1\" /> "
        "<component objectid=\"1\" transform=\"0 1 0 -1 0 0 0 0 1 100 0 0\" /> "
        "<component objectid=\"1\" p:path=\"/3D/Objects/part.model\" transform=\"-1 0 0 0 1 0 0 0 1 -50 0 0\" /> </components> </object>\n"
        "</resources>\n<build> <item objectid=\"2\" /> <item objectid=\"1\" transform=\"1 0 0 0 1 0 0 0 1 0 0 20\" /> </build>\n</model>\n";
    s.three_mf_model.assign(model.begin(), model.end());
    const std::string part =
        "<model unit=\"millimeter\"> <resources> <object id=\"1\"> <mesh> <vertices> <vertex x=\"0\" y=\"0\" z=\"0\" /> "
        "<vertex x=\"5\" y=\"0\" z=\"0\" /> <vertex x=\"0\" y=\"5\" z=\"0\" /> </vertices> <triangles> "
        "<triangle v1=\"0\" v2=\"1\" v3=\"2\" /> </triangles> </mesh> </object> </resources> <build /> </model>\n";
    s.three_mf_part.assign(part.begin(), part.end());
    // The same kind of file in binary: four corners, a quad and a triangle.
    const std::string binary_header =
        "ply\r\nformat binary_little_endian 1.0\r\nelement face 2\r\nproperty ushort confidence\r\n"
        "property list uchar uint vertex_indices\r\nelement vertex 4\r\nproperty double x\r\nproperty short z\r\n"
        "property float y\r\nend_header\r\n";
    s.ply_binary.assign(binary_header.begin(), binary_header.end());
    const auto put = [&](const void* data, std::size_t n) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        s.ply_binary.insert(s.ply_binary.end(), bytes, bytes + n);
    };
    for (const std::vector<std::uint32_t>& face : {std::vector<std::uint32_t>{0, 1, 2, 3}, std::vector<std::uint32_t>{0, 2, 1}}) {
        const std::uint16_t confidence = 7;
        const auto corners = static_cast<std::uint8_t>(face.size());
        put(&confidence, 2);
        put(&corners, 1);
        put(face.data(), face.size() * 4);
    }
    for (int v = 0; v < 4; ++v) {
        const double x = v % 2;
        const std::int16_t z = static_cast<std::int16_t>(v);
        const float y = static_cast<float>(v / 2);
        put(&x, 8);
        put(&z, 2);
        put(&y, 4);
    }
    return made.emplace(work, std::move(s)).first->second;
}

// ---- mutations ----

void mutate_bytes(Bytes& b, Random& r) {
    static const std::vector<std::uint32_t> interesting = {0, 1, 2, 3, 4, 7, 8, 16, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF,
                                                           0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFFFEu};
    const std::size_t ops = 1 + r.below(r.chance(0.2) ? 32 : 4);
    for (std::size_t k = 0; k < ops; ++k) {
        if (b.empty()) {
            b.push_back(static_cast<std::uint8_t>(r.next()));
            continue;
        }
        const std::size_t at = r.below(b.size());
        switch (r.below(9)) {
            case 0: b[at] ^= static_cast<std::uint8_t>(1u << r.below(8)); break;
            case 1: b[at] = static_cast<std::uint8_t>(r.pick(interesting)); break;
            case 2: b[at] = static_cast<std::uint8_t>(r.next()); break;
            case 3: {  // a little-endian 32-bit field: lengths, counts and offsets live in these
                const std::uint32_t v = r.chance(0.5) ? r.pick(interesting) : static_cast<std::uint32_t>(b.size() + r.below(9) - 4);
                for (std::size_t i = 0; i < 4 && at + i < b.size(); ++i) b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
                break;
            }
            case 4: b.resize(at); break;  // cut off
            case 5: b.erase(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(std::min(b.size(), at + 1 + r.below(64)))); break;
            case 6: {
                Bytes extra(1 + r.below(64));
                for (std::uint8_t& x : extra) x = static_cast<std::uint8_t>(r.next());
                b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), extra.begin(), extra.end());
                break;
            }
            case 7: {  // repeat a stretch
                const std::size_t length = std::min(b.size() - at, 1 + r.below(256));
                const Bytes copy(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + length));
                b.insert(b.begin() + static_cast<std::ptrdiff_t>(r.below(b.size())), copy.begin(), copy.end());
                break;
            }
            default: std::fill(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(std::min(b.size(), at + 1 + r.below(16))), static_cast<std::uint8_t>(r.chance(0.5) ? 0 : 0xFF)); break;
        }
    }
}

json random_value(Random& r, int depth) {
    static const std::vector<double> numbers = {0.0, -0.0, 1.0, -1.0, 0.5, 2.0, 3.0, 4.0, 7.0, 255.0, 256.0, 65535.0, 65536.0,
                                                2147483647.0, 2147483648.0, 4294967295.0, 4294967296.0, -2147483648.0,
                                                9007199254740993.0, 1e30, -1e30, 1e308, -1e308, 1e-30, 5e-324};
    switch (r.below(depth > 2 ? 6 : 8)) {
        case 0: return r.pick(numbers);
        case 1: return static_cast<std::int64_t>(r.next() % 2000) - 1000;
        case 2: return static_cast<std::uint64_t>(r.next());
        case 3: return r.pick(std::vector<std::string>{"", "x", "SCALAR", "VEC3", "../../x", "data:,", "data:application/octet-stream;base64,AAAA", std::string(300, 'a')});
        case 4: return r.chance(0.5);
        case 5: return nullptr;
        case 6: {
            json a = json::array();
            for (std::size_t i = r.below(5); i-- > 0;) a.push_back(random_value(r, depth + 1));
            return a;
        }
        default: {
            json o = json::object();
            for (std::size_t i = r.below(4); i-- > 0;) o[r.pick(std::vector<std::string>{"a", "count", "mesh", "type", "x"})] = random_value(r, depth + 1);
            return o;
        }
    }
}

// Changes one value somewhere in the document: replaced, removed, emptied or duplicated.
void mutate_json(json& document, Random& r) {
    json* node = &document;
    for (int depth = 0; depth < 12; ++depth) {
        if (!(node->is_object() || node->is_array()) || node->empty() || r.chance(0.15)) break;
        auto it = node->begin();
        std::advance(it, static_cast<std::ptrdiff_t>(r.below(node->size())));
        json* child = &*it;
        if (!(child->is_object() || child->is_array()) || child->empty()) {
            // At a leaf: change it here, in its container.
            switch (r.below(5)) {
                case 0:
                    if (node->is_object()) node->erase(it.key());
                    else node->erase(static_cast<std::size_t>(std::distance(node->begin(), it)));
                    return;
                case 1:
                    if (child->is_number()) {
                        *child = child->get<double>() * r.pick(std::vector<double>{-1.0, 2.0, 1e9, 0.0, 0.5}) + static_cast<double>(r.below(3)) - 1.0;
                        return;
                    }
                    [[fallthrough]];
                default: *child = random_value(r, depth); return;
            }
        }
        node = child;
    }
    if (node->is_array()) {
        if (!node->empty() && r.chance(0.5)) {
            node->push_back((*node)[r.below(node->size())]);  // a duplicate
        } else {
            node->clear();
        }
    } else {
        *node = random_value(r, 0);
    }
}

Bytes glb_pack(const json& document, const Bytes& binary) {
    std::string text = document.dump(-1, ' ', false, json::error_handler_t::replace);
    while (text.size() % 4 != 0) text.push_back(' ');
    Bytes bin = binary;
    while (bin.size() % 4 != 0) bin.push_back(0);
    Bytes out;
    const auto u32 = [&out](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    };
    out.insert(out.end(), {'g', 'l', 'T', 'F'});
    u32(2);
    u32(static_cast<std::uint32_t>(12 + 8 + text.size() + (bin.empty() ? 0 : 8 + bin.size())));
    u32(static_cast<std::uint32_t>(text.size()));
    u32(0x4E4F534A);  // JSON
    out.insert(out.end(), text.begin(), text.end());
    if (!bin.empty()) {
        u32(static_cast<std::uint32_t>(bin.size()));
        u32(0x004E4942);  // BIN
        out.insert(out.end(), bin.begin(), bin.end());
    }
    return out;
}

Bytes scene_pack(const Bytes& original, const json& document, const Bytes& binary) {
    const std::string text = document.dump(-1, ' ', false, json::error_handler_t::replace);
    Bytes out(original.begin(), original.begin() + 8);  // magic and version
    const auto u64 = [&out](std::uint64_t v) {
        for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    };
    u64(text.size());
    out.insert(out.end(), text.begin(), text.end());
    u64(binary.size());
    out.insert(out.end(), binary.begin(), binary.end());
    return out;
}

Bytes mutate_glb(const Bytes& seed, Random& r) {
    if (r.chance(0.3)) {
        Bytes b = seed;
        mutate_bytes(b, r);
        return b;
    }
    const std::uint32_t json_length = seed[12] | seed[13] << 8 | seed[14] << 16 | static_cast<std::uint32_t>(seed[15]) << 24;
    json document = json::parse(seed.begin() + 20, seed.begin() + 20 + json_length);
    Bytes binary(seed.begin() + 20 + json_length + 8, seed.end());
    for (std::size_t k = 1 + r.below(4); k-- > 0;) mutate_json(document, r);
    if (r.chance(0.3)) mutate_bytes(binary, r);
    Bytes out = glb_pack(document, binary);
    if (r.chance(0.1)) mutate_bytes(out, r);
    return out;
}

Bytes mutate_scene(const Bytes& seed, Random& r) {
    if (r.chance(0.3)) {
        Bytes b = seed;
        mutate_bytes(b, r);
        return b;
    }
    std::uint64_t json_length = 0;
    for (int i = 0; i < 8; ++i) json_length |= static_cast<std::uint64_t>(seed[8 + static_cast<std::size_t>(i)]) << (8 * i);
    const auto json_end = seed.begin() + 16 + static_cast<std::ptrdiff_t>(json_length);
    json document = json::parse(seed.begin() + 16, json_end);
    Bytes binary(json_end + 8, seed.end());
    for (std::size_t k = 1 + r.below(4); k-- > 0;) mutate_json(document, r);
    if (r.chance(0.3)) mutate_bytes(binary, r);
    Bytes out = scene_pack(seed, document, binary);
    if (r.chance(0.1)) mutate_bytes(out, r);
    return out;
}

Bytes mutate_text_json(const Bytes& seed, Random& r) {
    if (r.chance(0.3)) {
        Bytes b = seed;
        mutate_bytes(b, r);
        return b;
    }
    json document = json::parse(seed.begin(), seed.end());
    for (std::size_t k = 1 + r.below(4); k-- > 0;) mutate_json(document, r);
    const std::string text = document.dump(-1, ' ', false, json::error_handler_t::replace);
    return Bytes(text.begin(), text.end());
}

// ---- tool arguments from the tools' own schemas ----

// Keys whose large values make a call slow rather than wrong: kept small.
bool heavy(const std::string& key) {
    static const std::vector<std::string> keys = {"width", "height", "samples", "count", "levels", "segments", "rings", "frame_start",
                                                  "frame_end", "max_seconds", "resolution", "bevel_segments", "size", "radius",
                                                  "dimensions", "depth", "major_radius", "minor_radius", "copies", "time", "fps"};
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

// The largest value a heavy key gets. Subdivision levels multiply faces by 4 each, so 5 levels on
// a torus make 600,000 faces: valid, and refused nowhere, but it turns a 1 ms call into seconds.
double heavy_limit(const std::string& key) {
    if (key == "width" || key == "height") return 40.0;
    if (key == "samples") return 2.0;
    if (key == "levels") return 2.0;
    return 6.0;
}

json from_schema(const json& schema, const std::string& key, Random& r, const std::vector<std::string>& names, int depth);

json number_for(const json& schema, const std::string& key, Random& r, bool integer) {
    const double low = schema.value("minimum", -1000.0), high = schema.value("maximum", 1000.0);
    double v = 0.0;
    switch (r.below(6)) {
        case 0: v = low; break;
        case 1: v = std::min(high, low + 1.0); break;
        case 2: v = low - 1.0; break;
        case 3: v = r.pick(std::vector<double>{0.0, -1.0, 1e9, -1e9, 1e-9, 3.0}); break;
        default: v = low + static_cast<double>(r.next() >> 11) * 0x1.0p-53 * std::min(high - low, 2000.0); break;
    }
    if (heavy(key)) v = std::clamp(v, -4.0, heavy_limit(key));
    if (key == "max_seconds") v = 1.0;
    if (integer) return static_cast<std::int64_t>(std::llround(std::clamp(v, -1e15, 1e15)));
    return v;
}

json string_for(const json& schema, const std::string& key, Random& r, const std::vector<std::string>& names) {
    if (schema.contains("enum") && r.chance(0.9)) return r.pick(schema["enum"].get<std::vector<std::string>>());
    if (key == "path" || key == "image" || key == "file") {
        return r.pick(std::vector<std::string>{"out.png", "out.glb", "out.shapeword", "seed.png", "seed.hdr", "frames_##.png",
                                               "missing.glb", "out.gltf", "", "sub/x.png", "seed.shapeword", "seed.glb"});
    }
    if (key.find("color") != std::string::npos || key == "background" || key == "emission") {
        return r.pick(std::vector<std::string>{"#ff8800", "#000", "#zzzzzz", "red", "", "none", "#FFFFFF"});
    }
    if (!names.empty() && r.chance(0.7)) return r.pick(names);
    return r.pick(std::vector<std::string>{"", "x", "New", "Ab\xC3\xA9", std::string(200, 'n'), "Cube", "Camera"});
}

json from_schema(const json& schema, const std::string& key, Random& r, const std::vector<std::string>& names, int depth) {
    if (depth > 6) return nullptr;
    if (r.chance(0.04)) return random_value(r, 2);  // the wrong kind of value
    if (schema.contains("anyOf")) return from_schema(r.pick(schema["anyOf"].get<std::vector<json>>()), key, r, names, depth + 1);
    // "type" is a name, or a list of names to choose from.
    std::string type;
    if (schema.contains("type") && schema["type"].is_string()) type = schema["type"].get<std::string>();
    if (schema.contains("type") && schema["type"].is_array() && !schema["type"].empty()) type = r.pick(schema["type"].get<std::vector<std::string>>());
    if (type == "number") return number_for(schema, key, r, false);
    if (type == "integer") return number_for(schema, key, r, true);
    if (type == "boolean") return r.chance(0.5);
    if (type == "string") return string_for(schema, key, r, names);
    if (type == "array") {
        const json items = schema.value("items", json::object());
        std::size_t n = schema.value("minItems", 0);
        if (schema.contains("maxItems")) {
            n += r.below(schema["maxItems"].get<std::size_t>() - n + 1);
        } else {
            n += r.below(5);
        }
        if (r.chance(0.05)) n = r.below(3);
        json a = json::array();
        for (std::size_t i = 0; i < std::min<std::size_t>(n, 64); ++i) a.push_back(from_schema(items, key, r, names, depth + 1));
        return a;
    }
    if (type == "object") {
        json o = json::object();
        const json properties = schema.value("properties", json::object());
        const json required = schema.value("required", json::array());
        for (auto it = properties.begin(); it != properties.end(); ++it) {
            const bool needed = std::find(required.begin(), required.end(), it.key()) != required.end();
            if (r.chance(needed ? 0.95 : 0.35)) o[it.key()] = from_schema(it.value(), it.key(), r, names, depth + 1);
        }
        return o;
    }
    return random_value(r, 2);
}

std::vector<std::string> object_names(const shapeword::Scene& scene) {
    std::vector<std::string> names;
    for (const shapeword::Object& o : scene.objects()) names.push_back(o.name);
    return names;
}

// Every scene the commands can make must be savable and open again.
void check_round_trip(const shapeword::CommandProcessor& p) {
    const shapeword::io::LoadedScene loaded = shapeword::io::load_scene(shapeword::io::save_scene(p.scene(), "fuzz"));
    if (loaded.scene.objects().size() != p.scene().objects().size()) throw std::logic_error("a saved scene lost objects");
}

// Entries for apply_scene: the scene's own, with some fields swapped, broken, taken away or made up.
json document_entries(shapeword::CommandProcessor& p, Random& r) {
    const std::vector<std::string> names = object_names(p.scene());
    if (names.empty()) return {{"Box", {{"make", {{"shape", "box"}}}, {"on", "ground"}}}};
    const json all = p.execute("get_scene_document", json::object()).data.value("objects", json::object());
    const std::vector<json> makes = {{{"shape", "box"}, {"dimensions", {1, 0.5, 0.2}}}, {{"furniture", "table"}}, {{"furniture", "floor_lamp"}}, {{"furniture", "sofa"}, {"cushions", 2}}, {{"furniture", "bookcase"}, {"filled", 0.6}}, {{"text", "Ab"}},
                                            {{"lathe", {{0, 0}, {0.3, 0}, {0.2, 0.5}}}}, {{"rock", 0.5}}, {{"scatter", names.front()}, {"over", r.pick(names)}, {"count", 5}}, {{"count", 3}}, {{"shape", "sphere"}, {"text", "x"}}, json::object()};
    static const std::vector<std::string> places = {"on", "inside", "against", "beside", "between", "facing", "parent", "look_at", "frames"};
    json out = json::object();
    const std::size_t count = 1 + r.below(5);
    for (std::size_t i = 0; i < count; ++i) {
        const std::string name = r.chance(0.7) ? r.pick(names) : r.pick(std::vector<std::string>{"N1", "N2", "N3", ""});
        if (r.chance(0.08)) {
            out[name] = nullptr;
            continue;
        }
        json entry = r.chance(0.6) ? all.value(name, json::object()) : json::object();
        if (entry.empty() || r.chance(0.2)) entry["make"] = r.chance(0.2) ? json{{"copy", r.pick(names)}} : r.pick(makes);
        if (!entry.is_object()) entry = json::object();
        for (std::size_t change = r.below(4); change > 0; --change) {
            const std::string to = r.chance(0.7) ? r.pick(names) : r.pick(std::vector<std::string>{"ground", "N1", "N2"});
            switch (r.below(6)) {
                case 0: entry[r.pick(places)] = to; break;
                case 1: entry["location"] = {number_for(json::object(), "x", r, false), 0.5}; break;
                case 2: entry[r.pick(places)] = {{"object", to}, {"side", r.pick(std::vector<std::string>{"left", "front", "top"})}, {"gap", 0.1}}; break;
                case 3: entry[r.pick(std::vector<std::string>{"at", "tilt", "nudge", "scale", "material", "modifiers", "edits", "animation", "light", "camera", "visible", "settle", "from", "margin"})] = random_value(r, 3); break;
                case 4: if (!entry.empty()) entry[std::next(entry.begin(), static_cast<std::ptrdiff_t>(r.below(entry.size()))).key()] = r.chance(0.5) ? json() : random_value(r, 2); break;
                default: entry["material"] = r.pick(std::vector<std::string>{"oak", "glass", "none"}); break;
            }
        }
        out[name] = std::move(entry);
    }
    return out;
}

Stats run_commands(std::uint64_t seed, std::size_t first, std::size_t count, const std::filesystem::path& work) {
    Stats stats;
    (void)seeds(work);  // seed files in the folder
    const auto base = rich_scene(work);
    write_file(work / "seed.shapeword", shapeword::io::save_scene(base->scene(), "fuzz"));
    write_file(work / "seed.glb", shapeword::io::export_glb(base->scene()));
    std::vector<const shapeword::CommandSpec*> specs;
    for (const shapeword::CommandSpec& spec : base->commands()) {
        if (spec.name != "list_fonts") specs.push_back(&spec);
    }
    // Iterations run in groups of 20 on one scene, each group from the rich scene again.
    const std::size_t batch = batch_size("commands");
    for (std::size_t group = first / batch; group * batch < first + count; ++group) {
        auto p = rich_scene(work);
        int kept = 0;  // the number of the last description that was not applied
        Random r(iteration_seed(seed, group));
        for (std::size_t i = group * batch; i < group * batch + batch; ++i) {
            if (i < first || i >= first + count) {
                (void)r.next();
                continue;
            }
            const shapeword::CommandSpec& spec = *specs[r.below(specs.size())];
            json args = from_schema(spec.input_schema, "", r, object_names(p->scene()), 0);
            if (!args.is_object()) args = json::object();  // what a non-object becomes anyway
            if (spec.name == "apply_scene" && r.chance(0.9)) args["objects"] = document_entries(*p, r);
            if (spec.name == "apply_scene" && !p->scene().objects().empty() && r.chance(0.2)) {
                json track = json::object();
                track[r.pick(object_names(p->scene()))] = r.chance(0.5) ? json::array({{{"time", 0}, {"location", {0, 0, 0}}}, {{"time", 1}, {"rotation", {0, 9, 0}}}}) : random_value(r, 3);
                args["clips"] = {{r.pick(std::vector<std::string>{"C1", "C2"}), r.chance(0.2) ? json() : json{{"length", 1}, {"tracks", track}, {"plays", r.chance(0.7) ? json::array({{{"start", 0}}}) : random_value(r, 2)}}}};
            }
            if (spec.name == "apply_scene") {  // correct one that was rejected, or give a new one
                if (kept > 0 && r.chance(0.5)) args["again"] = kept;
                else args.erase("again");
            }
            if (spec.name == "simulate_cloth") {
                // Kept short and coarse: a long fine simulation is valid but takes seconds.
                args["time"] = 0.1;
                if (!args.contains("resolution") || !args["resolution"].is_number() || args["resolution"].get<double>() < 0.1) args["resolution"] = 0.1;
            }
            if (spec.name == "render_image") {
                // Left out, these default to a full-size image (1024 x 768, 64 samples, up to 60 s).
                for (const auto& [key, value] : {std::pair<const char*, int>{"width", 32}, {"height", 24}, {"samples", 1}, {"max_seconds", 1}}) {
                    if (!args.contains(key)) args[key] = value;
                }
            }
            if (r.chance(0.1)) {  // as text, the way a client sends what it does not know the type of
                for (auto& [key, value] : args.items()) {
                    if (!value.is_string()) value = value.dump(-1, ' ', false, json::error_handler_t::replace);
                }
            }
            shapeword::CommandResult result;
            const auto start = std::chrono::steady_clock::now();
            try {
                result = p->execute(spec.name, args);
            } catch (const std::exception& e) {
                throw std::logic_error(std::string(e.what()) + " in " + spec.name + " " + args.dump());
            }
            if (const std::string said = result.data.is_object() && result.data.contains("kept") ? result.data["kept"].dump() : std::string(); said.find("number ") != std::string::npos) {
                kept = std::atoi(said.c_str() + said.find("number ") + 7);
            }
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (seconds >= stats.slowest[spec.name]) {
                stats.slowest[spec.name] = seconds;
                stats.slowest_call[spec.name] = "iteration " + std::to_string(i) + ": " + args.dump();
            }
            ++stats.runs;
            ++(result.ok ? stats.accepted : stats.refused);
            if (!result.ok && !result.data.contains("error")) throw std::logic_error(spec.name + " failed without an error message");
        }
        try {
            check_round_trip(*p);
        } catch (const std::exception& e) {
            throw std::logic_error(std::string(e.what()) + " in the save and open check");
        }
    }
    return stats;
}

Stats run_mcp(std::uint64_t seed, std::size_t first, std::size_t count, const std::filesystem::path& work) {
    Stats stats;
    const std::vector<std::string> lines = {
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"f","version":"1"}}})",
        R"({"jsonrpc":"2.0","method":"notifications/initialized"})",
        R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})",
        R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"get_scene","arguments":{"summary":true}}})",
        R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"set_transform","arguments":{"name":"Ball","location":[1,2,3]}}})",
        R"({"jsonrpc":"2.0","id":"x","method":"ping"})",
        R"([{"jsonrpc":"2.0","id":5,"method":"ping"}])"};
    // Messages run in batches, each on a fresh server and seed scene: iteration i always meets the
    // same state, however the run is sliced.
    const std::size_t batch = batch_size("mcp");
    for (std::size_t group = first / batch; group * batch < first + count; ++group) {
    auto p = rich_scene(work);
    shapeword::mcp::Server server(
        {"shapeword", "fuzz", "fuzz"},
        [&] {
            json tools = json::array();
            for (const shapeword::CommandSpec& spec : p->commands()) tools.push_back({{"name", spec.name}, {"inputSchema", spec.input_schema}});
            return tools;
        },
        [&](const std::string& name, const json& arguments) {
            const shapeword::CommandResult r = p->execute(name, arguments);
            return json{{"content", json::array({{{"type", "text"}, {"text", r.data.dump()}}})}, {"isError", !r.ok}};
        });
    for (std::size_t i = std::max(first, group * batch); i < std::min(first + count, group * batch + batch); ++i) {
        Random r(iteration_seed(seed, i));
        const std::string& line = lines[r.below(lines.size())];
        Bytes b(line.begin(), line.end());
        if (r.chance(0.6)) {
            b = mutate_text_json(b, r);
        } else {
            mutate_bytes(b, r);
        }
        (void)server.handle_message(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
        ++stats.runs;
        ++stats.accepted;
    }
    }
    return stats;
}

// Text formats (OBJ, MTL, ASCII STL): swap words for awkward ones (indices out of range, zero,
// negative, huge, not numbers, stray slashes), and sometimes flip bytes as well.
Bytes mutate_words(const Bytes& seed, Random& r) {
    static const std::vector<std::string> awkward = {"0", "-1", "-999999", "4294967296", "99999999999", "1e39", "-1e39", "nan", "inf",
                                                     "/", "//", "1//", "/1/", "1/1/1/1", "", "f", "v", "o", "usemtl", "mtllib",
                                                     "../secret.mtl", "C:/x.mtl", "map_Kd", "vertex", "endfacet", "solid", "#"};
    std::string text(seed.begin(), seed.end());
    const std::size_t edits = 1 + r.below(r.chance(0.2) ? 24 : 4);
    for (std::size_t k = 0; k < edits && !text.empty(); ++k) {
        std::size_t at = r.below(text.size());
        while (at > 0 && text[at - 1] != ' ' && text[at - 1] != '\n') --at;
        std::size_t end = at;
        while (end < text.size() && text[end] != ' ' && text[end] != '\n') ++end;
        text.replace(at, end - at, awkward[r.below(awkward.size())]);
    }
    Bytes b(text.begin(), text.end());
    if (r.chance(0.2)) mutate_bytes(b, r);
    return b;
}

// XML (3MF models): change attribute values only, so the file stays XML and what reads the model
// (ids, vertex numbers, transforms, colors, paths) is what gets tried.
Bytes mutate_values(const Bytes& seed, Random& r) {
    static const std::vector<std::string> awkward = {"0", "1", "2", "5", "6", "7", "-1", "4294967295", "4294967296", "1e39", "-1e39", "nan",
                                                     "", " ", "#", "#GGGGGG", "#FFFFFF", "#00000000", "0 0 0", "1 0 0 0 1 0 0 0 1 0 0 0",
                                                     "0 0 0 0 0 0 0 0 0 0 0 0", "-1 0 0 0 1 0 0 0 1 1e30 0 0", "/3D/3dmodel.model",
                                                     "/3D/Objects/part.model", "../x.model", "micron", "inch", "parsec", "support", "&amp;", "&#0;", "&bad;"};
    std::string text(seed.begin(), seed.end());
    const std::size_t edits = 1 + r.below(r.chance(0.2) ? 12 : 3);
    for (std::size_t k = 0; k < edits; ++k) {
        const std::size_t at = text.find('"', r.below(text.size()));
        if (at == std::string::npos) continue;
        const std::size_t end = text.find('"', at + 1);
        if (end == std::string::npos) continue;
        text.replace(at + 1, end - at - 1, awkward[r.below(awkward.size())]);
    }
    return Bytes(text.begin(), text.end());
}

Bytes make_input(const std::string& target, Random& r, const Seeds& s) {
    if (target == "obj") return mutate_words(s.obj, r);
    if (target == "3mf") {
        // Mostly broken model files in a sound zip, so the XML and model reading is what gets tried.
        if (r.chance(0.25)) {
            Bytes b = r.chance(0.5) ? s.three_mf : s.three_mf_model;
            mutate_bytes(b, r);
            return b;
        }
        shapeword::io::ZipWriter zip;
        if (r.chance(0.8)) {
            zip.add("_rels/.rels", std::string("<Relationships><Relationship Target=\"/3D/3dmodel.model\" Id=\"r\" "
                                               "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>"));
        }
        // Now and then the model as it is, so the parts in their own files and the package's other
        // members are what changes.
        const double pick = static_cast<double>(r.next() >> 11) * 0x1.0p-53;
        zip.add("3D/3dmodel.model", pick < 0.15 ? s.three_mf_model : pick < 0.6 ? mutate_values(s.three_mf_model, r) : mutate_words(s.three_mf_model, r));
        zip.add("3D/Objects/part.model", r.chance(0.3) ? mutate_words(s.three_mf_part, r) : s.three_mf_part, r.chance(0.5));
        return zip.finish();
    }
    if (target == "stl") return r.chance(0.5) ? mutate_words(s.stl_ascii, r) : [&] { Bytes b = s.stl; mutate_bytes(b, r); return b; }();
    if (target == "ply") return r.chance(0.5) ? mutate_words(s.ply_ascii, r) : [&] { Bytes b = s.ply_binary; mutate_bytes(b, r); return b; }();
    if (target == "glb") return mutate_glb(s.glb, r);
    if (target == "gltf") return mutate_text_json(s.gltf_json, r);
    if (target == "scene") return mutate_scene(s.scene, r);
    Bytes b = target == "png" ? s.png : target == "jpeg" ? s.jpeg : s.hdr;
    mutate_bytes(b, r);
    return b;
}

bool is_file_target(const std::string& target) {
    return target == "glb" || target == "gltf" || target == "scene" || target == "png" || target == "jpeg" || target == "hdr" ||
           target == "obj" || target == "stl" || target == "ply" || target == "3mf";
}

}  // namespace

void Stats::add(const Stats& other) {
    runs += other.runs;
    accepted += other.accepted;
    refused += other.refused;
    for (const auto& [name, seconds] : other.slowest) {
        if (seconds >= slowest[name]) {
            slowest[name] = seconds;
            slowest_call[name] = other.slowest_call.at(name);
        }
    }
}

std::size_t batch_size(const std::string& target) {
    // Building the seed scene takes far longer than one MCP message or tool call.
    if (target == "commands") return 20;
    if (target == "mcp") return 100;
    return 1;
}

std::vector<std::string> targets() {
    return {"glb", "gltf", "scene", "png", "jpeg", "hdr", "obj", "stl", "ply", "3mf", "mcp", "commands"};
}

std::vector<std::uint8_t> input(const std::string& target, std::uint64_t seed, std::size_t iteration, const std::filesystem::path& work) {
    if (!is_file_target(target)) return {};
    Random r(iteration_seed(seed, iteration));
    return make_input(target, r, seeds(work));
}

Stats run(const std::string& target, std::uint64_t seed, std::size_t first, std::size_t count, const std::filesystem::path& work) {
    if (target == "commands") return run_commands(seed, first, count, work);
    if (target == "mcp") return run_mcp(seed, first, count, work);
    if (!is_file_target(target)) throw std::invalid_argument("unknown fuzz target '" + target + "'");
    const Seeds& s = seeds(work);
    Stats stats;
    for (std::size_t i = first; i < first + count; ++i) {
        Random r(iteration_seed(seed, i));
        const Bytes data = make_input(target, r, s);
        // A bad buffer for .gltf files sometimes, as an external file may be anything.
        Bytes buffer = s.gltf_bin;
        if (target == "gltf" && r.chance(0.3)) mutate_bytes(buffer, r);
        ++stats.runs;
        try {
            if (target == "glb" || target == "gltf") {
                shapeword::io::import_gltf(data, [&](const std::string& uri) {
                    if (uri != "data.bin") throw std::invalid_argument("no such buffer");
                    return buffer;
                });
            } else if (target == "obj") {
                // The material library is sometimes broken too; textures come back as PNG bytes.
                Bytes mtl = s.mtl;
                if (r.chance(0.3)) mtl = mutate_words(mtl, r);
                shapeword::io::import_obj(data, [&](const std::string& name) {
                    if (name == "fuzz.mtl") return mtl;
                    if (name.size() > 4 && (name.ends_with(".png") || name.ends_with(".jpg"))) return s.png;
                    throw std::invalid_argument("no such file");
                }, 200'000);
            } else if (target == "stl") {
                shapeword::io::import_stl(data, "fuzz", 200'000);
            } else if (target == "3mf") {
                shapeword::io::import_3mf(data, "fuzz", 200'000);
            } else if (target == "ply") {
                shapeword::io::import_ply(data, "fuzz", [&](const std::string& name) {
                    if (name == "fuzz.png") return s.png;
                    throw std::invalid_argument("no such file");
                }, 200'000);
            } else if (target == "scene") {
                shapeword::io::load_scene(data);
            } else if (target == "hdr") {
                shapeword::io::decode_sky_image(data, "fuzz.hdr");
            } else {
                shapeword::io::decode_image(data, "fuzz");
                shapeword::io::decode_sky_image(data, "fuzz");
            }
            ++stats.accepted;
        } catch (const std::invalid_argument&) {
            ++stats.refused;
        }
    }
    return stats;
}

}  // namespace fuzz
