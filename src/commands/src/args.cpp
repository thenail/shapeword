#include "args.hpp"

#include "shapeword/ops/material_graph.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <memory>
#include <stdexcept>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>

#include "shapeword/core/path.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument(message);
}

std::string quoted(const char* key) {
    return std::string("'") + key + "'";
}

double round4(float v) {
    return std::round(static_cast<double>(v) * 10000.0) / 10000.0;
}

float read_number(const json& value, const std::string& what) {
    if (!value.is_number()) {
        fail(what + " must be a number");
    }
    const double v = value.get<double>();
    if (!std::isfinite(v) || std::abs(v) > 1e30) {
        fail(what + " must be a finite number (at most 1e30)");
    }
    return static_cast<float>(v);
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

std::string check_arguments(const json& schema, const json& args, const json& quiet) {
    // Looked at in place: a schema is large, and apply_scene checks the arguments of thousands of steps.
    static const json none = json::object();
    const auto given = schema.find("properties"), needed = schema.find("required");
    const json& properties = given != schema.end() ? *given : none;
    for (const auto& [key, value] : args.items()) {
        if (!properties.contains(key) && !(quiet.is_object() && quiet.contains(key))) {
            std::string allowed;
            for (const auto& [name, unused] : properties.items()) {
                allowed += (allowed.empty() ? "" : ", ") + name;
            }
            return "unknown argument '" + key + "'" +
                   (allowed.empty() ? std::string(" (this command takes no arguments)") : " (expected one of: " + allowed + ")");
        }
    }
    for (const json& required : needed != schema.end() ? *needed : none) {
        const std::string key = required.get<std::string>();
        if (!args.contains(key)) {
            return "missing required argument '" + key + "'";
        }
    }
    return {};
}

std::optional<float> optional_number(const json& args, const char* key) {
    if (!args.contains(key)) {
        return std::nullopt;
    }
    return read_number(args.at(key), quoted(key));
}

std::optional<int> optional_integer(const json& args, const char* key) {
    if (!args.contains(key)) {
        return std::nullopt;
    }
    const json& value = args.at(key);
    if (!value.is_number_integer()) {
        fail(quoted(key) + " must be a whole number");
    }
    const auto v = value.get<long long>();
    if (v < -1000000 || v > 1000000) {
        fail(quoted(key) + " is out of range");
    }
    return static_cast<int>(v);
}

std::optional<std::string> optional_string(const json& args, const char* key) {
    if (!args.contains(key)) {
        return std::nullopt;
    }
    if (!args.at(key).is_string()) {
        fail(quoted(key) + " must be a string");
    }
    return args.at(key).get<std::string>();
}

std::string required_string(const json& args, const char* key) {
    auto value = optional_string(args, key);
    if (!value || value->empty()) {
        fail(quoted(key) + " must be a non-empty string");
    }
    return *value;
}

std::optional<glm::vec3> optional_vec3(const json& args, const char* key) {
    if (!args.contains(key)) {
        return std::nullopt;
    }
    const json& value = args.at(key);
    if (!value.is_array() || value.size() != 3) {
        fail(quoted(key) + " must be an array of 3 numbers, e.g. [0, 0, 1]");
    }
    return glm::vec3(read_number(value[0], quoted(key) + "[0]"), read_number(value[1], quoted(key) + "[1]"),
                     read_number(value[2], quoted(key) + "[2]"));
}

std::optional<glm::vec3> optional_color(const json& args, const char* key) {
    if (!args.contains(key)) {
        return std::nullopt;
    }
    const json& value = args.at(key);
    glm::vec3 srgb(0.0f);
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        const std::string hex = (!text.empty() && text[0] == '#') ? text.substr(1) : text;
        if (hex.size() != 6) {
            fail(quoted(key) + " must be a hex color like \"#ff8800\"");
        }
        for (int i = 0; i < 3; ++i) {
            const int hi = hex_digit(hex[static_cast<std::size_t>(2 * i)]);
            const int lo = hex_digit(hex[static_cast<std::size_t>(2 * i + 1)]);
            if (hi < 0 || lo < 0) {
                fail(quoted(key) + " must be a hex color like \"#ff8800\"");
            }
            srgb[i] = static_cast<float>(hi * 16 + lo) / 255.0f;
        }
    } else if (value.is_array() && value.size() == 3) {
        for (int i = 0; i < 3; ++i) {
            srgb[i] = read_number(value[static_cast<std::size_t>(i)], quoted(key));
            if (srgb[i] < 0.0f || srgb[i] > 1.0f) {
                fail(quoted(key) + " components must be between 0 and 1");
            }
        }
    } else {
        fail(quoted(key) + " must be a hex color like \"#ff8800\" or an array [r, g, b] with values 0..1");
    }
    return glm::vec3(srgb_to_linear(srgb.r), srgb_to_linear(srgb.g), srgb_to_linear(srgb.b));
}

std::vector<std::string> required_names(const json& args, const char* key) {
    if (!args.contains(key)) {
        fail("missing required argument " + quoted(key));
    }
    const json& value = args.at(key);
    if (!value.is_array() || value.empty()) {
        fail(quoted(key) + " must be a non-empty array of object names");
    }
    std::vector<std::string> names;
    for (const json& name : value) {
        if (!name.is_string()) {
            fail(quoted(key) + " must contain only strings");
        }
        names.push_back(name.get<std::string>());
    }
    return names;
}

std::vector<glm::vec2> required_points(const json& args, const char* key, std::size_t min_count) {
    if (!args.contains(key)) {
        fail("missing required argument " + quoted(key));
    }
    const json& value = args.at(key);
    if (!value.is_array() || value.size() < min_count) {
        fail(quoted(key) + " must be an array of at least " + std::to_string(min_count) + " [a, b] pairs");
    }
    std::vector<glm::vec2> points;
    points.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        const json& p = value[i];
        const std::string what = quoted(key) + "[" + std::to_string(i) + "]";
        if (!p.is_array() || p.size() != 2) {
            fail(what + " must be a pair of numbers such as [1, 0.5]");
        }
        points.emplace_back(read_number(p[0], what), read_number(p[1], what));
    }
    return points;
}

std::vector<glm::vec3> required_points3(const json& args, const char* key, std::size_t min_count) {
    if (!args.contains(key)) {
        fail("missing required argument " + quoted(key));
    }
    const json& value = args.at(key);
    if (!value.is_array() || value.size() < min_count) {
        fail(quoted(key) + " must be an array of at least " + std::to_string(min_count) + " [x, y, z] points");
    }
    std::vector<glm::vec3> points;
    points.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        const json& p = value[i];
        const std::string what = quoted(key) + "[" + std::to_string(i) + "]";
        if (!p.is_array() || p.size() != 3) {
            fail(what + " must be three numbers such as [0, 0, 1]");
        }
        points.emplace_back(read_number(p[0], what), read_number(p[1], what), read_number(p[2], what));
    }
    return points;
}

namespace {

std::filesystem::path file_directory;

// Loads a picture, sharing it between objects: one file applied to many objects is decoded once.
std::shared_ptr<const Image> load_image(const std::string& text) {
    std::filesystem::path path(std::u8string(text.begin(), text.end()));
    if (path.is_relative()) path = file_directory / path;
    path = path.lexically_normal();
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) fail("cannot read image '" + text + "': " + error.message());
    if (size > io::kMaxImageFileBytes) fail("image '" + text + "' is larger than 64 MB");
    const auto stamp = std::filesystem::last_write_time(path, error);  // ticks: __int128 in libc++
    const std::u8string key8 = path.u8string() + u8"|" +
                               std::u8string(reinterpret_cast<const char8_t*>(std::to_string(size).c_str())) + u8"|" +
                               std::u8string(reinterpret_cast<const char8_t*>(std::to_string(static_cast<long long>(stamp.time_since_epoch().count())).c_str()));
    const std::string key(key8.begin(), key8.end());
    static std::map<std::string, std::weak_ptr<const Image>> cache;
    if (auto it = cache.find(key); it != cache.end()) {
        if (std::shared_ptr<const Image> image = it->second.lock()) return image;
    }
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    if (!in) fail("cannot read image '" + text + "'");
    std::shared_ptr<const Image> image = io::decode_image(std::move(bytes), text);
    for (auto it = cache.begin(); it != cache.end();) it = it->second.expired() ? cache.erase(it) : std::next(it);
    cache[key] = image;
    return image;
}

}  // namespace

