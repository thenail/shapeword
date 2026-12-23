#include "mcp_tools.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "shapeword/commands/frames.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/io/gif.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/video.hpp"

namespace shapeword::app {
namespace {

using nlohmann::json;

constexpr const char* kVersion = SHAPEWORD_VERSION;  // from the CMake project version

constexpr const char* kInstructions =
    R"(Shapeword is a 3D modeling engine. The user can watch what you build, live, by opening Shapeword from the Windows Start menu (or running shapeword --watch); tell them so if they want to see it as you work. They can click things there: when they say "this", "that" or "here", get_pointed tells you what they mean.
Units are meters, Z is up, the ground is the plane z = 0, rotations are XYZ Euler angles in degrees as in Blender, colors are sRGB hex such as "#ff8800". Objects have unique names. A thing's front is -Y.

Work with apply_scene: plan the whole scene, then describe all of it, with floor, walls, furniture, materials, lights and camera, in one call. The result has the picture and the scene check's warnings; correct everything you see in the next call, giving only the fields that change. Change how a thing was made ('make': a longer table, other text) instead of scaling it or making it again. get_scene_document reads what is there.
Turns cost far more than calls: give calls that do not wait for each other in one turn, and put steps you already know into one run_tools call.
The other tools are listed with only what each is for. Call tool_help with 'tools' for the arguments of those you do not know (all you will need in one call), and with 'topics' for a guide: ready_made, modeling, materials, glass_and_glow, volumes, images, light_and_camera, animation, characters, clips, shape_keys, layout, checking, structure, saving, final_images, large_scenes, several_agents.

Do not work out heights: give a location as [x, y] and say what the thing stands on ("on": an object or "ground"). Build something of several parts around a main part, the others with it as 'parent' and a location relative to it. Give a camera 'frames': [names] and it stands where they fill the picture.

Arguments that need no looking up (all of them optional unless you want another than the default):
make shape: box {dimensions [x, y, z], bevel}; cube, plane {size}; uv_sphere {radius}; cylinder, cone {radius, depth, segments}; torus {major_radius, minor_radius}. They are centered on their location.
make extrusion: outline points [[x, y], ...] in the XY plane, with height upward, holes, bevel. lathe: profile [[radius, z], ...] from bottom to top, segments; draw a thickness for bowls and glasses. tube: points [[x, y, z], ...], radius or radii, closed. loft: sections [{at [x, y, z], size [w, h], round 0-1}, ...] for cars, hulls, bottles. terrain: size {height, style hills, mountains, dunes, canyon or island, seed, flats}. text: text, size, depth, font, align; it lies flat: rotation [90, 0, 0] stands it up facing the front.
make furniture: table, chair, stool, bench, bookcase, sofa, armchair, crate, table_lamp, floor_lamp {dimensions, material, color, accent_color, light}. tree: round, pine, low_poly, bush {height, seed, trunk_color, leaf_color}. rock: size {seed, faceted, color}. backdrop: width {depth, height, color}. These stand on their location, on the ground.
make scatter: what {over, count, seed, min_distance, scale_range [low, high], max_slope, align_to_normal, avoid_objects}.
material: a preset (grass, soil, sand, snow, stone, concrete, asphalt, brick, marble, plaster, tiles, oak, walnut, pine, fabric, leather, rubber, plastic, ceramic, paper, wax, brushed_steel, chrome, aluminum, gold, brass, copper, iron, glass, frosted_glass, water) or {preset, color, roughness, metallic, pattern (checker, stripes, bricks, tiles, wood, marble, noise), pattern_color, pattern_scale, bump, transmission, ior, emission, emission_strength, subsurface, flat_shading, opacity, image, image_mapping (fit, tile)}. Give ground, stone and cloth a preset or roughness 0.9; plain colors look satiny. emission_strength 0.5-1 for screens, 3-6 neon, 5-20 lamp shades.
light: type point, spot or area; power in watts as in Blender (100 dim, 1000 lights a room from 3-4 m); color; area size, size_y; spot_size, spot_blend. Aim with look_at.
camera: lens in mm (24 wide, 50 normal, 85 portrait), fstop with focus_on for blur in final images.
environment: sky studio (products), sky (daylight; a low sun is a warm sunset) or image (an .hdr file in 'image'); sun_direction toward the sun, sun_strength, sun_color, ambient, background, fog (0.02-0.2), exposure, view_transform standard or agx (softer highlights, for bright scenes).
modifiers: {type: bevel, width, segments}, {subdivision, levels}, {array, count, offset}, {mirror, axes}, {boolean, object, operation difference, union or intersect}, {bend or twist, angle, axis}, {taper, factor}, {displace, strength, size, seed}, {solidify, thickness}, {conform, object}. Prefer rounded edges for manufactured things: a box with 'bevel', or a bevel modifier, after booleans.

Before you finish, fix what the warnings name (flickering faces in one plane, floating, buried or intersecting things, a blocked camera); a decal or rug needs a gap of 1 mm. Each is named once; what is meant, such as a window frame set into its wall, can stay. Save finished work with save_scene. render_image makes the final path-traced image of the camera's view; it takes seconds to minutes, so build with the pictures you get anyway. Every change can be reverted with undo.)";

std::string dump(const json& value) {
    return value.dump(-1, ' ', false, json::error_handler_t::replace);  // compact: whitespace costs the model tokens
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// capture_view over a range of frames: a quick preview of the animation as a video or GIF, drawn by
// the viewer (as Blender's viewport render of an animation), with a contact sheet to look at.
CommandResult capture_frames(const CommandProcessor& processor, Viewer& viewer, const Scene& scene, const json& args, CaptureOptions options,
                             const std::string& view) {
    const auto start = std::chrono::steady_clock::now();
    if (args.contains("time")) throw std::invalid_argument("give either 'time' or frames, not both");
    const FrameRange range = frame_range(scene, args);
    if (!args.contains("path") || !args["path"].is_string() || args["path"].get<std::string>().empty()) {
        throw std::invalid_argument("a preview of frames needs a 'path' for the file, such as \"previews/walk.mp4\" (or .gif)");
    }
    const std::string text = args["path"].get<std::string>();
    std::filesystem::path path(std::u8string(text.begin(), text.end()));
    std::string extension = utf8(path.extension());
    for (char& ch : extension) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (extension != ".mp4" && extension != ".gif") throw std::invalid_argument("'path' must end in .mp4 (a video) or .gif");
    if (path.is_relative()) path = processor.export_directory() / path;
    path = path.lexically_normal();
    bool overwrite = false;
    if (args.contains("overwrite")) {
        if (!args["overwrite"].is_boolean()) throw std::invalid_argument("'overwrite' must be true or false");
        overwrite = args["overwrite"].get<bool>();
    }
    std::error_code error;
    if (!overwrite && std::filesystem::exists(path, error)) throw std::invalid_argument("'" + utf8(path) + "' already exists; pass overwrite: true to replace it");
    if (!std::filesystem::is_directory(path.parent_path(), error)) throw std::invalid_argument("the folder '" + utf8(path.parent_path()) + "' does not exist");

    // A steady view: frame everything the animation passes through, not each moment on its own.
    if (!options.camera && (options.view != ViewPreset::Current || !viewer.visible() || options.focus)) {
        std::vector<ObjectId> focus;
        if (args.contains("focus")) {
            for (const json& name : args["focus"]) {
                if (const Object* o = scene.find_by_name(name.get<std::string>())) focus.push_back(o->id);
            }
        }
        Bounds all;
        const int looks = std::min(range.count(), 48);
        for (int i = 0; i < looks; ++i) {
            const int k = looks == 1 ? 0 : static_cast<int>(std::lround(static_cast<double>(i) * (range.count() - 1) / (looks - 1)));
            const Scene at = posed(scene, range.time(k));
            if (focus.empty()) {
                const Bounds b = at.world_bounds();
                if (!b.empty) {
                    all.expand(b.min);
                    all.expand(b.max);
                }
            }
            for (const ObjectId id : focus) {
                const Bounds b = at.world_bounds(*at.find(id));
                if (!b.empty) {
                    all.expand(b.min);
                    all.expand(b.max);
                }
            }
        }
        if (!all.empty) options.focus = all;
    }

    const int width = std::clamp(options.width, 64, 2048), height = std::clamp(options.height, 64, 2048);
    std::unique_ptr<io::VideoWriter> video;
    std::unique_ptr<io::GifWriter> gif;
    if (extension == ".mp4") {
        try {
            video = std::make_unique<io::VideoWriter>(path, width, height, range.fps);
        } catch (const std::runtime_error& e) {
            throw std::invalid_argument(std::string(e.what()) + "; save a .gif instead");
        }
    } else {
        gif = std::make_unique<io::GifWriter>(path, width, height, range.fps);
    }
    const std::vector<int> shown = sheet_frames(range.count());
    std::vector<std::vector<std::uint8_t>> sheet_rgb;
    for (int k = 0; k < range.count(); ++k) {
        options.time = range.time(k);
        std::vector<std::uint8_t> rgb = viewer.capture_rgb(scene, options);
        if (video) video->add_frame(rgb.data());
        if (gif) gif->add_frame(rgb.data());
        if (std::find(shown.begin(), shown.end(), k) != shown.end()) sheet_rgb.push_back(std::move(rgb));
    }
    json file = {{"file", utf8(path)}};
    if (video) {
        video->finish();
        file["width"] = video->width();
        file["height"] = video->height();
    } else {
        gif->finish();
        file["width"] = gif->width();
        file["height"] = gif->height();
    }
    file["seconds"] = std::round(range.count() / static_cast<double>(range.fps) * 100.0) / 100.0;
    json frames_shown = json::array();
    for (const int k : shown) frames_shown.push_back(range.first + k);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    CommandResult result = CommandResult::success({{"view", view},
                                                   {"frames", range.count()},
                                                   {"frame_start", range.first},
                                                   {"frame_end", range.last},
                                                   {"fps", range.fps},
                                                   {extension == ".mp4" ? "video" : "gif", file},
                                                   {"seconds", std::round(seconds * 10.0) / 10.0},
                                                   {"contact_sheet", {{"frames", frames_shown}, {"layout", "left to right, top to bottom"}}}});
    int w = 0, h = 0;
    const std::vector<std::uint8_t> sheet = contact_sheet(sheet_rgb, width, height, w, h);
    result.images.push_back({"image/png", io::encode_png_rgb(w, h, sheet.data())});
    return result;
}

}  // namespace

void add_capture_command(CommandProcessor& processor, Viewer* viewer) {
    CommandSpec c;
    c.name = "capture_view";
    c.description =
        "Render the scene to an image so you can see it. Use it after building or changing something to check "
        "shapes, proportions, placement and colors. 'current' shows the scene from a three-quarter view above (or, "
        "when Shapeword was started with its own window, what that window shows); "
        "the other views look from that side and frame the whole scene, or only the 'focus' objects. Front looks along +Y, right looks "
        "along -X, top looks down. 'camera' renders through the scene's active camera (or the one named in "
        "'camera') as a final image, without the grid and the markers that show lights and cameras. "
        "'time' shows a moment of the animation (default: the scene's time, see set_time). 'shading' wireframe or xray "
        "shows the edges of the meshes, or sees through the surfaces. "
        "Frames: frame_start (and frame_end, default the end of the animation) with a 'path' ending in .mp4 or .gif save a quick "
        "preview of the animation drawn this way, in seconds where render_image takes minutes, to check timing and motion "
        "before the final render; it returns a contact sheet of up to 16 frames.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "view": {"type": "string",
                     "enum": ["current", "perspective", "front", "back", "left", "right", "top", "bottom", "camera"],
                     "description": "Viewpoint. Default \"current\"."},
            "camera": {"type": "string", "description": "Render through this camera object (implies view \"camera\")."},
            "width": {"type": "integer", "minimum": 64, "maximum": 2048, "description": "Image width in pixels. Default 1024."},
            "height": {"type": "integer", "minimum": 64, "maximum": 2048, "description": "Image height in pixels. Default 768."},
            "time": {"type": "number", "minimum": 0, "description": "Seconds into the animation to show. Default: the scene's time."},
            "shading": {"type": "string", "enum": ["solid", "wireframe", "xray"],
                        "description": "solid (default): lit surfaces. wireframe: only the edges, those behind surfaces faint, to check how a mesh is built (where it is dense, where a bevel or subdivision went). xray: surfaces see-through with every edge over them, to find what is hidden inside or behind something."},
            "focus": {"type": "array", "items": {"type": "string"}, "minItems": 1,
                      "description": "Names of objects to zoom in on (framed from the chosen view) instead of the whole scene. Use it to inspect details."},
            "frame_start": {"type": "integer", "minimum": 0, "description": "Preview the animation from this frame (time = frame / fps) into the video or GIF at 'path'."},
            "frame_end": {"type": "integer", "minimum": 0, "description": "The preview's last frame, inclusive. Default: the end of the animation. At most 1000 frames."},
            "fps": {"type": "number", "minimum": 1, "maximum": 240, "description": "Frames per second of the preview. Default 24."},
            "path": {"type": "string", "description": "Frames: the preview file, ending in .mp4 (H.264 video) or .gif."},
            "overwrite": {"type": "boolean", "description": "Replace an existing file at 'path'. Default false."}
        },
        "additionalProperties": false
    })");
    c.read_only = true;
    c.run = [viewer, &processor](Scene& scene, const json& args) {
        if (viewer == nullptr) {
            return CommandResult::failure("rendering is not available: Shapeword could not create an OpenGL context");
        }
        CaptureOptions options;
        if (args.contains("time")) {
            if (!args["time"].is_number() || !(args["time"].get<double>() >= 0.0 && args["time"].get<double>() <= 3600.0)) {
                return CommandResult::failure("'time' must be between 0 and 3600 seconds");
            }
            options.time = args["time"].get<float>();
        }
        if (args.contains("shading")) {
            const std::string shading = args["shading"].is_string() ? args["shading"].get<std::string>() : "";
            if (shading == "wireframe") {
                options.shading = ViewShading::Wireframe;
            } else if (shading == "xray") {
                options.shading = ViewShading::XRay;
            } else if (shading != "solid") {
                return CommandResult::failure("'shading' must be solid, wireframe or xray");
            }
        }
        const float time = options.time.value_or(scene.time());
        const Scene posed_scene = posed(scene, time);  // parents move their children
        std::string view = args.value("view", args.contains("camera") ? "camera" : "current");
        if (view == "camera") {
            const Object* camera = nullptr;
            if (args.contains("camera")) {
                if (!args["camera"].is_string()) return CommandResult::failure("'camera' must be a camera's name");
                camera = scene.find_by_name(args["camera"].get<std::string>());
                if (camera == nullptr || camera->type != ObjectType::Camera) {
                    return CommandResult::failure("'camera': there is no camera named " + args["camera"].dump());
                }
            } else {
                camera = scene.active_camera();
                if (camera == nullptr) return CommandResult::failure("the scene has no camera; add one with create_camera");
            }
            if (args.contains("focus")) return CommandResult::failure("'focus' does not apply when rendering through a camera");
            options.camera = camera->id;
            view = "camera " + camera->name;
        } else if (args.contains("camera")) {
            return CommandResult::failure("'camera' goes with view \"camera\"");
        } else if (!parse_view_preset(view, options.view)) {
            return CommandResult::failure("unknown view '" + view +
                                          "' (expected current, perspective, front, back, left, right, top, bottom or camera)");
        }
        if (args.contains("width")) {
            if (!args["width"].is_number_integer()) return CommandResult::failure("'width' must be a whole number");
            options.width = args["width"].get<int>();
        }
        if (args.contains("height")) {
            if (!args["height"].is_number_integer()) return CommandResult::failure("'height' must be a whole number");
            options.height = args["height"].get<int>();
        }
        if (args.contains("focus")) {
            const json& names = args["focus"];
            if (!names.is_array() || names.empty()) return CommandResult::failure("'focus' must be a non-empty array of object names");
            Bounds focus;
            for (const json& name : names) {
                const Object* object = name.is_string() ? scene.find_by_name(name.get<std::string>()) : nullptr;
                if (object == nullptr) {
                    return CommandResult::failure("'focus': no object named " + name.dump());
                }
                const Bounds b = posed_scene.world_bounds(*posed_scene.find(object->id));
                if (!b.empty) {
                    focus.expand(b.min);
                    focus.expand(b.max);
                }
            }
            if (focus.empty) return CommandResult::failure("'focus': those objects have no geometry");
            options.focus = focus;
        }
        if (args.contains("frame_start") || args.contains("frame_end")) return capture_frames(processor, *viewer, scene, args, options, view);
        if (args.contains("path") || args.contains("fps") || args.contains("overwrite")) {
            return CommandResult::failure("'path', 'fps' and 'overwrite' go with frames: give frame_start for a preview video");
        }
        std::vector<std::uint8_t> pixels;
        ImageResult image{"image/png", viewer->capture_png(scene, options, &pixels)};
        CommandResult result = CommandResult::success({
            {"view", view},
            {"width", options.width},
            {"height", options.height},
            {"object_count", scene.objects().size()},
        });
        if (options.shading != ViewShading::Solid) result.data["shading"] = args["shading"];
        if (scene.animation_end() > 0.0f || options.time) result.data["time"] = time;
        // Through a camera the capture is the final picture's look: say if it is badly exposed.
        if (options.camera) {
            if (auto warning = exposure_warning(pixels.data(), pixels.size() / 3)) result.data["warnings"] = json::array({*warning});
        }
        result.images.push_back(std::move(image));
        return result;
    };
    processor.add(std::move(c));
}

