// 3MF, the 3D Manufacturing Format slicers (PrusaSlicer, Bambu Studio, Cura, OrcaSlicer) and CAD
// programs exchange: a zip holding an XML model. Written with each object as its own part with its
// name and color; read with its parts, colors (base materials and color groups), components and
// build transforms, also the production extension's separate model files (Bambu Studio, OrcaSlicer), and
// the filament colors slicers keep beside the model: per part, and painted on by hand.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <nlohmann/json.hpp>

#include "numbers.hpp"
#include "palette.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/io/zip.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::io {
namespace {

[[noreturn]] void bad(const std::string& what) {
    throw std::invalid_argument(what);
}

constexpr const char* kCore = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02";
constexpr const char* kMaterial = "http://schemas.microsoft.com/3dmanufacturing/material/2015/02";
constexpr const char* kModelRelation = "http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel";
constexpr std::size_t kMaxModelBytes = 512u << 20;
constexpr std::size_t kMaxModelFiles = 256;
constexpr std::uint64_t kMaxPlacements = 100'000;  // parts placed through build items and components

float unit_meters(std::string_view unit) {
    if (unit.empty() || unit == "millimeter") return 0.001f;
    if (unit == "micron") return 1e-6f;
    if (unit == "centimeter") return 0.01f;
    if (unit == "meter") return 1.0f;
    if (unit == "inch") return 0.0254f;
    if (unit == "foot") return 0.3048f;
    bad("the 3MF model has an unknown unit '" + std::string(unit.substr(0, 40)) + "'");
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// ---------------------------------------------------------------- a small XML reader
// Enough XML for 3MF: elements, attributes, comments, processing instructions and CDATA; the five
// named entities and character references. A DOCTYPE (3MF forbids them, and entity definitions are
// how XML files blow up) is refused. Namespace prefixes are dropped: 3MF's element names do not clash.
struct XmlAttribute {
    std::string_view name;  // without its prefix
    std::string_view value;
};

std::string_view local_name(std::string_view name) {
    const std::size_t colon = name.rfind(':');
    return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

void append_utf8(std::string& out, std::uint32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

std::string decode_entities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        const std::size_t semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 12) bad("the 3MF model has a broken '&' in an attribute");
        const std::string_view e = s.substr(i + 1, semi - i - 1);
        if (e == "lt") out.push_back('<');
        else if (e == "gt") out.push_back('>');
        else if (e == "amp") out.push_back('&');
        else if (e == "quot") out.push_back('"');
        else if (e == "apos") out.push_back('\'');
        else if (e.size() >= 2 && e[0] == '#') {
            const bool hex = e[1] == 'x' || e[1] == 'X';
            std::uint32_t c = 0;
            const std::string_view digits = e.substr(hex ? 2 : 1);
            const auto r = std::from_chars(digits.data(), digits.data() + digits.size(), c, hex ? 16 : 10);
            if (r.ec != std::errc() || r.ptr != digits.data() + digits.size() || c == 0 || c > 0x10FFFF) {
                bad("the 3MF model has a broken character reference");
            }
            append_utf8(out, c);
        } else {
            bad("the 3MF model uses an unknown entity '&" + std::string(e) + ";'");
        }
        i = semi;
    }
    return out;
}

template <typename Start, typename End>
void parse_xml(std::string_view text, const char* what, Start&& on_start, End&& on_end) {
    std::vector<std::string_view> open;
    std::vector<XmlAttribute> attributes;
    std::deque<std::string> decoded;  // values with entities, alive while their element is handled
    std::size_t at = 0;
    const auto fail = [&](const char* why) { bad(std::string(what) + " is not valid XML: " + why); };
    const auto skip_space = [&] {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\n' || text[at] == '\r')) ++at;
    };
    const auto skip_to = [&](std::string_view end) {
        const std::size_t found = text.find(end, at);
        if (found == std::string_view::npos) fail("it ends inside a comment or declaration");
        at = found + end.size();
    };
    const auto name_end = [&] {
        std::size_t e = at;
        while (e < text.size() && text[e] != ' ' && text[e] != '\t' && text[e] != '\n' && text[e] != '\r' && text[e] != '/' &&
               text[e] != '>' && text[e] != '=') {
            ++e;
        }
        return e;
    };
    bool seen_root = false;
    while (true) {
        const std::size_t lt = text.find('<', at);
        if (lt == std::string_view::npos) break;
        at = lt + 1;
        if (text.substr(at, 1) == "?") {
            skip_to("?>");
        } else if (text.substr(at, 3) == "!--") {
            skip_to("-->");
        } else if (text.substr(at, 8) == "![CDATA[") {
            skip_to("]]>");
        } else if (text.substr(at, 1) == "!") {
            fail("document type declarations are not allowed in 3MF");
        } else if (text.substr(at, 1) == "/") {
            ++at;
            const std::size_t e = name_end();
            const std::string_view name = text.substr(at, e - at);
            at = e;
            skip_space();
            if (at >= text.size() || text[at] != '>') fail("a closing tag is not closed");
            ++at;
            if (open.empty() || open.back() != name) fail("a closing tag does not match the open one");
            open.pop_back();
            on_end(local_name(name));
        } else {
            const std::size_t e = name_end();
            const std::string_view name = text.substr(at, e - at);
            if (name.empty()) fail("a tag has no name");
            at = e;
            attributes.clear();
            decoded.clear();
            bool closed = false;
            while (true) {
                skip_space();
                if (at >= text.size()) fail("it ends inside a tag");
                if (text[at] == '>') {
                    ++at;
                    break;
                }
                if (text[at] == '/') {
                    if (at + 1 >= text.size() || text[at + 1] != '>') fail("a '/' inside a tag");
                    at += 2;
                    closed = true;
                    break;
                }
                const std::size_t ae = name_end();
                const std::string_view attribute = text.substr(at, ae - at);
                if (attribute.empty()) fail("a broken attribute");
                at = ae;
                skip_space();
                if (at >= text.size() || text[at] != '=') fail("an attribute without '='");
                ++at;
                skip_space();
                if (at >= text.size() || (text[at] != '"' && text[at] != '\'')) fail("an attribute value without quotes");
                const char quote = text[at++];
                const std::size_t ve = text.find(quote, at);
                if (ve == std::string_view::npos) fail("an attribute value is not closed");
                std::string_view value = text.substr(at, ve - at);
                if (value.find('<') != std::string_view::npos) fail("a '<' inside an attribute value");
                if (value.find('&') != std::string_view::npos) value = decoded.emplace_back(decode_entities(value));
                at = ve + 1;
                attributes.push_back({local_name(attribute), value});
            }
            if (open.empty()) {
                if (seen_root) fail("there is more than one root element");
                seen_root = true;
            }
            if (open.size() >= 64) fail("elements are nested too deeply");
            on_start(local_name(name), attributes, open.size());
            if (closed) {
                on_end(local_name(name));
            } else {
                open.push_back(name);
            }
        }
    }
    if (!open.empty()) fail("it ends before all elements are closed");
    if (!seen_root) fail("it has no elements");
}

std::string_view attribute(const std::vector<XmlAttribute>& attributes, std::string_view name) {
    for (const XmlAttribute& a : attributes) {
        if (a.name == name) return a.value;
    }
    return {};
}

float number_of(std::string_view w, const char* what) {
    while (!w.empty() && (w.front() == ' ' || w.front() == '\t' || w.front() == '\n' || w.front() == '\r')) w.remove_prefix(1);
    while (!w.empty() && (w.back() == ' ' || w.back() == '\t' || w.back() == '\n' || w.back() == '\r')) w.remove_suffix(1);
    if (!w.empty() && w.front() == '+') w.remove_prefix(1);
    float v = 0.0f;
    const auto r = parse_real(w.data(), w.data() + w.size(), v);
    if (w.empty() || r.ec != std::errc() || r.ptr != w.data() + w.size() || !std::isfinite(v)) {
        bad("the 3MF model has '" + std::string(w.substr(0, 40)) + "' where a " + what + " should be");
    }
    return v;
}

// A non-negative whole number; `fallback` when the attribute is absent.
std::uint32_t index_of(std::string_view w, const char* what, std::uint32_t fallback = UINT32_MAX) {
    if (w.empty()) return fallback;
    std::uint32_t v = 0;
    const auto r = std::from_chars(w.data(), w.data() + w.size(), v);
    if (r.ec != std::errc() || r.ptr != w.data() + w.size()) bad("the 3MF model has '" + std::string(w.substr(0, 40)) + "' where " + what + " should be");
    return v;
}

// A 3MF transform: twelve numbers, rows m00 m01 m02 / m10 .. / m20 .. / m30 m31 m32, applied to
// row vectors (x' = x m00 + y m10 + z m20 + m30). `meters` scales the translation.
glm::mat4 transform_of(std::string_view text, float meters) {
    glm::mat4 m(1.0f);
    if (text.empty()) return m;
    float v[12];
    for (int i = 0; i < 12; ++i) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\n' || text.front() == '\r')) text.remove_prefix(1);
        std::size_t e = 0;
        while (e < text.size() && text[e] != ' ' && text[e] != '\t' && text[e] != '\n' && text[e] != '\r') ++e;
        if (e == 0) bad("a 3MF transform needs 12 numbers");
        v[i] = number_of(text.substr(0, e), "transform number");
        text.remove_prefix(e);
    }
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 3; ++col) m[row][col] = v[row * 3 + col] * (row == 3 ? meters : 1.0f);
    }
    return m;
}

