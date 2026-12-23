// The scene document: the whole scene, or any part of it, as text the AI reads (get_scene_document) and
// writes (apply_scene). Its words are the other tools' arguments, and applying it runs their code, so
// both ways of working mean the same. An entry says how a thing is made, what it is made of and where it
// stands relative to others; what follows from that (meshes, solved places) is not in it.

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_set>

#include <glm/gtc/quaternion.hpp>

#include "args.hpp"
#include "layout.hpp"
#include "recipes.hpp"
#include "relations.hpp"
#include "scene_commands.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

constexpr std::size_t kMaxEntries = 2000;
constexpr std::size_t kListed = 60;

// The ways to make an object: the key that names the kind in 'make', the tool behind it, and the
// argument its value stands for.
struct Maker {
    const char* key;
    const char* tool;
    const char* argument;
    bool look_is_material;  // takes set_material's fields: its look is the entry's 'material'
    json fallback;          // the value written when the argument was left at its default
};

const std::vector<Maker>& makers() {
    static const std::vector<Maker> list = {
        {"shape", "create_primitive", "shape", true, nullptr},    {"extrusion", "create_extrusion", "points", true, nullptr},
        {"lathe", "create_lathe", "profile", true, nullptr},      {"tube", "create_tube", "points", true, nullptr},
        {"text", "create_text", "text", true, nullptr},           {"furniture", "create_furniture", "kind", false, nullptr},
        {"tree", "create_tree", "style", false, "round"},         {"rock", "create_rock", "size", false, 1.0},
        {"backdrop", "create_backdrop", "width", false, 4.0},
    };
    return list;
}

const Maker* maker_of_tool(const std::string& tool) {
    for (const Maker& m : makers()) {
        if (tool == m.tool) return &m;
    }
    return nullptr;
}

const Maker* maker_in(const json& make) {
    const Maker* found = nullptr;
    for (const Maker& m : makers()) {
        if (!make.contains(m.key)) continue;
        // 'text' and the like can also be arguments of another kind only if listed first: one kind each.
        if (found != nullptr) throw std::invalid_argument(std::string("'make' names two kinds, '") + found->key + "' and '" + m.key + "'");
        found = &m;
    }
    return found;
}

const std::set<std::string>& entry_fields() {
    static const std::set<std::string> fields = {
        "make",   "edits", "modifiers", "material", "location", "rotation", "scale",   "look_at", "rooted", "on",     "at",         "tilt",    "gap",   "inside", "against",
        "beside", "between", "t",       "facing",   "aligned",  "nudge",    "parent",  "collection", "visible", "light", "camera", "animation", "mesh", "solved"};
    return fields;
}

const std::vector<std::string>& relation_kinds() {
    static const std::vector<std::string> kinds = {"on", "rooted", "inside", "against", "beside", "between", "facing", "aligned"};
    return kinds;
}

double round4(float v) { return std::round(static_cast<double>(v) * 10000.0) / 10000.0; }

// ---- Writing the document ----

json material_fields(const Material& m) {
    const Material d;
    json out = {{"color", color_to_hex(m.base_color)}, {"roughness", round4(m.roughness)}};
    const auto number = [&](const char* key, float value, float fallback) {
        if (value != fallback) out[key] = round4(value);
    };
    number("metallic", m.metallic, d.metallic);
    if (m.pattern != Pattern::None) {
        out["pattern"] = to_string(m.pattern);
        out["pattern_color"] = color_to_hex(m.pattern_color);
        out["pattern_scale"] = round4(m.pattern_scale);
    }
    for (const auto& [key, picture] : {std::pair{"image", &m.image}, std::pair{"normal_map", &m.normal_map}, std::pair{"roughness_map", &m.roughness_map},
                                       std::pair{"metallic_map", &m.metallic_map}, std::pair{"occlusion_map", &m.occlusion_map}, std::pair{"emission_map", &m.emission_map}}) {
        if (*picture) out[key] = (*picture)->source;
    }
    if (m.first_picture() != nullptr) {
        out["image_mapping"] = to_string(m.image_mapping);
        if (m.image_wrap != d.image_wrap) out["image_wrap"] = to_string(m.image_wrap);
        number("image_scale", m.image_scale, d.image_scale);
        number("normal_strength", m.normal_strength, d.normal_strength);
        number("occlusion_strength", m.occlusion_strength, d.occlusion_strength);
    }
    if (m.emits()) {
        out["emission"] = color_to_hex(m.emission);
        out["emission_strength"] = round4(m.emission_strength);
    }
    if (m.transmission > 0.0f) {
        out["transmission"] = round4(m.transmission);
        out["ior"] = round4(m.ior);
    }
    if (m.flat_shading) out["flat_shading"] = true;
    number("smooth_angle", m.smooth_angle, d.smooth_angle);
    number("bump", m.bump, d.bump);
    if (m.subsurface > 0.0f) {
        out["subsurface"] = round4(m.subsurface);
        out["subsurface_radius"] = round4(m.subsurface_radius);
    }
    if (m.is_volume()) {
        out["volume_density"] = round4(m.volume_density);
        number("volume_anisotropy", m.volume_anisotropy, d.volume_anisotropy);
        if (m.volume_noise > 0.0f) {
            out["volume_noise"] = round4(m.volume_noise);
            out["volume_noise_size"] = round4(m.volume_noise_size);
        }
    }
    if (m.alpha_mode != AlphaMode::Opaque) {
        out["alpha_mode"] = m.alpha_mode == AlphaMode::Mask ? "mask" : "blend";
        number("alpha_cutoff", m.alpha_cutoff, d.alpha_cutoff);
        number("opacity", m.opacity, d.opacity);
    }
    return out;
}

json environment_fields(const Environment& e) {
    json out = {{"sky", to_string(e.sky)}, {"show_sky", e.show_sky}, {"background", color_to_hex(e.background)}, {"sun_direction", to_json(glm::normalize(e.sun_direction))},
                {"sun_color", color_to_hex(e.sun_color)}, {"sun_strength", round4(e.sun_strength)}, {"ambient", round4(e.ambient)}, {"shadows", e.shadows},
                {"fog", round4(e.fog)}, {"exposure", round4(e.exposure)}, {"view_transform", to_string(e.view_transform)}};
    if (e.fog > 0.0f) {
        out["fog_color"] = color_to_hex(e.fog_color);
        out["fog_height"] = round4(e.fog_height);
        out["fog_anisotropy"] = round4(e.fog_anisotropy);
    }
    if (e.sky == SkyMode::Image && e.sky_image) {
        out["image"] = e.sky_image->source;
        out["sky_rotation"] = round4(e.sky_rotation);
    }
    return out;
}

json light_fields(const Light& l) {
    json out = {{"type", to_string(l.type)}, {"color", color_to_hex(l.color)}, {"power", round4(l.power)}};
    if (l.type == LightType::Area) {
        out["size"] = round4(l.size_x);
        out["size_y"] = round4(l.size_y);
    } else if (l.type == LightType::Spot) {
        out["spot_size"] = round4(l.spot_size);
        out["spot_blend"] = round4(l.spot_blend);
    }
    return out;
}

json camera_fields(const Scene& scene, const Object& object) {
    const Camera &c = object.camera, d;
    json out = {{"lens", round4(c.lens)}};
    if (c.clip_start != d.clip_start) out["clip_start"] = round4(c.clip_start);
    if (c.clip_end != d.clip_end) out["clip_end"] = round4(c.clip_end);
    if (c.fstop > 0.0f) {
        out["fstop"] = round4(c.fstop);
        if (const Object* focus = scene.find(c.focus_object)) out["focus_on"] = focus->name;
        else if (c.focus_distance > 0.0f) out["focus_distance"] = round4(c.focus_distance);
    }
    if (const Object* active = scene.active_camera(); active != nullptr && active->id == object.id) out["active"] = true;
    return out;
}

