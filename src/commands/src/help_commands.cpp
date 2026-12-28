// tool_help: what a tool takes, and how to go about things. The tool list itself says only what each tool is
// for, since everything in it is read again at every turn.

#include <algorithm>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"

namespace shapeword {
namespace detail {
namespace {

const std::vector<std::pair<const char*, const char*>>& help_topics() {
    static const std::vector<std::pair<const char*, const char*>> topics = {
        {"ready_made", R"txt(create_tree (round, pine, low_poly, bush, houseplant: with real branches and leaves, so never build leaves by hand or grow them with grow_hair), create_rock, create_furniture (table, chair, stool, bench, bookcase, sofa, armchair, lounge_chair, counter, curtains, cushion, picture, books, crate, table_lamp, floor_lamp; material sets a preset such as walnut, leather or brass; style modern, classic or simple) and create_backdrop (a seamless studio sweep for product shots) build finished objects in one call, standing on the ground at their location. Use them instead of building these from primitives; different seeds give different trees and rocks. A room looks lived in when its things do: a bookcase with filled 0.8, a sofa with cushions 3, curtains at the window (as wide as the window and 1 to 1.4 m more, turned so that their back is to the wall), a picture on the wall, a counter with splashback 0.5 so that its tiles have a wall (their glaze is teal; an accent_color for them should be a clear color too, a pale one looks like paper). A seat beside a sofa is an armchair or lounge_chair; a chair belongs at a table or desk. Lamps come lit, with a warm shade and a light that suits a room in the evening: leave both as they are unless the request says otherwise. Order of work: large furniture, then small things on and around it, then light. Add what was not asked for only where the request leaves room, and say what you added. grow_hair grows grass on ground of any size in one call, dense near the active camera and thinner beyond (a lawn, a meadow or forest floor on terrain with material grass: no tufts to scatter), fur on an animal or rug, or hair on a head, as a child object; grow it again with other settings to tune it.)txt"},
        {"modeling", R"txt(prefer rounded edges over razor-sharp ones for manufactured things: a box with a bevel, or a bevel modifier on anything else. Use create_extrusion for custom flat profiles, create_lathe for round objects create_tube for pipes, rails, cables and handles that follow a 3D path, create_loft for smooth bodies through cross-sections (cars, hulls, bottles, shoes) and create_terrain for hills, mountains, dunes and islands. For organic, smooth shapes start from a rough box-like form and add a subdivision modifier, or shape a ball or box with sculpt: strokes that raise, carve, smooth, crease, fold or roughen (heads, creatures, rocks, cloth folds). Shape objects with add_modifier (bevel, array, mirror, boolean, subdivision, and the deformers bend, twist, taper, displace, solidify): modifiers stay adjustable, and a boolean's tool object stays hidden in the scene so moving or resizing it moves the cut. Deformers turn simple blocks into finished forms: bend a cylinder into a pipe elbow or a box into an arch, twist a column, taper a leg or a spire, displace a subdivided cube into a rock or a subdivided plane into terrain, solidify an open lathe into a lampshade or bowl with real walls. edit_faces works like Blender's edit mode on whole faces: pick them (facing "up" with outermost for the very top, within a box, or at a point) and inset, extrude, scale or move them: a roof pulled up and scaled to a ridge, a recessed panel (inset with a negative extrude), a raised plinth; grid [columns, rows] makes a wall of windows or a chest of drawers in one call. Order matters: put bevel after booleans to round the cut edges too (holes in curved surfaces too). weld, decimate and remesh clean meshes up: decimate lightens a heavy model, remesh turns overlapping or leaky parts into one closed shell. Results tell you about any modifier that stops working. import_gltf and export_gltf read and write .glb files (import keeps the file's parents, lights and cameras; import_gltf also reads binary .fbx files, in their own units); patterns are exported as textures. For 3D printing, export_mesh writes an STL (in millimeters) or OBJ file and names any part that is not watertight (repair: true mends them in the file); import_mesh reads OBJ (with its .mtl materials and textures) and STL.)txt"},
        {"materials", R"txt(the quickest right look is a material preset (material "grass", "oak", "concrete", "brushed_steel", "glass", "fabric" and more, on set_material or any create tool), adjusted by color if needed; plain colors keep roughness 0.5, which looks satiny, so give ground, stone and cloth a preset or roughness 0.9. Besides color, roughness and metallic, set_material can give a surface a procedural pattern (checker, stripes, bricks, tiles, wood, marble, noise, grass) in a second color, with pattern_scale the size of one repeat in meters. For a look no preset or pattern has, get_material opens any of them as a node graph to change and give back as set_material's 'graph'. Use patterns instead of plain colors where real things have texture: wood for furniture, bricks for walls, tiles for kitchens and bathrooms, marble or noise for stone. flat_shading true gives the faceted low-poly look (low-poly trees, rocks, islands, gems): each face is lit as one flat plane. bump (meters, e.g. 0.003) gives a pattern real relief in the light: mortar joints, wood grain, tile gaps, cracks in stone. subsurface 1 lets light into the material, where it spreads before coming out (wax, candles, soap, skin, jade, milk, fruit, marble); subsurface_radius is how far it travels (0.005-0.05 m).)txt"},
        {"glass_and_glow", R"txt(transmission 1 makes glass (windows, bottles, water; ior 1.5 glass, 1.33 water; keep roughness low, raise it for frosted glass; color tints it). emission with emission_strength makes a surface glow: 0.5-1 for screens, signs and displays that should keep their color (from about 2 they turn white), 3-6 for neon, 5-20 for lamp shades and light panels; in render_image glowing surfaces light the scene, so a dark room can be lit by them alone.)txt"},
        {"volumes", R"txt(set_material volume_density fills an object with a medium in place of its surface: smoke and mist (0.5-2), a cloud (a ball or box with volume_noise 1, density 5-20, white), fire or glowing gas (a dark color with emission), and with transmission 1 a glass filled with tinted water or a drink (density 0.2-2, the liquid's color). volume_anisotropy 0.3-0.8 makes clouds and mist glow when looking toward the sun. They show in render_image.)txt"},
        {"images", R"txt(set_material 'image' puts a PNG or JPEG file on a surface (posters, labels, photos, logos); 'fit' stretches it once over each side, 'tile' repeats it. To wrap an image around a curved shape add a uv_project modifier: cylinder for a label around a bottle, sphere for a globe, unwrap for characters, animals and smooth curved shapes (cut into a few large pieces with little stretch; 'seams' paths choose where), smart for anything else. Texture maps (from photo-scanned or game material packs) go on the same way: normal_map for dents, grooves and weave that catch the light, roughness_map (shiny and dull patches), metallic_map, occlusion_map (dark creases) and emission_map (glowing parts); grey or packed glTF pictures both work. import_gltf keeps a model's maps. See-through parts: a PNG with transparent pixels is cut out along them (alpha_mode mask: a leaf, fence, lace, stencil or decal on a plain plane, with real holes in its shadow); scatter leaf or grass cards for foliage. opacity below 1 (alpha_mode blend) makes a surface partly there: sheer curtains, veils, smoke and cloud cards; use transmission for glass. Text: create_text makes extruded 3D letters in an installed font (list_fonts shows them).)txt"},
        {"light_and_camera", R"txt(start with a look, set_environment look or apply_scene's environment: "product" for things on a backdrop (light_from "left" or "right" when the light is to come from one side), "interior" for a room by day, "evening" for a room or street with its lamps on. They place soft boxes, strips and window light and measure the exposure, better than lights by hand. Otherwise: the sun and the surroundings (set_environment) light everything; with view_transform "agx" bright light rolls off softly as in Blender instead of burning out to white (use it for bright scenes), and exposure brightens or darkens the whole picture in stops. place_on puts a camera or lamp a height above uneven ground. sky "studio" (default) suits models; sky "sky" is a daylight sky that follows the sun (low sun: warm sunset) for outdoor scenes; sky "dusk" is the sky while the sun sets, orange toward it and violet across from it; sky "image" with an .hdr panorama gives realistic light and reflections. With look "product" make no lights of your own and leave the strength and place of its lights as they are: dimming the front light to make lettering stand out turns the whole thing grey. A product is looked at closely, so give it the shape a designer would where the request leaves room: a profile with a rounded foot and soft shoulders rather than a plain cylinder, a lid with a rim and a handle or knob, a neck or seam where parts meet. Raised or embossed lettering is part of the thing: make it of the same material unless another is asked for, bold, about an eighth of the thing's height and no wider than two thirds of it, 2-3 mm proud with a small bevel; when it is faint, make it deeper. Glazed ceramic, lacquer and glass want roughness 0.05, so that they mirror the soft boxes crisply. Look at things with lettering almost level, elevation 3-6, or the line sags at its ends. With "interior" and "evening" make the lamps yourself, and leave the sun, sky and daylight to the look: it aims the sun so that it draws the window on the wall the camera looks at. Build a room as rooms are, with a ceiling and every wall but the one behind the camera; put the camera about 1.2 m high and level (24-35 mm), so that neither floor nor ceiling fills the picture, the seats 0.4 m around the table, and ground 200 m wide outside. Give beside a look only what must be otherwise, and ask for it again after large changes. bloom 0.3 lets lamps and neon glow in render_image. Add point or spot lights with create_light for lamps and mood, aimed with look_at; an area light is a glowing rectangle (softbox, ceiling panel, window light) for the softest light and shadows. set_environment fog fills the air (0.02-0.2 for haze and depth, more for thick mist), and lights then show beams through it; fog_height keeps it low as ground fog over fields and water, and fog_anisotropy 0.3-0.8 makes the air glow around the sun and lamps. create_camera saves a viewpoint; capture_view view "camera" renders through it as a final image; fstop with focus_on gives render_image a depth of field.)txt"},
        {"animation", R"txt(set_keyframe records location, rotation or scale at a time in seconds (smooth, linear or step between keys; ease_in speeds up into the next key like a fall, ease_out slows into it like a throw; ease_in_out stops at both keys; back overshoots and settles like a pop, bounce lands and bounces like a dropped ball, elastic springs in; key scale separately around a contact for squash); capture_view 'time' shows a moment, set_time moves the scene there, Space in the viewer plays it, and export_gltf exports it. For motion along a route (a car on a road, a train, a camera fly-through, laps) use follow_path with a few points instead of many location keys: it moves smoothly and faces the way it goes; bank leans it into turns (bikes, planes) and follow_up lets it roll through loops (a roller coaster). track_object keeps a camera or light facing a moving subject; both together make a tracking shot.)txt"},
        {"bodies", R"txt(make {"body": joints} (create_body) makes any animal, person, creature, robot, toy or plant-like figure as one finished body. Never build a figure from spheres and tubes, and add no fur, eyes or skin of your own.
Think of a stick figure at rest that faces -Y, x to its left side, feet on z = 0, in real meters. Give a joint wherever the outline is thickest, thinnest or bends: size is how thick it is there [across x, along y, up z], and the body runs smoothly from one to the next. Muscles, cheeks, a belly are joints too, or bigger sizes. Names ending in .L make the right side too. Look at the outline from the side first: most of a likeness is there.
Four legs (h = height of the back): Hips, Belly (slimmer), Chest (deepest, forward), Neck, Head, Muzzle, Nose; Shoulder.L beside the chest, Elbow.L behind it at 0.55 h, Wrist.L at 0.25 h, Paw.L forward of it; Thigh.L big beside the hips, Knee.L forward at 0.5 h, Hock.L far back at 0.3 h and thin, Foot.L forward of it; Tail 1 to 4. Two legs, person of 1.75 m: Hips 0.95, Waist 1.1, Chest 1.32, Collar 1.45, Neck 1.52, Jaw 1.6, Head 1.69 (0.155 wide, 0.195 deep, 0.2 high), Shoulder.L x 0.19 at 1.40, Elbow.L 1.12, Wrist.L 0.88, Palm.L, five fingers of size 0.016-0.02 to 0.70, Thigh.L x 0.09, Knee.L 0.5, Calf.L 0.34 set back, Ankle.L 0.1, Heel.L, Toes.L; a child or toy has a far bigger head. Wings: joints along the arm and fingers, and 'webs' for the skin between.
Ears: a broad joint in the skull, a small one at the tip, and a carve along the inner side with a lighter mark. Eyes: 'at' is the eyeball's middle, just under the skin of the head as the sizes make it (check: distance from the head's middle a little less than its half size there); animals look sideways ([1, -1, 0]). Mouth: a carve path across the front, very low (size [0.006, 0.02, 0.003] for a face 0.15 wide), 'mirror' false when the path crosses the middle. Nose, claws, beak, horns: joints with fur 0, low roughness and a color of their own.
Color runs over softly between joints ('fade' 0 for a sleeve, a boot, a collar); 'marks' are for bibs, cheeks, masks, stripes, spots, brows, hair on a head (a mark with color and fur). A mark takes all skin inside its ellipsoid, so make it stick out. fur is a length: fox 0.02 on the body, 0.006 on face and legs, 0.05 on the tail; mice 0.005; long hair 0.2 with droop 1. It covers eyes if it is long around them: give the face short fur with a mark.
Robots and machines: join "hard" for all; each joint is a shell or a ball of its own, 'round' 0.3-0.6 for panels, 'limb' a rod from the joint before, 'metallic', 'roughness' and 'color' by joint, 'glow' for lamps, an eye with 'open' 0 is a lens. Give them many parts: collar rings, knee caps, vents (carve), fingers with two joints each.
Pose with 'turn' (degrees, turns all that hangs from the joint): elbow of a hanging arm [-60, 0, 0] lifts the forearm forward; Head [0, 0, 25] looks to its left; bring the weight over one leg, and no pose is symmetric: say "Knee.R": {"turn": ...} for the other side. To animate it say 'bones': true: every joint becomes a bone of the same name ("Robot Knee.L") that turns all that hangs from it, as 'turn' does; key them with pose_bones and make a clip of the cycle (tool_help topics characters, clips). Turning about x, a hanging limb swings forward with minus and back with plus: elbows bend with minus, knees with plus. A walk: legs half a cycle apart, the thigh's joint from -25 to 25, the knee 5 to 50 while its foot swings forward, the ankle turned against both so that the standing sole lies flat, toes up at the heel's strike, arms against the legs, the hips a little higher in mid-step and lower when the legs are apart. Things in a hand: bones too, with the hand's bone as their 'parent'.
Later changes name only what differs: {"Fox": {"make": {"body": {"Ear.L": {"size": [0.07, 0.03, 0.06]}}}}}; lists (marks, carve, eyes, webs) are given whole.
Then look at it large from the side and the front, compare with what you know of the real one, and settle proportions, face and pose with try_values: it shows nine versions at once. Two or three rounds on the head are worth more than anything else.)txt"},
        {"characters", R"txt(create_bones makes a skeleton of bones from joint to joint (mirror makes the right side from the left), bind_skin binds one smooth mesh to it (a body from spheres and cylinders unioned and remeshed, a tail, a tentacle) so it bends at the joints, and 'parts' hangs rigid pieces on a bone (a robot arm's segments, a hat). pose_bones turns bones by degrees from rest or lets a hand or foot reach a point or object, and with 'time' keys the pose: key a few poses (a walk is contact, passing, contact) and move the root bone to travel. Give the mesh rows where it bends (remesh or subdivision): long triangles across a joint cannot bend; bind_skin preserve_volume keeps twisted and sharply bent joints from pinching, smooth softens them. set_ik keeps a hand or foot on a target object at every moment (key the target: feet stay planted while the body moves), with a pole object for the knee or elbow. import_gltf brings rigged characters with their bones, weights and animations, each as a clip; pose_bones and keys work on them too. For animations in files of their own (character@Run.fbx, Mixamo animations, animation packs), import the character, then the file with rig set to one of its bones; animations made for another humanoid skeleton are retargeted onto it (bone_map pairs bones whose names say nothing).)txt"},
        {"clips", R"txt(key one cycle of a motion (a walk, a wave), make it a clip with create_clip, and play_clip it as often as needed: repeat or until loops it, speed and blend change and smooth it, and plays without a start follow each other (walk, then run, then idle). To walk a character along a route, give its root bone a follow_path with timing linear and play_clip the walk with pace_path: true, so the feet stay planted instead of sliding. apply_scene writes clips as text too: 'clips' with their length, tracks of keys and plays. set_on_click makes a part move when the user clicks it in the Shapeword window (a lid, a drawer, a wheel), and explode_objects animates a model coming apart.)txt"},
        {"shape_keys", R"txt(for faces, squash and bulges give a mesh shape keys with create_shape_key (from a deformer, from a copy of the mesh, or pull for a bump around a point) and set or key their weights with set_shape_key; 1 is the whole shape and keys add. They come before the skin, so they move with the bones, and clips and glTF carry them.)txt"},
        {"layout", R"txt(never compute heights by hand. set_relations says where things stand (on, against, beside, inside, between, facing another object) and keeps it true when that object moves or changes size; place_on drops objects onto what is below them (a lamp on a desk, plates on a table, a car on a road; 'onto' picks the surface), align_objects and distribute_objects line things up and space them, and scatter_objects covers a surface with copies (forests, rocks, crowds, books; the few that fall into the picture by chance are seldom enough: 'in_view' 8 or so places that many where the camera sees them); build a multi-part thing (a tree from trunk and crown, a lamp) as a parent with children (set_parent) and scatter the parent, and every copy gets all its parts. place_along_path lines copies up along a path at even steps (fence posts, street lamps with an 'offset' beside a road, an avenue of trees, a ring of columns) instead of placing each by hand. For something that must bend to the surface under it (a path or road over hills, a rug, a label or lettering on a curved bottle) add a conform modifier with 'object' the surface. raycast tells what is at a spot and how high; measure tells whether two objects touch, overlap or float apart. On uneven ground (terrain, a displaced plane, rocks) never guess z: create the objects anywhere above it, then place_on them onto it. For a natural jumble (fruit in a bowl, a heap of rocks or crates, dice on a table, toppled books) create the things above where they belong, turned every which way, and drop_objects them: they fall and settle on everything and each other. For fabric (a tablecloth, a blanket on a bed, a towel over a chair, a curtain, a flag) place a plane above where it lands, or where it hangs, and simulate_cloth it: it drapes over everything as real cloth, pin 'top' hangs a curtain, wind makes a flag stream, and animate records the motion. Both are pushed and carried by whatever is animated: a cape (a plane behind a walking character, its top at the shoulders) with pin 'top' and pin_to the character follows the walk; a keyed paddle sweeps dropped crates along. A camera with 'frames' (set_relations) stands where the objects named fill its picture and keeps doing so; drop_objects keep: true lets a pile fall again when what it lies in changes; set_recipe on the group of scattered copies scatters them again.)txt"},
        {"checking", R"txt(capture_view, render_image and export_gltf warn about mistakes that are hard to see (two faces in the same plane, which flicker as z-fighting; objects floating a few millimeters above what they should stand on, or left hanging above what they belong on; objects hidden inside others or buried under uneven ground; a light inside an opaque bulb or shade; glass without thickness; a camera blocked by something right in front of it), naming the objects and the fix; check_scene lists them all. Fix them before you finish: a decal, rug or label needs a gap of about 1 mm above the surface under it. render_image, and capture_view through a camera, also warn when most of the picture is blown out to white or lost in black: then adjust the lights before going on.)txt"},
        {"structure", R"txt(set_parent attaches objects to a parent so they move, turn and animate with it (wheels on a car, things on a table, a camera on a rig); a child's location is then relative to its parent. Parent a roof, door or lid to its main object before you place_on or move that object, or they stay behind.)txt"},
        {"saving", R"txt(save_scene keeps the whole scene in a .shapeword file (folder true: a folder for git) and open_scene loads one; get_scene shows the file and whether there are unsaved changes. Save when a piece of work is done; export_gltf is for other programs.)txt"},
        {"final_images", R"txt(render_image path-traces the view through a camera (soft shadows from every light, bounce light, real reflections, refraction in glass, light from glowing surfaces) and removes the remaining noise. 'samples' is the most a pixel gets: smooth areas stop early, so asking for more costs time only where the image is still noisy. It takes seconds to minutes, so build and check with capture_view and render when the scene is done, with purpose "final": the first time in a scene nothing is saved yet, but you get a small picture with what Shapeword finds wrong in it and questions to look at it with; list all that is wrong, correct it, and make the same call again with the list as 'corrected'. purpose "review" gives that look whenever you want it, "draft" a quick small picture. frame_start and frame_end render an animation to numbered PNG files and return a contact sheet to check it; gif true also saves a looping GIF and video true an H.264 .mp4 to watch or share, motion_blur 0.5 smears what moves like a film camera, and skip_existing true resumes a stopped render. Before a long animation render, check the motion with capture_view frame_start/frame_end (a preview .mp4 in seconds). For pictures of a design for 3D printing (a 3MF or STL) present_model does the staging, light and cameras in one call.)txt"},
        {"large_scenes", R"txt(for grass on a whole landscape, place the camera, then grow_hair on the terrain once, last. group objects with set_collection (furniture, walls, trees) and hide, delete or export a collection at once; get_scene with 'summary', 'collection' or 'parent' keeps listings short.)txt"},
        {"several_agents", R"txt(every result reports the scene's 'revision'. When other agents may edit the same scene, pass expected_revision (the revision your plan is based on) to changing commands; if it would change an object that another changed meanwhile, the command does nothing and names it, so look again and decide. Undo is shared by everyone.)txt"},
    };
    return topics;
}

std::vector<std::string> names_in(const json& args, const char* key) {
    std::vector<std::string> out;
    if (!args.contains(key)) return out;
    const json list = args.at(key).is_array() ? args.at(key) : json::array({args.at(key)});
    for (const json& name : list) {
        if (!name.is_string()) throw std::invalid_argument(std::string("'") + key + "' must be names");
        out.push_back(name.get<std::string>());
    }
    return out;
}

// The longest answer: apps cut longer ones off, or put them in a file the AI cannot always read.
constexpr std::size_t kLongest = 45'000;

std::string argument_text(const json& schema);

// What an argument takes, in a few characters: number 0..1, one|two, [number x3], {at*: ..., by: ...}.
std::string type_text(const json& schema) {
    std::string out;
    if (schema.contains("enum")) {
        for (const json& value : schema["enum"]) out += (out.empty() ? "" : "|") + (value.is_string() ? value.get<std::string>() : value.dump());
        return out;
    }
    if (schema.contains("anyOf")) {
        for (const json& one : schema["anyOf"]) out += (out.empty() ? "" : " or ") + type_text(one);
        return out;
    }
    const json type = schema.value("type", json("any"));
    out = type.is_string() ? type.get<std::string>() : type.dump();
    const auto range = [&](const char* low, const char* high, const char* before, const char* between) {
        const bool least = schema.contains(low), most = schema.contains(high);
        if (!least && !most) return std::string();
        if (least && most && schema[low] == schema[high]) return before + schema[low].dump();
        return before + (least ? schema[low].dump() : "") + between + (most ? schema[high].dump() : "");
    };
    if (out == "array") {
        return "[" + type_text(schema.value("items", json::object())) + range("minItems", "maxItems", " x", "..") + "]";
    }
    if (out == "object" && schema.contains("properties")) {
        const json required = schema.value("required", json::array());
        std::string parts;
        for (const auto& [name, part] : schema["properties"].items()) {
            const bool needed = std::find(required.begin(), required.end(), json(name)) != required.end();
            parts += (parts.empty() ? "" : ", ") + name + (needed ? "*: " : ": ") + argument_text(part);
        }
        return "{" + parts + "}";
    }
    out += range("minimum", "maximum", " ", "..");
    if (schema.contains("exclusiveMinimum")) out += " above " + schema["exclusiveMinimum"].dump();
    if (schema.contains("exclusiveMaximum")) out += " below " + schema["exclusiveMaximum"].dump();
    return out;
}

std::string argument_text(const json& schema) {
    const std::string about = schema.value("description", std::string());
    return "(" + type_text(schema) + ")" + (about.empty() ? "" : " " + about);
}

// The tools' descriptions and arguments. What several of them take alike is written once, under 'shared'.
json tools_text(const std::vector<const CommandSpec*>& specs) {
    std::vector<std::map<std::string, std::string>> arguments;
    std::map<std::string, std::map<std::string, int>> uses;  // by argument, then by its text
    for (const CommandSpec* spec : specs) {
        std::map<std::string, std::string>& own = arguments.emplace_back();
        if (listed_whole(spec->name)) continue;
        const json properties = spec->input_schema.value("properties", json::object());
        for (const auto& [name, schema] : properties.items()) {
            if (name == "expected_revision") continue;  // the same everywhere: topic several_agents
            const std::string text = argument_text(schema);
            ++uses[name][text];
            own.emplace(name, text);
        }
    }
    json out = json::object(), shared = json::object();
    for (const auto& [name, texts] : uses) {
        const auto most = std::max_element(texts.begin(), texts.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        if (most->second > 1) shared[name] = most->first;
    }
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const CommandSpec& spec = *specs[i];
        json entry;
        if (listed_whole(spec.name)) {
            entry = {{"description", first_sentence(spec.description)}, {"arguments", "in the tool list, which has this tool in full"}};
        } else {
            entry = {{"description", spec.description}, {"arguments", json::object()}};
            for (const auto& [name, text] : arguments[i]) {
                if (shared.value(name, std::string()) == text) entry["shared"].push_back(name);
                else entry["arguments"][name] = text;
            }
            if (spec.input_schema.contains("required")) entry["required"] = spec.input_schema["required"];
        }
        out["tools"][spec.name] = std::move(entry);
    }
    if (!shared.empty()) out["shared"] = std::move(shared);
    out["reading"] = "argument: (what it takes) what it does; * marks what a part must have; a tool also takes the arguments it names under 'shared', which are described once for all";
    return out;
}

}  // namespace

void register_help_command(CommandProcessor& processor) {
    CommandSpec c;
    c.name = "tool_help";
    c.description =
        "The full description and arguments of tools, before you use one whose arguments you do not know, and guides by topic. "
        "The tool list says only what each tool is for. Ask for all you will need in one call. Without arguments: every tool in a line, and the topics.";
    std::string list;
    for (const auto& [name, unused] : help_topics()) list += std::string(list.empty() ? "\"" : ", \"") + name + "\"";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "tools": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Tool names, e.g. [\"edit_faces\", \"set_keyframe\"]. apply_scene's 'make', 'modifiers' and 'keys' take these tools' arguments too."},
            "topics": {"type": "array", "items": {"type": "string", "enum": [)" + list + R"(]}, "minItems": 1, "description": "Guides: how to go about it, and with which tools."}
        },
        "additionalProperties": false
    })");
    c.read_only = true;
    c.run = [&processor](Scene&, const json& args) {
        const std::vector<std::string> tools = names_in(args, "tools");
        const std::vector<std::string> topics = names_in(args, "topics");
        json out = json::object();
        std::vector<const CommandSpec*> specs;
        for (const std::string& name : tools) {
            const CommandSpec* spec = processor.find(name);
            if (spec == nullptr) throw std::invalid_argument("there is no tool '" + name + "'; tool_help without arguments lists them");
            if (std::find(specs.begin(), specs.end(), spec) == specs.end()) specs.push_back(spec);
        }
        for (const std::string& name : topics) {
            const auto it = std::find_if(help_topics().begin(), help_topics().end(), [&](const auto& t) { return name == t.first; });
            if (it == help_topics().end()) throw std::invalid_argument("there is no topic '" + name + "'; tool_help without arguments lists them");
            out["topics"][name] = it->second;
        }
        if (!specs.empty()) {
            // As many of the tools as fit, in the order asked for; the others are named.
            const std::size_t guides = out.dump().size();
            json left_out = json::array(), described = tools_text(specs);
            while (specs.size() > 1 && guides + described.dump().size() > kLongest) {
                left_out.insert(left_out.begin(), specs.back()->name);
                specs.pop_back();
                described = tools_text(specs);
            }
            out.update(described);
            if (!left_out.empty()) out["left_out"] = {{"tools", std::move(left_out)}, {"why", "too much for one answer: ask for these in another call"}};
        }
        if (out.empty()) {
            for (const CommandSpec& spec : processor.commands()) out["tools"][spec.name] = first_sentence(spec.description);
            for (const auto& [name, unused] : help_topics()) out["topics"].push_back(name);
        }
        return CommandResult::success(std::move(out));
    };
    processor.add(std::move(c));
}

}  // namespace detail

bool listed_whole(const std::string& name) {
    static const char* const whole[] = {"apply_scene", "get_scene_document", "run_tools", "tool_help", "capture_view", "try_values"};
    return std::find(std::begin(whole), std::end(whole), name) != std::end(whole);
}

std::string first_sentence(const std::string& text) {
    constexpr std::size_t kMost = 170;
    std::size_t end = text.find(". ");
    if (const std::size_t line = text.find('\n'); line < end) end = line;
    std::string out = text.substr(0, end);
    if (out.size() > kMost) {  // up to a break in the sentence
        std::size_t cut = std::string::npos, bracket = std::string::npos;
        int open = 0;
        for (std::size_t i = 0; i < kMost; ++i) {
            if (out[i] == '(' && open++ == 0) bracket = i;
            if (out[i] == ')') --open;
            if (open == 0 && (out[i] == ':' || out[i] == ',' || out[i] == ';') && i > 40) cut = i;
        }
        if (cut == std::string::npos) cut = open > 0 && bracket > 40 ? bracket - 1 : out.rfind(' ', kMost);
        out.resize(std::min(cut, out.size()));
    }
    while (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

}  // namespace shapeword