// "#RRGGBB" or "#RRGGBBAA", sRGB, to linear RGB and alpha.
glm::vec4 color_of(std::string_view text) {
    if (text.size() != 7 && text.size() != 9) bad("the 3MF model has a color '" + std::string(text.substr(0, 20)) + "' that is not #RRGGBB or #RRGGBBAA");
    if (text[0] != '#') bad("the 3MF model has a color '" + std::string(text.substr(0, 20)) + "' that does not begin with '#'");
    float channel[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        std::uint32_t v = 0;
        const auto r = std::from_chars(text.data() + 1 + i, text.data() + 3 + i, v, 16);
        if (r.ec != std::errc() || r.ptr != text.data() + 3 + i) bad("the 3MF model has a color '" + std::string(text) + "' with a digit that is not hex");
        channel[i / 2] = static_cast<float>(v) / 255.0f;
    }
    return {srgb_to_linear(channel[0]), srgb_to_linear(channel[1]), srgb_to_linear(channel[2]), channel[3]};
}

// ---------------------------------------------------------------- the model
constexpr std::uint32_t kNone = UINT32_MAX;

struct Component {
    std::uint32_t object = kNone;
    std::string path;  // another model file of the package (production extension), or empty
    glm::mat4 transform{1.0f};
};

struct ModelObject {
    std::string name;
    bool skipped = false;  // a support or "other" object, not part of the print
    std::vector<glm::vec3> positions;  // in meters
    std::vector<std::uint32_t> triangles;
    std::vector<std::uint32_t> property;  // per triangle its property group and index (two entries), or empty
    std::uint32_t pid = kNone, pindex = 0;
    std::map<std::uint32_t, std::string> paint;  // triangles painted in a slicer, as it writes them
    std::vector<Component> components;
};