std::string default_modifier_name(const std::string& type) { return std::string(1, static_cast<char>(type[0] - 'a' + 'A')) + type.substr(1); }

json modifier_fields(const Scene& scene, const Object& object) {
    json out = json::array();
    for (const Modifier& m : object.modifiers) {
        json entry = modifier_to_json(m, scene);
        for (const char* key : {"error", "used_width", "seams"}) entry.erase(key);
        if (entry["name"] == default_modifier_name(entry["type"].get<std::string>())) entry.erase("name");
        if (const Object* tool = m.type == ModifierType::Boolean ? scene.find(m.tool) : nullptr; tool != nullptr && tool->visible) entry["hide_object"] = false;
        out.push_back(std::move(entry));
    }
    return out;
}

json animation_fields(const Scene& scene, const Object& object) {
    const Animation& a = object.animation;
    json out = json::object();
    json keys = json::array();
    std::map<std::pair<long long, int>, json> at;  // by time and easing: one call can set several channels
    for (const auto& [name, channel] : {std::pair{"location", &a.location}, std::pair{"rotation", &a.rotation}, std::pair{"scale", &a.scale}}) {
        for (const Keyframe& k : *channel) {
            json& entry = at[{std::llround(static_cast<double>(k.time) * 10000.0), static_cast<int>(k.interpolation)}];
            entry["time"] = round4(k.time);
            entry[name] = to_json(k.value);
            if (k.interpolation != Interpolation::Smooth) entry["interpolation"] = to_string(k.interpolation);
        }
    }
    for (auto& [unused, entry] : at) keys.push_back(std::move(entry));
    if (!keys.empty()) out["keys"] = std::move(keys);
    if (a.has_path()) {
        json points = json::array();
        for (const glm::vec3& p : a.path.points) points.push_back(to_json(p));
        json path = {{"points", std::move(points)}, {"start", round4(a.path.start)}, {"end", round4(a.path.end)}, {"timing", a.path.ease ? "smooth" : "linear"}};
        if (!a.path.smooth) path["smooth"] = false;
        if (a.path.closed) path["closed"] = true;
        if (!a.path.orient) path["orient"] = false;
        if (a.path.bank != 0.0f) path["bank"] = round4(a.path.bank);
        if (a.path.follow_up) path["follow_up"] = true;
        out["path"] = std::move(path);
    }
    if (const Object* target = scene.find(a.track); a.track != 0 && target != nullptr) out["track"] = target->name;
    if (a.facing_set && !out.empty()) out["facing"] = to_string(a.facing);
    return out.empty() ? json(nullptr) : out;
}

// What an object has that the document has no words for.
json beyond_words(const Object& o) {
    json out = json::array();
    if (o.type == ObjectType::Bone) out.push_back("bone");
    if (o.skin.bound()) out.push_back("skin");
    if (o.shapes) out.push_back("shape keys");
    if (!o.animation.plays.empty()) out.push_back("clips");
    if (o.animation.ik.target != 0) out.push_back("reach (set_ik)");
    if (std::any_of(o.modifiers.begin(), o.modifiers.end(), [](const Modifier& m) { return !m.uv_seams.empty(); })) out.push_back("uv seams");
    return out;
}

unsigned owned(const Object& o) {
    unsigned axes = 0;
    for (const Relation& r : o.relations) axes |= r.owns();
    return axes;
}

// The face edits of a recipe in the document's words: at the origin, or 'from' where they were made.
json edit_fields(const Recipe& recipe) {
    json out = json::array();
    for (const Recipe::Edit& e : recipe.edits) {
        json entry = json::parse(e.arguments);
        const Transform from = transform_from_matrix(e.placement);
        const bool turned = glm::length(from.rotation) > 1e-4f, moved = glm::length(from.translation) > 1e-5f;
        if (turned || (moved && (entry.contains("at") || entry.contains("within")))) {
            entry["from"] = {{"location", to_json(from.translation)}};
            if (turned) entry["from"]["rotation"] = to_json(from.rotation);
        }
        out.push_back(std::move(entry));
    }
    return out;
}

json make_fields(const Recipe& recipe) {
    const Maker* maker = maker_of_tool(recipe.tool);
    if (maker == nullptr) return nullptr;
    json make = json::parse(recipe.arguments);
    json value = make.contains(maker->argument) ? make[maker->argument] : maker->fallback;
    make.erase(maker->argument);
    make[maker->key] = std::move(value);
    return make;
}

// Fresh builds of recipes, to tell a look that was changed from the one the recipe gives.
class FreshBuilds {
public:
    explicit FreshBuilds(const CommandProcessor& processor) : processor_(processor) {}
    // The object the recipe of `root` makes for `part` ("" for the root itself); null if it cannot say.
    const Object* of(const Object& root, const std::string& part) {
        if (!root.recipe) return nullptr;
        auto& made = made_[root.recipe->tool + root.recipe->arguments];
        if (!made) {
            made = std::make_unique<Made>();
            try {
                made->scene = fresh_build(processor_, *root.recipe, made->root);
            } catch (const std::exception&) {
                made->root = 0;
            }
        }
        if (made->root == 0) return nullptr;
        if (part.empty()) return made->scene.find(made->root);
        for (const Object& o : made->scene.objects()) {
            if (o.recipe_part == part) return &o;
        }
        return nullptr;
    }

private:
    struct Made {
        Scene scene;
        ObjectId root = 0;
    };
    const CommandProcessor& processor_;
    std::map<std::string, std::unique_ptr<Made>> made_;
};

json entry_of(const Scene& scene, const Object& o, FreshBuilds& fresh) {
    json entry = json::object();
    const Object* parent = scene.find(o.parent);
    const bool part = !o.recipe_part.empty() && parent != nullptr && parent->recipe_holds();
    if (o.type == ObjectType::Mesh) {
        const Maker* maker = o.recipe_holds() ? maker_of_tool(o.recipe->tool) : nullptr;
        if (part) {
            // Its parent makes it: only what was changed since is said of it.
            const Object* made = fresh.of(*parent, o.recipe_part);
            if (made == nullptr || material_fields(made->material) != material_fields(o.material)) entry["material"] = material_fields(o.material);
        } else {
            if (maker != nullptr) {
                entry["make"] = make_fields(*o.recipe);
                if (!o.recipe->edits.empty()) entry["edits"] = edit_fields(*o.recipe);
            } else if (o.mesh) {
                entry["mesh"] = {{"kind", o.kind.empty() ? "mesh" : o.kind}, {"triangles", o.mesh->triangle_count()}};
            } else {
                entry["mesh"] = {{"kind", "group"}, {"triangles", 0}};
            }
            const Object* made = maker != nullptr && !maker->look_is_material ? fresh.of(o, "") : nullptr;
            if (o.mesh && (made == nullptr || material_fields(made->material) != material_fields(o.material))) entry["material"] = material_fields(o.material);
        }
        if (!o.modifiers.empty()) entry["modifiers"] = modifier_fields(scene, o);
    } else if (o.type == ObjectType::Light) {
        const Object* made = part ? fresh.of(*parent, o.recipe_part) : nullptr;
        if (made == nullptr || light_fields(made->light) != light_fields(o.light)) entry["light"] = light_fields(o.light);
    } else if (o.type == ObjectType::Camera) {
        entry["camera"] = camera_fields(scene, o);
    }

    const Transform& t = o.transform;
    const unsigned axes = owned(o);
    if (part) {
        const Object* made = fresh.of(*parent, o.recipe_part);
        if (made == nullptr || glm::length(made->transform.translation - t.translation) > 1e-4f) entry["location"] = to_json(t.translation);
        if (made == nullptr || glm::length(made->transform.rotation - t.rotation) > 1e-3f) entry["rotation"] = to_json(t.rotation);
        if (made == nullptr || glm::length(made->transform.scale - t.scale) > 1e-4f) entry["scale"] = to_json(t.scale);
    } else {
        if ((axes & 7u) != 7u) {  // a height a relation gives is not said: [x, y]
            json at = to_json(t.translation);
            // Said for scattered copies: it tells which side of the surface they are on.
            const bool rooted = std::any_of(o.relations.begin(), o.relations.end(), [](const Relation& r) { return r.rooted; });
            if ((axes & 7u) == Relation::kZ && o.parent == 0 && !rooted) at.erase(2);
            entry["location"] = std::move(at);
        }
        glm::vec3 rotation = t.rotation;
        for (const Relation& r : o.relations) {
            if (r.kind != Relation::Kind::On || !r.tilt || r.rooted) continue;
            // Without the lean the surface gives it, which is found again.
            const glm::mat4 turned = glm::mat4_cast(glm::conjugate(r.turn)) * glm::mat4(glm::mat3(t.matrix()));
            rotation = transform_from_matrix(turned).rotation;
        }
        if ((axes & Relation::kTurn) != 0) rotation.z = 0.0f;  // facing decides it
        if (glm::length(rotation) > 1e-4f) entry["rotation"] = to_json(rotation);
        if (glm::length(t.scale - glm::vec3(1.0f)) > 1e-5f) entry["scale"] = to_json(t.scale);
        if (parent != nullptr) entry["parent"] = parent->name;
    }
    if (const json relations = relations_to_json(scene, o); !relations.is_null()) entry.update(relations);
    if (!o.collection.empty() && !(part && parent->collection == o.collection)) entry["collection"] = o.collection;
    if (!o.visible) entry["visible"] = false;
    if (const json animation = animation_fields(scene, o); !animation.is_null()) entry["animation"] = animation;
    return entry;
}