std::shared_ptr<const SkyImage> load_sky_image(const std::string& text) {
    if (text.empty()) fail("'image' must not be empty");
    std::filesystem::path path(std::u8string(text.begin(), text.end()));
    if (path.is_relative()) path = file_directory / path;
    path = path.lexically_normal();
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) fail("cannot read panorama '" + text + "': " + error.message());
    if (size > io::kMaxSkyFileBytes) fail("panorama '" + text + "' is larger than 256 MB");
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    if (!in) fail("cannot read panorama '" + text + "'");
    return io::decode_sky_image(std::move(bytes), text);
}

void set_file_directory(const std::filesystem::path& directory) {
    file_directory = directory;
}

namespace {

// Ready-made looks for 'material': every setting of a common real surface, so roughness, patterns
// and relief come out right without tuning. Colors are sRGB hex.
struct MaterialPreset {
    const char* name;
    const char* color;
    float roughness;
    float metallic = 0.0f;
    Pattern pattern = Pattern::None;
    const char* pattern_color = nullptr;
    float pattern_scale = 0.5f;
    float bump = 0.0f;
    float transmission = 0.0f;
    float ior = 1.45f;
    float subsurface = 0.0f;
    float subsurface_radius = 0.05f;
};

constexpr float kLayerDepth = 0.00003f;  // meters between a printed layer's middle and the groove to the next

const MaterialPreset kMaterialPresets[] = {
    // Ground and stone
    {"grass", "#6a9544", 0.95f, 0.0f, Pattern::Grass, "#35561f", 3.0f, 0.012f},
    {"soil", "#5a4632", 1.0f, 0.0f, Pattern::Noise, "#3e2f22", 0.5f, 0.004f},
    {"sand", "#d8c49a", 0.95f, 0.0f, Pattern::Noise, "#c4ad80", 0.3f, 0.002f},
    {"snow", "#f2f4f6", 0.7f, 0.0f, Pattern::Noise, "#e9edf0", 3.0f, 0.006f},
    {"stone", "#8c8780", 0.85f, 0.0f, Pattern::Noise, "#6a6660", 0.6f, 0.004f},
    {"concrete", "#9a9890", 0.9f, 0.0f, Pattern::Noise, "#86847c", 0.4f, 0.001f},
    {"asphalt", "#3a3a3c", 0.9f, 0.0f, Pattern::Noise, "#2a2a2c", 0.1f, 0.001f},
    {"brick", "#a0503a", 0.85f, 0.0f, Pattern::Bricks, "#c8c0b0", 0.5f, 0.005f},
    {"marble", "#f0eeea", 0.2f, 0.0f, Pattern::Marble, "#8a8a8a", 0.8f},
    {"plaster", "#e8e2d8", 0.9f, 0.0f, Pattern::Noise, "#e4ded3", 1.5f, 0.0012f},  // smooth by hand: hardly any color, and no repeat to see
    {"tiles", "#f0f0ea", 0.2f, 0.0f, Pattern::Tiles, "#a8a49c", 0.3f, 0.002f},
    // Wood
    {"oak", "#a87b4f", 0.55f, 0.0f, Pattern::Timber, "#6e4a2a", 0.6f, 0.0008f},
    {"walnut", "#6b4a32", 0.5f, 0.0f, Pattern::Timber, "#3e2a1a", 0.6f, 0.0008f},
    {"pine", "#d6b88a", 0.6f, 0.0f, Pattern::Timber, "#a8875c", 0.6f, 0.0008f},
    // Cloth, plastics and soft things
    {"fabric", "#6e7f8c", 0.95f, 0.0f, Pattern::Noise, "#5a6873", 0.05f, 0.0006f},
    {"leather", "#6b3a22", 0.45f, 0.0f, Pattern::Noise, "#52301c", 0.05f, 0.0008f},
    {"rubber", "#2a2a2a", 0.9f},
    {"plastic", "#e0e0e0", 0.3f},
    {"ceramic", "#f4f2ee", 0.15f},
    {"paper", "#f4f1ea", 0.9f},
    {"wax", "#f2e8d0", 0.4f, 0.0f, Pattern::None, nullptr, 0.5f, 0.0f, 0.0f, 1.45f, 0.8f, 0.02f},
    // Metals
    {"brushed_steel", "#b8b8b8", 0.35f, 1.0f},
    {"chrome", "#e0e0e0", 0.06f, 1.0f},
    {"aluminum", "#d0d2d4", 0.3f, 1.0f},
    {"gold", "#f0c060", 0.2f, 1.0f},
    {"brass", "#d8b060", 0.3f, 1.0f},
    {"copper", "#e09070", 0.25f, 1.0f},
    {"iron", "#5a5856", 0.6f, 1.0f},
    // Glass and liquids
    {"glass", "#ffffff", 0.02f, 0.0f, Pattern::None, nullptr, 0.5f, 0.0f, 1.0f, 1.5f},
    {"frosted_glass", "#ffffff", 0.35f, 0.0f, Pattern::None, nullptr, 0.5f, 0.0f, 1.0f, 1.5f},
    {"water", "#e8f4f8", 0.02f, 0.0f, Pattern::None, nullptr, 0.5f, 0.0f, 1.0f, 1.33f},
    // 3D printed plastics, with their layers
    {"pla", "#e4e2dc", 0.45f, 0.0f, Pattern::None, nullptr, 0.5f, kLayerDepth},
    {"matte_pla", "#dcd8d0", 0.85f, 0.0f, Pattern::None, nullptr, 0.5f, kLayerDepth},
    {"silk_pla", "#d8b45c", 0.32f, 0.45f, Pattern::None, nullptr, 0.5f, kLayerDepth},
    {"petg", "#d8dde0", 0.22f, 0.0f, Pattern::None, nullptr, 0.5f, kLayerDepth},
    {"clear_petg", "#e6f0f2", 0.25f, 0.0f, Pattern::None, nullptr, 0.5f, kLayerDepth, 0.8f, 1.57f},
};

// What the prints' layers are: bands 0.2 mm apart up the object's own Z, the way it was printed, so they turn
// with it. The scale makes the relief be read in steps finer than a layer.
constexpr const char* kLayerGraph =
    R"({"coordinates": "object", "scale": 0.02, "nodes": {"layers": {"type": "wave", "axis": "z", "scale": 5000}}, "output": {"bump": "layers"}})";

glm::vec3 hex_to_linear(const char* hex) {
    const unsigned long v = std::strtoul(hex + 1, nullptr, 16);
    return {srgb_to_linear(static_cast<float>((v >> 16) & 0xffu) / 255.0f),
            srgb_to_linear(static_cast<float>((v >> 8) & 0xffu) / 255.0f),
            srgb_to_linear(static_cast<float>(v & 0xffu) / 255.0f)};
}

// Replaces the whole look with a preset's, keeping only flat shading (which is about the shape).
void apply_preset(Material& material, const std::string& name) {
    for (const MaterialPreset& p : kMaterialPresets) {
        if (name != p.name) continue;
        Material m;
        if (p.bump == kLayerDepth) ops::apply_material_graph(m, kLayerGraph);
        m.flat_shading = material.flat_shading;
        m.smooth_angle = material.smooth_angle;
        m.base_color = hex_to_linear(p.color);
        m.roughness = p.roughness;
        m.metallic = p.metallic;
        m.pattern = p.pattern;
        if (p.pattern_color) m.pattern_color = hex_to_linear(p.pattern_color);
        m.pattern_scale = p.pattern_scale;
        m.bump = p.bump;
        m.transmission = p.transmission;
        m.ior = p.ior;
        m.subsurface = p.subsurface;
        m.subsurface_radius = p.subsurface_radius;
        material = m;
        return;
    }
    std::string names;
    for (const MaterialPreset& p : kMaterialPresets) names += (names.empty() ? "" : ", ") + std::string(p.name);
    fail("'material' must be one of " + names);
}

}  // namespace

const char* pattern_word(Pattern pattern) {
    return pattern == Pattern::Timber ? "wood" : pattern == Pattern::Wood ? "planks" : to_string(pattern);
}

Material preset_material(const std::string& name) {
    Material m;
    apply_preset(m, name);
    return m;
}

