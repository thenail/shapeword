#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "args.hpp"
#include "room_light.hpp"
#include "scene_commands.hpp"
#include "shapeword/core/sky.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

constexpr int kViewerLightLimit = 8;

json schema(const std::string& text) {
    return json::parse(text);
}

const char* const kLightProperties = R"(
    "type": {"type": "string", "enum": ["point", "spot", "area"], "description": "point shines in all directions; spot shines a cone along its -Z axis (down with no rotation; aim it with look_at); area is a glowing rectangle shining from its -Z side, like a softbox, a ceiling panel or light from a window: the softest light and shadows, best for products and interiors."},
    "color": {"type": "string", "description": "sRGB hex light color, e.g. \"#ffd8a8\" for warm bulb light. Default white."},
    "power": {"type": "number", "description": "Watts, as in Blender: 100 is a dim lamp, 1000 lights a room from 3-4 m away. Default 1000."},
    "spot_size": {"type": "number", "description": "spot: full cone angle in degrees (1-180). Default 45."},
    "spot_blend": {"type": "number", "description": "spot: softness of the cone's edge, 0 (hard) to 1. Default 0.15."},
    "size": {"type": "number", "description": "area: width of the rectangle in meters (and its height unless size_y is given). Larger is softer. Default 1."},
    "size_y": {"type": "number", "description": "area: height of the rectangle in meters. Default: the same as size."})";

const char* const kCameraProperties = R"(
    "lens": {"type": "number", "description": "Focal length in mm on a 36 mm sensor, as in Blender: 24 wide, 50 normal (default), 85+ telephoto."},
    "clip_start": {"type": "number", "description": "Nearest visible distance in meters. Default 0.1."},
    "clip_end": {"type": "number", "description": "Farthest visible distance in meters. Default 1000."},
    "fstop": {"type": "number", "description": "Depth of field in render_image: f-number 1.4 to 2.8 blurs strongly (best close up with a long lens), 5.6 a little, 16 hardly, 0 (default) not at all. Blur needs more samples (128+) to look smooth."},
    "focus_on": {"type": "string", "description": "With fstop: the object to keep sharp (its center). \"\" stops following an object."},
    "focus_distance": {"type": "number", "description": "With fstop: keep sharp what is this many meters in front of the camera. 0 (default): focus on whatever is in the middle of the picture."},
    "active": {"type": "boolean", "description": "Make this the scene's camera, used by capture_view with view \"camera\" and exported as the main view."})";

std::string transform_properties() {
    return std::string(kTransformProperties) + "," + kLookAtProperty;
}

Object& require_type(Scene& scene, const std::string& name, ObjectType type) {
    Object& object = require_object(scene, name);
    if (object.type != type) {
        throw std::invalid_argument("'" + name + "' is a " + to_string(object.type) + ", not a " + to_string(type));
    }
    return object;
}

float ranged(const json& args, const char* key, float fallback, float low, float high) {
    const float value = optional_number(args, key).value_or(fallback);
    if (!(value >= low && value <= high)) {
        char message[160];
        std::snprintf(message, sizeof message, "'%s' must be between %g and %g", key, static_cast<double>(low),
                      static_cast<double>(high));
        throw std::invalid_argument(message);
    }
    return value;
}

bool flag(const json& args, const char* key, bool fallback) {
    if (!args.contains(key)) return fallback;
    if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
    return args.at(key).get<bool>();
}

// Applies light settings from `args`; returns whether any were given.
bool apply_light_args(Light& light, const json& args) {
    bool changed = false;
    if (auto type = optional_string(args, "type")) {
        if (*type == "point") {
            light.type = LightType::Point;
        } else if (*type == "spot") {
            light.type = LightType::Spot;
        } else if (*type == "area") {
            light.type = LightType::Area;
        } else {
            throw std::invalid_argument("'type' must be \"point\", \"spot\" or \"area\"");
        }
        changed = true;
    }
    if (auto color = optional_color(args, "color")) {
        light.color = *color;
        changed = true;
    }
    for (auto [key, field, low, high] : {std::tuple{"power", &light.power, 0.0f, 1e7f},
                                         std::tuple{"spot_size", &light.spot_size, 1.0f, 180.0f},
                                         std::tuple{"spot_blend", &light.spot_blend, 0.0f, 1.0f}}) {
        if (args.contains(key)) {
            *field = ranged(args, key, *field, low, high);
            changed = true;
        }
    }
    if (args.contains("size")) {
        light.size_x = ranged(args, "size", 1.0f, 0.001f, 1000.0f);
        if (!args.contains("size_y")) light.size_y = light.size_x;
        changed = true;
    }
    if (args.contains("size_y")) {
        light.size_y = ranged(args, "size_y", 1.0f, 0.001f, 1000.0f);
        changed = true;
    }
    return changed;
}

