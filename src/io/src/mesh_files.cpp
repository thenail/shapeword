#include "shapeword/io/mesh_files.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include <glm/gtc/matrix_transform.hpp>

#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "palette.hpp"
#include "polygons.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::io {
namespace {

// std::from_chars for float and double. The libc++ of Apple's compilers (before LLVM 20) has only
// the integer ones; there strtof/strtod read the number, held to from_chars' rules: no leading
// space or '+', and a '.' for the decimal point (Shapeword never changes the C locale).
template <typename T>
std::from_chars_result parse_real(const char* first, const char* last, T& value) {
#if defined(__cpp_lib_to_chars)
    return std::from_chars(first, last, value);
#else
    static_assert(std::is_floating_point_v<T>);
    if (first == last || *first == '+' || *first == ' ' || (*first >= '\t' && *first <= '\r')) {
        return {first, std::errc::invalid_argument};
    }
    const std::string text(first, last);
    if (text.find_first_of("xX") != std::string::npos) return {first, std::errc::invalid_argument};  // no hex floats
    char* end = nullptr;
    errno = 0;
    T v;
    if constexpr (std::is_same_v<T, float>) {
        v = std::strtof(text.c_str(), &end);
    } else {
        v = static_cast<T>(std::strtod(text.c_str(), &end));
    }
    if (end == text.c_str()) return {first, std::errc::invalid_argument};
    const char* ptr = first + (end - text.c_str());
    if (errno == ERANGE && std::isinf(v)) return {ptr, std::errc::result_out_of_range};
    value = v;
    return {ptr, std::errc()};
#endif
}

[[noreturn]] void bad(const std::string& what) {
    throw std::invalid_argument(what);
}

// The objects to write: the named ones with their visible children (and theirs), or every visible
// mesh object. Lights, cameras and groups add no geometry.
std::vector<const Object*> objects_to_write(const Scene& scene, const std::vector<ObjectId>& ids) {
    std::vector<const Object*> out;
    std::set<ObjectId> chosen;
    if (ids.empty()) {
        for (const Object& o : scene.objects()) {
            if (o.visible) chosen.insert(o.id);
        }
    } else {
        std::vector<ObjectId> todo(ids.begin(), ids.end());
        while (!todo.empty()) {
            const ObjectId id = todo.back();
            todo.pop_back();
            if (!chosen.insert(id).second) continue;
            for (const Object& o : scene.objects()) {
                if (o.parent == id && o.visible) todo.push_back(o.id);
            }
        }
    }
    for (const Object& o : scene.objects()) {
        if (chosen.count(o.id) && o.type == ObjectType::Mesh && o.shown_mesh() && o.shown_mesh()->triangle_count() > 0) {
            out.push_back(&o);
        }
    }
    if (out.empty()) bad("there is nothing to export: no visible objects with a surface");
    return out;
}

// The object as shown, placed in the world and scaled to the file's units.
Mesh world_mesh(const Scene& scene, const Object& o, float scale) {
    return ops::transformed(*o.shown_mesh(), glm::scale(glm::mat4(1.0f), glm::vec3(scale)) * scene.world_matrix(o));
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

void put_f32(std::vector<std::uint8_t>& out, float f) {
    std::uint32_t v = 0;
    std::memcpy(&v, &f, 4);
    put_u32(out, v);
}

std::string number(float v) {
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
    return std::string(buffer, r.ptr);
}

// Text written straight into one string (an OBJ of a million triangles is ~100 MB of numbers).
struct Text {
    std::string out;
    Text& operator<<(char c) {
        out.push_back(c);
        return *this;
    }
    Text& operator<<(std::string_view text) {
        out.append(text);
        return *this;
    }
    Text& operator<<(float v) {
        char buffer[32];
        const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
        out.append(buffer, r.ptr);
        return *this;
    }
    Text& operator<<(std::size_t v) {
        char buffer[24];
        const auto r = std::to_chars(buffer, buffer + sizeof(buffer), v);
        out.append(buffer, r.ptr);
        return *this;
    }
};

// A name usable after 'o', 'usemtl' and 'newmtl': no spaces or control characters.
std::string token(const std::string& name) {
    std::string out;
    for (const char ch : name) out.push_back(static_cast<unsigned char>(ch) <= ' ' ? '_' : ch);
    return out.empty() ? std::string("object") : out;
}

// ---------------------------------------------------------------- reading text
// The lines of a text file. A line ending in a backslash (spaces after it allowed) goes on in the
// next, as OBJ allows; `number` counts the lines of the file read so far.
struct Lines {
    std::string_view text;
    std::size_t at = 0;
    std::size_t number = 0;
    std::string joined;
    bool next(std::string_view& line) {
        if (at >= text.size()) return false;
        line = one();
        if (continues(line)) {
            joined.clear();
            std::string_view part = line;
            while (continues(part)) {
                part = trim_end(part);
                joined.append(part.substr(0, part.size() - 1)).push_back(' ');
                if (at >= text.size()) break;
                part = one();
            }
            if (!continues(part)) joined.append(part);
            line = joined;
        }
        return true;
    }

private:
    std::string_view one() {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        ++number;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        return line;
    }
    static std::string_view trim_end(std::string_view s) {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
        return s;
    }
    static bool continues(std::string_view s) {
        s = trim_end(s);
        return !s.empty() && s.back() == '\\';
    }
};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

// Splits off the first word.
std::string_view word(std::string_view& s) {
    s = trim(s);
    std::size_t end = 0;
    while (end < s.size() && s[end] != ' ' && s[end] != '\t') ++end;
    const std::string_view w = s.substr(0, end);
    s.remove_prefix(end);
    return w;
}

float parse_float(std::string_view w, const char* what, std::size_t line) {
    float v = 0.0f;
    const auto r = parse_real(w.data(), w.data() + w.size(), v);
    if (r.ec != std::errc() || r.ptr != w.data() + w.size() || !std::isfinite(v)) {
        bad("line " + std::to_string(line) + ": '" + std::string(w.substr(0, 40)) + "' is not a valid " + what);
    }
    return v;
}

glm::vec3 floats3(std::string_view rest, const char* what, std::size_t line, int needed = 3) {
    glm::vec3 v(0.0f);
    for (int k = 0; k < 3; ++k) {
        const std::string_view w = word(rest);
        if (w.empty()) {
            if (k < needed) bad("line " + std::to_string(line) + ": a " + std::string(what) + " needs " + std::to_string(needed) + " numbers");
            break;
        }
        v[k] = parse_float(w, what, line);
    }
    return v;
}

// As floats3, but forgiving as Blender is: a missing or unreadable number is 0 (the vertex still
// counts, so the faces after it name the right ones). False if anything was missing or unreadable.
bool floats3_forgiving(std::string_view rest, int needed, glm::vec3& v) {
    v = glm::vec3(0.0f);
    bool fine = true;
    for (int k = 0; k < 3; ++k) {
        const std::string_view w = word(rest);
        if (w.empty()) {
            fine = fine && k >= needed;
            break;
        }
        float x = 0.0f;
        const auto r = parse_real(w.data(), w.data() + w.size(), x);
        if (r.ec != std::errc() || r.ptr != w.data() + w.size() || !std::isfinite(x)) {
            fine = false;
            continue;
        }
        v[k] = x;
    }
    return fine;
}

glm::vec3 y_up_to_z_up(const glm::vec3& v) {
    return {v.x, -v.z, v.y};
}

glm::vec3 z_up_to_y_up(const glm::vec3& v) {
    return {v.x, v.z, -v.y};
}

// sRGB-ish colors in MTL files are written and read as Blender does: the linear values as they are.
glm::vec3 clamp01(const glm::vec3& c) {
    return glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f));
}

// Centers a finished mesh on its bounds and returns the offset, so the object's origin is its middle.
glm::vec3 center_on_bounds(Mesh& mesh) {
    const Bounds b = mesh.bounds();
    const glm::vec3 c = b.empty ? glm::vec3(0.0f) : b.center();
    for (glm::vec3& p : mesh.positions) p -= c;
    return c;
}

// Normals for a mesh read without them: smooth where faces meet gently, crisp at sharp edges. With
// texture coordinates the vertices are kept (welding would lose seams) and normals are averaged.
// `kept`, if given, receives for each triangle of the result the one it came from (empty when the
// triangles are those of the mesh as it was).
void add_normals(Mesh& mesh, std::vector<std::uint32_t>* kept = nullptr) {
    if (kept) kept->clear();
    if (!mesh.uvs.empty()) {
        mesh.normals.assign(mesh.positions.size(), glm::vec3(0.0f));
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const glm::vec3 &a = mesh.positions[mesh.indices[i]], &b = mesh.positions[mesh.indices[i + 1]],
                            &c = mesh.positions[mesh.indices[i + 2]];
            const glm::vec3 face = glm::cross(b - a, c - a);
            for (int k = 0; k < 3; ++k) mesh.normals[mesh.indices[i + static_cast<std::size_t>(k)]] += face;
        }
        for (glm::vec3& n : mesh.normals) n = glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0, 0, 1);
    } else {
        mesh.normals.assign(mesh.positions.size(), glm::vec3(0, 0, 1));
        mesh = ops::with_auto_smooth_normals(ops::weld(mesh, kept));
    }
}

}  // namespace

std::vector<ObjectId> exported_parts(const Scene& scene, const std::vector<ObjectId>& objects) {
    std::vector<ObjectId> ids;
    for (const Object* o : objects_to_write(scene, objects)) ids.push_back(o->id);
    return ids;
}

// ---------------------------------------------------------------- STL
std::vector<std::uint8_t> export_stl(const Scene& scene, const std::vector<ObjectId>& objects, float scale,
                                     MeshExportStats* stats) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) bad("the scale must be greater than 0");
    const std::vector<const Object*> chosen = objects_to_write(scene, objects);
    std::vector<std::uint8_t> out(80, 0);
    const char header[] = "Shapeword STL, Z up";  // must not begin with "solid" (that marks ASCII STL)
    std::memcpy(out.data(), header, sizeof(header) - 1);
    put_u32(out, 0);  // triangle count, filled in below
    MeshExportStats s;
    std::uint64_t triangles = 0;
    for (const Object* o : chosen) {
        const Mesh m = world_mesh(scene, *o, scale);
        if (!ops::is_closed(*o->shown_mesh())) s.open_parts.push_back(o->name);
        ++s.objects;
        for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            const glm::vec3 &a = m.positions[m.indices[i]], &b = m.positions[m.indices[i + 1]], &c = m.positions[m.indices[i + 2]];
            glm::vec3 n = glm::cross(b - a, c - a);
            n = glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0.0f);
            for (const glm::vec3& v : {n, a, b, c}) {
                put_f32(out, v.x);
                put_f32(out, v.y);
                put_f32(out, v.z);
            }
            out.push_back(0);
            out.push_back(0);
            s.bounds.expand(a);
            s.bounds.expand(b);
            s.bounds.expand(c);
            ++triangles;
        }
    }
    if (triangles > 0xffffffffu) bad("too many triangles for one STL file");
    const auto count = static_cast<std::uint32_t>(triangles);
    for (int i = 0; i < 4; ++i) out[80 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(count >> (8 * i));
    s.triangles = triangles;
    if (stats) *stats = std::move(s);
    return out;
}

ImportResult import_stl(const std::vector<std::uint8_t>& file, const std::string& name, std::size_t max_triangles) {
    Mesh mesh;
    const auto add = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
        if (!std::isfinite(a.x + a.y + a.z + b.x + b.y + b.z + c.x + c.y + c.z)) bad("the STL file has a corner that is not a number");
        const auto base = static_cast<std::uint32_t>(mesh.positions.size());
        mesh.positions.insert(mesh.positions.end(), {a, b, c});
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2});
    };
    // Binary if the size matches the count in the header; files that begin with "solid" are often
    // binary anyway, so the size decides.
    bool binary = false;
    std::uint32_t count = 0;
    if (file.size() >= 84) {
        for (int i = 0; i < 4; ++i) count |= static_cast<std::uint32_t>(file[80 + static_cast<std::size_t>(i)]) << (8 * i);
        binary = 84 + static_cast<std::uint64_t>(count) * 50 == file.size();
    }
    if (binary) {
        if (count > max_triangles) bad("the STL file has " + std::to_string(count) + " triangles, more than the limit of " + std::to_string(max_triangles));
        mesh.positions.reserve(static_cast<std::size_t>(count) * 3);
        mesh.indices.reserve(static_cast<std::size_t>(count) * 3);
        for (std::uint32_t t = 0; t < count; ++t) {
            const std::uint8_t* p = file.data() + 84 + static_cast<std::size_t>(t) * 50 + 12;  // skip the normal
            float f[9];
            std::memcpy(f, p, sizeof(f));
            add({f[0], f[1], f[2]}, {f[3], f[4], f[5]}, {f[6], f[7], f[8]});
        }
    } else {
        const std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
        if (trim(text.substr(0, std::min<std::size_t>(text.size(), 256))).substr(0, 5) != "solid") {
            bad("this is not an STL file: neither binary STL (the size does not match its triangle count) nor ASCII STL (it does not begin with 'solid')");
        }
        Lines lines{text};
        std::string_view line;
        glm::vec3 corner[3];
        int corners = 0;
        while (lines.next(line)) {
            std::string_view rest = line;
            const std::string_view w = word(rest);
            if (w == "vertex") {
                if (corners == 3) bad("line " + std::to_string(lines.number) + ": a facet with more than three corners");
                corner[corners++] = floats3(rest, "vertex", lines.number);
            } else if (w == "endfacet") {
                if (corners != 3) bad("line " + std::to_string(lines.number) + ": a facet without three corners");
                add(corner[0], corner[1], corner[2]);
                corners = 0;
                if (mesh.triangle_count() > max_triangles) bad("the STL file has more than " + std::to_string(max_triangles) + " triangles");
            }
        }
    }
    if (mesh.indices.empty()) bad("the STL file has no triangles");
    add_normals(mesh);
    ImportResult result;
    ImportedObject object;
    object.name = name.empty() ? std::string("Imported") : name;
    object.transform.translation = center_on_bounds(mesh);
    object.mesh = std::make_shared<const Mesh>(std::move(mesh));
    object.material.base_color = glm::vec3(0.6038f);
    result.objects.push_back(std::move(object));
    return result;
}

// ---------------------------------------------------------------- PLY
namespace {

enum class PlyType { Int8, UInt8, Int16, UInt16, Int32, UInt32, Float32, Float64 };

bool ply_type(std::string_view w, PlyType& t) {
    static const std::pair<std::string_view, PlyType> names[] = {
        {"char", PlyType::Int8},     {"int8", PlyType::Int8},       {"uchar", PlyType::UInt8},    {"uint8", PlyType::UInt8},
        {"short", PlyType::Int16},   {"int16", PlyType::Int16},     {"ushort", PlyType::UInt16},  {"uint16", PlyType::UInt16},
        {"int", PlyType::Int32},     {"int32", PlyType::Int32},     {"uint", PlyType::UInt32},    {"uint32", PlyType::UInt32},
        {"float", PlyType::Float32}, {"float32", PlyType::Float32}, {"double", PlyType::Float64}, {"float64", PlyType::Float64}};
    for (const auto& [name, type] : names) {
        if (w == name) {
            t = type;
            return true;
        }
    }
    return false;
}

std::size_t ply_size(PlyType t) {
    switch (t) {
        case PlyType::Int8:
        case PlyType::UInt8: return 1;
        case PlyType::Int16:
        case PlyType::UInt16: return 2;
        case PlyType::Int32:
        case PlyType::UInt32:
        case PlyType::Float32: return 4;
        case PlyType::Float64: return 8;
    }
    return 1;
}

// What a color written as this type is at full strength: 255 for bytes, 1 for floats.
double ply_full(PlyType t) {
    switch (t) {
        case PlyType::Int8: return 127.0;
        case PlyType::UInt8: return 255.0;
        case PlyType::Int16: return 32767.0;
        case PlyType::UInt16: return 65535.0;
        case PlyType::Int32: return 2147483647.0;
        case PlyType::UInt32: return 4294967295.0;
        default: return 1.0;
    }
}

struct PlyProperty {
    std::string name;
    PlyType type = PlyType::Float32;
    bool list = false;
    PlyType count_type = PlyType::UInt8;
};

struct PlyElement {
    std::string name;
    std::uint64_t count = 0;
    std::vector<PlyProperty> properties;
    std::size_t find(std::string_view property) const {
        for (std::size_t i = 0; i < properties.size(); ++i) {
            if (properties[i].name == property) return i;
        }
        return SIZE_MAX;
    }
};

// The values of a PLY file's body, one element after another, as text or as little- or big-endian bytes.
struct PlyBody {
    enum class Format { Ascii, Little, Big } format = Format::Ascii;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t at = 0;
    std::string_view line;  // ASCII: what is left of the current element's line
    std::size_t line_number = 0;

    std::size_t left() const { return size - at; }

    // ASCII elements each take a line of their own (blank lines are passed over).
    void begin_element() {
        if (format != Format::Ascii) return;
        while (true) {
            if (at >= size) bad("the PLY file ends before all its elements");
            const char* text = reinterpret_cast<const char*>(data);
            std::size_t end = at;
            while (end < size && text[end] != '\n') ++end;
            line = std::string_view(text + at, end - at);
            at = end + 1;
            ++line_number;
            line = trim(line);
            while (!line.empty() && line.back() == '\r') line = trim(line.substr(0, line.size() - 1));
            if (!line.empty()) return;
        }
    }

    double value(PlyType t) {
        if (format == Format::Ascii) {
            std::string_view w = word(line);
            if (w.empty()) bad("line " + std::to_string(line_number) + " of the PLY data has too few values");
            if (w.size() > 1 && w[0] == '+') w.remove_prefix(1);  // written by some programs; from_chars takes no '+
            double v = 0.0;
            const auto r = parse_real(w.data(), w.data() + w.size(), v);
            if (r.ec != std::errc() || r.ptr != w.data() + w.size()) {
                if (w == "nan" || w == "-nan" || w == "inf" || w == "-inf") return std::numeric_limits<double>::quiet_NaN();
                bad("line " + std::to_string(line_number) + " of the PLY data: '" + std::string(w.substr(0, 40)) + "' is not a number");
            }
            return v;
        }
        const std::size_t n = ply_size(t);
        if (left() < n) bad("the PLY file ends before all its elements");
        std::uint8_t b[8];
        for (std::size_t i = 0; i < n; ++i) b[i] = data[at + (format == Format::Big ? n - 1 - i : i)];
        at += n;
        switch (t) {
            case PlyType::Int8: return static_cast<std::int8_t>(b[0]);
            case PlyType::UInt8: return b[0];
            case PlyType::Int16: {
                std::int16_t v;
                std::memcpy(&v, b, 2);
                return v;
            }
            case PlyType::UInt16: {
                std::uint16_t v;
                std::memcpy(&v, b, 2);
                return v;
            }
            case PlyType::Int32: {
                std::int32_t v;
                std::memcpy(&v, b, 4);
                return v;
            }
            case PlyType::UInt32: {
                std::uint32_t v;
                std::memcpy(&v, b, 4);
                return v;
            }
            case PlyType::Float32: {
                float v;
                std::memcpy(&v, b, 4);
                return v;
            }
            case PlyType::Float64: {
                double v;
                std::memcpy(&v, b, 8);
                return v;
            }
        }
        return 0.0;
    }

    // A list's length, checked against what the file can still hold.
    std::size_t list_count(const PlyProperty& p) {
        const double n = value(p.count_type);
        if (!(n >= 0.0) || n != std::floor(n)) bad("the PLY file has a list with a length of " + std::to_string(n));
        if (format != Format::Ascii && n * static_cast<double>(ply_size(p.type)) > static_cast<double>(left())) {
            bad("the PLY file ends before all its elements");
        }
        if (format == Format::Ascii && n > static_cast<double>(line.size())) {
            bad("line " + std::to_string(line_number) + " of the PLY data has too few values");
        }
        return static_cast<std::size_t>(n);
    }

    void skip(const PlyProperty& p) {
        if (!p.list) {
            value(p.type);
            return;
        }
        const std::size_t n = list_count(p);
        if (format == Format::Ascii) {
            for (std::size_t i = 0; i < n; ++i) value(p.type);
        } else {
            at += n * ply_size(p.type);
        }
    }
};

// The smallest number of bytes one element takes in a binary file.
std::size_t ply_min_bytes(const PlyElement& e) {
    std::size_t n = 0;
    for (const PlyProperty& p : e.properties) n += ply_size(p.list ? p.count_type : p.type);
    return n;
}

float srgb_to_linear(float c) {
    if (!(c > 0.0f)) return 0.0f;  // also when it is not a number
    c = std::min(c, 1.0f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

}  // namespace

ImportResult import_ply(const std::vector<std::uint8_t>& file, const std::string& name, const SiblingLoader& load_sibling,
                        std::size_t max_vertices) {
    ImportResult result;
    const auto warn = [&](const std::string& text) {
        if (std::find(result.warnings.begin(), result.warnings.end(), text) == result.warnings.end()) result.warnings.push_back(text);
    };
    // The header: text lines from "ply" to "end_header".
    const std::string_view all(reinterpret_cast<const char*>(file.data()), file.size());
    if (all.substr(0, 3) != "ply" || (all.size() > 3 && all[3] != '\n' && all[3] != '\r')) bad("this is not a PLY file: it does not begin with 'ply'");
    const std::size_t header_end = all.find("end_header");
    if (header_end == std::string_view::npos || header_end > (1u << 20)) bad("the PLY file has no 'end_header'");
    std::size_t body = header_end + 10;
    while (body < all.size() && all[body] != '\n') ++body;  // the rest of the line: spaces, '\r'
    body = std::min(body + 1, all.size());

    PlyBody reader;
    bool have_format = false;
    std::vector<PlyElement> elements;
    std::string texture;
    std::size_t line_number = 0;
    for (std::size_t at = 0; at < header_end;) {
        std::size_t end = all.find('\n', at);
        if (end == std::string_view::npos || end > header_end) end = header_end;
        std::string_view line = all.substr(at, end - at);
        at = end + 1;
        ++line_number;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        std::string_view rest = line;
        const std::string_view w = word(rest);
        const auto wrong = [&](const std::string& what) {
            bad("line " + std::to_string(line_number) + " of the PLY header: " + what);
        };
        if (w.empty() || line_number == 1) continue;  // the "ply" line
        if (w == "format") {
            const std::string_view kind = word(rest);
            if (kind == "ascii") reader.format = PlyBody::Format::Ascii;
            else if (kind == "binary_little_endian") reader.format = PlyBody::Format::Little;
            else if (kind == "binary_big_endian") reader.format = PlyBody::Format::Big;
            else wrong("unknown format '" + std::string(kind.substr(0, 40)) + "'");
            have_format = true;
        } else if (w == "comment" || w == "obj_info") {
            std::string_view words = rest;
            const std::string_view first = word(words);
            if (w == "comment" && (first == "TextureFile" || first == "texturefile" || first == "Texturefile")) texture = std::string(trim(words));
        } else if (w == "element") {
            PlyElement e;
            e.name = std::string(word(rest));
            const std::string_view count = word(rest);
            const auto r = std::from_chars(count.data(), count.data() + count.size(), e.count);
            if (e.name.empty() || count.empty() || r.ec != std::errc() || r.ptr != count.data() + count.size()) wrong("an element needs a name and a count");
            if (elements.size() >= 64) wrong("more than 64 elements");
            elements.push_back(std::move(e));
        } else if (w == "property") {
            if (elements.empty()) wrong("a property before any element");
            if (elements.back().properties.size() >= 256) wrong("an element with more than 256 properties");
            PlyProperty p;
            std::string_view type = word(rest);
            if (type == "list") {
                p.list = true;
                if (!ply_type(word(rest), p.count_type)) wrong("a list of an unknown count type");
                type = word(rest);
            }
            if (!ply_type(type, p.type)) wrong("unknown type '" + std::string(type.substr(0, 40)) + "'");
            p.name = std::string(word(rest));
            if (p.name.empty()) wrong("a property without a name");
            elements.back().properties.push_back(std::move(p));
        } else {
            wrong("unknown keyword '" + std::string(w.substr(0, 40)) + "'");
        }
    }
    if (!have_format) bad("the PLY header has no 'format' line");
    reader.data = file.data() + body;
    reader.size = file.size() - body;

    // The values the elements hold. Faces may come before the vertices they name, so their corners
    // are checked at the end.
    std::vector<glm::vec3> positions, normals, colors;
    std::vector<glm::vec2> uvs;
    bool has_normals = false, has_uvs = false, has_colors = false, has_edges = false;
    std::vector<std::int64_t> corners;      // every face's corners, one after another
    std::vector<std::size_t> face_starts;   // where each face's corners begin in `corners`
    std::vector<glm::vec3> face_color;      // one per face, when the faces have colors
    std::vector<std::int64_t> strips;       // triangle strips, -1 between them
    const std::size_t max_corners = 16 * std::max<std::size_t>(max_vertices, 1);
    bool read_vertices = false;
    for (const PlyElement& e : elements) {
        if (e.properties.empty()) continue;  // nothing to read (and a binary file holds no trace of it)
        // Each element takes some bytes at least: as text, a character and a space for each value.
        const std::size_t least = reader.format == PlyBody::Format::Ascii ? 2 * e.properties.size() : ply_min_bytes(e);
        if (e.count > (reader.left() + 1) / least) bad("the PLY file ends before all its elements");
        const auto found = [&](std::initializer_list<std::string_view> names) {
            for (const std::string_view n : names) {
                const std::size_t i = e.find(n);
                if (i != SIZE_MAX && !e.properties[i].list) return i;
            }
            return SIZE_MAX;
        };
        if (e.name == "vertex" && !read_vertices) {
            read_vertices = true;
            if (e.count > max_vertices) bad("the PLY file has " + std::to_string(e.count) + " vertices, more than the limit of " + std::to_string(max_vertices));
            const std::size_t x = found({"x"}), y = found({"y"}), z = found({"z"});
            if (x == SIZE_MAX || y == SIZE_MAX || z == SIZE_MAX) bad("the PLY file's vertices lack an x, y or z");
            const std::size_t nx = found({"nx"}), ny = found({"ny"}), nz = found({"nz"});
            const std::size_t s = found({"s", "u", "texture_u", "texture_s"}), t = found({"t", "v", "texture_v", "texture_t"});
            const std::size_t r = found({"red", "diffuse_red", "r"}), g = found({"green", "diffuse_green", "g"}),
                              b = found({"blue", "diffuse_blue", "b"});
            has_normals = nx != SIZE_MAX && ny != SIZE_MAX && nz != SIZE_MAX;
            has_uvs = s != SIZE_MAX && t != SIZE_MAX;
            has_colors = r != SIZE_MAX && g != SIZE_MAX && b != SIZE_MAX;
            if (!has_colors && (r != SIZE_MAX || g != SIZE_MAX || b != SIZE_MAX)) warn("vertex colors without all of red, green and blue were skipped");
            const auto count = static_cast<std::size_t>(e.count);
            positions.resize(count);
            if (has_normals) normals.resize(count);
            if (has_uvs) uvs.resize(count);
            if (has_colors) colors.resize(count);
            std::vector<double> values(e.properties.size());
            for (std::size_t v = 0; v < count; ++v) {
                reader.begin_element();
                for (std::size_t i = 0; i < e.properties.size(); ++i) {
                    if (e.properties[i].list) reader.skip(e.properties[i]);
                    else values[i] = reader.value(e.properties[i].type);
                }
                positions[v] = glm::vec3(values[x], values[y], values[z]);
                if (has_normals) normals[v] = glm::vec3(values[nx], values[ny], values[nz]);
                if (has_uvs) uvs[v] = glm::vec2(values[s], 1.0 - values[t]);  // PLY's v = 0 is the image's bottom row
                if (has_colors) {
                    const auto channel = [&](std::size_t i) {
                        return srgb_to_linear(static_cast<float>(values[i] / ply_full(e.properties[i].type)));
                    };
                    colors[v] = glm::vec3(channel(r), channel(g), channel(b));
                }
            }
        } else if (e.name == "face" || e.name == "tristrips") {
            std::size_t list = e.find("vertex_indices");
            if (list == SIZE_MAX) list = e.find("vertex_index");
            if (list != SIZE_MAX && !e.properties[list].list) list = SIZE_MAX;
            if (list == SIZE_MAX) warn("PLY " + e.name + " without a vertex_indices list were skipped");
            const bool strip = e.name == "tristrips";
            const std::size_t r = found({"red", "diffuse_red"}), g = found({"green", "diffuse_green"}), b = found({"blue", "diffuse_blue"});
            const bool colored = !strip && list != SIZE_MAX && r != SIZE_MAX && g != SIZE_MAX && b != SIZE_MAX;
            if (!strip && e.find("texcoord") != SIZE_MAX) warn("texture coordinates given per face corner were skipped");
            std::vector<double> values(e.properties.size());
            for (std::uint64_t f = 0; f < e.count; ++f) {
                reader.begin_element();
                if (!strip && list != SIZE_MAX) face_starts.push_back(corners.size());
                for (std::size_t i = 0; i < e.properties.size(); ++i) {
                    const PlyProperty& p = e.properties[i];
                    if (i != list) {
                        if (p.list) reader.skip(p);
                        else values[i] = reader.value(p.type);
                        continue;
                    }
                    std::vector<std::int64_t>& out = strip ? strips : corners;
                    const std::size_t n = reader.list_count(p);
                    if (corners.size() + strips.size() + n > max_corners) bad("the PLY file has more than " + std::to_string(max_corners) + " face corners");
                    for (std::size_t k = 0; k < n; ++k) {
                        const double index = reader.value(p.type);
                        out.push_back(index >= -1.0 && index < 9e18 && index == std::floor(index) ? static_cast<std::int64_t>(index) : -2);
                    }
                    if (strip) out.push_back(-1);
                }
                if (colored) {
                    const auto channel = [&](std::size_t i) { return srgb_to_linear(static_cast<float>(values[i] / ply_full(e.properties[i].type))); };
                    face_color.emplace_back(channel(r), channel(g), channel(b));
                }
            }
        } else {
            has_edges = has_edges || (e.name == "edge" && e.count > 0);
            for (std::uint64_t k = 0; k < e.count; ++k) {
                reader.begin_element();
                for (const PlyProperty& p : e.properties) reader.skip(p);
            }
        }
    }
    if (!read_vertices) bad("the PLY file has no vertices");
    const bool colored_faces = !face_color.empty() && face_color.size() == face_starts.size();

    // Triangles: polygons fanned or ear-clipped, strips turned so each faces the same way.
    Mesh mesh;
    std::vector<glm::vec3> triangle_color;  // one per triangle, from the face colors
    std::vector<std::uint32_t> polygon;
    std::vector<glm::dvec3> points;
    std::vector<std::array<std::size_t, 3>> triangles;
    const auto valid = [&](std::int64_t i) { return i >= 0 && static_cast<std::uint64_t>(i) < positions.size(); };
    const std::size_t max_triangles = 4 * std::max<std::size_t>(max_vertices, 1);
    for (std::size_t f = 0; f < face_starts.size(); ++f) {
        const std::size_t begin = face_starts[f], end = f + 1 < face_starts.size() ? face_starts[f + 1] : corners.size();
        polygon.clear();
        bool usable = true;
        for (std::size_t k = begin; k < end && usable; ++k) {
            usable = valid(corners[k]);
            const auto c = static_cast<std::uint32_t>(corners[k]);
            if (usable && (polygon.empty() || polygon.back() != c)) polygon.push_back(c);
        }
        if (!usable) {
            warn("faces that name a vertex the file does not have were skipped");
            continue;
        }
        while (polygon.size() > 1 && polygon.back() == polygon.front()) polygon.pop_back();
        if (polygon.size() < 3) continue;
        points.clear();
        for (const std::uint32_t c : polygon) points.emplace_back(positions[c]);
        triangles.clear();
        detail::triangulate_polygon(points, triangles);
        for (const auto& t : triangles) {
            mesh.indices.insert(mesh.indices.end(), {polygon[t[0]], polygon[t[1]], polygon[t[2]]});
            if (colored_faces) triangle_color.push_back(face_color[f]);
        }
        if (mesh.indices.size() / 3 > max_triangles) bad("the PLY file has too many faces");
    }
    std::size_t in_strip = 0;
    for (std::size_t k = 0; k < strips.size(); ++k) {
        if (strips[k] < 0) {
            if (strips[k] < -1) warn("triangle strips that name a vertex the file does not have were skipped");
            in_strip = 0;
            continue;
        }
        if (!valid(strips[k])) {
            warn("triangle strips that name a vertex the file does not have were skipped");
            in_strip = 0;
            continue;
        }
        if (++in_strip < 3) continue;
        auto a = static_cast<std::uint32_t>(strips[k - 2]), b = static_cast<std::uint32_t>(strips[k - 1]);
        const auto c = static_cast<std::uint32_t>(strips[k]);
        if (in_strip % 2 == 0) std::swap(a, b);  // every second triangle of a strip runs the other way
        if (a == b || b == c || a == c) continue;
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
        if (colored_faces) triangle_color.push_back(glm::vec3(1.0f));
        if (mesh.indices.size() / 3 > max_triangles) bad("the PLY file has too many faces");
    }
    if (mesh.indices.empty()) {
        bad(has_edges ? "the PLY file has no faces, only edges" : positions.empty() ? "the PLY file has no faces" : "the PLY file has no faces, only points");
    }

    // Only the vertices the faces use; a corner that is not a number takes the place of 0.
    std::vector<std::uint32_t> used(positions.size(), UINT32_MAX);
    std::vector<glm::vec3> vertex_color;
    bool unreadable = false;
    for (std::uint32_t& i : mesh.indices) {
        if (used[i] == UINT32_MAX) {
            used[i] = static_cast<std::uint32_t>(mesh.positions.size());
            glm::vec3 p = positions[i];
            if (!std::isfinite(p.x + p.y + p.z)) {
                unreadable = true;
                for (int k = 0; k < 3; ++k) p[k] = std::isfinite(p[k]) ? p[k] : 0.0f;
            }
            mesh.positions.push_back(p);
            if (has_normals) mesh.normals.push_back(normals[i]);
            if (has_uvs) mesh.uvs.push_back(std::isfinite(uvs[i].x) && std::isfinite(uvs[i].y) ? uvs[i] : glm::vec2(0.0f));
            if (has_colors) vertex_color.push_back(colors[i]);  // srgb_to_linear clamps, so these are numbers
        }
        i = used[i];
    }
    if (unreadable) warn("vertex coordinates that are not numbers were read as 0");
    std::vector<glm::vec3> paint;
    if (has_colors) {
        bool blended = false;
        paint = detail::face_colors(mesh, vertex_color, blended);
        if (blended) warn("vertex colors that blend across a face were given one color per face");
    } else if (colored_faces) {
        paint = std::move(triangle_color);
    }
    // The file's normals where all are usable; otherwise made from the faces.
    bool good_normals = has_normals;
    for (glm::vec3& n : mesh.normals) {
        const float length = glm::length(n);
        good_normals = good_normals && std::isfinite(length) && length > 0.0f;
        if (good_normals) n /= length;
    }
    if (!good_normals) {
        std::vector<std::uint32_t> kept;
        add_normals(mesh, &kept);
        if (!kept.empty() && !paint.empty()) {
            std::vector<glm::vec3> moved(kept.size());
            for (std::size_t t = 0; t < kept.size(); ++t) moved[t] = paint[kept[t]];
            paint = std::move(moved);
        }
    }

    ImportedObject object;
    object.name = name.empty() ? std::string("Imported") : name;
    object.material.base_color = glm::vec3(0.6038f);
    if (!texture.empty() && !mesh.uvs.empty() && load_sibling) {
        try {
            object.material.image = decode_image(load_sibling(texture), texture);
            object.material.image_tint = glm::vec3(1.0f);
            object.material.image_mapping = ImageMapping::UV;
        } catch (const std::exception& e) {
            warn("texture '" + texture + "' was not loaded: " + e.what());
        }
    }
    if (!paint.empty()) {
        if (!object.material.image) object.material.base_color = glm::vec3(1.0f);
        detail::paint_faces(mesh, object.material, paint, false, warn);
        if (mesh.positions.size() > max_vertices) bad("the PLY file has more than " + std::to_string(max_vertices) + " vertices once colored");
    }
    object.transform.translation = center_on_bounds(mesh);
    object.mesh = std::make_shared<const Mesh>(std::move(mesh));
    result.objects.push_back(std::move(object));
    return result;
}

// ---------------------------------------------------------------- OBJ
ObjFiles export_obj(const Scene& scene, const std::vector<ObjectId>& objects, float scale, const std::string& stem,
                    MeshExportStats* stats) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) bad("the scale must be greater than 0");
    const std::vector<const Object*> chosen = objects_to_write(scene, objects);
    ObjFiles files;
    Text obj;
    std::ostringstream mtl;
    obj << "# Shapeword OBJ, Y up\nmtllib " << token(stem) << ".mtl\n";
    mtl << "# Shapeword materials\n";
    std::map<const Image*, std::string> image_files;
    std::set<std::string> material_names;
    std::size_t base_v = 1, base_vt = 1, base_vn = 1;
    MeshExportStats s;
    for (const Object* o : chosen) {
        const Mesh m = world_mesh(scene, *o, scale);
        ++s.objects;
        s.triangles += m.triangle_count();
        if (!ops::is_closed(*o->shown_mesh())) s.open_parts.push_back(o->name);
        // One material per object, named after it.
        std::string material = token(o->name);
        for (int k = 2; material_names.count(material); ++k) material = token(o->name) + "_" + std::to_string(k);
        material_names.insert(material);
        const Material& mat = o->material;
        const float ns = 1000.0f * (1.0f - mat.roughness) * (1.0f - mat.roughness);  // Blender's mapping
        mtl << "\nnewmtl " << material << "\n";
        mtl << "Kd " << number(mat.base_color.r) << ' ' << number(mat.base_color.g) << ' ' << number(mat.base_color.b) << "\n";
        mtl << "Ks 0.5 0.5 0.5\nNs " << number(ns) << "\nNi " << number(mat.ior) << "\n";
        mtl << "Pr " << number(mat.roughness) << "\nPm " << number(mat.metallic) << "\n";
        if (mat.emits()) {
            const glm::vec3 e = mat.emission * mat.emission_strength;
            mtl << "Ke " << number(e.r) << ' ' << number(e.g) << ' ' << number(e.b) << "\n";
        }
        const float dissolve = mat.alpha_mode == AlphaMode::Blend ? std::clamp(mat.opacity, 0.0f, 1.0f) : 1.0f;
        if (mat.transmission > 0.0f) {
            mtl << "Tf " << number(mat.base_color.r) << ' ' << number(mat.base_color.g) << ' ' << number(mat.base_color.b) << "\n";
            mtl << "illum 7\nd 1\n";
        } else {
            mtl << "illum 2\nd " << number(dissolve) << "\n";
        }
        // The pictures, each written once: as it came, or as PNG when it was made here.
        const auto picture_file = [&](const std::shared_ptr<const Image>& image) {
            auto it = image_files.find(image.get());
            if (it == image_files.end()) {
                const bool jpeg = !image->encoded.empty() && image->mime_type == "image/jpeg";
                const std::string file = token(stem) + "_" + std::to_string(image_files.size() + 1) + (jpeg ? ".jpg" : ".png");
                it = image_files.emplace(image.get(), file).first;
                files.images.emplace_back(file, !image->encoded.empty() ? image->encoded : encode_png_rgba(image->width, image->height, image->rgba.data()));
            }
            return it->second;
        };
        if (!m.uvs.empty() && mat.image_mapping == ImageMapping::UV) {
            if (mat.image) {
                mtl << "map_Kd " << picture_file(mat.image) << "\n";
                if (mat.alpha_mode != AlphaMode::Opaque && mat.image->has_transparency()) mtl << "map_d " << picture_file(mat.image) << "\n";
            }
            if (mat.normal_map) mtl << "norm " << picture_file(mat.normal_map) << "\n";
            // One glTF picture often packs both (green roughness, blue metallic), which OBJ readers
            // cannot pick apart: only separate pictures are written.
            if (mat.roughness_map && mat.roughness_map != mat.metallic_map) mtl << "map_Pr " << picture_file(mat.roughness_map) << "\n";
            if (mat.metallic_map && mat.roughness_map != mat.metallic_map) mtl << "map_Pm " << picture_file(mat.metallic_map) << "\n";
            if (mat.emission_map) mtl << "map_Ke " << picture_file(mat.emission_map) << "\n";
        } else if (mat.image && !mat.image->encoded.empty() && !m.uvs.empty()) {
            mtl << "map_Kd " << picture_file(mat.image) << "\n";
        }

        obj.out.reserve(obj.out.size() + m.positions.size() * 100 + m.indices.size() * 12);
        obj << "o " << token(o->name) << "\n";
        for (const glm::vec3& p : m.positions) {
            const glm::vec3 v = z_up_to_y_up(p);
            obj << "v " << v.x << ' ' << v.y << ' ' << v.z << '\n';
            s.bounds.expand(v);
        }
        const bool uvs = m.uvs.size() == m.positions.size();
        if (uvs) {
            for (const glm::vec2& t : m.uvs) obj << "vt " << t.x << ' ' << (1.0f - t.y) << '\n';
        }
        const bool normals = m.normals.size() == m.positions.size();
        if (normals) {
            for (const glm::vec3& n0 : m.normals) {
                const glm::vec3 n = z_up_to_y_up(n0);
                obj << "vn " << n.x << ' ' << n.y << ' ' << n.z << '\n';
            }
        }
        obj << "usemtl " << material << "\ns off\n";
        for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            obj << 'f';
            for (int k = 0; k < 3; ++k) {
                const std::size_t v = m.indices[i + static_cast<std::size_t>(k)];
                obj << ' ' << (base_v + v);
                if (uvs || normals) obj << '/';
                if (uvs) obj << (base_vt + v);
                if (normals) obj << '/' << (base_vn + v);
            }
            obj << '\n';
        }
        base_v += m.positions.size();
        if (uvs) base_vt += m.positions.size();
        if (normals) base_vn += m.positions.size();
    }
    files.obj = std::move(obj.out);
    files.mtl = mtl.str();
    if (stats) *stats = std::move(s);
    return files;
}