json solved_fields(const Scene& scene, const Object& o) {
    const Bounds b = body_bounds(scene, o);
    const auto mm = [](const glm::vec3& v) {
        json out = json::array();
        for (int a = 0; a < 3; ++a) out.push_back(std::round(static_cast<double>(v[a]) * 1000.0) / 1000.0);
        return out;
    };
    json out = {{"location", mm(world_location(scene, o))}};
    if (!b.empty && b.size() != glm::vec3(0.0f)) {
        out["min"] = mm(b.min);
        out["max"] = mm(b.max);
    }
    return out;
}

// ---- Reading it ----

bool is_material_field(const std::string& key) {
    return key == "color" || key == "roughness" || key == "metallic" || material_quiet_properties().contains(key);
}

// Runs another tool's code within this one, with the same checks of its arguments.
class Runner {
public:
    Runner(const CommandProcessor& processor, Scene& scene) : processor_(processor), scene_(scene) {}

    json operator()(const char* tool, const json& arguments) {
        const CommandSpec* spec = processor_.find(tool);
        if (spec == nullptr) throw std::invalid_argument(std::string("no tool '") + tool + "'");
        if (const std::string problem = check_arguments(spec->input_schema, arguments, spec->quiet_properties); !problem.empty()) throw std::invalid_argument(problem);
        CommandResult result = spec->run(scene_, arguments);
        if (!result.ok) throw std::invalid_argument(result.data.value("error", "it failed"));
        if (spec->makes_object) record_recipe(*spec, scene_, arguments, result.data);
        note(result.data);
        return std::move(result.data);
    }
    void note(const json& data) {
        if (!data.contains("warnings") || !data["warnings"].is_array()) return;
        for (const json& w : data["warnings"]) {
            if (w.is_string() && std::find(warnings.begin(), warnings.end(), w) == warnings.end()) warnings.push_back(w);
        }
    }

    json warnings = json::array();

private:
    const CommandProcessor& processor_;
    Scene& scene_;
};

// An entry as given, put into the one form the rest reads.
void tidy(json& entry) {
    if (!entry.is_object()) throw std::invalid_argument("an entry must be an object of fields, or null to delete the object");
    json look = json::object();
    const auto take_look = [&](json& from) {
        std::vector<std::string> found;
        for (const auto& [key, value] : from.items()) {
            if (is_material_field(key)) found.push_back(key);
        }
        for (const std::string& key : found) {
            look[key] = from[key];
            from.erase(key);
        }
    };
    take_look(entry);
    if (entry.contains("make") && entry["make"].is_object()) {
        json& make = entry["make"];
        if (make.contains("primitive")) {
            make["shape"] = make["primitive"];
            make.erase("primitive");
        }
        if (make.contains("shape") && make["shape"] == json("sphere")) make["shape"] = "uv_sphere";
        const Maker* maker = maker_in(make);
        for (const Maker& m : makers()) {
            if (&m == maker && make[m.key] == json(true) && !m.fallback.is_null()) make[m.key] = m.fallback;
        }
        if (maker != nullptr && maker->look_is_material) {
            if (make.contains("material") && !entry.contains("material")) entry["material"] = make["material"];
            make.erase("material");
            take_look(make);
        }
    }
    if (!look.empty()) {
        json& material = entry["material"];
        if (material.is_string()) material = {{"preset", material}};
        if (material.is_null()) material = json::object();
        if (!material.is_object()) throw std::invalid_argument("'material' must be a preset name or an object of set_material's fields");
        for (const auto& [key, value] : look.items()) {
            if (!material.contains(key)) material[key] = value;
        }
    }
    for (const auto& [key, unused] : entry.items()) {
        if (entry_fields().count(key) != 0) continue;
        std::string hint;
        for (const char* own : {"dimensions", "size", "radius", "depth", "height", "bevel", "points", "profile", "kind", "seed", "segments"}) {
            if (key == own) hint = "; it belongs inside 'make'";
        }
        std::string list;
        for (const std::string& f : entry_fields()) list += (list.empty() ? "" : ", ") + f;
        throw std::invalid_argument("unknown field '" + key + "'" + (hint.empty() ? " (an entry takes " + list + ")" : hint));
    }
    if (entry.contains("at") && entry["at"].is_object() && entry["at"].contains("edge")) entry["at"] = json(entry["at"]["edge"]);
}

// The entries another needs in place before it: what it stands by and what carries it.
std::vector<std::string> targets_of(const json& entry) {
    std::vector<std::string> out;
    const std::function<void(const json&)> add = [&](const json& value) {
        if (value.is_string()) out.push_back(value.get<std::string>());
        else if (value.is_object() && value.contains("object")) add(value["object"]);
        else if (value.is_array()) std::for_each(value.begin(), value.end(), add);
    };
    for (const std::string& key : relation_kinds()) {
        if (entry.contains(key)) add(entry[key]);
    }
    if (entry.contains("parent")) add(entry["parent"]);
    return out;
}

class Applier {
public:
    Applier(const CommandProcessor& processor, Scene& scene, const json& args)
        : processor_(processor), scene_(scene), before_(scene), run_(processor, scene), fresh_(processor) {
        if (args.contains("objects")) {
            if (!args["objects"].is_object()) throw std::invalid_argument("'objects' must be an object of entries by name: {\"Table\": {...}, \"Vase\": {...}}");
            if (args["objects"].size() > kMaxEntries) throw std::invalid_argument("'objects' can have at most " + std::to_string(kMaxEntries) + " entries");
            entries_ = args["objects"];
        }
        if (args.contains("environment")) environment_ = args["environment"];
        const std::string mode = optional_string(args, "mode").value_or("merge");
        if (mode != "merge" && mode != "replace") throw std::invalid_argument("'mode' must be \"merge\" or \"replace\"");
        replace_ = mode == "replace";
        if (args.contains("dry_run") && !args["dry_run"].is_boolean()) throw std::invalid_argument("'dry_run' must be true or false");
        dry_ = args.value("dry_run", false);
        if (replace_ && !args.contains("objects")) throw std::invalid_argument("mode \"replace\" needs 'objects': everything else is deleted");
        if (!args.contains("objects") && environment_.is_null()) throw std::invalid_argument("give 'objects', 'environment' or both");
    }

