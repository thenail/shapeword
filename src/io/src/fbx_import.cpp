// FBX import: the binary file is read into its tree of records, the objects and their connections
// are interpreted, and the result is written as a glTF file in memory for import_gltf to bring in.
// The format is read from its public description; no FBX SDK code is used.

#include "shapeword/io/fbx.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/io/image.hpp"
#include "polygons.hpp"

namespace shapeword::io {
namespace {

using json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

[[noreturn]] void bad(const std::string& message) {
    throw std::invalid_argument("cannot read the FBX file: " + message);
}

// Key times count "ticks": 46,186,158,000 a second, or 141,120,000 where the header says so (FBX 2019's
// new time base, which Blender writes on request).
constexpr double kTicksPerSecondV7 = 46186158000.0;
constexpr double kTicksPerSecondV8 = 141120000.0;
constexpr double kLongestAnimation = 3600.0;  // seconds, as the glTF reader accepts
constexpr std::size_t kMaxDepth = 64;
constexpr std::size_t kMaxArrayBytes = 1u << 30;  // all arrays together, after inflating

// ---- The record tree ---------------------------------------------------------------------------

struct Property {
    char type = 0;
    std::int64_t integer = 0;
    double number = 0.0;
    std::string text;              // S, and R as bytes
    std::vector<double> reals;     // f, d
    std::vector<std::int64_t> ints;  // i, l, b
};

struct Node {
    std::string name;
    std::vector<Property> props;
    std::vector<Node> children;

    const Node* child(const char* wanted) const {
        for (const Node& c : children) {
            if (c.name == wanted) return &c;
        }
        return nullptr;
    }
    std::int64_t int_at(std::size_t i) const {
        if (i >= props.size()) bad("a '" + name + "' record is missing a value");
        return props[i].integer;
    }
    const std::string& text_at(std::size_t i) const {
        if (i >= props.size() || props[i].type != 'S') bad("a '" + name + "' record is missing a name");
        return props[i].text;
    }
};

class Parser {
public:
    explicit Parser(const Bytes& b) : b_(b) {}

    std::vector<Node> read() {
        static const char kMagic[] = "Kaydara FBX Binary  ";
        if (b_.size() >= 5 && std::memcmp(b_.data(), "; FBX", 5) == 0) {
            throw std::invalid_argument("this is an ASCII FBX file; Shapeword reads binary FBX: save or export it again as binary FBX");
        }
        if (b_.size() < 27 || std::memcmp(b_.data(), kMagic, 20) != 0) bad("it is not a binary FBX file");
        version_ = u32(23);
        if (version_ < 7000 || version_ >= 8000) bad("FBX version " + std::to_string(version_) + " is not supported (7.0 to 7.7 are)");
        wide_ = version_ >= 7500;
        std::size_t pos = 27;
        std::vector<Node> top;
        while (pos < b_.size()) {
            Node n;
            if (!node(pos, n, 0)) break;
            top.push_back(std::move(n));
        }
        return top;
    }

private:
    std::uint32_t u32(std::size_t at) const {
        if (at + 4 > b_.size()) bad("it ends too soon");
        std::uint32_t v;
        std::memcpy(&v, b_.data() + at, 4);
        return v;
    }
    std::uint64_t u64(std::size_t at) const {
        if (at + 8 > b_.size()) bad("it ends too soon");
        std::uint64_t v;
        std::memcpy(&v, b_.data() + at, 8);
        return v;
    }
    template <typename T>
    T scalar(std::size_t& pos) const {
        if (pos + sizeof(T) > b_.size()) bad("it ends too soon");
        T v;
        std::memcpy(&v, b_.data() + pos, sizeof(T));
        pos += sizeof(T);
        return v;
    }

    // Reads the record at `pos`; false for the empty record that ends a list.
    bool node(std::size_t& pos, Node& out, std::size_t depth) {
        if (depth > kMaxDepth) bad("its records nest too deeply");
        const std::uint64_t end = wide_ ? u64(pos) : u32(pos);
        const std::uint64_t count = wide_ ? u64(pos + 8) : u32(pos + 4);
        const std::uint64_t list = wide_ ? u64(pos + 16) : u32(pos + 8);
        pos += wide_ ? 24 : 12;
        if (pos >= b_.size()) bad("it ends too soon");
        const std::size_t name_length = b_[pos++];
        if (end == 0) return false;
        if (end > b_.size() || end <= pos || pos + name_length > end) bad("a record runs past the end of the file");
        out.name.assign(reinterpret_cast<const char*>(b_.data() + pos), name_length);
        pos += name_length;
        const std::size_t props_end = pos + list;
        if (list > end - pos || count > list) bad("a record's values run past it");
        out.props.reserve(count);
        for (std::uint64_t i = 0; i < count; ++i) out.props.push_back(property(pos, props_end));
        if (pos != props_end) bad("a record's values do not add up");
        while (pos < end) {
            Node c;
            if (!node(pos, c, depth + 1)) break;
            out.children.push_back(std::move(c));
        }
        if (pos > end) bad("a record runs past its end");
        pos = static_cast<std::size_t>(end);
        return true;
    }

    Property property(std::size_t& pos, std::size_t limit) {
        Property p;
        if (pos >= limit) bad("a value runs past its record");
        p.type = static_cast<char>(b_[pos++]);
        switch (p.type) {
            case 'Y': p.integer = scalar<std::int16_t>(pos); break;
            case 'C': p.integer = scalar<std::uint8_t>(pos) ? 1 : 0; break;
            case 'I': p.integer = scalar<std::int32_t>(pos); break;
            case 'L': p.integer = scalar<std::int64_t>(pos); break;
            case 'F': p.number = scalar<float>(pos); break;
            case 'D': p.number = scalar<double>(pos); break;
            case 'S':
            case 'R': {
                const std::uint32_t length = scalar<std::uint32_t>(pos);
                if (length > limit - pos) bad("a value runs past its record");
                p.text.assign(reinterpret_cast<const char*>(b_.data() + pos), length);
                pos += length;
                break;
            }
            case 'f':
            case 'd':
            case 'i':
            case 'l':
            case 'b': {
                const std::uint32_t n = scalar<std::uint32_t>(pos);
                const std::uint32_t encoding = scalar<std::uint32_t>(pos);
                const std::uint32_t length = scalar<std::uint32_t>(pos);
                if (length > limit - pos) bad("an array runs past its record");
                const std::size_t size = p.type == 'd' || p.type == 'l' ? 8 : p.type == 'b' ? 1 : 4;
                const std::size_t bytes = static_cast<std::size_t>(n) * size;
                inflated_ += bytes;
                if (inflated_ > kMaxArrayBytes) bad("its arrays are larger than 1 GB");
                Bytes data;
                const std::uint8_t* from = b_.data() + pos;
                if (encoding == 1) {
                    data = inflate_zlib(from, length, bytes);
                    from = data.data();
                } else if (encoding != 0 || length != bytes) {
                    bad("an array has an unknown encoding");
                }
                pos += length;
                if (p.type == 'f' || p.type == 'd') {
                    p.reals.resize(n);
                    for (std::size_t i = 0; i < n; ++i) {
                        if (p.type == 'f') {
                            float v;
                            std::memcpy(&v, from + 4 * i, 4);
                            p.reals[i] = v;
                        } else {
                            std::memcpy(&p.reals[i], from + 8 * i, 8);
                        }
                    }
                } else {
                    p.ints.resize(n);
                    for (std::size_t i = 0; i < n; ++i) {
                        if (p.type == 'i') {
                            std::int32_t v;
                            std::memcpy(&v, from + 4 * i, 4);
                            p.ints[i] = v;
                        } else if (p.type == 'l') {
                            std::memcpy(&p.ints[i], from + 8 * i, 8);
                        } else {
                            p.ints[i] = from[i] ? 1 : 0;
                        }
                    }
                }
                break;
            }
            default:
                bad(std::string("a value has an unknown type '") + p.type + "'");
        }
        if (pos > limit) bad("a value runs past its record");
        if (p.type == 'F' || p.type == 'D') p.integer = static_cast<std::int64_t>(std::clamp(p.number, -9e18, 9e18));
        else if (p.type != 'S' && p.type != 'R') p.number = static_cast<double>(p.integer);
        return p;
    }