namespace {

struct ObjMaterial {
    Material material;
    std::string texture;            // map_Kd file name
    std::string alpha_texture;      // map_d: how much of the surface is there
    std::string normal_texture;     // norm, or map_Bump / bump when it holds normals
    std::string roughness_texture;  // map_Pr
    std::string metallic_texture;   // map_Pm
    std::string emission_texture;   // map_Ke
};

// The file name of a map line (the last word; options such as -s and -bm come before it) and the
// value of one option, if given.
std::string map_file(std::string_view rest, const char* option = nullptr, float* value = nullptr) {
    std::string_view last;
    std::string_view previous;
    for (std::string_view part = word(rest); !part.empty(); part = word(rest)) {
        if (option && value && previous == option) {
            try {
                *value = std::stof(std::string(part));
            } catch (const std::exception&) {
            }
        }
        previous = part;
        last = part;
    }
    return std::string(last);
}

std::map<std::string, ObjMaterial> read_mtl(const std::vector<std::uint8_t>& bytes, std::vector<std::string>& warnings) {
    std::map<std::string, ObjMaterial> out;
    ObjMaterial* current = nullptr;
    bool have_pr = false;
    Lines lines{std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())};
    std::string_view line;
    while (lines.next(line)) {
        std::string_view rest = line;
        const std::string_view w = word(rest);
        if (w.empty() || w[0] == '#') continue;
        if (w == "newmtl") {
            const std::string name(trim(rest));
            current = &out[name];
            current->material.base_color = glm::vec3(0.6038f);
            have_pr = false;
            continue;
        }
        if (!current) continue;
        try {
            if (w == "Kd") {
                current->material.base_color = clamp01(floats3(rest, "color", lines.number, 1));
            } else if (w == "Ns" && !have_pr) {
                const float ns = std::clamp(parse_float(word(rest), "number", lines.number), 0.0f, 1000.0f);
                current->material.roughness = 1.0f - std::sqrt(ns / 1000.0f);
            } else if (w == "Pr") {
                current->material.roughness = std::clamp(parse_float(word(rest), "number", lines.number), 0.0f, 1.0f);
                have_pr = true;
            } else if (w == "Pm") {
                current->material.metallic = std::clamp(parse_float(word(rest), "number", lines.number), 0.0f, 1.0f);
            } else if (w == "Ke") {
                const glm::vec3 e = glm::max(floats3(rest, "color", lines.number, 1), glm::vec3(0.0f));
                const float strength = std::max({e.r, e.g, e.b});
                if (strength > 0.0f) {
                    current->material.emission = e / std::max(strength, 1.0f);
                    current->material.emission_strength = std::min(std::max(strength, 1.0f), 1000.0f);
                }
            } else if (w == "Ni") {
                current->material.ior = std::clamp(parse_float(word(rest), "number", lines.number), 1.0f, 3.0f);
            } else if (w == "illum") {
                const std::string_view v = word(rest);
                if (v == "4" || v == "6" || v == "7" || v == "9") current->material.transmission = 1.0f;
            } else if (w == "map_Kd") {
                current->texture = map_file(rest);
            } else if (w == "d" || w == "Tr") {
                // Dissolve: 1 is solid; Tr is its opposite.
                float d = std::clamp(parse_float(word(rest), "number", lines.number), 0.0f, 1.0f);
                if (w == "Tr") d = 1.0f - d;
                current->material.opacity = d;
                if (d < 1.0f && current->material.transmission <= 0.0f) current->material.alpha_mode = AlphaMode::Blend;
            } else if (w == "map_d") {
                current->alpha_texture = map_file(rest);
            } else if (w == "norm" || w == "map_Bump" || w == "map_bump" || w == "bump") {
                float strength = 1.0f;
                current->normal_texture = map_file(rest, "-bm", &strength);
                current->material.normal_strength = std::clamp(strength, 0.0f, 10.0f);
            } else if (w == "map_Pr") {
                current->roughness_texture = map_file(rest);
            } else if (w == "map_Pm") {
                current->metallic_texture = map_file(rest);
            } else if (w == "map_Ke") {
                current->emission_texture = map_file(rest);
            }
        } catch (const std::invalid_argument& e) {
            warnings.push_back(std::string("material file: ") + e.what());
        }
    }
    return out;
}