    CommandResult apply() {
        ops::evaluate_modifiers(scene_);
        for (const auto& [name, unused] : entries_.items()) {
            if (name.empty()) throw std::invalid_argument("an entry needs a name");
        }
        each([&](const std::string&, json& entry) { tidy(entry); });
        resolve_copies();
        remove();
        create();
        // What stands already: what the document says of it, less what is so already.
        each([&](const std::string& name, json& entry) { compare(name, entry); });
        each([&](const std::string& name, json& entry) { shape(name, entry); });
        order();
        each([&](const std::string& name, json& entry) { place(name, entry); });
        each([&](const std::string& name, json& entry) { look(name, entry); });
        ops::evaluate_modifiers(scene_);
        each([&](const std::string& name, json& entry) { relate(name, entry); });
        for (const std::string& name : to_hide_) scene_.find_by_name(name)->visible = false;
        each([&](const std::string& name, json& entry) {
            if (!entry.contains("visible")) return;
            if (!entry["visible"].is_boolean() && !entry["visible"].is_null()) throw std::invalid_argument("'visible' must be true or false");
            object(name).visible = entry["visible"].is_null() || entry["visible"].get<bool>();
        });
        light_up();
        const SolveReport report = solve();
        // Aimed last, at things where they came to stand.
        each([&](const std::string& name, json& entry) {
            if (entry.contains("look_at")) run_("set_transform", {{"name", name}, {"look_at", entry["look_at"]}});
            if (entry.contains("animation")) animate(name, entry["animation"]);
        });
        return result(report);
    }

private:
    Object& object(const std::string& name) { return require_object(scene_, name); }

    // Every entry in order, a problem named with the entry it is in.
    void each(const std::function<void(const std::string&, json&)>& work) {
        const auto one = [&](const std::string& name) {
            json& entry = entries_[name];
            if (entry.is_null()) return;
            try {
                work(name, entry);
            } catch (const std::exception& e) {
                throw std::invalid_argument("'" + name + "': " + e.what() + "; nothing was changed");
            }
        };
        if (!order_.empty()) {
            for (const std::string& name : order_) one(name);
            return;
        }
        std::vector<std::string> names;
        for (const auto& [name, unused] : entries_.items()) names.push_back(name);
        for (const std::string& name : names) one(name);
    }

    // "make": {"copy": "Chair"} is Chair's entry (as given here, over how it is now) with this one's over it.
    json source_entry(const std::string& name, int depth) {
        if (depth > 20) throw std::invalid_argument("'copy' goes round in a circle");
        json base = json::object();
        if (const Object* o = scene_.find_by_name(name)) base = entry_of(scene_, *o, fresh_);
        json given = entries_.contains(name) && entries_[name].is_object() ? entries_[name] : json::object();
        if (base.empty() && given.empty()) throw std::invalid_argument("'copy': there is no '" + name + "'");
        if (const json from = given.contains("make") && given["make"].is_object() && given["make"].contains("copy") ? given["make"]["copy"] : json(); from.is_string()) {
            given["make"].erase("copy");
            overlay(base, source_entry(from.get<std::string>(), depth + 1));
        }
        overlay(base, given);
        json kept = json::object();
        for (const char* key : {"make", "edits", "modifiers", "material", "scale", "light", "camera"}) {
            if (base.contains(key) && !base[key].is_null()) kept[key] = base[key];
        }
        if (!kept.contains("make") && !kept.contains("light") && !kept.contains("camera")) {
            throw std::invalid_argument("'copy': '" + name + "' has no recipe to copy; use duplicate_object");
        }
        return kept;
    }
    static void overlay(json& base, const json& over) {
        for (const auto& [key, value] : over.items()) {
            const bool kind = key == "make" && value.is_object() && maker_in(value) != nullptr;
            const bool fields = key == "make" || key == "material" || key == "light" || key == "camera";
            if (fields && !kind && base.contains(key) && base[key].is_object() && value.is_object()) base[key].update(value);
            else if (fields && key == "make" && value.is_object() && value.empty()) continue;
            else base[key] = value;
        }
    }
    void resolve_copies() {
        std::map<std::string, json> whole;
        each([&](const std::string& name, json& entry) {
            if (!entry.contains("make") || !entry["make"].is_object() || !entry["make"].contains("copy")) return;
            const json from = entry["make"]["copy"];
            if (!from.is_string()) throw std::invalid_argument("'copy' must name the object to copy");
            if (from == name) throw std::invalid_argument("it cannot be a copy of itself");
            json base = source_entry(from.get<std::string>(), 0);
            json own = entry;
            own["make"].erase("copy");
            overlay(base, own);
            whole[name] = std::move(base);
        });
        for (auto& [name, entry] : whole) {
            tidy(entry);
            entries_[name] = std::move(entry);
        }
    }

    void remove() {
        std::unordered_set<ObjectId> going;
        for (const auto& [name, entry] : entries_.items()) {
            if (!entry.is_null()) continue;
            const Object* o = scene_.find_by_name(name);
            if (o == nullptr) throw std::invalid_argument("'" + name + "' cannot be deleted: there is no such object; nothing was changed");
            going.insert(o->id);
        }
        if (replace_) {
            for (const Object& o : scene_.objects()) {
                const Object* parent = scene_.find(o.parent);
                const bool part = !o.recipe_part.empty() && parent != nullptr && entries_.contains(parent->name);
                const bool hair = o.kind == "hair" && parent != nullptr && entries_.contains(parent->name);
                if (!entries_.contains(o.name) && !part && !hair) going.insert(o.id);
            }
        }
        // The parts a recipe made go with it.
        for (const Object& o : before_.objects()) {
            if (!o.recipe_part.empty() && going.count(o.parent) != 0 && !(entries_.contains(o.name) && !entries_[o.name].is_null())) going.insert(o.id);
        }
        for (const Object& o : before_.objects()) {
            if (going.count(o.id) == 0) continue;
            if (o.recipe_part.empty() || going.count(o.parent) == 0) deleted_.push_back(o.name);
            scene_.remove(o.id);
        }
    }

    // A generator's look is among its arguments: a preset and a color of the entry's material go there.
    void look_to_make(const Maker& maker, json& entry) {
        if (maker.look_is_material || !entry.contains("material") || entry["material"].is_null()) return;
        const std::string kind = maker.key;
        json fields = entry["material"].is_string() ? json{{"preset", entry["material"]}} : entry["material"];
        if (!fields.is_object()) throw std::invalid_argument("'material' must be a preset name or an object of set_material's fields");
        if (kind == "tree") throw std::invalid_argument("a tree's look is 'trunk_color' and 'leaf_color' in its 'make'; its crown is '<name> crown'");
        if (kind != "furniture") return;  // one part: set_material does it
        for (const auto& [key, unused] : fields.items()) {
            if (key != "preset" && key != "color") return;  // more than its maker takes: on its main part
        }
        json& make = entry["make"];
        if (!make.is_object()) make = json::object();
        if (fields.contains("preset")) make["material"] = fields["preset"];
        if (fields.contains("color")) make["color"] = fields["color"];
        entry.erase("material");
    }

    // The create tool's arguments of a 'make' that names its kind.
    static json maker_arguments(const Maker& maker, json make) {
        json value = make[maker.key];
        make.erase(maker.key);
        for (const char* own : {"name", "location", "rotation", "scale"}) {
            if (std::string(own) != maker.argument && make.contains(own)) throw std::invalid_argument(std::string("'") + own + "' goes beside 'make', not inside it");
        }
        for (auto it = make.begin(); it != make.end();) it = it->is_null() ? make.erase(it) : std::next(it);
        make[maker.argument] = std::move(value);
        return make;
    }

    static json place_of(const json& value) {  // [x, y] or [x, y, z]
        if (!value.is_array() || value.size() < 2 || value.size() > 3 || !std::all_of(value.begin(), value.end(), [](const json& v) { return v.is_number(); })) {
            throw std::invalid_argument("'location' must be [x, y] or [x, y, z]");
        }
        return value.size() == 3 ? value : json{value[0], value[1], 0.0};
    }

