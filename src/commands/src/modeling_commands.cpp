#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include "args.hpp"
#include "recipes.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/fonts.hpp"
#include "shapeword/io/fbx.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/face_edit.hpp"
#include "shapeword/ops/loft.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/print_check.hpp"
#include "shapeword/ops/remesh.hpp"
#include "shapeword/ops/sculpt.hpp"
#include "shapeword/ops/sweep.hpp"
#include "shapeword/ops/terrain.hpp"
#include "shapeword/ops/text.hpp"

namespace shapeword::detail {
namespace {

constexpr std::size_t kMaxVertices = 4'000'000;  // keeps one command from exhausting memory
const glm::vec3 kDefaultColor(0.6038f);          // sRGB #cccccc, same as create_primitive

json schema(const std::string& text) {
    return json::parse(text);
}

std::optional<bool> optional_bool(const json& args, const char* key) {
    if (!args.contains(key)) return std::nullopt;
    if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
    return args.at(key).get<bool>();
}

// Object properties shared by commands that create an object.
std::string creation_properties() {
    return std::string(R"("name": {"type": "string", "description": "Object name."},)") + kCreationMaterialProperties + "," +
           kTransformProperties;
}

// centered: the shape was built at given points (a tube's path); its origin moves to the middle of
// its bounds and the location makes up for it, so it stays where the points put it but turns,
// scales and reports its location around its own middle rather than the world origin.
CommandResult add_created(Scene& scene, Mesh mesh, const std::string& kind, const json& args, const char* fallback_name,
                          bool centered = false) {
    glm::vec3 center(0.0f);
    if (centered) {
        const Bounds bounds = mesh.bounds();
        if (!bounds.empty) center = (bounds.min + bounds.max) * 0.5f;
        for (glm::vec3& p : mesh.positions) p -= center;
    }
    Object object;
    object.mesh = std::make_shared<const Mesh>(std::move(mesh));
    if (centered) {
        Recipe recipe;
        recipe.origin = center;
        object.recipe = std::make_shared<const Recipe>(std::move(recipe));
    }
    object.kind = kind;
    object.name = optional_string(args, "name").value_or(fallback_name);
    if (object.name.empty()) {
        throw std::invalid_argument("'name' must not be empty");
    }
    object.material.base_color = kDefaultColor;
    apply_material_args(object.material, args);
    apply_transform_args(object.transform, args);
    object.transform.translation += glm::mat3(object.transform.matrix()) * center;
    const ObjectId id = scene.add(std::move(object));
    return CommandResult::success({{"created", describe(scene, *scene.find(id))}});
}

// The object's world matrix, refusing transforms that flatten it (scale 0), which cannot be inverted.
glm::mat4 invertible_matrix(const Scene& scene, const Object& object) {
    const glm::mat4 m = scene.world_matrix(object);
    if (std::abs(glm::determinant(glm::mat3(m))) < 1e-12f) {
        throw std::invalid_argument("'" + object.name + "' has a zero scale on some axis; give it a non-zero scale first");
    }
    return m;
}

int axis_index(const std::string& axis) {
    if (axis == "x" || axis == "X") return 0;
    if (axis == "y" || axis == "Y") return 1;
    if (axis == "z" || axis == "Z") return 2;
    throw std::invalid_argument("'axis' must be \"x\", \"y\" or \"z\"");
}

void replace_mesh(Object& object, Mesh mesh) {
    if (mesh.vertex_count() > kMaxVertices) {
        throw std::invalid_argument("the result would have " + std::to_string(mesh.vertex_count()) +
                                    " vertices, more than the limit of " + std::to_string(kMaxVertices));
    }
    object.mesh = std::make_shared<const Mesh>(std::move(mesh));
    object.kind = "mesh";
}

ops::BooleanOp boolean_op(const std::string& name) {
    if (name == "union") return ops::BooleanOp::Union;
    if (name == "difference") return ops::BooleanOp::Difference;
    if (name == "intersect") return ops::BooleanOp::Intersection;
    throw std::invalid_argument("'operation' must be \"union\", \"difference\" or \"intersect\"");
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

constexpr std::uintmax_t kMaxImportBytes = 512ull * 1024 * 1024;

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) throw std::invalid_argument("cannot read '" + utf8(path) + "': " + error.message());
    if (size > kMaxImportBytes) throw std::invalid_argument("'" + utf8(path) + "' is larger than 512 MB");
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    if (!in) throw std::invalid_argument("cannot read '" + utf8(path) + "'");
    return bytes;
}

std::string lower_extension(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    for (char& ch : extension) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return extension;
}

// Buffers a .gltf names must be plain relative files next to it (or in a subfolder): no absolute
// paths, no "..", no URL schemes.
std::filesystem::path buffer_path(const std::filesystem::path& folder, const std::string& uri, const char* what = "glTF file") {
    std::string decoded;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && std::isxdigit(static_cast<unsigned char>(uri[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(uri[i + 2]))) {
            decoded.push_back(static_cast<char>(std::stoi(uri.substr(i + 1, 2), nullptr, 16)));
            i += 2;
        } else {
            decoded.push_back(uri[i]);
        }
    }
    const std::filesystem::path relative(std::u8string(decoded.begin(), decoded.end()));
    bool safe = !decoded.empty() && decoded.find(':') == std::string::npos && relative.is_relative() && !relative.has_root_path();
    for (const auto& part : relative) safe = safe && part != "..";
    if (!safe) throw std::invalid_argument(std::string("the ") + what + " refers to '" + uri + "', which is outside its folder; only files next to it can be read");
    return folder / relative;
}

// Writes through a temporary file and a rename, so a failed write never leaves half a file behind.
void write_file_atomically(const std::filesystem::path& path, const void* data, std::size_t size) {
    std::filesystem::path temp = path;
    temp += ".partial";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!out) {
            out.close();
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            throw std::runtime_error("could not write '" + utf8(path) + "'");
        }
    }
    std::error_code error;
    std::filesystem::rename(temp, path, error);
    if (error) {
        std::filesystem::remove(temp, error);
        throw std::runtime_error("could not write '" + utf8(path) + "'");
    }
}

// Meters per unit of a mesh file.
float unit_scale(const std::string& unit) {
    if (unit == "mm") return 1000.0f;
    if (unit == "cm") return 100.0f;
    if (unit == "m") return 1.0f;
    throw std::invalid_argument("'units' must be \"mm\", \"cm\" or \"m\"");
}

std::filesystem::path export_path(const std::filesystem::path& directory, const std::string& text) {
    if (text.empty()) {
        throw std::invalid_argument("'path' must not be empty");
    }
    std::filesystem::path path(std::u8string(text.begin(), text.end()));
    if (lower_extension(path) != ".glb") {
        throw std::invalid_argument("'path' must end in .glb (binary glTF)");
    }
    if (path.is_relative()) {
        path = directory / path;
    }
    return path.lexically_normal();
}

// import_gltf with 'rig': the file's animations as clips for the skeleton that `rig_name` (a bone or a
// skinned mesh) belongs to.

// What to call an animation from `path`. A file named character@Walk.fbx (Unity's and Mixamo's
// habit) names its one animation, and so does a file whose one animation has only an exporter's
// name (Mixamo's "mixamo.com", "Take 001"): Walking.fbx gives "Walking".
std::string clip_name(const std::filesystem::path& path, const std::string& name, std::size_t count) {
    if (count != 1) return name;
    const std::u8string stem8 = path.stem().u8string();
    const std::string stem(stem8.begin(), stem8.end());
    const std::size_t at = stem.find('@');
    if (at != std::string::npos && at + 1 < stem.size()) return stem.substr(at + 1);
    std::string lower;
    for (const char ch : name) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    std::string last = lower.substr(lower.find_last_of('|') == std::string::npos ? 0 : lower.find_last_of('|') + 1);
    const bool take = last.rfind("take", 0) == 0 && last.find_first_not_of("0123456789 _", 4) == std::string::npos;
    const bool generic = lower.empty() || lower.find("mixamo.com") != std::string::npos || take || last == "default take";
    return generic && !stem.empty() ? stem : name;
}

CommandResult load_rig_animations(Scene& scene, const std::string& rig_name, const std::filesystem::path& path, const std::string& extension,
                                  const io::BufferLoader& loader, const std::string& animation, bool animation_given, io::RigOptions options) {
    const Object* named = scene.find_by_name(rig_name);
    if (named == nullptr) throw std::invalid_argument("'rig': there is no object named '" + rig_name + "'");
    std::vector<ObjectId> seeds;
    if (named->type == ObjectType::Bone) {
        seeds.push_back(named->id);
    } else if (!named->skin.bones.empty()) {
        seeds = named->skin.bones;
    } else {
        throw std::invalid_argument("'rig' must name a bone or a mesh bound to bones; '" + rig_name + "' is neither");
    }
    const auto bone_above = [&](const Object& o) -> const Object* {
        const Object* p = o.parent != 0 ? scene.find(o.parent) : nullptr;
        return p != nullptr && p->type == ObjectType::Bone ? p : nullptr;
    };
    // The whole skeleton: from the top bone of each seed, every bone below, parents first.
    std::vector<ObjectId> order;
    std::set<ObjectId> seen;
    for (const ObjectId seed : seeds) {
        const Object* top = scene.find(seed);
        if (top == nullptr) continue;
        while (const Object* up = bone_above(*top)) top = up;
        if (!seen.insert(top->id).second) continue;
        order.push_back(top->id);
        for (std::size_t i = order.size() - 1; i < order.size(); ++i) {
            for (const ObjectId child : scene.children(order[i])) {
                const Object* c = scene.find(child);
                if (c != nullptr && c->type == ObjectType::Bone && seen.insert(child).second) order.push_back(child);
            }
        }
    }
    // Each bone's rest relative to the bone above: from where the skins were bound, which posing does
    // not change; the top bones (and any no skin was bound to) where they are now.
    std::map<ObjectId, glm::mat4> bound;
    for (const Object& o : scene.objects()) {
        for (std::size_t i = 0; i < o.skin.bones.size() && i < o.skin.bind_bones.size(); ++i) bound.emplace(o.skin.bones[i], o.skin.bind_bones[i]);
    }
    std::vector<io::RigBone> rig;
    std::map<ObjectId, std::size_t> index;
    if (const Object* holder = scene.find(order.empty() ? 0 : scene.find(order.front())->parent)) options.world = scene.world_matrix(*holder);
    for (const ObjectId id : order) {
        const Object& bone = *scene.find(id);
        io::RigBone r;
        r.name = bone.name;
        r.rest = bone.transform.matrix();
        if (const Object* up = bone_above(bone)) {
            r.parent = index.at(up->id);
            const auto a = bound.find(up->id), b = bound.find(id);
            if (a != bound.end() && b != bound.end()) r.rest = glm::inverse(a->second) * b->second;
        }
        index[id] = rig.size();
        rig.push_back(std::move(r));
    }
    const io::ImportResult imported = extension == ".fbx" ? io::import_fbx(read_file(path), loader, 4'000'000, animation, &rig, &options)
                                                           : io::import_gltf(read_file(path), loader, 4'000'000, animation, &rig, &options);
    bool playing = false;
    for (const ObjectId id : order) playing = playing || !scene.find(id)->animation.plays.empty();
    std::set<std::size_t> matched;
    for (const io::ImportedObject& o : imported.objects) {
        if (o.rig_bone != SIZE_MAX) matched.insert(o.rig_bone);
    }
    json clips = json::array();
    std::string played;
    for (std::size_t c = 0; c < imported.clips.size(); ++c) {
        const io::ImportedClip& source = imported.clips[c];
        Clip clip;
        clip.name = clip_name(path, source.name, imported.clips.size());
        clip.length = source.length;
        for (const auto& [object, track] : source.tracks) {
            const std::size_t bone = imported.objects[object].rig_bone;
            if (bone != SIZE_MAX) clip.tracks[order[bone]] = std::make_shared<ClipTrack>(track);
        }
        if (clip.tracks.empty()) continue;
        const std::string name = scene.add_clip(std::move(clip));
        if (c == imported.play && (animation_given || !playing)) {
            play_clip(scene, name, ClipPlay{});
            played = name;
        }
        json j = clip_to_json(scene, *scene.find_clip(name), true);
        j.erase("moves");
        j.erase("objects_not_listed");
        j.erase("plays");
        clips.push_back(std::move(j));
    }
    json result = {{"rig", scene.find(order.front())->name}, {"bones_matched", matched.size()}, {"rig_bones", rig.size()}, {"clips", clips}};
    if (!imported.retargeted.empty()) {
        json pairs = json::object();
        for (const auto& [file_bone, rig_bone] : imported.retargeted) pairs[rig_bone] = file_bone;
        result["retargeted"] = pairs;
    }
    if (matched.size() < rig.size()) {
        json missing = json::array();
        for (std::size_t b = 0; b < rig.size() && missing.size() < 10; ++b) {
            if (!matched.count(b)) missing.push_back(rig[b].name);
        }
        result["bones_not_in_file"] = missing;
    }
    if (!played.empty()) {
        result["playing"] = played;
    } else if (playing) {
        result["note"] = "the rig already plays a clip, so none was started: play_clip plays these";
    }
    result["animation_end"] = scene.animation_end();
    if (!imported.warnings.empty()) result["warnings"] = imported.warnings;
    return CommandResult::success(result);
}

// ---- Imported parts and later versions of their file ----