bool apply_camera_args(const Scene& scene, Camera& camera, const json& args) {
    bool changed = false;
    for (auto [key, field, low, high] : {std::tuple{"lens", &camera.lens, 1.0f, 5000.0f},
                                         std::tuple{"clip_start", &camera.clip_start, 0.0001f, 1e6f},
                                         std::tuple{"clip_end", &camera.clip_end, 0.001f, 1e7f},
                                         std::tuple{"focus_distance", &camera.focus_distance, 0.0f, 1e6f}}) {
        if (args.contains(key)) {
            *field = ranged(args, key, *field, low, high);
            changed = true;
        }
    }
    if (args.contains("fstop")) {
        const float fstop = ranged(args, "fstop", 0.0f, 0.0f, 128.0f);
        if (fstop > 0.0f && fstop < 0.5f) throw std::invalid_argument("'fstop' must be 0 (off) or between 0.5 and 128");
        camera.fstop = fstop;
        changed = true;
    }
    if (args.contains("focus_distance")) camera.focus_object = 0;  // a distance replaces following an object
    if (auto name = optional_string(args, "focus_on")) {
        if (name->empty()) {
            camera.focus_object = 0;
        } else {
            const Object* target = scene.find_by_name(*name);
            if (target == nullptr) throw std::invalid_argument("there is no object named '" + *name + "' to focus on");
            camera.focus_object = target->id;
        }
        changed = true;
    }
    if (camera.clip_start >= camera.clip_end) throw std::invalid_argument("'clip_start' must be less than 'clip_end'");
    return changed;
}

std::string light_kind(const Light& light) {
    return std::string(to_string(light.type)) + "_light";
}

int light_count(const Scene& scene) {
    int count = 0;
    for (const Object& o : scene.objects()) count += o.type == ObjectType::Light && o.visible ? 1 : 0;
    return count;
}

CommandResult with_light_warning(const Scene& scene, CommandResult result) {
    if (light_count(scene) > kViewerLightLimit) {
        result.data["warnings"] = json::array({"the viewer shows only the first 8 visible lights; more are still exported"});
    }
    return result;
}

}  // namespace

