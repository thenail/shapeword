// create_tree, create_rock, create_furniture and create_backdrop: finished things in one call,
// built by ops/generators from simple shapes and standing on the ground at their location.

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/generators.hpp"

namespace shapeword::detail {
namespace {

json schema(const std::string& text) {
    return json::parse(text);
}

const char* const kStandsOnGround =
    " Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the "
    "floor (or use place_on).";

// Adds the generated parts: the first as the named object at the requested placement, the others
// (and any lamp light) as its children, so they move, scale and scatter together.
CommandResult add_generated(Scene& scene, ops::Generated generated, const json& args, const char* fallback_name) {
    const std::string requested = optional_string(args, "name").value_or(fallback_name);
    if (requested.empty()) throw std::invalid_argument("'name' must not be empty");
    ops::GeneratedPart& first = generated.parts.front();
    Object root;
    root.name = requested;
    root.kind = first.kind;
    root.mesh = std::make_shared<const Mesh>(std::move(first.mesh));
    root.material = first.material;
    apply_transform_args(root.transform, args);
    const ObjectId root_id = scene.add(std::move(root));
    const std::string root_name = scene.find(root_id)->name;

    json parts = json::array();
    for (std::size_t i = 1; i < generated.parts.size(); ++i) {
        ops::GeneratedPart& part = generated.parts[i];
        Object child;
        child.name = root_name + part.suffix;
        child.kind = part.kind;
        child.mesh = std::make_shared<const Mesh>(std::move(part.mesh));
        child.material = part.material;
        child.parent = root_id;
        parts.push_back(scene.find(scene.add(std::move(child)))->name);
    }
    for (const ops::GeneratedLight& lamp : generated.lights) {
        Object light;
        light.type = ObjectType::Light;
        light.kind = "point light";
        light.name = root_name + lamp.suffix;
        light.light.type = LightType::Point;
        light.light.power = lamp.power;
        light.light.color = lamp.color;
        light.transform.translation = lamp.position;
        light.parent = root_id;
        parts.push_back(scene.find(scene.add(std::move(light)))->name);
    }
    json result = {{"created", describe(scene, *scene.find(root_id))}};
    if (!parts.empty()) result["parts"] = parts;
    return CommandResult::success(result);
}

std::uint32_t seed_of(const json& args) {
    const int seed = optional_integer(args, "seed").value_or(1);
    if (seed < 0) throw std::invalid_argument("'seed' must not be negative");
    return static_cast<std::uint32_t>(seed);
}

}  // namespace

void register_generator_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_tree";
        c.description = std::string(
                            "Add a finished tree or bush: a trunk with a leafy crown (the crown is a child "
                            "object named '<name> crown'). Styles: round (a broadleaf tree), pine (tiers of "
                            "branches), low_poly (faceted, for stylized scenes) and bush (a leafy mound without "
                            "a trunk). Different seeds give differently shaped trees: make two or three and "
                            "scatter_objects each for a natural wood.") +
                        kStandsOnGround;
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Tree\"."},
                "style": {"type": "string", "enum": ["round", "pine", "low_poly", "bush"], "description": "Default round."},
                "height": {"type": "number", "description": "Meters from the ground to the top. Default 4 (bush 1)."},
                "seed": {"type": "integer", "minimum": 0, "description": "Picks the shape. Default 1."},
                "trunk_color": {"type": "string", "description": "sRGB hex bark color. Default a brown \"#5b4331\"."},
                "leaf_color": {"type": "string", "description": "sRGB hex leaf color. Default a green that suits the style."},)") +
                                kTransformProperties + R"(
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            ops::TreeOptions options;
            const std::string style = optional_string(args, "style").value_or("round");
            if (style == "round") options.style = ops::TreeStyle::Round;
            else if (style == "pine") options.style = ops::TreeStyle::Pine;
            else if (style == "low_poly") options.style = ops::TreeStyle::LowPoly;
            else if (style == "bush") options.style = ops::TreeStyle::Bush;
            else throw std::invalid_argument("'style' must be one of round, pine, low_poly, bush");
            options.height = optional_number(args, "height").value_or(options.style == ops::TreeStyle::Bush ? 1.0f : 4.0f);
            options.seed = seed_of(args);
            options.trunk_color = optional_color(args, "trunk_color");
            options.leaf_color = optional_color(args, "leaf_color");
            return add_generated(scene, ops::make_tree(options), args, options.style == ops::TreeStyle::Bush ? "Bush" : "Tree");
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_rock";
        c.description = std::string(
                            "Add a natural rock or boulder with a flat base, lumpy and mottled grey. Different "
                            "seeds give different rocks; faceted gives the low-poly look. For a rocky field, "
                            "make a few and scatter_objects them with a scale_range.") +
                        kStandsOnGround;
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Rock\"."},
                "size": {"type": "number", "description": "Meters across the longest side. Default 1; a pebble 0.05, a boulder 2."},
                "faceted": {"type": "boolean", "description": "Low-poly faces instead of a smooth lumpy surface. Default false."},
                "seed": {"type": "integer", "minimum": 0, "description": "Picks the shape. Default 1."},
                "color": {"type": "string", "description": "sRGB hex color. Default grey \"#8c8780\"."},)") +
                                kTransformProperties + R"(
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            ops::RockOptions options;
            options.size = optional_number(args, "size").value_or(1.0f);
            if (args.contains("faceted")) {
                if (!args.at("faceted").is_boolean()) throw std::invalid_argument("'faceted' must be true or false");
                options.faceted = args.at("faceted").get<bool>();
            }
            options.seed = seed_of(args);
            options.color = optional_color(args, "color");
            return add_generated(scene, ops::make_rock(options), args, "Rock");
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_furniture";
        c.description = std::string(
                            "Add a finished piece of furniture with realistic proportions and rounded edges: "
                            "table, chair, stool, bench, bookcase (with shelves), sofa or armchair (frame, cushions "
                            "and legs as parts), crate (an open slatted box: scatter_objects fruit onto it, and make it shallow, height "
                            "0.12, for a market display), table_lamp or floor_lamp (a glowing shade with a warm light inside, "
                            "parts '<name> shade' and '<name> light'). Wooden pieces are wood-patterned. Chairs, "
                            "sofas, armchairs and benches face -Y: turn them with rotation [0, 0, angle]. Change a part's "
                            "look later with set_material.") +
                        kStandsOnGround;
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "kind": {"type": "string", "enum": ["table", "chair", "stool", "bench", "bookcase", "sofa", "armchair", "crate", "table_lamp", "floor_lamp"]},
                "name": {"type": "string", "description": "Object name. Default the kind, e.g. \"Table\"."},
                "dimensions": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                               "description": "[width x, depth y, height z] in meters. Defaults: table [1.6, 0.9, 0.75], chair [0.45, 0.5, 0.9], stool [0.36, 0.36, 0.65], bench [1.4, 0.38, 0.45], bookcase [0.9, 0.32, 1.8], sofa [2, 0.9, 0.82], armchair [0.9, 0.85, 0.8], crate [0.5, 0.35, 0.25], table_lamp [0.3, 0.3, 0.5], floor_lamp [0.4, 0.4, 1.6]."},
                "material": {"type": "string", "enum": )") + material_preset_names_json() + R"(,
                             "description": "A ready-made surface for the main part (the wood, a sofa's frame and cushions, a lamp's base): walnut or pine instead of the default oak-like wood, leather or fabric for a sofa, brass or chrome for a lamp. 'color' given with it tints it."},
                "color": {"type": "string", "description": "sRGB hex main color: the wood, the sofa's fabric, a lamp's base."},
                "accent_color": {"type": "string", "description": "sRGB hex color of sofa or armchair cushions, or a lamp shade."},
                "light": {"type": "boolean", "description": "Lamps: a glowing shade with a light inside. Default true."},)" +
                                kTransformProperties + R"(
            },
            "required": ["kind"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            static const std::pair<const char*, ops::FurnitureKind> kKinds[] = {
                {"table", ops::FurnitureKind::Table},       {"chair", ops::FurnitureKind::Chair},
                {"stool", ops::FurnitureKind::Stool},       {"bench", ops::FurnitureKind::Bench},
                {"bookcase", ops::FurnitureKind::Bookcase}, {"sofa", ops::FurnitureKind::Sofa},
                {"armchair", ops::FurnitureKind::Armchair}, {"crate", ops::FurnitureKind::Crate},
                {"table_lamp", ops::FurnitureKind::TableLamp}, {"floor_lamp", ops::FurnitureKind::FloorLamp}};
            static const char* const kNames[] = {"Table", "Chair", "Stool", "Bench", "Bookcase", "Sofa", "Armchair", "Crate", "Table lamp", "Floor lamp"};
            const std::string kind = required_string(args, "kind");
            ops::FurnitureOptions options;
            const char* fallback = nullptr;
            for (std::size_t i = 0; i < std::size(kKinds); ++i) {
                if (kind == kKinds[i].first) {
                    options.kind = kKinds[i].second;
                    fallback = kNames[i];
                }
            }
            if (!fallback) throw std::invalid_argument("'kind' must be one of table, chair, stool, bench, bookcase, sofa, armchair, crate, table_lamp, floor_lamp");
            options.dimensions = optional_vec3(args, "dimensions");
            options.color = optional_color(args, "color");
            options.accent_color = optional_color(args, "accent_color");
            if (args.contains("light")) {
                if (!args.at("light").is_boolean()) throw std::invalid_argument("'light' must be true or false");
                options.light = args.at("light").get<bool>();
            }
            ops::Generated generated = ops::make_furniture(options);
            if (const std::optional<std::string> preset = optional_string(args, "material")) {
                // The preset replaces the main part's look, and the cushions' too unless they have a
                // color of their own; a color given with it tints it, as on the other tools.
                json look = {{"material", *preset}};
                if (args.contains("color")) look["color"] = args.at("color");
                apply_material_args(generated.parts.front().material, look);
                for (ops::GeneratedPart& part : generated.parts) {
                    if (part.suffix == " cushions" && !options.accent_color) apply_material_args(part.material, look);
                }
            }
            return add_generated(scene, std::move(generated), args, fallback);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_backdrop";
        c.description =
            "Add a seamless photo-studio backdrop: a floor that curves up into a wall at the back (+Y), with no "
            "corner or horizon line behind the subject. Put products on its floor (z = 0 at its location) and "
            "look at them from -Y. Its origin is the middle of its footprint on the ground.";
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Backdrop\"."},
                "width": {"type": "number", "description": "Along X in meters. Default 4."},
                "depth": {"type": "number", "description": "Footprint along Y in meters, floor and curve. Default 3."},
                "height": {"type": "number", "description": "Height of the wall at the back in meters. Default 2.5."},
                "radius": {"type": "number", "description": "Radius of the curve from floor to wall in meters. Default 0.8."},
                "color": {"type": "string", "description": "sRGB hex color. Default light grey \"#dcdcdc\"; a darker or colored backdrop keeps a product from looking washed out."},)") +
                                kTransformProperties + R"(
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            ops::BackdropOptions options;
            options.width = optional_number(args, "width").value_or(options.width);
            options.depth = optional_number(args, "depth").value_or(options.depth);
            options.height = optional_number(args, "height").value_or(options.height);
            options.radius = optional_number(args, "radius").value_or(std::min({options.radius, 0.4f * options.depth, 0.4f * options.height}));
            options.color = optional_color(args, "color");
            return add_generated(scene, ops::make_backdrop(options), args, "Backdrop");
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
