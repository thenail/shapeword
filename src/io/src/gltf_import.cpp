#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/io/gltf.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::io {
namespace {

using nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kGlbMagic = 0x46546C67;
constexpr std::uint32_t kChunkJson = 0x4E4F534A;
constexpr std::uint32_t kChunkBin = 0x004E4942;
constexpr int kMaxNodeDepth = 64;

[[noreturn]] void bad(const std::string& message) {
    throw std::invalid_argument("invalid glTF file: " + message);
}

std::uint32_t read32(const Bytes& b, std::size_t at) {
    if (at + 4 > b.size()) bad("the file is truncated");
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

Bytes decode_base64(const std::string& text, std::size_t start) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    Bytes out;
    out.reserve((text.size() - start) * 3 / 4);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '=') break;
        const int v = value(c);
        if (v < 0) bad("a data URI is not valid base64");
        buffer = (buffer << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xff));
        }
    }
    return out;
}

// Index into a JSON array, with a readable error instead of an exception from the library.
const json& element(const json& doc, const char* array, std::size_t index) {
    if (!doc.contains(array) || !doc.at(array).is_array() || index >= doc.at(array).size()) {
        bad(std::string("reference to ") + array + "[" + std::to_string(index) + "], which does not exist");
    }
    return doc.at(array).at(index);
}

std::size_t index_field(const json& object, const char* key) {
    if (!object.contains(key) || !object.at(key).is_number_unsigned()) {
        bad(std::string("missing or invalid '") + key + "'");
    }
    return object.at(key).get<std::size_t>();
}

std::uint64_t size_field(const json& object, const char* key, std::uint64_t fallback) {
    if (!object.contains(key)) return fallback;
    if (!object.at(key).is_number_unsigned()) bad(std::string("'") + key + "' must be a non-negative integer");
    return object.at(key).get<std::uint64_t>();
}

float number(const json& value, float fallback) {
    return value.is_number() ? value.get<float>() : fallback;
}

class Reader {
public:
    Reader(const Bytes& file, const BufferLoader& load_buffer, std::size_t max_vertices)
        : load_buffer_(load_buffer), max_vertices_(max_vertices) {
        if (file.size() >= 12 && read32(file, 0) == kGlbMagic) {
            parse_glb(file);
        } else {
            parse_json(std::string(file.begin(), file.end()));
        }
        if (!doc_.is_object()) bad("the top level is not a JSON object");
        const json asset = doc_.value("asset", json::object());
        const std::string version = asset.is_object() ? asset.value("version", "") : "";
        if (version.rfind("2.", 0) != 0) bad("only glTF 2.0 is supported (asset.version is '" + version + "')");
        const json required = doc_.value("extensionsRequired", json::array());
        if (required.is_array() && !required.empty()) {
            throw std::invalid_argument("the file requires the extension " + required.front().dump() +
                                        ", which is not supported (often mesh compression such as Draco); "
                                        "re-export it without compression");
        }
    }

    ImportResult run() {
        if (doc_.contains("animations") && doc_.at("animations").is_array() && !doc_.at("animations").empty()) {
            warn_once("animations are not imported; objects are placed as in the file's rest pose");
        }
        std::vector<std::size_t> roots;
        if (doc_.contains("scenes") && doc_.at("scenes").is_array() && !doc_.at("scenes").empty()) {
            const std::size_t scene = doc_.contains("scene") ? index_field(doc_, "scene") : 0;
            for (const json& n : element(doc_, "scenes", scene).value("nodes", json::array())) {
                if (!n.is_number_unsigned()) bad("scene node indices must be integers");
                roots.push_back(n.get<std::size_t>());
            }
        } else if (doc_.contains("nodes") && doc_.at("nodes").is_array()) {
            std::set<std::size_t> children;
            for (const json& node : doc_.at("nodes")) {
                for (const json& c : node.value("children", json::array())) {
                    if (c.is_number_unsigned()) children.insert(c.get<std::size_t>());
                }
            }
            for (std::size_t i = 0; i < doc_.at("nodes").size(); ++i) {
                if (!children.count(i)) roots.push_back(i);
            }
        }
        // glTF is Y-up; Shapeword is Z-up.
        const glm::mat4 to_z_up = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0));
        for (std::size_t root : roots) visit(root, to_z_up, 0);
        if (result_.objects.empty()) {
            throw std::invalid_argument("the file contains no triangle meshes to import");
        }
        return std::move(result_);
    }