    void create() {
        each([&](const std::string& name, json& entry) {
            if (scene_.find_by_name(name) != nullptr) return;
            const bool made = entry.contains("make") && entry["make"].is_object();
            const Maker* maker = made ? maker_in(entry["make"]) : nullptr;
            const bool light = entry.contains("light") && entry["light"].is_object(), camera = entry.contains("camera") && entry["camera"].is_object();
            if (maker == nullptr && !light && !camera) return;  // perhaps a part of another one: seen after all are made
            json place = json::object();
            for (const char* key : {"rotation", "scale"}) {
                if (entry.contains(key) && !entry[key].is_null()) place[key] = entry[key];
            }
            if (entry.contains("location") && !entry["location"].is_null()) place["location"] = place_of(entry["location"]);
            json arguments;
            const char* tool = light ? "create_light" : "create_camera";
            if (maker != nullptr) {
                look_to_make(*maker, entry);
                arguments = maker_arguments(*maker, entry["make"]);
                tool = maker->tool;
            } else {
                arguments = light ? entry["light"] : entry["camera"];
                if (camera && arguments.contains("focus_on")) {  // may not be there yet
                    late_focus_[name] = arguments["focus_on"];
                    arguments.erase("focus_on");
                }
                if (camera && arguments.value("active", true) == false) arguments["active"] = false;
            }
            arguments.update(place);
            arguments["name"] = name;
            const json result = run_(tool, arguments);
            const std::string got = result.at("created").at("name").get<std::string>();
            if (got != name) throw std::invalid_argument("the name is taken by a part of another object");
            created_.push_back(name);
            if (maker != nullptr && entry.contains("edits") && !entry["edits"].is_null()) rebuild(name, entry);
            for (const char* key : {"make", "edits", "light", "rotation", "scale"}) entry.erase(key);
            entry.erase("camera");
            if (!entry.contains("parent") || entry["parent"].is_null()) entry.erase("location");  // else it is in the parent's space
        });
    }

    void rebuild(const std::string& name, const json& entry) {
        Object& o = object(name);
        const json* edits = entry.contains("edits") ? &entry["edits"] : nullptr;
        static const json none = json::array();
        if (edits != nullptr && edits->is_null()) edits = &none;
        if (edits != nullptr && !edits->is_array()) throw std::invalid_argument("'edits' must be a list of edit_faces' arguments");
        json make = entry.value("make", json::object());
        const Maker* maker = make.is_object() ? maker_in(make) : nullptr;
        std::string tool;
        json arguments;
        if (maker != nullptr) {
            tool = maker->tool;
            arguments = maker_arguments(*maker, make);
        } else {
            if (!make.is_object()) throw std::invalid_argument("'make' must be an object such as {\"shape\": \"box\", \"dimensions\": [1, 1, 1]}");
            if (!o.recipe_holds() || (maker = maker_of_tool(o.recipe->tool)) == nullptr) {
                throw std::invalid_argument("it was not made by a recipe that could be changed: name a kind in 'make' (shape, furniture, lathe, ...) to make it anew");
            }
            tool = o.recipe->tool;
            arguments = json::parse(o.recipe->arguments);
            for (const auto& [key, value] : make.items()) {
                if (value.is_null()) arguments.erase(key);
                else arguments[key] = value;
            }
        }
        if (edits != nullptr) {
            for (const json& edit : *edits) {
                if (!edit.is_object()) throw std::invalid_argument("each of 'edits' must be an object of edit_faces' arguments");
                json checked = edit;
                checked.erase("from");
                checked["name"] = name;
                if (const std::string problem = check_arguments(processor_.find("edit_faces")->input_schema, checked); !problem.empty()) throw std::invalid_argument(problem);
                if (edit.contains("name")) throw std::invalid_argument("an edit has no 'name': it is of the entry's object");
            }
        }
        const ObjectId id = o.id;
        run_.note(rebuild_object(processor_, scene_, id, tool, arguments, edits).data);
    }

    // Leaves in an entry only what differs from how its object is; in replace mode what the entry does
    // not say is put back to its default.
    void compare(const std::string& name, json& entry) {
        Object* o = scene_.find_by_name(name);
        if (o == nullptr) throw std::invalid_argument("there is no such object yet: give it 'make' (or 'light' or 'camera') to create it");
        if (is_new(name)) return;
        if (const Maker* maker = o->recipe_holds() ? maker_of_tool(o->recipe->tool) : nullptr;
            entry.contains("make") && entry["make"].is_object() && maker_in(entry["make"]) != nullptr) {
            look_to_make(*maker_in(entry["make"]), entry);
        } else if (maker != nullptr) {
            look_to_make(*maker, entry);
        }
        const json now = entry_of(scene_, *o, fresh_);
        if (replace_) {
            for (const auto& [key, unused] : now.items()) {
                if (!entry.contains(key) && key != "make" && key != "mesh" && key != "light" && key != "camera") entry[key] = nullptr;
            }
        }
        if (entry.contains("mesh")) {
            if (now.contains("mesh") ? entry["mesh"] != now["mesh"] : !entry["mesh"].is_null()) {
                throw std::invalid_argument("'mesh' is fixed data that can only be read here: import a mesh, or give 'make'");
            }
            entry.erase("mesh");
        }
        if (entry.contains("make") && entry["make"].is_object() && maker_in(entry["make"]) == nullptr && now.contains("make")) {
            json whole = now["make"];
            for (const auto& [key, value] : entry["make"].items()) {
                if (value.is_null()) whole.erase(key);
                else whole[key] = value;
            }
            if (whole == now["make"]) entry.erase("make");
        } else if (!replace_ && entry.contains("make") && entry["make"].is_object() && now.contains("make")) {
            // Its own kind named again: the arguments not given stay. Another shape or piece of furniture is made anew.
            const Maker *said = maker_in(entry["make"]), *had = maker_in(now["make"]);
            const bool named = said != nullptr && (std::string(said->key) == "shape" || std::string(said->key) == "furniture");
            if (said != nullptr && said == had && (!named || entry["make"][said->key] == now["make"][said->key])) {
                json whole = now["make"];
                whole.update(entry["make"]);
                entry["make"] = std::move(whole);
            }
        }
        for (const char* key : {"material", "light", "camera"}) {  // field by field
            if (!entry.contains(key) || !entry[key].is_object() || !now.contains(key)) continue;
            if (replace_ && std::string(key) == "material" && entry[key] != now[key]) continue;
            json changed = json::object();
            for (const auto& [field, value] : entry[key].items()) {
                if (!now[key].contains(field) || now[key][field] != value) changed[field] = value;
            }
            if (changed.empty()) entry.erase(key);
            else entry[key] = std::move(changed);
        }
        const auto differs = [&](const char* key) { return entry.contains(key) && entry[key] != now.value(key, json()); };
        const bool elsewhere = differs("on") || differs("inside"), others = differs("between");
        for (auto it = entry.begin(); it != entry.end();) {
            const std::string& key = it.key();
            // Said anew with what it goes with.
            const bool with = (elsewhere && (key == "at" || key == "tilt" || key == "gap")) || (others && key == "t");
            const bool same = !with && (now.contains(key) ? now[key] == *it : it->is_null());
            it = same || it.key() == "solved" ? entry.erase(it) : std::next(it);
        }
        if (!entry.empty()) changed_.push_back(name);
    }

    void shape(const std::string& name, json& entry) {
        if (!entry.contains("make") && !entry.contains("edits")) return;
        if (entry.contains("make") && entry["make"].is_null()) throw std::invalid_argument("'make' cannot be taken away: null for the whole entry deletes the object");
        rebuild(name, entry);
    }

    // Entries after the ones they stand by.
    void order() {
        std::set<std::string> done, open;
        const std::function<void(const std::string&)> visit = [&](const std::string& name) {
            if (!entries_.contains(name) || entries_[name].is_null() || done.count(name) != 0 || !open.insert(name).second) return;
            for (const std::string& target : targets_of(entries_[name])) visit(target);
            done.insert(name);
            order_.push_back(name);
        };
        for (const auto& [name, unused] : entries_.items()) visit(name);
    }

    bool is_new(const std::string& name) const { return std::find(created_.begin(), created_.end(), name) != created_.end(); }

    static bool has_rest(const Object& o) {
        return std::any_of(o.relations.begin(), o.relations.end(), [](const Relation& r) { return r.kind == Relation::Kind::On || r.kind == Relation::Kind::Inside; });
    }

    void place(const std::string& name, json& entry) {
        // Relations that end, before the place that may take over from them.
        for (const std::string& kind : relation_kinds()) {
            if (!entry.contains(kind) || !entry[kind].is_null()) continue;
            Object& o = object(name);
            std::erase_if(o.relations, [&](const Relation& r) { return kind == (r.rooted ? "rooted" : word(r.kind)); });
            if (o.relations.empty()) o.nudge = glm::vec3(0.0f);
            entry.erase(kind);
        }
        if (entry.contains("parent")) {
            run_("set_parent", {{"names", {name}}, {"parent", entry["parent"]}, {"keep_transform", !entry.contains("location") && !is_new(name)}});
        }
        if (entry.contains("collection")) run_("set_collection", {{"names", {name}}, {"collection", entry["collection"].is_null() ? json("") : entry["collection"]}});
        Object& o = object(name);
        const unsigned axes = owned(o);
        if (entry.contains("location")) {
            glm::vec3 to(0.0f);
            if (!entry["location"].is_null()) {
                const json given = place_of(entry["location"]);
                for (int a = 0; a < 3; ++a) to[a] = given[static_cast<std::size_t>(a)].get<float>();
                if (entry["location"].size() == 2) to.z = o.transform.translation.z;
            }
            if (!std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z)) throw std::invalid_argument("'location' must be finite");
            if ((axes & 7u) == 0) {
                o.transform.translation = to;
            } else {  // a relation's axes are the world's, and stay its own
                glm::vec3 by = glm::vec3(scene_.parent_matrix(o) * glm::vec4(to, 1.0f)) - world_location(scene_, o);
                for (int a = 0; a < 3; ++a) by[a] = (axes & (1u << a)) != 0 ? 0.0f : by[a];
                move_world(scene_, o, by);
            }
        }
        if (entry.contains("rotation")) {
            const glm::vec3 to = entry["rotation"].is_null() ? glm::vec3(0.0f) : *optional_vec3(entry, "rotation");
            const float z = o.transform.rotation.z;
            o.transform.rotation = to;
            if ((axes & Relation::kTurn) != 0) o.transform.rotation.z = z;
        }
        if (entry.contains("scale")) {
            json arguments = {{"scale", entry["scale"].is_null() ? json{1.0, 1.0, 1.0} : entry["scale"]}};
            apply_transform_args(o.transform, arguments);
        }
    }

    static std::string word(Relation::Kind kind) {
        switch (kind) {
            case Relation::Kind::On: return "on";
            case Relation::Kind::Inside: return "inside";
            case Relation::Kind::Against: return "against";
            case Relation::Kind::Beside: return "beside";
            case Relation::Kind::Between: return "between";
            case Relation::Kind::Align: return "aligned";
            case Relation::Kind::Facing: return "facing";
        }
        return "";
    }

    void look(const std::string& name, json& entry) {
        if (entry.contains("material")) {
            Object& o = object(name);
            const Material old = o.material;
            json fields = entry["material"].is_string() ? json{{"preset", entry["material"]}} : entry["material"];
            if (!fields.is_null() && !fields.is_object()) throw std::invalid_argument("'material' must be a preset name or an object of set_material's fields");
            if (o.type != ObjectType::Mesh) throw std::invalid_argument("a light or camera has no material");
            if (fields.is_null() || (replace_ && std::find(changed_.begin(), changed_.end(), name) != changed_.end())) {
                o.material = Material{};
                o.material.base_color = glm::vec3(0.6038f);
                const Object* parent = scene_.find(o.parent);
                const Object* made = !o.recipe_part.empty() && parent != nullptr ? fresh_.of(*parent, o.recipe_part) : o.recipe_holds() ? fresh_.of(o, "") : nullptr;
                if (made != nullptr) o.material = made->material;
            }
            if (fields.is_object() && !fields.empty()) {
                // A picture it already shows is kept, not read again: it may be inside the scene file only.
                for (const auto& [key, slot] : {std::pair{"image", &Material::image}, std::pair{"normal_map", &Material::normal_map},
                                                std::pair{"roughness_map", &Material::roughness_map}, std::pair{"metallic_map", &Material::metallic_map},
                                                std::pair{"occlusion_map", &Material::occlusion_map}, std::pair{"emission_map", &Material::emission_map}}) {
                    if (!(old.*slot) || !fields.contains(key) || fields[key] != json((old.*slot)->source)) continue;
                    o.material.*slot = old.*slot;
                    if (std::string(key) == "image") o.material.image_tint = old.image_tint;
                    fields.erase(key);
                }
                if (!fields.empty()) run_("set_material", {{"names", {name}}, {"material", fields}});
            }
        }
        if (entry.contains("light")) {
            json fields = entry["light"];
            if (!fields.is_object()) throw std::invalid_argument("'light' must be an object of create_light's settings");
            fields["name"] = name;
            run_("set_light", fields);
        }
        if (late_focus_.count(name) != 0) entry["camera"] = {{"focus_on", late_focus_[name]}};
        if (entry.contains("camera")) {
            json fields = entry["camera"];
            if (!fields.is_object()) throw std::invalid_argument("'camera' must be an object of create_camera's settings");
            fields["name"] = name;
            run_("set_camera", fields);
        }
        if (entry.contains("modifiers")) {
            const json list = entry["modifiers"].is_null() ? json::array() : entry["modifiers"];
            if (!list.is_array()) throw std::invalid_argument("'modifiers' must be the whole list, each with its 'type' and settings as in add_modifier");
            object(name).modifiers.clear();
            object(name).evaluated.reset();
            for (const json& given : list) {
                if (!given.is_object()) throw std::invalid_argument("each of 'modifiers' must be an object with a 'type'");
                json arguments = given;
                if (arguments.contains("name")) arguments["modifier_name"] = arguments["name"];
                arguments["name"] = name;
                const bool enabled = arguments.value("enabled", json(true)) != json(false);
                arguments.erase("enabled");
                const bool boolean = arguments.value("type", json()) == json("boolean");
                if (boolean) {  // hidden at the end: what stands by it needs to see it until then
                    if (arguments.value("hide_object", json(true)) != json(false) && arguments.contains("object") && arguments["object"].is_string()) {
                        to_hide_.push_back(arguments["object"].get<std::string>());
                    }
                    arguments["hide_object"] = false;
                }
                run_("add_modifier", arguments);
                if (!enabled) object(name).modifiers.back().enabled = false;
            }
        }
    }

    void relate(const std::string& name, json& entry) {
        if (entry.contains("rooted")) {  // where it stands, as scatter_objects put it
            json notes = json::array();
            keep_relation(scene_, object(name).id, read_rooted(scene_, entry["rooted"]), notes);
            run_.note({{"warnings", notes}});
        }
        json arguments = json::object();
        const bool rest = entry.contains("on") || entry.contains("inside") || entry.contains("at") || entry.contains("tilt") || entry.contains("gap");
        if (rest) {
            // What it rests on, how and where, is one relation: the whole of it is given again.
            const json now = relations_to_json(scene_, object(name));
            const bool elsewhere = entry.contains("on") || entry.contains("inside");
            for (const char* key : {"on", "inside", "at", "tilt", "gap"}) {
                const bool target = std::string(key) == "on" || std::string(key) == "inside";
                if (entry.contains(key)) {
                    if (!entry[key].is_null()) arguments[key] = entry[key];
                } else if (now.is_object() && now.contains(key) && !elsewhere && (target || has_rest(object(name)))) {
                    arguments[key] = now[key];
                }
            }
            if (elsewhere) std::erase_if(object(name).relations, [](const Relation& r) { return r.kind == Relation::Kind::On || r.kind == Relation::Kind::Inside; });
        }
        for (const char* key : {"against", "beside", "between", "t", "facing"}) {
            if (entry.contains(key) && !entry[key].is_null()) arguments[key] = entry[key];
        }
        if (arguments.contains("t") && !arguments.contains("between")) {
            const json now = relations_to_json(scene_, object(name));
            if (now.is_object() && now.contains("between")) arguments["between"] = now["between"];
        }
        if (entry.contains("nudge")) {
            if (!entry["nudge"].is_null()) arguments["nudge"] = entry["nudge"];
            else if (!object(name).relations.empty()) arguments["nudge"] = {0.0, 0.0, 0.0};
        }
        if (!arguments.empty()) {
            arguments["names"] = {name};
            run_("set_relations", arguments);
        }
        if (entry.contains("aligned")) {
            std::erase_if(object(name).relations, [](const Relation& r) { return r.kind == Relation::Kind::Align; });
            if (!entry["aligned"].is_array()) throw std::invalid_argument("'aligned' must be a list of {\"object\", \"axes\", \"side\"}");
            for (const json& a : entry["aligned"]) {
                if (!a.is_object() || !a.contains("object") || !a.contains("axes") || !a["axes"].is_string()) throw std::invalid_argument("each of 'aligned' must be {\"object\", \"axes\", \"side\"}, axes such as \"xz\"");
                json axes = json::array();
                for (const char c : a["axes"].get<std::string>()) axes.push_back(std::string(1, c));
                run_("align_objects", {{"names", {name}}, {"to", a["object"]}, {"axes", axes}, {"side", a.value("side", json("center"))}});
            }
        }
    }

    void light_up() {
        if (environment_.is_null()) return;
        if (!environment_.is_object()) throw std::invalid_argument("'environment' must be an object of set_environment's settings");
        const json now = environment_fields(scene_.environment()), fallback = environment_fields(Environment{});
        json changes = json::object();
        for (const auto& [key, value] : environment_.items()) {
            const json wanted = value.is_null() ? fallback.value(key, json()) : value;
            if (wanted.is_null() && !fallback.contains(key)) throw std::invalid_argument("environment '" + key + "' has no default to go back to");
            if (!now.contains(key) || now[key] != wanted) changes[key] = wanted;
        }
        if (replace_) {
            for (const auto& [key, value] : fallback.items()) {
                if (!environment_.contains(key) && now.value(key, json()) != value) changes[key] = value;
            }
        }
        if (changes.empty()) return;
        try {
            run_("set_environment", changes);
        } catch (const std::exception& e) {
            throw std::invalid_argument("'environment': " + std::string(e.what()) + "; nothing was changed");
        }
        environment_changed_ = true;
    }

    void animate(const std::string& name, const json& given) {
        {
            Object& o = object(name);
            o.animation.location.clear();
            o.animation.rotation.clear();
            o.animation.scale.clear();
            o.animation.path = PathMotion{};
            o.animation.track = 0;
        }
        if (given.is_null()) return;
        if (!given.is_object()) throw std::invalid_argument("'animation' must be {\"keys\", \"path\", \"track\", \"facing\"}");
        for (const auto& [key, unused] : given.items()) {
            if (key != "keys" && key != "path" && key != "track" && key != "facing") {
                throw std::invalid_argument("unknown 'animation' field '" + key + "' (it takes keys, path, track and facing)");
            }
        }
        if (given.contains("keys")) {
            if (!given["keys"].is_array()) throw std::invalid_argument("'keys' must be a list of set_keyframe's arguments");
            for (json key : given["keys"]) {
                if (!key.is_object()) throw std::invalid_argument("each of 'keys' must be an object with a 'time'");
                key["name"] = name;
                run_("set_keyframe", key);
            }
        }
        if (given.contains("path")) {
            json path = given["path"];
            if (!path.is_object()) throw std::invalid_argument("'path' must be an object of follow_path's arguments");
            path["name"] = name;
            if (given.contains("facing")) path["facing"] = given["facing"];
            run_("follow_path", path);
        }
        if (given.contains("track")) {
            json track = {{"names", {name}}, {"target", given["track"]}};
            if (given.contains("facing")) track["facing"] = given["facing"];
            run_("track_object", track);
        }
    }

    SolveReport solve() {
        ops::evaluate_modifiers(scene_);
        // The scene before, with the new objects in it as they were before anything was said of where they
        // stand: the solver takes objects it does not know for copies and lets go of their relations.
        Scene reference = before_;
        for (const Object& o : scene_.objects()) {
            if (before_.find(o.id) != nullptr) continue;
            Object made = o;
            made.relations.clear();
            made.nudge = glm::vec3(0.0f);
            reference.objects_for_update().push_back(std::move(made));
        }
        return solve_relations(scene_, reference);
    }

    CommandResult result(const SolveReport& report) {
        ops::evaluate_modifiers(scene_);
        json out = json::object();
        const auto list = [](const std::vector<std::string>& names) {
            json shown = json::array();
            for (std::size_t i = 0; i < names.size() && i < 2 * kListed; ++i) shown.push_back(names[i]);
            if (names.size() > 2 * kListed) shown.push_back("... and " + std::to_string(names.size() - 2 * kListed) + " more");
            return shown;
        };
        if (!created_.empty()) out["created"] = list(created_);
        if (!changed_.empty()) out["changed"] = list(changed_);
        if (!deleted_.empty()) out["deleted"] = list(deleted_);
        if (environment_changed_) out["environment"] = "changed";
        json placed = json::object();
        for (const std::vector<std::string>* names : {&created_, &changed_}) {
            for (const std::string& name : *names) {
                const Object* o = scene_.find_by_name(name);
                if (o != nullptr && placed.size() < kListed) placed[name] = solved_fields(scene_, *o);
            }
        }
        if (!placed.empty()) out["placed"] = std::move(placed);
        if (!report.followed.empty()) out["followed"] = list(report.followed);
        if (!report.notes.empty()) out["relations_ended"] = list(report.notes);
        json warnings = std::move(run_.warnings);
        for (const std::string& w : report.warnings) warnings.push_back(w);
        while (warnings.size() > 30) warnings.erase(warnings.size() - 1);
        if (!warnings.empty()) out["warnings"] = std::move(warnings);
        const bool same = created_.empty() && changed_.empty() && deleted_.empty() && !environment_changed_;
        if (same) out["message"] = "the scene is already as the document says";
        if (dry_) out["dry_run"] = "nothing was changed: this is what would happen";
        CommandResult r = CommandResult::success(std::move(out));
        r.unchanged = same || dry_;
        return r;
    }

    const CommandProcessor& processor_;
    Scene& scene_;
    const Scene before_;
    Runner run_;
    FreshBuilds fresh_;
    json entries_ = json::object();
    json environment_;
    bool replace_ = false, dry_ = false, environment_changed_ = false;
    std::vector<std::string> order_, created_, changed_, deleted_, to_hide_;
    std::map<std::string, json> late_focus_;
};