struct ModelFile {
    std::map<std::uint32_t, ModelObject> objects;
    std::map<std::uint32_t, std::vector<glm::vec4>> colors;  // base materials and color groups
    std::set<std::uint32_t> textures;                         // texture coordinate groups
    std::vector<Component> build;
    std::vector<std::string> required;  // requiredextensions
};

class Package {
public:
    Package(const std::vector<std::uint8_t>& file, std::size_t max_triangles)
        : zip_(file), max_triangles_(max_triangles) {}

    std::string root_path() const {
        if (zip_.contains("_rels/.rels")) {
            const std::vector<std::uint8_t> bytes = zip_.read("_rels/.rels", 1u << 20);
            const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            std::string found;
            parse_xml(
                text, "the package's relationships",
                [&](std::string_view name, const std::vector<XmlAttribute>& a, std::size_t) {
                    if (name == "Relationship" && found.empty() && attribute(a, "Type") == kModelRelation) found = std::string(attribute(a, "Target"));
                },
                [](std::string_view) {});
            if (!found.empty()) return found;
        }
        if (zip_.contains("3D/3dmodel.model")) return "3D/3dmodel.model";
        bad("this is not a 3MF file: it has no 3D model");
    }

    const ModelFile& model(const std::string& path) {
        std::string key = path;
        while (!key.empty() && key.front() == '/') key.erase(key.begin());
        auto found = files_.find(key);
        if (found != files_.end()) return found->second;
        if (files_.size() >= kMaxModelFiles) bad("the 3MF file has more than " + std::to_string(kMaxModelFiles) + " model files");
        if (!zip_.contains(key)) bad("the 3MF file has no model '" + key + "' that one of its parts refers to");
        const std::vector<std::uint8_t> bytes = zip_.read(key, kMaxModelBytes);
        read_bytes_ += bytes.size();
        if (read_bytes_ > kMaxModelBytes * 2) bad("the 3MF file's models are larger than 1 GB");
        ModelFile& m = files_[key];
        parse(m, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), key);
        return m;
    }

    // A small file beside the models, or nothing.
    std::string text(const std::string& path) const {
        if (!zip_.contains(path)) return {};
        const std::vector<std::uint8_t> bytes = zip_.read(path, 32u << 20);
        return std::string(bytes.begin(), bytes.end());
    }

private:
    void parse(ModelFile& m, std::string_view text, const std::string& path) {
        float meters = 0.001f;
        ModelObject* object = nullptr;
        std::vector<glm::vec4>* group = nullptr;
        bool in_build = false;
        std::uint32_t current = kNone;
        parse_xml(
            text, ("the 3MF model '" + path + "'").c_str(),
            [&](std::string_view name, const std::vector<XmlAttribute>& a, std::size_t depth) {
                if (depth == 0) {
                    if (name != "model") bad("the 3MF model '" + path + "' does not begin with <model>");
                    meters = unit_meters(attribute(a, "unit"));
                    const std::string_view required = attribute(a, "requiredextensions");
                    std::size_t i = 0;
                    while (i < required.size()) {
                        while (i < required.size() && required[i] == ' ') ++i;
                        std::size_t e = i;
                        while (e < required.size() && required[e] != ' ') ++e;
                        if (e > i) m.required.emplace_back(required.substr(i, e - i));
                        i = e;
                    }
                    return;
                }
                if (name == "object") {
                    current = index_of(attribute(a, "id"), "an object id");
                    if (current == kNone) bad("the 3MF model has an object without an id");
                    if (m.objects.count(current)) bad("the 3MF model has two objects with id " + std::to_string(current));
                    object = &m.objects[current];
                    object->name = std::string(attribute(a, "name"));
                    const std::string_view type = attribute(a, "type");
                    object->skipped = type == "support" || type == "other";
                    object->pid = index_of(attribute(a, "pid"), "a property id");
                    object->pindex = index_of(attribute(a, "pindex"), "a property index", 0);
                } else if (name == "vertex" && object) {
                    if (object->positions.size() >= 4 * max_triangles_) bad("the 3MF model has more vertices than the limit");
                    object->positions.emplace_back(number_of(attribute(a, "x"), "coordinate") * meters, number_of(attribute(a, "y"), "coordinate") * meters,
                                                   number_of(attribute(a, "z"), "coordinate") * meters);
                } else if (name == "triangle" && object) {
                    if (object->triangles.size() / 3 >= max_triangles_) {
                        bad("the 3MF model has more than " + std::to_string(max_triangles_) + " triangles");
                    }
                    for (const char* v : {"v1", "v2", "v3"}) object->triangles.push_back(index_of(attribute(a, v), "a vertex number", kNone));
                    const std::uint32_t pid = index_of(attribute(a, "pid"), "a property id");
                    const std::uint32_t p1 = index_of(attribute(a, "p1"), "a property index");
                    if (pid != kNone || p1 != kNone) {
                        if (object->property.empty()) object->property.assign(2 * (object->triangles.size() / 3 - 1), kNone);
                        object->property.push_back(pid);
                        object->property.push_back(p1);
                    } else if (!object->property.empty()) {
                        object->property.push_back(kNone);
                        object->property.push_back(kNone);
                    }
                    // Bambu Studio and OrcaSlicer, then PrusaSlicer (slic3rpe:mmu_segmentation).
                    std::string_view paint = attribute(a, "paint_color");
                    if (paint.empty()) paint = attribute(a, "mmu_segmentation");
                    if (!paint.empty()) object->paint.emplace(static_cast<std::uint32_t>(object->triangles.size() / 3 - 1), paint);
                } else if (name == "component" && object) {
                    Component c;
                    c.object = index_of(attribute(a, "objectid"), "an object id", kNone);
                    c.path = std::string(attribute(a, "path"));
                    c.transform = transform_of(attribute(a, "transform"), meters);
                    object->components.push_back(std::move(c));
                } else if (name == "basematerials" || name == "colorgroup") {
                    const std::uint32_t id = index_of(attribute(a, "id"), "a property id", kNone);
                    group = &m.colors[id];
                } else if ((name == "base" || name == "color") && group) {
                    if (group->size() >= 1u << 20) bad("the 3MF model has too many colors");
                    group->push_back(color_of(attribute(a, name == "base" ? "displaycolor" : "color")));
                } else if (name == "texture2dgroup") {
                    m.textures.insert(index_of(attribute(a, "id"), "a property id", kNone));
                } else if (name == "build") {
                    in_build = true;
                } else if (name == "item" && in_build) {
                    if (m.build.size() >= 100'000) bad("the 3MF model has more than 100,000 build items");
                    Component c;
                    c.object = index_of(attribute(a, "objectid"), "an object id", kNone);
                    c.path = std::string(attribute(a, "path"));
                    c.transform = transform_of(attribute(a, "transform"), meters);
                    m.build.push_back(std::move(c));
                }
            },
            [&](std::string_view name) {
                if (name == "object") {
                    if (object && !object->property.empty()) object->property.resize(object->triangles.size() / 3 * 2, kNone);
                    object = nullptr;
                } else if (name == "basematerials" || name == "colorgroup") {
                    group = nullptr;
                } else if (name == "build") {
                    in_build = false;
                }
            });
    }

    ZipReader zip_;
    std::size_t max_triangles_;
    std::map<std::string, ModelFile> files_;
    std::size_t read_bytes_ = 0;
};