// A copy of `color` (or of a plain picture of `fallback` when there is none) whose alpha is the
// brightness of `alpha`, read at the same place.
std::shared_ptr<const Image> with_alpha_of(const std::shared_ptr<const Image>& color, const Image& alpha, const glm::vec3& fallback) {
    auto out = std::make_shared<Image>();
    if (color) {
        *out = *color;
    } else {
        out->width = alpha.width;
        out->height = alpha.height;
        out->rgba.assign(static_cast<std::size_t>(alpha.width) * static_cast<std::size_t>(alpha.height) * 4, 255);
        const auto encode = [](float c) {
            c = std::clamp(c, 0.0f, 1.0f);
            return static_cast<std::uint8_t>(std::lround((c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f) * 255.0f));
        };
        for (std::size_t i = 0; i < out->rgba.size(); i += 4) {
            out->rgba[i] = encode(fallback.r);
            out->rgba[i + 1] = encode(fallback.g);
            out->rgba[i + 2] = encode(fallback.b);
        }
    }
    out->encoded.clear();  // changed: written anew as PNG
    out->mime_type = "image/png";
    if (out->width <= 0 || out->height <= 0 || alpha.width <= 0 || alpha.height <= 0) return color;
    for (int y = 0; y < out->height; ++y) {
        const int ay = y * alpha.height / out->height;
        for (int x = 0; x < out->width; ++x) {
            const int ax = x * alpha.width / out->width;
            const std::uint8_t* a = &alpha.rgba[(static_cast<std::size_t>(ay) * static_cast<std::size_t>(alpha.width) + static_cast<std::size_t>(ax)) * 4];
            // A grey picture's brightness, or its own alpha where it has one.
            const int value = a[3] < 255 ? a[3] : (a[0] * 54 + a[1] * 183 + a[2] * 19) / 256;
            out->rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(out->width) + static_cast<std::size_t>(x)) * 4 + 3] =
                static_cast<std::uint8_t>(value);
        }
    }
    return out;
}