    const Bytes& b_;
    std::uint32_t version_ = 0;
    bool wide_ = false;
    std::size_t inflated_ = 0;
};

// The numbers of an array value, which may be stored as reals or integers.
std::vector<double> reals_of(const Node* n) {
    if (!n || n->props.empty()) return {};
    const Property& p = n->props[0];
    if (!p.reals.empty()) return p.reals;
    if (p.ints.empty() && std::string("YCIFDL").find(p.type) != std::string::npos) return {p.number};
    std::vector<double> out;
    out.reserve(p.ints.size());
    for (const std::int64_t v : p.ints) out.push_back(static_cast<double>(v));
    return out;
}

std::vector<std::int64_t> ints_of(const Node* n) {
    if (!n || n->props.empty()) return {};
    const Property& p = n->props[0];
    if (!p.ints.empty()) return p.ints;
    if (p.reals.empty() && std::string("YCIFDL").find(p.type) != std::string::npos) return {p.integer};
    std::vector<std::int64_t> out;
    for (const double d : p.reals) out.push_back(static_cast<std::int64_t>(d));
    return out;
}

std::string text_of(const Node* n) {
    if (!n || n->props.empty() || n->props[0].type != 'S') return {};
    return n->props[0].text;
}

// FBX names are "Name\x00\x01Class".
std::string plain_name(const std::string& s) {
    const std::size_t cut = s.find(std::string("\x00\x01", 2));
    std::string name = cut == std::string::npos ? s : s.substr(0, cut);
    // Some exporters write "Class::Name".
    if (const std::size_t colons = name.find("::"); colons != std::string::npos) name = name.substr(colons + 2);
    return name;
}

// ---- Properties70 ------------------------------------------------------------------------------

class Properties {
public:
    Properties() = default;
    Properties(const Node* object, const Properties* fallback) : fallback_(fallback) {
        if (!object) return;
        const Node* list = object->child("Properties70");
        if (!list) return;
        for (const Node& p : list->children) {
            if (p.name == "P" && !p.props.empty() && p.props[0].type == 'S') values_[p.props[0].text] = &p;
        }
    }
    const Node* find(const std::string& name) const {
        if (auto it = values_.find(name); it != values_.end()) return it->second;
        return fallback_ ? fallback_->find(name) : nullptr;
    }
    double number(const std::string& name, double fallback) const {
        const Node* p = find(name);
        if (!p || p->props.size() < 5) return fallback;
        const double v = p->props[4].number;
        return std::isfinite(v) ? v : fallback;
    }
    glm::dvec3 vec3(const std::string& name, glm::dvec3 fallback) const {
        const Node* p = find(name);
        if (!p || p->props.size() < 7) return fallback;
        const glm::dvec3 v(p->props[4].number, p->props[5].number, p->props[6].number);
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) ? v : fallback;
    }
    std::string text(const std::string& name) const {
        const Node* p = find(name);
        if (!p || p->props.size() < 5 || p->props[4].type != 'S') return {};
        return p->props[4].text;
    }

private:
    std::unordered_map<std::string, const Node*> values_;
    const Properties* fallback_ = nullptr;
};

// ---- Transforms --------------------------------------------------------------------------------

glm::dmat4 euler(const glm::dvec3& degrees, int order) {
    const glm::dvec3 r = glm::radians(degrees);
    const glm::dmat4 x = glm::rotate(glm::dmat4(1.0), r.x, glm::dvec3(1, 0, 0));
    const glm::dmat4 y = glm::rotate(glm::dmat4(1.0), r.y, glm::dvec3(0, 1, 0));
    const glm::dmat4 z = glm::rotate(glm::dmat4(1.0), r.z, glm::dvec3(0, 0, 1));
    // The order the rotations are applied in: XYZ turns about X first.
    switch (order) {
        case 1: return y * z * x;  // XZY
        case 2: return x * z * y;  // YZX
        case 3: return z * x * y;  // YXZ
        case 4: return y * x * z;  // ZXY
        case 5: return x * y * z;  // ZYX
        default: return z * y * x;  // XYZ
    }
}

glm::dmat4 moved(const glm::dvec3& t) { return glm::translate(glm::dmat4(1.0), t); }

struct Channels {
    glm::dvec3 t{0.0}, r{0.0}, s{1.0};
};

// A model's transform relative to its parent: T * Roff * Rp * Rpre * R * Rpost^-1 * Rp^-1 * Soff * Sp * S * Sp^-1.
glm::dmat4 local_matrix(const Properties& p, const Channels& c) {
    const int order = static_cast<int>(p.number("RotationOrder", 0.0));
    const bool active = p.number("RotationActive", 0.0) != 0.0;
    const glm::dmat4 rotation = euler(c.r, order >= 0 && order <= 5 ? order : 0);
    glm::dmat4 pre(1.0), post(1.0);
    glm::dvec3 rotation_offset(0.0), rotation_pivot(0.0), scaling_offset(0.0), scaling_pivot(0.0);
    if (active) {
        pre = euler(p.vec3("PreRotation", glm::dvec3(0.0)), 0);
        post = euler(p.vec3("PostRotation", glm::dvec3(0.0)), 0);
    }
    rotation_offset = p.vec3("RotationOffset", glm::dvec3(0.0));
    rotation_pivot = p.vec3("RotationPivot", glm::dvec3(0.0));
    scaling_offset = p.vec3("ScalingOffset", glm::dvec3(0.0));
    scaling_pivot = p.vec3("ScalingPivot", glm::dvec3(0.0));
    return moved(c.t) * moved(rotation_offset) * moved(rotation_pivot) * pre * rotation * glm::inverse(post) *
           moved(-rotation_pivot) * moved(scaling_offset) * moved(scaling_pivot) * glm::scale(glm::dmat4(1.0), c.s) *
           moved(-scaling_pivot);
}

Channels rest_channels(const Properties& p) {
    Channels c;
    c.t = p.vec3("Lcl Translation", glm::dvec3(0.0));
    c.r = p.vec3("Lcl Rotation", glm::dvec3(0.0));
    c.s = p.vec3("Lcl Scaling", glm::dvec3(1.0));
    return c;
}

struct Decomposed {
    glm::dvec3 t{0.0}, s{1.0};
    glm::dquat r{1.0, 0.0, 0.0, 0.0};
};

Decomposed decompose(const glm::dmat4& m) {
    Decomposed d;
    d.t = glm::dvec3(m[3]);
    glm::dvec3 c0(m[0]), c1(m[1]), c2(m[2]);
    d.s = glm::dvec3(glm::length(c0), glm::length(c1), glm::length(c2));
    if (glm::dot(glm::cross(c0, c1), c2) < 0.0) d.s.x = -d.s.x;
    for (int i = 0; i < 3; ++i) {
        if (!(std::abs(d.s[i]) > 1e-12)) d.s[i] = 1e-12;
    }
    const glm::dmat3 r(c0 / d.s.x, c1 / d.s.y, c2 / d.s.z);
    d.r = glm::normalize(glm::quat_cast(r));
    return d;
}

glm::dmat4 matrix_of(const Node* n) {
    const std::vector<double> v = reals_of(n);
    if (v.size() != 16) return glm::dmat4(1.0);
    glm::dmat4 m;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) m[c][r] = v[static_cast<std::size_t>(4 * c + r)];
    }
    return m;
}

// ---- Writing glTF ------------------------------------------------------------------------------

class GltfWriter {
public:
    json doc = {{"asset", {{"version", "2.0"}, {"generator", "Shapeword FBX import"}}}};
    Bytes bin;

    std::size_t view(const void* data, std::size_t size) {
        while (bin.size() % 4) bin.push_back(0);
        const std::size_t offset = bin.size();
        bin.resize(offset + size);
        if (size) std::memcpy(bin.data() + offset, data, size);
        doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", size}});
        return doc["bufferViews"].size() - 1;
    }
    std::size_t floats(const std::vector<float>& v, std::size_t width, const char* type, bool bounds = false) {
        json a = {{"bufferView", view(v.data(), v.size() * 4)}, {"componentType", 5126}, {"count", v.size() / width}, {"type", type}};
        if (bounds && !v.empty()) {
            json lo = json::array(), hi = json::array();
            for (std::size_t c = 0; c < width; ++c) {
                float l = v[c], h = v[c];
                for (std::size_t i = c; i < v.size(); i += width) l = std::min(l, v[i]), h = std::max(h, v[i]);
                lo.push_back(l);
                hi.push_back(h);
            }
            a["min"] = lo;
            a["max"] = hi;
        }
        doc["accessors"].push_back(a);
        return doc["accessors"].size() - 1;
    }
    std::size_t indices(const std::vector<std::uint32_t>& v) {
        doc["accessors"].push_back({{"bufferView", view(v.data(), v.size() * 4)}, {"componentType", 5125}, {"count", v.size()}, {"type", "SCALAR"}});
        return doc["accessors"].size() - 1;
    }
    std::size_t joints(const std::vector<std::uint16_t>& v) {
        doc["accessors"].push_back({{"bufferView", view(v.data(), v.size() * 2)}, {"componentType", 5123}, {"count", v.size() / 4}, {"type", "VEC4"}});
        return doc["accessors"].size() - 1;
    }