// What a slicer keeps beside the model: the colors of its filaments, and which of them each part is printed
// with (counted from 1; 0: not said).
struct SlicerSettings {
    struct Part {
        std::uint32_t id = kNone;                 // the component's object (Bambu Studio, OrcaSlicer)
        std::uint32_t first = kNone, last = 0;    // or a range of triangles (PrusaSlicer)
        std::uint32_t filament = 0;
    };
    struct Of {
        std::uint32_t filament = 0;
        std::vector<Part> parts;
    };
    std::vector<glm::vec4> filaments;
    std::map<std::uint32_t, Of> objects;  // by the build item's object

    std::uint32_t filament_of(std::uint32_t object, std::uint32_t part, std::uint32_t triangle) const {
        const auto found = objects.find(object);
        if (found == objects.end()) return 1;
        for (const Part& p : found->second.parts) {
            if (p.filament != 0 && (p.first != kNone ? triangle >= p.first && triangle <= p.last : p.id == part)) return p.filament;
        }
        return std::max(found->second.filament, 1u);
    }

    glm::vec4 color(std::uint32_t filament) const {
        if (filament >= 1 && filament <= filaments.size()) return filaments[filament - 1];
        // Painted, but the file does not say with what: colors that can be told apart.
        static constexpr const char* kOthers[] = {"#D9D4C8", "#D8432E", "#2F6FB5", "#E9B83A", "#3C8F55", "#7D4C9E", "#E07F2F", "#2B2D31"};
        return color_of(kOthers[(std::max(filament, 1u) - 1) % std::size(kOthers)]);
    }
};

glm::vec4 filament_color(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '"')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '"' || text.back() == '\r')) text.remove_suffix(1);
    return color_of(text);
}

SlicerSettings slicer_settings(const Package& package) {
    SlicerSettings s;
    constexpr std::size_t kMaxFilaments = 256;
    // Bambu Studio and OrcaSlicer: JSON with a list of colors.
    if (const std::string text = package.text("Metadata/project_settings.config"); !text.empty()) {
        const nlohmann::json settings = nlohmann::json::parse(text, nullptr, false);
        if (settings.is_object() && settings.contains("filament_colour") && settings["filament_colour"].is_array()) {
            for (const nlohmann::json& c : settings["filament_colour"]) {
                if (c.is_string() && s.filaments.size() < kMaxFilaments) s.filaments.push_back(filament_color(c.get_ref<const std::string&>()));
            }
        }
    }
    // PrusaSlicer: lines "; key = value"; an extruder without a color of its own has its filament's.
    if (const std::string text = package.text("Metadata/Slic3r_PE.config"); s.filaments.empty() && !text.empty()) {
        const auto list = [&](const std::string& key) {
            std::vector<std::string> values;
            const std::size_t at = text.find("; " + key + " = ");
            if (at == std::string::npos) return values;
            std::size_t from = at + key.size() + 5;
            const std::size_t end = std::min(text.find('\n', from), text.size());
            while (from <= end && values.size() < kMaxFilaments) {
                const std::size_t next = std::min(text.find(';', from), end);
                values.push_back(text.substr(from, next - from));
                from = next + 1;
            }
            return values;
        };
        const std::vector<std::string> extruders = list("extruder_colour"), filaments = list("filament_colour");
        for (std::size_t i = 0; i < std::max(extruders.size(), filaments.size()); ++i) {
            const bool own = i < extruders.size() && extruders[i].find('#') != std::string::npos;
            const std::string& c = own ? extruders[i] : i < filaments.size() ? filaments[i] : extruders[i];
            s.filaments.push_back(c.find('#') != std::string::npos ? filament_color(c) : s.color(static_cast<std::uint32_t>(i + 1)));
        }
    }
    for (const char* path : {"Metadata/model_settings.config", "Metadata/Slic3r_PE_model.config"}) {
        const std::string text = package.text(path);
        if (text.empty()) continue;
        SlicerSettings::Of* object = nullptr;
        SlicerSettings::Part* part = nullptr;
        parse_xml(
            text, "the slicer's settings",
            [&](std::string_view name, const std::vector<XmlAttribute>& a, std::size_t) {
                if (name == "object") {
                    object = &s.objects[index_of(attribute(a, "id"), "an object id")];
                } else if (object && (name == "part" || name == "volume")) {
                    part = &object->parts.emplace_back();
                    if (name == "part") {
                        part->id = index_of(attribute(a, "id"), "a part id");
                    } else {
                        part->first = index_of(attribute(a, "firstid"), "a triangle number");
                        part->last = index_of(attribute(a, "lastid"), "a triangle number", 0);
                    }
                } else if (object && name == "metadata" && attribute(a, "key") == "extruder") {
                    (part ? part->filament : object->filament) = index_of(attribute(a, "value"), "a filament number", 0);
                }
            },
            [&](std::string_view name) {
                if (name == "object") object = nullptr;
                if (name == "part" || name == "volume") part = nullptr;
            });
    }
    return s;
}