// Where each imported part comes from. Parts of the same name are told apart by their order.
std::vector<ImportSource> import_sources(const io::ImportResult& imported, const std::string& file, float factor) {
    std::map<std::string, int> seen;
    std::vector<ImportSource> sources;
    for (const io::ImportedObject& o : imported.objects) {
        const int number = ++seen[o.name];
        ImportSource s;
        s.file = file;
        s.part = number == 1 ? o.name : o.name + " #" + std::to_string(number);
        s.center = o.transform.translation;
        s.scale = factor;
        s.color = o.material.base_color;
        s.painted = o.material.image != nullptr;
        sources.push_back(std::move(s));
    }
    return sources;
}

Object imported_object(const io::ImportedObject& part, const ImportSource& source) {
    Object object;
    object.name = part.name;
    object.kind = "imported";
    object.mesh = part.mesh;
    object.material = part.material;
    object.transform = part.transform;
    object.transform.translation *= source.scale;
    object.transform.scale *= source.scale;
    object.source = std::make_shared<const ImportSource>(source);
    object.recipe_mesh = object.mesh;
    return object;
}

// Gives a material the file's colors, unless they were changed since the import; its finish stays.
void take_colors(Material& material, const ImportSource& old, const Material& fresh) {
    if (old.painted ? material.image == nullptr : material.image != nullptr || material.base_color != old.color) return;
    material.base_color = fresh.base_color;
    material.image = fresh.image;
    material.image_tint = fresh.image_tint;
    material.image_mapping = fresh.image_mapping;
    material.image_wrap = fresh.image_wrap;
    material.image_scale = fresh.image_scale;
}

// import_mesh with update: the parts of a new version of a file take the place of those imported before.
CommandResult update_import(Scene& scene, const io::ImportResult& imported, std::vector<ImportSource> sources, const json& args) {
    std::vector<ObjectId> old;
    if (args.contains("names")) {
        for (const std::string& name : required_names(args, "names")) {
            const Object& o = require_object(scene, name);
            if (!o.source) throw std::invalid_argument("'" + name + "' was not imported by import_mesh, or by a version before 1.37: it cannot be updated from a file");
            old.push_back(o.id);
        }
    } else {
        std::set<std::string> files;
        for (const Object& o : scene.objects()) {
            if (o.source) files.insert(o.source->file);
        }
        if (files.empty()) throw std::invalid_argument("nothing here was imported by import_mesh (or by a version before 1.37), so there is nothing to update: import it without 'update'");
        const std::string file = files.count(sources.front().file) != 0 ? sources.front().file : *files.begin();
        if (files.size() > 1 && files.count(sources.front().file) == 0) {
            throw std::invalid_argument("models from " + std::to_string(files.size()) + " files are in the scene: name the objects this one replaces in 'names'");
        }
        for (const Object& o : scene.objects()) {
            if (o.source && o.source->file == file) old.push_back(o.id);
        }
    }

    // The scale the file was imported with counts again, unless another is given or the file is of another kind.
    const ImportSource& first = *scene.find(old.front())->source;
    const auto kind = [](const std::string& file) { return lower_extension(std::filesystem::path(std::u8string(file.begin(), file.end()))); };
    if (!args.contains("scale") && kind(first.file) == kind(sources.front().file)) {
        for (ImportSource& s : sources) s.scale = first.scale;
    }

    // Which new part each old one becomes: the one of its name, or when no name is left, by their order.
    std::vector<std::string> old_parts;
    for (const ObjectId id : old) {
        const std::string& part = scene.find(id)->source->part;
        if (std::find(old_parts.begin(), old_parts.end(), part) == old_parts.end()) old_parts.push_back(part);
    }
    std::map<std::string, std::size_t> becomes;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        if (std::find(old_parts.begin(), old_parts.end(), sources[i].part) != old_parts.end()) becomes[sources[i].part] = i;
    }
    if (becomes.empty() && old_parts.size() == sources.size()) {
        for (std::size_t i = 0; i < sources.size(); ++i) becomes[old_parts[i]] = i;
    }
    if (becomes.empty()) {
        throw std::invalid_argument("none of the file's parts has the name of one in the scene ('" + old_parts.front() + "', ...), so this looks like another model: import it without 'update'");
    }

    // Where a part of the new file belongs, going by where an old one was put: in that one's parent's space.
    const auto placed = [](const Object& from, const ImportSource& was, const ImportSource& now) {
        const float ratio = now.scale / was.scale;
        Transform t = from.transform;
        t.translation = glm::vec3(from.transform.matrix() * glm::vec4(now.center * ratio - was.center, 1.0f));
        t.scale *= ratio;
        return t;
    };
    json updated = json::array(), added = json::array(), removed = json::array(), warnings = imported.warnings;
    Bounds bounds;
    std::set<ObjectId> gone;
    Object anchor;  // an old part as it was, to place new ones by
    for (const ObjectId id : old) {
        const auto it = becomes.find(scene.find(id)->source->part);
        if (it == becomes.end()) {
            gone.insert(id);
            continue;
        }
        Object& o = *scene.find(id);
        const ImportSource was = *o.source, now = sources[it->second];
        if (anchor.source == nullptr) anchor = o;
        if (o.shapes || o.skin.bound()) {
            throw std::invalid_argument("'" + o.name + "' has shape keys or bones fitted to its present shape, which a new one would not match");
        }
        if (!o.part_holds()) {
            warnings.push_back("'" + o.name + "' was reshaped since it was imported and stays as it is; delete it and update again to take the new one");
            continue;
        }
        const io::ImportedObject& part = imported.objects[it->second];
        const Transform moved = placed(o, was, now);
        // An object's origin is the middle of its shape. When that moves, what is attached to it stays where it was.
        const glm::vec3 shift = moved.translation - o.transform.translation;
        const glm::vec3 inside = glm::vec3(glm::inverse(moved.matrix()) * glm::vec4(-shift, 0.0f));
        for (const ObjectId child : scene.children(id)) {
            Object& c = *scene.find(child);
            c.transform.translation += inside;
            for (Keyframe& key : c.animation.location) key.value += inside;
        }
        if (anchor.parent == id) anchor.transform.translation += inside;
        for (Keyframe& key : o.animation.location) key.value += shift;
        o.transform = moved;
        o.mesh = part.mesh;
        o.recipe_mesh = o.mesh;
        take_colors(o.material, was, part.material);
        o.source = std::make_shared<const ImportSource>(now);
        updated.push_back(o.name);
    }
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const bool known = std::any_of(becomes.begin(), becomes.end(), [&](const auto& b) { return b.second == i; });
        if (known) continue;
        Object fresh = imported_object(imported.objects[i], sources[i]);
        const Material plain = fresh.material;
        fresh.material = anchor.material;  // the finish the model was given
        const Material before = fresh.material;
        take_colors(fresh.material, *anchor.source, plain);
        if (fresh.material == before && !(plain.base_color == before.base_color && plain.image == before.image)) fresh.material = plain;
        fresh.transform = placed(anchor, *anchor.source, sources[i]);
        fresh.parent = anchor.parent;
        fresh.collection = anchor.collection;
        added.push_back(scene.find(scene.add(std::move(fresh)))->name);
    }
    for (const ObjectId id : old) {
        const Object& o = *scene.find(id);
        if (gone.count(id) == 0) continue;
        removed.push_back(o.name);
        scene.remove(id);
    }
    ops::evaluate_modifiers(scene);
    for (const json& list : {updated, added}) {
        for (const json& name : list) bounds.expand(scene.world_bounds(*scene.find_by_name(name.get<std::string>())));
    }
    json result = {{"updated", updated}};
    if (!bounds.empty) result["size"] = to_json(bounds.size());
    if (!added.empty()) result["added"] = added;
    if (!removed.empty()) result["removed"] = removed;
    if (!warnings.empty()) result["warnings"] = warnings;
    return CommandResult::success(result);
}

}  // namespace

// Reports the rounding a bevelled extrusion got, and a warning when it is less than asked.
void note_bevel(CommandResult& result, float asked, float used) {
    if (!(asked > 0.0f)) return;
    result.data["bevel"] = used;
    if (used < asked * 0.999f) {
        if (!result.data.contains("warnings")) result.data["warnings"] = json::array();
        std::ostringstream text;
        text << "the bevel is " << used << " m instead of " << asked << " m: " << (used > 0.0f ? "more would make thin parts cross" : "the shape is too thin for one");
        result.data["warnings"].push_back(text.str());
    }
}

CommandResult edit_faces(Scene& scene, const json& args, const glm::mat4* placement) {
    Object& object = require_object(scene, required_string(args, "name"));
    if (object.type != ObjectType::Mesh || !object.mesh || object.mesh->triangle_count() == 0) {
        throw std::invalid_argument("'" + object.name + "' has no faces to edit");
    }
    const auto round3 = [](float v) { return std::round(v * 1000.0f) / 1000.0f; };
    const auto direction_word = [](const glm::vec3& n) -> json {
        static const std::pair<glm::vec3, const char*> words[] = {
            {{0, 0, 1}, "up"}, {{0, 0, -1}, "down"}, {{1, 0, 0}, "+x"}, {{-1, 0, 0}, "-x"}, {{0, 1, 0}, "+y"}, {{0, -1, 0}, "-y"}};
        for (const auto& [axis, word] : words) {
            if (glm::dot(n, axis) > 0.9998f) return word;
        }
        return to_json(n);
    };

    // Query
    ops::FaceQuery query;
    if (args.contains("facing")) {
        const json& facing = args.at("facing");
        if (facing.is_string()) {
            static const std::pair<const char*, glm::vec3> names[] = {
                {"up", {0, 0, 1}}, {"down", {0, 0, -1}}, {"+z", {0, 0, 1}}, {"-z", {0, 0, -1}}, {"+x", {1, 0, 0}},
                {"-x", {-1, 0, 0}}, {"+y", {0, 1, 0}}, {"-y", {0, -1, 0}}, {"front", {0, -1, 0}}, {"back", {0, 1, 0}},
                {"left", {-1, 0, 0}}, {"right", {1, 0, 0}}};
            const std::string word = facing.get<std::string>();
            for (const auto& [n, v] : names) {
                if (word == n) query.facing = v;
            }
            if (!query.facing) throw std::invalid_argument("'facing' must be up, down, +x, -x, +y, -y, front, back, left, right or [x, y, z]");
        } else {
            query.facing = optional_vec3(args, "facing");
            if (glm::length(*query.facing) < 1e-6f) throw std::invalid_argument("'facing' must not be [0, 0, 0]");
        }
    }
    if (auto angle = optional_number(args, "angle")) {
        if (!query.facing) throw std::invalid_argument("'angle' goes with 'facing'");
        if (!(*angle >= 0.0f && *angle <= 180.0f)) throw std::invalid_argument("'angle' must be between 0 and 180");
        query.angle = *angle;
    }
    query.outermost = optional_bool(args, "outermost").value_or(false);
    if (query.outermost && !query.facing) throw std::invalid_argument("'outermost' goes with 'facing': farthest out which way?");
    if (args.contains("within")) {
        const json& box = args.at("within");
        if (!box.is_object() || !box.contains("min") || !box.contains("max")) {
            throw std::invalid_argument("'within' must be {\"min\": [x, y, z], \"max\": [x, y, z]}");
        }
        Bounds b;
        b.min = *optional_vec3(box, "min");
        b.max = *optional_vec3(box, "max");
        b.empty = false;
        for (int k = 0; k < 3; ++k) {
            if (b.min[k] > b.max[k]) throw std::invalid_argument("'within' min must not be above max");
        }
        query.within = b;
    }
    query.at = optional_vec3(args, "at");
    const bool all = optional_bool(args, "all").value_or(false);
    if (!all && !query.facing && !query.within && !query.at) {
        throw std::invalid_argument("say which faces: 'facing', 'within', 'at' or 'all'");
    }
    if (all && (query.facing || query.within || query.at)) throw std::invalid_argument("'all' picks every face; leave out 'facing', 'within' and 'at'");

    ops::FaceEdit edit;
    edit.individual = optional_bool(args, "individual").value_or(false);
    if (auto inset = optional_number(args, "inset")) {
        if (!(*inset >= 0.0f) || !std::isfinite(*inset)) throw std::invalid_argument("'inset' must be 0 or more");
        edit.inset = *inset;
    }
    if (auto extrude = optional_number(args, "extrude")) {
        if (!std::isfinite(*extrude)) throw std::invalid_argument("'extrude' must be a number");
        edit.extrude = *extrude;
    }
    if (args.contains("scale")) {
        if (args.at("scale").is_number()) {
            edit.scale = glm::vec3(*optional_number(args, "scale"));
        } else {
            edit.scale = *optional_vec3(args, "scale");
        }
        for (int k = 0; k < 3; ++k) {
            if (!(edit.scale[k] >= 0.0f) || !std::isfinite(edit.scale[k])) throw std::invalid_argument("'scale' must be 0 or more");
        }
    }
    if (auto move = optional_vec3(args, "move")) edit.move = *move;
    if (args.contains("grid")) {
        const json& grid = args.at("grid");
        if (!grid.is_array() || grid.size() != 2 || !grid[0].is_number_integer() || !grid[1].is_number_integer() ||
            grid[0].get<long long>() < 1 || grid[1].get<long long>() < 1 || grid[0].get<long long>() * grid[1].get<long long>() > 10000) {
            throw std::invalid_argument("'grid' must be [columns, rows], whole numbers from 1, at most 10000 cells");
        }
        edit.columns = grid[0].get<int>();
        edit.rows = grid[1].get<int>();
        if (edit.extrude == 0.0f && edit.move == glm::vec3(0.0f)) {
            throw std::invalid_argument("a grid alone changes nothing you can see: give 'inset' and 'extrude' with it (windows, drawers, tiles)");
        }
    }
    const bool changes = edit.inset > 0.0f || edit.extrude != 0.0f || edit.scale != glm::vec3(1.0f) || edit.move != glm::vec3(0.0f);
    if (edit.inset > 0.0f && edit.extrude == 0.0f && edit.move == glm::vec3(0.0f)) {
        throw std::invalid_argument("an inset alone changes nothing you can see (the inner faces stay in the plane of their border): "
                                    "give 'extrude' in the same call to raise or sink them, or 'move'");
    }

    // The shape in world space, so distances and directions are the world's.
    const glm::mat4 world = placement ? *placement : scene.world_matrix(object);
    if (std::abs(glm::determinant(glm::mat3(world))) < 1e-12f) throw std::invalid_argument("'" + object.name + "' is scaled flat to nothing");
    const bool mirrored = glm::determinant(glm::mat3(world)) < 0.0f;
    ops::SharedVertexMesh geometry = ops::weld(*object.mesh);
    for (glm::vec3& p : geometry.positions) p = glm::vec3(world * glm::vec4(p, 1.0f));
    if (mirrored) {
        for (std::size_t t = 0; t + 2 < geometry.indices.size(); t += 3) std::swap(geometry.indices[t + 1], geometry.indices[t + 2]);
    }
    const ops::FaceMesh faces = ops::flat_faces(std::move(geometry));
    const std::vector<bool> picked = all ? std::vector<bool>(faces.face_count(), true) : ops::select_faces(faces, query);
    const std::size_t picked_count = static_cast<std::size_t>(std::count(picked.begin(), picked.end(), true));
    if (picked_count == 0) {
        // Show the largest faces so the next try can aim at one.
        std::vector<std::size_t> order(faces.face_count());
        for (std::size_t f = 0; f < order.size(); ++f) order[f] = f;
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return faces.area[a] > faces.area[b]; });
        std::string list;
        for (std::size_t i = 0; i < std::min<std::size_t>(order.size(), 8); ++i) {
            const std::size_t f = order[i];
            list += (i ? "; " : "") + direction_word(faces.normal[f]).dump() + " at " + to_json(faces.center[f]).dump();
        }
        throw std::invalid_argument("no face of '" + object.name + "' matches; it has " + std::to_string(faces.face_count()) +
                                    " flat faces, the largest facing " + list);
    }

    json picked_json;
    if (!changes) {
        glm::vec3 normal(0.0f), center(0.0f);
        float area = 0.0f;
        for (std::size_t f = 0; f < faces.face_count(); ++f) {
            if (!picked[f]) continue;
            normal += faces.normal[f] * faces.area[f];
            center += faces.center[f] * faces.area[f];
            area += faces.area[f];
        }
        picked_json = {{"faces", picked_count}, {"area", round3(area)}, {"center", to_json(area > 0.0f ? center / area : center)}};
        picked_json["facing"] = area > 0.0f && glm::length(normal) > 0.98f * area ? direction_word(glm::normalize(normal)) : json("mixed");
        return CommandResult::success({{"picked", picked_json}, {"changed", false}});
    }

    ops::FaceEditResult edited = ops::edit_faces(faces, picked, edit);
    if (edited.geometry.positions.size() > kMaxVertices) throw std::invalid_argument("the result would have too many vertices");
    const glm::mat4 local = glm::inverse(world);
    for (glm::vec3& p : edited.geometry.positions) p = glm::vec3(local * glm::vec4(p, 1.0f));
    if (mirrored) {
        for (std::size_t t = 0; t + 2 < edited.geometry.indices.size(); t += 3) {
            std::swap(edited.geometry.indices[t + 1], edited.geometry.indices[t + 2]);
        }
    }
    json warnings = edited.warnings;
    if (!object.mesh->uvs.empty()) warnings.push_back("the shape's texture coordinates are dropped; images now lie as 'fit' would place them");
    const bool was_closed = faces.closed;
    const bool recipe_held = object.recipe_holds();
    object.mesh = std::make_shared<const Mesh>(ops::with_auto_smooth_normals(edited.geometry));
    if (recipe_held) {
        Recipe recipe = *object.recipe;
        json kept = args;
        kept.erase("name");
        recipe.edits.push_back({kept.dump(-1, ' ', false, json::error_handler_t::replace), world, picked_count});
        object.recipe = std::make_shared<const Recipe>(std::move(recipe));
        object.recipe_mesh = object.mesh;
    }
    if (was_closed && !edited.closed) warnings.push_back("the shape is no longer closed; booleans and bevels may refuse it");
    object.kind = "mesh";

    picked_json = {{"faces", picked_count}, {"area", round3(edited.area)}, {"center", to_json(edited.center)}};
    picked_json["facing"] = glm::length(edited.normal) > 0.0f ? direction_word(edited.normal) : json("mixed");
    if (edit.columns * edit.rows > 1) picked_json["cells"] = picked_count * static_cast<std::size_t>(edit.columns * edit.rows);
    json result = {{"updated", describe(scene, object)}, {"picked", picked_json}};
    if (!object.modifiers.empty()) {
        result["note"] = "its " + std::to_string(object.modifiers.size()) + (object.modifiers.size() == 1 ? " modifier applies" : " modifiers apply") +
                         " on top of the edited shape";
    }
    if (!warnings.empty()) result["warnings"] = warnings;
    return CommandResult::success(result);
}