    Bytes glb() {
        doc["buffers"] = json::array({{{"byteLength", bin.size()}}});
        // Names in a damaged (or old, 8-bit) file need not be UTF-8: such bytes become U+FFFD.
        std::string text = doc.dump(-1, ' ', false, json::error_handler_t::replace);
        while (text.size() % 4) text.push_back(' ');
        while (bin.size() % 4) bin.push_back(0);
        Bytes out;
        const auto put32 = [&](std::uint32_t v) {
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        };
        put32(0x46546C67);
        put32(2);
        put32(static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + bin.size()));
        put32(static_cast<std::uint32_t>(text.size()));
        put32(0x4E4F534A);
        out.insert(out.end(), text.begin(), text.end());
        put32(static_cast<std::uint32_t>(bin.size()));
        put32(0x004E4942);
        out.insert(out.end(), bin.begin(), bin.end());
        return out;
    }
};

// ---- The document ------------------------------------------------------------------------------

struct Link {
    std::int64_t child = 0, parent = 0;
    std::string property;  // for OP links
};

class Translator {
public:
    Translator(const std::vector<Node>& top, const BufferLoader& load, std::size_t max_vertices)
        : load_(load), max_vertices_(max_vertices) {
        for (const Node& n : top) {
            if (n.name == "Objects") objects_node_ = &n;
            if (n.name == "Connections") connections_node_ = &n;
            if (n.name == "GlobalSettings") settings_ = Properties(&n, nullptr);
            if (n.name == "Definitions") definitions_ = &n;
            if (n.name == "FBXHeaderExtension") ticks_per_second_ = ticks_per_second(n);
        }
        if (!objects_node_) bad("it has no objects");
        for (const Node& o : objects_node_->children) {
            if (o.props.empty()) continue;
            objects_[o.props[0].integer] = &o;
        }
        if (connections_node_) {
            for (const Node& c : connections_node_->children) {
                if (c.name != "C" || c.props.size() < 3 || c.props[0].type != 'S') continue;
                Link l{c.props[1].integer, c.props[2].integer, {}};
                if (c.props.size() > 3 && c.props[3].type == 'S') l.property = c.props[3].text;
                children_[l.parent].push_back(l);
                parents_[l.child].push_back(l);
            }
        }
        templates_["Model"] = template_for("Model");
        templates_["Material"] = template_for("Material");
        templates_["AnimationCurveNode"] = template_for("AnimationCurveNode");
        templates_["Light"] = template_for("NodeAttribute", "FbxLight");
        templates_["Camera"] = template_for("NodeAttribute", "FbxCamera");
    }

    Bytes translate() {
        axes_and_units();
        // Models, parents first.
        for (const auto& [id, o] : objects_) {
            if (o->name == "Model") models_.push_back(id);
        }
        std::sort(models_.begin(), models_.end());
        for (const std::int64_t id : models_) model_props_.emplace(id, Properties(objects_.at(id), &templates_["Model"]));
        std::vector<std::int64_t> ordered;
        std::set<std::int64_t> placed;
        const std::function<void(std::int64_t)> visit = [&](std::int64_t id) {
            if (placed.count(id)) return;
            placed.insert(id);
            ordered.push_back(id);
            for (const std::int64_t c : child_models(id)) visit(c);
        };
        for (const std::int64_t id : models_) {
            if (parent_model(id) == 0) visit(id);
        }
        for (const std::int64_t id : models_) visit(id);  // cycles: anything left over
        for (const std::int64_t id : ordered) {
            // A light or camera with nothing below it takes the turn from FBX's axes onto glTF's itself;
            // one with children gets a child node for it (lights_and_cameras_of).
            const std::string kind = class_of(objects_.at(id));
            if ((kind == "Light" || kind == "Camera") && child_models(id).empty()) post_fix_[id] = fbx_to_gltf_axes(kind);
            node_of_[id] = w_.doc["nodes"].size();
            json node = {{"name", plain_name(objects_.at(id)->text_at(1))}};
            const Decomposed d = decompose(world_fix(id) * local_matrix(model_props_.at(id), rest_channels(model_props_.at(id))) * post_fix(id));
            put_transform(node, d);
            w_.doc["nodes"].push_back(node);
            check_inherit(id);
        }
        json roots = json::array();
        for (const std::int64_t id : ordered) {
            const std::int64_t parent = parent_model(id);
            // Parents come first in the visit order; a parent after its child means the chain loops.
            if (parent == 0 || !node_of_.count(parent) || node_of_.at(parent) >= node_of_.at(id)) {
                roots.push_back(node_of_.at(id));
            } else {
                w_.doc["nodes"][node_of_.at(parent)]["children"].push_back(node_of_.at(id));
            }
        }
        w_.doc["scenes"] = json::array({{{"nodes", roots}}});
        w_.doc["scene"] = 0;
        for (const std::int64_t id : ordered) {
            meshes_of(id);
            lights_and_cameras_of(id);
        }
        bare_skeletons(ordered);
        if (!lights_.empty()) {
            w_.doc["extensions"]["KHR_lights_punctual"]["lights"] = lights_;
            w_.doc["extensionsUsed"].push_back("KHR_lights_punctual");
        }
        animations();
        return w_.glb();
    }

    const std::vector<std::string>& warnings() const { return warnings_; }

private:
    void warn(const std::string& text) {
        if (std::find(warnings_.begin(), warnings_.end(), text) == warnings_.end()) warnings_.push_back(text);
    }

    // The file's defaults for objects of a type: the first template, or the one for `class_name` (one
    // type, NodeAttribute, holds the templates of lights, cameras and skeletons).
    Properties template_for(const char* type, const char* class_name = nullptr) const {
        if (!definitions_) return {};
        for (const Node& t : definitions_->children) {
            if (t.name != "ObjectType" || t.props.empty() || t.props[0].type != 'S' || t.props[0].text != type) continue;
            for (const Node& pt : t.children) {
                if (pt.name != "PropertyTemplate") continue;
                if (!class_name || (!pt.props.empty() && pt.props[0].type == 'S' && pt.props[0].text == class_name)) return Properties(&pt, nullptr);
            }
        }
        return {};
    }

    // FBXHeaderExtension > OtherFlags > TCDefinition: 0 asks for the new time base, 127 the old one.
    static double ticks_per_second(const Node& header) {
        const Node* version = header.child("FBXHeaderVersion");
        if (!version || version->props.empty() || version->props[0].integer < 1004) return kTicksPerSecondV7;
        const Node* flags = header.child("OtherFlags");
        const Node* definition = flags ? flags->child("TCDefinition") : nullptr;
        if (!definition || definition->props.empty()) return kTicksPerSecondV7;
        return definition->props[0].integer == 127 ? kTicksPerSecondV7 : kTicksPerSecondV8;
    }

    const Node* object(std::int64_t id) const {
        const auto it = objects_.find(id);
        return it == objects_.end() ? nullptr : it->second;
    }
    std::string class_of(const Node* o) const { return o && o->props.size() > 2 && o->props[2].type == 'S' ? o->props[2].text : std::string(); }

    // Objects linked below `parent` whose record is named `record` (and of class `kind`, when given).
    std::vector<std::int64_t> linked_below(std::int64_t parent, const char* record, const char* kind = nullptr) const {
        std::vector<std::int64_t> out;
        if (auto it = children_.find(parent); it != children_.end()) {
            for (const Link& l : it->second) {
                const Node* o = object(l.child);
                if (o && o->name == record && (!kind || class_of(o) == kind)) out.push_back(l.child);
            }
        }
        return out;
    }
    std::vector<std::int64_t> linked_above(std::int64_t child, const char* record) const {
        std::vector<std::int64_t> out;
        if (auto it = parents_.find(child); it != parents_.end()) {
            for (const Link& l : it->second) {
                const Node* o = object(l.parent);
                if (o && o->name == record) out.push_back(l.parent);
            }
        }
        return out;
    }
    std::vector<std::int64_t> child_models(std::int64_t id) const {
        std::vector<std::int64_t> out;
        if (auto it = children_.find(id); it != children_.end()) {
            for (const Link& l : it->second) {
                const Node* o = object(l.child);
                if (o && o->name == "Model" && l.property.empty()) out.push_back(l.child);
            }
        }
        return out;
    }
    std::int64_t parent_model(std::int64_t id) const {
        if (auto it = parents_.find(id); it != parents_.end()) {
            for (const Link& l : it->second) {
                const Node* o = object(l.parent);
                if (o && o->name == "Model" && l.property.empty()) return l.parent;
            }
        }
        return 0;
    }