// Whether nearly all the see-through pixels are fully see-through (a leaf, a fence): cut out, not blended.
bool mostly_cut_out(const Image& image) {
    std::size_t partial = 0, clear = 0;
    for (std::size_t i = 3; i < image.rgba.size(); i += 4) {
        partial += image.rgba[i] > 8 && image.rgba[i] < 247;
        clear += image.rgba[i] <= 8;
    }
    return partial * 10 < clear;
}

// A tangent-space normal map is mostly light blue (128, 128, 255); a height map is grey.
bool looks_like_normal_map(const Image& image) {
    double r = 0.0, g = 0.0, b = 0.0;
    const std::size_t pixels = image.rgba.size() / 4;
    if (pixels == 0) return false;
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
        r += image.rgba[i];
        g += image.rgba[i + 1];
        b += image.rgba[i + 2];
    }
    r /= static_cast<double>(pixels) * 255.0;
    g /= static_cast<double>(pixels) * 255.0;
    b /= static_cast<double>(pixels) * 255.0;
    return b > 0.7 && std::abs(r - 0.5) < 0.15 && std::abs(g - 0.5) < 0.15;
}

}  // namespace

ImportResult import_obj(const std::vector<std::uint8_t>& file, const SiblingLoader& load_sibling, std::size_t max_vertices) {
    ImportResult result;
    std::set<std::string> warned;
    const auto warn = [&](const std::string& text) {
        if (warned.insert(text).second) result.warnings.push_back(text);
    };
    std::vector<glm::vec3> v, vn;
    std::vector<glm::vec2> vt;
    std::map<std::string, ObjMaterial> materials;
    std::map<std::string, std::shared_ptr<const Image>> textures;

    // The object being read: corners deduplicated by their (v, vt, vn) triple.
    struct Building {
        std::string name;
        std::string material;
        std::vector<std::uint32_t> indices;
        std::vector<std::array<std::int64_t, 3>> corners;
        struct KeyHash {
            std::size_t operator()(const std::array<std::int64_t, 3>& k) const {
                return static_cast<std::size_t>((static_cast<std::uint64_t>(k[0]) * 0x9E3779B97F4A7C15ull) ^
                                                (static_cast<std::uint64_t>(k[1]) * 0xC2B2AE3D27D4EB4Full) ^
                                                (static_cast<std::uint64_t>(k[2]) * 0x165667B19E3779F9ull));
            }
        };
        std::unordered_map<std::array<std::int64_t, 3>, std::uint32_t, KeyHash> lookup;
    };
    Building current;
    current.name = "Imported";
    std::size_t total_corners = 0;
    std::map<std::string, int> name_uses;

    const auto finish = [&]() {
        if (current.indices.empty()) return;
        Mesh mesh;
        bool has_uv = true, has_normal = true;
        for (const auto& c : current.corners) {
            has_uv = has_uv && c[1] >= 0;
            has_normal = has_normal && c[2] >= 0;
        }
        for (const auto& c : current.corners) {
            mesh.positions.push_back(y_up_to_z_up(v[static_cast<std::size_t>(c[0])]));
            if (has_uv) {
                const glm::vec2 t = vt[static_cast<std::size_t>(c[1])];
                mesh.uvs.emplace_back(t.x, 1.0f - t.y);
            }
            if (has_normal) {
                const glm::vec3 n = vn[static_cast<std::size_t>(c[2])];
                mesh.normals.push_back(glm::length(n) > 0.0f ? glm::normalize(y_up_to_z_up(n)) : glm::vec3(0, 0, 1));
            }
        }
        mesh.indices = std::move(current.indices);
        if (!has_normal) add_normals(mesh);
        ImportedObject object;
        const int uses = name_uses[current.name]++;
        object.name = uses == 0 ? current.name : current.name + "." + std::to_string(uses);
        object.material.base_color = glm::vec3(0.6038f);
        if (const auto it = materials.find(current.material); it != materials.end()) {
            const ObjMaterial& source = it->second;
            object.material = source.material;
            const auto load = [&](const std::string& name) -> std::shared_ptr<const Image> {
                if (name.empty()) return nullptr;
                auto tex = textures.find(name);
                if (tex == textures.end()) {
                    std::shared_ptr<const Image> image;
                    try {
                        image = decode_image(load_sibling(name), name);
                    } catch (const std::exception& e) {
                        warn("texture '" + name + "' was not loaded: " + e.what());
                    }
                    tex = textures.emplace(name, image).first;
                }
                return tex->second;
            };
            const bool any = !source.texture.empty() || !source.alpha_texture.empty() || !source.normal_texture.empty() ||
                             !source.roughness_texture.empty() || !source.metallic_texture.empty() || !source.emission_texture.empty();
            if (any && mesh.uvs.empty()) {
                warn("textures need texture coordinates ('vt'), which some objects do not have");
            } else if (any) {
                Material& m = object.material;
                m.image = load(source.texture);
                // See-through: the alpha of a separate map_d picture (its brightness), or of the color picture.
                if (std::shared_ptr<const Image> alpha = load(source.alpha_texture)) {
                    m.image = with_alpha_of(m.image, *alpha, m.base_color);
                }
                if (m.image && m.image->has_transparency() && m.transmission <= 0.0f) {
                    m.alpha_mode = mostly_cut_out(*m.image) ? AlphaMode::Mask : AlphaMode::Blend;
                }
                if (std::shared_ptr<const Image> normals = load(source.normal_texture)) {
                    if (looks_like_normal_map(*normals)) {
                        m.normal_map = normals;
                    } else {
                        warn("bump maps that hold heights, not normals, are not used ('" + source.normal_texture + "')");
                    }
                }
                m.roughness_map = load(source.roughness_texture);
                m.metallic_map = load(source.metallic_texture);
                if ((m.emission_map = load(source.emission_texture)) && !m.emits()) {
                    m.emission = glm::vec3(1.0f);
                    m.emission_strength = 1.0f;
                }
                if (m.image) m.image_tint = glm::vec3(1.0f);
                if (m.image || m.has_maps()) m.image_mapping = ImageMapping::UV;
            }
        } else if (!current.material.empty()) {
            warn("material '" + current.material + "' is not in the material library");
        }
        object.transform.translation = center_on_bounds(mesh);
        object.mesh = std::make_shared<const Mesh>(std::move(mesh));
        result.objects.push_back(std::move(object));
        current.indices.clear();
        current.corners.clear();
        current.lookup.clear();
    };

    // Lines Blender reads past are skipped, not fatal: one warning of each kind, naming its first line.
    std::set<std::string> kinds_warned;
    const auto warn_first = [&](const std::string& kind, std::size_t line) {
        if (kinds_warned.insert(kind).second) warn(kind + " (first on line " + std::to_string(line) + ")");
    };
    const auto unreadable = [&](std::size_t line, const char* what) {
        warn_first("read " + std::string(what) + " with missing or unreadable numbers as 0", line);
    };
    // The index a face corner names, or -1 (the face is skipped) if it is not a number or names nothing.
    const auto resolve = [&](std::string_view w, std::size_t count, std::size_t line, const char* what) -> std::int64_t {
        std::int64_t index = 0;
        const auto r = std::from_chars(w.data(), w.data() + w.size(), index);
        if (r.ec != std::errc() || r.ptr != w.data() + w.size() || index == 0) {
            warn_first("skipped faces with unreadable " + std::string(what) + " indices", line);
            return -1;
        }
        const std::int64_t i = index > 0 ? index - 1 : static_cast<std::int64_t>(count) + index;
        if (i < 0 || i >= static_cast<std::int64_t>(count)) {
            warn_first("skipped faces that name " + std::string(what) + "s that do not exist", line);
            return -1;
        }
        return i;
    };

    Lines lines{std::string_view(reinterpret_cast<const char*>(file.data()), file.size())};
    std::string_view line;
    bool any_o = false;
    std::vector<std::uint32_t> polygon;
    std::vector<std::array<std::int64_t, 3>> keys;
    const auto repeats_a_vertex = [](const std::vector<std::array<std::int64_t, 3>>& k) {
        std::set<std::int64_t> seen;
        for (const auto& c : k) {
            if (!seen.insert(c[0]).second) return true;
        }
        return false;
    };
    // Splits the corners into loops where a vertex comes again, drops loops that repeat another's
    // vertices, and fills the rest: holes inside outlines.
    const auto face_with_loops = [&](const std::vector<std::array<std::int64_t, 3>>& k, const std::vector<std::uint32_t>& corner_of) {
        std::vector<std::vector<std::size_t>> loops;  // positions in k
        std::vector<std::size_t> open;
        for (std::size_t i = 0; i < k.size(); ++i) {
            std::size_t j = 0;
            while (j < open.size() && k[open[j]][0] != k[i][0]) ++j;
            if (j < open.size()) {
                loops.emplace_back(open.begin() + static_cast<std::ptrdiff_t>(j), open.end());
                open.resize(j + 1);  // the repeated vertex stays, for whatever follows it
            } else {
                open.push_back(i);
            }
        }
        if (open.size() >= 3) loops.push_back(open);
        std::vector<std::vector<glm::dvec3>> points;
        std::vector<std::vector<std::size_t>> kept;
        std::set<std::set<std::int64_t>> seen;
        for (const auto& loop : loops) {
            if (loop.size() < 3) continue;
            std::set<std::int64_t> ids;
            for (const std::size_t i : loop) ids.insert(k[i][0]);
            if (!seen.insert(ids).second) continue;
            kept.push_back(loop);
            points.emplace_back();
            for (const std::size_t i : loop) points.back().emplace_back(v[static_cast<std::size_t>(k[i][0])]);
        }
        std::vector<std::size_t> flat;
        for (const auto& loop : kept) flat.insert(flat.end(), loop.begin(), loop.end());
        for (const auto& t : ops::triangulate_loops(points)) {
            current.indices.insert(current.indices.end(), {corner_of[flat[t[0]]], corner_of[flat[t[1]]], corner_of[flat[t[2]]]});
        }
    };
    std::vector<glm::dvec3> polygon_points;
    std::vector<std::array<std::size_t, 3>> polygon_triangles;
    while (lines.next(line)) {
        std::string_view rest = line;
        const std::string_view w = word(rest);
        if (w.empty() || w[0] == '#') continue;
        if (w == "v") {
            if (v.size() >= max_vertices) bad("the OBJ file has more than " + std::to_string(max_vertices) + " vertices");
            glm::vec3 p;
            if (!floats3_forgiving(rest, 3, p)) unreadable(lines.number, "vertices");
            v.push_back(p);
        } else if (w == "vt") {
            if (vt.size() >= max_vertices) bad("the OBJ file has more than " + std::to_string(max_vertices) + " texture coordinates");
            glm::vec3 t;
            if (!floats3_forgiving(rest, 1, t)) unreadable(lines.number, "texture coordinates");
            vt.emplace_back(t.x, t.y);
        } else if (w == "vn") {
            if (vn.size() >= max_vertices) bad("the OBJ file has more than " + std::to_string(max_vertices) + " normals");
            glm::vec3 n;
            if (!floats3_forgiving(rest, 3, n)) unreadable(lines.number, "normals");
            vn.push_back(n);
        } else if (w == "f") {
            if (current.lookup.empty()) {  // most corners are a vertex's own: room for them up front
                current.lookup.reserve(v.size() + v.size() / 4);
                current.corners.reserve(v.size());
            }
            polygon.clear();
            keys.clear();
            bool usable = true;
            for (std::string_view corner = word(rest); !corner.empty() && usable; corner = word(rest)) {
                std::array<std::int64_t, 3> key{-1, -1, -1};
                if (std::count(corner.begin(), corner.end(), '/') > 2) {  // v/vt/vn at most
                    warn_first("skipped faces with corners of more than three numbers", lines.number);
                    usable = false;
                    break;
                }
                std::size_t part = 0;
                for (int k = 0; k < 3 && part <= corner.size(); ++k) {
                    std::size_t slash = corner.find('/', part);
                    if (slash == std::string_view::npos) slash = corner.size();
                    const std::string_view piece = corner.substr(part, slash - part);
                    if (!piece.empty()) {
                        key[static_cast<std::size_t>(k)] = resolve(piece, k == 0 ? v.size() : k == 1 ? vt.size() : vn.size(), lines.number,
                                                                   k == 0 ? "vertex" : k == 1 ? "texture coordinate" : "normal");
                        usable = usable && key[static_cast<std::size_t>(k)] >= 0;
                    } else if (k == 0) {
                        warn_first("skipped faces with a corner that names no vertex", lines.number);
                        usable = false;
                    }
                    part = slash + 1;
                    if (slash == corner.size()) break;
                }
                keys.push_back(key);
            }
            if (!usable) continue;
            // A vertex named twice in a row adds nothing.
            for (std::size_t k = 0; k < keys.size() && keys.size() > 1;) {
                if (keys[k][0] == keys[(k + 1) % keys.size()][0]) keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(k));
                else ++k;
            }
            for (const auto& key : keys) {
                auto [it, added] = current.lookup.emplace(key, static_cast<std::uint32_t>(current.corners.size()));
                if (added) {
                    current.corners.push_back(key);
                    if (++total_corners > max_vertices) bad("the OBJ file has more than " + std::to_string(max_vertices) + " distinct corners");
                }
                polygon.push_back(it->second);
            }
            if (polygon.size() < 3) {
                warn("faces with fewer than three corners (points and lines) were skipped");
                continue;
            }
            if (polygon.size() == 3) {
                current.indices.insert(current.indices.end(), {polygon[0], polygon[1], polygon[2]});
            } else if (repeats_a_vertex(keys)) {
                // A face that comes back to a vertex it passed (1 2 3 4 1 5 6 7 8 5): loops, the ones
                // inside others holes in them, as some programs write faces with holes.
                face_with_loops(keys, polygon);
            } else {
                // A fan for a convex polygon, ear clipping for one that is not (an L, a letter).
                polygon_points.clear();
                for (const std::uint32_t c : polygon) polygon_points.emplace_back(v[static_cast<std::size_t>(current.corners[c][0])]);
                polygon_triangles.clear();
                detail::triangulate_polygon(polygon_points, polygon_triangles);
                for (const auto& t : polygon_triangles) current.indices.insert(current.indices.end(), {polygon[t[0]], polygon[t[1]], polygon[t[2]]});
            }
            if (current.indices.size() / 3 > 4 * max_vertices) bad("the OBJ file has too many faces");
        } else if (w == "o" || (w == "g" && !any_o)) {
            any_o = any_o || w == "o";
            finish();
            const std::string name(trim(rest));
            if (!name.empty() && name != "default") current.name = name;
        } else if (w == "usemtl") {
            const std::string name(trim(rest));
            if (name != current.material) {
                finish();  // keeps the object's name: the next part gets ".1", ".2", ...
                current.material = name;
            }
        } else if (w == "mtllib") {
            for (std::string_view lib = word(rest); !lib.empty(); lib = word(rest)) {
                try {
                    std::map<std::string, ObjMaterial> more = read_mtl(load_sibling(std::string(lib)), result.warnings);
                    materials.insert(more.begin(), more.end());
                } catch (const std::exception& e) {
                    warn("material library '" + std::string(lib) + "' was not loaded: " + e.what());
                }
            }
        } else if (w == "l" || w == "p") {
            warn("lines and points were skipped");
        } else if (w == "curv" || w == "surf" || w == "cstype") {
            warn("curves and free-form surfaces were skipped");
        }
    }
    finish();
    if (result.objects.empty()) bad("the OBJ file has no faces");
    return result;
}

}  // namespace shapeword::io