const char* version() {
    return kVersion;
}

json tool_definitions(const CommandProcessor& processor, bool all) {
    json tools = json::array();
    for (const CommandSpec& spec : processor.commands()) {
        const bool whole = all || listed_whole(spec.name);
        tools.push_back({
            {"name", spec.name},
            {"description", whole ? spec.description : first_sentence(spec.description)},
            {"inputSchema", whole ? spec.input_schema : json{{"type", "object"}}},
            {"annotations",
             {{"readOnlyHint", spec.read_only}, {"destructiveHint", spec.destructive}, {"openWorldHint", false}}},
        });
    }
    return tools;
}

json to_call_tool_result(const CommandResult& result) {
    json content = json::array();
    content.push_back({{"type", "text"}, {"text", dump(result.data)}});
    for (const ImageResult& image : result.images) {
        content.push_back({
            {"type", "image"},
            {"data", mcp::base64_encode(image.bytes.data(), image.bytes.size())},
            {"mimeType", image.mime_type},
        });
    }
    return {{"content", content}, {"isError", !result.ok}};
}

mcp::Server make_mcp_server(CommandProcessor& processor, bool all_tools) {
    return mcp::Server(
        {"shapeword", kVersion, kInstructions},
        [&processor, all_tools] { return tool_definitions(processor, all_tools); },
        [&processor, all_tools](const std::string& name, const json& arguments) {
            if (processor.find(name) == nullptr) {
                throw mcp::UnknownToolError("Unknown tool: " + name);
            }
            CommandResult result = processor.execute(name, arguments);
            if (!result.ok && !all_tools && !listed_whole(name) && result.data.is_object()) result.data["help"] = "tool_help {\"tools\": [\"" + name + "\"]} gives its arguments";
            std::fprintf(stderr, "[shapeword] %s: %s\n", name.c_str(),
                         result.ok ? "ok" : result.data.value("error", "failed").c_str());
            return to_call_tool_result(result);
        });
}

}  // namespace shapeword::app