json material_graph_json(const Material& m) {
    if (!m.graph) return json::parse(ops::material_to_graph(m));
    json graph = json::parse(m.graph->source);
    json& output = graph["output"];
    const MaterialGraph& g = *m.graph;
    // The material's own numbers as they are now (set_material may have changed them since).
    for (const char* key : {"bump_depth", "emission_strength", "transmission", "ior", "subsurface", "subsurface_radius", "alpha_cutoff"}) {
        output.erase(key);
    }
    if (g.base_color < 0) output["base_color"] = color_to_hex(m.base_color);
    if (g.roughness < 0) output["roughness"] = round4(m.roughness);
    if (g.metallic < 0) output["metallic"] = round4(m.metallic);
    if (g.height >= 0) output["bump_depth"] = std::round(static_cast<double>(m.bump) * 1e7) / 1e7;  // a printed layer's is 0.03 mm
    if (g.emission < 0) {
        if (m.emits()) {
            output["emission"] = color_to_hex(m.emission);
        } else {
            output.erase("emission");
        }
    }
    if (m.emits() || g.emission >= 0) output["emission_strength"] = round4(m.emission_strength);
    if (g.alpha < 0) {
        if (m.opacity != 1.0f) {
            output["alpha"] = round4(m.opacity);
        } else {
            output.erase("alpha");
        }
    }
    if (m.transmission > 0.0f) {
        output["transmission"] = round4(m.transmission);
        output["ior"] = round4(m.ior);
    }
    if (m.subsurface > 0.0f) {
        output["subsurface"] = round4(m.subsurface);
        output["subsurface_radius"] = round4(m.subsurface_radius);
    }
    if (m.alpha_mode != AlphaMode::Opaque) {
        graph["alpha_mode"] = m.alpha_mode == AlphaMode::Mask ? "mask" : "blend";
        output["alpha_cutoff"] = round4(m.alpha_cutoff);
    } else {
        graph.erase("alpha_mode");
    }
    return graph;
}

std::string material_preset_names_json() {
    json names = json::array();
    for (const MaterialPreset& p : kMaterialPresets) names.push_back(p.name);
    return names.dump();
}

namespace {

// set_material's fields, property name -> schema.
const json& material_properties() {
    static const json properties = json::parse(std::string("{") + kMaterialProperties + "}");
    return properties;
}

// 'material' given as an object of set_material's fields: the same arguments laid out flat, its
// 'preset' as 'material'.
json flatten_material(const json& args) {
    const json& fields = args.at("material");
    json flat = args;
    flat.erase("material");
    for (const auto& [key, value] : fields.items()) {
        const std::string name = key == "preset" ? "material" : key;
        if (name == "material" ? !value.is_string() : !material_properties().contains(name)) {
            fail(key == "preset" ? std::string("'material' 'preset' must be a preset name")
                                 : "unknown material field '" + key + "' (set_material lists them; a preset goes in 'preset')");
        }
        if (flat.contains(name)) fail("'" + name + "' is given both inside 'material' and beside it: give it once");
        flat[name] = value;
    }
    return flat;
}

}  // namespace

const json& material_quiet_properties() {
    static const json quiet = [] {
        json q = material_properties();
        const json shown = json::parse(std::string("{") + kCreationMaterialProperties + "}");
        for (const auto& [key, unused] : shown.items()) q.erase(key);
        return q;
    }();
    return quiet;
}

bool apply_material_args(Material& material, const json& args) {
    if (args.contains("material") && args.at("material").is_object()) {
        return apply_material_args(material, flatten_material(args));
    }
    bool changed = false;
    if (args.contains("material") && args.contains("graph")) {
        fail("give either 'material' or 'graph', not both (get_material with 'material' gives a preset as a graph to start from)");
    }
    if (auto preset = optional_string(args, "material")) {
        apply_preset(material, *preset);
        changed = true;
    }
    if (args.contains("graph")) {
        const json& graph = args.at("graph");
        if (!graph.is_object()) fail("'graph' must be an object with 'nodes' and 'output'");
        try {
            ops::apply_material_graph(material, graph.dump());
        } catch (const std::invalid_argument& e) {
            fail(std::string("graph: ") + e.what());
        }
        changed = true;
    }
    if (material.graph) {
        // A picture or a pattern takes the graph's place; numbers the graph works out cannot be set
        // beside it.
        const bool replaced = (args.contains("image") && optional_string(args, "image") != "none" && optional_string(args, "image") != "") ||
                              (args.contains("pattern") && optional_string(args, "pattern") != "none");
        if (replaced) {
            material.graph.reset();
        } else {
            const MaterialGraph& g = *material.graph;
            const std::pair<const char*, int> driven[] = {{"color", g.base_color}, {"roughness", g.roughness}, {"metallic", g.metallic}};
            for (const auto& [key, reg] : driven) {
                if (reg >= 0 && args.contains(key)) {
                    fail(std::string("this material's ") + (std::string_view(key) == "color" ? "color" : key) +
                         " comes from its node graph: change the graph (get_material gives it) or give a new one");
                }
            }
            for (const char* key : {"pattern_color", "pattern_scale"}) {
                if (args.contains(key) && !args.contains("pattern")) {
                    fail(std::string("'") + key + "' is for patterns: in a node graph set the pattern node's color2 or the graph's scale");
                }
            }
        }
    }
    if (auto image = optional_string(args, "image")) {
        if (args.contains("pattern") && optional_string(args, "pattern") != "none" && !image->empty() && *image != "none") {
            fail("give either 'image' or 'pattern', not both");
        }
        if (image->empty() || *image == "none") {
            material.image.reset();
        } else {
            material.image = load_image(*image);
            material.pattern = Pattern::None;
        }
        changed = true;
    }
    if (auto mapping = optional_string(args, "image_mapping")) {
        if (*mapping == "tile") {
            material.image_mapping = ImageMapping::Tile;
        } else if (*mapping == "fit") {
            material.image_mapping = ImageMapping::Fit;
        } else if (*mapping == "uv") {
            material.image_mapping = ImageMapping::UV;
        } else {
            fail("'image_mapping' must be tile, fit or uv");
        }
        changed = true;
    }
    if (auto wrap = optional_string(args, "image_wrap")) {
        if (*wrap == "repeat") {
            material.image_wrap = ImageWrap::Repeat;
        } else if (*wrap == "clamp") {
            material.image_wrap = ImageWrap::Clamp;
        } else if (*wrap == "mirror") {
            material.image_wrap = ImageWrap::Mirror;
        } else {
            fail("'image_wrap' must be repeat, clamp or mirror");
        }
        changed = true;
    }
    if (auto scale = optional_number(args, "image_scale")) {
        if (*scale < 0.001f || *scale > 1000.0f) fail("'image_scale' must be between 0.001 and 1000 meters");
        material.image_scale = *scale;
        changed = true;
    }
    if (auto color = optional_color(args, "color")) {
        // A preset in another color keeps its character: its second color shifts as the first does, so a
        // white wall does not get a grey pattern, nor white wood zebra stripes.
        if (args.contains("material") && !args.contains("pattern_color") && material.pattern != Pattern::None) {
            for (int c = 0; c < 3; ++c) {
                material.pattern_color[c] = std::clamp(material.pattern_color[c] * (*color)[c] / std::max(material.base_color[c], 1e-3f), 0.0f, 1.0f);
            }
        }
        material.base_color = *color;
        changed = true;
    }
    if (auto pattern = optional_string(args, "pattern")) {
        static const std::pair<const char*, Pattern> names[] = {
            {"none", Pattern::None},       {"checker", Pattern::Checker}, {"stripes", Pattern::Stripes},
            {"bricks", Pattern::Bricks},   {"wood", Pattern::Timber},     {"marble", Pattern::Marble},
            {"noise", Pattern::Noise},     {"tiles", Pattern::Tiles}, {"planks", Pattern::Wood}, {"grass", Pattern::Grass}};
        bool found = false;
        for (const auto& [name, value] : names) {
            if (*pattern == name) {
                material.pattern = value;
                found = true;
            }
        }
        if (!found) fail("'pattern' must be one of none, checker, stripes, bricks, tiles, wood, planks, marble, noise");
        if (material.pattern != Pattern::None && !args.contains("image")) material.image.reset();  // a pattern replaces a picture
        changed = true;
    }
    if (auto color = optional_color(args, "pattern_color")) {
        material.pattern_color = *color;
        changed = true;
    }
    if (auto scale = optional_number(args, "pattern_scale")) {
        if (*scale < 0.001f || *scale > 1000.0f) fail("'pattern_scale' must be between 0.001 and 1000 meters");
        material.pattern_scale = *scale;
        changed = true;
    }
    if (args.contains("emission")) {
        if (args.at("emission").is_string() && (args.at("emission") == "none" || args.at("emission") == "")) {
            material.emission = glm::vec3(0.0f);
        } else {
            material.emission = *optional_color(args, "emission");
        }
        changed = true;
    }
    if (auto strength = optional_number(args, "emission_strength")) {
        if (*strength < 0.0f || *strength > 1000.0f) fail("'emission_strength' must be between 0 and 1000");
        material.emission_strength = *strength;
        changed = true;
    }
    if (auto transmission = optional_number(args, "transmission")) {
        if (*transmission < 0.0f || *transmission > 1.0f) fail("'transmission' must be between 0 and 1");
        material.transmission = *transmission;
        changed = true;
    }
    if (auto ior = optional_number(args, "ior")) {
        if (*ior < 1.0f || *ior > 3.0f) fail("'ior' must be between 1 and 3");
        material.ior = *ior;
        changed = true;
    }
    if (args.contains("flat_shading")) {
        if (!args.at("flat_shading").is_boolean()) fail("'flat_shading' must be true or false");
        material.flat_shading = args.at("flat_shading").get<bool>();
        changed = true;
    }
    if (auto angle = optional_number(args, "smooth_angle")) {
        if (*angle < 0.0f || *angle > 180.0f) fail("'smooth_angle' must be between 0 and 180 degrees");
        material.smooth_angle = *angle;
        changed = true;
    }
    if (auto bump = optional_number(args, "bump")) {
        if (*bump < 0.0f || *bump > 0.1f) fail("'bump' must be between 0 and 0.1 meters");
        material.bump = *bump;
        changed = true;
    }
    if (auto subsurface = optional_number(args, "subsurface")) {
        if (*subsurface < 0.0f || *subsurface > 1.0f) fail("'subsurface' must be between 0 and 1");
        material.subsurface = *subsurface;
        changed = true;
    }
    if (auto radius = optional_number(args, "subsurface_radius")) {
        if (*radius < 0.0001f || *radius > 10.0f) fail("'subsurface_radius' must be between 0.0001 and 10 meters");
        material.subsurface_radius = *radius;
        changed = true;
    }
    if (auto density = optional_number(args, "volume_density")) {
        if (*density < 0.0f || *density > 1000.0f) fail("'volume_density' must be between 0 and 1000 per meter");
        material.volume_density = *density;
        changed = true;
    }
    if (auto g = optional_number(args, "volume_anisotropy")) {
        if (*g < -0.95f || *g > 0.95f) fail("'volume_anisotropy' must be between -0.95 and 0.95");
        material.volume_anisotropy = *g;
        changed = true;
    }
    if (auto noise = optional_number(args, "volume_noise")) {
        if (*noise < 0.0f || *noise > 1.0f) fail("'volume_noise' must be between 0 and 1");
        material.volume_noise = *noise;
        changed = true;
    }
    if (auto size = optional_number(args, "volume_noise_size")) {
        if (*size < 0.01f || *size > 1000.0f) fail("'volume_noise_size' must be between 0.01 and 1000 meters");
        material.volume_noise_size = *size;
        changed = true;
    }
    for (const char* key : {"roughness", "metallic"}) {
        if (auto v = optional_number(args, key)) {
            if (*v < 0.0f || *v > 1.0f) {
                fail(quoted(key) + " must be between 0 and 1");
            }
            (std::string(key) == "roughness" ? material.roughness : material.metallic) = *v;
            changed = true;
        }
    }
    // Texture maps: PNG or JPEG files laid on like the image. A map multiplies its value, so giving
    // one without the value in the same call sets the value to 1 (the map as painted), as in glTF.
    struct MapArg {
        const char* key;
        std::shared_ptr<const Image> Material::*slot;
    };
    static const MapArg maps[] = {{"normal_map", &Material::normal_map},       {"roughness_map", &Material::roughness_map},
                                  {"metallic_map", &Material::metallic_map},   {"occlusion_map", &Material::occlusion_map},
                                  {"emission_map", &Material::emission_map}};
    for (const MapArg& map : maps) {
        auto file = optional_string(args, map.key);
        if (!file) continue;
        changed = true;
        if (file->empty() || *file == "none") {
            (material.*map.slot).reset();
            continue;
        }
        material.*map.slot = load_image(*file);
        if (args.contains("pattern") && optional_string(args, "pattern") != "none") {
            fail("give either texture maps or 'pattern', not both");
        }
        material.pattern = Pattern::None;  // maps are laid out like pictures, not patterns
        const std::string key = map.key;
        if (key == "roughness_map" && !args.contains("roughness")) material.roughness = 1.0f;
        if (key == "metallic_map" && !args.contains("metallic")) material.metallic = 1.0f;
        if (key == "emission_map" && !args.contains("emission") && material.emission == glm::vec3(0.0f)) material.emission = glm::vec3(1.0f);
    }
    // Which pictures read the model's second texture coordinates (glTF TEXCOORD_1: lightmaps and baked
    // occlusion often have their own layout). [] puts them all back on the first.
    if (args.contains("second_uv")) {
        const json& list = args["second_uv"];
        if (!list.is_array()) fail("'second_uv' must be a list of map names, e.g. [\"occlusion\"]");
        static const std::pair<const char*, std::uint8_t> names[] = {
            {"image", Material::kImageMap},         {"normal", Material::kNormalMap},
            {"roughness", Material::kRoughnessMap}, {"metallic", Material::kMetallicMap},
            {"occlusion", Material::kOcclusionMap}, {"emission", Material::kEmissionMap}};
        std::uint8_t bits = 0;
        for (const json& item : list) {
            const std::string name = item.is_string() ? item.get<std::string>() : std::string();
            bool found = false;
            for (const auto& [n, bit] : names) {
                if (name == n) {
                    bits |= bit;
                    found = true;
                }
            }
            if (!found) fail("'second_uv' takes image, normal, roughness, metallic, occlusion and emission");
        }
        material.second_uv_maps = bits;
        changed = true;
    }
    if (material.pattern != Pattern::None && args.contains("pattern")) {
        // A pattern replaces the maps, as it replaces a picture.
        material.normal_map.reset();
        material.roughness_map.reset();
        material.metallic_map.reset();
        material.occlusion_map.reset();
        material.emission_map.reset();
    }
    if (auto strength = optional_number(args, "normal_strength")) {
        if (*strength < 0.0f || *strength > 10.0f) fail("'normal_strength' must be between 0 and 10");
        material.normal_strength = *strength;
        changed = true;
    }
    if (auto strength = optional_number(args, "occlusion_strength")) {
        if (*strength < 0.0f || *strength > 1.0f) fail("'occlusion_strength' must be between 0 and 1");
        material.occlusion_strength = *strength;
        changed = true;
    }
    if (args.contains("image")) material.image_tint = glm::vec3(1.0f);  // a new picture comes untinted
    // See-through parts. Without 'alpha_mode' a new picture with transparent pixels is cut out along
    // them (leaves, fences, decals), and an opacity below 1 makes the surface see-through.
    if (auto opacity = optional_number(args, "opacity")) {
        if (*opacity < 0.0f || *opacity > 1.0f) fail("'opacity' must be between 0 and 1");
        material.opacity = *opacity;
        changed = true;
    }
    if (auto cutoff = optional_number(args, "alpha_cutoff")) {
        if (*cutoff < 0.0f || *cutoff > 1.0f) fail("'alpha_cutoff' must be between 0 and 1");
        material.alpha_cutoff = *cutoff;
        changed = true;
    }
    if (auto mode = optional_string(args, "alpha_mode")) {
        if (*mode == "opaque") {
            material.alpha_mode = AlphaMode::Opaque;
        } else if (*mode == "mask") {
            material.alpha_mode = AlphaMode::Mask;
        } else if (*mode == "blend") {
            material.alpha_mode = AlphaMode::Blend;
        } else {
            fail("'alpha_mode' must be opaque, mask or blend");
        }
        changed = true;
    } else if (args.contains("image")) {
        material.alpha_mode = material.image && material.image->has_transparency() ? AlphaMode::Mask
                              : material.opacity < 1.0f                           ? AlphaMode::Blend
                                                                                  : AlphaMode::Opaque;
    } else if (args.contains("opacity") && material.opacity < 1.0f && material.alpha_mode == AlphaMode::Opaque) {
        material.alpha_mode = AlphaMode::Blend;
    }
    return changed;
}

bool apply_transform_args(Transform& transform, const json& args) {
    bool changed = false;
    if (auto v = optional_vec3(args, "location")) {
        transform.translation = *v;
        changed = true;
    }
    if (auto v = optional_vec3(args, "rotation")) {
        transform.rotation = *v;
        changed = true;
    }
    if (auto v = optional_vec3(args, "scale")) {
        transform.scale = *v;
        changed = true;
    }
    return changed;
}

bool apply_look_at(const Scene& scene, Object& object, const json& args) {
    if (!args.contains("look_at")) return false;
    if (object.type == ObjectType::Mesh) {
        fail("'look_at' aims lights and cameras; turn a mesh with 'rotation' instead");
    }
    if (args.contains("rotation")) fail("give either 'rotation' or 'look_at', not both");
    const json& value = args.at("look_at");
    glm::vec3 target(0.0f);
    if (value.is_string()) {
        const Object* other = scene.find_by_name(value.get<std::string>());
        if (other == nullptr) fail("'look_at' names no object called '" + value.get<std::string>() + "'");
        const Bounds b = scene.world_bounds(*other);
        target = b.empty ? glm::vec3(scene.world_matrix(*other)[3]) : b.center();
    } else if (auto point = optional_vec3(args, "look_at")) {
        target = *point;
    } else {
        fail("'look_at' must be [x, y, z] or an object name");
    }
    // Aim in the world, then express the turn relative to the parent, if any.
    const glm::mat4 parent = scene.parent_matrix(object);
    const glm::vec3 position = glm::vec3(parent * glm::vec4(object.transform.translation, 1.0f));
    if (glm::length(target - position) < 1e-5f) {
        fail("'look_at' is the object's own location; there is no direction to look in");
    }
    const glm::vec3 world_rotation = look_at_rotation(position, target);
    const glm::vec3 before = object.transform.rotation;
    if (object.parent == 0) {
        object.transform.rotation = world_rotation;
    } else {
        Transform aimed;
        aimed.translation = position;
        aimed.rotation = world_rotation;
        object.transform.rotation = transform_from_matrix(glm::inverse(parent) * aimed.matrix()).rotation;
    }
    // The same aim the short way from where it pointed: keys made one after another turn smoothly.
    object.transform.rotation = nearest_angles(object.transform.rotation, before);
    return true;
}

json environment_to_json(const Environment& e) {
    json result = {{"sky", to_string(e.sky)},
                   {"background", color_to_hex(e.background)},
                   {"show_sky", e.show_sky},
                   {"sun_direction", to_json(glm::normalize(e.sun_direction))},
                   {"sun_color", color_to_hex(e.sun_color)},
                   {"sun_strength", round4(e.sun_strength)},
                   {"ambient", round4(e.ambient)},
                   {"shadows", e.shadows}};
    if (e.exposure != 0.0f) result["exposure"] = round4(e.exposure);
    if (e.bloom != 0.0f) result["bloom"] = round4(e.bloom);
    if (e.view_transform != ViewTransform::Standard) result["view_transform"] = to_string(e.view_transform);
    if (e.fog > 0.0f) {
        result["fog"] = {{"density", round4(e.fog)}, {"color", color_to_hex(e.fog_color)}};
        if (e.fog_height > 0.0f) result["fog"]["height"] = round4(e.fog_height);
        if (e.fog_anisotropy != 0.0f) result["fog"]["anisotropy"] = round4(e.fog_anisotropy);
    }
    if (e.sky == SkyMode::Image && e.sky_image) {
        result["image"] = {{"source", e.sky_image->source}, {"size", json::array({e.sky_image->width, e.sky_image->height})}};
        result["sky_rotation"] = round4(e.sky_rotation);
    }
    return result;
}

const char* const kLookAtProperty = R"(
    "look_at": {"anyOf": [{"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}, {"type": "string"}],
                "description": "Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation)."})";

const char* const kTransformProperties = R"(
    "location": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                 "description": "[x, y, z] of the origin in meters, relative to the parent if there is one."},
    "rotation": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                 "description": "[x, y, z] Euler degrees."},
    "scale": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
              "description": "[x, y, z] factors."})";

const char* const kMaterialProperties = R"(
    "material": {"type": "string", "enum": ["grass", "soil", "sand", "snow", "stone", "concrete", "asphalt", "brick", "marble", "plaster", "tiles", "oak", "walnut", "pine", "fabric", "leather", "rubber", "plastic", "ceramic", "paper", "wax", "brushed_steel", "chrome", "aluminum", "gold", "brass", "copper", "iron", "glass", "frosted_glass", "water", "pla", "matte_pla", "silk_pla", "petg", "clear_petg"],
                 "description": "A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material \"plastic\" with color \"#2060c0\" for blue plastic, or material \"fabric\" with a color for a sofa."},
    "graph": {"type": "object", "description": "A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here."},
    "color": {"type": "string", "description": "sRGB hex base color such as \"#ff8800\"."},
    "roughness": {"type": "number", "minimum": 0, "maximum": 1,
                  "description": "0 = mirror-smooth, 1 = fully matte. Default 0.5."},
    "metallic": {"type": "number", "minimum": 0, "maximum": 1,
                 "description": "0 = non-metal (plastic, wood, paint), 1 = metal. Default 0."},
    "pattern": {"type": "string", "enum": ["none", "checker", "stripes", "bricks", "tiles", "wood", "planks", "marble", "noise", "grass"],
                "description": "Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is solid wood with its grain along each part of the object (up a table's legs, along its top), and shows as planks on anything as broad as a floor or a wall; planks are floorboards along the object's longer horizontal side (4 across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors; grass is a lawn seen from standing height, soft patches and fine blades (3 m pattern_scale; for real blades close to the camera use grow_hair). Default \"none\"."},
    "pattern_color": {"type": "string", "description": "sRGB hex second color of the pattern, e.g. dark grain or veins."},
    "pattern_scale": {"type": "number", "description": "Size in meters of one repeat of the pattern (e.g. 0.6 for wood, giving 15 cm floorboards; 0.25 for bricks). Default 0.5."},
    "image": {"type": "string", "description": "PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); \"none\" removes it. A relative path is read from Shapeword's working folder."},
    "image_mapping": {"type": "string", "enum": ["tile", "fit", "uv"], "description": "tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models)."},
    "image_scale": {"type": "number", "description": "tile: width in meters of one copy of the image. Default 1."},
    "image_wrap": {"type": "string", "enum": ["repeat", "clamp", "mirror"], "description": "uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes."},
    "normal_map": {"type": "string", "description": "PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. \"none\" removes it."},
    "normal_strength": {"type": "number", "minimum": 0, "maximum": 10, "description": "How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep."},
    "roughness_map": {"type": "string", "description": "PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. \"none\" removes it."},
    "metallic_map": {"type": "string", "description": "PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. \"none\" removes it."},
    "occlusion_map": {"type": "string", "description": "PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. \"none\" removes it."},
    "second_uv": {"type": "array", "items": {"type": "string", "enum": ["image", "normal", "roughness", "metallic", "occlusion", "emission"]}, "description": "The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves."},
    "occlusion_strength": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much the occlusion map darkens: 0 not at all, 1 (default) fully."},
    "emission_map": {"type": "string", "description": "PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. \"none\" removes it."},
    "emission": {"type": "string", "description": "sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings."},
    "emission_strength": {"type": "number", "description": "Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000."},
    "alpha_mode": {"type": "string", "enum": ["opaque", "mask", "blend"], "description": "See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole."},
    "alpha_cutoff": {"type": "number", "minimum": 0, "maximum": 1, "description": "mask: alpha below this is cut away. Default 0.5."},
    "opacity": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead."},
    "transmission": {"type": "number", "minimum": 0, "maximum": 1, "description": "Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between."},
    "ior": {"type": "number", "minimum": 1, "maximum": 3, "description": "Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond."},
    "flat_shading": {"type": "boolean", "description": "true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere."},
    "smooth_angle": {"type": "number", "minimum": 0, "maximum": 180, "description": "Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading."},
    "bump": {"type": "number", "minimum": 0, "maximum": 0.1, "description": "Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat)."},
    "subsurface": {"type": "number", "minimum": 0, "maximum": 1, "description": "Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image."},
    "subsurface_radius": {"type": "number", "description": "With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05."},
    "volume_density": {"type": "number", "minimum": 0, "maximum": 1000, "description": "Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape."},
    "volume_anisotropy": {"type": "number", "minimum": -0.95, "maximum": 0.95, "description": "With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back."},
    "volume_noise": {"type": "number", "minimum": 0, "maximum": 1, "description": "With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up."},
    "volume_noise_size": {"type": "number", "description": "With volume_noise: the size of a puff in meters. Default 1."})";

const char* const kCreationMaterialProperties = R"(
    "material": {"anyOf": [{"type": "string", "enum": ["grass", "soil", "sand", "snow", "stone", "concrete", "asphalt", "brick", "marble", "plaster", "tiles", "oak", "walnut", "pine", "fabric", "leather", "rubber", "plastic", "ceramic", "paper", "wax", "brushed_steel", "chrome", "aluminum", "gold", "brass", "copper", "iron", "glass", "frosted_glass", "water", "pla", "matte_pla", "silk_pla", "petg", "clear_petg"]}, {"type": "object"}],
                 "description": "A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together (oak for furniture, brushed_steel for appliances, glass for windows, grass or soil for ground); color, roughness and metallic given beside it adjust it. Or an object of any set_material fields, the preset under 'preset': {\"preset\": \"oak\", \"pattern_scale\": 2}, {\"color\": \"#d0e8ff\", \"transmission\": 1, \"roughness\": 0.02}, {\"emission\": \"#fff4e0\", \"emission_strength\": 10}."},
    "color": {"type": "string", "description": "sRGB hex base color such as \"#ff8800\"."},
    "roughness": {"type": "number", "minimum": 0, "maximum": 1, "description": "0 mirror-smooth, 1 fully matte. Default 0.5."},
    "metallic": {"type": "number", "minimum": 0, "maximum": 1, "description": "0 non-metal, 1 metal. Default 0."})";

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

std::string color_to_hex(const glm::vec3& linear) {
    char buffer[8];
    const auto channel = [&](float c) { return static_cast<int>(std::lround(linear_to_srgb(c) * 255.0f)); };
    std::snprintf(buffer, sizeof buffer, "#%02x%02x%02x", channel(linear.r), channel(linear.g), channel(linear.b));
    return buffer;
}

json to_json(const glm::vec3& v) {
    return json::array({round4(v.x), round4(v.y), round4(v.z)});
}

json modifier_to_json(const Modifier& m, const Scene& scene) {
    json result = {{"name", m.name}, {"type", to_string(m.type)}};
    if (!m.enabled) result["enabled"] = false;
    switch (m.type) {
        case ModifierType::Array:
            result["count"] = m.count;
            result["offset"] = to_json(m.offset);
            if (m.radial_angle != 0.0f) {
                result["angle"] = round4(m.radial_angle);
                result["axis"] = std::string(1, "xyz"[m.radial_axis]);
                result["center"] = to_json(m.center);
            }
            if (m.array_merge) result["merge"] = true;
            break;
        case ModifierType::Mirror: {
            json axes = json::array();
            for (int i = 0; i < 3; ++i) {
                if (m.axes[static_cast<std::size_t>(i)]) axes.push_back(std::string(1, "xyz"[i]));
            }
            result["axes"] = axes;
            result["center"] = to_json(m.center);
            result["merge"] = m.mirror_merge;
            if (m.bisect) result["bisect"] = true;
            break;
        }
        case ModifierType::Bevel:
            result["width"] = round4(m.width);
            result["segments"] = m.segments;
            result["angle"] = round4(m.angle);
            if (m.profile != 0.5f) result["profile"] = round4(m.profile);
            if (m.bevel_along >= 0) result["along"] = std::string(1, static_cast<char>('x' + m.bevel_along));
            if (m.bevel_within) result["within"] = json::array({to_json(m.within_low), to_json(m.within_high)});
            if (m.used_width > 0.0f && m.used_width < m.width * 0.999f) {
                result["used_width"] = round4(m.used_width);
            }
            break;
        case ModifierType::Subdivision:
            result["levels"] = m.levels;
            if (m.simple) result["simple"] = true;
            if (m.crease > 0.0f) {
                result["crease"] = round4(m.crease);
                result["crease_angle"] = round4(m.crease_angle);
            }
            break;
        case ModifierType::Bend:
            result["axis"] = std::string(1, "xyz"[m.deform_axis]);
            result["angle"] = round4(m.deform_angle);
            result["toward"] = std::string(1, "xyz"[m.bend_toward]);
            break;
        case ModifierType::Twist:
            result["axis"] = std::string(1, "xyz"[m.deform_axis]);
            result["angle"] = round4(m.deform_angle);
            break;
        case ModifierType::Taper:
            result["axis"] = std::string(1, "xyz"[m.deform_axis]);
            result["factor"] = round4(m.taper);
            break;
        case ModifierType::Displace:
            result["strength"] = round4(m.strength);
            result["size"] = round4(m.noise_size);
            result["seed"] = m.seed;
            if (m.displace_axis >= 0) result["axis"] = std::string(1, "xyz"[m.displace_axis]);
            if (m.midlevel != 0.5f) result["midlevel"] = round4(m.midlevel);
            break;
        case ModifierType::Solidify:
            result["thickness"] = round4(m.thickness);
            break;
        case ModifierType::Weld:
            result["distance"] = m.merge_distance;
            break;
        case ModifierType::Decimate:
            result["ratio"] = round4(m.ratio);
            break;
        case ModifierType::Remesh:
            result["voxel_size"] = m.voxel_size;
            break;
        case ModifierType::UvProject: {
            static const char* const names[] = {"box", "plane", "cylinder", "sphere", "smart", "unwrap"};
            result["projection"] = names[m.uv_projection];
            if (m.uv_projection == 5) {
                result["seam_angle"] = round4(m.uv_seam_angle);
                if (!m.uv_seams.empty()) result["seams"] = m.uv_seams.size();
            }
            if (m.uv_projection == 1 || m.uv_projection == 2 || m.uv_projection == 3) result["axis"] = std::string(1, "xyz"[m.deform_axis]);
            if (m.uv_tile > 0.0f) result["tile_size"] = round4(m.uv_tile);
            if (m.uv_set != 1) result["uv_set"] = m.uv_set;
            break;
        }
        case ModifierType::Boolean: {
            result["operation"] = to_string(m.operation);
            const Object* tool = scene.find(m.tool);
            result["object"] = tool ? json(tool->name) : json(nullptr);
            break;
        }
        case ModifierType::Conform: {
            const Object* target = scene.find(m.tool);
            result["object"] = target ? json(target->name) : json(nullptr);
            result["direction"] = to_json(m.direction);
            if (m.gap != 0.0f) result["gap"] = round4(m.gap);
            break;
        }
    }
    if (!m.error.empty()) result["error"] = m.error;
    return result;
}

const char* const kTargetProperties = R"(
    "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Objects by name."},
    "collection": {"type": "string", "description": "Every object in this collection (with or instead of 'names')."})";

std::vector<ObjectId> target_objects(Scene& scene, const json& args, bool required) {
    std::vector<ObjectId> ids;
    if (args.contains("names")) {
        for (const std::string& name : required_names(args, "names")) ids.push_back(require_object(scene, name).id);
    }
    if (auto collection = optional_string(args, "collection")) {
        if (collection->empty()) throw std::invalid_argument("'collection' must not be empty");
        std::size_t found = 0;
        for (const Object& o : scene.objects()) {
            if (o.collection != *collection) continue;
            ++found;
            if (std::find(ids.begin(), ids.end(), o.id) == ids.end()) ids.push_back(o.id);
        }
        if (found == 0) {
            std::vector<std::string> known;
            for (const Object& o : scene.objects()) {
                if (!o.collection.empty() && std::find(known.begin(), known.end(), o.collection) == known.end()) known.push_back(o.collection);
            }
            std::string list;
            for (const std::string& k : known) list += (list.empty() ? "" : ", ") + ("'" + k + "'");
            throw std::invalid_argument("no object is in the collection '" + *collection + "'" +
                                        (list.empty() ? std::string(" (there are no collections; make one with set_collection)") : " (collections: " + list + ")"));
        }
    }
    if (required && !args.contains("names") && !args.contains("collection")) throw std::invalid_argument("give 'names' or 'collection'");
    return ids;
}

json describe(Scene& scene, const Object& object) {
    ops::evaluate_modifiers(scene);
    return object_to_json(object, scene);
}

