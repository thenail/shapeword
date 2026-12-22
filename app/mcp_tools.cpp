#include "mcp_tools.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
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
    "Shapeword is a 3D modeling engine. The user can watch what you build, live, by opening Shapeword from the "
    "Windows Start menu (or running shapeword --watch); tell them so if they want to see it as you work. "
    "Conventions: units are meters, Z is up, "
    "and the ground is the XY plane at z = 0. Rotations are XYZ Euler angles in degrees, as in Blender. "
    "Primitives are centered on their location and use Blender's default sizes (a default cube spans -1..1). "
    "Work with apply_scene: plan the whole scene, then describe all of it, with floor, walls, furniture, materials, "
    "lights and camera, in one call. The result has the picture and the scene check's warnings; correct everything you see "
    "in the next call. Turns cost far more than calls: give calls that do not wait for each other in one turn. "
    "Later changes go the same way, with only the fields that change. Its entries use the other tools' "
    "arguments; those tools are for what has no words there. "
    "Do not work out heights: give a location as [x, y] and say what the thing stands on (\"on\": an object or "
    "\"ground\"); build something of several parts around a main part, the others with it as 'parent' and a "
    "location relative to it. Objects are referenced by "
    "their unique names. Colors are sRGB hex strings such as \"#ff8800\"; set_material lists every "
    "material setting, and the create tools take the same ones as an object in 'material'.\n"
    "Ready-made things: create_tree (round, pine, low_poly, bush), create_rock, create_furniture (table, "
    "chair, stool, bench, bookcase, sofa, armchair, crate, table_lamp, floor_lamp; material sets a preset such as walnut, leather or brass) and create_backdrop (a seamless studio "
    "sweep for product shots) build finished objects in one call, standing on the ground at their location. "
    "Use them instead of building these from primitives; different seeds give different trees and rocks. "
    "grow_hair grows grass on ground (a lawn, a meadow on terrain), fur on an animal or rug, or hair on a "
    "head, as a child object; grow it again with other settings to tune it.\n"
    "Modeling: prefer rounded edges over razor-sharp ones for manufactured things: a box with a bevel, or "
    "a bevel modifier on anything else. Use create_extrusion for custom flat profiles, create_lathe for "
    "round objects and create_tube for pipes, rails, cables and handles that follow a 3D path. For organic, "
    "smooth shapes start from a rough box-like form and add a subdivision modifier. Shape objects with "
    "add_modifier (bevel, array, mirror, boolean, subdivision, and the deformers bend, twist, taper, "
    "displace, solidify): modifiers stay "
    "adjustable, and a boolean's tool object stays hidden in the scene so moving or resizing it moves the "
    "cut. Deformers turn simple blocks into finished forms: bend a cylinder into a pipe elbow or a box into "
    "an arch, twist a column, taper a leg or a spire, displace a subdivided cube into a rock or a "
    "subdivided plane into terrain, solidify an open lathe into a lampshade or bowl with real walls. "
    "edit_faces works like Blender's edit mode on whole faces: pick them (facing \"up\" with outermost for "
    "the very top, within a box, or at a point) and inset, extrude, scale or move them: a roof pulled up and "
    "scaled to a ridge, a recessed panel (inset with a negative extrude), a raised plinth; grid [columns, "
    "rows] makes a wall of windows or a chest of drawers in one call. "
    "Order matters: put bevel after booleans to round the cut edges too (holes in curved surfaces too). "
    "weld, decimate and remesh clean meshes up: decimate lightens a heavy model, remesh turns overlapping or "
    "leaky parts into one closed shell. Results tell you about any "
    "modifier that stops working. import_gltf and export_gltf read and write .glb files (import keeps "
    "the file's parents, lights and cameras; import_gltf also reads binary .fbx files, in their own units); patterns are "
    "exported as textures. For 3D printing, export_mesh writes an STL (in millimeters) or OBJ file and "
    "names any part that is not watertight (repair: true mends them in the file); import_mesh reads OBJ "
    "(with its .mtl materials and textures) "
    "and STL.\n"
    "Materials: the quickest right look is a material preset (material \"grass\", \"oak\", \"concrete\", "
    "\"brushed_steel\", \"glass\", \"fabric\" and more, on set_material or any create tool), adjusted by color "
    "if needed; plain colors keep roughness 0.5, which looks satiny, so give ground, stone and cloth a "
    "preset or roughness 0.9. Besides color, roughness and metallic, set_material can give a surface a procedural "
    "pattern (checker, stripes, bricks, tiles, wood, marble, noise) in a second color, with pattern_scale the size "
    "of one repeat in meters. Use them instead of plain colors where real things have texture: wood for "
    "furniture, bricks for walls, tiles for kitchens and bathrooms, marble or noise for stone. flat_shading true gives the faceted low-poly look "
    "(low-poly trees, rocks, islands, gems): each face is lit as one flat plane. bump (meters, e.g. 0.003) "
    "gives a pattern real relief in the light: mortar joints, wood grain, tile gaps, cracks in stone. "
    "subsurface 1 lets light into the material, where it spreads before coming out (wax, candles, soap, "
    "skin, jade, milk, fruit, marble); subsurface_radius is how far it travels (0.005-0.05 m).\n"
    "Glass and glow: transmission 1 makes glass (windows, bottles, water; ior 1.5 glass, 1.33 water; keep "
    "roughness low, raise it for frosted glass; color tints it). emission with emission_strength makes a "
    "surface glow: 0.5-1 for screens, signs and displays that should keep their color (from about 2 they turn white), 3-6 for neon, 5-20 for lamp shades and light panels; in render_image glowing "
    "surfaces light the scene, so a dark room can be lit by them alone.\n"
    "Volumes: set_material volume_density fills an object with a medium in place of its surface: smoke and mist "
    "(0.5-2), a cloud (a ball or box with volume_noise 1, density 5-20, white), fire or glowing gas (a dark color with "
    "emission), and with transmission 1 a glass filled with tinted water or a drink (density 0.2-2, the liquid's color). "
    "volume_anisotropy 0.3-0.8 makes clouds and mist glow when looking toward the sun. They show in render_image.\n"
    "Images: set_material 'image' puts a PNG or JPEG file on a surface (posters, labels, photos, logos); "
    "'fit' stretches it once over each side, 'tile' repeats it. To wrap an image around a curved shape add "
    "a uv_project modifier: cylinder for a label around a bottle, sphere for a globe, unwrap for characters, animals and smooth curved shapes (cut into a few large pieces with little stretch; 'seams' paths choose where), smart for anything else. Texture maps (from photo-scanned "
    "or game material packs) go on the same way: normal_map for dents, grooves and weave that catch the light, roughness_map (shiny "
    "and dull patches), metallic_map, occlusion_map (dark creases) and emission_map (glowing parts); grey or packed glTF pictures both work. "
    "import_gltf keeps a model's maps. See-through parts: a PNG with transparent pixels is cut out along them (alpha_mode mask: "
    "a leaf, fence, lace, stencil or decal on a plain plane, with real holes in its shadow); scatter leaf or grass cards for "
    "foliage. opacity below 1 (alpha_mode blend) makes a surface partly there: sheer curtains, veils, smoke and cloud cards; "
    "use transmission for glass. Text: create_text makes extruded 3D letters "
    "in an installed font (list_fonts shows them).\n"
    "Light and camera: the sun and the surroundings (set_environment) light everything; with "
    "view_transform \"agx\" bright light rolls off softly as in Blender instead of burning out to white "
    "(use it for white products and bright scenes), and exposure brightens or darkens the whole picture "
    "in stops. place_on puts a camera or lamp a height above uneven ground. sky \"studio\" "
    "(default) suits products; sky \"sky\" is a daylight sky that follows the sun (low sun: warm sunset) "
    "for outdoor scenes; sky \"image\" with an .hdr panorama gives realistic light and reflections. Add "
    "point or spot lights with create_light for lamps and mood, aimed with look_at; an area light is a "
    "glowing rectangle (softbox, ceiling panel, window light) for the softest light and shadows. "
    "set_environment fog fills the air (0.02-0.2 for haze and depth, more for thick mist), and lights then "
    "show beams through it; fog_height keeps it low as ground fog over fields and water, and fog_anisotropy 0.3-0.8 "
    "makes the air glow around the sun and lamps. create_camera saves a "
    "viewpoint; capture_view view \"camera\" renders through it as a final image; fstop with focus_on "
    "gives render_image a depth of field.\n"
    "Animation: set_keyframe records location, rotation or scale at a time in seconds (smooth, linear or "
    "step between keys; ease_in speeds up into the next key like a fall, ease_out slows into it like a "
    "throw; ease_in_out stops at both keys; back overshoots and settles like a pop, bounce lands and bounces "
    "like a dropped ball, elastic springs in; key scale separately around a contact for squash); capture_view 'time' shows a moment, set_time moves the scene there, Space in the "
    "viewer plays it, and export_gltf exports it. For motion along a route (a car on a road, a train, a "
    "camera fly-through, laps) use follow_path with a few points instead of many location keys: it moves "
    "smoothly and faces the way it goes; bank leans it into turns (bikes, planes) and follow_up lets it "
    "roll through loops (a roller coaster). track_object keeps a camera or light facing a moving subject; "
    "both together make a tracking shot.\n"
    "Characters and machines that bend: create_bones makes a skeleton of bones from joint to joint "
    "(mirror makes the right side from the left), bind_skin binds one smooth mesh to it (a body from "
    "spheres and cylinders unioned and remeshed, a tail, a tentacle) so it bends at the joints, and "
    "'parts' hangs rigid pieces on a bone (a robot arm's segments, a hat). pose_bones turns bones by "
    "degrees from rest or lets a hand or foot reach a point or object, and with 'time' keys the pose: "
    "key a few poses (a walk is contact, passing, contact) and move the root bone to travel. Give the "
    "mesh rows where it bends (remesh or subdivision): long triangles across a joint cannot bend; "
    "bind_skin preserve_volume keeps twisted and sharply bent joints from pinching, smooth softens them. "
    "set_ik keeps a hand or foot on a target object at every moment (key the target: feet stay planted "
    "while the body moves), with a pole object for the knee or elbow. "
    "import_gltf brings rigged characters with their bones, weights and animations, each as a clip; "
    "pose_bones and keys work on them too. For animations in files of their own (character@Run.fbx, "
    "Mixamo animations, animation packs), import the character, then the file with rig set to one of its bones; "
    "animations made for another humanoid skeleton are retargeted onto it (bone_map pairs bones whose names say nothing).\n"
    "Clips: key one cycle of a motion (a walk, a wave), make it a clip with create_clip, and play_clip "
    "it as often as needed: repeat or until loops it, speed and blend change and smooth it, and plays "
    "without a start follow each other (walk, then run, then idle). To walk a character along a route, "
    "give its root bone a follow_path with timing linear and play_clip the walk with pace_path: true, "
    "so the feet stay planted instead of sliding.\n"
    "Shape keys: for faces, squash and bulges give a mesh shape keys with create_shape_key (from a "
    "deformer, from a copy of the mesh, or pull for a bump around a point) and set or key their weights "
    "with set_shape_key; 1 is the whole shape and keys add. They come before the skin, so they move "
    "with the bones, and clips and glTF carry them.\n"
    "Layout: never compute heights by hand. set_relations says where things stand (on, against, beside, inside, "
    "between, facing another object) and keeps it true when that object moves or changes size; place_on drops objects onto what is below them (a lamp on a "
    "desk, plates on a table, a car on a road; 'onto' picks the surface), align_objects and "
    "distribute_objects line things up and space them, and scatter_objects covers a surface with copies "
    "(forests, rocks, crowds, books); build a multi-part thing (a tree from trunk and crown, a lamp) as "
    "a parent with children (set_parent) and scatter the parent, and every copy gets all its parts. "
    "place_along_path lines copies up along a path at even steps (fence posts, street lamps with an "
    "'offset' beside a road, an avenue of trees, a ring of columns) instead of placing each by hand. "
    "For something that must bend to the surface under it (a path or road over hills, a rug, a label or "
    "lettering on a curved bottle) add a conform modifier with 'object' the surface. raycast tells what is at a spot and how high; measure tells whether "
    "two objects touch, overlap or float apart. On uneven ground (terrain, a displaced plane, rocks) never "
    "guess z: create the objects anywhere above it, then place_on them onto it. For a natural jumble "
    "(fruit in a bowl, a heap of rocks or crates, dice on a table, toppled books) create the things above "
    "where they belong, turned every which way, and drop_objects them: they fall and settle on "
    "everything and each other. For fabric (a tablecloth, a blanket on a bed, a towel over a chair, a "
    "curtain, a flag) place a plane above where it lands, or where it hangs, and simulate_cloth it: it "
    "drapes over everything as real cloth, pin 'top' hangs a curtain, wind makes a flag stream, and "
    "animate records the motion. Both are pushed and carried by whatever is animated: a cape (a plane "
    "behind a walking character, its top at the shoulders) with pin 'top' and pin_to the character "
    "follows the walk; a keyed paddle sweeps dropped crates along.\n"
    "Check your work: capture_view, render_image and export_gltf warn about mistakes that are hard to see "
    "(two faces in the same plane, which flicker as z-fighting; objects floating a few millimeters above "
    "what they should stand on, or left hanging above what they belong on; objects hidden inside others or buried under uneven ground; a light inside an opaque bulb or shade; glass "
    "without thickness; a camera blocked by something right in front of it), naming the objects and the fix; check_scene lists them all. Fix them before "
    "you finish: a decal, rug or label needs a gap of about 1 mm above the surface under it. render_image, and capture_view "
    "through a camera, also warn when most of the picture is blown out to white or lost in black: then "
    "adjust the lights before going on.\n"
    "Structure: set_parent attaches objects to a parent so they move, turn and animate with it (wheels on a "
    "car, things on a table, a camera on a rig); a child's location is then relative to its parent. Parent a "
    "roof, door or lid to its main object before you place_on or move that object, or they stay behind.\n"
    "Saving: save_scene keeps the whole scene in a .shapeword file (folder true: a folder for git) and open_scene loads one; get_scene shows "
    "the file and whether there are unsaved changes. Save when a piece of work is done; export_gltf is for "
    "other programs.\n"
    "Final images: render_image path-traces the view through a camera (soft shadows from every light, "
    "bounce light, real reflections, refraction in glass, light from glowing surfaces) and removes the "
    "remaining noise. 'samples' is the most a pixel gets: smooth "
    "areas stop early, so asking for more costs time only where the image is still noisy. It takes "
    "seconds to minutes, so build and check with capture_view and render when "
    "the scene is done. frame_start and frame_end render an animation to numbered PNG files and return a "
    "contact sheet to check it; gif true also saves a looping GIF and video true an H.264 .mp4 to watch or "
    "share, motion_blur 0.5 smears what moves like a film camera, and skip_existing true resumes a stopped "
    "render. Before a long animation render, check the motion with capture_view frame_start/frame_end "
    "(a preview .mp4 in seconds).\n"
    "Large scenes: group objects with set_collection (furniture, walls, trees) and hide, delete or export a "
    "collection at once; get_scene with 'summary', 'collection' or 'parent' keeps listings short.\n"
    "Several agents: every result reports the scene's 'revision'. When other agents may edit the same "
    "scene, pass expected_revision (the revision your plan is based on) to changing commands; if it would "
    "change an object that another changed meanwhile, the command does nothing and names it, so look again and decide. "
    "Undo is shared by everyone.\n"
    "Changing something you made: change its 'make' (a longer table, other text) "
    "instead of scaling it or making it again.\n"
    "Fewer calls: put steps you already know into one run_tools call, such as apply_scene and then save_scene, "
    "instead of calling tools one by one.\n"
    "Workflow: call get_scene_document to see what exists. After building or changing something with other tools, call capture_view "
    "(shading wireframe or xray shows hidden parts and topology) "
    "to look at the result and fix what looks wrong; use several views (front, right, top) when alignment "
    "matters, and focus on an object for a close look at details. Renders include sun shadows on the "
    "ground, which show whether things rest on it or float. Every change can be reverted with undo.";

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

json tool_definitions(const CommandProcessor& processor) {
    json tools = json::array();
    for (const CommandSpec& spec : processor.commands()) {
        tools.push_back({
            {"name", spec.name},
            {"description", spec.description},
            {"inputSchema", spec.input_schema},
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

mcp::Server make_mcp_server(CommandProcessor& processor) {
    return mcp::Server(
        {"shapeword", kVersion, kInstructions},
        [&processor] { return tool_definitions(processor); },
        [&processor](const std::string& name, const json& arguments) {
            if (processor.find(name) == nullptr) {
                throw mcp::UnknownToolError("Unknown tool: " + name);
            }
            const CommandResult result = processor.execute(name, arguments);
            std::fprintf(stderr, "[shapeword] %s: %s\n", name.c_str(),
                         result.ok ? "ok" : result.data.value("error", "failed").c_str());
            return to_call_tool_result(result);
        });
}

}  // namespace shapeword::app
