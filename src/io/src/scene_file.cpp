#include "shapeword/io/scene_file.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

#include <glm/vec2.hpp>
#include <glm/geometric.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/material_graph.hpp"

namespace shapeword::io {

// What the reader of live updates has: everything the previous update referred to.
struct LiveSceneWriter::State {
    struct Sent {
        std::shared_ptr<const void> keep;  // keeps the key's address from being reused
        std::uint64_t id = 0;
    };
    std::map<const void*, Sent> sent;  // after the previous update
    std::map<const void*, Sent> used;  // in the update being written
    std::uint64_t next_id = 1;

    // The number for `item` in this update, and whether the reader already has it.
    std::pair<std::uint64_t, bool> use(const std::shared_ptr<const void>& item) {
        if (auto it = used.find(item.get()); it != used.end()) return {it->second.id, true};
        if (auto it = sent.find(item.get()); it != sent.end()) {
            used.emplace(item.get(), it->second);
            return {it->second.id, true};
        }
        const std::uint64_t id = next_id++;
        used.emplace(item.get(), Sent{item, id});
        return {id, false};
    }
};

struct LiveSceneReader::State {
    std::map<std::uint64_t, std::shared_ptr<const Mesh>> meshes;
    std::map<std::uint64_t, std::shared_ptr<const Image>> images;
    std::map<std::uint64_t, std::shared_ptr<const SkyImage>> skies;
    std::map<std::uint64_t, std::shared_ptr<const ShapeKeys>> shapes;
};

namespace {

using nlohmann::json;

constexpr char kMagic[4] = {'S', 'W', 'S', 'C'};
constexpr std::size_t kMaxObjects = 100'000;
constexpr std::size_t kMaxModifiers = 64;
constexpr std::size_t kMaxClips = 10'000;
constexpr std::size_t kMaxPlays = 10'000;
constexpr std::size_t kMaxKeys = 1'000'000;  // per channel: imported motion capture can be long
constexpr std::size_t kMaxPathPoints = 10'000;
constexpr std::size_t kMaxShapeKeys = 1'000;  // per object
constexpr std::size_t kMaxNameLength = 1024;
constexpr std::size_t kMaxFaceEdits = 10'000;  // per recipe
constexpr std::size_t kMaxRelations = 16;       // per object
constexpr const char* kRelationKinds[] = {"on", "inside", "against", "beside", "between", "align", "facing", "frames", "settle"};  // as Relation::Kind

// ---- writing ----

json vec3_json(const glm::vec3& v) {
    return json::array({v.x, v.y, v.z});
}

class BinaryWriter {
public:
    template <typename T>
    json add(const std::vector<T>& values) {
        while (bytes_.size() % 4 != 0) bytes_.push_back(0);
        const std::size_t offset = bytes_.size();
        const auto* data = reinterpret_cast<const std::uint8_t*>(values.data());
        bytes_.insert(bytes_.end(), data, data + values.size() * sizeof(T));
        if (!values.empty()) sizes_[offset] = values.size() * sizeof(T);
        return {{"offset", offset}, {"count", values.size()}};
    }
    std::vector<std::uint8_t>& bytes() { return bytes_; }
    const std::map<std::size_t, std::size_t>& sizes() const { return sizes_; }  // of each block, by its offset

private:
    std::vector<std::uint8_t> bytes_;
    std::map<std::size_t, std::size_t> sizes_;
};

json matrix_json(const glm::mat4& m) {
    json list = json::array();
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) list.push_back(m[c][r]);
    }
    return list;
}

json keys_json(const std::vector<Keyframe>& keys);

json shape_channels_json(const ShapeChannels& channels) {
    json out = json::object();
    for (const auto& [name, keys] : channels) out[name] = keys_json(keys);
    return out;
}

json keys_json(const std::vector<Keyframe>& keys) {
    json list = json::array();
    for (const Keyframe& k : keys) {
        list.push_back(json::array({k.time, k.value.x, k.value.y, k.value.z, to_string(k.interpolation)}));
    }
    return list;
}

json modifier_json(const Modifier& m, const std::map<ObjectId, std::size_t>& object_index) {
    json j = {{"name", m.name}, {"type", to_string(m.type)}, {"enabled", m.enabled}};
    switch (m.type) {
        case ModifierType::Array:
            j["count"] = m.count;
            j["offset"] = vec3_json(m.offset);
            j["angle"] = m.radial_angle;
            j["axis"] = m.radial_axis;
            j["center"] = vec3_json(m.center);
            j["merge"] = m.array_merge;
            break;
        case ModifierType::Mirror:
            j["axes"] = json::array({m.axes[0], m.axes[1], m.axes[2]});
            j["center"] = vec3_json(m.center);
            j["merge"] = m.mirror_merge;
            j["bisect"] = m.bisect;
            break;
        case ModifierType::Bevel:
            j["width"] = m.width;
            j["segments"] = m.segments;
            j["angle"] = m.angle;
            j["profile"] = m.profile;
            if (m.bevel_along >= 0) j["along"] = m.bevel_along;
            if (m.bevel_within) j["within"] = json::array({json::array({m.within_low.x, m.within_low.y, m.within_low.z}), json::array({m.within_high.x, m.within_high.y, m.within_high.z})});
            break;
        case ModifierType::Subdivision:
            j["levels"] = m.levels;
            j["simple"] = m.simple;
            j["crease"] = m.crease;
            j["crease_angle"] = m.crease_angle;
            break;
        case ModifierType::Bend:
        case ModifierType::Twist:
        case ModifierType::Taper:
            j["axis"] = m.deform_axis;
            j["angle"] = m.deform_angle;
            j["toward"] = m.bend_toward;
            j["factor"] = m.taper;
            break;
        case ModifierType::Displace:
            j["strength"] = m.strength;
            j["size"] = m.noise_size;
            j["seed"] = m.seed;
            j["axis"] = m.displace_axis;
            j["midlevel"] = m.midlevel;
            break;
        case ModifierType::Solidify:
            j["thickness"] = m.thickness;
            break;
        case ModifierType::Weld:
            j["distance"] = m.merge_distance;
            break;
        case ModifierType::Decimate:
            j["ratio"] = m.ratio;
            break;
        case ModifierType::Remesh:
            j["voxel_size"] = m.voxel_size;
            break;
        case ModifierType::UvProject:
            j["projection"] = m.uv_projection;
            j["axis"] = m.deform_axis;
            j["tile_size"] = m.uv_tile;
            if (m.uv_set != 1) j["uv_set"] = m.uv_set;
            j["seam_angle"] = m.uv_seam_angle;
            if (!m.uv_seams.empty()) {
                json paths = json::array();
                for (const std::vector<glm::vec3>& path : m.uv_seams) {
                    json points = json::array();
                    for (const glm::vec3& p : path) points.push_back(vec3_json(p));
                    paths.push_back(points);
                }
                j["seams"] = paths;
            }
            break;
        case ModifierType::Conform:
            j["direction"] = vec3_json(m.direction);
            j["gap"] = m.gap;
            [[fallthrough]];
        case ModifierType::Boolean: {
            j["operation"] = to_string(m.operation);
            const auto it = object_index.find(m.tool);
            j["tool"] = it == object_index.end() ? json(nullptr) : json(it->second);
            break;
        }
    }
    return j;
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

void put_u64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

// ---- reading ----

[[noreturn]] void bad(const std::string& message) {
    throw std::invalid_argument("not a valid Shapeword scene file: " + message);
}

const json& field(const json& object, const char* key) {
    if (!object.is_object() || !object.contains(key)) bad(std::string("'") + key + "' is missing");
    return object.at(key);
}

float number(const json& value, const std::string& what, float low = -1e30f, float high = 1e30f) {
    if (!value.is_number()) bad(what + " must be a number");
    const double v = value.get<double>();
    if (!std::isfinite(v) || v < low || v > high) bad(what + " is out of range");
    return static_cast<float>(v);
}

float number_field(const json& object, const char* key, float low = -1e30f, float high = 1e30f) {
    return number(field(object, key), key, low, high);
}

int integer_field(const json& object, const char* key, int low, int high) {
    const json& value = field(object, key);
    if (!value.is_number_integer()) bad(std::string("'") + key + "' must be a whole number");
    const auto v = value.get<std::int64_t>();
    if (v < low || v > high) bad(std::string("'") + key + "' is out of range");
    return static_cast<int>(v);
}

bool bool_field(const json& object, const char* key) {
    const json& value = field(object, key);
    if (!value.is_boolean()) bad(std::string("'") + key + "' must be true or false");
    return value.get<bool>();
}

std::string string_field(const json& object, const char* key) {
    const json& value = field(object, key);
    if (!value.is_string()) bad(std::string("'") + key + "' must be text");
    std::string text = value.get<std::string>();
    if (text.size() > kMaxNameLength) bad(std::string("'") + key + "' is too long");
    return text;
}

glm::vec3 vec3_field(const json& object, const char* key) {
    const json& value = field(object, key);
    if (!value.is_array() || value.size() != 3) bad(std::string("'") + key + "' must be [x, y, z]");
    return {number(value[0], key), number(value[1], key), number(value[2], key)};
}

glm::vec3 vec3_value(const json& value) {
    if (!value.is_array() || value.size() != 3) bad("a point must be [x, y, z]");
    return {number(value[0], "point"), number(value[1], "point"), number(value[2], "point")};
}

glm::mat4 matrix_field(const json& value, const char* what) {
    if (!value.is_array() || value.size() != 16) bad(std::string(what) + " must be 16 numbers");
    glm::mat4 m(1.0f);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) m[c][r] = number(value[static_cast<std::size_t>(4 * c + r)], what);
    }
    return m;
}

std::size_t index_field(const json& value, std::size_t count, const char* what) {
    if (!value.is_number_unsigned() || value.get<std::uint64_t>() >= count) bad(std::string(what) + " index is out of range");
    return static_cast<std::size_t>(value.get<std::uint64_t>());
}

// Reads a name given by to_string() for one of `values`.
template <typename E, std::size_t N>
E enum_field(const json& object, const char* key, const E (&values)[N]) {
    const std::string text = string_field(object, key);
    for (const E value : values) {
        if (text == to_string(value)) return value;
    }
    bad(std::string("'") + key + "' has an unknown value \"" + text + "\"");
}

class BinaryReader {
public:
    explicit BinaryReader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    template <typename T>
    std::vector<T> read(const json& range, const char* what) const {
        const std::uint64_t offset = field(range, "offset").is_number_unsigned() ? range.at("offset").get<std::uint64_t>() : ~0ull;
        const std::uint64_t count = field(range, "count").is_number_unsigned() ? range.at("count").get<std::uint64_t>() : ~0ull;
        if (offset > size_ || count > (size_ - offset) / sizeof(T)) bad(std::string(what) + " lies outside the file");
        std::vector<T> values(static_cast<std::size_t>(count));
        if (count > 0) std::memcpy(values.data(), data_ + offset, static_cast<std::size_t>(count) * sizeof(T));
        return values;
    }

private:
    const std::uint8_t* data_;
    std::size_t size_;
};

std::vector<Keyframe> read_keys(const json& list, const char* channel);