void register_modeling_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_extrusion";
        c.description =
            "Create a solid by extruding a flat outline straight up along Z, like a cookie cutter: use it for "
            "custom profiles such as L-shaped walls, letters, gears, brackets or floor plans. The outline is a "
            "list of [x, y] points in meters forming a simple polygon (it must not cross itself; either winding "
            "works; do not repeat the first point at the end). The solid is centered on z = 0 in its own space, "
            "so rest it with set_relations 'on' or place_on. Sharp corners stay crisp. 'holes' "
            "cuts outlines through it: a washer, a picture frame, a gear's bore, a wall with window openings.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "points": {"type": "array", "minItems": 3,
                           "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                           "description": "Outline as [[x, y], ...] in meters."},
                "height": {"type": "number", "description": "Extrusion height along Z in meters."},
                "holes": {"type": "array", "items": {"type": "array", "minItems": 3, "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}},
                          "description": "Outlines cut all the way through, each a list of [x, y] points inside the outline."},
                "bevel": {"type": "number", "description": "Rounds the top and bottom edges by this many meters, like Blender's bevel depth (the sides keep the outline; at most half the height; less is used where the outline is too thin). Default 0 (sharp)."},
                "bevel_segments": {"type": "integer", "description": "Steps of that rounding, 1 (a chamfer) to 16. Default 4."},)" +
                                creation_properties() + R"(
            },
            "required": ["points", "height"],
            "additionalProperties": false
        })");
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            const std::vector<glm::vec2> points = required_points(args, "points", 3);
            const float height = *optional_number(args, "height");
            std::vector<std::vector<glm::vec2>> holes;
            if (args.contains("holes")) {
                if (!args.at("holes").is_array()) throw std::invalid_argument("'holes' must be a list of outlines");
                for (std::size_t h = 0; h < args.at("holes").size(); ++h) {
                    holes.push_back(required_points(json{{"hole", args.at("holes")[h]}}, "hole", 3));
                }
            }
            const float bevel = optional_number(args, "bevel").value_or(0.0f);
            float used = 0.0f;
            Mesh mesh = ops::make_extrusion(points, height, holes, bevel, optional_integer(args, "bevel_segments").value_or(4), &used);
            CommandResult result = add_created(scene, std::move(mesh), "extrusion", args, "Extrusion");
            note_bevel(result, bevel, used);
            return result;
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_lathe";
        c.description =
            "Create a round solid by spinning a profile 360 degrees around the Z axis, like a potter's wheel: use "
            "it for vases, bottles, bowls, cups, lamp shades, chess pieces, columns and wheels. The profile is a "
            "list of [radius, z] points in meters, ordered from bottom to top. Start and end on the axis "
            "(radius 0) for a closed solid; to give a cup a wall thickness, go up the outside and back down the "
            "inside. The Z values are used as given (not centered). smooth: true makes the profile a curve "
            "through its points (a vase's belly and neck from a few points) instead of straight runs.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "profile": {"type": "array", "minItems": 2,
                            "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                            "description": "Profile as [[radius, z], ...] in meters, radius >= 0."},
                "segments": {"type": "integer", "description": "Divisions around Z. Default 48."},
                "smooth": {"type": "boolean", "description": "A curve through the profile points instead of straight runs between them. Default false."},)" +
                                creation_properties() + R"(
            },
            "required": ["profile"],
            "additionalProperties": false
        })");
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            const std::vector<glm::vec2> profile = required_points(args, "profile", 2);
            const int segments = optional_integer(args, "segments").value_or(48);
            bool smooth = false;
            if (args.contains("smooth")) {
                if (!args.at("smooth").is_boolean()) throw std::invalid_argument("'smooth' must be true or false");
                smooth = args.at("smooth").get<bool>();
            }
            return add_created(scene, ops::make_lathe(profile, segments, smooth), "lathe", args, "Lathe");
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_tube";
        c.description =
            "Create a tube that follows a path through 3D points: pipes, cables, wires, mug and drawer handles, "
            "chair frames, railings, bent rods, rings (closed: true). The path is a smooth curve through the "
            "points unless smooth is false, which gives straight runs with mitred corners. Leave location out "
            "and the points are world positions; give one and the path is moved by it. The tube's origin "
            "(its reported location, and the point it turns and scales around) is the middle of the tube. Give 'profile' to "
            "sweep a custom cross-section (e.g. a flat bar) instead of a round one. Give 'radii', one per point, "
            "for a tube that thickens or thins along its path (horns, tusks, tree branches, tapered handles, "
            "tentacles). Keep the bend radius larger than the tube radius or the surface folds into itself.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "points": {"type": "array", "minItems": 2,
                           "items": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                           "description": "Path as [[x, y, z], ...] in meters."},
                "radius": {"type": "number", "description": "Round tube radius in meters. Default 0.05."},
                "radii": {"type": "array", "items": {"type": "number"}, "description": "Instead of 'radius': a radius in meters at each point (as many as the points), eased smoothly between them. With 'profile': the profile's size at each point (1 as drawn)."},
                "sides": {"type": "integer", "description": "Divisions around a round tube. Default 16."},
                "profile": {"type": "array", "minItems": 3,
                            "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                            "description": "Custom cross-section as [[x, y], ...] in meters around the path: x sideways, y up."},
                "smooth": {"type": "boolean", "description": "Curve through the points. Default true."},
                "closed": {"type": "boolean", "description": "Join the end back to the start (a ring). Default false."},)" +
                                creation_properties() + R"(
            },
            "required": ["points"],
            "additionalProperties": false
        })");
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            const std::vector<glm::vec3> points = required_points3(args, "points", 2);
            std::vector<float> radii;
            if (args.contains("radii")) {
                if (args.contains("radius")) throw std::invalid_argument("give either 'radius' or 'radii', not both");
                const json& r = args.at("radii");
                if (!r.is_array() || r.size() != points.size()) {
                    throw std::invalid_argument("'radii' needs one number for each of the " + std::to_string(points.size()) + " points");
                }
                for (const json& v : r) {
                    if (!v.is_number() || !(v.get<double>() > 0.0)) throw std::invalid_argument("each of 'radii' must be a number greater than 0");
                    radii.push_back(v.get<float>());
                }
            }
            std::vector<glm::vec2> profile;
            if (args.contains("profile")) {
                if (args.contains("radius") || args.contains("sides")) {
                    throw std::invalid_argument("give either 'profile' or 'radius'/'sides', not both");
                }
                profile = required_points(args, "profile", 3);
            } else {
                const int sides = optional_integer(args, "sides").value_or(16);
                profile = ops::circle_profile(radii.empty() ? optional_number(args, "radius").value_or(0.05f) : 1.0f, sides);
            }
            auto flag = [&](const char* key, bool fallback) {
                if (!args.contains(key)) return fallback;
                if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
                return args.at(key).get<bool>();
            };
            Mesh mesh = ops::make_sweep(points, profile, flag("smooth", true), flag("closed", false), radii);
            return add_created(scene, std::move(mesh), "tube", args, "Tube", true);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_loft";
        c.description =
            "Create a smooth body through cross-sections: car bodies, boat hulls, fuselages, bottles with a square foot and a round neck, "
            "shoes, vases, handles, limbs. Give 'sections' from one end to the other, each with its place 'at' and either a 'size' "
            "[width, height] with 'round' (1 an ellipse, 0.3 a box with soft corners, 0 a rectangle), or its own outline in 'points'. "
            "The surface curves through all of them. Each stands across the line through their places: along a level line x of a section "
            "points right, seen from the first toward the last, and y up; along an upright one they are the world's x and y. A size of "
            "[0, 0] ends in a point. Six to ten sections shape a car: change size, height of 'at' and round from one to the next. Leave "
            "location out and 'at' are world positions.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "sections": {"type": "array", "minItems": 2, "maxItems": 256, "description": "The cross-sections in order.", "items": {"type": "object", "properties": {
                    "at": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "The section's middle [x, y, z]."},
                    "size": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2, "description": "[width, height] in meters."},
                    "round": {"type": "number", "minimum": 0, "maximum": 1, "description": "1 (default) ellipse to 0 rectangle."},
                    "points": {"type": "array", "minItems": 3, "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}, "description": "Instead of size and round: an outline [[x, y], ...] around 'at'."}
                }, "required": ["at"], "additionalProperties": false}},
                "smooth": {"type": "boolean", "description": "Curve through the sections (default) or run straight from one to the next."},
                "ends": {"type": "string", "enum": ["flat", "round", "open"], "description": "How the first and last section are closed. Default flat."},
                "sides": {"type": "integer", "minimum": 8, "maximum": 512, "description": "Divisions around. Default 48."},)" +
                                creation_properties() + R"(
            },
            "required": ["sections"],
            "additionalProperties": false
        })");
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            std::vector<ops::LoftSection> sections;
            if (!args.contains("sections") || !args["sections"].is_array()) throw std::invalid_argument("'sections' must be a list of cross-sections");
            for (const json& given : args["sections"]) {
                const std::string which = "section " + std::to_string(sections.size() + 1);
                if (!given.is_object()) throw std::invalid_argument(which + " must be an object with 'at' and 'size' or 'points'");
                ops::LoftSection section;
                const auto at = optional_vec3(given, "at");
                if (!at) throw std::invalid_argument(which + " needs 'at': [x, y, z]");
                section.at = *at;
                if (given.contains("points") == given.contains("size")) throw std::invalid_argument(which + " needs either 'size' or 'points'");
                if (given.contains("points")) {
                    if (given.contains("round")) throw std::invalid_argument(which + ": 'round' goes with 'size'");
                    section.outline = required_points(given, "points", 3);
                } else {
                    const json& size = given["size"];
                    if (!size.is_array() || size.size() != 2 || !size[0].is_number() || !size[1].is_number()) throw std::invalid_argument(which + ": 'size' must be [width, height]");
                    section.size = {size[0].get<float>(), size[1].get<float>()};
                    section.round = optional_number(given, "round").value_or(1.0f);
                    if (!(section.round >= 0.0f && section.round <= 1.0f)) throw std::invalid_argument(which + ": 'round' must be from 0 to 1");
                }
                sections.push_back(std::move(section));
            }
            const std::string ends = optional_string(args, "ends").value_or("flat");
            if (ends != "flat" && ends != "round" && ends != "open") throw std::invalid_argument("'ends' must be flat, round or open");
            Mesh mesh = ops::make_loft(sections, optional_bool(args, "smooth").value_or(true),
                                       ends == "flat" ? ops::LoftEnds::Flat : ends == "round" ? ops::LoftEnds::Round : ops::LoftEnds::Open,
                                       optional_integer(args, "sides").value_or(48));
            return add_created(scene, std::move(mesh), "loft", args, "Loft", true);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_terrain";
        c.description =
            "Create natural ground: hills, mountains, dunes, a canyon or an island, worn by running water (erosion), with valleys, ridges and "
            "washed-out feet. 'peaks' put hills (or hollows, with a negative height) where they are wanted, and 'flats' level the ground "
            "for a house, a clearing or a lake. Another seed gives other ground. Its lowest place is at the location's height, except with a "
            "flat's own height, which is kept. Then scatter_objects plants trees over it (max_slope keeps them off the cliffs), and place_on "
            "sets things on it. For rock on steep and grass on level ground give it a node material that mixes by the normal's z.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "size": {"description": "Meters: [x, y], or one number for a square. Default 100."},
                "height": {"type": "number", "minimum": 0, "description": "Meters from the lowest place to the highest, about. Default a fifth of the size."},
                "style": {"type": "string", "enum": ["hills", "mountains", "dunes", "canyon", "island"], "description": "Default hills."},
                "seed": {"type": "integer", "minimum": 0, "description": "Default 1."},
                "feature": {"type": "number", "description": "Meters from one hill or ridge to the next, about. Default a third of the size."},
                "erosion": {"type": "number", "minimum": 0, "maximum": 1, "description": "0 as formed, 0.5 (default), 1 deeply worn."},
                "detail": {"type": "integer", "minimum": 8, "maximum": 1000, "description": "Cells along the longer side. Default 200 (80,000 triangles)."},
                "peaks": {"type": "array", "maxItems": 200, "items": {"type": "object", "properties": {
                    "at": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}, "radius": {"type": "number"}, "height": {"type": "number"}
                }, "required": ["at", "radius", "height"], "additionalProperties": false}, "description": "[{at: [x, y], radius, height}] from the terrain's middle, added to the ground."},
                "flats": {"type": "array", "maxItems": 200, "items": {"type": "object", "properties": {
                    "at": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}, "radius": {"type": "number"}, "height": {"type": "number"}
                }, "required": ["at", "radius"], "additionalProperties": false}, "description": "[{at: [x, y], radius, height}]: level ground there; without a height at that of the ground around."},
                "base": {"type": "number", "minimum": 0, "description": "Make it a closed block this many meters thick below the lowest place, for 3D printing or a diorama. Default 0: a surface."},)" +
                                creation_properties() + R"(
            },
            "additionalProperties": false
        })");
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            ops::TerrainSettings s;
            const auto pair = [](const json& from, const char* key) {
                const json& v = from.at(key);
                if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) throw std::invalid_argument(std::string("'") + key + "' must be [x, y]");
                return glm::vec2(v[0].get<float>(), v[1].get<float>());
            };
            if (args.contains("size")) s.size = args["size"].is_number() ? glm::vec2(args["size"].get<float>()) : pair(args, "size");
            s.height = optional_number(args, "height").value_or(0.2f * std::max(s.size.x, s.size.y));
            const std::string style = optional_string(args, "style").value_or("hills");
            const std::map<std::string, ops::TerrainStyle> styles = {{"hills", ops::TerrainStyle::Hills}, {"mountains", ops::TerrainStyle::Mountains},
                {"dunes", ops::TerrainStyle::Dunes}, {"canyon", ops::TerrainStyle::Canyon}, {"island", ops::TerrainStyle::Island}};
            const auto found = styles.find(style);
            if (found == styles.end()) throw std::invalid_argument("'style' must be hills, mountains, dunes, canyon or island");
            s.style = found->second;
            s.seed = static_cast<std::uint32_t>(optional_integer(args, "seed").value_or(1));
            if (const auto feature = optional_number(args, "feature")) {
                if (!(*feature > 0.0f)) throw std::invalid_argument("'feature' must be greater than 0");
                s.feature = *feature;
            }
            s.erosion = optional_number(args, "erosion").value_or(0.5f);
            s.detail = optional_integer(args, "detail").value_or(200);
            s.base = optional_number(args, "base").value_or(0.0f);
            const auto places = [&](const char* key, std::vector<ops::TerrainSettings::Place>& out) {
                if (!args.contains(key)) return;
                if (!args[key].is_array()) throw std::invalid_argument(std::string("'") + key + "' must be a list of places");
                for (const json& given : args[key]) {
                    if (!given.is_object() || !given.contains("at")) throw std::invalid_argument(std::string("'") + key + "' needs places as {at: [x, y], radius}");
                    ops::TerrainSettings::Place p;
                    p.at = pair(given, "at");
                    p.radius = optional_number(given, "radius").value_or(0.0f);
                    p.level = given.contains("height");
                    p.height = optional_number(given, "height").value_or(0.0f);
                    out.push_back(p);
                }
            };
            places("peaks", s.peaks);
            places("flats", s.flats);
            return add_created(scene, ops::make_terrain(s), "terrain", args, "Terrain");
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_text";
        c.description =
            "Create solid 3D text in an installed font: signs, labels, logos, house numbers, engraved or "
            "raised lettering (combine with a boolean). The text lies flat in the XY plane reading along +X, "
            "extruded upward by 'depth', like Blender's text. To stand it up facing the front view, use "
            "rotation [90, 0, 0]; its baseline then runs along X at the location's height. Use list_fonts to "
            "see which fonts are installed.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "text": {"type": "string", "description": "The text; \\n starts a new line."},
                "font": {"type": "string", "description": "Installed font by name, e.g. \"Arial\", \"Arial Bold\", \"Georgia Italic\". Default: a common sans-serif font."},
                "size": {"type": "number", "description": "Font size (em height) in meters; capital letters are about 0.7 of it. Default 1."},
                "depth": {"type": "number", "description": "Thickness in meters. Default 0.1 times the size."},
                "align": {"type": "string", "enum": ["left", "center", "right"], "description": "Where x = 0 is on each line. Default center."},
                "vertical_align": {"type": "string", "enum": ["baseline", "bottom", "center", "top"], "description": "Where y = 0 is: the first line's baseline (default) or the text's bottom, center or top."},
                "line_spacing": {"type": "number", "description": "Line distance as a multiple of the font's normal one. Default 1."},
                "letter_spacing": {"type": "number", "description": "Extra space between letters, as a fraction of the size. Default 0."},
                "bevel": {"type": "number", "description": "Rounds the letters' front and back edges by this many meters, like Blender's bevel depth (the sides keep the outline; at most half the depth; less is used where strokes are too thin; about 0.02 times the size looks like cast or moulded letters). Default 0 (sharp)."},
                "bevel_segments": {"type": "integer", "description": "Steps of that rounding, 1 (a chamfer) to 16. Default 4."},)" +
                                creation_properties() + R"(
            },
            "required": ["text"],
            "additionalProperties": false
        })");
        c.quiet_properties = material_quiet_properties();
        c.makes_object = true;
        c.run = [](Scene& scene, const json& args) {
            ops::TextOptions options;
            options.text = required_string(args, "text");
            options.size = optional_number(args, "size").value_or(1.0f);
            options.depth = optional_number(args, "depth").value_or(options.size * 0.1f);
            options.line_spacing = optional_number(args, "line_spacing").value_or(1.0f);
            options.letter_spacing = optional_number(args, "letter_spacing").value_or(0.0f);
            options.bevel = optional_number(args, "bevel").value_or(0.0f);
            options.bevel_segments = optional_integer(args, "bevel_segments").value_or(4);
            const std::string align = optional_string(args, "align").value_or("center");
            options.align = align == "left" ? ops::TextAlign::Left : align == "right" ? ops::TextAlign::Right : ops::TextAlign::Center;
            const std::string vertical = optional_string(args, "vertical_align").value_or("baseline");
            options.vertical_align = vertical == "bottom"   ? ops::TextVerticalAlign::Bottom
                                     : vertical == "center" ? ops::TextVerticalAlign::Center
                                     : vertical == "top"    ? ops::TextVerticalAlign::Top
                                                            : ops::TextVerticalAlign::Baseline;

            const std::string font_name = optional_string(args, "font").value_or("");
            const io::FontFace* face = io::find_font(io::installed_fonts(), font_name);
            if (face == nullptr) {
                throw std::invalid_argument(font_name.empty()
                                                ? "no fonts are installed on this computer"
                                                : "no installed font is called '" + font_name + "'; call list_fonts to see the installed ones");
            }
            const std::vector<std::uint8_t> font_file = read_file(face->file);
            ops::TextResult text = ops::make_text(font_file, face->index, options);
            CommandResult result = add_created(scene, std::move(text.mesh), "text", args, "Text");
            result.data["font"] = face->full_name;
            note_bevel(result, options.bevel, text.bevel);
            if (!text.missing.empty()) {
                std::string list;
                for (const std::string& m : text.missing) list += (list.empty() ? "" : " ") + m;
                if (!result.data.contains("warnings")) result.data["warnings"] = json::array();
                result.data["warnings"].push_back("the font has no letters for: " + list + "; they were left out");
            }
            return result;
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "list_fonts";
        c.description = "List the fonts installed on this computer that create_text can use, by family with their styles.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "filter": {"type": "string", "description": "Only families whose name contains this text (any case)."}
            },
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [](Scene&, const json& args) {
            std::string filter = optional_string(args, "filter").value_or("");
            for (char& ch : filter) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            json families = json::array();
            std::size_t total = 0;
            const std::vector<io::FontFace>& fonts = io::installed_fonts();
            for (std::size_t i = 0; i < fonts.size();) {
                const std::string& family = fonts[i].family;
                std::set<std::string> styles;
                for (; i < fonts.size() && fonts[i].family == family; ++i) styles.insert(fonts[i].style);
                std::string lower = family;
                for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (!filter.empty() && lower.find(filter) == std::string::npos) continue;
                ++total;
                if (families.size() < 300) families.push_back({{"family", family}, {"styles", styles}});
            }
            json result = {{"families", families}, {"family_count", total}};
            if (total > families.size()) result["note"] = "only the first 300 are listed; use 'filter' to narrow the list";
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "boolean";
        c.description =
            "Combine solids, using their current positions in the scene. 'difference' cuts the tools out of the "
            "target (holes, slots, hollowing a box into a drawer); 'union' merges the tools into the target into "
            "one seamless object; 'intersect' keeps only the volume shared by all of them. The target keeps its "
            "name, transform and material and gets the new shape; the tools are deleted unless keep_tools is "
            "true. Every object must be a closed solid: planes and open lathe profiles do not work. To cut a "
            "hole all the way through, make the tool longer than the target is thick.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "target": {"type": "string", "description": "Object that receives the result."},
                "tools": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                          "description": "Objects to cut away, merge in or intersect with."},
                "operation": {"type": "string", "enum": ["difference", "union", "intersect"]},
                "keep_tools": {"type": "boolean", "description": "Keep the tool objects. Default false."}
            },
            "required": ["target", "tools", "operation"],
            "additionalProperties": false
        })");
        c.destructive = true;
        c.run = [](Scene& scene, const json& args) {
            Object& target = require_object(scene, required_string(args, "target"));
            const ops::BooleanOp op = boolean_op(required_string(args, "operation"));
            bool keep_tools = false;
            if (args.contains("keep_tools")) {
                if (!args.at("keep_tools").is_boolean()) throw std::invalid_argument("'keep_tools' must be true or false");
                keep_tools = args.at("keep_tools").get<bool>();
            }
            if (!target.mesh) throw std::invalid_argument("'" + target.name + "' has no geometry");

            const glm::mat4 target_matrix = invertible_matrix(scene, target);
            Mesh result = ops::transformed(*target.mesh, target_matrix);
            std::vector<ObjectId> tool_ids;
            std::vector<std::string> tool_names;
            std::vector<Mesh> tool_meshes;
            std::set<ObjectId> seen;
            for (const std::string& name : required_names(args, "tools")) {
                const Object& tool = require_object(scene, name);
                if (tool.id == target.id) throw std::invalid_argument("'" + name + "' cannot be both the target and a tool");
                if (!seen.insert(tool.id).second) continue;
                if (!tool.shown_mesh()) throw std::invalid_argument("'" + name + "' has no geometry");
                tool_meshes.push_back(ops::transformed(*tool.shown_mesh(), scene.world_matrix(tool)));
                tool_ids.push_back(tool.id);
                tool_names.push_back(name);
            }
            std::size_t bad_tool = static_cast<std::size_t>(-1);
            try {
                result = ops::boolean(result, tool_meshes, op, false, &bad_tool);
            } catch (const std::invalid_argument& e) {
                std::string message = e.what();
                // Name the objects instead of "first"/"second".
                const std::string tool_name = bad_tool < tool_names.size() ? tool_names[bad_tool] : std::string("a tool");
                for (auto [word, who] : {std::pair<std::string, std::string>{"the first object", target.name},
                                         std::pair<std::string, std::string>{"the second object", tool_name}}) {
                    const auto at = message.find(word);
                    if (at != std::string::npos) message.replace(at, word.size(), "'" + who + "'");
                }
                throw std::invalid_argument(message);
            }

            const std::string target_name = target.name;
            replace_mesh(target, ops::transformed(result, glm::inverse(target_matrix)));
            json removed = json::array();
            if (!keep_tools) {
                for (ObjectId id : tool_ids) {
                    removed.push_back(scene.find(id)->name);
                    scene.remove(id);
                }
            }
            // `target` may have moved when tools were removed; look it up again.
            return CommandResult::success(
                {{"updated", describe(scene, *scene.find_by_name(target_name))}, {"deleted_tools", removed}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "array_object";
        c.description =
            "Turn an object into a row of evenly spaced copies that stay one object: fence posts, shelves, "
            "stairs, keyboard keys, windows. 'offset' is the world-space step in meters from one copy to the "
            "next; the first copy stays where the object is. Nest calls for a grid (array along X, then along Y).";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object to repeat."},
                "count": {"type": "integer", "minimum": 2, "maximum": 1000, "description": "Total number of copies, including the original."},
                "offset": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                           "description": "[x, y, z] world-space distance between neighbouring copies in meters."}
            },
            "required": ["name", "count", "offset"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const int count = *optional_integer(args, "count");
            if (count < 2 || count > 1000) throw std::invalid_argument("'count' must be between 2 and 1000");
            if (!object.mesh) throw std::invalid_argument("'" + object.name + "' has no geometry");
            if (object.mesh->vertex_count() * static_cast<std::size_t>(count) > kMaxVertices) {
                throw std::invalid_argument("the result would have more than " + std::to_string(kMaxVertices) + " vertices");
            }
            const glm::mat3 linear(invertible_matrix(scene, object));
            const glm::vec3 local_offset = glm::inverse(linear) * *optional_vec3(args, "offset");
            replace_mesh(object, ops::array(*object.mesh, count, local_offset));
            return CommandResult::success({{"updated", describe(scene, object)}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "mirror_object";
        c.description =
            "Add a mirror image to an object, so the object becomes both halves: model one side of a symmetric "
            "thing (a chair's left legs, a car's left wheel) and mirror it. The mirror plane is perpendicular "
            "to the world axis and passes through 'center' (default the world origin): mirroring a leg at "
            "x = 0.8 across x gives legs at x = 0.8 and x = -0.8. An object that already crosses the plane "
            "overlaps its mirror image.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object to mirror."},
                "axis": {"type": "string", "enum": ["x", "y", "z"], "description": "World axis to mirror along."},
                "center": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                           "description": "[x, y, z] point the mirror plane passes through. Default [0, 0, 0]."}
            },
            "required": ["name", "axis"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            const int axis = axis_index(required_string(args, "axis"));
            const glm::vec3 center = optional_vec3(args, "center").value_or(glm::vec3(0.0f));
            if (!object.mesh) throw std::invalid_argument("'" + object.name + "' has no geometry");
            const glm::mat4 m = invertible_matrix(scene, object);
            // Into a space where the plane passes through the origin, mirror there, then back to local space.
            const Mesh around_center = ops::transformed(*object.mesh, glm::translate(glm::mat4(1.0f), -center) * m);
            const Mesh both = ops::mirrored(around_center, axis);
            replace_mesh(object, ops::transformed(both, glm::inverse(m) * glm::translate(glm::mat4(1.0f), center)));
            return CommandResult::success({{"updated", describe(scene, object)}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "import_gltf";
        c.description =
            "Load the meshes of a glTF file (.glb or .gltf) or a binary FBX file (.fbx, as asset packs, Mixamo, Unity and "
            "Maya give them; its units and axes are converted) as new objects, converted to Z-up. Colors, metallic "
            "and roughness are kept, with the model's textures and texture coordinates. Parts keep their parents "
            "from the file (wheels hang from a car's body; a node that only holds parts together becomes a group). "
            "Point and spot lights and perspective cameras come too, and a directional light becomes the sun. Rigged characters come with their skeleton: each joint becomes a bone "
            "(parented as in the file, with no rotation of its own at rest, so pose_bones angles are from the file's "
            "rest pose) and skinned meshes bend with them using the file's own weights; the skeleton rides on the mesh it bends, so moving, keying or "
            "sending the character along a path takes its bones along. A skeleton without a mesh (a rig on its own, an animation file's bones) "
            "comes in as bones; to put an animation file onto a character already in the scene, use 'rig' instead. Each of the file's animations "
            "(a walk, a run, an idle) becomes a clip in the scene's clip library (one with only an exporter's name, as Mixamo's \"mixamo.com\", is named after the file), and the first (or the one named by "
            "'animation'; \"none\" for none) is played from time 0: loop, sequence and blend them with play_clip. A relative path is read from Shapeword's working directory. Use "
            "'scale' for glTF files made in other units (0.01 for centimeters); FBX files carry their unit. Returns the created objects with their dimensions and bounds, and warns when "
            "the model reaches below the ground, as models made around their middle do.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "File ending in .glb, .gltf or .fbx."},
                "location": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                             "description": "[x, y, z] offset added to every imported object. Default [0, 0, 0]."},
                "scale": {"type": "number", "description": "Uniform size factor for the whole import. Default 1."},
                "animation": {"type": "string", "description": "Which of the file's animations to play from time 0, by name or number from 0, or \"none\". Default: the first. All of them become clips."},
                "rig": {"type": "string", "description": "Load only the file's animations, as clips for a character already in the scene: the name of one of its bones or of its skinned mesh. For animation files (a walk.fbx or character@Run.fbx next to the character, Mixamo animations without skin, an animation pack for the same rig). Bones are matched by name; the keys are put onto the character's own rest pose, so it plays them where it stands. A humanoid's animations made for another skeleton (Mixamo's onto a KayKit or Unity character, a T-pose onto an A-pose) are retargeted: bones are paired by the body part their names say, the file is turned to face as the character does, each bone first takes the file's rest pose and the hips' travel is scaled to the character's size. The result lists the pairs. Not with location or scale."},
                "bone_map": {"type": "object", "additionalProperties": {"type": "string"}, "description": "With 'rig': pairs the file's bones with the character's, as {\"file bone\": \"character bone\"}, before any guess, and retargets. For skeletons whose names do not say the body part."},
                "retarget": {"type": "boolean", "description": "With 'rig': true retargets even when the bones are named alike (a skeleton of other proportions or rest pose with the same names); false only matches names. Default: retarget when fewer than half the character's bones are named as in the file, or when they sit otherwise at rest (another size or pose)."}
            },
            "required": ["path"],
            "additionalProperties": false
        })");
        c.run = [&processor](Scene& scene, const json& args) {
            const std::string text = required_string(args, "path");
            std::filesystem::path path(std::u8string(text.begin(), text.end()));
            if (path.is_relative()) path = processor.export_directory() / path;
            path = path.lexically_normal();
            const std::string extension = lower_extension(path);
            if (extension != ".glb" && extension != ".gltf" && extension != ".fbx") throw std::invalid_argument("'path' must end in .glb, .gltf or .fbx");
            const glm::vec3 offset = optional_vec3(args, "location").value_or(glm::vec3(0.0f));
            const float factor = optional_number(args, "scale").value_or(1.0f);
            if (!(factor > 0.0f)) throw std::invalid_argument("'scale' must be greater than 0");

            const std::filesystem::path folder = path.parent_path();
            std::uintmax_t loaded = 0;
            const std::string animation = optional_string(args, "animation").value_or("");
            const io::BufferLoader loader = [&](const std::string& uri) {
                std::vector<std::uint8_t> bytes = read_file(buffer_path(folder, uri));
                loaded += bytes.size();
                if (loaded > kMaxImportBytes) throw std::invalid_argument("the files it uses are larger than 512 MB");
                return bytes;
            };
            if (!args.contains("rig") && (args.contains("bone_map") || args.contains("retarget"))) {
                throw std::invalid_argument("'bone_map' and 'retarget' go with 'rig'");
            }
            if (const std::optional<std::string> rig = optional_string(args, "rig")) {
                if (args.contains("location") || args.contains("scale")) {
                    throw std::invalid_argument("'location' and 'scale' do not apply with 'rig': the animations play where the character stands");
                }
                io::RigOptions options;
                if (args.contains("retarget")) {
                    if (!args.at("retarget").is_boolean()) throw std::invalid_argument("'retarget' must be true or false");
                    options.retarget = args.at("retarget").get<bool>() ? io::RigOptions::Retarget::Always : io::RigOptions::Retarget::Never;
                }
                if (args.contains("bone_map")) {
                    if (!args.at("bone_map").is_object()) throw std::invalid_argument("'bone_map' must be an object of the file's bone names to the rig's");
                    for (const auto& [file_bone, rig_bone] : args.at("bone_map").items()) {
                        if (!rig_bone.is_string()) throw std::invalid_argument("'bone_map' must map each of the file's bone names to a rig bone's name");
                        options.bone_map.emplace_back(file_bone, rig_bone.get<std::string>());
                    }
                    if (options.retarget == io::RigOptions::Retarget::Never) throw std::invalid_argument("'bone_map' retargets, so not with 'retarget' false");
                }
                return load_rig_animations(scene, *rig, path, extension, loader, animation, args.contains("animation"), std::move(options));
            }
            const io::ImportResult imported = extension == ".fbx" ? io::import_fbx(read_file(path), loader, 4'000'000, animation)
                                                                   : io::import_gltf(read_file(path), loader, 4'000'000, animation);

            // The whole import is scaled and moved: objects without a parent, their keys, and where skins were bound.
            const glm::mat4 placement = glm::translate(glm::mat4(1.0f), offset) * glm::scale(glm::mat4(1.0f), glm::vec3(factor));
            json created = json::array();
            std::vector<ObjectId> ids;
            std::size_t bones = 0, skinned = 0, lights = 0, cameras = 0;
            for (const io::ImportedObject& source : imported.objects) {
                Object object;
                object.name = source.name;
                if (source.character) {  // the parts of a character and its skeleton, named after the file
                    const std::u8string stem = path.stem().u8string();
                    if (!stem.empty()) object.name = std::string(stem.begin(), stem.end());
                }
                object.type = source.type;
                object.kind = source.type == ObjectType::Bone     ? "bone"
                              : source.type == ObjectType::Camera ? "camera"
                              : source.type == ObjectType::Light  ? std::string(to_string(source.light.type)) + "_light"
                              : source.group                      ? "group"
                                                                  : "imported";
                object.mesh = source.mesh;
                object.bone = source.bone;
                object.light = source.light;
                object.camera = source.camera;
                object.material = source.material;
                object.transform = source.transform;
                object.shapes = source.shapes;
                object.shape_values = source.shape_values;
                if (source.parent == SIZE_MAX) {
                    object.transform.translation = object.transform.translation * factor + offset;
                    if (source.type != ObjectType::Light && source.type != ObjectType::Camera) object.transform.scale *= factor;
                }
                bones += source.type == ObjectType::Bone;
                lights += source.type == ObjectType::Light;
                cameras += source.type == ObjectType::Camera;
                const ObjectId id = scene.add(std::move(object));
                ids.push_back(id);
                created.push_back(scene.find(id)->name);
            }
            for (std::size_t i = 0; i < imported.objects.size(); ++i) {
                const io::ImportedObject& source = imported.objects[i];
                Object& object = *scene.find(ids[i]);
                if (source.parent != SIZE_MAX) object.parent = ids[source.parent];
                if (!source.skin.bones.empty()) {
                    for (const std::size_t b : source.skin.bones) object.skin.bones.push_back(ids[b]);
                    for (const glm::mat4& m : source.skin.bind_bones) object.skin.bind_bones.push_back(placement * m);
                    object.skin.bind_mesh = placement * source.skin.bind_mesh;
                    object.skin.given = source.skin.weights;
                    ++skinned;
                }
            }
            // The animations, as clips: keys of objects without a parent are scaled and moved with them.
            json clips = json::array();
            std::vector<std::string> added_clips;
            std::string played;
            for (std::size_t c = 0; c < imported.clips.size(); ++c) {
                const io::ImportedClip& source = imported.clips[c];
                Clip clip;
                clip.name = clip_name(path, source.name, imported.clips.size());
                clip.length = source.length;
                for (const auto& [index, track] : source.tracks) {
                    auto copy = std::make_shared<ClipTrack>(track);
                    if (imported.objects[index].parent == SIZE_MAX) {
                        for (Keyframe& k : copy->location) k.value = k.value * factor + offset;
                        for (Keyframe& k : copy->scale) k.value *= factor;
                    }
                    clip.tracks[ids[index]] = std::move(copy);
                }
                const std::string name = scene.add_clip(std::move(clip));
                added_clips.push_back(name);
                if (c == imported.play) {
                    play_clip(scene, name, ClipPlay{});
                    played = name;
                }
            }
            // Each with how fast it walks, if it is a walk or run.
            for (const std::string& name : added_clips) {
                json j = clip_to_json(scene, *scene.find_clip(name), true);
                j.erase("moves");
                j.erase("objects_not_listed");
                j.erase("plays");
                clips.push_back(std::move(j));
            }
            json result = {{"created", created}, {"object_count", created.size()}};
            if (bones > 0) result["bones"] = bones;
            if (skinned > 0) result["skinned_meshes"] = skinned;
            if (lights > 0) result["lights"] = lights;
            if (cameras > 0) result["cameras"] = cameras;
            if (imported.sun) {
                Environment& environment = scene.environment();
                environment.sun_direction = imported.sun->direction;
                environment.sun_color = imported.sun->color;
                environment.sun_strength = imported.sun->strength;
                result["sun"] = {{"direction", json::array({imported.sun->direction.x, imported.sun->direction.y, imported.sun->direction.z})},
                                 {"strength", imported.sun->strength}};
            }
            if (!clips.empty()) {
                result["clips"] = clips;
                if (!played.empty()) result["playing"] = played;
                result["animation_end"] = scene.animation_end();
            }
            // Its size and where it is, so it can be placed without a look; many models are centred
            // on their origin and so reach below the ground.
            json warnings = imported.warnings;
            Bounds bounds;
            std::vector<std::string> tops;
            for (std::size_t i = 0; i < ids.size(); ++i) {
                const Object& o = *scene.find(ids[i]);
                if (o.type == ObjectType::Mesh) bounds.expand(scene.world_bounds(o));
                if (imported.objects[i].parent == SIZE_MAX && o.type != ObjectType::Bone && o.type != ObjectType::Light &&
                    o.type != ObjectType::Camera) {
                    tops.push_back(o.name);
                }
            }
            if (!bounds.empty) {
                const auto round3 = [](const glm::vec3& v) {
                    return json::array({std::round(v.x * 1000.0f) / 1000.0f, std::round(v.y * 1000.0f) / 1000.0f, std::round(v.z * 1000.0f) / 1000.0f});
                };
                result["dimensions"] = round3(bounds.size());
                result["bounds"] = {{"min", round3(bounds.min)}, {"max", round3(bounds.max)}};
                if (bounds.min.z < -0.01f && !args.contains("location")) {
                    char depth[32];
                    std::snprintf(depth, sizeof depth, "%.2f", -bounds.min.z);
                    const std::string what = tops.size() == 1 ? "'" + tops.front() + "'" : "the model";
                    warnings.push_back(what + " reaches " + depth + " m below the ground (z = 0), as models made around their middle do: "
                                       "stand it on the floor or a table with place_on" +
                                       (tops.size() == 1 ? std::string() : std::string(" (its top objects: ") + [&] {
                                           std::string list;
                                           for (std::size_t i = 0; i < tops.size() && i < 5; ++i) list += (i ? ", '" : "'") + tops[i] + "'";
                                           return list + (tops.size() > 5 ? ", ..." : "");
                                       }() + ")") +
                                       ", or import it with 'location'");
                }
            }
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "export_gltf";
        c.description =
            "Save the scene, or some objects, as a binary glTF file (.glb) that Blender, three.js, Unity, Unreal, "
            "Windows 3D Viewer and web pages can open. Colors, roughness and metallic are kept; the file is "
            "converted to glTF's Y-up convention. A relative path is saved in Shapeword's export directory. "
            "An existing file is only replaced when overwrite is true.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "File path ending in .glb, e.g. \"chair.glb\"."},
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                          "description": "Objects to export. Default: all objects."},
                "collection": {"type": "string", "description": "Export this collection (with or instead of 'names')."},
                "overwrite": {"type": "boolean", "description": "Replace an existing file. Default false."},
                "aspect_ratio": {"type": "number", "minimum": 0.1, "maximum": 10, "description": "Width / height of the pictures the cameras are for, so other programs frame them as render_image does: 1.5 for 1200x800, 0.8 for a 600x750 portrait. glTF keeps only a vertical angle of view. Default 1.7778 (16:9)."}
            },
            "required": ["path"],
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [&processor](Scene& scene, const json& args) {
            const std::filesystem::path path = export_path(processor.export_directory(), required_string(args, "path"));
            bool overwrite = false;
            if (args.contains("overwrite")) {
                if (!args.at("overwrite").is_boolean()) throw std::invalid_argument("'overwrite' must be true or false");
                overwrite = args.at("overwrite").get<bool>();
            }
            const std::vector<ObjectId> ids = target_objects(scene, args, false);

            std::error_code error;
            if (!overwrite && std::filesystem::exists(path, error)) {
                throw std::invalid_argument("'" + utf8(path) + "' already exists; pass overwrite: true to replace it");
            }
            if (!path.has_parent_path() || !std::filesystem::is_directory(path.parent_path(), error)) {
                throw std::invalid_argument("the folder '" + utf8(path.parent_path()) + "' does not exist");
            }
            const float aspect = optional_number(args, "aspect_ratio").value_or(16.0f / 9.0f);
            if (!(aspect >= 0.1f && aspect <= 10.0f)) throw std::invalid_argument("'aspect_ratio' must be between 0.1 and 10");
            const std::vector<std::uint8_t> bytes = io::export_glb(scene, ids, aspect);
            {
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                if (!out) throw std::runtime_error("could not write '" + utf8(path) + "'");
            }
            return CommandResult::success({{"path", utf8(path)},
                                           {"bytes", bytes.size()},
                                           {"object_count", ids.empty() ? scene.objects().size() : ids.size()}});
        };
        processor.add(std::move(c));
    }

    {
        CommandSpec c;
        c.name = "export_mesh";
        c.description =
            "Save objects as an STL or 3MF file for 3D printing (slicers, Claude's 3D Builds) or as a Wavefront OBJ with "
            "its .mtl materials, which nearly every 3D program opens. Run check_print first for a part meant to be "
            "printed. Objects are written as shown, with modifiers applied and placed in the world (at the scene's "
            "current time if animated); named objects bring their visible children (a sofa its cushions). STL keeps only "
            "the shape, Z up, in millimeters by default as slicers expect; the result says which parts are not "
            "watertight (holes make prints fail: close them, or pass repair: true). 3MF is the same with each object as "
            "its own named part in its color. OBJ is Y up like Blender's, in meters, with colors, roughness, metallic, "
            "glow, glass and image textures (patterns are written as their main color; use export_gltf to keep them). A "
            "relative path is saved in Shapeword's export directory; existing files are only replaced with overwrite: "
            "true. repair: true mends parts that are not watertight in the file (the scene is left as it is): small gaps "
            "are welded shut, and a part with real holes, overlaps or inner walls is rebuilt as one closed shell.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "File path ending in .stl, .3mf or .obj, e.g. \"vase.stl\"."},
                "repair": {"type": "boolean", "description": "Make every part watertight in the file: weld gaps, or rebuild the part as a closed shell. Default false."},
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                          "description": "Objects to export, with their visible children. Default: all visible objects."},
                "collection": {"type": "string", "description": "Export this collection (with or instead of 'names')."},
                "units": {"type": "string", "enum": ["mm", "cm", "m"],
                          "description": "Units of the numbers in the file. Default: mm for STL and 3MF (what slicers assume), m for OBJ."},
                "overwrite": {"type": "boolean", "description": "Replace existing files. Default false."}
            },
            "required": ["path"],
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [&processor](Scene& scene, const json& args) {
            const std::string text = required_string(args, "path");
            if (text.empty()) throw std::invalid_argument("'path' must not be empty");
            std::filesystem::path path(std::u8string(text.begin(), text.end()));
            if (path.is_relative()) path = processor.export_directory() / path;
            path = path.lexically_normal();
            const std::string extension = lower_extension(path);
            if (extension != ".stl" && extension != ".obj" && extension != ".3mf") throw std::invalid_argument("'path' must end in .stl, .3mf or .obj");
            const bool three_mf = extension == ".3mf";
            const bool stl = extension == ".stl" || three_mf;  // a print file: millimeters, watertight advice
            const std::string unit = optional_string(args, "units").value_or(stl ? "mm" : "m");
            const float scale = unit_scale(unit);
            bool overwrite = false;
            if (args.contains("overwrite")) {
                if (!args.at("overwrite").is_boolean()) throw std::invalid_argument("'overwrite' must be true or false");
                overwrite = args.at("overwrite").get<bool>();
            }
            std::error_code error;
            if (!path.has_parent_path() || !std::filesystem::is_directory(path.parent_path(), error)) {
                throw std::invalid_argument("the folder '" + utf8(path.parent_path()) + "' does not exist");
            }
            const std::vector<ObjectId> ids = target_objects(scene, args, false);
            Scene shown = posed(scene, scene.time());
            bool repair = false;
            if (args.contains("repair")) {
                if (!args.at("repair").is_boolean()) throw std::invalid_argument("'repair' must be true or false");
                repair = args.at("repair").get<bool>();
            }
            json repaired = json::array();
            if (repair) {
                for (const ObjectId id : io::exported_parts(shown, ids)) {
                    Object& o = *shown.find(id);
                    const Mesh& surface = *o.shown_mesh();
                    if (ops::is_closed(surface)) continue;
                    const glm::vec3 local = surface.bounds().size();
                    const float largest = std::max({local.x, local.y, local.z});
                    // Gaps a hair wide first: welding keeps the part exactly as it is.
                    ops::WeldResult welded = ops::merge_by_distance(surface, 1e-4f * largest);
                    if (ops::is_closed(welded.mesh) && welded.mesh.triangle_count() > 0) {
                        o.evaluated = std::make_shared<const Mesh>(std::move(welded.mesh));
                        repaired.push_back("'" + o.name + "': gaps welded shut");
                        continue;
                    }
                    const float voxel = std::max(largest / 200.0f, ops::smallest_voxel_size(surface));
                    try {
                        Mesh shell = ops::voxel_remesh(surface, voxel);
                        const Bounds world = ops::transformed(surface, shown.world_matrix(o)).bounds();
                        const glm::vec3 world_size = world.size();
                        const float cell = voxel * std::max({world_size.x, world_size.y, world_size.z}) / std::max(largest, 1e-12f) * scale;
                        char how[200];
                        std::snprintf(how, sizeof how, "': rebuilt as one closed shell from %.3g %s cells (finer detail is smoothed away)", cell,
                                      unit.c_str());
                        o.evaluated = std::make_shared<const Mesh>(std::move(shell));
                        repaired.push_back("'" + o.name + how);
                    } catch (const std::invalid_argument&) {
                        // An open sheet with nothing inside: nothing to rebuild; the warning names it.
                    }
                }
            }

            io::MeshExportStats stats;
            std::vector<std::pair<std::filesystem::path, std::vector<std::uint8_t>>> files;
            if (three_mf) {
                const std::u8string stem8 = path.stem().u8string();
                files.emplace_back(path, io::export_3mf(shown, ids, unit, std::string(stem8.begin(), stem8.end()), &stats));
            } else if (stl) {
                files.emplace_back(path, io::export_stl(shown, ids, scale, &stats));
            } else {
                const std::u8string stem8 = path.stem().u8string();
                const io::ObjFiles obj = io::export_obj(shown, ids, scale, std::string(stem8.begin(), stem8.end()), &stats);
                files.emplace_back(path, std::vector<std::uint8_t>(obj.obj.begin(), obj.obj.end()));
                // export_obj names the library after the stem with spaces made '_' ('mtllib' takes no spaces).
                std::string mtl_name;
                for (const char ch : std::string(stem8.begin(), stem8.end())) mtl_name.push_back(static_cast<unsigned char>(ch) <= ' ' ? '_' : ch);
                const std::filesystem::path mtl = path.parent_path() / std::filesystem::path(std::u8string(mtl_name.begin(), mtl_name.end()) + u8".mtl");
                files.emplace_back(mtl, std::vector<std::uint8_t>(obj.mtl.begin(), obj.mtl.end()));
                for (const auto& [name, bytes] : obj.images) {
                    files.emplace_back(path.parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end())), bytes);
                }
            }
            if (!overwrite) {
                for (const auto& [file, bytes] : files) {
                    if (std::filesystem::exists(file, error)) {
                        throw std::invalid_argument("'" + utf8(file) + "' already exists; pass overwrite: true to replace it");
                    }
                }
            }
            json written = json::array();
            std::size_t total = 0;
            for (const auto& [file, bytes] : files) {
                write_file_atomically(file, bytes.data(), bytes.size());
                written.push_back(utf8(file));
                total += bytes.size();
            }
            const glm::vec3 size = stats.bounds.empty ? glm::vec3(0.0f) : stats.bounds.size();
            json result = {{"path", utf8(path)},
                           {"files", written},
                           {"bytes", total},
                           {"object_count", stats.objects},
                           {"triangles", stats.triangles},
                           {"units", unit},
                           {"size", {std::round(size.x * 1000.0f) / 1000.0f, std::round(size.y * 1000.0f) / 1000.0f,
                                     std::round(size.z * 1000.0f) / 1000.0f}}};
            if (!repaired.empty()) result["repaired"] = repaired;
            if (!stats.open_parts.empty()) {
                std::string names;
                for (std::size_t i = 0; i < stats.open_parts.size() && i < 8; ++i) names += (i ? ", '" : "'") + stats.open_parts[i] + "'";
                if (stats.open_parts.size() > 8) names += " and " + std::to_string(stats.open_parts.size() - 8) + " more";
                result["warnings"] = json::array({names + (stats.open_parts.size() == 1 ? " is" : " are") +
                                                  " not watertight (the surface has holes or open edges)" +
                                                  (stl ? ": slicers may refuse it or fill it wrongly. Close it, build it from closed solids "
                                                         "(boxes, cylinders, lathes with the profile reaching the axis, solidify on open surfaces), "
                                                         "or export again with repair: true"
                                                       : "")});
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "check_print";
        c.description =
            "Check objects before 3D printing them on a filament (FDM) printer, as they stand: the bed is at their "
            "lowest point. Reports the printed size, volume and a rough filament weight, and warns, naming the part, "
            "where it is and the fix, about holes, a print larger than the build volume, walls thinner than min_wall (or "
            "than the nozzle, which do not print at all), surface hanging over more than max_overhang that needs "
            "supports (and which side down would need least), a part touching the bed on a speck, and a part in mid-air. "
            "Lengths in the arguments and the result are millimeters. Then export_mesh to .3mf or .stl.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                          "description": "Objects to check, with their visible children. Default: all visible objects."},
                "collection": {"type": "string", "description": "Check this collection (with or instead of 'names')."},
                "build_volume": {"type": "array", "items": {"type": "number", "exclusiveMinimum": 0}, "minItems": 3, "maxItems": 3,
                                 "description": "The printer's reach [x, y, z] in mm. Default [256, 256, 256]."},
                "min_wall": {"type": "number", "exclusiveMinimum": 0, "description": "Thinnest wall that prints well, in mm. Default 0.8."},
                "nozzle": {"type": "number", "exclusiveMinimum": 0, "description": "Nozzle width in mm. Default 0.4."},
                "max_overhang": {"type": "number", "minimum": 0, "maximum": 89, "description": "Degrees from vertical a surface may hang without supports. Default 45."},
                "infill": {"type": "number", "minimum": 0, "maximum": 1, "description": "Infill share for the filament estimate. Default 0.15."}
            },
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [](Scene& scene, const json& args) {
            const std::vector<ObjectId> ids = target_objects(scene, args, false);
            Scene shown = posed(scene, scene.time());
            ops::PrintSettings settings;
            if (const auto v = optional_vec3(args, "build_volume")) {
                if (!(v->x > 0.0f && v->y > 0.0f && v->z > 0.0f)) throw std::invalid_argument("'build_volume' must be greater than 0");
                settings.build_volume = *v * 0.001f;
            }
            const auto positive = [&](const char* key, float fallback) {
                const float v = optional_number(args, key).value_or(fallback);
                if (!(v > 0.0f) || !std::isfinite(v)) throw std::invalid_argument(std::string("'") + key + "' must be greater than 0");
                return v;
            };
            settings.min_wall = positive("min_wall", 0.8f) * 0.001f;
            settings.nozzle = positive("nozzle", 0.4f) * 0.001f;
            settings.max_overhang = optional_number(args, "max_overhang").value_or(45.0f);
            if (!(settings.max_overhang >= 0.0f && settings.max_overhang <= 89.0f)) throw std::invalid_argument("'max_overhang' must be 0 to 89");
            const float infill = optional_number(args, "infill").value_or(0.15f);
            if (!(infill >= 0.0f && infill <= 1.0f)) throw std::invalid_argument("'infill' must be 0 to 1");

            std::vector<ops::PrintPart> parts;
            for (const ObjectId id : io::exported_parts(shown, ids)) {
                const Object& o = *shown.find(id);
                parts.push_back({id, o.name, std::make_shared<const Mesh>(ops::transformed(*o.shown_mesh(), shown.world_matrix(o))),
                                 ops::is_closed(*o.shown_mesh())});
            }
            const ops::PrintCheck check = ops::check_print(parts, settings);
            const auto mm3 = [](const glm::vec3& v) {
                return json::array({std::round(v.x * 10000.0f) / 10.0f, std::round(v.y * 10000.0f) / 10.0f, std::round(v.z * 10000.0f) / 10.0f});
            };
            // Filament: the shell (walls, top and bottom, about 1.2 mm) solid, the inside at the infill share; PLA 1.24 g/cm3.
            double volume = 0.0, grams = 0.0;
            json list = json::array();
            for (const ops::PrintPartReport& r : check.parts) {
                volume += r.volume;
                const double shell = std::min(r.volume, r.area * 0.0012);
                grams += 1.24e6 * (shell + (r.volume - shell) * infill);
                json part = {{"name", r.name}, {"size_mm", mm3(r.bounds.size())}, {"watertight", r.closed},
                             {"volume_cm3", std::round(r.volume * 1e7) / 10.0}};
                if (r.support_area > 0.0) part["support_area_mm2"] = std::round(r.support_area * 1e6);
                if (r.thin_area > 0.0) part["thin_area_mm2"] = std::round(r.thin_area * 1e6);
                list.push_back(std::move(part));
            }
            json warnings = json::array();
            json kinds = json::array();
            for (const ops::PrintIssue& issue : check.issues) {
                warnings.push_back(issue.message);
                kinds.push_back(issue.kind);
            }
            json result = {{"size_mm", mm3(check.bounds.size())},
                           {"fits_build_volume", check.fits},
                           {"volume_cm3", std::round(volume * 1e7) / 10.0},
                           {"filament_g", std::round(grams)},
                           {"parts", list},
                           {"ready", check.issues.empty()}};
            if (!warnings.empty()) {
                result["warnings"] = warnings;
                result["issue_kinds"] = kinds;
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "import_mesh";
        c.description =
            "Load a Wavefront OBJ (with its .mtl materials and image textures, read only from the same folder), an STL, "
            "a 3MF or a PLY file as new objects. 3MF files keep their units, parts, part names and colors; a part with "
            "several colors keeps them as a picture on its surface; filament colors set or painted in Bambu Studio, OrcaSlicer or "
            "PrusaSlicer are read. OBJ files are taken as Y up and turned Z up; each 'o' or group "
            "becomes an object, split where the material changes. STL files carry no units: they are read as millimeters "
            "(scale 0.001), as 3D-printing files nearly always are, unless you give 'scale'. PLY files (3D scans, "
            "point-cloud tools) are taken as Z up and in meters, as Blender reads them; their vertex colors and texture "
            "coordinates are kept, edges and points skipped. Each object's origin is the middle of its shape. A relative "
            "path is read from Shapeword's working directory. Check the size of what you got with get_scene. When the design has "
            "changed (a new version from Claude's 3D Builds or a slicer), import it again with update: true: the new shapes take the "
            "place of the old ones, and where they stand, their materials, lights, cameras and animation stay.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "File ending in .obj, .stl, .3mf or .ply."},
                "location": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                             "description": "[x, y, z] offset added to every imported object. Default [0, 0, 0]."},
                "scale": {"type": "number", "description": "Meters per unit of the file: 0.001 for millimeters, 0.01 for centimeters, 1 for meters. Default 1 for OBJ and PLY, 0.001 for STL. A 3MF file names its own unit; scale multiplies it (default 1)."},
                "update": {"type": "boolean", "description": "This file is a new version of a model already in the scene: put its shapes in place of the old ones, part by part by their names in the file. New parts are added beside them and parts the file no longer has are removed. Default false."},
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "With update: the objects of the old version. Needed only when models from several files are in the scene and none has this file's name."}
            },
            "required": ["path"],
            "additionalProperties": false
        })");
        c.run = [&processor](Scene& scene, const json& args) {
            const std::string text = required_string(args, "path");
            std::filesystem::path path(std::u8string(text.begin(), text.end()));
            if (path.is_relative()) path = processor.export_directory() / path;
            path = path.lexically_normal();
            const std::string extension = lower_extension(path);
            if (extension != ".obj" && extension != ".stl" && extension != ".ply" && extension != ".3mf") {
                throw std::invalid_argument("'path' must end in .obj, .stl, .3mf or .ply");
            }
            const glm::vec3 offset = optional_vec3(args, "location").value_or(glm::vec3(0.0f));
            const float factor = optional_number(args, "scale").value_or(extension == ".stl" ? 0.001f : 1.0f);
            if (!(factor > 0.0f) || !std::isfinite(factor)) throw std::invalid_argument("'scale' must be greater than 0");

            io::ImportResult imported;
            const std::u8string stem = path.stem().u8string();
            const std::filesystem::path folder = path.parent_path();
            std::uintmax_t loaded = 0;
            const auto sibling = [&](const std::string& name) {
                std::vector<std::uint8_t> bytes = read_file(buffer_path(folder, name, extension == ".ply" ? "PLY file" : "OBJ file"));
                loaded += bytes.size();
                if (loaded > kMaxImportBytes) throw std::invalid_argument("the materials and textures are larger than 512 MB");
                return bytes;
            };
            if (extension == ".stl") {
                imported = io::import_stl(read_file(path), std::string(stem.begin(), stem.end()));
            } else if (extension == ".3mf") {
                imported = io::import_3mf(read_file(path), std::string(stem.begin(), stem.end()));
            } else if (extension == ".ply") {
                imported = io::import_ply(read_file(path), std::string(stem.begin(), stem.end()), sibling);
            } else {
                imported = io::import_obj(read_file(path), sibling);
            }
            const std::u8string file_name = path.filename().u8string();
            const std::vector<ImportSource> sources = import_sources(imported, std::string(file_name.begin(), file_name.end()), factor);
            if (args.value("update", false)) {
                if (args.contains("location")) throw std::invalid_argument("'location' is for new objects: with 'update' the model stays where it is");
                return update_import(scene, imported, sources, args);
            }
            if (args.contains("names")) throw std::invalid_argument("'names' goes with 'update'");
            json created = json::array();
            Bounds bounds;
            for (std::size_t i = 0; i < imported.objects.size(); ++i) {
                Object object = imported_object(imported.objects[i], sources[i]);
                object.transform.translation += offset;
                const ObjectId id = scene.add(std::move(object));
                created.push_back(scene.find(id)->name);
                bounds.expand(scene.world_bounds(*scene.find(id)));
            }
            const glm::vec3 size = bounds.empty ? glm::vec3(0.0f) : bounds.size();
            json result = {{"created", created},
                           {"object_count", created.size()},
                           {"size", {std::round(size.x * 1000.0f) / 1000.0f, std::round(size.y * 1000.0f) / 1000.0f,
                                     std::round(size.z * 1000.0f) / 1000.0f}}};
            if (!imported.warnings.empty()) result["warnings"] = imported.warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "edit_faces";
        c.description =
            "Pick flat faces of a mesh object and extrude, inset, scale or move them, as in Blender's edit mode: pull "
            "a tower out of a roof, inset a panel and push it in for a recess, a window or a drawer front, raise "
            "a step, taper a block into a wedge. Pick faces by the way they face (facing: \"up\" for the top), by a box "
            "their centers lie in (within), or the one nearest a point (at); outermost keeps only the farthest "
            "ones. Operations run in the order inset, extrude, scale, move, on the picked faces where they end "
            "up, so inset 0.1 with extrude -0.05 cuts a recessed panel. Without an operation it only reports what "
            "it would pick. grid splits each picked face into cells edited one by one (a facade of windows). All values are in world meters and directions. It changes the object's own shape: "
            "modifiers stay and apply on top.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Mesh object to edit."},
                "facing": {"anyOf": [{"type": "string", "enum": ["up", "down", "+x", "-x", "+y", "-y", "front", "back", "left", "right"]},
                                     {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}],
                           "description": "Faces whose outside points this way in the world: up (+z), down (-z), front (-y, toward Blender's front view), back (+y), left (-x), right (+x), or a direction [x, y, z]."},
                "angle": {"type": "number", "minimum": 0, "maximum": 180, "description": "With facing: how far in degrees a face may turn away from it. Default 20."},
                "outermost": {"type": "boolean", "description": "With facing: only the faces farthest out that way (the very top, not every upward ledge). Default false."},
                "within": {"type": "object", "properties": {"min": {"type": "array"}, "max": {"type": "array"}},
                           "description": "Faces whose centers lie inside this world box: {\"min\": [x, y, z], \"max\": [x, y, z]}."},
                "at": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Only the one face nearest to this world point."},
                "all": {"type": "boolean", "description": "Every face (with individual: true, inset or extrude each face on its own)."},
                "grid": {"type": "array", "items": {"type": "integer", "minimum": 1}, "minItems": 2, "maxItems": 2,
                         "description": "[columns, rows]: split each picked face (four corners) into cells first, columns across its width (along its bottom edge on a wall) and rows up its height; each cell is then inset and extruded on its own: a wall of windows, drawers, tiles, keys. Touching faces must split their shared edge alike."},
                "individual": {"type": "boolean", "description": "Each picked face gets its own border, walls and center, instead of touching faces moving together as one region. Default false."},
                "inset": {"type": "number", "minimum": 0, "description": "Cut a border this many meters wide inside the picked faces; they shrink inside it."},
                "extrude": {"type": "number", "description": "Pull the picked faces out along their normals by this many meters, building walls to the rest; negative pushes them in."},
                "scale": {"anyOf": [{"type": "number"}, {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}],
                          "description": "Scale the picked faces about their center: one factor or [x, y, z] along the world axes (0 brings them to a point or a line)."},
                "move": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Move the picked faces by [x, y, z] meters, stretching the faces around them."}
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) { return edit_faces(scene, args, nullptr); };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "sculpt";
        c.description =
            "Sculpt a mesh object's surface with strokes described in words, as a sculptor's brush would make them: raise a "
            "bump or a horn, carve a hollow or an eye socket, inflate, smooth, flatten, pinch a ridge tight, cut a crease, "
            "lay a cloth fold, draw wrinkles, roughen stone or bark. Each stroke works around a point (at), along a path "
            "of points (a brow, a seam, a fold line), over faces picked as edit_faces picks them (faces), or everywhere, "
            "reaching 'radius' meters with a soft edge (falloff). Points should lie on or near the surface (a raycast or "
            "measure finds them). The surface gets finer where strokes reach (edges longer than 'detail' are cut in "
            "half, following its curve), so start from a plain primitive: a ball becomes a head, a box a rock. Strokes run "
            "in order. Strength is meters for raise, carve, inflate, crease, fold, wrinkles and roughen, and 0..1 for "
            "smooth, flatten and pinch. All in world meters. It changes the object's own shape (joined into one "
            "surface; texture coordinates are dropped); modifiers stay on top.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Mesh object to sculpt."},
                "detail": {"type": "number", "exclusiveMinimum": 0, "description": "Longest edge in meters where strokes reach: smaller is finer and slower. Default: each stroke's radius / 6 (radius / 10 for crease, wrinkles and roughen)."},
                "strokes": {"type": "array", "minItems": 1, "maxItems": 200, "items": {
                    "type": "object",
                    "properties": {
                        "tool": {"type": "string", "enum": ["raise", "carve", "inflate", "smooth", "flatten", "pinch", "crease", "fold", "wrinkles", "roughen"],
                                 "description": "raise/carve: push out/in along the surface's facing; inflate: swell along each point's own normal; smooth: relax bumps; flatten: toward the average plane; pinch: draw toward the point or path (tightens ridges and creases); crease: a sharp groove; fold: a soft ridge with a dip each side (cloth); wrinkles: fine parallel grooves along the path, 'spacing' apart; roughen: noise bumps 'spacing' across."},
                        "at": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Around this world point."},
                        "path": {"type": "array", "items": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}, "minItems": 2,
                                 "description": "Along these world points, joined by straight lines."},
                        "faces": {"type": "object", "description": "Over the flat faces this picks, as edit_faces does: {\"facing\": \"up\" | [x, y, z], \"angle\", \"outermost\", \"within\": {\"min\", \"max\"}, \"at\": [x, y, z]}. The stroke fades out over 'radius' around them."},
                        "radius": {"type": "number", "exclusiveMinimum": 0, "description": "Meters the stroke reaches from its point, path or faces. Default 0.2."},
                        "strength": {"type": "number", "description": "Meters (raise, carve, inflate, crease, fold, wrinkles, roughen; negative turns it around) or 0..1 (smooth, flatten, pinch). Default 0.02 or 0.5."},
                        "falloff": {"type": "string", "enum": ["smooth", "linear", "sharp", "sphere", "constant"], "description": "How the stroke fades toward its edge. Default smooth."},
                        "direction": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "raise, carve, crease, fold, wrinkles: push this world way instead of along the surface's facing."},
                        "spacing": {"type": "number", "exclusiveMinimum": 0, "description": "wrinkles: meters between grooves; roughen: meters across a bump. Default radius / 3."},
                        "passes": {"type": "integer", "minimum": 1, "maximum": 100, "description": "smooth: how many times. Default 3."},
                        "seed": {"type": "integer", "minimum": 0, "description": "roughen: another pattern of bumps."}
                    },
                    "required": ["tool"],
                    "additionalProperties": false
                }}
            },
            "required": ["name", "strokes"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_object(scene, required_string(args, "name"));
            if (object.type != ObjectType::Mesh || !object.mesh || object.mesh->triangle_count() == 0) {
                throw std::invalid_argument("'" + object.name + "' has no surface to sculpt");
            }
            const glm::mat4 world = scene.world_matrix(object);
            if (std::abs(glm::determinant(glm::mat3(world))) < 1e-12f) throw std::invalid_argument("'" + object.name + "' is scaled flat to nothing");
            const bool mirrored = glm::determinant(glm::mat3(world)) < 0.0f;
            ops::SharedVertexMesh geometry = ops::weld(*object.mesh);
            for (glm::vec3& p : geometry.positions) p = glm::vec3(world * glm::vec4(p, 1.0f));
            if (mirrored) {
                for (std::size_t t = 0; t + 2 < geometry.indices.size(); t += 3) std::swap(geometry.indices[t + 1], geometry.indices[t + 2]);
            }
            const std::size_t triangles_before = geometry.indices.size() / 3;

            ops::SculptOptions options;
            if (auto detail = optional_number(args, "detail")) {
                if (!(*detail > 0.0f) || !std::isfinite(*detail)) throw std::invalid_argument("'detail' must be above 0");
                options.detail = *detail;
            }
            options.max_triangles = kMaxVertices / 2;
            const json& list = args.at("strokes");
            if (!list.is_array() || list.empty()) throw std::invalid_argument("'strokes' must be a list of strokes");
            std::vector<ops::SculptStroke> strokes;
            std::optional<ops::FaceMesh> faces;  // made when a stroke picks faces
            for (std::size_t i = 0; i < list.size(); ++i) {
                const json& j = list[i];
                const std::string which = "stroke " + std::to_string(i + 1);
                if (!j.is_object()) throw std::invalid_argument(which + " must be an object");
                ops::SculptStroke s;
                static const std::pair<const char*, ops::SculptTool> tools[] = {
                    {"raise", ops::SculptTool::Raise},     {"carve", ops::SculptTool::Carve},   {"inflate", ops::SculptTool::Inflate},
                    {"smooth", ops::SculptTool::Smooth},   {"flatten", ops::SculptTool::Flatten}, {"pinch", ops::SculptTool::Pinch},
                    {"crease", ops::SculptTool::Crease},   {"fold", ops::SculptTool::Fold},     {"wrinkles", ops::SculptTool::Wrinkles},
                    {"roughen", ops::SculptTool::Roughen}};
                const std::string tool = required_string(j, "tool");
                bool found = false;
                for (const auto& [n, t] : tools) {
                    if (tool == n) {
                        s.tool = t;
                        found = true;
                    }
                }
                if (!found) throw std::invalid_argument(which + ": 'tool' must be raise, carve, inflate, smooth, flatten, pinch, crease, fold, wrinkles or roughen");
                const bool fraction = s.tool == ops::SculptTool::Smooth || s.tool == ops::SculptTool::Flatten || s.tool == ops::SculptTool::Pinch;
                s.strength = fraction ? 0.5f : 0.02f;
                if (s.tool == ops::SculptTool::Smooth) s.passes = 3;
                s.at = optional_vec3(j, "at");
                if (j.contains("path")) {
                    const json& path = j.at("path");
                    if (!path.is_array() || path.size() < 2) throw std::invalid_argument(which + ": 'path' needs two points or more");
                    for (const json& point : path) {
                        if (!point.is_array() || point.size() != 3 || !point[0].is_number() || !point[1].is_number() || !point[2].is_number()) {
                            throw std::invalid_argument(which + ": each point of 'path' must be [x, y, z]");
                        }
                        s.path.emplace_back(point[0].get<float>(), point[1].get<float>(), point[2].get<float>());
                    }
                }
                if (j.contains("faces")) {
                    const json& f = j.at("faces");
                    if (!f.is_object()) throw std::invalid_argument(which + ": 'faces' must be an object such as {\"facing\": \"up\"}");
                    ops::FaceQuery query;
                    if (f.contains("facing")) {
                        if (f.at("facing").is_string()) {
                            static const std::pair<const char*, glm::vec3> names[] = {
                                {"up", {0, 0, 1}}, {"down", {0, 0, -1}}, {"+z", {0, 0, 1}}, {"-z", {0, 0, -1}}, {"+x", {1, 0, 0}},
                                {"-x", {-1, 0, 0}}, {"+y", {0, 1, 0}}, {"-y", {0, -1, 0}}, {"front", {0, -1, 0}}, {"back", {0, 1, 0}},
                                {"left", {-1, 0, 0}}, {"right", {1, 0, 0}}};
                            for (const auto& [n, v] : names) {
                                if (f.at("facing") == n) query.facing = v;
                            }
                            if (!query.facing) throw std::invalid_argument(which + ": 'facing' must be up, down, +x, -x, +y, -y, front, back, left, right or [x, y, z]");
                        } else {
                            query.facing = optional_vec3(f, "facing");
                        }
                    }
                    if (auto angle = optional_number(f, "angle")) query.angle = *angle;
                    query.outermost = optional_bool(f, "outermost").value_or(false);
                    query.at = optional_vec3(f, "at");
                    if (f.contains("within")) {
                        const json& box = f.at("within");
                        if (!box.is_object() || !box.contains("min") || !box.contains("max")) throw std::invalid_argument(which + ": 'within' must be {\"min\": [x, y, z], \"max\": [x, y, z]}");
                        Bounds b;
                        b.min = *optional_vec3(box, "min");
                        b.max = *optional_vec3(box, "max");
                        b.empty = false;
                        query.within = b;
                    }
                    if (!faces) faces = ops::flat_faces(geometry, 10.0f);
                    const std::vector<bool> picked = ops::select_faces(*faces, query);
                    s.region.assign(geometry.positions.size(), false);
                    std::size_t count = 0;
                    for (std::size_t t = 0; t < faces->face_of.size(); ++t) {
                        if (!picked[faces->face_of[t]]) continue;
                        for (int k = 0; k < 3; ++k) s.region[faces->geometry.indices[3 * t + static_cast<std::size_t>(k)]] = true;
                        ++count;
                    }
                    if (count == 0) throw std::invalid_argument(which + ": 'faces' picks no face of '" + object.name + "'");
                }
                const int places = (s.at ? 1 : 0) + (s.path.empty() ? 0 : 1) + (s.region.empty() ? 0 : 1);
                if (places > 1) throw std::invalid_argument(which + ": give one of 'at', 'path' or 'faces' (none works everywhere)");
                if (auto radius = optional_number(j, "radius")) s.radius = *radius;
                if (auto strength = optional_number(j, "strength")) s.strength = *strength;
                if (fraction && !(s.strength >= 0.0f && s.strength <= 1.0f)) throw std::invalid_argument(which + ": " + tool + "'s 'strength' is 0..1");
                if (auto falloff = optional_string(j, "falloff")) {
                    static const std::pair<const char*, ops::SculptFalloff> names[] = {
                        {"smooth", ops::SculptFalloff::Smooth}, {"linear", ops::SculptFalloff::Linear}, {"sharp", ops::SculptFalloff::Sharp},
                        {"sphere", ops::SculptFalloff::Sphere}, {"constant", ops::SculptFalloff::Constant}};
                    bool ok = false;
                    for (const auto& [n, v] : names) {
                        if (*falloff == n) {
                            s.falloff = v;
                            ok = true;
                        }
                    }
                    if (!ok) throw std::invalid_argument(which + ": 'falloff' must be smooth, linear, sharp, sphere or constant");
                }
                if (auto direction = optional_vec3(j, "direction")) {
                    if (!(glm::length(*direction) > 1e-6f)) throw std::invalid_argument(which + ": 'direction' must not be [0, 0, 0]");
                    s.direction = glm::normalize(*direction);
                }
                if (auto spacing = optional_number(j, "spacing")) s.spacing = *spacing;
                if (j.contains("passes")) s.passes = static_cast<int>(*optional_number(j, "passes"));
                if (j.contains("seed")) s.seed = static_cast<std::uint32_t>(*optional_number(j, "seed"));
                strokes.push_back(std::move(s));
            }

            ops::SculptResult sculpted = ops::sculpt(std::move(geometry), strokes, options);
            const glm::mat4 local = glm::inverse(world);
            for (glm::vec3& p : sculpted.geometry.positions) p = glm::vec3(local * glm::vec4(p, 1.0f));
            if (mirrored) {
                for (std::size_t t = 0; t + 2 < sculpted.geometry.indices.size(); t += 3) {
                    std::swap(sculpted.geometry.indices[t + 1], sculpted.geometry.indices[t + 2]);
                }
            }
            json warnings = sculpted.warnings;
            if (!object.mesh->uvs.empty()) warnings.push_back("the shape's texture coordinates are dropped; images now lie as 'fit' would place them");
            object.mesh = std::make_shared<const Mesh>(ops::with_auto_smooth_normals(sculpted.geometry, 60.0f, true));
            const std::size_t triangles_after = object.mesh->triangle_count();
            object.kind = "mesh";
            json report = json::array();
            for (const ops::SculptStrokeReport& r : sculpted.strokes) {
                report.push_back({{"moved_vertices", r.vertices}, {"farthest", std::round(r.moved * 10000.0f) / 10000.0f}});
            }
            json result = {{"updated", describe(scene, object)}, {"triangles", {{"before", triangles_before}, {"after", triangles_after}}}, {"strokes", report}};
            if (!object.modifiers.empty()) {
                result["note"] = "its " + std::to_string(object.modifiers.size()) + (object.modifiers.size() == 1 ? " modifier applies" : " modifiers apply") +
                                 " on top of the sculpted shape";
            }
            if (!warnings.empty()) result["warnings"] = warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