// A painted triangle as slicers write it: a tree of splits in hex digits, the last digit first. Its low two bits
// say how many sides are split, its high two bits at which corner it begins; of a piece that is not split they say
// the filament (3: more digits follow). A piece's own pieces follow from last to first.
struct Piece {
    std::uint32_t v[3];
    std::uint32_t triangle;
    std::uint32_t filament;  // 0: not painted
};

class PaintReader {
public:
    PaintReader(std::vector<glm::vec3>& positions, std::map<std::uint64_t, std::uint32_t>& middles) : positions_(positions), middles_(middles) {}

    // Adds the triangle's pieces to `out`; false, and nothing added, when the text makes no sense.
    bool read(const std::string& text, const Piece& whole, std::vector<Piece>& out) {
        text_ = &text;
        at_ = 0;
        const std::size_t before = out.size();
        if (piece(whole, 0, out) && at_ == text.size()) return true;
        out.resize(before);
        return false;
    }

private:
    int digit() {
        if (at_ >= text_->size()) return -1;
        const char c = (*text_)[text_->size() - 1 - at_++];
        return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    }

    std::uint32_t middle(std::uint32_t a, std::uint32_t b) {
        const std::uint64_t key = std::uint64_t{std::min(a, b)} << 32 | std::max(a, b);
        const auto [it, added] = middles_.emplace(key, static_cast<std::uint32_t>(positions_.size()));
        if (added) positions_.push_back(0.5f * (positions_[a] + positions_[b]));
        return it->second;
    }

    bool piece(const Piece& p, int depth, std::vector<Piece>& out) {
        const int code = digit();
        if (code < 0 || depth > 24) return false;
        const int splits = code & 3, high = code >> 2;
        if (splits == 0) {
            std::uint32_t filament = static_cast<std::uint32_t>(high);
            for (int more = high == 3 ? 15 : 0; more == 15;) {
                more = digit();
                if (more < 0) return false;
                filament += static_cast<std::uint32_t>(more);
            }
            out.push_back({{p.v[0], p.v[1], p.v[2]}, p.triangle, filament});
            return true;
        }
        if (high == 3) return false;
        const std::uint32_t a = p.v[high], b = p.v[(high + 1) % 3], c = p.v[(high + 2) % 3];
        Piece parts[4] = {p, p, p, p};
        const auto set = [&](int i, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
            parts[i].v[0] = x;
            parts[i].v[1] = y;
            parts[i].v[2] = z;
        };
        if (splits == 1) {
            const std::uint32_t bc = middle(b, c);
            set(0, a, b, bc);
            set(1, bc, c, a);
        } else if (splits == 2) {
            const std::uint32_t ab = middle(a, b), ca = middle(c, a);
            set(0, a, ab, ca);
            set(1, ab, b, ca);
            set(2, b, c, ca);
        } else {
            const std::uint32_t ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
            set(0, a, ab, ca);
            set(1, ab, b, bc);
            set(2, bc, c, ca);
            set(3, ab, bc, ca);
        }
        for (int i = splits; i >= 0; --i) {
            if (!piece(parts[i], depth + 1, out)) return false;
        }
        return true;
    }

    std::vector<glm::vec3>& positions_;
    std::map<std::uint64_t, std::uint32_t>& middles_;
    const std::string* text_ = nullptr;
    std::size_t at_ = 0;
};

// Where a painted triangle was split along a side, its neighbor has to be split there too, or the mesh would be open.
void close_seams(std::vector<glm::vec3>& positions, const std::map<std::uint64_t, std::uint32_t>& middles, std::vector<Piece>& pieces) {
    if (middles.empty()) return;
    std::vector<Piece> out;
    out.reserve(pieces.size());
    std::vector<std::uint32_t> around;
    const auto side = [&](const auto& self, std::uint32_t a, std::uint32_t b) -> void {
        const auto found = middles.find(std::uint64_t{std::min(a, b)} << 32 | std::max(a, b));
        if (found == middles.end()) {
            around.push_back(a);
            return;
        }
        self(self, a, found->second);
        self(self, found->second, b);
    };
    for (const Piece& p : pieces) {
        around.clear();
        for (int k = 0; k < 3; ++k) side(side, p.v[k], p.v[(k + 1) % 3]);
        if (around.size() == 3) {
            out.push_back(p);
            continue;
        }
        const auto center = static_cast<std::uint32_t>(positions.size());
        positions.push_back((positions[p.v[0]] + positions[p.v[1]] + positions[p.v[2]]) / 3.0f);
        for (std::size_t k = 0; k < around.size(); ++k) out.push_back({{around[k], around[(k + 1) % around.size()], center}, p.triangle, p.filament});
    }
    pieces = std::move(out);
}

struct Leaf {
    std::string name;
    const ModelObject* object;
    const ModelFile* file;
    glm::mat4 world;
    std::uint32_t item = kNone, part = kNone;  // the build item's object, and the one with the mesh
};