private:
    void parse_json(const std::string& text) {
        try {
            doc_ = json::parse(text);
        } catch (const json::exception&) {
            bad("it is neither a .glb file nor valid glTF JSON");
        }
    }

    void parse_glb(const Bytes& file) {
        const std::uint32_t version = read32(file, 4);
        const std::uint64_t length = read32(file, 8);
        if (version != 2) bad("only binary glTF version 2 is supported");
        if (length > file.size()) bad("the file is truncated");
        std::size_t at = 12;
        bool have_json = false;
        while (at + 8 <= length) {
            const std::uint64_t chunk_length = read32(file, at);
            const std::uint32_t type = read32(file, at + 4);
            at += 8;
            if (at + chunk_length > length) bad("a chunk runs past the end of the file");
            if (type == kChunkJson && !have_json) {
                parse_json(std::string(file.begin() + static_cast<std::ptrdiff_t>(at),
                                       file.begin() + static_cast<std::ptrdiff_t>(at + chunk_length)));
                have_json = true;
            } else if (type == kChunkBin && !glb_bin_) {
                glb_bin_ = Bytes(file.begin() + static_cast<std::ptrdiff_t>(at), file.begin() + static_cast<std::ptrdiff_t>(at + chunk_length));
            }
            at += static_cast<std::size_t>((chunk_length + 3) & ~std::uint64_t{3});
        }
        if (!have_json) bad("the .glb has no JSON chunk");
    }

    const Bytes& buffer(std::size_t index) {
        const json& b = element(doc_, "buffers", index);  // checks the index before it sizes anything
        if (index >= buffers_.size()) buffers_.resize(index + 1);
        if (buffers_[index]) return *buffers_[index];
        const std::uint64_t length = size_field(b, "byteLength", 0);
        Bytes data;
        if (!b.contains("uri")) {
            if (index != 0 || !glb_bin_) bad("buffer " + std::to_string(index) + " has no data");
            data = *glb_bin_;
        } else {
            const std::string uri = b.at("uri").is_string() ? b.at("uri").get<std::string>() : std::string();
            if (uri.rfind("data:", 0) == 0) {
                const std::size_t comma = uri.find(',');
                if (comma == std::string::npos || uri.substr(0, comma).find(";base64") == std::string::npos) {
                    bad("only base64 data URIs are supported");
                }
                data = decode_base64(uri, comma + 1);
            } else {
                if (!load_buffer_) bad("it refers to an external file '" + uri + "'");
                data = load_buffer_(uri);
            }
        }
        if (data.size() < length) bad("buffer " + std::to_string(index) + " is shorter than its byteLength");
        buffers_[index] = std::move(data);
        return *buffers_[index];
    }

    struct View {
        const std::uint8_t* data;
        std::uint64_t length;
        std::uint64_t stride;  // 0 = tightly packed
    };

    View view(std::size_t index) {
        const json& v = element(doc_, "bufferViews", index);
        const Bytes& b = buffer(index_field(v, "buffer"));
        const std::uint64_t offset = size_field(v, "byteOffset", 0);
        const std::uint64_t length = size_field(v, "byteLength", 0);
        if (offset > b.size() || length > b.size() - offset) bad("bufferView " + std::to_string(index) + " runs past its buffer");
        return {b.data() + offset, length, size_field(v, "byteStride", 0)};
    }

    // Reads an accessor as `components` values per element, converted to float or uint32.
    template <typename Out>
    std::vector<Out> read_accessor(std::size_t index, int components, const std::set<int>& allowed_types) {
        const json& a = element(doc_, "accessors", index);
        if (a.contains("sparse")) bad("sparse accessors are not supported");
        const int type = static_cast<int>(size_field(a, "componentType", 0));
        if (!allowed_types.count(type)) bad("accessor " + std::to_string(index) + " has an unsupported component type " + std::to_string(type));
        const std::string shape = a.value("type", "");
        const int expected = components == 1 ? 1 : components;
        if ((expected == 1 && shape != "SCALAR") || (expected == 2 && shape != "VEC2") || (expected == 3 && shape != "VEC3")) {
            bad("accessor " + std::to_string(index) + " has type '" + shape + "'");
        }
        const std::uint64_t count = size_field(a, "count", 0);
        if (count > max_vertices_ * 6) bad("accessor " + std::to_string(index) + " is too large");
        const std::uint64_t component_size = type == 5126 || type == 5125 ? 4 : type == 5123 ? 2 : 1;
        const std::uint64_t element_size = component_size * static_cast<std::uint64_t>(components);
        std::vector<Out> out;
        if (count == 0) return out;
        if (!a.contains("bufferView")) bad("accessor " + std::to_string(index) + " has no data");
        const View v = view(index_field(a, "bufferView"));
        const std::uint64_t offset = size_field(a, "byteOffset", 0);
        const std::uint64_t stride = v.stride ? v.stride : element_size;
        if (stride < element_size || stride > 252) bad("accessor " + std::to_string(index) + " has an invalid stride");
        // count is capped above and stride at 252, so this cannot overflow.
        if (offset > v.length || offset + (count - 1) * stride + element_size > v.length) {
            bad("accessor " + std::to_string(index) + " runs past its bufferView");
        }
        out.reserve(static_cast<std::size_t>(count * static_cast<std::uint64_t>(components)));
        // Normalized integers (allowed for texture coordinates) map to 0..1.
        const bool normalized = std::is_floating_point_v<Out> && a.value("normalized", false) && type != 5126;
        const float unit = type == 5123 ? 65535.0f : 255.0f;
        for (std::uint64_t i = 0; i < count; ++i) {
            const std::uint8_t* p = v.data + offset + i * stride;
            for (int c = 0; c < components; ++c) {
                const std::uint8_t* q = p + static_cast<std::uint64_t>(c) * component_size;
                if (type == 5126) {
                    float f;
                    std::memcpy(&f, q, 4);
                    out.push_back(static_cast<Out>(f));
                } else if (type == 5125) {
                    std::uint32_t u;
                    std::memcpy(&u, q, 4);
                    out.push_back(static_cast<Out>(u));
                } else if (type == 5123) {
                    std::uint16_t u;
                    std::memcpy(&u, q, 2);
                    out.push_back(normalized ? static_cast<Out>(static_cast<float>(u) / unit) : static_cast<Out>(u));
                } else {
                    out.push_back(normalized ? static_cast<Out>(static_cast<float>(*q) / unit) : static_cast<Out>(*q));
                }
            }
        }
        return out;
    }

    glm::mat4 local_matrix(const json& node) {
        if (node.contains("matrix")) {
            const json& m = node.at("matrix");
            if (!m.is_array() || m.size() != 16) bad("a node matrix must have 16 numbers");
            float values[16];
            for (std::size_t i = 0; i < 16; ++i) values[i] = number(m[i], 0.0f);
            return glm::make_mat4(values);
        }
        glm::vec3 t(0.0f), s(1.0f);
        glm::quat r(1.0f, 0.0f, 0.0f, 0.0f);
        const json tj = node.value("translation", json::array());
        const json rj = node.value("rotation", json::array());
        const json sj = node.value("scale", json::array());
        if (tj.is_array() && tj.size() == 3) t = {number(tj[0], 0), number(tj[1], 0), number(tj[2], 0)};
        if (rj.is_array() && rj.size() == 4) r = glm::quat(number(rj[3], 1), number(rj[0], 0), number(rj[1], 0), number(rj[2], 0));
        if (sj.is_array() && sj.size() == 3) s = {number(sj[0], 1), number(sj[1], 1), number(sj[2], 1)};
        if (glm::length(r) > 0.0f) r = glm::normalize(r);
        return glm::translate(glm::mat4(1.0f), t) * glm::mat4_cast(r) * glm::scale(glm::mat4(1.0f), s);
    }

    void visit(std::size_t index, const glm::mat4& parent, int depth) {
        if (depth > kMaxNodeDepth) bad("the node hierarchy is too deep or loops");
        const json& node = element(doc_, "nodes", index);
        const glm::mat4 world = parent * local_matrix(node);
        if (node.contains("mesh")) {
            const std::size_t mesh = index_field(node, "mesh");
            std::string name = node.value("name", "");
            if (name.empty()) name = element(doc_, "meshes", mesh).value("name", "");
            if (name.empty()) name = "Imported";
            add_mesh(mesh, world, name);
        }
        for (const json& c : node.value("children", json::array())) {
            if (!c.is_number_unsigned()) bad("node children must be integers");
            visit(c.get<std::size_t>(), world, depth + 1);
        }
    }

    Material material(const json& primitive) {
        Material m;
        m.base_color = glm::vec3(0.6038f);  // Shapeword's default #cccccc
        if (!primitive.contains("material")) return m;
        const json& mat = element(doc_, "materials", index_field(primitive, "material"));
        const json pbr = mat.value("pbrMetallicRoughness", json::object());
        m.metallic = 1.0f;  // glTF defaults
        m.roughness = 1.0f;
        if (pbr.is_object()) {
            const json color = pbr.value("baseColorFactor", json::array());
            if (color.is_array() && color.size() >= 3) {
                m.base_color = glm::clamp(glm::vec3(number(color[0], 1), number(color[1], 1), number(color[2], 1)), 0.0f, 1.0f);
            } else {
                m.base_color = glm::vec3(1.0f);
            }
            m.metallic = std::clamp(number(pbr.value("metallicFactor", json(1.0)), 1.0f), 0.0f, 1.0f);
            m.roughness = std::clamp(number(pbr.value("roughnessFactor", json(1.0)), 1.0f), 0.0f, 1.0f);
            if (pbr.contains("metallicRoughnessTexture") || mat.contains("normalTexture") || mat.contains("occlusionTexture") ||
                mat.contains("emissiveTexture")) {
                warn_once("only base color textures are imported; metallic, roughness, normal and other maps are not");
            }
            if (pbr.contains("baseColorTexture")) {
                const json& info = pbr.at("baseColorTexture");
                if (!info.is_object() || info.value("texCoord", 0) != 0) {
                    warn_once("skipped textures that use a second set of texture coordinates");
                } else if (info.contains("extensions")) {
                    warn_once("skipped textures with texture transforms");
                } else if (std::shared_ptr<const Image> image = texture_image(index_field(info, "index"))) {
                    m.image = std::move(image);
                    m.image_mapping = ImageMapping::UV;
                }
            }
        }
        // Glow and glass, including the Khronos extensions for strength, transmission and IOR.
        if (const json emissive = mat.value("emissiveFactor", json::array()); emissive.is_array() && emissive.size() == 3) {
            m.emission = glm::clamp(glm::vec3(number(emissive[0], 0), number(emissive[1], 0), number(emissive[2], 0)), 0.0f, 1.0f);
        }
        const json extensions = mat.value("extensions", json::object());
        if (extensions.is_object()) {
            const json strength = extensions.value("KHR_materials_emissive_strength", json::object());
            if (strength.is_object() && strength.contains("emissiveStrength")) {
                m.emission_strength = std::clamp(number(strength.at("emissiveStrength"), 1.0f), 0.0f, 1000.0f);
            }
            const json transmission = extensions.value("KHR_materials_transmission", json::object());
            if (transmission.is_object()) m.transmission = std::clamp(number(transmission.value("transmissionFactor", json(0.0)), 0.0f), 0.0f, 1.0f);
            const json ior = extensions.value("KHR_materials_ior", json::object());
            if (ior.is_object()) m.ior = std::clamp(number(ior.value("ior", json(1.5)), 1.5f), 1.0f, 3.0f);
        }
        return m;
    }

    // Decodes a texture's image once, however many materials use it. Returns null (with a warning)
    // for images that cannot be used; a broken picture does not stop the import.
    std::shared_ptr<const Image> texture_image(std::size_t texture_index) {
        const json& texture = element(doc_, "textures", texture_index);
        if (!texture.contains("source")) {
            warn_once("skipped textures in formats other than PNG and JPEG");
            return nullptr;
        }
        const std::size_t index = index_field(texture, "source");
        if (auto it = images_.find(index); it != images_.end()) return it->second;
        const json& image = element(doc_, "images", index);
        std::shared_ptr<const Image> decoded;
        std::string label = image.value("name", "");
        try {
            Bytes bytes;
            if (image.contains("bufferView")) {
                const View v = view(index_field(image, "bufferView"));
                bytes.assign(v.data, v.data + v.length);
            } else {
                const std::string uri = image.value("uri", "");
                if (uri.rfind("data:", 0) == 0) {
                    const std::size_t comma = uri.find(',');
                    if (comma == std::string::npos || uri.substr(0, comma).find(";base64") == std::string::npos) {
                        bad("only base64 data URIs are supported");
                    }
                    bytes = decode_base64(uri, comma + 1);
                } else {
                    if (!load_buffer_) bad("it refers to an external image '" + uri + "'");
                    if (label.empty()) label = uri;
                    bytes = load_buffer_(uri);
                }
            }
            if (label.empty()) label = "texture " + std::to_string(index);
            decoded = decode_image(std::move(bytes), label);
        } catch (const std::invalid_argument& e) {
            warn_once(std::string("skipped a texture: ") + e.what());
        }
        images_.emplace(index, decoded);
        return decoded;
    }

    void warn_once(const std::string& text) {
        for (const std::string& w : result_.warnings) {
            if (w == text) return;
        }
        result_.warnings.push_back(text);
    }

    struct Primitive {
        std::shared_ptr<const Mesh> mesh;
        Material material;
    };

    // The triangle lists of a glTF mesh, read once however many nodes use it: copies share them.
    const std::vector<Primitive>& primitives(std::size_t mesh_index) {
        const auto cached = primitives_.find(mesh_index);
        if (cached != primitives_.end()) return cached->second;
        std::vector<Primitive> list;
        const json& mesh = element(doc_, "meshes", mesh_index);
        for (const json& primitive : mesh.value("primitives", json::array())) {
            const int mode = static_cast<int>(size_field(primitive, "mode", 4));
            if (mode != 4) {
                warn_once("skipped primitives that are not triangle lists (points, lines or strips)");
                continue;
            }
            const json attributes = primitive.value("attributes", json::object());
            if (!attributes.is_object() || !attributes.contains("POSITION")) bad("a primitive has no POSITION attribute");
            Mesh out;
            const std::vector<float> p = read_accessor<float>(index_field(attributes, "POSITION"), 3, {5126});
            const std::size_t vertices = p.size() / 3;
            total_vertices_ += vertices;
            if (total_vertices_ > max_vertices_) {
                throw std::invalid_argument("the file has more than " + std::to_string(max_vertices_) + " vertices");
            }
            for (std::size_t i = 0; i < vertices; ++i) {
                const glm::vec3 v(p[3 * i], p[3 * i + 1], p[3 * i + 2]);
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) bad("a position is not a finite number");
                out.positions.push_back(v);
            }
            if (primitive.contains("indices")) {
                out.indices = read_accessor<std::uint32_t>(index_field(primitive, "indices"), 1, {5121, 5123, 5125});
            } else {
                for (std::size_t i = 0; i < vertices; ++i) out.indices.push_back(static_cast<std::uint32_t>(i));
            }
            if (out.indices.size() % 3 != 0) bad("a triangle list's index count is not a multiple of 3");
            for (std::uint32_t i : out.indices) {
                if (i >= vertices) bad("an index points past the end of the vertex list");
            }
            if (out.indices.empty()) continue;

            bool have_normals = false;
            if (attributes.contains("NORMAL")) {
                try {
                    const std::vector<float> n = read_accessor<float>(index_field(attributes, "NORMAL"), 3, {5126});
                    if (n.size() == p.size()) {
                        for (std::size_t i = 0; i < vertices; ++i) {
                            glm::vec3 v(n[3 * i], n[3 * i + 1], n[3 * i + 2]);
                            out.normals.push_back(glm::length(v) > 0.0f && std::isfinite(v.x) ? glm::normalize(v) : glm::vec3(0, 0, 1));
                        }
                        have_normals = true;
                    }
                } catch (const std::invalid_argument&) {
                    out.normals.clear();
                }
            }
            if (attributes.contains("TEXCOORD_0")) {
                try {
                    const std::vector<float> t = read_accessor<float>(index_field(attributes, "TEXCOORD_0"), 2, {5126, 5121, 5123});
                    if (t.size() == vertices * 2) {
                        for (std::size_t i = 0; i < vertices; ++i) {
                            const glm::vec2 uv(t[2 * i], t[2 * i + 1]);
                            out.uvs.push_back(std::isfinite(uv.x) && std::isfinite(uv.y) ? uv : glm::vec2(0.0f));
                        }
                    }
                } catch (const std::invalid_argument&) {
                    out.uvs.clear();
                }
            }
            if (!have_normals && !out.uvs.empty()) {
                // Smooth normals from the faces around each vertex, keeping the vertices (and uvs) as they are.
                out.normals.assign(vertices, glm::vec3(0.0f));
                for (std::size_t i = 0; i + 2 < out.indices.size(); i += 3) {
                    const glm::vec3 &a = out.positions[out.indices[i]], &b = out.positions[out.indices[i + 1]],
                                    &c = out.positions[out.indices[i + 2]];
                    const glm::vec3 face = glm::cross(b - a, c - a);
                    for (int k = 0; k < 3; ++k) out.normals[out.indices[i + static_cast<std::size_t>(k)]] += face;
                }
                for (glm::vec3& n : out.normals) n = glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0, 0, 1);
            } else if (!have_normals) {
                out.normals.assign(vertices, glm::vec3(0, 0, 1));
                out = ops::with_auto_smooth_normals(ops::weld(out));
            }

            Primitive item;
            item.material = material(primitive);
            if (item.material.image && out.uvs.empty()) {
                warn_once("skipped textures on meshes without texture coordinates");
                item.material.image.reset();
            }
            item.mesh = std::make_shared<const Mesh>(std::move(out));
            list.push_back(std::move(item));
        }
        return primitives_.emplace(mesh_index, std::move(list)).first->second;
    }

    void add_mesh(std::size_t mesh_index, const glm::mat4& world, const std::string& name) {
        for (const Primitive& primitive : primitives(mesh_index)) {
            ImportedObject object;
            object.name = name;
            object.material = primitive.material;
            if (!place(object, primitive.mesh, world)) {
                total_vertices_ += primitive.mesh->positions.size();  // a reshaped copy of its own
                if (total_vertices_ > max_vertices_) {
                    throw std::invalid_argument("the file has more than " + std::to_string(max_vertices_) + " vertices");
                }
            }
            result_.objects.push_back(std::move(object));
        }
    }

    // Splits the world matrix into location / rotation / scale when it is a plain TRS, sharing the
    // mesh; otherwise (shear) bakes the linear part into a copy and keeps only the location.
    // Returns whether the mesh is shared.
    static bool place(ImportedObject& object, const std::shared_ptr<const Mesh>& mesh, const glm::mat4& world) {
        const glm::vec3 translation(world[3]);
        const glm::mat3 linear(world);
        glm::vec3 scale(glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2]));
        if (glm::determinant(linear) < 0.0f) scale.x = -scale.x;
        bool trs = scale.x != 0.0f && scale.y != 0.0f && scale.z != 0.0f;
        glm::mat3 rotation(1.0f);
        glm::vec3 euler(0.0f);
        if (trs) {
            rotation = glm::mat3(linear[0] / scale.x, linear[1] / scale.y, linear[2] / scale.z);
            const glm::mat3 should_be_identity = glm::transpose(rotation) * rotation;
            for (int c = 0; c < 3 && trs; ++c) {
                for (int r = 0; r < 3; ++r) {
                    if (std::abs(should_be_identity[c][r] - (c == r ? 1.0f : 0.0f)) > 1e-3f) trs = false;
                }
            }
        }
        if (trs) {
            const glm::quat q = glm::normalize(glm::quat_cast(rotation));
            euler = glm::eulerAngles(q);
            const glm::quat back(euler);
            if (std::abs(glm::dot(back, q)) < 0.9999f) trs = false;  // Euler round trip failed (near gimbal lock)
        }
        if (trs) {
            object.transform.translation = translation;
            object.transform.rotation = glm::degrees(euler);
            object.transform.scale = scale;
            object.mesh = mesh;
            return true;
        }
        object.transform.translation = translation;
        object.mesh = std::make_shared<const Mesh>(ops::transformed(*mesh, glm::mat4(linear)));
        return false;
    }

    json doc_;
    std::optional<Bytes> glb_bin_;
    std::vector<std::optional<Bytes>> buffers_;
    BufferLoader load_buffer_;
    std::size_t max_vertices_;
    std::size_t total_vertices_ = 0;
    ImportResult result_;
    std::map<std::size_t, std::shared_ptr<const Image>> images_;  // decoded textures by image index
    std::map<std::size_t, std::vector<Primitive>> primitives_;    // read meshes by mesh index
};

}  // namespace

ImportResult import_gltf(const std::vector<std::uint8_t>& file, const BufferLoader& load_buffer, std::size_t max_vertices) {
    try {
        return Reader(file, load_buffer, max_vertices).run();
    } catch (const json::exception& e) {
        // A field of the wrong JSON type somewhere the reader's checks did not look.
        throw std::invalid_argument(std::string("not a valid glTF file: a value has the wrong type (") + e.what() + ")");
    }
}

}  // namespace shapeword::io