    // From the file's axes and units to glTF's: Y up, Z to the front, X across, in meters.
    void axes_and_units() {
        const auto axis = [&](const char* name, const char* sign, int fallback) {
            int a = static_cast<int>(settings_.number(name, fallback));
            if (a < 0 || a > 2) a = fallback;
            const double s = settings_.number(sign, 1.0) < 0.0 ? -1.0 : 1.0;
            glm::dvec3 v(0.0);
            v[a] = s;
            return v;
        };
        const glm::dvec3 up = axis("UpAxis", "UpAxisSign", 1), front = axis("FrontAxis", "FrontAxisSign", 2), across = axis("CoordAxis", "CoordAxisSign", 0);
        glm::dmat3 rows(across, up, front);  // columns hold the rows
        glm::dmat3 m = glm::transpose(rows);
        if (std::abs(glm::determinant(m)) < 0.5) m = glm::dmat3(1.0);  // two axes the same: take it as is
        double unit = settings_.number("UnitScaleFactor", 1.0) * 0.01;
        if (!(unit > 0.0) || !std::isfinite(unit)) unit = 0.01;
        axes_ = glm::dmat4(m) * glm::scale(glm::dmat4(1.0), glm::dvec3(unit));
        if (glm::determinant(m) < 0.0) warn("the file's axes are left-handed; the model may come in mirrored");
    }

    // What a model's local transform is put after: the axes and units for models at the top.
    glm::dmat4 world_fix(std::int64_t id) const {
        const std::int64_t parent = parent_model(id);
        return parent == 0 || parent == id ? axes_ : glm::dmat4(1.0);
    }

    glm::dmat4 post_fix(std::int64_t id) const {
        const auto it = post_fix_.find(id);
        return it == post_fix_.end() ? glm::dmat4(1.0) : it->second;
    }

    // FBX cameras look along their +X with +Y up and lights shine along -Y; glTF's look along -Z.
    static glm::dmat4 fbx_to_gltf_axes(const std::string& kind) {
        return kind == "Camera" ? glm::rotate(glm::dmat4(1.0), -glm::half_pi<double>(), glm::dvec3(0, 1, 0))
                                : glm::rotate(glm::dmat4(1.0), -glm::half_pi<double>(), glm::dvec3(1, 0, 0));
    }