// Every mesh the build places, through components, with its transform.
void collect(Package& package, const ModelFile& file, const std::string& file_path, const Component& use, const glm::mat4& parent,
             const std::string& parent_name, int depth, std::vector<Leaf>& out, std::uint64_t& triangles, std::size_t max_triangles,
             std::size_t& skipped, std::uint64_t& placements, std::uint32_t item) {
    if (depth > 16) bad("the 3MF model's parts are nested more than 16 deep (or refer to themselves)");
    // Components of components multiply: count every placement, also of parts with no triangles.
    if (++placements > kMaxPlacements) bad("the 3MF model places parts more than " + std::to_string(kMaxPlacements) + " times");
    const std::string path = use.path.empty() ? file_path : use.path;
    const ModelFile& where = use.path.empty() ? file : package.model(use.path);
    const auto found = where.objects.find(use.object);
    if (found == where.objects.end()) bad("the 3MF model refers to an object " + std::to_string(use.object) + " it does not have");
    const ModelObject& o = found->second;
    if (o.skipped) {
        ++skipped;
        return;
    }
    const glm::mat4 world = parent * use.transform;
    const std::string name = o.name.empty() ? parent_name : o.name;
    if (!o.triangles.empty()) {
        triangles += o.triangles.size() / 3;
        if (triangles > max_triangles) bad("the 3MF model places more than " + std::to_string(max_triangles) + " triangles");
        out.push_back({name, &o, &where, world, item, use.object});
    }
    for (const Component& c : o.components) collect(package, where, path, c, world, name, depth + 1, out, triangles, max_triangles, skipped, placements, item);
}

// Smooth normals where faces meet gently, crisp at sharp edges. `kept` gets for each triangle of the
// result the one it came from.
void add_normals(Mesh& mesh, std::vector<std::uint32_t>* kept) {
    mesh.normals.assign(mesh.positions.size(), glm::vec3(0, 0, 1));
    mesh = ops::with_auto_smooth_normals(ops::weld(mesh, kept));
}

// ---------------------------------------------------------------- writing
std::string escape(const std::string& s) {
    std::string out;
    for (const char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20 && c != '\t') out += ' ';
                else out.push_back(c);
        }
    }
    return out;
}

void put(std::string& out, float v) {
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
    out.append(buffer, r.ptr);
}

void put(std::string& out, std::size_t v) {
    char buffer[24];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
    out.append(buffer, r.ptr);
}

std::string hex_color(const glm::vec3& linear) {
    static const char* digits = "0123456789ABCDEF";
    std::string s = "#";
    for (int k = 0; k < 3; ++k) {
        const int v = static_cast<int>(std::lround(linear_to_srgb(linear[k]) * 255.0f));
        s.push_back(digits[v >> 4]);
        s.push_back(digits[v & 15]);
    }
    return s + "FF";
}

}  // namespace