// Keyed shape key weights: {"Smile": [keys], ...}.
ShapeChannels read_shape_channels(const json& channels) {
    if (!channels.is_object() || channels.size() > kMaxShapeKeys) bad("keyed shape keys must be an object of at most 1000 lists");
    ShapeChannels out;
    for (const auto& [name, keys] : channels.items()) {
        if (name.empty() || name.size() > 200) bad("a keyed shape key's name must be 1 to 200 characters");
        out[name] = read_keys(keys, "shape key");
    }
    return out;
}

std::vector<Keyframe> read_keys(const json& list, const char* channel) {
    if (!list.is_array()) bad(std::string("animation '") + channel + "' must be a list");
    if (list.size() > kMaxKeys) bad(std::string("animation '") + channel + "' has too many keys");
    constexpr Interpolation kInterpolations[] = {Interpolation::Smooth, Interpolation::Linear, Interpolation::Step,
                                                  Interpolation::EaseIn, Interpolation::EaseOut, Interpolation::EaseInOut,
                                                  Interpolation::Back, Interpolation::Bounce, Interpolation::Elastic};
    std::vector<Keyframe> keys;
    for (const json& k : list) {
        if (!k.is_array() || k.size() != 5 || !k[4].is_string()) bad("a keyframe must be [time, x, y, z, interpolation]");
        Keyframe key;
        key.time = number(k[0], "keyframe time", 0.0f, 3600.0f);
        key.value = {number(k[1], "keyframe value"), number(k[2], "keyframe value"), number(k[3], "keyframe value")};
        key.interpolation = enum_field(json{{"interpolation", k[4]}}, "interpolation", kInterpolations);
        if (keys.empty() || key.time >= keys.back().time + 0.001f) {
            keys.push_back(key);  // in order, as written: no search
        } else {
            set_keyframe(keys, key);
        }
    }
    return keys;
}

}  // namespace