    // glTF composes every node's transform with its parent's; FBX can also keep a parent's scale off
    // its children (InheritType 2, Maya's segment scale compensate) or apply it per axis without
    // shearing them (0, MotionBuilder's default). Where that changes anything, say so.
    void check_inherit(std::int64_t id) {
        // Bones are kept as turn, place and size: a bone sheared by a parent that is scaled unevenly
        // and turned against it cannot be, and what it bends comes in a little off.
        if (class_of(objects_.at(id)) == "LimbNode" || class_of(objects_.at(id)) == "Limb") {
            glm::dmat4 world(1.0);
            std::vector<std::int64_t> chain;
            for (std::int64_t p = id; p != 0 && chain.size() < 1000; p = parent_model(p)) chain.push_back(p);
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) world = world * local_matrix(model_props_.at(*it), rest_channels(model_props_.at(*it)));
            const glm::dvec3 a = glm::normalize(glm::dvec3(world[0])), b = glm::normalize(glm::dvec3(world[1])), c = glm::normalize(glm::dvec3(world[2]));
            if (std::abs(glm::dot(a, b)) > 1e-3 || std::abs(glm::dot(b, c)) > 1e-3 || std::abs(glm::dot(a, c)) > 1e-3) {
                warn("a skeleton below a parent that is scaled unevenly and turned is sheared, which bones cannot be: what it bends may come in a little off (scale the parent evenly, or apply its scale, before exporting)");
            }
        }
        const int mode = static_cast<int>(model_props_.at(id).number("InheritType", 1.0));
        if (mode == 1) return;
        bool uneven = false, scaled = false;
        for (std::int64_t p = parent_model(id), guard = 0; p != 0 && guard < 1000; p = parent_model(p), ++guard) {
            const glm::dvec3 sc = rest_channels(model_props_.at(p)).s;
            const double lo = std::min({std::abs(sc.x), std::abs(sc.y), std::abs(sc.z)}), hi = std::max({std::abs(sc.x), std::abs(sc.y), std::abs(sc.z)});
            if (hi - lo > 1e-4 * hi) uneven = true;
            if (std::abs(lo - 1.0) > 1e-4 || std::abs(hi - 1.0) > 1e-4) scaled = true;
        }
        if ((mode == 0 && uneven) || (mode == 2 && scaled)) {
            warn("parts below scaled parents come in as if they took their parents' scale in full: the file asks for " +
                 std::string(mode == 0 ? "the scale per axis without shearing (MotionBuilder's RrSs)" : "no parent scale (Maya's segment scale compensate)") +
                 ", which glTF cannot hold, so they may look stretched");
        }
    }

    // A Light or Camera model's attribute as a KHR_lights_punctual light or a glTF camera. Units as
    // Blender reads them, so files round-trip with it: Intensity 100 is 1 watt (or sun strength 1),
    // FocalLength is the lens in mm on a film of FilmWidth x FilmHeight inches.
    void lights_and_cameras_of(std::int64_t model) {
        const std::string kind = class_of(object(model));
        if (kind != "Light" && kind != "Camera") return;
        const std::vector<std::int64_t> attributes = linked_below(model, "NodeAttribute", kind.c_str());
        if (attributes.empty()) return;
        const Properties p(object(attributes.front()), &templates_[kind]);
        std::size_t target = node_of_.at(model);
        if (!post_fix_.count(model)) {  // has children: the turn goes on a node of its own below it
            json holder = {{"name", plain_name(object(model)->text_at(1))}};
            put_transform(holder, decompose(fbx_to_gltf_axes(kind)));
            w_.doc["nodes"].push_back(holder);
            target = w_.doc["nodes"].size() - 1;
            w_.doc["nodes"][node_of_.at(model)]["children"].push_back(target);
            w_.doc["nodes"][node_of_.at(model)]["name"] = plain_name(object(model)->text_at(1)) + " group";
        }
        json& node = w_.doc["nodes"][target];
        if (kind == "Camera") {
            // MotionBuilder saves its own view cameras (Producer Perspective, Producer Top, ...) with every scene.
            if (plain_name(object(model)->text_at(1)).rfind("Producer ", 0) == 0) {
                warn("skipped MotionBuilder's view cameras ('Producer ...')");
                return;
            }
            if (p.number("CameraProjectionType", 0.0) == 1.0) {
                warn("skipped orthographic cameras");
                return;
            }
            const double lens = std::clamp(p.number("FocalLength", 35.0), 1.0, 5000.0);
            const double film_w = std::clamp(p.number("FilmWidth", 32.0 / 25.4), 0.01, 100.0) * 25.4;
            const double film_h = std::clamp(p.number("FilmHeight", 32.0 / 25.4), 0.01, 100.0) * 25.4;
            // The angle across the film's wider side, as Blender fits it; glTF wants the vertical one.
            const double aspect = film_w / film_h;
            const double half_wide = std::atan(0.5 * std::max(film_w, film_h) / lens);
            const double yfov = aspect >= 1.0 ? 2.0 * std::atan(std::tan(half_wide) / aspect) : 2.0 * half_wide;
            const double unit = std::abs(axes_[0][0]) + std::abs(axes_[0][1]) + std::abs(axes_[0][2]);  // meters per file unit
            json perspective = {{"yfov", yfov}, {"aspectRatio", aspect}};
            perspective["znear"] = std::max(p.number("NearPlane", 1.0) * unit, 1e-4);
            perspective["zfar"] = std::max(p.number("FarPlane", 10000.0) * unit, perspective["znear"].get<double>() * 2.0);
            w_.doc["cameras"].push_back({{"type", "perspective"}, {"perspective", perspective}, {"name", plain_name(object(attributes.front())->text_at(1))}});
            node["camera"] = w_.doc["cameras"].size() - 1;
            return;
        }
        const int type = static_cast<int>(p.number("LightType", 0.0));
        glm::dvec3 color = p.vec3("Color", glm::dvec3(1.0));
        for (int i = 0; i < 3; ++i) color[i] = std::clamp(color[i], 0.0, 1e3);
        const double watts = std::clamp(p.number("Intensity", 100.0) / 100.0 * std::exp2(std::clamp(p.number("Exposure", 0.0), -30.0, 30.0)), 0.0, 1e7);
        json light = {{"color", {color.x, color.y, color.z}}};
        if (type == 1) {
            light["type"] = "directional";
            light["intensity"] = watts;  // read back as the sun's strength
        } else {
            if (type > 2) warn("area and volume lights came in as point lights");
            light["type"] = type == 2 ? "spot" : "point";
            light["intensity"] = watts * 683.0 / (4.0 * glm::pi<double>());  // candela, read back as watts
            if (type == 2) {
                const double outer = std::clamp(p.number("OuterAngle", p.number("Cone angle", 45.0)), 0.1, 180.0);
                const double inner = std::clamp(p.number("InnerAngle", p.number("HotSpot", outer)), 0.0, outer);
                light["spot"] = {{"outerConeAngle", glm::radians(outer) * 0.5}, {"innerConeAngle", glm::radians(inner) * 0.5}};
            }
        }
        lights_.push_back(light);
        node["extensions"]["KHR_lights_punctual"]["light"] = lights_.size() - 1;
    }

    static void put_transform(json& node, const Decomposed& d) {
        node["translation"] = {d.t.x, d.t.y, d.t.z};
        node["rotation"] = {d.r.x, d.r.y, d.r.z, d.r.w};
        node["scale"] = {d.s.x, d.s.y, d.s.z};
    }

    // ---- Meshes ----------------------------------------------------------------------------------

    struct Layer {
        const Node* node = nullptr;
        std::vector<double> values;
        std::vector<std::int64_t> index;
        std::string mapping, reference;
        std::size_t width = 3;

        bool usable() const { return node && !values.empty(); }
        // The element for polygon `poly`, its corner `corner` (counted through the whole mesh) and control point `point`.
        bool at(std::size_t poly, std::size_t corner, std::size_t point, std::size_t& out) const {
            std::size_t i = 0;
            if (mapping == "ByPolygonVertex") i = corner;
            else if (mapping == "ByVertice" || mapping == "ByVertex" || mapping == "ByControlPoint") i = point;
            else if (mapping == "ByPolygon") i = poly;
            else if (mapping == "AllSame") i = 0;
            else return false;
            if (reference == "IndexToDirect" || reference == "Index") {
                if (i >= index.size() || index[i] < 0) return false;
                i = static_cast<std::size_t>(index[i]);
            }
            if ((i + 1) * width > values.size()) return false;
            out = i;
            return true;
        }
    };

    // The geometry's `nth` layer element of a kind (0 the first: a second UV map is the second).
    Layer layer(const Node* geometry, const char* element, const char* data, const char* index, std::size_t width, std::size_t nth = 0) const {
        Layer l;
        l.width = width;
        for (const Node& c : geometry->children) {
            if (c.name != element) continue;
            if (nth > 0) {
                --nth;
                continue;
            }
            l.node = &c;
            l.values = reals_of(c.child(data));
            l.index = ints_of(c.child(index));
            l.mapping = text_of(c.child("MappingInformationType"));
            l.reference = text_of(c.child("ReferenceInformationType"));
            break;
        }
        return l;
    }

    static void triangulate(const std::vector<glm::dvec3>& p, std::vector<std::array<std::size_t, 3>>& out) {
        detail::triangulate_polygon(p, out);
    }

    struct Corner {
        std::uint32_t point;
        glm::vec3 normal;
        glm::vec2 uv;
        glm::vec2 uv2{0.0f};
        bool operator==(const Corner& o) const {
            return point == o.point && std::memcmp(&normal, &o.normal, sizeof normal) == 0 && std::memcmp(&uv, &o.uv, sizeof uv) == 0 &&
                   std::memcmp(&uv2, &o.uv2, sizeof uv2) == 0;
        }
    };
    struct CornerHash {
        std::size_t operator()(const Corner& c) const {
            std::uint32_t words[6];
            std::memcpy(words, &c.normal, 12);
            std::memcpy(words + 3, &c.uv, 8);
            std::size_t h = c.point * 0x9E3779B97F4A7C15ull;
            for (const std::uint32_t w : words) h = (h ^ w) * 0x100000001B3ull;
            return h;
        }
    };

    void meshes_of(std::int64_t model) {
        const Node* m = object(model);
        if (class_of(m) != "Mesh") return;
        const std::vector<std::int64_t> geometries = linked_below(model, "Geometry", "Mesh");
        if (geometries.empty()) return;
        const Node* g = object(geometries.front());
        const std::vector<double> points = reals_of(g->child("Vertices"));
        const std::vector<std::int64_t> polygon_index = ints_of(g->child("PolygonVertexIndex"));
        if (points.size() % 3 || points.empty() || polygon_index.empty()) return;
        const std::size_t point_count = points.size() / 3;

        // Geometric offsets move the mesh within its model, and are not passed on to children.
        const Properties& props = model_props_.at(model);
        const glm::dmat4 geometric = moved(props.vec3("GeometricTranslation", glm::dvec3(0.0))) *
                                     euler(props.vec3("GeometricRotation", glm::dvec3(0.0)), 0) *
                                     glm::scale(glm::dmat4(1.0), props.vec3("GeometricScaling", glm::dvec3(1.0)));
        const glm::dmat3 geometric_normals = glm::transpose(glm::inverse(glm::dmat3(geometric)));

        const Layer normals = layer(g, "LayerElementNormal", "Normals", "NormalsIndex", 3);
        const Layer uvs = layer(g, "LayerElementUV", "UV", "UVIndex", 2);
        const Layer uvs2 = layer(g, "LayerElementUV", "UV", "UVIndex", 2, 1);
        const Layer materials = layer(g, "LayerElementMaterial", "Materials", "", 1);
        std::vector<std::int64_t> material_of_polygon;
        if (materials.node) material_of_polygon = ints_of(materials.node->child("Materials"));
        const bool all_same = !materials.node || text_of(materials.node->child("MappingInformationType")) == "AllSame";
        const std::vector<std::int64_t> model_materials = linked_below(model, "Material");

        // Skin: the clusters' bones and weights per control point.
        std::vector<std::vector<std::pair<std::uint16_t, float>>> influence;
        std::vector<std::int64_t> joint_models;
        std::vector<glm::dmat4> inverse_bind;
        for (const std::int64_t skin : linked_below(geometries.front(), "Deformer", "Skin")) {
            for (const std::int64_t cluster : linked_below(skin, "Deformer", "Cluster")) {
                const std::vector<std::int64_t> bones = linked_below(cluster, "Model");
                if (bones.empty() || !node_of_.count(bones.front())) continue;
                const Node* cl = object(cluster);
                const std::vector<std::int64_t> index = ints_of(cl->child("Indexes"));
                const std::vector<double> weight = reals_of(cl->child("Weights"));
                if (joint_models.size() >= 65535) break;
                const auto joint = static_cast<std::uint16_t>(joint_models.size());
                joint_models.push_back(bones.front());
                // 'Transform' takes the mesh into the bone's space as they were bound (the bone's bind
                // matrix inverted times the mesh's): the joint's inverse bind matrix as it is.
                inverse_bind.push_back(matrix_of(cl->child("Transform")));
                if (influence.empty()) influence.resize(point_count);
                for (std::size_t i = 0; i < index.size() && i < weight.size(); ++i) {
                    if (index[i] < 0 || static_cast<std::size_t>(index[i]) >= point_count || !(weight[i] > 0.0)) continue;
                    influence[static_cast<std::size_t>(index[i])].emplace_back(joint, static_cast<float>(weight[i]));
                }
            }
        }
        const bool skinned = !joint_models.empty();

        // Blend shapes: per channel, the first shape's offsets per control point.
        struct Target {
            std::int64_t channel = 0;
            std::string name;
            float weight = 0.0f;
            std::vector<glm::vec3> offset;  // per control point
        };
        std::vector<Target> targets;
        for (const std::int64_t blend : linked_below(geometries.front(), "Deformer", "BlendShape")) {
            for (const std::int64_t channel : linked_below(blend, "Deformer", "BlendShapeChannel")) {
                const std::vector<std::int64_t> shapes = linked_below(channel, "Geometry", "Shape");
                if (shapes.empty()) continue;
                const Node* shape = object(shapes.front());
                const std::vector<std::int64_t> index = ints_of(shape->child("Indexes"));
                const std::vector<double> offset = reals_of(shape->child("Vertices"));
                Target t;
                t.channel = channel;
                t.name = plain_name(object(channel)->text_at(1));
                t.weight = static_cast<float>(std::clamp(reals_of(object(channel)->child("DeformPercent")).empty()
                                                             ? Properties(object(channel), nullptr).number("DeformPercent", 0.0)
                                                             : reals_of(object(channel)->child("DeformPercent"))[0],
                                                         0.0, 100.0) /
                                              100.0);
                t.offset.assign(point_count, glm::vec3(0.0f));
                for (std::size_t i = 0; i < index.size() && 3 * i + 2 < offset.size(); ++i) {
                    if (index[i] < 0 || static_cast<std::size_t>(index[i]) >= point_count) continue;
                    t.offset[static_cast<std::size_t>(index[i])] =
                        glm::vec3(glm::dmat3(geometric) * glm::dvec3(offset[3 * i], offset[3 * i + 1], offset[3 * i + 2]));
                }
                targets.push_back(std::move(t));
                if (targets.size() >= 64) break;
            }
        }

        // Corners per material, each unique corner one vertex.
        struct Part {
            std::vector<Corner> vertices;
            std::unordered_map<Corner, std::uint32_t, CornerHash> lookup;
            std::vector<std::uint32_t> indices;
        };
        std::map<std::size_t, Part> parts;
        std::vector<std::size_t> polygon;
        std::vector<glm::dvec3> where;
        std::vector<std::array<std::size_t, 3>> triangles;
        std::size_t poly = 0, made = 0;
        for (std::size_t c = 0; c < polygon_index.size(); ++c) {
            polygon.push_back(c);
            if (polygon_index[c] >= 0) continue;
            // The polygon ends at a negative index (bit-inverted).
            if (polygon.size() >= 3) {
                std::size_t material = 0;
                if (!all_same && poly < material_of_polygon.size() && material_of_polygon[poly] >= 0) material = static_cast<std::size_t>(material_of_polygon[poly]);
                else if (all_same && !material_of_polygon.empty() && material_of_polygon[0] >= 0) material = static_cast<std::size_t>(material_of_polygon[0]);
                Part& part = parts[material];
                where.clear();
                std::vector<std::uint32_t> corner_vertex;
                bool usable = true;
                for (const std::size_t k : polygon) {
                    std::int64_t point = polygon_index[k];
                    if (point < 0) point = ~point;
                    if (static_cast<std::size_t>(point) >= point_count) {
                        usable = false;
                        break;
                    }
                    const std::size_t pt = static_cast<std::size_t>(point);
                    const glm::dvec3 position = glm::dvec3(geometric * glm::dvec4(points[3 * pt], points[3 * pt + 1], points[3 * pt + 2], 1.0));
                    where.push_back(position);
                    Corner corner{static_cast<std::uint32_t>(pt), glm::vec3(0.0f), glm::vec2(0.0f)};
                    std::size_t e = 0;
                    if (normals.usable() && normals.at(poly, k, pt, e)) {
                        glm::dvec3 n = geometric_normals * glm::dvec3(normals.values[3 * e], normals.values[3 * e + 1], normals.values[3 * e + 2]);
                        if (glm::length(n) > 0.0) corner.normal = glm::vec3(glm::normalize(n));
                    }
                    if (uvs.usable() && uvs.at(poly, k, pt, e)) {
                        corner.uv = glm::vec2(static_cast<float>(uvs.values[2 * e]), static_cast<float>(1.0 - uvs.values[2 * e + 1]));
                    }
                    if (uvs2.usable() && uvs2.at(poly, k, pt, e)) {
                        corner.uv2 = glm::vec2(static_cast<float>(uvs2.values[2 * e]), static_cast<float>(1.0 - uvs2.values[2 * e + 1]));
                    }
                    const auto [it, inserted] = part.lookup.emplace(corner, static_cast<std::uint32_t>(part.vertices.size()));
                    if (inserted) {
                        part.vertices.push_back(corner);
                        if (++made > max_vertices_) bad("it has more than " + std::to_string(max_vertices_) + " vertices");
                    }
                    corner_vertex.push_back(it->second);
                }
                if (usable) {
                    triangles.clear();
                    triangulate(where, triangles);
                    for (const auto& t : triangles) part.indices.insert(part.indices.end(), {corner_vertex[t[0]], corner_vertex[t[1]], corner_vertex[t[2]]});
                }
            }
            polygon.clear();
            ++poly;
        }
        if (parts.empty()) return;

        json primitives = json::array();
        for (auto& [material, part] : parts) {
            if (part.indices.empty()) continue;
            std::vector<float> position, normal, uv, uv2;
            bool has_normals = normals.usable(), has_uvs = uvs.usable(), has_uvs2 = has_uvs && uvs2.usable();
            for (const Corner& c : part.vertices) {
                const glm::dvec3 p = glm::dvec3(geometric * glm::dvec4(points[3 * c.point], points[3 * c.point + 1], points[3 * c.point + 2], 1.0));
                position.insert(position.end(), {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)});
                normal.insert(normal.end(), {c.normal.x, c.normal.y, c.normal.z});
                uv.insert(uv.end(), {c.uv.x, c.uv.y});
                uv2.insert(uv2.end(), {c.uv2.x, c.uv2.y});
                if (glm::length(c.normal) == 0.0f) has_normals = false;
            }
            json attributes = {{"POSITION", w_.floats(position, 3, "VEC3", true)}};
            if (has_normals) attributes["NORMAL"] = w_.floats(normal, 3, "VEC3");
            if (has_uvs) attributes["TEXCOORD_0"] = w_.floats(uv, 2, "VEC2");
            if (has_uvs2) attributes["TEXCOORD_1"] = w_.floats(uv2, 2, "VEC2");
            if (skinned) {
                std::vector<std::uint16_t> joint;
                std::vector<float> weight;
                for (const Corner& c : part.vertices) {
                    auto list = influence[c.point];
                    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                    if (list.size() > 4) list.resize(4);
                    float sum = 0.0f;
                    for (const auto& e : list) sum += e.second;
                    for (std::size_t k = 0; k < 4; ++k) {
                        joint.push_back(k < list.size() ? list[k].first : 0);
                        weight.push_back(k < list.size() && sum > 0.0f ? list[k].second / sum : (k == 0 && list.empty() ? 1.0f : 0.0f));
                    }
                }
                attributes["JOINTS_0"] = w_.joints(joint);
                attributes["WEIGHTS_0"] = w_.floats(weight, 4, "VEC4");
            }
            json primitive = {{"attributes", attributes}, {"indices", w_.indices(part.indices)}, {"mode", 4}};
            if (material < model_materials.size()) primitive["material"] = material_index(model_materials[material]);
            if (!targets.empty()) {
                json list = json::array();
                for (const Target& t : targets) {
                    std::vector<float> delta;
                    for (const Corner& c : part.vertices) delta.insert(delta.end(), {t.offset[c.point].x, t.offset[c.point].y, t.offset[c.point].z});
                    list.push_back({{"POSITION", w_.floats(delta, 3, "VEC3", true)}});
                }
                primitive["targets"] = list;
            }
            primitives.push_back(primitive);
        }
        if (primitives.empty()) return;
        json mesh = {{"name", plain_name(m->text_at(1))}, {"primitives", primitives}};
        if (!targets.empty()) {
            json names = json::array(), weights = json::array();
            for (const Target& t : targets) {
                names.push_back(t.name);
                weights.push_back(t.weight);
            }
            mesh["extras"]["targetNames"] = names;
            mesh["weights"] = weights;
            Morphs& morphs = morphs_[node_of_.at(model)];
            for (const Target& t : targets) {
                morphs.channels.push_back(t.channel);
                morphs.rest.push_back(t.weight);
            }
        }
        w_.doc["meshes"].push_back(mesh);
        json& node = w_.doc["nodes"][node_of_.at(model)];
        node["mesh"] = w_.doc["meshes"].size() - 1;
        if (skinned) {
            std::vector<float> matrices;
            for (const glm::dmat4& ib : inverse_bind) {
                for (int c = 0; c < 4; ++c) {
                    for (int r = 0; r < 4; ++r) matrices.push_back(static_cast<float>(ib[c][r]));
                }
            }
            json joints = json::array();
            for (const std::int64_t b : joint_models) joints.push_back(node_of_.at(b));
            w_.doc["skins"].push_back({{"joints", joints}, {"inverseBindMatrices", w_.floats(matrices, 16, "MAT4")}});
            node["skin"] = w_.doc["skins"].size() - 1;
        }
    }

    // A skeleton that bends no mesh (a rig exported on its own, an animation file's bones): its bones
    // go into a skin of their own that no mesh uses, so they come in as bones all the same. Skeletons
    // with a bound mesh keep the skin their clusters give.
    void bare_skeletons(const std::vector<std::int64_t>& ordered) {
        const auto is_bone = [&](std::int64_t id) {
            const std::string kind = class_of(objects_.at(id));
            return kind == "LimbNode" || kind == "Limb" || kind == "Root";
        };
        std::set<std::size_t> bound;
        for (const json& skin : w_.doc.value("skins", json::array())) {
            for (const json& j : skin.value("joints", json::array())) bound.insert(j.get<std::size_t>());
        }
        for (const std::int64_t top : ordered) {
            if (!is_bone(top) || (parent_model(top) != 0 && is_bone(parent_model(top)))) continue;
            std::vector<std::int64_t> bones;  // the skeleton below `top`, parents first
            bool any_bound = false;
            const std::function<void(std::int64_t)> collect = [&](std::int64_t id) {
                if (bones.size() >= 100000) return;
                bones.push_back(id);
                any_bound = any_bound || bound.count(node_of_.at(id));
                for (const std::int64_t c : child_models(id)) {
                    if (is_bone(c) && node_of_.count(c) && node_of_.at(c) > node_of_.at(id)) collect(c);
                }
            };
            collect(top);
            if (any_bound) continue;
            json joints = json::array();
            for (const std::int64_t b : bones) joints.push_back(node_of_.at(b));
            w_.doc["skins"].push_back({{"joints", joints}, {"name", plain_name(objects_.at(top)->text_at(1))}});
        }
    }

    // ---- Materials and pictures ------------------------------------------------------------------

    std::size_t material_index(std::int64_t id) {
        if (auto it = material_of_.find(id); it != material_of_.end()) return it->second;
        const Node* m = object(id);
        const Properties p(m, &templates_["Material"]);
        glm::dvec3 diffuse = p.vec3("DiffuseColor", p.vec3("Diffuse", glm::dvec3(0.8)));
        diffuse *= p.number("DiffuseFactor", 1.0);
        double opacity = 1.0;
        if (p.find("Opacity")) opacity = p.number("Opacity", 1.0);
        else if (p.find("TransparencyFactor")) opacity = 1.0 - p.number("TransparencyFactor", 0.0) * glm::length(p.vec3("TransparentColor", glm::dvec3(1.0))) / std::sqrt(3.0);
        opacity = std::clamp(opacity, 0.0, 1.0);
        // Blender writes shininess as (1 - roughness)^2 * 100; other programs' exponents land near it.
        const double shininess = std::clamp(p.number("ShininessExponent", p.number("Shininess", 20.0)), 0.0, 100.0);
        const double roughness = std::clamp(1.0 - std::sqrt(shininess / 100.0), 0.05, 1.0);
        json material = {{"name", plain_name(m->text_at(1))},
                         {"pbrMetallicRoughness",
                          {{"baseColorFactor", {std::clamp(diffuse.x, 0.0, 1.0), std::clamp(diffuse.y, 0.0, 1.0), std::clamp(diffuse.z, 0.0, 1.0), opacity}},
                           {"metallicFactor", 0.0},
                           {"roughnessFactor", roughness}}}};
        const glm::dvec3 emission = p.vec3("EmissiveColor", glm::dvec3(0.0)) * p.number("EmissiveFactor", 1.0);
        if (emission.x > 0.0 || emission.y > 0.0 || emission.z > 0.0) {
            material["emissiveFactor"] = {std::clamp(emission.x, 0.0, 1.0), std::clamp(emission.y, 0.0, 1.0), std::clamp(emission.z, 0.0, 1.0)};
        }
        if (opacity < 0.999) material["alphaMode"] = "BLEND";
        // Pictures linked to the material's properties.
        if (auto it = children_.find(id); it != children_.end()) {
            for (const Link& l : it->second) {
                const Node* t = object(l.child);
                if (!t || t->name != "Texture") continue;
                const std::string& what = l.property;
                if (what == "DiffuseColor" || what == "Diffuse" || what == "Maya|baseColor" || what == "base_color" || what == "Maya|TEX_color_map") {
                    if (const auto texture = texture_index(l.child)) {
                        material["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", *texture}};
                        if (what != "Maya|baseColor") material["pbrMetallicRoughness"]["baseColorFactor"] = {1.0, 1.0, 1.0, opacity};
                    }
                } else if (what == "NormalMap" || what == "Maya|normalCamera" || what == "Maya|TEX_normal_map") {
                    if (const auto texture = texture_index(l.child)) material["normalTexture"] = {{"index", *texture}};
                } else if (what == "EmissiveColor" || what == "Maya|emissionColor") {
                    if (const auto texture = texture_index(l.child)) {
                        material["emissiveTexture"] = {{"index", *texture}};
                        if (!material.contains("emissiveFactor")) material["emissiveFactor"] = {1.0, 1.0, 1.0};
                    }
                } else if (what == "TransparentColor" || what == "TransparencyFactor") {
                    material["alphaMode"] = "BLEND";
                }
            }
        }
        w_.doc["materials"].push_back(material);
        material_of_[id] = w_.doc["materials"].size() - 1;
        return material_of_[id];
    }

    std::optional<std::size_t> texture_index(std::int64_t id) {
        if (auto it = texture_of_.find(id); it != texture_of_.end()) return it->second;
        std::optional<std::size_t> result;
        const Node* t = object(id);
        Bytes bytes;
        std::string label = plain_name(t->text_at(1));
        // Embedded in the file's video, if it is.
        for (const std::int64_t video : linked_below(id, "Video")) {
            const Node* v = object(video);
            if (const Node* content = v->child("Content"); content && !content->props.empty() && !content->props[0].text.empty()) {
                bytes.assign(content->props[0].text.begin(), content->props[0].text.end());
            }
        }
        if (bytes.empty()) {
            std::vector<std::string> names;
            for (const char* key : {"RelativeFilename", "FileName", "Filename"}) {
                std::string name = text_of(t->child(key));
                for (char& ch : name) {
                    if (ch == '\\') ch = '/';
                }
                if (name.empty()) continue;
                const std::size_t slash = name.find_last_of('/');
                if (std::string(key) == "RelativeFilename") names.push_back(name);
                names.push_back(slash == std::string::npos ? name : name.substr(slash + 1));
            }
            std::string why;
            for (const std::string& name : names) {
                if (!load_) break;
                try {
                    bytes = load_(name);
                    label = name;
                    break;
                } catch (const std::exception& e) {
                    why = e.what();
                }
            }
            if (bytes.empty()) {
                warn("skipped a texture: " + (names.empty() ? std::string("it names no picture") : "'" + names.front() + "' could not be read" + (why.empty() ? "" : " (" + why + ")")));
            }
        }
        if (!bytes.empty()) {
            const std::size_t view = w_.view(bytes.data(), bytes.size());
            const bool png = bytes.size() > 4 && bytes[0] == 0x89 && bytes[1] == 'P';
            w_.doc["images"].push_back({{"bufferView", view}, {"mimeType", png ? "image/png" : "image/jpeg"}, {"name", label}});
            const Properties p(t, nullptr);
            const int wrap = static_cast<int>(p.number("WrapModeU", 0.0)) == 1 ? 33071 : 10497;
            w_.doc["samplers"].push_back({{"wrapS", wrap}, {"wrapT", wrap}});
            w_.doc["textures"].push_back({{"source", w_.doc["images"].size() - 1}, {"sampler", w_.doc["samplers"].size() - 1}});
            result = w_.doc["textures"].size() - 1;
        }
        texture_of_[id] = result;
        return result;
    }

    // ---- Animation -------------------------------------------------------------------------------

    struct Curve {
        std::vector<double> time;  // seconds
        std::vector<double> value;
        double at(double t) const {
            if (time.empty()) return 0.0;
            if (t <= time.front()) return value.front();
            if (t >= time.back()) return value.back();
            const std::size_t i = static_cast<std::size_t>(std::upper_bound(time.begin(), time.end(), t) - time.begin());
            const double a = time[i - 1], b = time[i];
            const double f = b > a ? (t - a) / (b - a) : 0.0;
            return value[i - 1] + (value[i] - value[i - 1]) * f;
        }
    };

    // The curve below an animation curve node on `property` (d|X, d|DeformPercent, ...), in seconds from
    // the file's zero; null if there is none or it holds no usable keys.
    const Curve* read_curve(std::int64_t node_id, const char* property, std::vector<std::unique_ptr<Curve>>& curves) const {
        const auto it = children_.find(node_id);
        if (it == children_.end()) return nullptr;
        for (const Link& l : it->second) {
            const Node* c = object(l.child);
            if (!c || c->name != "AnimationCurve" || l.property != property) continue;
            const std::vector<std::int64_t> times = ints_of(c->child("KeyTime"));
            std::vector<double> values = reals_of(c->child("KeyValueFloat"));
            if (values.empty()) values = reals_of(c->child("KeyValueDouble"));
            if (times.empty() || values.size() != times.size()) continue;
            auto curve = std::make_unique<Curve>();
            for (std::size_t k = 0; k < times.size(); ++k) {
                const double t = static_cast<double>(times[k]) / ticks_per_second_;
                if (!std::isfinite(values[k]) || (!curve->time.empty() && t < curve->time.back())) continue;
                curve->time.push_back(t);
                curve->value.push_back(values[k]);
            }
            if (curve->time.empty()) continue;
            curves.push_back(std::move(curve));
            return curves.back().get();
        }
        return nullptr;
    }

    void animations() {
        std::vector<std::int64_t> stacks;
        for (const auto& [id, o] : objects_) {
            if (o->name == "AnimationStack") stacks.push_back(id);
        }
        std::sort(stacks.begin(), stacks.end());
        for (const std::int64_t stack : stacks) {
            const Properties sp(object(stack), nullptr);
            double start = sp.number("LocalStart", sp.number("ReferenceStart", 0.0)) / ticks_per_second_;
            // Per model, its three channels' curves (X, Y, Z each) and the node's defaults.
            struct Animated {
                std::array<std::array<const Curve*, 3>, 3> curves{};  // [t/r/s][x/y/z]
                std::array<glm::dvec3, 3> fallback{};
                std::array<bool, 3> has{};
                bool any = false;
            };
            std::map<std::int64_t, Animated> moved;
            std::map<std::int64_t, const Curve*> deform;  // shape key channel -> its weight in percent
            std::vector<std::unique_ptr<Curve>> curves;
            const std::vector<std::int64_t> layers = linked_below(stack, "AnimationLayer");
            if (layers.size() > 1) warn("used only the first layer of animations with several layers");
            if (layers.empty()) continue;
            for (const std::int64_t node_id : linked_below(layers.front(), "AnimationCurveNode")) {
                // Which model property it drives.
                int channel = -1;
                std::int64_t model = 0, shape_channel = 0;
                if (auto it = parents_.find(node_id); it != parents_.end()) {
                    for (const Link& l : it->second) {
                        const Node* o = object(l.parent);
                        if (!o || o->name != "Model") {
                            if (o && o->name == "Deformer" && l.property == "DeformPercent") shape_channel = l.parent;
                            continue;
                        }
                        if (l.property == "Lcl Translation") channel = 0;
                        else if (l.property == "Lcl Rotation") channel = 1;
                        else if (l.property == "Lcl Scaling") channel = 2;
                        else continue;
                        model = l.parent;
                    }
                }
                if (shape_channel != 0) {
                    if (const Curve* c = read_curve(node_id, "d|DeformPercent", curves)) deform[shape_channel] = c;
                    continue;
                }
                if (channel < 0 || !node_of_.count(model)) continue;
                Animated& a = moved[model];
                const Properties np(object(node_id), &templates_["AnimationCurveNode"]);
                const Properties& mp = model_props_.at(model);
                const Channels rest = rest_channels(mp);
                const glm::dvec3 rest_value = channel == 0 ? rest.t : channel == 1 ? rest.r : rest.s;
                a.fallback[static_cast<std::size_t>(channel)] =
                    glm::dvec3(np.number("d|X", rest_value.x), np.number("d|Y", rest_value.y), np.number("d|Z", rest_value.z));
                a.has[static_cast<std::size_t>(channel)] = true;
                for (int axis = 0; axis < 3; ++axis) {
                    if (const Curve* c = read_curve(node_id, axis == 0 ? "d|X" : axis == 1 ? "d|Y" : "d|Z", curves)) {
                        a.curves[static_cast<std::size_t>(channel)][static_cast<std::size_t>(axis)] = c;
                        a.any = true;
                    }
                }
            }
            // Times run from the take's start. A start after every key (written in the other time base,
            // as Blender's 'ktime' option does) means none: the take starts at its first key.
            double first = std::numeric_limits<double>::infinity(), last = -first;
            for (const auto& c : curves) {
                first = std::min(first, c->time.front());
                last = std::max(last, c->time.back());
            }
            if (curves.empty()) continue;
            if (last < start) start = first;
            if (last - start > kLongestAnimation) {
                warn("skipped animation '" + plain_name(object(stack)->text_at(1)) + "': it runs longer than an hour");
                continue;
            }
            json channels = json::array(), samplers = json::array();
            std::size_t keys = 0;
            for (auto& [model, a] : moved) {
                if (!a.any) continue;
                const Properties& mp = model_props_.at(model);
                const Channels rest = rest_channels(mp);
                // A channel's own value where it has no curve: its curve node's, else the model's at rest.
                std::array<glm::dvec3, 3> base{rest.t, rest.r, rest.s};
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    if (a.has[ch]) base[ch] = a.fallback[ch];
                }
                std::set<double> times;
                for (const auto& channel : a.curves) {
                    for (const Curve* c : channel) {
                        if (c) times.insert(c->time.begin(), c->time.end());
                    }
                }
                std::vector<float> input, translation, rotation, scale;
                glm::dquat previous(1.0, 0.0, 0.0, 0.0);
                for (const double t : times) {
                    if (t < start) continue;
                    Channels c{base[0], base[1], base[2]};
                    for (std::size_t ax = 0; ax < 3; ++ax) {
                        if (a.curves[0][ax]) c.t[static_cast<int>(ax)] = a.curves[0][ax]->at(t);
                        if (a.curves[1][ax]) c.r[static_cast<int>(ax)] = a.curves[1][ax]->at(t);
                        if (a.curves[2][ax]) c.s[static_cast<int>(ax)] = a.curves[2][ax]->at(t);
                    }
                    Decomposed d = decompose(world_fix(model) * local_matrix(mp, c) * post_fix(model));
                    if (glm::dot(d.r, previous) < 0.0) d.r = -d.r;
                    previous = d.r;
                    input.push_back(static_cast<float>(t - start));
                    translation.insert(translation.end(), {static_cast<float>(d.t.x), static_cast<float>(d.t.y), static_cast<float>(d.t.z)});
                    rotation.insert(rotation.end(), {static_cast<float>(d.r.x), static_cast<float>(d.r.y), static_cast<float>(d.r.z), static_cast<float>(d.r.w)});
                    scale.insert(scale.end(), {static_cast<float>(d.s.x), static_cast<float>(d.s.y), static_cast<float>(d.s.z)});
                }
                if (input.empty()) continue;
                keys += input.size();
                if (keys > 4'000'000) bad("its animations have more than 4 million keys");
                const std::size_t in = w_.floats(input, 1, "SCALAR", true);
                const std::array<std::pair<const char*, std::size_t>, 3> outputs{
                    std::pair<const char*, std::size_t>{"translation", w_.floats(translation, 3, "VEC3")},
                    {"rotation", w_.floats(rotation, 4, "VEC4")},
                    {"scale", w_.floats(scale, 3, "VEC3")}};
                for (const auto& [path, out] : outputs) {
                    samplers.push_back({{"input", in}, {"output", out}, {"interpolation", "LINEAR"}});
                    channels.push_back({{"sampler", samplers.size() - 1}, {"target", {{"node", node_of_.at(model)}, {"path", path}}}});
                }
            }
            // Shape key weights: every target of a mesh per key, the unanimated ones at their own weight.
            for (const auto& [node, morphs] : morphs_) {
                std::set<double> times;
                bool any = false;
                for (const std::int64_t ch : morphs.channels) {
                    if (const auto it = deform.find(ch); it != deform.end()) {
                        times.insert(it->second->time.begin(), it->second->time.end());
                        any = true;
                    }
                }
                if (!any) continue;
                std::vector<float> input, weights;
                for (const double t : times) {
                    if (t < start) continue;
                    input.push_back(static_cast<float>(t - start));
                    for (std::size_t k = 0; k < morphs.channels.size(); ++k) {
                        const auto it = deform.find(morphs.channels[k]);
                        weights.push_back(it == deform.end() ? morphs.rest[k] : static_cast<float>(std::clamp(it->second->at(t) / 100.0, 0.0, 1.0)));
                    }
                }
                if (input.empty()) continue;
                keys += input.size();
                if (keys > 4'000'000) bad("its animations have more than 4 million keys");
                samplers.push_back({{"input", w_.floats(input, 1, "SCALAR", true)}, {"output", w_.floats(weights, 1, "SCALAR")}, {"interpolation", "LINEAR"}});
                channels.push_back({{"sampler", samplers.size() - 1}, {"target", {{"node", node}, {"path", "weights"}}}});
            }
            if (channels.empty()) continue;
            w_.doc["animations"].push_back({{"name", plain_name(object(stack)->text_at(1))}, {"channels", channels}, {"samplers", samplers}});
        }
    }

    const BufferLoader& load_;
    std::size_t max_vertices_;
    const Node* objects_node_ = nullptr;
    const Node* connections_node_ = nullptr;
    const Node* definitions_ = nullptr;
    Properties settings_;
    std::map<std::int64_t, const Node*> objects_;
    std::unordered_map<std::int64_t, std::vector<Link>> children_, parents_;
    std::map<std::string, Properties> templates_;
    std::vector<std::int64_t> models_;
    std::map<std::int64_t, Properties> model_props_;
    std::map<std::int64_t, std::size_t> node_of_;
    std::map<std::int64_t, std::size_t> material_of_;
    std::map<std::int64_t, std::optional<std::size_t>> texture_of_;
    glm::dmat4 axes_{1.0};
    double ticks_per_second_ = kTicksPerSecondV7;
    std::map<std::int64_t, glm::dmat4> post_fix_;  // turns a light or camera from FBX's axes to glTF's
    json lights_ = json::array();
    struct Morphs {
        std::vector<std::int64_t> channels;  // the mesh's shape key channels, in target order
        std::vector<float> rest;             // their weights when not animated
    };
    std::map<std::size_t, Morphs> morphs_;  // by glTF node
    GltfWriter w_;
    std::vector<std::string> warnings_;
};

}  // namespace

ImportResult import_fbx(const std::vector<std::uint8_t>& file, const BufferLoader& load_file, std::size_t max_vertices,
                        const std::string& animation, const std::vector<RigBone>* rig, const RigOptions* rig_options) {
    const std::vector<Node> top = Parser(file).read();
    Translator translator(top, load_file, max_vertices);
    const Bytes glb = translator.translate();
    ImportResult result = import_gltf(glb, nullptr, max_vertices, animation, rig, rig_options);
    for (const std::string& w : translator.warnings()) result.warnings.insert(result.warnings.begin(), w);
    return result;
}

}  // namespace shapeword::io