// The picture asked for with 'capture', drawn of the scene as it now is; its warnings join the others.
void add_picture(const CommandProcessor& processor, Scene& scene, const json& capture, CommandResult& result) {
    const CommandSpec* spec = processor.find("capture_view");
    if (spec == nullptr) return;
    json arguments = capture.is_object() ? capture : json::object();
    if (!arguments.contains("view") && !arguments.contains("camera")) arguments["view"] = scene.active_camera() != nullptr && !arguments.contains("focus") ? "camera" : "perspective";
    CommandResult picture;
    try {
        picture = spec->run(scene, arguments);
    } catch (const std::exception& e) {
        picture = CommandResult::failure(e.what());
    }
    if (!picture.ok) {  // what was applied stands
        result.data["picture"] = "none: " + picture.data.value("error", "it could not be drawn");
        return;
    }
    result.images = std::move(picture.images);
    result.data["picture"] = picture.data.value("view", json("drawn"));
    if (!picture.data.contains("warnings") || !picture.data["warnings"].is_array()) return;
    json& warnings = result.data["warnings"];
    if (!warnings.is_array()) warnings = json::array();
    for (json& w : picture.data["warnings"]) {
        if (std::find(warnings.begin(), warnings.end(), w) == warnings.end()) warnings.push_back(std::move(w));
    }
    if (warnings.empty()) result.data.erase("warnings");
}

}  // namespace