// A name from the content: 128 bits of FNV-1a, from two starting points.
static std::string content_name(const std::uint8_t* data, std::size_t size) {
    std::string name;
    for (std::uint64_t hash : {0xcbf29ce484222325ull, 0x9ae16a3b2f90404full}) {
        for (std::size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * 0x100000001b3ull;
        for (int digit = 15; digit >= 0; --digit) name += "0123456789abcdef"[(hash >> (4 * digit)) & 15u];
    }
    return name;
}

// Folder scenes: {"offset", "count"} of the binary part becomes {"asset", "count"}, a file of its own.
static void blocks_to_assets(json& value, BinaryWriter& binary, std::map<std::string, std::vector<std::uint8_t>>& assets) {
    if (value.is_object() && value.size() == 2 && value.contains("offset") && value.contains("count") && value["offset"].is_number_unsigned()) {
        const std::size_t offset = value["offset"].get<std::size_t>();
        const auto size = value["count"] == 0 ? binary.sizes().end() : binary.sizes().find(offset);
        std::string name;
        if (size != binary.sizes().end()) {
            const std::uint8_t* data = binary.bytes().data() + offset;
            name = content_name(data, size->second);
            assets.try_emplace(name, data, data + size->second);
        }
        value = {{"asset", name}, {"count", value["count"]}};
        return;
    }
    if (value.is_structured()) {
        for (json& inner : value) blocks_to_assets(inner, binary, assets);
    }
}

// In a file, things refer to each other by their place in its lists. In a folder they do by name, so that
// adding or deleting one changes its own lines only: objects by theirs, meshes, images and recipes by their content.
constexpr const char* kShared[] = {"meshes", "images", "recipes"};

// Visits everything in `object` (an entry of 'objects') that refers to another entry of the file:
// visit(value, list), the list being "objects" or one of kShared.
template <typename Visit>
void each_reference(json& object, const Visit& visit) {
    const auto one = [&](json& holder, const char* key, const char* list) {
        if (holder.is_object() && holder.contains(key) && !holder[key].is_null()) visit(holder[key], list);
    };
    const auto many = [&](json& holder, const char* key, const char* list) {
        if (!holder.is_object() || !holder.contains(key) || !holder[key].is_array()) return;
        for (json& value : holder[key]) visit(value, list);
    };
    const auto within = [](json& holder, const char* key) -> json& {
        static json none;
        none = nullptr;
        return holder.is_object() && holder.contains(key) ? holder[key] : none;
    };
    one(object, "mesh", "meshes");
    one(object, "recipe", "recipes");
    for (const char* key : {"parent", "scattered_from"}) one(object, key, "objects");
    json& material = within(object, "material");
    for (const char* key : {"image", "normal_map", "roughness_map", "metallic_map", "occlusion_map", "emission_map"}) one(material, key, "images");
    one(within(object, "camera"), "focus_object", "objects");
    json& scatter = within(object, "scatter");
    one(scatter, "over", "objects");
    many(scatter, "sources", "objects");
    many(scatter, "avoid", "objects");
    many(within(object, "skin"), "bones", "objects");
    if (json& list = within(object, "relations"); list.is_array()) {
        for (json& r : list) {
            one(r, "target", "objects");
            one(r, "second", "objects");
            many(r, "others", "objects");
        }
    }
    if (json& list = within(object, "modifiers"); list.is_array()) {
        for (json& m : list) one(m, "tool", "objects");
    }
    json& animation = within(object, "animation");
    one(animation, "track", "objects");
    if (animation.is_object() && animation.contains("ik")) {
        one(animation["ik"], "target", "objects");
        one(animation["ik"], "pole", "objects");
    }
}

template <typename Visit>
void each_scene_reference(json& document, const Visit& visit) {
    if (document.contains("active_camera")) visit(document["active_camera"], "objects");
    if (!document.contains("clips") || !document["clips"].is_array()) return;
    for (json& clip : document["clips"]) {
        if (!clip.is_object() || !clip.contains("tracks") || !clip["tracks"].is_array()) continue;
        for (json& track : clip["tracks"]) {
            if (track.is_object() && track.contains("object")) visit(track["object"], "objects");
        }
    }
}

static void numbers_to_names(json& document) {
    std::map<std::string, std::vector<std::string>> names;
    for (const char* list : kShared) {
        if (!document.contains(list)) continue;
        json named = json::object();
        for (json& entry : document[list]) {
            const std::string text = entry.dump(-1, ' ', false, json::error_handler_t::replace);
            const std::string name = content_name(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()).substr(0, 16);
            names[list].push_back(name);
            named[name] = std::move(entry);
        }
        document[list] = std::move(named);
    }
    for (const json& object : document["objects"]) names["objects"].push_back(object["name"].get<std::string>());
    const auto visit = [&](json& value, const char* list) {
        if (value.is_number_unsigned()) value = names[list].at(value.get<std::size_t>());
    };
    json objects = json::object();
    each_scene_reference(document, visit);
    for (json& object : document["objects"]) {
        each_reference(object, visit);
        std::string name = object["name"].get<std::string>();
        object.erase("name");
        objects[std::move(name)] = std::move(object);
    }
    document["objects"] = std::move(objects);
}

// Back again; a folder that has them by number is read as it is. Anything unexpected is left for the reader to refuse.
static void names_to_numbers(json& document) {
    std::map<std::string, std::map<std::string, std::size_t>> places;
    for (const char* list : {"meshes", "images", "recipes", "objects"}) {
        if (!document.contains(list) || !document[list].is_object()) continue;
        json numbered = json::array();
        for (auto& [name, entry] : document[list].items()) {
            places[list].emplace(name, numbered.size());
            if (std::string(list) == "objects") {
                if (!entry.is_object()) bad("an object's entry must be an object");
                entry["name"] = name;
            }
            numbered.push_back(std::move(entry));
        }
        document[list] = std::move(numbered);
    }
    if (places.empty() || !document.contains("objects") || !document["objects"].is_array()) return;
    const auto visit = [&](json& value, const char* list) {
        if (!value.is_string()) return;
        const auto known = places.find(list);
        const auto it = known == places.end() ? std::map<std::string, std::size_t>::const_iterator{} : known->second.find(value.get<std::string>());
        if (known == places.end() || it == known->second.end()) {
            bad("scene.json refers to '" + value.get<std::string>() + "', which is not in its " + list + "; after a merge, one side may have deleted it");
        }
        value = it->second;
    };
    each_scene_reference(document, visit);
    for (json& object : document["objects"]) each_reference(object, visit);
}

static std::vector<std::uint8_t> write_scene(const Scene& scene, const std::string& generator, LiveSceneWriter::State* live, SceneFolder* folder = nullptr) {
    BinaryWriter binary;
    std::map<const Mesh*, std::size_t> mesh_index;
    std::map<const Image*, std::size_t> image_index;
    std::map<ObjectId, std::size_t> object_index;
    json meshes = json::array();
    json images = json::array();
    json objects = json::array();
    json recipes = json::array();  // shared by copies of an object
    std::map<const Recipe*, std::size_t> recipe_index;

    for (std::size_t i = 0; i < scene.objects().size(); ++i) object_index.emplace(scene.objects()[i].id, i);

    for (const Object& o : scene.objects()) {
        json object = {{"name", o.name},
                       {"kind", o.kind},
                       {"type", to_string(o.type)},
                       {"visible", o.visible},
                       {"collection", o.collection},
                       {"location", vec3_json(o.transform.translation)},
                       {"rotation", vec3_json(o.transform.rotation)},
                       {"scale", vec3_json(o.transform.scale)}};
        if (const auto parent = object_index.find(o.parent); o.parent != 0 && parent != object_index.end()) {
            object["parent"] = parent->second;
        }
        // Live updates show modifier results; files keep the original mesh and its modifiers.
        // A skinned mesh is sent unbent with its weights, so the window can bend it as the bones move.
        const std::shared_ptr<const Mesh>& stored = !live                                               ? o.mesh
                                                    : (o.skin.bound() && o.skin.weights) || o.shapes_fit() ? o.unskinned_mesh()
                                                                                                           : o.shown_mesh();
        if (stored) {
            auto it = mesh_index.find(stored.get());
            if (it == mesh_index.end()) {
                json mesh = json::object();
                const auto [id, known] = live ? live->use(stored) : std::pair<std::uint64_t, bool>{0, false};
                if (live) mesh["id"] = id;
                if (!known) {
                    mesh["positions"] = binary.add(stored->positions);
                    mesh["normals"] = binary.add(stored->normals);
                    mesh["indices"] = binary.add(stored->indices);
                    if (!stored->uvs.empty()) mesh["uvs"] = binary.add(stored->uvs);
                    if (!stored->uvs2.empty()) mesh["uvs2"] = binary.add(stored->uvs2);
                }
                meshes.push_back(std::move(mesh));
                it = mesh_index.emplace(stored.get(), meshes.size() - 1).first;
            }
            object["mesh"] = it->second;
        }
        if (!live && o.recipe_holds()) {
            auto it = recipe_index.find(o.recipe.get());
            if (it == recipe_index.end()) {
                json edits = json::array();
                for (const Recipe::Edit& e : o.recipe->edits) {
                    edits.push_back({{"arguments", json::parse(e.arguments)}, {"placement", matrix_json(e.placement)}, {"faces", e.faces}});
                }
                recipes.push_back({{"tool", o.recipe->tool}, {"arguments", json::parse(o.recipe->arguments)},
                                   {"origin", vec3_json(o.recipe->origin)}, {"edits", std::move(edits)}});
                it = recipe_index.emplace(o.recipe.get(), recipes.size() - 1).first;
            }
            object["recipe"] = it->second;
        }
        if (!live && o.source && o.part_holds()) {
            const ImportSource& s = *o.source;
            object["import"] = {{"file", s.file}, {"part", s.part}, {"center", vec3_json(s.center)}, {"scale", s.scale},
                                {"color", vec3_json(s.color)}, {"painted", s.painted}};
        }
        if (!live && !o.relations.empty()) {
            json relations = json::array();
            for (const Relation& r : o.relations) {
                if (r.rooted) {  // thousands of scattered copies: only what it says
                    json entry = {{"kind", "on"}, {"rooted", true}};
                    if (r.tilt) entry["turn"] = {r.turn.x, r.turn.y, r.turn.z, r.turn.w};
                    if (const auto it = object_index.find(r.target); it != object_index.end()) entry["target"] = it->second;
                    relations.push_back(std::move(entry));
                    continue;
                }
                json entry = {{"kind", kRelationKinds[static_cast<std::size_t>(r.kind)]}, {"at", static_cast<int>(r.at)}, {"spot", vec3_json(r.spot)},
                              {"axis", r.axis}, {"positive", r.positive}, {"centered", r.centered}, {"axes", r.axes}, {"side", r.side}, {"t", r.t},
                              {"gap", r.gap}, {"tilt", r.tilt}, {"turn", {r.turn.x, r.turn.y, r.turn.z, r.turn.w}}};
                if (r.kind == Relation::Kind::Frames) {
                    json others = json::array();
                    for (const ObjectId id : r.others) {
                        if (const auto it = object_index.find(id); it != object_index.end()) others.push_back(it->second);
                    }
                    entry["others"] = std::move(others);
                    entry["view"] = vec3_json(r.view);
                }
                if (r.kind == Relation::Kind::Settle) {
                    entry["start"] = vec3_json(r.start);
                    entry["turn"] = {r.start_turn.x, r.start_turn.y, r.start_turn.z, r.start_turn.w};
                }
                for (const auto& [key, id] : {std::pair{"target", r.target}, std::pair{"second", r.second}}) {
                    if (const auto it = object_index.find(id); id != 0 && it != object_index.end()) entry[key] = it->second;
                }
                relations.push_back(std::move(entry));
            }
            object["relations"] = std::move(relations);
            object["nudge"] = vec3_json(o.nudge);
        }
        if (!live && o.scatter) {
            const auto list = [&](const std::vector<ObjectId>& ids) {
                json out = json::array();
                for (const ObjectId id : ids) {
                    if (const auto it = object_index.find(id); it != object_index.end()) out.push_back(it->second);
                }
                return out;
            };
            // One whose sources are gone can no longer be scattered again: the copies are just objects.
            const bool whole = object_index.count(o.scatter->over) != 0 && list(o.scatter->sources).size() == o.scatter->sources.size();
            if (whole) {
                object["scatter"] = {{"arguments", json::parse(o.scatter->arguments)}, {"sources", list(o.scatter->sources)}, {"over", object_index.at(o.scatter->over)},
                                     {"avoid", list(o.scatter->avoid)}, {"placed", o.scatter->placed}};
            }
        }
        if (const auto it = object_index.find(o.scattered_from); !live && o.scattered_from != 0 && it != object_index.end()) object["scattered_from"] = it->second;
        if (!live && !o.recipe_part.empty()) {
            object["recipe_part"] = o.recipe_part;
            object["recipe_part_holds"] = o.part_holds();
        }
        const Material& m = o.material;
        json material = {{"base_color", vec3_json(m.base_color)},
                         {"roughness", m.roughness},
                         {"metallic", m.metallic},
                         {"pattern", to_string(m.pattern)},
                         {"pattern_color", vec3_json(m.pattern_color)},
                         {"pattern_scale", m.pattern_scale},
                         {"image_mapping", to_string(m.image_mapping)},
                         {"image_wrap", to_string(m.image_wrap)},
                         {"image_scale", m.image_scale},
                         {"emission", vec3_json(m.emission)},
                         {"emission_strength", m.emission_strength},
                         {"transmission", m.transmission},
                         {"ior", m.ior},
                         {"flat_shading", m.flat_shading},
                         {"smooth_angle", m.smooth_angle},
                         {"bump", m.bump},
                         {"subsurface", m.subsurface},
                         {"subsurface_radius", m.subsurface_radius}};
        if (m.is_volume()) {
            material["volume_density"] = m.volume_density;
            material["volume_anisotropy"] = m.volume_anisotropy;
            material["volume_noise"] = m.volume_noise;
            material["volume_noise_size"] = m.volume_noise_size;
        }
        // Pictures are stored once however many materials and maps use them.
        const auto picture = [&](const std::shared_ptr<const Image>& picture) {
            auto it = image_index.find(picture.get());
            if (it == image_index.end()) {
                json image = {{"source", picture->source}};
                const auto [id, known] = live ? live->use(picture) : std::pair<std::uint64_t, bool>{0, false};
                if (live) image["id"] = id;
                if (!known) {
                    // The original file when there is one, so nothing is lost to re-encoding.
                    const std::vector<std::uint8_t> file =
                        picture->encoded.empty() ? encode_png_rgba(picture->width, picture->height, picture->rgba.data())
                                                 : picture->encoded;
                    image["file"] = binary.add(file);
                }
                images.push_back(std::move(image));
                it = image_index.emplace(picture.get(), images.size() - 1).first;
            }
            return it->second;
        };
        if (m.image) {
            material["image"] = picture(m.image);
            if (m.image_tint != glm::vec3(1.0f)) material["image_tint"] = vec3_json(m.image_tint);
        }
        if (m.normal_map) {
            material["normal_map"] = picture(m.normal_map);
            material["normal_strength"] = m.normal_strength;
        }
        if (m.roughness_map) material["roughness_map"] = picture(m.roughness_map);
        if (m.metallic_map) material["metallic_map"] = picture(m.metallic_map);
        if (m.occlusion_map) {
            material["occlusion_map"] = picture(m.occlusion_map);
            material["occlusion_strength"] = m.occlusion_strength;
        }
        if (m.emission_map) material["emission_map"] = picture(m.emission_map);
        if (m.second_uv_maps != 0) material["second_uv_maps"] = m.second_uv_maps;
        if (m.alpha_mode != AlphaMode::Opaque) {
            material["alpha_mode"] = m.alpha_mode == AlphaMode::Mask ? "mask" : "blend";
            material["alpha_cutoff"] = m.alpha_cutoff;
        }
        if (m.opacity != 1.0f) material["opacity"] = m.opacity;
        if (m.graph) material["graph"] = json::parse(m.graph->source);
        object["material"] = std::move(material);
        if (o.type == ObjectType::Light) {
            object["light"] = {{"type", to_string(o.light.type)},
                               {"color", vec3_json(o.light.color)},
                               {"power", o.light.power},
                               {"spot_size", o.light.spot_size},
                               {"spot_blend", o.light.spot_blend},
                               {"size_x", o.light.size_x},
                               {"size_y", o.light.size_y}};
        } else if (o.type == ObjectType::Bone) {
            object["bone"] = {{"tail", vec3_json(o.bone.tail)}};
        } else if (o.type == ObjectType::Camera) {
            object["camera"] = {{"lens", o.camera.lens}, {"clip_start", o.camera.clip_start}, {"clip_end", o.camera.clip_end},
                                {"fstop", o.camera.fstop}, {"focus_distance", o.camera.focus_distance}};
            if (auto it = object_index.find(o.camera.focus_object); o.camera.focus_object != 0 && it != object_index.end()) {
                object["camera"]["focus_object"] = it->second;
            }
        }
        json modifiers = json::array();
        if (!live) {
            for (const Modifier& modifier : o.modifiers) modifiers.push_back(modifier_json(modifier, object_index));
        }
        object["modifiers"] = std::move(modifiers);
        object["animation"] = {{"location", keys_json(o.animation.location)},
                               {"rotation", keys_json(o.animation.rotation)},
                               {"scale", keys_json(o.animation.scale)}};
        if (!o.animation.shapes.empty()) object["animation"]["shapes"] = shape_channels_json(o.animation.shapes);
        if (!o.animation.plays.empty()) {
            json plays = json::array();
            for (const ClipPlay& play : o.animation.plays) {
                // A play of a clip that does not move the object (a copy of one that it does) does nothing: left out.
                const Clip* clip = scene.find_clip(play.clip);
                if (clip == nullptr || clip->tracks.count(o.id) == 0) continue;
                plays.push_back({{"clip", play.clip}, {"start", play.start}, {"speed", play.speed}, {"repeat", play.repeat}, {"blend", play.blend}});
            }
            object["animation"]["plays"] = std::move(plays);
        }
        if (o.animation.has_path()) {
            const PathMotion& p = o.animation.path;
            json points = json::array();
            for (const glm::vec3& point : p.points) points.push_back(vec3_json(point));
            object["animation"]["path"] = {{"points", std::move(points)}, {"smooth", p.smooth}, {"closed", p.closed},
                                           {"start", p.start}, {"end", p.end}, {"ease", p.ease}, {"orient", p.orient}};
            if (p.bank != 0.0f) object["animation"]["path"]["bank"] = p.bank;
            if (p.follow_up) object["animation"]["path"]["follow_up"] = true;
        }
        if (auto it = object_index.find(o.animation.ik.target); o.animation.ik.target != 0 && it != object_index.end()) {
            const IkConstraint& ik = o.animation.ik;
            json reach = {{"target", it->second}, {"chain", ik.chain}, {"influence", ik.influence}};
            if (auto pole = object_index.find(ik.pole); ik.pole != 0 && pole != object_index.end()) reach["pole"] = pole->second;
            if (ik.bend_set) reach["bend"] = vec3_json(ik.bend);
            if (ik.keep_rotation) reach["keep_rotation"] = true;
            object["animation"]["ik"] = std::move(reach);
        }
        if (auto it = object_index.find(o.animation.track); o.animation.track != 0 && it != object_index.end()) {
            object["animation"]["track"] = it->second;
        }
        if (!o.on_click.empty() && scene.find_clip(o.on_click) != nullptr) object["on_click"] = o.on_click;
        if (o.animation.facing_set) object["animation"]["facing"] = to_string(o.animation.facing);
        if (o.skin.bound()) {
            json bones = json::array();
            json bind = json::array();
            bool complete = o.skin.bind_bones.size() == o.skin.bones.size();
            for (std::size_t j = 0; j < o.skin.bones.size() && complete; ++j) {
                const auto it = object_index.find(o.skin.bones[j]);
                if (it == object_index.end()) {
                    complete = false;
                    break;
                }
                bones.push_back(it->second);
                bind.push_back(matrix_json(o.skin.bind_bones[j]));
            }
            if (complete) {
                json skin = {{"bones", std::move(bones)}, {"bind_bones", std::move(bind)}, {"bind_mesh", matrix_json(o.skin.bind_mesh)}};
                if (o.skin.preserve_volume) skin["preserve_volume"] = true;
                if (o.skin.smooth > 0) skin["smooth"] = o.skin.smooth;
                if (live && o.skin.weights && o.skin.weights->base == stored) {
                    skin["joints"] = binary.add(o.skin.weights->joints);
                    skin["weights"] = binary.add(o.skin.weights->weights);
                }
                if (!live && o.skin.given && o.skin.given->base == o.mesh) {
                    skin["given_joints"] = binary.add(o.skin.given->joints);
                    skin["given_weights"] = binary.add(o.skin.given->weights);
                }
                object["skin"] = std::move(skin);
            }
        }
        // Shape keys; a live update sends them unmoved (with the shape they are for) and the window
        // moves them with their weights. Keys the reader has already are referred to by number.
        if (o.shapes && !o.shapes->keys.empty() && (!live || (o.shapes_fit() && stored == o.unskinned_mesh()))) {
            json values = json::array();
            for (std::size_t k = 0; k < o.shapes->keys.size(); ++k) values.push_back(k < o.shape_values.size() ? o.shape_values[k] : 0.0f);
            json shapes = {{"vertices", o.shapes->vertices}, {"values", std::move(values)}};
            const auto [id, known] = live ? live->use(o.shapes) : std::pair<std::uint64_t, bool>{0, false};
            if (live) shapes["id"] = id;
            if (!known) {
                json keys = json::array();
                for (const ShapeKey& key : o.shapes->keys) {
                    json kj = {{"name", key.name}, {"offsets", binary.add(key.offsets)}};
                    if (!key.normal_offsets.empty()) kj["normal_offsets"] = binary.add(key.normal_offsets);
                    keys.push_back(std::move(kj));
                }
                shapes["keys"] = std::move(keys);
            }
            object["shapes"] = std::move(shapes);
        }
        objects.push_back(std::move(object));
    }

    const Environment& e = scene.environment();
    json document = {
        {"format", live ? "shapeword-live" : "shapeword-scene"},
        {"generator", generator},
        {"time", scene.time()},
        {"environment",
         {{"background", vec3_json(e.background)},
          {"sun_direction", vec3_json(e.sun_direction)},
          {"sun_color", vec3_json(e.sun_color)},
          {"sun_strength", e.sun_strength},
          {"ambient", e.ambient},
          {"shadows", e.shadows},
          {"sky", to_string(e.sky)},
          {"sky_rotation", e.sky_rotation},
          {"show_sky", e.show_sky},
          {"fog", e.fog},
          {"fog_color", vec3_json(e.fog_color)},
          {"exposure", e.exposure},
          {"view_transform", to_string(e.view_transform)}}},
        {"meshes", meshes},
        {"images", images},
        {"objects", objects},
    };
    if (const Object* camera = scene.active_camera()) document["active_camera"] = object_index.at(camera->id);
    if (e.fog_height > 0.0f) document["environment"]["fog_height"] = e.fog_height;
    if (e.fog_anisotropy != 0.0f) document["environment"]["fog_anisotropy"] = e.fog_anisotropy;
    if (e.bloom != 0.0f) document["environment"]["bloom"] = e.bloom;
    if (!scene.clips().empty()) {
        json clips = json::array();
        for (const Clip& clip : scene.clips()) {
            json tracks = json::array();
            for (const auto& [id, track] : clip.tracks) {
                const auto it = object_index.find(id);
                if (it == object_index.end() || !track) continue;  // an object since deleted
                json tj = {{"object", it->second}, {"location", keys_json(track->location)},
                           {"rotation", keys_json(track->rotation)}, {"scale", keys_json(track->scale)}};
                if (!track->shapes.empty()) tj["shapes"] = shape_channels_json(track->shapes);
                tracks.push_back(std::move(tj));
            }
            clips.push_back({{"name", clip.name}, {"length", clip.length}, {"tracks", std::move(tracks)}});
        }
        document["clips"] = std::move(clips);
    }
    if (e.sky_image && !e.sky_image->encoded.empty()) {
        json sky = {{"source", e.sky_image->source}};
        const auto [id, known] = live ? live->use(e.sky_image) : std::pair<std::uint64_t, bool>{0, false};
        if (live) sky["id"] = id;
        if (!known) sky["file"] = binary.add(e.sky_image->encoded);
        document["environment"]["sky_image"] = std::move(sky);
    }
    if (!recipes.empty()) document["recipes"] = std::move(recipes);
    if (scene.rules() && !live) {
        if (json rules = json::parse(*scene.rules(), nullptr, false); rules.is_object()) document["rules"] = std::move(rules);
    }
    if (live) {
        live->sent = std::move(live->used);
        live->used.clear();
    }

    if (folder != nullptr) {
        for (auto& [key, value] : document.items()) {
            if (key != "recipes" && key != "rules") blocks_to_assets(value, binary, folder->assets);
        }
        numbers_to_names(document);
        folder->description = document.dump(1, ' ', false, json::error_handler_t::replace) + "\n";
        return {};
    }
    const std::string text = document.dump(-1, ' ', false, json::error_handler_t::replace);
    std::vector<std::uint8_t> out(kMagic, kMagic + 4);
    put_u32(out, kSceneFormatVersion);
    put_u64(out, text.size());
    out.insert(out.end(), text.begin(), text.end());
    put_u64(out, binary.bytes().size());
    out.insert(out.end(), binary.bytes().begin(), binary.bytes().end());
    return out;
}

namespace {

LoadedScene read_scene(const std::vector<std::uint8_t>& file, LiveSceneReader::State* live) {
    const auto u32_at = [&file](std::size_t at) {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(file[at + i]) << (8 * i);
        return v;
    };
    const auto u64_at = [&file](std::size_t at) {
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(file[at + i]) << (8 * i);
        return v;
    };
    if (file.size() > kMaxSceneFileBytes) bad("it is larger than 1 GB");
    if (file.size() < 16 || std::memcmp(file.data(), kMagic, 4) != 0) {
        throw std::invalid_argument("not a Shapeword scene file (.shapeword)");
    }
    const std::uint32_t version = u32_at(4);
    if (version > kSceneFormatVersion) {
        throw std::invalid_argument("this scene file was saved by a newer Shapeword (format " + std::to_string(version) +
                                    "); update Shapeword to open it");
    }
    if (version == 0) bad("unknown format version 0");
    const std::uint64_t json_length = u64_at(8);
    if (json_length > file.size() - 16) bad("the description is cut off");
    const std::size_t binary_header = 16 + static_cast<std::size_t>(json_length);
    if (file.size() - binary_header < 8) bad("the data part is missing");
    const std::uint64_t binary_length = u64_at(binary_header);
    if (binary_length != file.size() - binary_header - 8) bad("the data part has the wrong length");
    const BinaryReader binary(file.data() + binary_header + 8, static_cast<std::size_t>(binary_length));

    json document;
    try {
        document = json::parse(file.begin() + 16, file.begin() + static_cast<std::ptrdiff_t>(binary_header));
    } catch (const json::exception&) {
        bad("the description is not valid JSON");
    }
    if (!document.is_object() || document.value("format", std::string()) != (live ? "shapeword-live" : "shapeword-scene")) {
        bad("wrong format name");
    }
    // Live updates: what this one refers to, which is all the reader keeps afterwards.
    LiveSceneReader::State next;
    // The number of a mesh, image or sky picture in a live update, and the copy the reader already
    // has under it (null when the update brings it).
    const auto live_id = [&](const json& entry, const auto& have, const auto& now, const char* what) {
        const json& id = field(entry, "id");
        if (!id.is_number_unsigned()) bad(std::string("a ") + what + " has no number");
        const std::uint64_t n = id.get<std::uint64_t>();
        if (now.count(n)) bad(std::string("two ") + what + "s have the same number");
        const auto it = have.find(n);
        return std::pair{n, it == have.end() ? nullptr : it->second};
    };

    LoadedScene result;
    Scene& scene = result.scene;

    // Meshes.
    std::vector<std::shared_ptr<const Mesh>> meshes;
    const json& mesh_list = field(document, "meshes");
    if (!mesh_list.is_array()) bad("'meshes' must be a list");
    for (const json& m : mesh_list) {
        if (live) {
            const auto [id, known] = live_id(m, live->meshes, next.meshes, "mesh");
            if (!m.contains("positions")) {
                if (!known) bad("a mesh refers to one it does not have");
                next.meshes.emplace(id, known);
                meshes.push_back(known);
                continue;
            }
            next.meshes.emplace(id, nullptr);  // filled in below
        }
        auto mesh = std::make_shared<Mesh>();
        mesh->positions = binary.read<glm::vec3>(field(m, "positions"), "mesh positions");
        mesh->normals = binary.read<glm::vec3>(field(m, "normals"), "mesh normals");
        mesh->indices = binary.read<std::uint32_t>(field(m, "indices"), "mesh indices");
        if (m.contains("uvs")) mesh->uvs = binary.read<glm::vec2>(m.at("uvs"), "mesh uvs");
        if (m.contains("uvs2")) mesh->uvs2 = binary.read<glm::vec2>(m.at("uvs2"), "mesh second uvs");
        for (const glm::vec3& p : mesh->positions) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) bad("a mesh has an invalid position");
        }
        if (const std::string problem = mesh->validate(); !problem.empty()) bad("a mesh is broken: " + problem);
        if (live) next.meshes[field(m, "id").get<std::uint64_t>()] = mesh;
        meshes.push_back(std::move(mesh));
    }

    // Images: decoded with the same checks as image files.
    std::vector<std::shared_ptr<const Image>> images;
    const json& image_list = field(document, "images");
    if (!image_list.is_array()) bad("'images' must be a list");
    for (const json& i : image_list) {
        const std::string source = string_field(i, "source");
        std::uint64_t id = 0;
        if (live) {
            const auto [n, known] = live_id(i, live->images, next.images, "image");
            id = n;
            if (!i.contains("file")) {
                if (!known) bad("an image refers to one it does not have");
                next.images.emplace(id, known);
                images.push_back(known);
                continue;
            }
        }
        try {
            images.push_back(decode_image(binary.read<std::uint8_t>(field(i, "file"), "image"), source));
        } catch (const std::invalid_argument& e) {
            images.push_back(nullptr);
            result.warnings.push_back("image '" + source + "' was left out: " + e.what());
        }
        if (live) next.images.emplace(id, images.back());
    }

    // What it was described with (added later: optional). Read by apply_scene, which takes nothing in it for granted.
    if (document.contains("rules")) {
        if (!document.at("rules").is_object()) bad("'rules' must be an object");
        scene.set_rules(document.at("rules").dump(-1, ' ', false, json::error_handler_t::replace));
    }

    // Recipes (added later: optional). They are only read here; set_recipe checks the tool and arguments.
    std::vector<std::shared_ptr<const Recipe>> recipes;
    if (document.contains("recipes")) {
        const json& list = document.at("recipes");
        if (!list.is_array() || list.size() > kMaxObjects) bad("'recipes' must be a list");
        for (const json& j : list) {
            Recipe recipe;
            recipe.tool = string_field(j, "tool");
            if (!field(j, "arguments").is_object()) bad("a recipe's 'arguments' must be an object");
            recipe.arguments = j.at("arguments").dump();
            recipe.origin = vec3_field(j, "origin");
            const json& edits = field(j, "edits");
            if (!edits.is_array() || edits.size() > kMaxFaceEdits) bad("a recipe's 'edits' must be a list");
            for (const json& e : edits) {
                if (!field(e, "arguments").is_object()) bad("a face edit's 'arguments' must be an object");
                recipe.edits.push_back({e.at("arguments").dump(), matrix_field(field(e, "placement"), "a face edit's placement"),
                                        static_cast<std::size_t>(integer_field(e, "faces", 0, 2'000'000'000))});
            }
            recipes.push_back(std::make_shared<const Recipe>(std::move(recipe)));
        }
    }

    // Objects.
    const json& object_list = field(document, "objects");
    if (!object_list.is_array()) bad("'objects' must be a list");
    if (object_list.size() > kMaxObjects) bad("it has too many objects");
    constexpr ObjectType kObjectTypes[] = {ObjectType::Mesh, ObjectType::Light, ObjectType::Camera, ObjectType::Bone};
    constexpr LightType kLightTypes[] = {LightType::Point, LightType::Spot, LightType::Area};
    constexpr Pattern kPatterns[] = {Pattern::None,   Pattern::Checker, Pattern::Stripes, Pattern::Bricks,
                                     Pattern::Wood,   Pattern::Marble,  Pattern::Noise,   Pattern::Tiles,   Pattern::Timber, Pattern::Grass};
    constexpr ImageMapping kMappings[] = {ImageMapping::Tile, ImageMapping::Fit, ImageMapping::UV};
    constexpr ModifierType kModifierTypes[] = {ModifierType::Array, ModifierType::Mirror, ModifierType::Bevel,
                                               ModifierType::Boolean, ModifierType::Subdivision, ModifierType::Bend,
                                               ModifierType::Twist,   ModifierType::Taper,       ModifierType::Displace,
                                               ModifierType::Solidify, ModifierType::UvProject, ModifierType::Conform,
                                               ModifierType::Weld,     ModifierType::Decimate,  ModifierType::Remesh};
    constexpr BooleanMode kBooleanModes[] = {BooleanMode::Union, BooleanMode::Difference, BooleanMode::Intersect};

    std::vector<ObjectId> ids;
    std::vector<std::size_t> parent_indices;  // SIZE_MAX for none
    std::vector<std::vector<std::size_t>> tool_indices;  // per object, per modifier; SIZE_MAX for none
    std::vector<std::vector<std::vector<std::size_t>>> other_indices;  // per object and relation: what else it frames
    struct ScatterIndices {
        std::shared_ptr<Scatter> scatter;
        std::vector<std::size_t> sources, avoid;
        std::size_t over = 0, from = SIZE_MAX;
    };
    std::vector<ScatterIndices> scatter_indices;
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> relation_indices;  // per object and relation: its targets
    std::vector<std::size_t> focus_indices;              // per object: what a camera focuses on; SIZE_MAX for none
    std::vector<std::size_t> track_indices;              // per object: what it keeps facing; SIZE_MAX for none
    std::vector<std::pair<std::size_t, std::size_t>> ik_indices;  // per object: what it reaches for, and its pole
    std::vector<std::vector<std::size_t>> skin_indices;  // per object: the bones it bends with
    for (const json& j : object_list) {
        Object o;
        o.name = string_field(j, "name");
        if (o.name.empty()) bad("an object has no name");
        o.kind = string_field(j, "kind");
        o.type = enum_field(j, "type", kObjectTypes);
        o.visible = bool_field(j, "visible");
        if (j.contains("collection")) o.collection = string_field(j, "collection");  // added later: optional
        if (j.contains("on_click")) o.on_click = string_field(j, "on_click");
        o.transform.translation = vec3_field(j, "location");
        o.transform.rotation = vec3_field(j, "rotation");
        o.transform.scale = vec3_field(j, "scale");
        if (j.contains("mesh")) o.mesh = meshes[index_field(j.at("mesh"), meshes.size(), "mesh")];
        // A mesh object without a mesh is an empty that groups others (a scatter group).
        if (j.contains("recipe")) {
            o.recipe = recipes[index_field(j.at("recipe"), recipes.size(), "recipe")];
            o.recipe_mesh = o.mesh;
        }
        if (j.contains("import")) {  // added later: optional
            const json& from = j.at("import");
            ImportSource source;
            source.file = string_field(from, "file");
            source.part = string_field(from, "part");
            source.center = vec3_field(from, "center");
            source.scale = number_field(from, "scale", 1e-9f, 1e9f);
            source.color = vec3_field(from, "color");
            source.painted = bool_field(from, "painted");
            o.source = std::make_shared<const ImportSource>(std::move(source));
            o.recipe_mesh = o.mesh;
        }
        // Relations (added later: optional). Their targets are known once all objects are there.
        std::vector<std::pair<std::size_t, std::size_t>> relation_targets;
        std::vector<std::vector<std::size_t>> relation_others;
        if (j.contains("relations")) {
            const json& list = j.at("relations");
            if (!list.is_array() || list.size() > kMaxRelations) bad("an object's 'relations' must be a list of at most 16");
            for (const json& rj : list) {
                Relation r;
                const std::string kind = string_field(rj, "kind");
                const auto it = std::find(std::begin(kRelationKinds), std::end(kRelationKinds), kind);
                if (it == std::end(kRelationKinds)) bad("unknown relation '" + kind + "'");
                r.kind = static_cast<Relation::Kind>(it - std::begin(kRelationKinds));
                const auto read_turn = [&] {
                    const json& turn = field(rj, "turn");
                    if (!turn.is_array() || turn.size() != 4) bad("a relation's 'turn' must be 4 numbers");
                    glm::vec4 q(0.0f);
                    for (int c = 0; c < 4; ++c) q[c] = number(turn[static_cast<std::size_t>(c)], "a relation's 'turn'", -1.01f, 1.01f);
                    if (std::abs(glm::length(q) - 1.0f) > 1e-2f) bad("a relation's 'turn' must be a rotation");
                    q = glm::normalize(q);
                    r.turn = glm::quat(q.w, q.x, q.y, q.z);
                };
                if (rj.contains("rooted") && bool_field(rj, "rooted")) {
                    if (r.kind != Relation::Kind::On || !rj.contains("target")) bad("only an object on another can be rooted");
                    r.rooted = true;
                    r.tilt = rj.contains("turn");
                    if (r.tilt) read_turn();
                    o.relations.push_back(r);
                    relation_targets.emplace_back(index_field(rj.at("target"), object_list.size(), "relation's target"), SIZE_MAX);
                    relation_others.emplace_back();
                    continue;
                }
                r.at = static_cast<Relation::At>(static_cast<int>(index_field(field(rj, "at"), 3, "relation's place")));
                r.spot = vec3_field(rj, "spot");
                if (glm::any(glm::lessThan(r.spot, glm::vec3(0.0f))) || glm::any(glm::greaterThan(r.spot, glm::vec3(1.0f)))) bad("a relation's 'spot' must be within 0 to 1");
                r.axis = static_cast<std::uint8_t>(index_field(field(rj, "axis"), 3, "relation's axis"));
                r.positive = bool_field(rj, "positive");
                r.centered = bool_field(rj, "centered");
                r.axes = static_cast<std::uint8_t>(index_field(field(rj, "axes"), 8, "relation's axes"));
                r.side = static_cast<std::int8_t>(number_field(rj, "side", -1.0f, 1.0f));
                r.t = number_field(rj, "t", 0.0f, 1.0f);
                r.gap = number_field(rj, "gap", -1000.0f, 1000.0f);
                r.tilt = bool_field(rj, "tilt");
                read_turn();
                std::vector<std::size_t> others;
                if (r.kind == Relation::Kind::Frames) {
                    const json& list_json = field(rj, "others");
                    if (!list_json.is_array() || list_json.size() > 1000) bad("what a camera frames must be a list of at most 1000");
                    for (const json& other : list_json) others.push_back(index_field(other, object_list.size(), "framed object"));
                    r.view = vec3_field(rj, "view");
                    if (std::abs(r.view.x) > 360.0f || std::abs(r.view.y) > 89.0f || !(r.view.z >= 0.0f && r.view.z <= 0.45f)) bad("a camera's view of what it frames is out of range");
                    if (o.type != ObjectType::Camera) bad("only a camera frames objects");
                }
                if (r.kind == Relation::Kind::Settle) {
                    r.start = vec3_field(rj, "start");
                    r.start_turn = r.turn;
                    r.fallen = true;
                    r.turn = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
                }
                relation_others.push_back(std::move(others));
                const std::size_t target = rj.contains("target") ? index_field(rj.at("target"), object_list.size(), "relation's target") : SIZE_MAX;
                const std::size_t second = rj.contains("second") ? index_field(rj.at("second"), object_list.size(), "relation's target") : SIZE_MAX;
                if (target == SIZE_MAX && r.kind != Relation::Kind::On && r.kind != Relation::Kind::Settle) bad("a relation has no target");
                if ((second != SIZE_MAX) != (r.kind == Relation::Kind::Between)) bad("only 'between' relates to two objects");
                if (r.at == Relation::At::Edge && r.axis > 1) bad("a relation's edge must be along x or y");
                o.relations.push_back(r);
                relation_targets.emplace_back(target, second);
            }
            o.nudge = vec3_field(j, "nudge");
        }
        relation_indices.push_back(std::move(relation_targets));
        other_indices.push_back(std::move(relation_others));
        ScatterIndices scattered;
        if (j.contains("scatter")) {
            const json& sj = j.at("scatter");
            if (!sj.is_object()) bad("a scatter must be an object");
            auto scatter = std::make_shared<Scatter>();
            const json& arguments = field(sj, "arguments");
            if (!arguments.is_object()) bad("a scatter's arguments must be an object");
            scatter->arguments = arguments.dump(-1, ' ', false, json::error_handler_t::replace);
            for (const auto& [key, out] : {std::pair{"sources", &scattered.sources}, std::pair{"avoid", &scattered.avoid}}) {
                const json& list = field(sj, key);
                if (!list.is_array() || list.size() > object_list.size()) bad("a scatter's objects must be a list");
                for (const json& of : list) out->push_back(index_field(of, object_list.size(), "scattered object"));
            }
            if (scattered.sources.empty() || scattered.sources.size() > 32) bad("a scatter needs 1 to 32 sources");
            scattered.over = index_field(field(sj, "over"), object_list.size(), "scattered surface");
            scatter->placed = index_field(field(sj, "placed"), object_list.size() + 1, "number of scattered copies");
            scattered.scatter = std::move(scatter);
        }
        if (j.contains("scattered_from")) scattered.from = index_field(j.at("scattered_from"), object_list.size(), "scattered object");
        scatter_indices.push_back(std::move(scattered));
        if (j.contains("recipe_part")) {
            o.recipe_part = string_field(j, "recipe_part");
            if (bool_field(j, "recipe_part_holds")) o.recipe_mesh = o.mesh;
        }

        const json& m = field(j, "material");
        o.material.base_color = vec3_field(m, "base_color");
        o.material.roughness = number_field(m, "roughness", 0.0f, 1.0f);
        o.material.metallic = number_field(m, "metallic", 0.0f, 1.0f);
        o.material.pattern = enum_field(m, "pattern", kPatterns);
        o.material.pattern_color = vec3_field(m, "pattern_color");
        o.material.pattern_scale = number_field(m, "pattern_scale", 1e-6f, 1e6f);
        o.material.image_mapping = enum_field(m, "image_mapping", kMappings);
        o.material.image_scale = number_field(m, "image_scale", 1e-6f, 1e6f);
        // Added after the first files were written: optional.
        if (m.contains("image_wrap")) {
            constexpr ImageWrap kWraps[] = {ImageWrap::Repeat, ImageWrap::Clamp, ImageWrap::Mirror};
            o.material.image_wrap = enum_field(m, "image_wrap", kWraps);
        }
        if (m.contains("emission")) o.material.emission = vec3_field(m, "emission");
        if (m.contains("emission_strength")) o.material.emission_strength = number_field(m, "emission_strength", 0.0f, 1000.0f);
        if (m.contains("transmission")) o.material.transmission = number_field(m, "transmission", 0.0f, 1.0f);
        if (m.contains("ior")) o.material.ior = number_field(m, "ior", 1.0f, 3.0f);
        if (m.contains("flat_shading")) {
            if (!m.at("flat_shading").is_boolean()) bad("'flat_shading' must be true or false");
            o.material.flat_shading = m.at("flat_shading").get<bool>();
        }
        if (m.contains("smooth_angle")) o.material.smooth_angle = number_field(m, "smooth_angle", 0.0f, 180.0f);
        if (m.contains("bump")) o.material.bump = number_field(m, "bump", 0.0f, 0.1f);
        if (m.contains("subsurface")) o.material.subsurface = number_field(m, "subsurface", 0.0f, 1.0f);
        if (m.contains("subsurface_radius")) o.material.subsurface_radius = number_field(m, "subsurface_radius", 0.0001f, 10.0f);
        if (m.contains("volume_density")) o.material.volume_density = number_field(m, "volume_density", 0.0f, 1000.0f);
        if (m.contains("volume_anisotropy")) o.material.volume_anisotropy = number_field(m, "volume_anisotropy", -0.95f, 0.95f);
        if (m.contains("volume_noise")) o.material.volume_noise = number_field(m, "volume_noise", 0.0f, 1.0f);
        if (m.contains("volume_noise_size")) o.material.volume_noise_size = number_field(m, "volume_noise_size", 0.01f, 1000.0f);
        if (m.contains("image")) o.material.image = images[index_field(m.at("image"), images.size(), "image")];
        if (m.contains("image_tint")) {
            o.material.image_tint = vec3_field(m, "image_tint");
            for (int c = 0; c < 3; ++c) {
                if (!(o.material.image_tint[c] >= 0.0f && o.material.image_tint[c] <= 1.0f)) bad("'image_tint' must be between 0 and 1");
            }
        }
        const auto map_field = [&](const char* key, std::shared_ptr<const Image>& out) {
            if (m.contains(key)) out = images[index_field(m.at(key), images.size(), key)];
        };
        map_field("normal_map", o.material.normal_map);
        map_field("roughness_map", o.material.roughness_map);
        map_field("metallic_map", o.material.metallic_map);
        map_field("occlusion_map", o.material.occlusion_map);
        map_field("emission_map", o.material.emission_map);
        if (m.contains("normal_strength")) o.material.normal_strength = number_field(m, "normal_strength", 0.0f, 10.0f);
        if (m.contains("occlusion_strength")) o.material.occlusion_strength = number_field(m, "occlusion_strength", 0.0f, 1.0f);
        if (m.contains("second_uv_maps")) o.material.second_uv_maps = static_cast<std::uint8_t>(integer_field(m, "second_uv_maps", 0, 63));
        if (m.contains("alpha_mode")) {
            const json& mode = m.at("alpha_mode");
            if (mode == "mask") {
                o.material.alpha_mode = AlphaMode::Mask;
            } else if (mode == "blend") {
                o.material.alpha_mode = AlphaMode::Blend;
            } else if (mode != "opaque") {
                bad("'alpha_mode' must be opaque, mask or blend");
            }
        }
        if (m.contains("alpha_cutoff")) o.material.alpha_cutoff = number_field(m, "alpha_cutoff", 0.0f, 1.0f);
        if (m.contains("opacity")) o.material.opacity = number_field(m, "opacity", 0.0f, 1.0f);
        if (m.contains("graph")) {
            // Compiled anew (and so checked): the material's own numbers are read above.
            if (!m.at("graph").is_object()) bad("'graph' must be an object");
            try {
                o.material.graph = ops::compile_material_graph(m.at("graph").dump());
            } catch (const std::invalid_argument& e) {
                bad(std::string("graph: ") + e.what());
            }
        }

        std::size_t focus = SIZE_MAX;  // what a camera focuses on
        if (o.type == ObjectType::Light) {
            const json& l = field(j, "light");
            o.light.type = enum_field(l, "type", kLightTypes);
            o.light.color = vec3_field(l, "color");
            o.light.power = number_field(l, "power", 0.0f, 1e7f);
            o.light.spot_size = number_field(l, "spot_size", 1.0f, 180.0f);
            o.light.spot_blend = number_field(l, "spot_blend", 0.0f, 1.0f);
            if (l.contains("size_x")) o.light.size_x = number_field(l, "size_x", 0.001f, 1000.0f);  // added later: optional
            if (l.contains("size_y")) o.light.size_y = number_field(l, "size_y", 0.001f, 1000.0f);
        } else if (o.type == ObjectType::Bone) {
            o.bone.tail = vec3_field(field(j, "bone"), "tail");
            if (!(glm::length(o.bone.tail) > 1e-6f)) bad("a bone has no length");
        } else if (o.type == ObjectType::Camera) {
            const json& c = field(j, "camera");
            o.camera.lens = number_field(c, "lens", 1.0f, 5000.0f);
            o.camera.clip_start = number_field(c, "clip_start", 0.0001f, 1e6f);
            o.camera.clip_end = number_field(c, "clip_end", 0.001f, 1e7f);
            if (o.camera.clip_start >= o.camera.clip_end) bad("a camera's clip_start is not below clip_end");
            // Added after the first files were written: optional.
            if (c.contains("fstop")) o.camera.fstop = number_field(c, "fstop", 0.0f, 128.0f);
            if (c.contains("focus_distance")) o.camera.focus_distance = number_field(c, "focus_distance", 0.0f, 1e7f);
            focus = c.contains("focus_object") ? index_field(c.at("focus_object"), object_list.size(), "focus object") : SIZE_MAX;
        }
        focus_indices.push_back(focus);

        const json& modifier_list = field(j, "modifiers");
        if (!modifier_list.is_array() || modifier_list.size() > kMaxModifiers) bad("'modifiers' must be a short list");
        std::vector<std::size_t> tools;
        for (const json& mj : modifier_list) {
            Modifier mod;
            mod.name = string_field(mj, "name");
            mod.type = enum_field(mj, "type", kModifierTypes);
            mod.enabled = bool_field(mj, "enabled");
            std::size_t tool = SIZE_MAX;
            switch (mod.type) {
                case ModifierType::Array:
                    mod.count = integer_field(mj, "count", 2, 1000);
                    mod.offset = vec3_field(mj, "offset");
                    // Files before 1.26 have none of these.
                    if (mj.contains("angle")) mod.radial_angle = number_field(mj, "angle", -3600.0f, 3600.0f);
                    if (mj.contains("axis")) mod.radial_axis = integer_field(mj, "axis", 0, 2);
                    if (mj.contains("center")) mod.center = vec3_field(mj, "center");
                    if (mj.contains("merge")) mod.array_merge = bool_field(mj, "merge");
                    break;
                case ModifierType::Mirror: {
                    const json& axes = field(mj, "axes");
                    if (!axes.is_array() || axes.size() != 3) bad("mirror 'axes' must be three true/false values");
                    for (std::size_t a = 0; a < 3; ++a) {
                        if (!axes[a].is_boolean()) bad("mirror 'axes' must be three true/false values");
                        mod.axes[a] = axes[a].get<bool>();
                    }
                    mod.center = vec3_field(mj, "center");
                    if (mj.contains("merge")) mod.mirror_merge = bool_field(mj, "merge");
                    if (mj.contains("bisect")) mod.bisect = bool_field(mj, "bisect");
                    break;
                }
                case ModifierType::Bevel:
                    mod.width = number_field(mj, "width", 1e-6f, 1e6f);
                    mod.segments = integer_field(mj, "segments", 1, 32);
                    mod.angle = number_field(mj, "angle", 1.0f, 179.0f);
                    if (mj.contains("profile")) mod.profile = number_field(mj, "profile", 0.0f, 1.0f);
                    if (mj.contains("along")) mod.bevel_along = integer_field(mj, "along", 0, 2);
                    if (mj.contains("within")) {
                        const json& box = mj.at("within");
                        if (!box.is_array() || box.size() != 2 || !box[0].is_array() || box[0].size() != 3 || !box[1].is_array() || box[1].size() != 3) {
                            bad("a bevel's 'within' must be two corners");
                        }
                        for (int k = 0; k < 3; ++k) {
                            if (!box[0][k].is_number() || !box[1][k].is_number()) bad("a bevel's 'within' must be numbers");
                            mod.within_low[k] = box[0][k].get<float>();
                            mod.within_high[k] = box[1][k].get<float>();
                            if (!std::isfinite(mod.within_low[k]) || !std::isfinite(mod.within_high[k])) bad("a bevel's 'within' must be finite");
                        }
                        mod.bevel_within = true;
                    }
                    break;
                case ModifierType::Subdivision:
                    mod.levels = integer_field(mj, "levels", 1, 5);
                    if (mj.contains("simple")) mod.simple = bool_field(mj, "simple");  // files before 1.26 have none
                    if (mj.contains("crease")) mod.crease = number_field(mj, "crease", 0.0f, 1.0f);
                    if (mj.contains("crease_angle")) mod.crease_angle = number_field(mj, "crease_angle", 1.0f, 179.0f);
                    break;
                case ModifierType::Bend:
                case ModifierType::Twist:
                case ModifierType::Taper:
                    mod.deform_axis = integer_field(mj, "axis", 0, 2);
                    mod.deform_angle = number_field(mj, "angle", -3600.0f, 3600.0f);
                    mod.bend_toward = integer_field(mj, "toward", 0, 2);
                    mod.taper = number_field(mj, "factor", 0.0f, 100.0f);
                    if (mod.type == ModifierType::Bend && mod.bend_toward == mod.deform_axis) bad("a bend modifier bends toward its own axis");
                    break;
                case ModifierType::Displace:
                    mod.strength = number_field(mj, "strength", -1e4f, 1e4f);
                    mod.noise_size = number_field(mj, "size", 1e-6f, 1e6f);
                    mod.seed = integer_field(mj, "seed", 0, 1000000000);
                    if (mj.contains("axis")) mod.displace_axis = integer_field(mj, "axis", -1, 2);
                    if (mj.contains("midlevel")) mod.midlevel = number_field(mj, "midlevel", 0.0f, 1.0f);
                    break;
                case ModifierType::Solidify:
                    mod.thickness = number_field(mj, "thickness", 1e-6f, 1e6f);
                    break;
                case ModifierType::Weld:
                    mod.merge_distance = number_field(mj, "distance", 0.0f, 1e6f);
                    break;
                case ModifierType::Decimate:
                    mod.ratio = number_field(mj, "ratio", 1e-4f, 1.0f);
                    break;
                case ModifierType::Remesh:
                    mod.voxel_size = number_field(mj, "voxel_size", 1e-6f, 1e6f);
                    break;
                case ModifierType::UvProject:
                    mod.uv_projection = integer_field(mj, "projection", 0, 5);
                    mod.deform_axis = integer_field(mj, "axis", 0, 2);
                    mod.uv_tile = number_field(mj, "tile_size", 0.0f, 1e6f);
                    if (mj.contains("uv_set")) mod.uv_set = integer_field(mj, "uv_set", 1, 2);
                    if (mj.contains("seam_angle")) mod.uv_seam_angle = number_field(mj, "seam_angle", 0.0f, 180.0f);
                    if (mj.contains("seams")) {
                        const json& paths = mj.at("seams");
                        if (!paths.is_array() || paths.size() > 64) bad("a uv_project modifier has too many seams");
                        std::size_t points = 0;
                        for (const json& path : paths) {
                            if (!path.is_array() || path.size() > 1000) bad("a uv_project seam is not a list of points");
                            points += path.size();
                            if (points > 1000) bad("a uv_project modifier has too many seam points");
                            mod.uv_seams.emplace_back();
                            for (const json& point : path) mod.uv_seams.back().push_back(vec3_value(point));
                        }
                    }
                    break;
                case ModifierType::Conform:
                    mod.direction = vec3_field(mj, "direction");
                    if (!(glm::length(mod.direction) > 1e-6f)) bad("a conform modifier has no direction");
                    mod.gap = number_field(mj, "gap", -1e4f, 1e4f);
                    [[fallthrough]];
                case ModifierType::Boolean:
                    mod.operation = enum_field(mj, "operation", kBooleanModes);
                    if (!field(mj, "tool").is_null()) tool = index_field(mj.at("tool"), object_list.size(), "boolean tool");
                    break;
            }
            o.modifiers.push_back(std::move(mod));
            tools.push_back(tool);
        }

        const json& a = field(j, "animation");
        o.animation.location = read_keys(field(a, "location"), "location");
        o.animation.rotation = read_keys(field(a, "rotation"), "rotation");
        o.animation.scale = read_keys(field(a, "scale"), "scale");
        // Paths, tracking and facing were added later: optional.
        if (a.contains("path")) {
            const json& p = a.at("path");
            const json& points = field(p, "points");
            if (!points.is_array() || points.size() < 2 || points.size() > kMaxPathPoints) bad("a path must have 2 to 10000 points");
            PathMotion& path = o.animation.path;
            for (const json& point : points) {
                if (!point.is_array() || point.size() != 3) bad("a path point must be [x, y, z]");
                path.points.emplace_back(number(point[0], "path point"), number(point[1], "path point"), number(point[2], "path point"));
            }
            path.smooth = bool_field(p, "smooth");
            path.closed = bool_field(p, "closed");
            path.start = number_field(p, "start", 0.0f, 3600.0f);
            path.end = number_field(p, "end", 0.0f, 3600.0f);
            if (!(path.end > path.start)) bad("a path ends before it starts");
            path.ease = bool_field(p, "ease");
            path.orient = bool_field(p, "orient");
            if (p.contains("bank")) path.bank = number_field(p, "bank", -80.0f, 80.0f);  // added later: optional
            if (p.contains("follow_up")) path.follow_up = bool_field(p, "follow_up");
        }
        if (a.contains("ik")) {  // added later: optional
            const json& r = a.at("ik");
            const float chain = number_field(r, "chain", 1.0f, 10.0f);
            if (chain != std::floor(chain)) bad("an ik chain must be a whole number of bones");
            o.animation.ik.chain = static_cast<int>(chain);
            o.animation.ik.influence = number_field(r, "influence", 0.0f, 1.0f);
            if (r.contains("keep_rotation")) o.animation.ik.keep_rotation = bool_field(r, "keep_rotation");  // added later: optional
            if (r.contains("bend")) {
                const json& b = r.at("bend");
                if (!b.is_array() || b.size() != 3) bad("an ik bend must be [x, y, z]");
                o.animation.ik.bend = {number(b[0], "ik bend"), number(b[1], "ik bend"), number(b[2], "ik bend")};
                o.animation.ik.bend_set = true;
            }
            ik_indices.push_back({index_field(field(r, "target"), object_list.size(), "ik target"),
                                  r.contains("pole") ? index_field(r.at("pole"), object_list.size(), "ik pole") : SIZE_MAX});
        } else {
            ik_indices.push_back({SIZE_MAX, SIZE_MAX});
        }
        track_indices.push_back(a.contains("track") ? index_field(a.at("track"), object_list.size(), "tracked object") : SIZE_MAX);
        if (a.contains("shapes")) o.animation.shapes = read_shape_channels(a.at("shapes"));  // added later: optional
        if (a.contains("plays")) {  // clips, added later: optional
            const json& plays = a.at("plays");
            if (!plays.is_array() || plays.size() > kMaxPlays) bad("an object's clip plays must be a list of at most 10000");
            for (const json& pj : plays) {
                ClipPlay play;
                play.clip = string_field(pj, "clip");
                play.start = number_field(pj, "start", 0.0f, 3600.0f);
                play.speed = number_field(pj, "speed", 0.001f, 1000.0f);
                play.repeat = number_field(pj, "repeat", 0.001f, 100000.0f);
                play.blend = number_field(pj, "blend", 0.0f, 3600.0f);
                o.animation.plays.push_back(std::move(play));
            }
        }
        if (a.contains("facing")) {
            constexpr Facing kFacings[] = {Facing::PosX, Facing::NegX, Facing::PosY, Facing::NegY, Facing::PosZ, Facing::NegZ};
            o.animation.facing = enum_field(a, "facing", kFacings);
            o.animation.facing_set = true;
        }

        std::vector<std::size_t> skin_bones;
        if (j.contains("skin")) {
            if (o.type != ObjectType::Mesh) bad("only meshes can have a skin");
            const json& sk = j.at("skin");
            const json& bones = field(sk, "bones");
            const json& bind = field(sk, "bind_bones");
            if (!bones.is_array() || !bind.is_array() || bones.size() != bind.size() || bones.empty() || bones.size() > 1000) {
                bad("a skin must list 1 to 1000 bones with their bind matrices");
            }
            for (std::size_t b = 0; b < bones.size(); ++b) {
                skin_bones.push_back(index_field(bones[b], object_list.size(), "skin bone"));
                o.skin.bind_bones.push_back(matrix_field(bind[b], "bind matrix"));
            }
            o.skin.bind_mesh = matrix_field(field(sk, "bind_mesh"), "bind matrix");
            if (sk.contains("preserve_volume")) {  // added later: optional
                if (!sk.at("preserve_volume").is_boolean()) bad("a skin's preserve_volume must be true or false");
                o.skin.preserve_volume = sk.at("preserve_volume").get<bool>();
            }
            if (sk.contains("smooth")) {
                if (!sk.at("smooth").is_number_integer() || sk.at("smooth").get<int>() < 0 || sk.at("smooth").get<int>() > 20) {
                    bad("a skin's smooth must be 0 to 20 rounds");
                }
                o.skin.smooth = sk.at("smooth").get<int>();
            }
            for (const bool given : {false, true}) {
                const char* joints_key = given ? "given_joints" : "joints";
                const char* weights_key = given ? "given_weights" : "weights";
                if (!sk.contains(joints_key) || !sk.contains(weights_key) || !o.mesh) continue;
                SkinWeights w;
                w.joints = binary.read<std::array<std::uint16_t, 4>>(sk.at(joints_key), "skin joints");
                w.weights = binary.read<glm::vec4>(sk.at(weights_key), "skin weights");
                bool fine = w.joints.size() == o.mesh->positions.size() && w.weights.size() == w.joints.size();
                for (std::size_t v = 0; fine && v < w.joints.size(); ++v) {
                    for (int k = 0; k < 4; ++k) {
                        fine = fine && w.joints[v][static_cast<std::size_t>(k)] < bones.size() && std::isfinite(w.weights[v][k]);
                    }
                }
                if (!fine) {
                    if (given) bad("a skin's weights do not match its mesh");
                    continue;  // a live update's weights are made again
                }
                w.base = o.mesh;
                (given ? o.skin.given : o.skin.weights) = std::make_shared<const SkinWeights>(std::move(w));
            }
        }
        skin_indices.push_back(std::move(skin_bones));

        if (j.contains("shapes")) {  // added later: optional
            if (o.type != ObjectType::Mesh) bad("only meshes can have shape keys");
            const json& sj = j.at("shapes");
            std::shared_ptr<const ShapeKeys> shapes;
            std::uint64_t id = 0;
            if (live) {
                const auto [n, known] = live_id(sj, live->shapes, next.shapes, "shape key set");
                id = n;
                if (!sj.contains("keys")) {
                    if (!known) bad("shape keys refer to ones the reader does not have");
                    shapes = known;
                }
            }
            if (!shapes) {
                auto made = std::make_shared<ShapeKeys>();
                const json& vertices = field(sj, "vertices");
                if (!vertices.is_number_unsigned() || vertices.get<std::uint64_t>() > 100'000'000) bad("shape keys must say how many vertices they are for");
                made->vertices = static_cast<std::size_t>(vertices.get<std::uint64_t>());
                const json& keys = field(sj, "keys");
                if (!keys.is_array() || keys.empty() || keys.size() > kMaxShapeKeys) bad("an object must have 1 to 1000 shape keys");
                for (const json& kj : keys) {
                    ShapeKey key;
                    key.name = string_field(kj, "name");
                    if (key.name.empty() || key.name.size() > 200 || made->index_of(key.name) < made->keys.size()) {
                        bad("shape keys must have different names of 1 to 200 characters");
                    }
                    key.offsets = binary.read<glm::vec3>(field(kj, "offsets"), "shape key offsets");
                    if (kj.contains("normal_offsets")) key.normal_offsets = binary.read<glm::vec3>(kj.at("normal_offsets"), "shape key normals");
                    if (key.offsets.size() != made->vertices || (!key.normal_offsets.empty() && key.normal_offsets.size() != made->vertices)) {
                        bad("a shape key does not have one offset per vertex");
                    }
                    for (const std::vector<glm::vec3>* list : {&key.offsets, &key.normal_offsets}) {
                        for (const glm::vec3& v : *list) {
                            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || std::abs(v.x) > 1e7f ||
                                std::abs(v.y) > 1e7f || std::abs(v.z) > 1e7f) {
                                bad("a shape key has an invalid offset");
                            }
                        }
                    }
                    made->keys.push_back(std::move(key));
                }
                shapes = std::move(made);
            }
            if (live) next.shapes[id] = shapes;
            const json& values = field(sj, "values");
            if (!values.is_array() || values.size() != shapes->keys.size()) bad("shape keys need one weight each");
            for (const json& v : values) o.shape_values.push_back(number(v, "shape key weight", -10.0f, 10.0f));
            o.shapes = std::move(shapes);
        }

        parent_indices.push_back(j.contains("parent") ? index_field(j.at("parent"), object_list.size(), "parent") : SIZE_MAX);
        ids.push_back(scene.add(std::move(o)));
        tool_indices.push_back(std::move(tools));
    }
    // Parents and boolean tools refer to objects by their place in the file; ids are new.
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (parent_indices[i] == SIZE_MAX) continue;
        try {
            scene.set_parent(ids[i], ids[parent_indices[i]], false);
        } catch (const std::invalid_argument&) {
            bad("its objects' parents form a loop");
        }
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        Object& o = *scene.find(ids[i]);
        for (std::size_t k = 0; k < o.modifiers.size(); ++k) {
            const std::size_t tool = tool_indices[i][k];
            o.modifiers[k].tool = tool == SIZE_MAX || tool == i ? 0 : ids[tool];
        }
        for (std::size_t k = 0; k < o.relations.size(); ++k) {
            const auto [target, second] = relation_indices[i][k];
            if (target != SIZE_MAX) o.relations[k].target = ids[target];
            if (second != SIZE_MAX) o.relations[k].second = ids[second];
            for (const std::size_t other : other_indices[i][k]) o.relations[k].others.push_back(ids[other]);
        }
        if (const ScatterIndices& s = scatter_indices[i]; s.scatter) {
            for (const std::size_t source : s.sources) s.scatter->sources.push_back(ids[source]);
            for (const std::size_t avoid : s.avoid) s.scatter->avoid.push_back(ids[avoid]);
            s.scatter->over = ids[s.over];
            o.scatter = s.scatter;
        }
        if (scatter_indices[i].from != SIZE_MAX) o.scattered_from = ids[scatter_indices[i].from];
        if (focus_indices[i] != SIZE_MAX && focus_indices[i] != i) o.camera.focus_object = ids[focus_indices[i]];
        if (track_indices[i] != SIZE_MAX && track_indices[i] != i) o.animation.track = ids[track_indices[i]];
        if (const auto [target, pole] = ik_indices[i]; target != SIZE_MAX && target != i && o.type == ObjectType::Bone) {
            o.animation.ik.target = ids[target];
            if (pole != SIZE_MAX && pole != i) o.animation.ik.pole = ids[pole];
        }
        for (const std::size_t bone : skin_indices[i]) o.skin.bones.push_back(ids[bone]);
    }
    std::vector<ObjectId> loop;
    dependency_order(scene, loop);
    if (!loop.empty()) bad("its objects' relations form a loop");
    if (document.contains("clips")) {
        const json& clips = document.at("clips");
        if (!clips.is_array() || clips.size() > kMaxClips) bad("'clips' must be a list of at most 10000");
        for (const json& cj : clips) {
            Clip clip;
            clip.name = string_field(cj, "name");
            if (clip.name.empty() || scene.find_clip(clip.name) != nullptr) bad("clips must have different, non-empty names");
            clip.length = number_field(cj, "length", 0.0f, 3600.0f);
            const json& tracks = field(cj, "tracks");
            if (!tracks.is_array()) bad("a clip's tracks must be a list");
            for (const json& tj : tracks) {
                auto track = std::make_shared<ClipTrack>();
                track->location = read_keys(field(tj, "location"), "location");
                track->rotation = read_keys(field(tj, "rotation"), "rotation");
                track->scale = read_keys(field(tj, "scale"), "scale");
                if (tj.contains("shapes")) track->shapes = read_shape_channels(tj.at("shapes"));
                clip.tracks[ids[index_field(field(tj, "object"), ids.size(), "clip object")]] = std::move(track);
            }
            scene.add_clip(std::move(clip));
        }
    }
    for (Object& o : scene.objects_for_update()) {
        if (!o.on_click.empty() && scene.find_clip(o.on_click) == nullptr) bad("a click plays the clip '" + o.on_click + "', which the file does not have");
        for (ClipPlay& play : o.animation.plays) {
            const Clip* clip = scene.find_clip(play.clip);
            if (clip == nullptr) bad("an object plays the clip '" + play.clip + "', which the file does not have");
            const auto it = clip->tracks.find(o.id);
            if (it == clip->tracks.end()) bad("an object plays the clip '" + play.clip + "', which does not move it");
            play.track = it->second;
            play.length = clip->length;
        }
        std::stable_sort(o.animation.plays.begin(), o.animation.plays.end(), [](const ClipPlay& a, const ClipPlay& b) { return a.start < b.start; });
    }

    const json& e = field(document, "environment");
    Environment& environment = scene.environment();
    environment.background = vec3_field(e, "background");
    environment.sun_direction = vec3_field(e, "sun_direction");
    if (!(std::abs(environment.sun_direction.x) + std::abs(environment.sun_direction.y) + std::abs(environment.sun_direction.z) > 1e-6f)) {
        bad("'sun_direction' must not be [0, 0, 0]");
    }
    environment.sun_color = vec3_field(e, "sun_color");
    environment.sun_strength = number_field(e, "sun_strength", 0.0f, 100.0f);
    environment.ambient = number_field(e, "ambient", 0.0f, 10.0f);
    environment.shadows = bool_field(e, "shadows");
    // The sky settings were added after the first files were written: optional.
    if (e.contains("sky")) {
        constexpr SkyMode kSkyModes[] = {SkyMode::Studio, SkyMode::Sky, SkyMode::Image, SkyMode::Dusk};
        environment.sky = enum_field(e, "sky", kSkyModes);
    }
    if (e.contains("sky_rotation")) environment.sky_rotation = number_field(e, "sky_rotation", -360.0f, 360.0f);
    if (e.contains("show_sky")) environment.show_sky = bool_field(e, "show_sky");
    if (e.contains("fog")) environment.fog = number_field(e, "fog", 0.0f, 10.0f);
    if (e.contains("fog_color")) environment.fog_color = vec3_field(e, "fog_color");
    if (e.contains("fog_height")) environment.fog_height = number_field(e, "fog_height", 0.0f, 10000.0f);
    if (e.contains("fog_anisotropy")) environment.fog_anisotropy = number_field(e, "fog_anisotropy", -0.95f, 0.95f);
    if (e.contains("bloom")) environment.bloom = number_field(e, "bloom", 0.0f, 1.0f);
    if (e.contains("exposure")) environment.exposure = number_field(e, "exposure", -10.0f, 10.0f);
    if (e.contains("view_transform")) {
        constexpr ViewTransform kViews[] = {ViewTransform::Standard, ViewTransform::AgX};
        environment.view_transform = enum_field(e, "view_transform", kViews);
    }
    if (e.contains("sky_image")) {
        const json& i = e.at("sky_image");
        const std::string source = string_field(i, "source");
        std::uint64_t id = 0;
        bool have = false;
        if (live) {
            const auto [n, known] = live_id(i, live->skies, next.skies, "sky picture");
            id = n;
            if (!i.contains("file")) {
                if (!known) bad("the sky picture refers to one it does not have");
                environment.sky_image = known;
                have = true;
            }
        }
        if (!have) {
            try {
                environment.sky_image = decode_sky_image(binary.read<std::uint8_t>(field(i, "file"), "sky image"), source);
            } catch (const std::invalid_argument& error) {
                result.warnings.push_back("sky picture '" + source + "' was left out: " + error.what());
            }
        }
        if (live) next.skies.emplace(id, environment.sky_image);
    }
    if (environment.sky == SkyMode::Image && !environment.sky_image) environment.sky = SkyMode::Studio;
    scene.set_time(number_field(document, "time", 0.0f, 3600.0f));
    if (document.contains("active_camera")) {
        const ObjectId camera = ids[index_field(document.at("active_camera"), ids.size(), "active camera")];
        if (scene.find(camera)->type != ObjectType::Camera) bad("the active camera is not a camera");
        scene.set_active_camera(camera);
    }
    if (live) *live = std::move(next);
    return result;
}

}  // namespace

std::vector<std::uint8_t> save_scene(const Scene& scene, const std::string& generator) {
    return write_scene(scene, generator, nullptr);
}

SceneFolder save_scene_folder(const Scene& scene, const std::string& generator) {
    SceneFolder folder;
    write_scene(scene, generator, nullptr, &folder);
    return folder;
}

LoadedScene load_scene_folder(const std::string& description, const std::function<std::vector<std::uint8_t>(const std::string&)>& asset) {
    // Put together as the one file it would be, which is then read with all the checks of one.
    if (description.size() > kMaxSceneFileBytes) bad("it is larger than 1 GB");
    json document;
    try {
        document = json::parse(description);
    } catch (const json::exception&) {
        throw std::invalid_argument("scene.json is not valid JSON; after a merge, look for conflict markers in it");
    }
    if (!document.is_object()) bad("wrong format name");
    names_to_numbers(document);
    std::vector<std::uint8_t> binary;
    std::map<std::string, std::size_t> offsets;
    const std::function<void(json&)> gather = [&](json& value) {
        if (value.is_object() && value.size() == 2 && value.contains("asset") && value.contains("count")) {
            if (!value["asset"].is_string()) bad("an asset has no name");
            const std::string name = value["asset"].get<std::string>();
            std::size_t offset = 0;
            if (!name.empty()) {
                if (name.size() != 32 || name.find_first_not_of("0123456789abcdef") != std::string::npos) bad("an asset has a wrong name");
                auto it = offsets.find(name);
                if (it == offsets.end()) {
                    const std::vector<std::uint8_t> bytes = asset(name);
                    if (bytes.size() > kMaxSceneFileBytes || binary.size() + bytes.size() > kMaxSceneFileBytes) bad("it is larger than 1 GB");
                    while (binary.size() % 4 != 0) binary.push_back(0);
                    it = offsets.emplace(name, binary.size()).first;
                    binary.insert(binary.end(), bytes.begin(), bytes.end());
                }
                offset = it->second;
            }
            const json count = value["count"];
            value = {{"offset", offset}, {"count", count}};
            return;
        }
        if (value.is_structured()) {
            for (json& inner : value) gather(inner);
        }
    };
    for (auto& [key, value] : document.items()) {
        if (key != "recipes" && key != "rules") gather(value);
    }
    const std::string text = document.dump(-1, ' ', false, json::error_handler_t::replace);
    std::vector<std::uint8_t> file(kMagic, kMagic + 4);
    put_u32(file, kSceneFormatVersion);
    put_u64(file, text.size());
    file.insert(file.end(), text.begin(), text.end());
    put_u64(file, binary.size());
    file.insert(file.end(), binary.begin(), binary.end());
    return load_scene(file);
}

LoadedScene load_scene(const std::vector<std::uint8_t>& file) {
    try {
        return read_scene(file, nullptr);
    } catch (const json::exception& e) {
        // A field of the wrong JSON type somewhere the checks above did not look.
        bad(std::string("a value has the wrong type (") + e.what() + ")");
    }
}

LiveSceneWriter::LiveSceneWriter() : state_(std::make_unique<State>()) {}
LiveSceneWriter::~LiveSceneWriter() = default;

std::vector<std::uint8_t> LiveSceneWriter::write(const Scene& scene) {
    return write_scene(scene, "live", state_.get());
}

LiveSceneReader::LiveSceneReader() : state_(std::make_unique<State>()) {}
LiveSceneReader::~LiveSceneReader() = default;

LoadedScene LiveSceneReader::read(const std::vector<std::uint8_t>& update) {
    try {
        return read_scene(update, state_.get());
    } catch (const json::exception& e) {
        bad(std::string("a value has the wrong type (") + e.what() + ")");
    }
}

}  // namespace shapeword::io