void register_lighting_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "create_light";
        c.description =
            "Add a point, spot or area light to light part of the scene: desk and ceiling lamps, candles, "
            "spotlights on a product, light from windows (area). To light a product on a backdrop, a room or an evening street, ask set_environment for a look first: "
            "it places softboxes and window light itself. The scene's sun and soft studio light (set_environment) light everything "
            "already; add lights for local, colored or dramatic light, and lower the environment's ambient for "
            "a dark mood. Only the sun casts shadows in the viewer.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Light\"."},)" +
                                std::string(kLightProperties) + "," + transform_properties() + R"(
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object object;
            object.type = ObjectType::Light;
            object.name = optional_string(args, "name").value_or("Light");
            if (object.name.empty()) throw std::invalid_argument("'name' must not be empty");
            object.transform.translation = glm::vec3(0, 0, 3);
            apply_light_args(object.light, args);
            object.kind = light_kind(object.light);
            apply_transform_args(object.transform, args);
            apply_look_at(scene, object, args);
            const ObjectId id = scene.add(std::move(object));
            return with_light_warning(scene, CommandResult::success({{"created", describe(scene, *scene.find(id))}}));
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_light";
        c.description = "Change a light's type, color, power, spot cone or area size. Move or aim it with set_transform.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The light to change."},)" +
                                std::string(kLightProperties) + R"(
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_type(scene, required_string(args, "name"), ObjectType::Light);
            if (!apply_light_args(object.light, args)) {
                throw std::invalid_argument("give at least one of 'type', 'color', 'power', 'spot_size', 'spot_blend', 'size' or 'size_y'");
            }
            object.kind = light_kind(object.light);
            return CommandResult::success({{"updated", describe(scene, object)}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "create_camera";
        c.description =
            "Add a camera: a saved viewpoint for final images. capture_view with view \"camera\" renders through "
            "the active camera (or 'camera' names one), without the grid. Place it with 'location' and aim it "
            "with 'look_at'; with neither it sits where Blender's default camera does and looks at the origin. "
            "The first camera becomes the active one.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "Object name. Default \"Camera\"."},)" +
                                std::string(kCameraProperties) + "," + transform_properties() + R"(
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object object;
            object.type = ObjectType::Camera;
            object.kind = "camera";
            object.name = optional_string(args, "name").value_or("Camera");
            if (object.name.empty()) throw std::invalid_argument("'name' must not be empty");
            object.transform.translation = glm::vec3(7.36f, -6.93f, 4.96f);
            apply_camera_args(scene, object.camera, args);
            apply_transform_args(object.transform, args);
            if (!apply_look_at(scene, object, args) && !args.contains("rotation")) {
                object.transform.rotation = look_at_rotation(object.transform.translation, glm::vec3(0.0f));
            }
            const bool first = scene.active_camera() == nullptr;
            const ObjectId id = scene.add(std::move(object));
            if (flag(args, "active", first)) scene.set_active_camera(id);
            CommandResult result = CommandResult::success({{"created", describe(scene, *scene.find(id))}});
            if (!args.contains("active") && !first) {
                if (const Object* active = scene.active_camera()) {
                    result.data["note"] = "'" + active->name + "' stays the active camera that render_image and capture_view use; " +
                                          "give 'camera' there, or set_camera active: true, to look through this one";
                }
            }
            return result;
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_camera";
        c.description =
            "Change a camera's lens, clipping or depth of field, or make it the active camera. Move or aim it with "
            "set_transform. Depth of field: fstop 2 with focus_on \"Vase\" keeps the vase sharp and blurs what is "
            "nearer and farther, in render_image.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "name": {"type": "string", "description": "The camera to change."},)" +
                                std::string(kCameraProperties) + R"(
            },
            "required": ["name"],
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Object& object = require_type(scene, required_string(args, "name"), ObjectType::Camera);
            Camera camera = object.camera;
            bool changed = apply_camera_args(scene, camera, args);
            if (args.contains("active")) {
                if (!flag(args, "active", true)) throw std::invalid_argument("'active' can only be true: make another camera active instead");
                changed = true;
            }
            if (!changed) throw std::invalid_argument("give at least one of 'lens', 'clip_start', 'clip_end', 'fstop', 'focus_on', 'focus_distance' or 'active'");
            object.camera = camera;
            const ObjectId id = object.id;
            if (args.contains("active")) scene.set_active_camera(id);
            return CommandResult::success({{"updated", describe(scene, *scene.find(id))}});
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "set_environment";
        c.description =
            "Set the scene-wide lighting: what surrounds the scene (sky), the sun (direction, color, strength; it "
            "casts the shadows), how strongly the surroundings light the scene (ambient) and the background. "
            "sky \"studio\" (default) is a soft grey photo studio for models; for a picture of a product use look \"product\". sky \"sky\" is "
            "a daylight sky that follows the sun: blue at noon, orange and warm with a low sun, dark at night; "
            "it lights the scene and shows in reflections and (show_sky) behind the scene. sky \"image\" "
            "surrounds the scene with a panorama picture ('image': an equirectangular .hdr HDRI, or a PNG/JPEG "
            "panorama) for realistic light and reflections; the sun is aimed at the picture's own sun when it "
            "has one. Examples: warm evening: sky \"sky\", sun_direction [-1, -0.4, 0.15], sun_color "
            "\"#ffb070\"; night interior lit by lamps: sun_strength 0, ambient 0.15, background \"#0b0d14\". "
            "sky \"dusk\" is the sky while the sun sets, on every side: orange toward the sun, pink and violet across from it. "
            "For a room, a street or a product 'look' does all of this. Arguments you leave out keep their value.";
        c.input_schema = schema(R"({
            "type": "object",
            "properties": {
                "look": {"type": "string", "enum": ["interior", "evening", "product", "none"], "description": "Light it as a photographer would. interior: a room by day; evening: a room or street with its lamps on, while the sun sets: soft light in the windows it finds, a fill from the side left open for the camera, the sun through the largest window, sky, film tones and bloom; the lamps are yours to make. product: things on a backdrop, as in a photo studio: strip lights for long crisp reflections, soft light overhead, a light for the wall behind; light_from says which side is brighter. All measure the exposure through the camera. What you give beside it (sun_direction, exposure, ...) stays as you say; your lights are left alone. Ask again after large changes: it replaces its own lights. none takes them away."},
                "light_from": {"type": "string", "enum": ["left", "right"], "description": "look \"product\": the main light comes softly from this side of the picture, with a weaker one from the other. Default: both about as bright."},
                "bloom": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much light brighter than white (lamps, neon, the sun on metal) spills over its surroundings, as in a camera, in render_image: 0 (default) none, 0.3 a soft glow, 1 strong."},
                "sky": {"type": "string", "enum": ["studio", "sky", "dusk", "image"], "description": "What surrounds and lights the scene. Default \"studio\"."},
                "image": {"type": "string", "description": "sky \"image\": the panorama file, .hdr (best: real light levels), .png or .jpg, twice as wide as tall. Relative paths are in the working folder. Giving it chooses sky \"image\"."},
                "sky_rotation": {"type": "number", "description": "sky \"image\": degrees to turn the panorama about the vertical axis, to bring its sun or view where you want it. Default 0."},
                "show_sky": {"type": "boolean", "description": "Show the sky behind the scene instead of the background color. Default: true for sky and image, false for studio."},
                "background": {"type": "string", "description": "sRGB hex color behind the scene when the sky is not shown. Default \"#292929\"."},
                "sun_direction": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3,
                                  "description": "[x, y, z] pointing from the scene toward the sun; z > 0 is above the horizon. Clear glass lets the sun through: if none falls into a room, something solid is in its way (a tree or house outside, a wall, the roof), so move that or turn the sun, and keep the window pane. Default [0.45, -0.35, 0.82]."},
                "sun_color": {"type": "string", "description": "sRGB hex sunlight color. Default white."},
                "sun_strength": {"type": "number", "description": "0 (off) to 100, as in Blender. Default 3."},
                "ambient": {"type": "number", "description": "How strongly the surroundings (studio, sky or picture) light the scene and show in reflections, 0 (none) to 10. Default 1."},
                "shadows": {"type": "boolean", "description": "Whether the sun casts shadows. Default true."},
                "fog": {"type": "number", "description": "Haze filling the space around the scene (the box around all objects and lamps), in render_image: light from lamps, spots and the sun through windows shows as beams, and far things fade. How much it scatters per meter: 0 (default) none, 0.02-0.1 light haze, 0.2-0.5 thick fog, up to 10. Needs more samples (256+) to look smooth. The viewer shows a simple haze."},
                "fog_color": {"type": "string", "description": "sRGB hex color of the fog: white (default) scatters all light alike; a color tints it (smoke, dust)."},
                "fog_height": {"type": "number", "description": "Ground fog: the fog thins with height, to about a third every this many meters above the ground (z = 0), so it lies in valleys and low over water while the sky above stays clear. 0 (default) the same everywhere."},
                "fog_anisotropy": {"type": "number", "description": "Which way the fog scatters light, -0.95 to 0.95. 0 (default) evenly; 0.3-0.8 mostly forward, so beams and the air around the sun and lamps glow bright when looking toward them, as in real haze."},
                "exposure": {"type": "number", "description": "Brightness of the picture in stops, like a camera's exposure, for renders and the viewer: -1 halves it, +1 doubles it, -10 to 10. Default 0. The quickest fix when a picture comes out too bright or too dark."},
                "view_transform": {"type": "string", "enum": ["standard", "agx"], "description": "How light becomes screen colors. \"standard\" (default) clips anything brighter than white to pure white; \"agx\" (Blender's default) rolls bright light off softly like film, so white products, white walls and sunlit or lamp-lit surfaces keep their shading. Use agx for bright or high-contrast scenes; a look sets what suits it."}
            },
            "additionalProperties": false
        })");
        c.run = [](Scene& scene, const json& args) {
            Environment e = scene.environment();
            bool changed = false;
            json notes = json::array();
            std::optional<SkyMode> mode;
            if (auto text = optional_string(args, "sky")) {
                if (*text == "studio") {
                    mode = SkyMode::Studio;
                } else if (*text == "sky") {
                    mode = SkyMode::Sky;
                } else if (*text == "dusk") {
                    mode = SkyMode::Dusk;
                } else if (*text == "image") {
                    mode = SkyMode::Image;
                } else {
                    throw std::invalid_argument("'sky' must be \"studio\", \"sky\", \"dusk\" or \"image\"");
                }
            }
            if (auto path = optional_string(args, "image")) {
                if (mode && *mode != SkyMode::Image) throw std::invalid_argument("'image' is for sky \"image\"");
                e.sky_image = load_sky_image(*path);
                mode = SkyMode::Image;
                if (e.sky_image->width != 2 * e.sky_image->height) {
                    notes.push_back("the picture is not twice as wide as tall, so it is stretched around the scene");
                }
            }
            if (mode) {
                if (*mode == SkyMode::Image && !e.sky_image) {
                    throw std::invalid_argument("sky \"image\" needs a panorama: give 'image' with the path of an .hdr, .png or .jpg file");
                }
                if (*mode != e.sky || args.contains("image")) {
                    e.sky = *mode;
                    if (!args.contains("show_sky")) e.show_sky = *mode != SkyMode::Studio;
                }
                changed = true;
            }
            if (args.contains("sky_rotation")) {
                e.sky_rotation = ranged(args, "sky_rotation", e.sky_rotation, -360.0f, 360.0f);
                changed = true;
            }
            if (args.contains("show_sky")) {
                e.show_sky = flag(args, "show_sky", e.show_sky);
                changed = true;
            }
            if (auto color = optional_color(args, "background")) {
                e.background = *color;
                changed = true;
            }
            if (auto direction = optional_vec3(args, "sun_direction")) {
                if (glm::length(*direction) < 1e-6f) throw std::invalid_argument("'sun_direction' must not be [0, 0, 0]");
                e.sun_direction = glm::normalize(*direction);
                changed = true;
            } else if (e.sky == SkyMode::Image && e.sky_image && (args.contains("image") || args.contains("sky_rotation"))) {
                // Light from the same side as the picture's sun, so shadows match it.
                if (auto sun = panorama_sun(*e.sky_image, glm::radians(e.sky_rotation))) {
                    e.sun_direction = *sun;
                    notes.push_back("aimed the sun at the picture's sun; the picture already lights renders, so lower "
                                    "sun_strength (or set it to 0) if renders look too bright");
                }
            }
            if (auto color = optional_color(args, "sun_color")) {
                e.sun_color = *color;
                changed = true;
            }
            if (args.contains("sun_strength")) {
                e.sun_strength = ranged(args, "sun_strength", e.sun_strength, 0.0f, 100.0f);
                changed = true;
            }
            if (args.contains("ambient")) {
                e.ambient = ranged(args, "ambient", e.ambient, 0.0f, 10.0f);
                changed = true;
            }
            if (args.contains("shadows")) {
                e.shadows = flag(args, "shadows", true);
                changed = true;
            }
            if (args.contains("fog")) {
                e.fog = ranged(args, "fog", e.fog, 0.0f, 10.0f);
                changed = true;
            }
            if (auto color = optional_color(args, "fog_color")) {
                e.fog_color = *color;
                changed = true;
            }
            if (args.contains("fog_height")) {
                e.fog_height = ranged(args, "fog_height", e.fog_height, 0.0f, 10000.0f);
                changed = true;
            }
            if (args.contains("fog_anisotropy")) {
                e.fog_anisotropy = ranged(args, "fog_anisotropy", e.fog_anisotropy, -0.95f, 0.95f);
                changed = true;
            }
            if (args.contains("exposure")) {
                e.exposure = ranged(args, "exposure", e.exposure, -10.0f, 10.0f);
                changed = true;
            }
            if (auto view = optional_string(args, "view_transform")) {
                if (*view == "standard") e.view_transform = ViewTransform::Standard;
                else if (*view == "agx") e.view_transform = ViewTransform::AgX;
                else throw std::invalid_argument("'view_transform' must be \"standard\" or \"agx\"");
                changed = true;
            }
            if (args.contains("bloom")) {
                e.bloom = ranged(args, "bloom", e.bloom, 0.0f, 1.0f);
                changed = true;
            }
            const std::optional<std::string> look = optional_string(args, "look");
            if (!changed && !look) throw std::invalid_argument("give at least one setting to change");
            const float sun_height = glm::normalize(e.sun_direction).z;
            if (e.sky == SkyMode::Dusk && args.contains("sun_direction") && sun_height > 0.12f) {
                notes.push_back("the sun stands " + std::to_string(std::lround(glm::degrees(std::asin(sun_height)))) + " degrees high: at dusk it is at 0 to 6, z about 0.05 for a direction of length 1");
            }
            if (e.sky == SkyMode::Sky && sun_height < -0.1f) {
                notes.push_back("the sun is below the horizon: the sky is dark; add lamps or raise ambient");
            }
            if (e.sky != SkyMode::Image) e.sky_image.reset();  // let the picture go
            scene.environment() = e;
            json looked;
            if (look) {
                ops::evaluate_modifiers(scene);
                looked = apply_look(scene, *look, args);
            }
            json result = {{"environment", environment_to_json(scene.environment())}};
            if (look) result["look"] = std::move(looked);
            if (!notes.empty()) result["notes"] = std::move(notes);
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail
