#include "shapeword/io/mesh_files.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include <glm/gtc/matrix_transform.hpp>

#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "polygons.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::io {
namespace {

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
    const auto r = std::from_chars(w.data(), w.data() + w.size(), v);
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
        const auto r = std::from_chars(w.data(), w.data() + w.size(), x);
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
void add_normals(Mesh& mesh) {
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
        mesh = ops::with_auto_smooth_normals(ops::weld(mesh));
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