std::vector<std::uint8_t> export_3mf(const Scene& scene, const std::vector<ObjectId>& objects, const std::string& unit, const std::string& title,
                                     MeshExportStats* stats) {
    float scale = 1000.0f;
    std::string unit_name = "millimeter";
    if (unit == "cm") {
        scale = 100.0f;
        unit_name = "centimeter";
    } else if (unit == "m") {
        scale = 1.0f;
        unit_name = "meter";
    } else if (unit != "mm") {
        bad("the units must be mm, cm or m");
    }
    const std::vector<ObjectId> ids = exported_parts(scene, objects);
    // First the shapes and their colors, since the base materials come before the objects using them:
    // one per color, an object's own color its default, and per triangle where a picture laid on by
    // texture coordinates colors it (painted parts, as 3MF and PLY imports and glTF vertex colors are).
    struct Part {
        const Object* object;
        ops::SharedVertexMesh shared;
        std::uint32_t color = 0;                // the object's own
        std::vector<std::uint32_t> triangle;    // per triangle, when they differ
    };
    std::vector<std::string> colors;
    std::unordered_map<std::string, std::uint32_t> color_index;
    const auto color_of = [&](const std::string& hex) {
        const auto [at, added] = color_index.emplace(hex, static_cast<std::uint32_t>(colors.size()));
        if (added) colors.push_back(hex);
        return at->second;
    };
    constexpr std::size_t kMaxColors = 4096;
    MeshExportStats s;
    const glm::mat4 units = glm::scale(glm::mat4(1.0f), glm::vec3(scale));
    std::vector<Part> parts;
    for (const ObjectId id : ids) {
        const Object& o = *scene.find(id);
        const Mesh world = ops::transformed(*o.shown_mesh(), units * scene.world_matrix(o));
        if (!ops::is_closed(*o.shown_mesh())) s.open_parts.push_back(o.name);
        Part part{&o, {}, 0, {}};
        // 3MF meshes share their vertices (a slicer tells a closed part by them): the same weld that
        // is_closed uses, so seams that are a rounding error apart join and collapsed triangles go.
        std::vector<std::uint32_t> kept;
        part.shared = ops::weld(world, &kept);
        if (part.shared.indices.empty()) continue;
        const Material& m = o.material;
        const Image* picture = m.image.get();
        const bool painted = picture && picture->width > 0 && picture->height > 0 &&
                             picture->rgba.size() == static_cast<std::size_t>(picture->width) * static_cast<std::size_t>(picture->height) * 4 &&
                             m.image_mapping == ImageMapping::UV && world.uvs.size() == world.positions.size() && kept.size() == part.shared.indices.size() / 3;
        if (painted && colors.size() < kMaxColors) {
            std::vector<std::string> hex(kept.size());
            for (std::size_t t = 0; t < kept.size(); ++t) {
                const std::size_t first = 3 * static_cast<std::size_t>(kept[t]);
                const glm::vec2 uv = (world.uvs[world.indices[first]] + world.uvs[world.indices[first + 1]] + world.uvs[world.indices[first + 2]]) / 3.0f;
                const auto wrap = [](float x, int n) {
                    const float f = x - std::floor(x);
                    return std::clamp(static_cast<int>(f * static_cast<float>(n)), 0, n - 1);
                };
                const std::uint8_t* px = &picture->rgba[(static_cast<std::size_t>(wrap(uv.y, picture->height)) * static_cast<std::size_t>(picture->width) +
                                                         static_cast<std::size_t>(wrap(uv.x, picture->width))) * 4];
                hex[t] = hex_color(glm::vec3(srgb_to_linear(px[0] / 255.0f), srgb_to_linear(px[1] / 255.0f), srgb_to_linear(px[2] / 255.0f)) * m.image_tint);
            }
            std::size_t added = 0;
            std::set<std::string> distinct(hex.begin(), hex.end());
            for (const std::string& h : distinct) added += color_index.count(h) ? 0 : 1;
            if (colors.size() + added <= kMaxColors) {
                part.color = color_of(hex.front());
                if (distinct.size() > 1) {
                    part.triangle.resize(hex.size());
                    for (std::size_t t = 0; t < hex.size(); ++t) part.triangle[t] = color_of(hex[t]);
                }
                parts.push_back(std::move(part));
                continue;
            }
        }
        part.color = color_of(hex_color(m.base_color));
        parts.push_back(std::move(part));
    }

    std::string xml;
    xml += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"" + unit_name + "\" xml:lang=\"en-US\" xmlns=\"" + kCore +
           "\" xmlns:m=\"" + kMaterial + "\">\n";
    xml += " <metadata name=\"Application\">Shapeword</metadata>\n";
    if (!title.empty()) xml += " <metadata name=\"Title\">" + escape(title) + "</metadata>\n";
    xml += " <resources>\n  <basematerials id=\"1\">\n";
    for (std::size_t i = 0; i < colors.size(); ++i) {
        xml += "   <base name=\"Color " + std::to_string(i + 1) + "\" displaycolor=\"" + colors[i] + "\"/>\n";
    }
    xml += "  </basematerials>\n";
    std::vector<std::size_t> written;
    for (std::size_t k = 0; k < parts.size(); ++k) {
        const Part& part = parts[k];
        const std::vector<glm::vec3>& positions = part.shared.positions;
        const std::vector<std::uint32_t>& triangles = part.shared.indices;
        const std::size_t id = 2 + k;
        written.push_back(id);
        xml += "  <object id=\"";
        put(xml, id);
        xml += "\" type=\"model\" name=\"" + escape(part.object->name) + "\" pid=\"1\" pindex=\"";
        put(xml, static_cast<std::size_t>(part.color));
        xml += "\">\n   <mesh>\n    <vertices>";
        for (const glm::vec3& p : positions) {
            xml += "<vertex x=\"";
            put(xml, p.x);
            xml += "\" y=\"";
            put(xml, p.y);
            xml += "\" z=\"";
            put(xml, p.z);
            xml += "\"/>";
            s.bounds.expand(p);
        }
        xml += "</vertices>\n    <triangles>";
        for (std::size_t i = 0; i < triangles.size(); i += 3) {
            xml += "<triangle v1=\"";
            put(xml, static_cast<std::size_t>(triangles[i]));
            xml += "\" v2=\"";
            put(xml, static_cast<std::size_t>(triangles[i + 1]));
            xml += "\" v3=\"";
            put(xml, static_cast<std::size_t>(triangles[i + 2]));
            if (!part.triangle.empty() && part.triangle[i / 3] != part.color) {
                xml += "\" pid=\"1\" p1=\"";
                put(xml, static_cast<std::size_t>(part.triangle[i / 3]));
            }
            xml += "\"/>";
        }
        xml += "</triangles>\n   </mesh>\n  </object>\n";
        ++s.objects;
        s.triangles += triangles.size() / 3;
    }
    if (written.empty()) bad("there is nothing to export: no visible objects with a surface");
    xml += " </resources>\n <build>\n";
    for (const std::size_t id : written) {
        xml += "  <item objectid=\"";
        put(xml, id);
        xml += "\"/>\n";
    }
    xml += " </build>\n</model>\n";

    ZipWriter zip;
    zip.add("[Content_Types].xml",
            std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                        "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>"
                        "</Types>\n"));
    zip.add("_rels/.rels", std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                       "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"") +
                                kModelRelation + "\"/></Relationships>\n");
    zip.add("3D/3dmodel.model", xml);
    if (stats) *stats = std::move(s);
    return zip.finish();
}