json scene_document(const CommandProcessor& processor, Scene& scene, const std::vector<ObjectId>* only, bool solved, json* beyond) {
    ops::evaluate_modifiers(scene);
    FreshBuilds fresh(processor);
    json objects = json::object();
    for (const Object& o : scene.objects()) {
        const bool asked = only != nullptr;
        if (asked && std::find(only->begin(), only->end(), o.id) == only->end()) continue;
        json entry = entry_of(scene, o, fresh);
        // An untouched part follows from its parent's recipe; hair is grown again with grow_hair.
        const Object* parent = scene.find(o.parent);
        if (entry.empty() && !asked && !o.recipe_part.empty() && parent != nullptr) continue;
        if (beyond != nullptr) {
            if (json more = beyond_words(o); !more.empty()) (*beyond)[o.name] = std::move(more);
        }
        if (solved) entry["solved"] = solved_fields(scene, o);
        objects[o.name] = std::move(entry);
    }
    json document = {{"objects", std::move(objects)}};
    if (only == nullptr) document["environment"] = environment_fields(scene.environment());
    return document;
}

void register_document_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "apply_scene";
        c.description =
            "Build or change any part of the scene in one call by describing it: every object by name with how it is made, its "
            "material and what it stands on, against or beside. New names are created, existing ones get only the fields you give, "
            "null deletes. This is the main tool: put a whole room or product in one call, and later changes too "
            "({\"Table\": {\"make\": {\"dimensions\": [1.6, 0.9, 0.95]}}} makes the table taller and everything on it follows). All or "
            "nothing, one undo step. The result gives where each object came to stand, a picture through the scene's camera, and "
            "check_scene's warnings: no capture_view or check_scene is needed after it.\n"
            "An entry's fields:\n"
            "make: the kind and its create tool's arguments: {\"shape\": \"box\", \"dimensions\": [x, y, z], \"bevel\": 0.01} (create_primitive), "
            "{\"furniture\": \"table\", ...}, {\"extrusion\": points, \"height\": 1}, {\"lathe\": profile}, {\"tube\": points, \"radius\": 0.02}, "
            "{\"text\": \"HELLO\", \"size\": 0.3}, {\"tree\": \"pine\", \"height\": 5}, {\"rock\": size}, {\"backdrop\": width}, or {\"copy\": \"Chair\"} for another like it. "
            "On an existing object only the arguments given change, and the kind can be left out.\n"
            "light, camera: instead of make, create_light's or create_camera's settings: {\"light\": {\"type\": \"area\", \"power\": 60}}; aim with look_at.\n"
            "material: a preset name, or set_material's fields with 'preset'; only the fields given change.\n"
            "on, at, inside, against, beside, between, facing, tilt, gap, nudge: as in set_relations; they give the height, so say \"on\" "
            "for everything that rests on something (\"ground\" for z = 0) and leave z out of location: [x, y].\n"
            "location, rotation, scale: as in set_transform, for what no relation decides; relative to 'parent' if it has one.\n"
            "modifiers: the whole list, each with its type and add_modifier's settings. edits: the whole list of edit_faces' arguments, "
            "with places as if the object stood unturned at the origin.\n"
            "parent, collection, visible; animation: {\"keys\": [set_keyframe's arguments], \"path\": follow_path's, \"track\": name}.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "objects": {"type": "object", "description": "Entries by name, e.g. {\"Floor\": {\"make\": {\"shape\": \"box\", \"dimensions\": [5, 4, 0.1]}, \"material\": \"oak\", \"location\": [0, 0, -0.05]}, \"Table\": {\"make\": {\"furniture\": \"table\"}, \"material\": \"walnut\", \"on\": \"Floor\", \"location\": [0, 1]}, \"Vase\": {\"make\": {\"lathe\": [[0, 0], [0.05, 0], [0.07, 0.1], [0.03, 0.22]]}, \"material\": {\"color\": \"#2f5d8a\", \"roughness\": 0.2}, \"on\": \"Table\", \"at\": [0.3, 0.5]}, \"Old chair\": null}."},
                "environment": {"type": "object", "description": "set_environment's settings to change."},
                "mode": {"type": "string", "enum": ["merge", "replace"], "description": "merge (default) changes only what is listed. replace makes the scene exactly this document: objects not listed are deleted, fields not given go back to their default."},
                "capture": {"type": ["boolean", "object"], "description": "The picture: capture_view's arguments, e.g. {\"view\": \"perspective\", \"focus\": [\"Desk\"]}; false for none. Default: the scene's camera, or perspective."},
                "dry_run": {"type": "boolean", "description": "Work it out and report without changing the scene. Default false."}
            },
            "additionalProperties": false
        })");
        c.destructive = true;
        c.solves = true;
        c.run = [&processor](Scene& scene, const json& args) {
            const json capture = args.value("capture", json(true));
            if (!capture.is_boolean() && !capture.is_object()) throw std::invalid_argument("'capture' must be true, false or an object of capture_view's arguments");
            if (capture.is_object()) {
                if (const CommandSpec* spec = processor.find("capture_view")) {
                    if (const std::string problem = check_arguments(spec->input_schema, capture, spec->quiet_properties); !problem.empty()) throw std::invalid_argument("'capture': " + problem);
                    if (capture.contains("path") || capture.contains("frame_start") || capture.contains("frame_end")) throw std::invalid_argument("'capture' is one picture; use capture_view for files and frames");
                }
            }
            CommandResult result = Applier(processor, scene, args).apply();
            if (capture != json(false) && !args.value("dry_run", false)) add_picture(processor, scene, capture, result);
            return result;
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "get_scene_document";
        c.description =
            "Read the scene, or some objects, as the document apply_scene takes: how each thing is made, its material and what it "
            "stands on. Change what you want and give only that to apply_scene.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Only these objects."},
                "collection": {"type": "string", "description": "Only the objects in this collection."},
                "solved": {"type": "boolean", "description": "Also where each came to stand, in the world: location and box (min, max). Default false."}
            },
            "additionalProperties": false
        })");
        c.read_only = true;
        c.run = [&processor](Scene& scene, const json& args) {
            const bool filtered = args.contains("names") || args.contains("collection");
            std::vector<ObjectId> only;
            if (filtered) only = target_objects(scene, args);
            if (args.contains("solved") && !args["solved"].is_boolean()) throw std::invalid_argument("'solved' must be true or false");
            constexpr std::size_t kMost = 400;
            json beyond = json::object();
            json document = scene_document(processor, scene, filtered ? &only : nullptr, args.value("solved", false), &beyond);
            if (document["objects"].size() > kMost) {
                const std::size_t count = document["objects"].size();
                json first = json::object();
                for (const auto& [name, entry] : document["objects"].items()) {
                    if (first.size() < kMost) first[name] = entry;
                }
                document["objects"] = std::move(first);
                document["truncated"] = "only " + std::to_string(kMost) + " of " + std::to_string(count) + " objects are shown: ask for 'names' or a 'collection'; do not apply this with mode \"replace\"";
            }
            if (!beyond.empty()) document["not_shown"] = std::move(beyond);
            return CommandResult::success(std::move(document));
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
