// create_tree, create_rock, create_furniture and create_backdrop: finished things in one call,
// built by ops/generators from simple shapes and standing on the ground at their location.
// grow_hair: grass, fur or hair strands on an object, as its child.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/generators.hpp"
#include "shapeword/ops/hair.hpp"
#include "shapeword/ops/modifiers.hpp"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/matrix.hpp>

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
        child.recipe_part = part.suffix;
        child.recipe_mesh = child.mesh;
        child.parent = root_id;
        parts.push_back(scene.find(scene.add(std::move(child)))->name);
    }
    for (const ops::GeneratedLight& lamp : generated.lights) {
        Object light;
        light.type = ObjectType::Light;
        light.kind = "point light";
        light.name = root_name + lamp.suffix;
        light.recipe_part = lamp.suffix;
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
        c.makes_object = true;
        c.description = std::string(
                            "Add a finished tree or bush: a trunk with a leafy crown (the crown is a child "
                            "object named '<name> crown'). Styles: round (a broadleaf tree), pine (whorls of "
                            "branches with needles), low_poly (faceted, for stylized scenes), bush (leafy down to "
                            "the ground, without a trunk) and houseplant (leafy stems in a pot, for rooms). They "
                            "have real branches and leaves: do not add leaves to them. Different seeds give differently shaped trees: make two or three and "
                            "scatter_objects each for a natural wood.") +
                        kStandsOnGround;
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Tree\"."},
                "style": {"type": "string", "enum": ["round", "pine", "low_poly", "bush", "houseplant"], "description": "Default round."},
                "height": {"type": "number", "description": "Meters from the ground to the top. Default 4 (bush and houseplant 1)."},
                "seed": {"type": "integer", "minimum": 0, "description": "Picks the shape. Default 1."},
                "trunk_color": {"type": "string", "description": "sRGB hex bark color. Default a brown \"#5b4331\"."},
                "leaf_color": {"type": "string", "description": "sRGB hex leaf color. Default a green that suits the style."},
                "bare_trunk": {"type": "number", "minimum": 0, "maximum": 0.8, "description": "pine: share of the height without branches. Default 0.12 (to 5 m) to 0.36 (from 12 m)."},
                "pot_color": {"type": "string", "description": "houseplant: sRGB hex color of the pot. Default terracotta \"#b5623f\"."},)") +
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
            else if (style == "houseplant") options.style = ops::TreeStyle::Houseplant;
            else throw std::invalid_argument("'style' must be one of round, pine, low_poly, bush, houseplant");
            const bool bush = options.style == ops::TreeStyle::Bush, potted = options.style == ops::TreeStyle::Houseplant;
            options.height = optional_number(args, "height").value_or(bush || potted ? 1.0f : 4.0f);
            options.seed = seed_of(args);
            options.trunk_color = optional_color(args, "trunk_color");
            options.leaf_color = optional_color(args, "leaf_color");
            options.pot_color = optional_color(args, "pot_color");
            options.bare_trunk = optional_number(args, "bare_trunk");
            if (options.bare_trunk && options.style != ops::TreeStyle::Pine) throw std::invalid_argument("'bare_trunk' is for style pine");
            if (options.pot_color && !potted) throw std::invalid_argument("'pot_color' is for style houseplant");
            return add_generated(scene, ops::make_tree(options), args, bush ? "Bush" : potted ? "Houseplant" : "Tree");
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_rock";
        c.makes_object = true;
        c.description = std::string(
                            "Add a natural rock or boulder with broken faces and worn edges, lying half in the ground, mottled grey. Different "
                            "seeds give different rocks; faceted gives the low-poly look. For a rocky field, "
                            "make a few and scatter_objects them with a scale_range.") +
                        kStandsOnGround;
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Rock\"."},
                "size": {"type": "number", "description": "Meters across the longest side. Default 1; a pebble 0.05, a boulder 2."},
                "faceted": {"type": "boolean", "description": "Low-poly faces. Default false."},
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
        c.makes_object = true;
        c.description = std::string(
                            "Add a finished piece of furniture: "
                            "table, chair, stool, bench, bookcase, sofa or armchair (frame, cushions "
                            "and legs as parts), lounge_chair (a wooden frame with cushions), "
                            "counter (a kitchen cabinet with worktop), "
                            "curtains (a pair on a rod), cushion, picture (a framed abstract print or your 'image'), "
                            "books (a row), crate (an open slatted box; shallow, height "
                            "0.12, for a market display), table_lamp or floor_lamp (a glowing shade with a warm light inside, "
                            "parts '<name> shade' and '<name> light'). Chairs, "
                            "sofas, armchairs, counters, pictures, curtains and benches face -Y: turn them with rotation [0, 0, angle]. Change a part's "
                            "look later with set_material.") +
                        kStandsOnGround;
        c.input_schema = schema(std::string(R"({
            "type": "object",
            "properties": {
                "kind": {"type": "string", "enum": ["table", "chair", "stool", "bench", "bookcase", "sofa", "armchair", "crate", "table_lamp", "floor_lamp", "lounge_chair", "counter", "curtains", "cushion", "picture", "books"]},
                "name": {"type": "string", "description": "Object name. Default the kind, e.g. \"Table\"."},
                "dimensions": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                               "description": "[width x, depth y, height z] in meters. Defaults: table [1.6, 0.9, 0.75], chair [0.45, 0.5, 0.9], stool [0.36, 0.36, 0.65], bench [1.4, 0.38, 0.45], bookcase [0.9, 0.32, 1.8], sofa [2, 0.9, 0.82], armchair [0.9, 0.85, 0.8], crate [0.5, 0.35, 0.25], table_lamp [0.3, 0.3, 0.5], floor_lamp [0.4, 0.4, 1.6], lounge_chair [0.7, 0.78, 0.8], counter [1.5, 0.62, 0.9] without splashback, curtains [2.2, 0.14, 2.3], cushion [0.45, 0.15, 0.45], picture [0.8, 0.03, 0.55], books [0.3, 0.17, 0.24]."},
                "style": {"type": "string", "enum": ["modern", "simple", "classic"], "description": "table, chair, sofa, armchair: modern (default), classic (turned legs, rolled arms) or simple (straight blocks)."},
                "filled": {"type": "number", "minimum": 0, "maximum": 1, "description": "bookcase: how full of books and ornaments. Default 0; 0.8 looks lived in."},
                "cushions": {"type": "integer", "minimum": 0, "maximum": 12, "description": "sofa, armchair: loose cushions, parts '<name> cushion 1', ... Default 0."},
                "splashback": {"type": "number", "minimum": 0, "maximum": 3, "description": "counter: meters of glazed tiles above it, on a low wall of their own. Default 0."},
                "drawn": {"type": "number", "minimum": 0, "maximum": 1, "description": "curtains: 0 open (default), 1 closed."},
                "image": {"type": "string", "description": "picture: a PNG or JPEG file to frame instead of the abstract print."},
                "seed": {"type": "integer", "minimum": 0, "description": "Picks another arrangement of books, print, cushions or tiles. Default 1."},
                "material": {"type": "string", "enum": )") + material_preset_names_json() + R"(,
                             "description": "Surface of the main part (the wood, a sofa's frame and cushions, a lamp's base): walnut or pine instead of oak, leather or fabric for a sofa, brass for a lamp. 'color' with it tints it."},
                "color": {"type": "string", "description": "sRGB hex main color: wood, fabric, a lamp's base, a counter's doors."},
                "accent_color": {"type": "string", "description": "sRGB hex color of the cushions (a chair gets one), lamp shade, counter's tiles, curtain rod or bookcase's ornaments."},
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
                {"table_lamp", ops::FurnitureKind::TableLamp}, {"floor_lamp", ops::FurnitureKind::FloorLamp},
                {"lounge_chair", ops::FurnitureKind::LoungeChair}, {"counter", ops::FurnitureKind::Counter},
                {"curtains", ops::FurnitureKind::Curtains}, {"cushion", ops::FurnitureKind::Cushion},
                {"picture", ops::FurnitureKind::Picture},   {"books", ops::FurnitureKind::Books}};
            static const char* const kNames[] = {"Table", "Chair", "Stool", "Bench", "Bookcase", "Sofa", "Armchair", "Crate", "Table lamp", "Floor lamp",
                                                 "Lounge chair", "Counter", "Curtains", "Cushion", "Picture", "Books"};
            const std::string kind = required_string(args, "kind");
            ops::FurnitureOptions options;
            const char* fallback = nullptr;
            for (std::size_t i = 0; i < std::size(kKinds); ++i) {
                if (kind == kKinds[i].first) {
                    options.kind = kKinds[i].second;
                    fallback = kNames[i];
                }
            }
            if (!fallback) throw std::invalid_argument("'kind' must be one of table, chair, stool, bench, bookcase, sofa, armchair, crate, table_lamp, floor_lamp, lounge_chair, counter, curtains, cushion, picture, books");
            options.dimensions = optional_vec3(args, "dimensions");
            options.color = optional_color(args, "color");
            options.accent_color = optional_color(args, "accent_color");
            if (args.contains("light")) {
                if (!args.at("light").is_boolean()) throw std::invalid_argument("'light' must be true or false");
                options.light = args.at("light").get<bool>();
            }
            if (const std::optional<std::string> style = optional_string(args, "style")) {
                if (*style == "simple") options.style = ops::FurnitureStyle::Simple;
                else if (*style == "classic") options.style = ops::FurnitureStyle::Classic;
                else if (*style != "modern") throw std::invalid_argument("'style' must be modern, simple or classic");
            }
            const auto only_for = [&](const char* key, std::initializer_list<ops::FurnitureKind> kinds, const char* names) {
                if (args.contains(key) && std::find(kinds.begin(), kinds.end(), options.kind) == kinds.end()) throw std::invalid_argument(std::string("'") + key + "' is for " + names);
            };
            only_for("filled", {ops::FurnitureKind::Bookcase}, "a bookcase");
            only_for("cushions", {ops::FurnitureKind::Sofa, ops::FurnitureKind::Armchair}, "a sofa or armchair");
            only_for("splashback", {ops::FurnitureKind::Counter}, "a counter");
            only_for("drawn", {ops::FurnitureKind::Curtains}, "curtains");
            only_for("image", {ops::FurnitureKind::Picture}, "a picture");
            options.filled = optional_number(args, "filled").value_or(0.0f);
            options.throw_cushions = optional_integer(args, "cushions").value_or(0);
            options.splashback = optional_number(args, "splashback").value_or(0.0f);
            options.drawn = optional_number(args, "drawn").value_or(0.0f);
            options.seed = seed_of(args);
            ops::Generated generated = ops::make_furniture(options);
            if (args.contains("image")) {
                // The picture instead of the print, and none of the print's shapes.
                std::erase_if(generated.parts, [](const ops::GeneratedPart& part) { return part.kind == "print" && part.suffix != " print"; });
                for (ops::GeneratedPart& part : generated.parts) {
                    if (part.suffix == " print") apply_material_args(part.material, {{"image", args.at("image")}, {"image_mapping", "fit"}});
                }
            }
            if (const std::optional<std::string> preset = optional_string(args, "material")) {
                // The preset replaces the main part's look, and the cushions' too unless they have a
                // color of their own; a color given with it tints it, as on the other tools.
                json look = {{"material", *preset}};
                if (args.contains("color")) look["color"] = args.at("color");
                apply_material_args(generated.parts.front().material, look);
                const bool upholstered = options.kind == ops::FurnitureKind::Sofa || options.kind == ops::FurnitureKind::Armchair;
                for (ops::GeneratedPart& part : generated.parts) {
                    if (upholstered && part.suffix == " cushions" && !options.accent_color) apply_material_args(part.material, look);
                }
            }
            return add_generated(scene, std::move(generated), args, fallback);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_backdrop";
        c.makes_object = true;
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
    {
        CommandSpec c;
        c.name = "grow_hair";
        c.description =
            "Grow grass, fur or hair on an object's surface: thousands of thin strands as one child object of kind "
            "'hair' (default name '<target> grass', '<target> fur' or '<target> hair') that moves with it. grass: "
            "folded blades 15 cm long on the parts that face up (a lawn on a plane, a meadow on terrain, moss on a "
            "rock); fur: short dense strands all over (an animal, a rug, a teddy); hair: long fine strands that "
            "hang (a head, a mop, a tassel). Strands are spread evenly by area and the same seed gives the same "
            "strands; growing again with the same name replaces them. Ground of any size: where the limit is too low, grass grows "
            "only where the active camera sees it, dense near and thinner far away, so grow it last. Strands are colored "
            "from 'color' at the root to 'tip_color' at the tip.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "target": {"type": "string", "description": "The object to grow on (a mesh)."},
                "style": {"type": "string", "enum": ["grass", "fur", "hair"], "description": "Default grass."},
                "name": {"type": "string", "description": "Name of the hair object. Default '<target> <style>'."},
                "length": {"type": "number", "description": "Strand length in meters. Default grass 0.15, fur 0.03, hair 0.3."},
                "density": {"type": "number", "description": "Strands per square meter. Default grass 2000, fur 20000, hair 30000."},
                "max_strands": {"type": "integer", "minimum": 1, "maximum": 300000, "description": "Upper limit on the strand count. Default 100000, for grass before a camera 200000."},
                "thickness": {"type": "number", "description": "Meters across a blade or strand at the root. Default grass 0.008, fur 0.0015, hair 0.001."},
                "droop": {"type": "number", "minimum": 0, "maximum": 1, "description": "0 stands straight out, 1 hangs down. Default grass 0.15, fur 0.2, hair 0.6."},
                "curl": {"type": "number", "minimum": 0, "maximum": 1, "description": "0 straight, 1 tight curls. Default 0."},
                "clump": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much neighboring tips gather into tufts or locks. Default 0 (hair 0.3)."},
                "randomness": {"type": "number", "minimum": 0, "maximum": 1, "description": "Spread of length and direction. Default 0.4."},
                "max_slope": {"type": "number", "minimum": 0, "maximum": 180, "description": "Steepest surface in degrees from facing up that grows strands. Default grass 60, fur and hair 180 (everywhere)."},
                "color": {"type": "string", "description": "sRGB hex color at the root. Default grass \"#3d6b24\", fur \"#7a5a3c\", hair \"#3a2a1f\"."},
                "tip_color": {"type": "string", "description": "sRGB hex color at the tip. Default grass \"#9dbf55\", otherwise the root color."},
                "seed": {"type": "integer", "minimum": 0, "description": "Picks the strands. Default 1."}
            },
            "required": ["target"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& target = require_object(scene, required_string(args, "target"));
            if (target.type != ObjectType::Mesh || !target.shown_mesh() || target.shown_mesh()->indices.empty()) {
                throw std::invalid_argument("'" + target.name + "' has no surface to grow on");
            }
            const std::string style = optional_string(args, "style").value_or("grass");
            ops::HairOptions o;
            float roughness = 0.6f;
            const char* root_hex = "#3d6b24";
            const char* tip_hex = "#9dbf55";
            if (style == "grass") {
                o.style = ops::HairStyle::Grass;
                o.max_slope = 60.0f;
            } else if (style == "fur") {
                o.style = ops::HairStyle::Fur;
                o.length = 0.03f, o.density = 20000.0f, o.thickness = 0.0015f, o.droop = 0.2f, o.segments = 3;
                roughness = 0.7f, root_hex = "#7a5a3c", tip_hex = nullptr;
            } else if (style == "hair") {
                o.style = ops::HairStyle::Hair;
                o.length = 0.3f, o.density = 30000.0f, o.thickness = 0.001f, o.droop = 0.6f, o.clump = 0.3f, o.segments = 8;
                roughness = 0.35f, root_hex = "#3a2a1f", tip_hex = nullptr;
            } else {
                throw std::invalid_argument("'style' must be one of grass, fur, hair");
            }
            o.randomness = 0.4f;
            const auto fraction = [&](const char* key, float& value) {
                if (const std::optional<float> v = optional_number(args, key)) {
                    if (!(*v >= 0.0f && *v <= 1.0f)) throw std::invalid_argument(std::string("'") + key + "' must be between 0 and 1");
                    value = *v;
                }
            };
            o.length = optional_number(args, "length").value_or(o.length);
            o.density = optional_number(args, "density").value_or(o.density);
            o.thickness = optional_number(args, "thickness").value_or(o.thickness);
            if (!args.contains("thickness")) o.thickness = std::min(o.thickness, 0.5f * o.length);
            fraction("droop", o.droop);
            fraction("curl", o.curl);
            fraction("clump", o.clump);
            fraction("randomness", o.randomness);
            o.max_slope = optional_number(args, "max_slope").value_or(o.max_slope);
            if (!(o.max_slope >= 0.0f && o.max_slope <= 180.0f)) throw std::invalid_argument("'max_slope' must be between 0 and 180");
            const Object* const camera = style == "grass" ? scene.active_camera() : nullptr;
            if (camera) {
                const glm::mat4 lens = scene.world_matrix(*camera);
                const float half = 18.0f / std::max(camera->camera.lens, 1.0f);  // the picture's half width per meter
                o.view = ops::HairView{glm::vec3(lens[3]), -glm::normalize(glm::vec3(lens[2])), 1.3f * half};
            }
            const int max_strands = optional_integer(args, "max_strands").value_or(camera ? 200000 : 100000);
            if (max_strands < 1 || max_strands > 300000) throw std::invalid_argument("'max_strands' must be between 1 and 300000");
            if (o.curl > 0.0f) o.segments = std::max(o.segments, 8);
            o.seed = seed_of(args);
            // Keep the mesh within what the viewer and modifiers handle.
            const std::size_t per_strand = static_cast<std::size_t>(o.segments) * 3 + 1;
            o.max_strands = std::min<std::size_t>(static_cast<std::size_t>(max_strands), ops::kMaxModifierVertices / per_strand);

            // Grow in the world, where down is down, and keep the strands in the target's own space.
            const glm::mat4 world = scene.world_matrix(target);
            const glm::mat3 normal_world = glm::transpose(glm::inverse(glm::mat3(world)));
            // On a character bound to bones, grow on its rest shape and bind each strand to the bones
            // its root follows, so fur and hair stay on the skin as it bends.
            const std::shared_ptr<const Mesh>& rest = target.unskinned_mesh();
            const bool skinned = target.skin.bound() && target.skin.weights && rest && target.skin.weights->base == rest &&
                                 target.skin.weights->joints.size() == rest->positions.size();
            Mesh surface = skinned ? *rest : *target.shown_mesh();
            for (glm::vec3& p : surface.positions) p = glm::vec3(world * glm::vec4(p, 1.0f));
            for (glm::vec3& n : surface.normals) n = glm::normalize(normal_world * n);
            ops::HairResult grown = ops::grow_hair(surface, o);
            const glm::mat4 to_local = glm::inverse(world);
            const glm::mat3 normal_local = glm::transpose(glm::mat3(world));
            for (glm::vec3& p : grown.mesh.positions) p = glm::vec3(to_local * glm::vec4(p, 1.0f));
            for (glm::vec3& n : grown.mesh.normals) n = glm::normalize(normal_local * n);
            auto strands_mesh = std::make_shared<const Mesh>(std::move(grown.mesh));
            Skin skin;
            if (skinned) {
                const SkinWeights& under = *target.skin.weights;
                SkinWeights weights;
                weights.base = strands_mesh;
                weights.key = "grow_hair";
                for (std::size_t s = 0; s < grown.root_faces.size(); ++s) {
                    // The root's bones: its triangle's corners' bones, blended by where on it the root is.
                    const std::size_t f = grown.root_faces[s];
                    const glm::vec2 at = grown.root_points[s];
                    const float corner[3] = {1.0f - at.x - at.y, at.x, at.y};
                    std::array<std::pair<std::uint16_t, float>, 12> pool{};
                    std::size_t used = 0;
                    for (int c = 0; c < 3; ++c) {
                        const std::uint32_t vertex = surface.indices[f + static_cast<std::size_t>(c)];
                        for (int k = 0; k < 4; ++k) {
                            const float w = corner[c] * under.weights[vertex][k];
                            if (!(w > 0.0f)) continue;
                            const std::uint16_t joint = under.joints[vertex][static_cast<std::size_t>(k)];
                            std::size_t slot = 0;
                            while (slot < used && pool[slot].first != joint) ++slot;
                            if (slot == used) pool[used++] = {joint, 0.0f};
                            pool[slot].second += w;
                        }
                    }
                    std::sort(pool.begin(), pool.begin() + static_cast<std::ptrdiff_t>(used), [](const auto& a, const auto& b) { return a.second > b.second; });
                    std::array<std::uint16_t, 4> joints{};
                    glm::vec4 w(0.0f);
                    float total = 0.0f;
                    for (std::size_t k = 0; k < std::min<std::size_t>(used, 4); ++k) {
                        joints[k] = pool[k].first;
                        w[static_cast<int>(k)] = pool[k].second;
                        total += pool[k].second;
                    }
                    if (total > 0.0f) w /= total;
                    for (std::size_t v = 0; v < grown.vertices_per_strand; ++v) {
                        weights.joints.push_back(joints);
                        weights.weights.push_back(w);
                    }
                }
                if (weights.joints.size() == strands_mesh->positions.size()) {
                    skin.bones = target.skin.bones;
                    skin.bind_bones = target.skin.bind_bones;
                    skin.bind_mesh = target.skin.bind_mesh;
                    skin.preserve_volume = target.skin.preserve_volume;
                    skin.given = std::make_shared<const SkinWeights>(std::move(weights));
                }
            }

            Material material;
            material.roughness = roughness;
            const glm::vec3 root = optional_color(args, "color").value_or(*optional_color(json{{"c", root_hex}}, "c"));
            std::optional<glm::vec3> tip = optional_color(args, "tip_color");
            if (!tip && tip_hex && !args.contains("color")) tip = optional_color(json{{"c", tip_hex}}, "c");
            if (tip && *tip != root) {
                // A picture two pixels wide, root color at the top row (v = 0) to tip color at the bottom.
                auto gradient = std::make_shared<Image>();
                gradient->width = 2;
                gradient->height = 32;
                gradient->mime_type = "image/png";
                gradient->source = "grow_hair root-to-tip colors";
                for (int r = 0; r < gradient->height; ++r) {
                    const glm::vec3 c = glm::mix(root, *tip, static_cast<float>(r) / static_cast<float>(gradient->height - 1));
                    for (int x = 0; x < gradient->width; ++x) {
                        for (int k = 0; k < 3; ++k) gradient->rgba.push_back(static_cast<std::uint8_t>(std::lround(255.0f * std::clamp(linear_to_srgb(c[k]), 0.0f, 1.0f))));
                        gradient->rgba.push_back(255);
                    }
                }
                material.image = std::move(gradient);
                material.image_mapping = ImageMapping::UV;
                material.image_wrap = ImageWrap::Clamp;
                material.base_color = glm::vec3(1.0f);
            } else {
                material.base_color = root;
            }

            const std::string name = optional_string(args, "name").value_or(target.name + " " + style);
            if (name.empty()) throw std::invalid_argument("'name' must not be empty");
            const ObjectId target_id = target.id;
            json result;
            Object* existing = scene.find_by_name(name);
            if (existing && existing->kind == "hair" && existing->parent == target_id) {
                existing->mesh = strands_mesh;
                existing->modifiers.clear();
                existing->evaluated.reset();
                existing->material = material;
                existing->skin = std::move(skin);
                existing->skinned.reset();
                existing->skinned_for.clear();
                result["replaced"] = true;
            } else {
                Object hair;
                hair.name = name;
                hair.kind = "hair";
                hair.mesh = strands_mesh;
                hair.material = material;
                hair.parent = target_id;
                hair.skin = std::move(skin);
                existing = scene.find(scene.add(std::move(hair)));
            }
            if (existing->skin.bound()) result["follows_bones"] = true;
            result["created"] = describe(scene, *existing);
            result["strands"] = grown.strands;
            result["triangles"] = existing->mesh->indices.size() / 3;
            if (grown.full_to > 0.0f) {
                char text[300];
                std::snprintf(text, sizeof text, "grown where '%s' sees it: the full density up to %.1f m away, thinner with wider blades beyond (all of the ground would take %zu). Grow it again after moving the camera or changing the ground",
                              scene.active_camera()->name.substr(0, 60).c_str(), static_cast<double>(grown.full_to), grown.wanted);
                result["spread"] = text;
            } else if (grown.wanted > grown.strands) {
                result["warnings"] = json::array({"the density asked for " + std::to_string(grown.wanted) + " strands; grew " +
                                                  std::to_string(grown.strands) + " (raise max_strands, up to 300000, or lower density)"});
            }
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