ImportResult import_3mf(const std::vector<std::uint8_t>& file, const std::string& name, std::size_t max_triangles) {
    Package package(file, max_triangles);
    const std::string root = package.root_path();
    const ModelFile& model = package.model(root);
    ImportResult result;
    for (const std::string& extension : model.required) {
        static const std::set<std::string> known = {"m", "p", "http://schemas.microsoft.com/3dmanufacturing/material/2015/02",
                                                    "http://schemas.microsoft.com/3dmanufacturing/production/2015/06"};
        if (!known.count(extension)) {
            result.warnings.push_back("the file requires the 3MF extension '" + extension + "', which Shapeword does not know; its shapes were read as they are");
        }
    }
    std::vector<Leaf> leaves;
    std::uint64_t triangles = 0;
    std::size_t skipped = 0;
    std::uint64_t placements = 0;
    const std::string stem = name.empty() ? std::string("Imported") : name;
    for (const Component& item : model.build) collect(package, model, root, item, glm::mat4(1.0f), stem, 0, leaves, triangles, max_triangles, skipped, placements, item.object);
    if (leaves.empty()) bad("the 3MF file's build places no shapes");
    if (skipped) result.warnings.push_back(std::to_string(skipped) + " support or other non-printing part(s) were left out");

    bool texture_warned = false, alpha_warned = false;
    const auto warn = [&](const std::string& w) {
        if (std::find(result.warnings.begin(), result.warnings.end(), w) == result.warnings.end()) result.warnings.push_back(w);
    };
    SlicerSettings slicer;
    try {
        slicer = slicer_settings(package);
    } catch (const std::invalid_argument&) {
        slicer = {};
        warn("the slicer's settings in the file could not be read, so its filament colors were left out");
    }
    std::uint64_t made = 0;  // triangles, with those that painting splits
    const glm::vec4 grey(0.6038f, 0.6038f, 0.6038f, 1.0f);
    for (const Leaf& leaf : leaves) {
        const ModelObject& o = *leaf.object;
        const std::size_t count = o.triangles.size() / 3;
        const bool mirrored = glm::determinant(glm::mat3(leaf.world)) < 0.0f;
        // One object per part, kept whole (and watertight); a part of several colors gets them per
        // face through a palette picture, as vertex colors do.
        Mesh mesh;
        std::vector<glm::vec4> face;
        std::vector<glm::vec3> positions = o.positions;
        std::vector<Piece> pieces;
        pieces.reserve(count);
        {
            std::map<std::uint64_t, std::uint32_t> middles;
            PaintReader paint(positions, middles);
            for (std::size_t t = 0; t < count; ++t) {
                Piece p{{o.triangles[3 * t], o.triangles[3 * t + 1], o.triangles[3 * t + 2]}, static_cast<std::uint32_t>(t), 0};
                for (const std::uint32_t v : p.v) {
                    if (v >= o.positions.size()) bad("the 3MF model has a triangle with a vertex number past its vertices");
                }
                if (p.v[0] == p.v[1] || p.v[1] == p.v[2] || p.v[0] == p.v[2]) continue;
                const auto painted = o.paint.find(p.triangle);
                if (painted != o.paint.end()) {
                    if (paint.read(painted->second, p, pieces)) continue;
                    warn("some painted colors could not be read and were left out");
                }
                pieces.push_back(p);
            }
            close_seams(positions, middles, pieces);
        }
        made += pieces.size();
        if (made > max_triangles) bad("the 3MF model has more than " + std::to_string(max_triangles) + " triangles, with those its painted colors split");
        std::vector<std::uint32_t> remap(positions.size(), kNone);
        for (const Piece& piece : pieces) {
            const std::size_t t = piece.triangle;
            std::uint32_t v[3] = {piece.v[0], piece.v[1], piece.v[2]};
            std::uint32_t pid = o.pid, p = o.pindex;
            if (!o.property.empty() && o.property[2 * t] != kNone) pid = o.property[2 * t];
            if (!o.property.empty() && o.property[2 * t + 1] != kNone) p = o.property[2 * t + 1];
            if (pid != kNone && leaf.file->textures.count(pid) && !texture_warned) {
                result.warnings.push_back("texture coordinates in the file were left out; those parts get a plain color");
                texture_warned = true;
            }
            const auto group = leaf.file->colors.find(pid);
            glm::vec4 color = grey;
            if (piece.filament != 0) {
                color = slicer.color(piece.filament);
                if (slicer.filaments.empty()) warn("the file does not name the colors of its painted filaments: they were given ones that can be told apart");
            } else if (group != leaf.file->colors.end() && p < group->second.size()) {
                color = group->second[p];
            } else if (!slicer.filaments.empty() || !o.paint.empty()) {
                color = slicer.color(slicer.filament_of(leaf.item, leaf.part, piece.triangle));
            }
            if (color.a < 0.999f && !alpha_warned) {
                result.warnings.push_back("see-through colors were read as solid");
                alpha_warned = true;
            }
            if (mirrored) std::swap(v[1], v[2]);
            for (const std::uint32_t i : v) {
                if (remap[i] == kNone) {
                    remap[i] = static_cast<std::uint32_t>(mesh.positions.size());
                    mesh.positions.push_back(glm::vec3(leaf.world * glm::vec4(positions[i], 1.0f)));
                }
                mesh.indices.push_back(remap[i]);
            }
            face.push_back(color);
        }
        if (mesh.indices.empty()) continue;
        for (const glm::vec3& q : mesh.positions) {
            if (!std::isfinite(q.x + q.y + q.z)) bad("the 3MF model places a vertex out of range");
        }
        std::vector<std::uint32_t> kept;
        add_normals(mesh, &kept);
        std::vector<glm::vec3> colors;
        colors.reserve(kept.empty() ? face.size() : kept.size());
        if (kept.empty()) {
            for (const glm::vec4& c : face) colors.emplace_back(c);
        } else {
            for (const std::uint32_t t : kept) colors.emplace_back(face[t]);
        }
        ImportedObject object;
        object.name = leaf.name;
        const glm::vec3 center = mesh.bounds().center();
        for (glm::vec3& q : mesh.positions) q -= center;
        object.transform.translation = center;
        const bool one_color = std::all_of(colors.begin(), colors.end(), [&](const glm::vec3& c) { return c == colors.front(); });
        if (colors.empty() || one_color) {
            object.material.base_color = colors.empty() ? glm::vec3(grey) : colors.front();
        } else {
            object.material.base_color = glm::vec3(1.0f);
            detail::paint_faces(mesh, object.material, colors, false, warn);
        }
        object.mesh = std::make_shared<const Mesh>(std::move(mesh));
        result.objects.push_back(std::move(object));
    }
    if (result.objects.empty()) bad("the 3MF file has no triangles");
    return result;
}

}  // namespace shapeword::io