json object_to_json(const Object& object, const Scene& scene_of_object, const Scene* shown) {
    json result = {
        {"name", object.name},
        {"kind", object.kind.empty() ? "mesh" : object.kind},
        {"location", to_json(object.transform.translation)},
        {"rotation", to_json(object.transform.rotation)},
        {"scale", to_json(object.transform.scale)},
    };
    const glm::mat4 world = scene_of_object.world_matrix(object);
    if (object.parent != 0) {
        // location, rotation and scale are relative to the parent.
        if (const Object* parent = scene_of_object.find(object.parent)) result["parent"] = parent->name;
        result["world_location"] = to_json(glm::vec3(world[3]));
    }
    if (!object.collection.empty()) result["collection"] = object.collection;
    if (object.type == ObjectType::Bone) {
        result["type"] = "bone";
        const glm::vec3 rest_head(world[3]);
        const glm::vec3 rest_tail(world * glm::vec4(object.bone.tail, 1.0f));
        // Where the bone is at the scene's time (keys, clips and reaches applied), and where it rests
        // when that differs.
        std::optional<Scene> made;
        if (shown == nullptr) shown = &made.emplace(posed(scene_of_object, scene_of_object.time()));
        glm::vec3 head = rest_head, tail = rest_tail;
        if (const Object* now = shown->find(object.id)) {
            const glm::mat4 now_world = shown->world_matrix(*now);
            head = glm::vec3(now_world[3]);
            tail = glm::vec3(now_world * glm::vec4(now->bone.tail, 1.0f));
        }
        result["head"] = to_json(head);
        result["tail"] = to_json(tail);
        if (glm::length(head - rest_head) > 1e-5f || glm::length(tail - rest_tail) > 1e-5f) {
            result["rest_head"] = to_json(rest_head);
            result["rest_tail"] = to_json(rest_tail);
        }
        if (object.parent != 0) result["world_location"] = to_json(head);
        result["length"] = round4(glm::length(rest_tail - rest_head));
    } else if (object.type != ObjectType::Mesh) {
        result["type"] = to_string(object.type);
        // Lamps and cameras point along their local -Z axis.
        const glm::vec3 direction = glm::normalize(glm::vec3(world * glm::vec4(0, 0, -1, 0)));
        result["direction"] = to_json(direction);
    }
    if (object.type == ObjectType::Light) {
        const Light& l = object.light;
        result["light"] = {{"type", to_string(l.type)}, {"color", color_to_hex(l.color)}, {"power", round4(l.power)}};
        if (l.type == LightType::Area) {
            result["light"]["size"] = {round4(l.size_x), round4(l.size_y)};
        }
        if (l.type == LightType::Spot) {
            result["light"]["spot_size"] = round4(l.spot_size);
            result["light"]["spot_blend"] = round4(l.spot_blend);
        }
    } else if (object.type == ObjectType::Camera) {
        const Camera& c = object.camera;
        const Object* active = scene_of_object.active_camera();
        result["camera"] = {{"lens", round4(c.lens)},
                            {"horizontal_fov", round4(glm::degrees(2.0f * std::atan(18.0f / c.lens)))},
                            {"clip_start", round4(c.clip_start)},
                            {"clip_end", round4(c.clip_end)},
                            {"active", active != nullptr && active->id == object.id}};
        if (c.fstop > 0.0f) {
            json focus = {{"fstop", round4(c.fstop)}};
            const Object* target = c.focus_object != 0 ? scene_of_object.find(c.focus_object) : nullptr;
            if (target != nullptr) {
                focus["focus_on"] = target->name;
            } else if (c.focus_distance > 0.0f) {
                focus["focus_distance"] = round4(c.focus_distance);
            } else {
                focus["focus"] = "auto: whatever is in the middle of the picture";
            }
            result["camera"]["depth_of_field"] = std::move(focus);
        }
    } else if (object.type == ObjectType::Mesh) {
        result["color"] = color_to_hex(object.material.base_color);
        result["roughness"] = round4(object.material.roughness);
        result["metallic"] = round4(object.material.metallic);
    }
    if (object.skin.bound()) {
        json skin = {{"bones", object.skin.bones.size()}};
        json names = json::array();
        for (std::size_t j = 0; j < object.skin.bones.size() && j < 30; ++j) {
            if (const Object* bone = scene_of_object.find(object.skin.bones[j])) names.push_back(bone->name);
        }
        skin["bone_names"] = std::move(names);
        if (object.skin.preserve_volume) skin["preserve_volume"] = true;
        if (object.skin.smooth > 0) skin["smooth"] = object.skin.smooth;
        if (!object.skin.error.empty()) skin["error"] = object.skin.error;
        result["skin"] = std::move(skin);
    }
    if (object.shapes && !object.shapes->keys.empty()) {
        json keys = json::array();
        for (std::size_t k = 0; k < object.shapes->keys.size() && k < 60; ++k) {
            json key = {{"name", object.shapes->keys[k].name}, {"value", round4(k < object.shape_values.size() ? object.shape_values[k] : 0.0f)}};
            if (object.animation.shapes.count(object.shapes->keys[k].name)) key["keyed"] = true;
            keys.push_back(std::move(key));
        }
        json shapes = {{"keys", std::move(keys)}};
        if (object.shapes->keys.size() > 60) shapes["keys_not_listed"] = object.shapes->keys.size() - 60;
        if (!object.shapes_fit()) {
            shapes["error"] = "the shape keys were made for " + std::to_string(object.shapes->vertices) + " vertices but the shape now has " +
                              std::to_string(object.unskinned_mesh() ? object.unskinned_mesh()->vertex_count() : 0) +
                              " (a modifier changed it), so they do nothing; put the modifier back as it was or make the keys again";
        }
        result["shape_keys"] = std::move(shapes);
    }
    if (const std::shared_ptr<const Mesh>& mesh = object.shown_mesh()) {
        const Bounds local = mesh->bounds();
        const glm::vec3 world_scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
        result["dimensions"] = to_json(local.empty ? glm::vec3(0.0f) : local.size() * world_scale);
        result["vertices"] = mesh->vertex_count();
        result["triangles"] = mesh->triangle_count();
    }
    if (const std::shared_ptr<const Image>& image = object.material.image; image && object.type == ObjectType::Mesh) {
        result["image"] = {{"file", image->source},
                           {"pixels", json::array({image->width, image->height})},
                           {"mapping", to_string(object.material.image_mapping)}};
        if (object.material.image_mapping == ImageMapping::Tile) result["image"]["scale"] = round4(object.material.image_scale);
        if (object.material.image_mapping == ImageMapping::UV && object.material.image_wrap != ImageWrap::Repeat) {
            result["image"]["wrap"] = to_string(object.material.image_wrap);
        }
        if (object.material.image_tint != glm::vec3(1.0f)) result["image"]["tint"] = color_to_hex(object.material.image_tint);
    }
    if (object.material.has_maps() && object.type == ObjectType::Mesh) {
        const Material& m = object.material;
        json maps = json::object();
        const auto add = [&](const char* key, const std::shared_ptr<const Image>& map) {
            if (map) maps[key] = {{"file", map->source}, {"pixels", json::array({map->width, map->height})}};
        };
        add("normal", m.normal_map);
        add("roughness", m.roughness_map);
        add("metallic", m.metallic_map);
        add("occlusion", m.occlusion_map);
        add("emission", m.emission_map);
        if (m.normal_map && m.normal_strength != 1.0f) maps["normal"]["strength"] = round4(m.normal_strength);
        if (m.occlusion_map && m.occlusion_strength != 1.0f) maps["occlusion"]["strength"] = round4(m.occlusion_strength);
        if (m.second_uv_maps != 0) {
            json second = json::array();
            for (const auto& [bit, name] : {std::pair{Material::kImageMap, "image"}, std::pair{Material::kNormalMap, "normal"},
                                            std::pair{Material::kRoughnessMap, "roughness"}, std::pair{Material::kMetallicMap, "metallic"},
                                            std::pair{Material::kOcclusionMap, "occlusion"}, std::pair{Material::kEmissionMap, "emission"}}) {
                if (m.second_uv_maps & bit) second.push_back(name);
            }
            maps["second_uv"] = std::move(second);
        }
        if (!m.image) {
            maps["mapping"] = to_string(m.image_mapping);
            if (m.image_mapping == ImageMapping::Tile) maps["scale"] = round4(m.image_scale);
        }
        result["maps"] = std::move(maps);
    }
    if (object.material.alpha_mode != AlphaMode::Opaque && object.type == ObjectType::Mesh) {
        const Material& m = object.material;
        result["alpha"] = {{"mode", m.alpha_mode == AlphaMode::Mask ? "mask" : "blend"}};
        if (m.alpha_mode == AlphaMode::Mask) result["alpha"]["cutoff"] = round4(m.alpha_cutoff);
        if (m.opacity != 1.0f) result["alpha"]["opacity"] = round4(m.opacity);
        if (m.image && m.image->has_transparency()) result["alpha"]["from_image"] = true;
    }
    if (object.material.emits() && object.type == ObjectType::Mesh) {
        result["emission"] = {{"color", color_to_hex(object.material.emission)}, {"strength", round4(object.material.emission_strength)}};
    }
    if (object.material.transmission > 0.0f && object.type == ObjectType::Mesh) {
        result["transmission"] = round4(object.material.transmission);
        result["ior"] = round4(object.material.ior);
    }
    if (object.material.flat_shading && object.type == ObjectType::Mesh) result["flat_shading"] = true;
    if (object.material.smooth_angle > 0.0f && object.type == ObjectType::Mesh) result["smooth_angle"] = round4(object.material.smooth_angle);
    if (object.material.bump > 0.0f && object.type == ObjectType::Mesh) result["bump"] = round4(object.material.bump);
    if (object.material.subsurface > 0.0f && object.type == ObjectType::Mesh) {
        result["subsurface"] = {{"weight", round4(object.material.subsurface)}, {"radius", round4(object.material.subsurface_radius)}};
    }
    if (object.material.is_volume() && object.type == ObjectType::Mesh) {
        const Material& m = object.material;
        json volume = {{"density", round4(m.volume_density)}};
        if (m.volume_anisotropy != 0.0f) volume["anisotropy"] = round4(m.volume_anisotropy);
        if (m.volume_noise > 0.0f) {
            volume["noise"] = round4(m.volume_noise);
            volume["noise_size"] = round4(m.volume_noise_size);
        }
        result["volume"] = volume;
    }
    if (object.material.pattern != Pattern::None) {
        result["pattern"] = {{"type", pattern_word(object.material.pattern)},
                             {"color", color_to_hex(object.material.pattern_color)},
                             {"scale", round4(object.material.pattern_scale)}};
    }
    if (object.material.graph && object.type == ObjectType::Mesh) {
        const MaterialGraph& g = *object.material.graph;
        json driven = json::array();
        for (const auto& [name, reg] : {std::pair{"base_color", g.base_color}, std::pair{"roughness", g.roughness}, std::pair{"metallic", g.metallic},
                                        std::pair{"bump", g.height}, std::pair{"emission", g.emission}, std::pair{"alpha", g.alpha}}) {
            if (reg >= 0) driven.push_back(name);
        }
        static const char* const kCoordinates[] = {"box", "object", "world", "uv"};
        result["graph"] = {{"steps", g.steps.size()}, {"coordinates", kCoordinates[static_cast<int>(g.coordinates)]}, {"drives", driven}};
    }
    if (!object.animation.empty()) {
        // location/rotation/scale above are the unanimated values; keyed channels override them.
        json animation = json::object();
        const auto keys_json = [](const std::vector<Keyframe>& keys) {
            json list = json::array();
            for (std::size_t i = 0; i < keys.size() && i < 30; ++i) {
                list.push_back({{"time", round4(keys[i].time)},
                                {"value", to_json(keys[i].value)},
                                {"interpolation", to_string(keys[i].interpolation)}});
            }
            return list;
        };
        for (auto [name, keys] : {std::pair{"location", &object.animation.location},
                                  std::pair{"rotation", &object.animation.rotation},
                                  std::pair{"scale", &object.animation.scale}}) {
            if (keys->empty()) continue;
            animation[name] = keys_json(*keys);
            if (keys->size() > 30) animation[std::string(name) + "_keys_not_listed"] = keys->size() - 30;
        }
        const Animation& a = object.animation;
        if (!a.shapes.empty()) {
            json shapes = json::object();
            for (const auto& [name, keys] : a.shapes) {
                json list = json::array();
                for (std::size_t i = 0; i < keys.size() && i < 30; ++i) {
                    list.push_back({{"time", round4(keys[i].time)}, {"value", round4(keys[i].value.x)}, {"interpolation", to_string(keys[i].interpolation)}});
                }
                shapes[name] = std::move(list);
            }
            animation["shape_keys"] = std::move(shapes);
        }
        if (a.has_path()) {
            json points = json::array();
            for (std::size_t i = 0; i < a.path.points.size() && i < 30; ++i) points.push_back(to_json(a.path.points[i]));
            json path = {{"points", points}, {"smooth", a.path.smooth}, {"closed", a.path.closed},
                         {"start", round4(a.path.start)}, {"end", round4(a.path.end)},
                         {"timing", a.path.ease ? "smooth" : "linear"}, {"orient", a.path.orient},
                         {"bank", round4(a.path.bank)}, {"follow_up", a.path.follow_up},
                         {"length", round4(PathCurve(a.path.points, a.path.smooth, a.path.closed).length())}};
            if (a.path.points.size() > 30) path["points_not_listed"] = a.path.points.size() - 30;
            animation["path"] = path;
        }
        if (!a.plays.empty()) {
            json plays = json::array();
            for (std::size_t i = 0; i < a.plays.size() && i < 30; ++i) {
                plays.push_back({{"clip", a.plays[i].clip}, {"start", round4(a.plays[i].start)}, {"end", round4(a.plays[i].end())}});
            }
            animation["plays"] = plays;
        }
        if (a.track != 0) {
            const Object* target = scene_of_object.find(a.track);
            animation["track"] = target != nullptr ? json(target->name) : json(nullptr);
        }
        if (a.ik.target != 0) {
            const Object* target = scene_of_object.find(a.ik.target);
            json ik = {{"target", target != nullptr ? json(target->name) : json(nullptr)}, {"chain", a.ik.chain}};
            if (const Object* pole = scene_of_object.find(a.ik.pole); a.ik.pole != 0) ik["pole"] = pole != nullptr ? json(pole->name) : json(nullptr);
            if (a.ik.bend_set && a.ik.pole == 0) ik["bend_in_parent"] = to_json(a.ik.bend);
            if (a.ik.influence < 1.0f) ik["influence"] = round4(a.ik.influence);
            if (a.ik.keep_rotation) ik["keep_rotation"] = true;
            animation["ik"] = std::move(ik);
        }
        if (a.has_path() || a.track != 0 || a.facing_set) animation["facing"] = to_string(facing_of(object));
        const Transform now = posed_transform(scene_of_object, object, scene_of_object.time());
        animation["at_scene_time"] = {{"location", to_json(now.translation)},
                                      {"rotation", to_json(now.rotation)},
                                      {"scale", to_json(now.scale)}};
        result["animation"] = animation;
    }
    if (!object.visible) {
        result["visible"] = false;
    }
    if (!object.modifiers.empty()) {
        json modifiers = json::array();
        for (const Modifier& m : object.modifiers) {
            modifiers.push_back(modifier_to_json(m, scene_of_object));
        }
        result["modifiers"] = modifiers;
    }
    return result;
}

std::string skeleton_elsewhere(const Scene& scene, const Object& object) {
    if (object.skin.bones.empty()) return {};
    const Object* top = scene.find(object.skin.bones.front());
    if (top == nullptr) return {};
    while (top->parent != 0) {
        if (top->parent == object.id) return {};  // it carries its skeleton
        const Object* up = scene.find(top->parent);
        if (up == nullptr) break;
        top = up;
    }
    if (top->id == object.id) return {};
    return "'" + object.name + "' is bent by its bones, which it does not carry, so this moves nothing you can see: move '" +
           top->name + "' (which carries its skeleton) instead";
}

Object& require_object(Scene& scene, const std::string& name) {
    if (Object* object = scene.find_by_name(name)) {
        return *object;
    }
    std::string names;
    for (const Object& o : scene.objects()) {
        names += (names.empty() ? "" : ", ") + o.name;
    }
    fail("no object named '" + name + "'" +
         (names.empty() ? std::string(" (the scene is empty)") : " (objects: " + names + ")"));
}

}  // namespace shapeword::detail
