# Shapeword guide

The full user guide: installing, every tool family with examples, rendering, the viewer, the command
line, building, robustness and performance. Back to the [README](../README.md); every tool and argument is in
[TOOLS.md](TOOLS.md); the phase history is in [ROADMAP.md](ROADMAP.md).

## Install

In PowerShell on Windows:

```powershell
irm https://shapeword.app/install.ps1 | iex
```

In a terminal on Linux (x64) or macOS (Apple silicon):

```sh
curl -fsSL https://shapeword.app/install.sh | sh
```

This downloads the newest release from GitHub, compares it with the release's checksums, installs it for you alone
(no administrator rights), registers it with Claude Desktop and Claude Code, and makes a first picture in the folder
`Shapeword` in your home folder. Run it again to update. Then restart Claude Desktop from its tray icon, open the
window (**Shapeword** in the Start menu, `shapeword --watch` elsewhere) and ask for something: *"Build a small wooden
table with a red ball on it."* The window fills in as the AI works (see
[Watching the AI build](#watching-the-ai-build)).

| Windows | Linux and macOS | |
|---|---|---|
| `-DryRun` | `--dry-run` | Say what would be done, and change nothing |
| `-NoSetup` | `--no-setup` | Do not register it with Claude |
| `-NoPicture` | `--no-picture` | Do not make the first picture |
| `-Uninstall` | `--uninstall` | Take it out of Claude's settings and delete it |

With an option the lines become:

```powershell
& ([scriptblock]::Create((irm https://shapeword.app/install.ps1))) -Uninstall
```

```sh
curl -fsSL https://shapeword.app/install.sh | sh -s -- --uninstall
```

Shapeword goes to `%LOCALAPPDATA%\Programs\Shapeword` on Windows, and elsewhere to `~/.local/share/shapeword` with a
link in `~/.local/bin`. The scripts are [install.ps1](../packaging/online/install.ps1) and
[install.sh](../packaging/online/install.sh).

You can also let Claude Code do it:

> Install Shapeword, a 3D engine you can drive over MCP, by following "Install" in
> https://github.com/thenail/shapeword/blob/main/docs/GUIDE.md. Do the dry run first and tell me what it will change.

### By hand

1. Download `Shapeword-1.37.0-windows-x64.zip` from the [releases](https://github.com/thenail/shapeword/releases)
   (or build it: `./build.ps1 release -Package`) and unpack it.
2. In the unpacked folder run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File install.ps1
   ```

   This needs no administrator rights. It copies Shapeword to `%LOCALAPPDATA%\Programs\Shapeword`,
   adds **Shapeword** to the Start menu and runs `shapeword --setup`, which registers it with:
   - **Claude Desktop**: adds a `shapeword` entry to `claude_desktop_config.json`, keeping your other
     settings (the previous file is kept as `.bak`). Restart Claude Desktop from its tray icon afterwards.
   - **Claude Code**: runs `claude mcp add --scope user shapeword -- <path>\shapeword.exe --mcp --headless`
     if the `claude` command is installed, so Shapeword is available in every project; otherwise it prints
     that command.

   Options: `-Window` (Shapeword opens its own window whenever the AI starts it, instead of you opening
   it from the Start menu), `-AddToPath`, `-NoSetup` (copy only), `-Uninstall`.
3. Open **Shapeword** from the Start menu and ask for something: *"Build a small wooden table with a red
   ball on it."* The window fills in as the AI works (see [Watching the AI build](#watching-the-ai-build)).

`shapeword --setup --dry-run` shows what setup would change without changing it, and
`shapeword --setup --remove` takes Shapeword out of both clients again. For another MCP client,
configure a stdio server that runs `shapeword.exe --mcp`.

### Linux and macOS

Download `Shapeword-1.37.0-linux-x64.tar.gz` or `Shapeword-1.37.0-macos-arm64.tar.gz` (Apple silicon), unpack it
where it can stay, and in that folder run:

```sh
xattr -d com.apple.quarantine shapeword   # macOS only: the program is not signed by Apple, so allow it yourself
./shapeword --setup                       # registers it with Claude Desktop and Claude Code
```

`./shapeword --watch` opens the window. MP4 video needs the ffmpeg program there (`brew install ffmpeg`, or your
distribution's package); frames and GIFs do not. Both pass the full test suite in CI, but have not been tried by hand.

### In this repository

When working in this repository, Claude Code also picks up the project's `.mcp.json`, which runs the
release build (`./build.ps1 release`).

## Examples

`examples/` holds scripts: lists of the same tool calls an AI makes, run with `shapeword --run`.
They are a quick way to see what Shapeword can do and a starting point for your own scenes.

```powershell
shapeword --run examples/still_life.json --out renders
```

| Example | Shows |
|---|---|
| `still_life.json` | A wooden table (bevels, wood pattern, mirrored legs) with a lathed vase, glass and chrome, a spot lamp, `capture_view` and `render_image` |
| `forest.json` | Terrain from a displaced, subdivided plane, 150 trees and 60 rocks scattered over it, a daylight sky |
| `turntable.json` | A drilled, beveled block turning in two seconds, rendered as 48 numbered frames |
| `pile.json` | Apples dropped into a bowl, dice thrown and books dropped on a table, rocks heaped beside it, all settled by `drop_objects` |
| `street.json` | Two townhouses and a chest of drawers shaped with `edit_faces`: grids of recessed windows, a gable roof pinched to a ridge, a parapet, raised drawer fronts |
| `walk.json` | A smooth figure bound to a mirrored skeleton of 13 bones, keyed through a walk cycle while its hips travel, rendered as a GIF |
| `race.json` | A car lapping a closed track on a path while a camera on a pole tracks it, rendered as a GIF |
| `sign.json` | Glowing 3D text on a brick wall at night, exported to glTF |
| `print_turntable.json` | A hexagonal planter and saucer modeled for printing, checked with `check_print`, saved as 3MF and loaded back as a file from Claude's 3D Builds or a slicer would be, then stacked on a turning disc and rendered as a GIF; put your own 3MF in `import_mesh` |
| `present_print.json` | A toy rocket saved as 3MF and turned into product pictures on a shelf and on a desk by `present_model` |

A script is `{"description": "...", "steps": [{"tool": "...", "arguments": {...}}]}`; a step with
`"save_image": "name.png"` saves the image `capture_view` returns. Steps run in order and the script
stops at the first failure. Every example is run by the tests, so they keep working.

The full reference of tools and arguments is in [docs/TOOLS.md](TOOLS.md), generated from the
same descriptions the AI sees (`shapeword --tool-docs`).

The AI does not get all of that text at once, because it is read again at every turn. In full it sees only the
tools a scene is built with (`apply_scene`, `get_scene_document`, `run_tools`, `capture_view` and `tool_help`),
and one line for each of the others. It asks `tool_help` for the arguments of those it needs, and for guides by
topic (animation, characters, modeling, ...). A client that should have everything from the start can run
`shapeword --mcp --all-tools`.

## MCP tools

| Tool | What it does |
|---|---|
| `apply_scene` | Builds or changes any part of the scene from one description of its objects: how each is made, its material and what it stands on |
| `get_scene_document` | Reads the scene, or some objects, as the description `apply_scene` takes |
| `tool_help` | The full description and arguments of the tools named, and guides by topic |
| `run_tools` | Runs a list of tool calls in one call and one undo step, stopping at the first failure; the steps before it stay |
| `get_scene` | Lists objects with location, rotation, scale, material and dimensions, plus scene bounds; filters by names (which also shows each object's recipe and relations), collection or parent, or `summary` counts |
| `set_recipe` | Changes the arguments an object was made with and rebuilds it in place, keeping its placement, look, modifiers, animation and children |
| `set_relations` | Says where objects stand relative to others (on, inside, against, beside, between, facing) and keeps it true when those change |
| `create_primitive` | Adds a box (with optional rounded edges), cube, plane, uv_sphere, cylinder, cone or torus |
| `create_extrusion` | Extrudes a flat `[x, y]` outline along Z, with optional `holes` through it (L-shapes, brackets, floor plans, washers, frames) and a rounded `bevel` on its top and bottom edges |
| `create_lathe` | Spins a `[radius, z]` profile around Z, cornered or `smooth` through its points (vases, bottles, cups, columns) |
| `create_text` | Extruded 3D text in an installed font, with alignment, line and letter spacing, and rounded front and back edges (`bevel`) |
| `list_fonts` | Lists installed font families and their styles |
| `create_tree` / `create_rock` | A finished tree (round, pine, low_poly), bush or houseplant with its crown as a child, or a rock with broken faces that lies half in the ground; the seed picks the shape. A tall pine has a bare trunk (`bare_trunk`), a young one is green to the ground |
| `create_furniture` | A table, chair, stool, bench, bookcase (empty or filled), sofa, armchair, lounge chair, kitchen counter, curtains, cushion, framed picture, row of books, crate, table lamp or floor lamp (lamps with a glowing shade and a light), at default or given dimensions, optionally in a material preset (walnut, leather, brass, ...) |
| `create_backdrop` | A seamless photo-studio sweep: a floor curving up into a wall, no horizon line |
| `create_body` | Any animal, person, creature or robot from the joints of a stick figure: one closed skin with colors, fur, eyes and bones (see [Bodies from joints](#bodies-from-joints)) |
| `try_values` | One picture of up to nine numbered versions of the scene with other values, to choose by eye (see [Choosing by eye](#choosing-by-eye)) |
| `grow_hair` | Grass, fur or hair strands grown out of an object as its child: length, density, thickness, droop, curl, clump, slope limit, root-to-tip colors |
| `create_tube` | Sweeps a circle or custom profile along a smooth or cornered 3D path, open or closed, of one `radius` or a `radii` list that changes along it (pipes, rails, handles, rings, horns, tentacles) |
| `create_loft` | A smooth body through cross-sections, each a rounded box, an ellipse or an outline of its own: car bodies, hulls, bottles, handles |
| `create_terrain` | Natural ground (hills, mountains, dunes, a canyon, an island) worn by running water, with peaks where they are wanted and level places for a house or a lake; a surface or a closed block |
| `boolean` | Difference, union or intersect of closed solids (Manifold); the target keeps its name |
| `array_object` | Repeats an object's shape along a world-space offset |
| `mirror_object` | Adds the mirror image across a world plane |
| `sculpt` | Shapes a surface with strokes described in words: raise, carve, inflate, smooth, flatten, pinch, crease, fold, wrinkles and roughen, around a point, along a path or over picked faces, the surface growing finer where strokes reach |
| `edit_faces` | Picks faces (by direction, box, nearest point, outermost) and insets, extrudes, scales or moves them, optionally split into a grid of cells first |
| `add_modifier` | Adds a bevel, array, mirror, boolean, subdivision, bend, twist, taper, displace, solidify, conform, uv_project, weld, decimate or remesh modifier; stays adjustable |
| `set_collection` | Puts objects (and their children) into a named collection; `set_visibility`, `delete_objects`, `export_gltf` and `get_scene` take `collection` |
| `set_modifier` / `move_modifier` / `remove_modifier` | Adjusts, reorders, enables/disables or removes a modifier |
| `apply_modifiers` | Bakes the modified shape into the object and clears its stack |
| `set_visibility` | Shows or hides objects (hidden boolean tools still cut) |
| `set_transform` | Sets location, rotation (XYZ Euler degrees) and/or scale, relative to the parent if there is one |
| `set_parent` | Attaches objects to a parent (or detaches them) so they move, turn and animate with it |
| `place_on` | Drops objects onto whatever is below (or onto one object, or against a wall), optionally tilted to the surface; puts cameras and lights a `height` above it; warns when something resting on or fixed to a moved object stays behind |
| `drop_objects` | Lets things fall and settle on everything else and each other (fruit into a bowl, a heap of rocks), pushed and carried by whatever is animated (a paddle, a lift, a walking character), optionally keyed |
| `simulate_cloth` | Makes meshes cloth that falls, drapes and folds over the scene (a tablecloth, a blanket), hangs from a pinned side (a curtain, a flag), rides on moving and animated objects (a cape on a walking character) and blows in the wind; silk, cotton, denim, leather or rubber; left draped or recorded as shape keys |
| `align_objects` / `distribute_objects` | Lines objects up by their bounding boxes and spaces them evenly or by an exact gap |
| `place_along_path` | Places copies at even steps along a smooth or cornered path (`count` or `spacing`): fence posts and rails, street lamps beside a road (`offset`), an avenue of trees, a ring of columns; upright, leaning with the path, or as they are |
| `scatter_objects` | Scatters copies over a surface: count, seed, spacing, slope limit, random turn and size, upright or tilted to the surface (leaves over a crown, moss on a wall), kept clear of other objects (also of a road or path that follows hilly ground) and of the active camera. `in_view` places at least that many where the camera sees them well |
| `check_scene` | Finds faces of two objects in the same plane (z-fighting), objects floating just above a surface or left hanging above what they belong on (a roof over its house), objects hidden inside others, objects buried under uneven ground, lights and cameras inside objects, glass without thickness, two objects that run deep into each other (trees and scattered copies may grow into one another, and copies into what they were scattered on; parts that are fitted together, such as a mirror in its frame, a window in its wall or a lamp on its base, are left alone), something standing on feet that would tip over, a stem or straw that goes through the side of what it stands in, and a camera whose view is blocked by something right in front of it; `capture_view`, `render_image` and `export_gltf` add these to their `warnings` |
| `raycast` / `measure` | What lies along a line (object, point, normal, distance); gaps and distances between two objects |
| `set_material` | Sets color (sRGB hex such as `#ff8800`), roughness, metallic, a pattern (checker, stripes, bricks, tiles, wood, marble, noise), a PNG/JPEG image (tiled, fit, or the mesh's own UVs), normal, roughness, metallic, occlusion and emission maps, cut-out or see-through parts (`alpha_mode`, `opacity`), a glow (`emission`, `emission_strength`), glass (`transmission`, `ior`), `bump` relief for patterns, a node `graph` (see [Node materials](#node-materials)), `subsurface` scattering, or a volume inside the object (`volume_density`, `volume_anisotropy`, `volume_noise`, `volume_noise_size`): smoke, clouds, glowing gas, tinted liquid in glass |
| `get_material` | A material as a node graph the AI can change and give back to `set_material` (`graph`): an object's material, or any of the 36 presets, with the reference of every node type |
| `create_light` / `set_light` | Point, spot and area (rectangle `size` x `size_y`) lights, power in watts as in Blender, aimed with `look_at` |
| `create_camera` / `set_camera` | Cameras with lens in mm and depth of field (`fstop`, `focus_on` an object or `focus_distance`); the active one is used by `capture_view` view `camera` |
| `set_environment` | What surrounds the scene (`sky`: studio, a daylight sky that follows the sun, or an HDRI `image`), sun direction, color and strength, ambient strength, background or visible sky, shadows on or off, `fog` density and color, `fog_height` (ground fog that thins upward) and `fog_anisotropy` |
| `set_keyframe` / `delete_keyframes` | Animates location, rotation and scale over time (smooth, linear, step, ease in or out, back, bounce or elastic) |
| `follow_path` | Sends an object or camera along a curve through points, facing the way it goes, upright, banking into turns or rolling with the path through loops |
| `track_object` | Keeps objects facing another one wherever either moves (a camera on a moving car) |
| `create_bones` | Makes a skeleton: bones from joint to joint, each turning with its parent, the other side mirrored if asked, rigid parts hung on bones |
| `bind_skin` | Binds meshes to bones with automatic weights so they bend at the joints, linear or volume-preserving (dual quaternions), with optional weight smoothing; reports the vertices each bone moves and triangles too long to bend |
| `pose_bones` | Turns bones by degrees from rest, or lets a chain reach for a point or object (an arm, a leg, a tail), as a still pose or keyed at a time |
| `set_ik` | A live reach: a chain of bones keeps its end on a target object at every moment (planted feet, a hand on a moving handle), with a pole object or a bend for the knee or elbow; `keep_rotation` keeps a foot level |
| `create_clip` | Makes a named clip from keyframes (a walk cycle, a wave) to play any number of times; reports how fast a walk or run moves over the ground |
| `play_clip` | Plays a clip on the timeline: repeated or looped until a time, at a speed, blended in from what played before; `pace_path` fits a walk to the path its character follows so the feet do not slide |
| `set_on_click` | What an object does when it is clicked in the window: turn, slide or play a clip, itself or other objects with it (a door from its handle); a second click brings it back |
| `explode_objects` | Moves the parts of a model apart, as in an exploded drawing: at once, or as an animation that can close again |
| `create_shape_key` | Gives a mesh a shape key (a smile, a bulge, a squash): from its deformers, from another mesh with the same vertices, or by pulling the surface around a point |
| `set_shape_key` | Sets how much of each shape key shows, now or keyed at a time, so faces talk and blobs breathe; clips and glTF carry them |
| `set_time` | Moves the scene to a moment of its animation |
| `rename_object` | Renames an object |
| `duplicate_object` | Copies an object, optionally placing the copy |
| `delete_objects` | Deletes objects (all or nothing) |
| `clear_scene` | Deletes everything |
| `undo` / `redo` | Steps through history (200 steps) |
| `get_pointed` | What the user clicked in the window: the objects, the places on them and the way the surface faces there |
| `capture_view` | Renders an image from the current, perspective, front, back, left, right, top or bottom view, or through a camera; `focus` frames chosen objects, `time` picks a moment of the animation; `shading` draws it solid, as a wireframe or as x-ray; `frame_start`/`frame_end` give a quick preview of the animation as a contact sheet, saved as `.mp4` or `.gif` |
| `save_scene` / `open_scene` | Saves the whole scene to a `.shapeword` file, or a folder for version control (`folder: true`), and opens it again |
| `render_image` | Path-traced, denoised final image through a camera: soft shadows from all lights, bounce light, reflections, glass and glowing surfaces, sky and HDRI light, depth of field; optionally saved as PNG, or a range of animation frames saved as numbered PNGs with a contact sheet, a GIF or an H.264 `.mp4`, with motion blur, resuming a stopped render |
| `queue_render` | Queues a render to be made while nobody uses the computer, with a copy of the scene ([Renders while you are away](#renders-while-you-are-away)) |
| `render_queue` | Lists the queued renders and how far they are, shows a finished one, cancels them |
| `import_gltf` | Loads meshes from `.glb` / `.gltf`, or from binary `.fbx` (see [FBX files](#fbx-files)), with the file's hierarchy (parents and groups), PBR factors, base color, normal, metallic-roughness, occlusion and emission textures and UVs, vertex colors, cut-out, see-through and tinted-glass materials, lights, cameras and the sun, skeletons as bones with the file's weights (a skeleton without a mesh too), and every animation as a clip (the first one playing); with location and scale; with `rig`, only the animations, for a character already in the scene, retargeted onto other skeletons (`bone_map`, `retarget`) |
| `export_gltf` | Saves a `.glb` file (Y-up, PBR materials, textures, lights, cameras, animation) for Blender, three.js, Unity, Unreal; never overwrites unless told to |
| `export_mesh` | Saves the shapes as a binary STL or a 3MF (Z up, millimeters by default; 3MF with each part named and colored) for slicers and 3D printing, or an OBJ with its `.mtl` materials, textures and maps; reports the size and names parts that are not watertight |
| `import_mesh` | Loads an OBJ (objects, groups, materials, textures, see-through, normal, roughness, metallic and glow maps, UVs) an ASCII or binary STL (millimeters by default), a 3MF (parts, names, colors, components; its own units), or a PLY (scans: vertex colors, UVs, normals; meters); `update` puts a new version of the file in place of the old one |
| `present_model` | A 3D print design to finished pictures in one call: a printed finish, a studio, desk, shelf or wall, light, cameras, a turntable and an exploded view ([Pictures of a print](#pictures-of-a-print)) |
| `check_print` | Looks over parts before 3D printing: size, volume and filament weight; warns about holes, a print larger than the build volume, walls too thin to print, surface that needs supports (and which side down needs least), a speck of bed contact and parts in mid-air |

`boolean`, `array_object` and `mirror_object` are one-off, destructive versions; the modifiers do the
same thing but stay editable. Relative import and export paths are resolved against the directory
Shapeword was started in.

### Many calls in one

`run_tools` takes a list of steps, each a tool and its arguments, and runs them in order. An AI that
already knows its next ten steps then needs one turn instead of ten:

```json
{"steps": [
  {"tool": "create_furniture", "arguments": {"kind": "table", "name": "Desk", "material": "walnut"}},
  {"tool": "create_primitive", "arguments": {"shape": "box", "name": "Book", "dimensions": [0.15, 0.22, 0.03],
                                             "location": [0, 0, 2], "material": {"preset": "leather", "color": "#7a2e2e"}}},
  {"tool": "place_on", "arguments": {"names": ["Book"], "onto": "Desk"}},
  {"tool": "capture_view"}
]}
```

- Tool and argument names of every step are checked first; a slip there runs nothing.
- A step that fails while running stops the call. The steps before it stay, and the result names the failed one.
- The whole call is one undo step.
- The result gives each step's object names and notes, the full answer of steps that only look
  (`measure`, `raycast`, `get_scene`), every warning once, and the last picture.
- `run_tools`, `undo` and `redo` cannot be steps.

### Materials on the create tools

`create_primitive`, `create_extrusion`, `create_lathe`, `create_tube` and `create_text` list only `material`,
`color`, `roughness` and `metallic`, which keeps the tool list short. `material` is a
[preset](#material-presets) or an object of any `set_material` arguments, with the preset under `preset`:
`{"preset": "oak", "pattern_scale": 2}`. The other arguments also still work beside it, as in older scripts.

### Changing how something was made

Objects remember the create tool and arguments that made them: their recipe. `set_recipe` changes only the
arguments given and rebuilds the object, so a table gets longer without its legs getting thicker:

```json
{"name": "Desk", "arguments": {"dimensions": [1.6, 0.8, 0.75]}}
```

- Name, placement, material, modifiers, animation, parent and children stay. `null` puts an argument back to
  its default. A shape's place and material are not in its recipe; use `set_transform` and `set_material`.
- `edit_faces` changes are part of the recipe and are made again on the new shape. If one of them finds no faces
  there, nothing changes and the error says which.
- Parts of ready-made things (a lamp's shade and light) are rebuilt with the whole. Parts that were moved,
  restyled or deleted by hand stay that way.
- A recipe ends when something else changes the mesh itself: `boolean`, `array_object`, applying modifiers,
  cloth and the like. Modifiers keep it, since they stay editable.
- Recipes are saved in `.shapeword` files. Older files open as before; their objects have no recipe.

### Relations: things that stay where they belong

`place_on` does not only move a vase onto the table: the vase stays on it. Make the table taller, turn it or
move it, and the vase comes along, with whatever stands on the vase. The result lists them under `followed`.
`set_relations` says the same in more ways, without coordinates:

```json
{"names": ["Sofa"], "on": "ground", "against": "North wall"}
{"names": ["Lamp"], "on": "ground", "beside": {"object": "Sofa", "side": "-x", "gap": 0.1}}
{"names": ["Vase"], "on": "Table", "at": [0.25, 0.5]}
```

| Relation | Decides | Meaning |
|---|---|---|
| `on` | height | Rests on the object, or on the `ground`; `tilt` leans it with the surface, `gap` keeps it clear |
| `at` | x and y | Where on it: fractions of its top, turning with it, or flush with an edge such as `"+y"` |
| `inside` | x, y and height | Rests within the object: a drink in a glass, a book in a bookcase |
| `against` | x or y | Touches the object's surface from one side; two of them make a corner |
| `beside` | x or y | Next to its box and centered on it |
| `between` | x and y | Between the middles of two objects |
| `facing` | the turn about Z | Its front looks at the object |
| `frames` | all, for a camera | Stands where all the objects named fill its picture; `from` (`front`, `left`, `[x, y]`, ...), `elevation` and `margin` say how it looks at them |
| `settle` | all | Falls from where it is and comes to rest, and falls again from there when what it lies in changes |

- An object can have several, as long as each decides something else. `nudge` adds a last offset in meters.
- `align_objects` with `to` and `distribute_objects` with `gap` also set relations; `keep: false` on these and
  on `place_on` moves things just once.
- Moving an object by hand on something a relation decides ends that relation, and the result says so. A cup
  slid across the table stays on the table; lifted, it is free.
- Without `at`, an object on a support keeps its place as the support moves and turns, and is brought in from
  the edge when the support shrinks. A book stays on its shelf when the bookcase grows.
- Copies placed by `scatter_objects` stay rooted: raise the hills under a forest and every tree stands on them
  again at its own spot, sunk in on a slope as when it was scattered. They move, turn and grow with the ground,
  and leaves scattered all around a crown stay on their side of it. A copy moved sideways stands on the ground
  there; lifted, it is free. Moving the group sets its copies down on the ground at their new spots, so to lift them
  all, move the ground. Copies whose ground is gone stay where
  they are, and the result says how many. Copies made by `place_along_path` follow nothing.
- A camera with `frames` steps back when the table it shows gets longer, and turns with nothing else: the
  picture (4:3 or 16:9) keeps all of it, with `margin` (default 0.08 of the picture) free on each side. It looks from
  where it stood unless told otherwise. Moving the camera by hand ends it.
- Fruit told to `settle` in a bowl (or dropped with `drop_objects` and `keep: true`) is carried along when the bowl
  only moves, and falls anew when the bowl changes shape, the table under it grows, or something in the heap is
  changed. Things whose falls can meet fall together. Changes elsewhere leave it alone.
- `check_scene` names relations that do not hold (`broken_relation`) and framed objects that are out of the
  picture or hidden behind something (`not_framed`).
- Deleting what an object relates to ends the relation; the object stays where it is.
- Relations hold at rest. To carry something along in an animation, use `set_parent`.
- Relations that depend on each other in a loop are refused, naming the objects. They are saved in
  `.shapeword` files.

### The scene as a document

`apply_scene` takes a whole scene, or any part of one, as a description in one call and one undo step:

```json
{"objects": {
  "Floor": {"make": {"shape": "box", "dimensions": [5, 4, 0.1]}, "material": "oak", "location": [0, 0, -0.05]},
  "Table": {"make": {"furniture": "table"}, "material": "walnut", "on": "Floor", "location": [0, 1]},
  "Vase": {"make": {"lathe": [[0, 0], [0.05, 0], [0.07, 0.1], [0.03, 0.22]]}, "on": "Table", "at": [0.3, 0.5]},
  "Lamp": {"light": {"type": "area", "power": 60}, "location": [1, -1, 2.5], "look_at": "Table"}
}, "environment": {"sky": "sky"}}
```

- Names that do not exist are created. Existing objects get only the fields given:
  `{"Table": {"make": {"dimensions": [1.6, 0.9, 0.95]}}}` makes the table taller, and the vase follows.
  `null` for an entry deletes the object, `null` for a field puts it back to its default.
- `make` names a kind (`shape`, `extrusion`, `lathe`, `tube`, `text`, `furniture`, `tree`, `rock`,
  `backdrop`, or `copy` of another object) with its create tool's arguments. `scatter` makes a group of copies:
  `{"Wood": {"make": {"scatter": ["Oak", "Birch"], "over": "Hill", "count": 200}}}`. The other fields are
  `light`, `camera`, `material`, `location`, `rotation`, `scale`, `look_at`, the relations above (`rooted` for
  scattered copies), `parent`,
  `collection`, `visible`, `modifiers`, `edits` (of faces) and `animation`.
- A scatter is one entry however many copies it has. Change its `count`, `seed` or spacing (here, or with
  `set_recipe` on the group) and the copies are scattered again; change the source and its copies become the same,
  except where a copy was changed itself. Copies deleted or changed by hand are told of under `not_shown`, and
  scattering again brings them back. What was attached to a copy stays where it is.
- `clips` holds the animation clips: `{"Wave": {"length": 1, "tracks": {"Arm": [{"time": 0, "rotation": [0, 0, 0]}]},
  "plays": [{"start": 0, "repeat": 4}]}}`. Given `tracks` replace those of the objects named, `plays` the whole list,
  and `null` deletes a clip. A clip of more than 400 keys (an imported walk) is read as its length, number of keys and
  plays only.
- An object that was told to `settle` has the place it falls from as its `location`.
- The order of the entries does not matter. If anything in it is wrong, nothing is changed.
- A rejected description is kept, and the result gives its number. Send that as `again` with only what to correct:
  `{"again": 3, "objects": {"Roof": {"material": {"bump": 0.05}}}}`. `null` takes a field or an object out of the
  description. The last 8 are kept until they are applied or Shapeword closes. The same goes for a `dry_run`:
  `{"again": 3, "dry_run": false}` applies it.
- `mode: "replace"` makes the scene exactly the document: what is not listed is deleted. `dry_run: true`
  reports what would happen.
- The result comes with a picture through the scene's camera and what `check_scene` finds, so a change and a look
  at it are one call; `capture` takes `capture_view`'s arguments for another view, or `false`. Each problem is
  written out the first time only; after that `known_problems` says how many are still there.
- `get_scene_document` writes the same description of what is there; applying it again changes nothing.
  Imported meshes show as `mesh`, which can be read but not written. What the document has no words for
  (bones, skins, shape keys, `set_ik`, seams) is listed under `not_shown` and has its own tools.

### Parts, repeats and formulas

A description can say rules instead of listing every object. A street of ten houses with their windows, or a bookcase
full of books of differing widths, is then a few lines:

```json
{"vars": {"w(i)": "=rand(0.02, 0.045, i)"},
 "parts": {"House": {
   "params": {"floors": 3, "color": "#aa6655"}, "let": {"h": "=floors*3"}, "main": "Body",
   "objects": {
     "Body": {"make": {"shape": "box", "dimensions": [8, 6, "=h"]}, "material": {"color": "=color"}},
     "Window {f} {c}": {"repeat": {"f": "=floors", "c": 3}, "make": {"shape": "box", "dimensions": [1, 0.1, 1.4]},
                        "location": ["=(c-1)*2.4", -3, "=f*3+1.6-h/2"]}}}},
 "objects": {
   "House {i}": {"repeat": {"i": 10}, "part": "House", "floors": "=2+i%3", "location": ["=i*9", 0], "on": "ground"},
   "Book {i}": {"repeat": {"i": 30}, "let": {"x": "=sum([w(j) for j in range(i)])"}, "if": "=x < 0.9",
                "make": {"shape": "box", "dimensions": ["=w(i)", 0.2, "=rand(0.2, 0.3)"]}, "location": ["=x", 0, 1]}}}
```

- **Formulas.** Any value that starts with `=` is worked out, and so is `{expr}` in a name or other text. `{{` and `}}`
  stand for braces. The language reads like Python's expressions: arithmetic, comparisons, `a if c else b`, lists,
  `[f(t) for t in range(n)]`, `sin cos tan` (radians) `atan2 hypot sqrt abs min max sum len range round floor ceil int
  clamp lerp mix pi tau`. `rand(low, high, keys...)` and `choice(list, keys...)` give the same value for the same keys,
  and without keys another one for each object. A formula can only calculate: it cannot reach files or anything else.
- **Names for values.** `vars` hold for the whole scene, `let` for one entry or part. `"w(i)"` is a function.
- **Repeats.** `repeat` gives each name a count (from 0), a list or a formula; `if` leaves some out.
- **Parts.** `params` are what a use may set, with their defaults. The `main` object gets the entry's name, place,
  relations and other fields, and the others become its children: `House 3 Window 0 2`. Parts can use other parts.
- **Changes.** The scene keeps the rules, also in its file. `{"House {i}": {"floors": 4}}` changes all houses,
  `{"House {i} Window {f} {c}": {...}}` their windows, `{"parts": {"House": {"params": {"color": "#8899aa"}}}}` every use that says no
  color of its own, and `{"vars": {...}}` all that uses the value. Only objects that come out different are touched.
- What they make are ordinary objects. One that you or a tool changed by itself keeps that change until a rule gives that
  very field another value, and one that was deleted stays away.
- Results and `get_scene_document` name a repeat once for all of its objects, and lists of names in other tools take
  it too: `{"names": ["Book {i}"]}`. The rules of a scene can come to 4,000 objects; for more, `scatter` copies.

## Modifiers

Each object keeps its own shape and a stack of modifiers applied on top, re-evaluated automatically
(and cached) whenever an input changes: the object's shape or transform, a modifier setting, or a
boolean tool object. Modifiers work in meters along the object's own axes, so scaling an object does
not stretch its bevel or array spacing. Mirror planes are fixed in the world, so moving a mirrored leg
outward moves its twin too. A modifier that stops working (its tool was deleted, a bevel no longer
fits) is skipped, and every command result lists it under `warnings`.

The bevel rounds (or with one segment, chamfers) every edge sharper than an angle, convex and
concave, on any closed solid made of flat faces, including boolean results, and on curved ones whose
sharp edges form loops: holes drilled into a ball or through the side of a can, a cylinder's rims. On a
curved surface the round runs at a constant distance from the edge across the surface's facets, and the
surface stays smooth right up to it. If the width does not fit, the widest that does is found and
reported. `profile` shapes the rounding like Blender's: 0.5 (default) is a round fillet, 0.25 a straight
chamfer, 0.7-0.9 a squarer, machined edge, and below 0.25 it hollows in like a cove molding. Where three
rounded edges meet at a box corner, the corner is filled with even rows of points on a ball, as in
Blender, rather than a fan to one middle point. `along` (`x`, `y` or `z`) rounds only the edges that run
along that axis of the object, such as a box's upright corners, and `within` only those inside a box of
two corners in the object's own space, such as a table top's upper edges or a can's top rim; the
others stay sharp, and where a rounded edge ends at a sharp one the face follows the rounding's end.

Mirror joins its halves where they meet the plane (`merge`, on by default), so a model built as one
half shades smoothly across the middle, and `bisect` first cuts away the smaller part that reaches
across the plane, so a shape built a little past the middle still mirrors cleanly. An array with
`angle` turns its copies about a world `axis` through `center` instead of (or as well as) stepping them
by `offset`: 360 degrees closes a ring of chairs around a table or petals around a flower, and an
offset along the axis makes a spiral stair. `merge` joins copies where they touch.

Three modifiers clean up meshes rather than shape them: `weld` merges vertices closer than `distance`
(an STL made of loose triangles becomes one surface; Blender's merge by distance), `decimate` keeps a
`ratio` of the triangles with the least change of shape (quadric edge collapse; borders and creases
hold), and `remesh` rebuilds the surface from cells `voxel_size` across (default 1% of the object) into
one closed, even shell: overlapping parts merge, inner walls and cracks narrower than a cell disappear,
and holes close, so the result always prints.

Subdivision is Catmull-Clark (1 to 5 levels), with the points placed on the limit surface as Blender
does by default, so the shape does not shrink as levels go up: a 2 m cube is 1.679 m across at every
level, as in Blender. Triangulated faces that are flat or nearly so are first merged back into quads, and
a flat face cut into triangles that is one polygon (a cylinder's or a cone's cap, an extrusion's
L-shaped end) back into that polygon, so a box subdivides into a smooth rounded shape rather than a
lumpy one and a cylinder into Blender's shape (within 0.2%); open borders stay in place and their
corners stay sharp. `crease` keeps edges whose faces meet at more than
`crease_angle` (default 30 degrees) from rounding off, with OpenSubdiv's semi-sharp rules: 1 keeps them
sharp (a soft body with crisp seams, a phone with sharp rims), 0.5 rounds them a little, 0 (default)
rounds everything. `simple` only splits the faces, keeping the shape, to give a displace or a bend
vertices to move. Texture coordinates go through subdivision and booleans (the cut faces take the
tool's), so a textured crate can be smoothed or drilled without a new projection.

The deformers reshape what comes before them in the stack:

| Modifier | Settings | For |
|---|---|---|
| `bend` | `axis`, `angle` (degrees; 360 closes a ring), `toward` | bent pipes, horns, arches, hooks |
| `twist` | `axis`, `angle` at the top | twisted columns, drill bits, candy, ropes |
| `taper` | `axis`, `factor` at the top (0 makes a point, 2 flares) | table legs, spires, vases, tree trunks |
| `displace` | `strength` and `size` in meters, `seed`, `axis`, `midlevel` | rocks, terrain, bark, worn stone |
| `solidify` | `thickness` in meters | lampshades, bowls, cups, slabs from planes, hollow shells |
| `conform` | `object` (the surface), `direction` (default down), `gap` | paths and roads over hills, rugs, labels and lettering on curved bottles |

Bend, twist and taper run from the low end of the shape (which stays put) to the high end, along the
object's own axis. They cut the shape by themselves into 32 slices across that axis (where triangles
meet, both cut their shared edge at the same points, so no cracks open), so a plain box bends smoothly
without extra steps: 508 triangles, where halving edges made 1,948. Displace moves the surface along its
normals with smooth noise; corners split for sharp edges move together, so it never tears, but it needs
vertices to move: subdivide first (`simple` keeps a flat plane flat). With `axis` it moves only along
that axis of the object (`z` for terrain heights), and `midlevel` picks the noise level that stays put:
0.5 moves both ways, 0 only out (bumps on a flat floor), 1 only in. Solidify grows the wall inward,
against the normals, keeping it as thick at corners as on the faces (Blender's even thickness), and
closes open edges with a rim; texture coordinates stay, on both walls, and the rim takes those of the
edge it closes. Conform lays the shape onto another object like a sheet: each vertex moves along
`direction` until the shape's leading side touches the surface, and the rest keep their distance from
it, so a path keeps its thickness and letters their depth. It splits long edges first (about 48 pieces
across the shape) so it can bend, and it follows the surface when that moves or changes.
After any deformer the normals are worked out again from the faces, weighted by their angle at each
corner as Blender does, and corners split only for a texture seam share one, so the seam does not show
in the shading.

`uv_project` gives the shape texture coordinates, so an image with `image_mapping: "uv"` follows it (it
switches the mapping when added). Put it last: bevels, booleans and subdivision rebuild the surface and
drop coordinates (subdivision, solidify and booleans keep them), but the projection after them restores them. Projections: `cylinder` (a label around a
bottle or a can, the image's middle facing the front), `sphere` (a globe), `plane` (one image seen along
an axis), `box` (each face from its side, optionally tiled every `tile_size` meters) and `smart` (the
default: the surface split into nearly flat patches, laid out without stretching and packed into one
square, like Blender's Smart UV Project: as there, a few directions are chosen that cover the surface
(each new one aimed at the face the others suit worst, then at the mean of the faces it took), and each
patch is the connected faces facing one of them, which stretches the picture a little less than Blender; a slanted patch is turned to fill its box when that saves space). Images always read upright and unmirrored from outside.
Exported glTF files carry the coordinates. `uv_set: 2` writes the second set instead and keeps the
first (a lightmap layout beside the painted one); `set_material` `second_uv` says which maps use it.

`unwrap` lays the surface out like a sewing pattern, as Blender's Unwrap does: in as few, large pieces
as lie flat with little stretch, so a painted or baked texture, or one made in another program from the
exported glTF, covers it evenly. The surface is cut along seams, then each piece is flattened as a least
squares conformal map, which keeps every small part of it in shape and changes only its size a little,
and the pieces are scaled to the same detail and packed into one square. Seams run along edges sharper
than `seam_angle` (60 degrees by default; 180 for none) and along `seams`, paths of world points on the
surface: the cut follows the edges between the vertices nearest them and moves with the object, so put
them where they will not be seen, under the arms or down the back. Where a piece still would not lie flat
it is cut further: a tube or ring along its shortest side, a closed shape (a ball, a head) in two halves
along an edge loop, and a piece that would stretch too much or fold over in two. A ball comes out in two
pieces, a torus in two, a cylinder in three (the side and the caps). Large pieces are solved by a
multifrontal Cholesky factorization on all cores, and separate pieces are laid flat side by side: a
50,000-triangle ball unwraps in about 0.35 s and a 260,000-triangle one in under 3 s (a bumpy one in
about 3 s), four to five times faster than 1.29 did.

## Face editing

`edit_faces` does what Blender's edit mode does with whole faces. A face is a flat region: a box has six,
a cylinder a top, a bottom and one per side strip. Pick faces by the way they point in the world
(`facing: "up"`, `"front"`, ..., or a direction, within `angle` degrees), by a box their centers lie in
(`within`), or the one nearest a point (`at`); `outermost` keeps only the farthest ones, the very top
rather than every upward ledge or window sill. Without an operation the call only reports what it picked.

The operations run in a fixed order on the picked faces where they end up:

| Step | Does | For |
|---|---|---|
| `grid: [columns, rows]` | splits each picked four-sided face into cells, each edited on its own | a facade of windows, drawers, tiles, keys |
| `inset` | cuts a border this wide inside the faces | the frame around a panel, a window or a door |
| `extrude` | pulls them out along their normals, walls joining them to the rest; negative pushes them in | towers, plinths, recesses, pockets |
| `scale` | about their center, one factor or per world axis (0 makes a point or a ridge) | roofs, spires, tapers, overhangs |
| `move` | by a world offset, stretching the faces around them | slanted tops, raised steps |

Touching faces move together as one region (the corner between them stays square, every face the same
distance out) unless `individual` is set. All values are in world meters, whatever the object's rotation
and scale. The result is tidied so walls that continue a side join it into one face, so a bevel modifier
still rounds every edge. Modifiers stay on the object and apply on top of the edited shape.

## Sculpting

`sculpt` shapes a surface the way a sculptor's brush does, with each stroke said in words rather than
drawn with a mouse: what it does, where, how far it reaches and how strongly. Strokes run in order.

| Tool | Does | Strength |
|---|---|---|
| `raise` / `carve` | pushes the surface out or in along its average facing there: a bump, a horn, a brow; a hollow, an eye socket | meters |
| `inflate` | swells each point along its own normal: rounds a shape out | meters |
| `smooth` | relaxes bumps and noise, `passes` times (default 3) | 0..1 |
| `flatten` | pulls toward the average plane of the reach: a worn face, a cut | 0..1 |
| `pinch` | draws the surface toward the point or path: tightens a ridge or a crease | 0..1 |
| `crease` | a sharp groove along the path (a dimple at a point) | meters deep |
| `fold` | a soft ridge with a dip on each side, as cloth folds | meters high |
| `wrinkles` | fine parallel grooves along the path, `spacing` apart | meters deep |
| `roughen` | bumps of fractal noise `spacing` across: stone, bark, worn clay; `seed` picks another pattern | meters |

A stroke works around a point (`at`), along a path of points joined by straight lines (`path`: a brow, a
seam, a fold line), over faces picked as `edit_faces` picks them (`faces`: `{"facing": "up"}`), or over
the whole surface when none is given. It reaches `radius` meters (default 0.2) and fades toward its edge by
`falloff`: smooth, linear, sharp, sphere or constant. `direction` pushes raise, carve, crease, fold and
wrinkles one world way instead of along the surface. Points come from `raycast` or `measure`, on or near
the surface.

The surface gets finer where strokes reach: edges longer than `detail` (default the radius / 6, finer
for crease, wrinkles and roughen) are cut in half, the new points following the curve of the surface,
so a ball stays round as it is cut and a box keeps its sharp edges. Tall strokes are made in steps, cut
finer between them, so a horn does not stretch a few triangles into spikes. Start from a plain
primitive: a ball becomes a head, a box a rock. The result reports how many vertices each stroke moved
and how far; a stroke that reached nothing warns. The object's own shape changes (welded into one
surface; texture coordinates are dropped, and images then lie as `fit` places them); its modifiers stay
on top, and `undo` takes the strokes back.

## Bones and posing

A skeleton makes one smooth mesh bend like a body: a character, an animal's tail, a tentacle, a
hose. `create_bones` makes bones from a head point to a tail point (from one joint to the next), each
joined to a parent bone so it turns with it; `mirror` makes the right side from the left, swapping
`Left`/`Right`, `.L`/`.R` or `_L`/`_R` in the names. Bones are objects, so they can be parented,
keyed, sent along paths and saved like anything else; the viewer draws them as Blender does, and they
do not show in renders. `get_scene` gives each bone's `head` and `tail` where they are at the scene's
time, posed by keys and reaches, with `rest_head` and `rest_tail` when that differs from the rest pose.

`bind_skin` binds meshes to the bones with automatic weights, as Blender's *with automatic weights*
does: each part of the surface follows the bones nearest to it that it can reach without leaving the
mesh, so the inside of one leg does not follow the other leg, and the bones blend over about one limb's
width at each joint. The shape after its modifiers is what bends, so a remeshed or subdivided body
bends smoothly. The result counts the vertices each bone moves and warns about long triangles that
reach across a joint, which cannot bend. Rigid pieces (a robot's segments, a hat, a sword) are hung
on a bone instead, with `parts` or `set_parent`.

Bound meshes bend by linear blend skinning by default, as glTF players do. `preserve_volume: true`
bends with dual quaternions instead, as Blender's *Preserve Volume*: a wrist twisted half a turn keeps
its full thickness where the linear blend pinches it to a quarter (measured on a 0.3 m limb twisted
150 degrees: 0.30 m against 0.08 m), and elbows and knees bent sharply keep more of their round.
`smooth` (1-20 rounds) averages each vertex's weights with its neighbours', as Blender's *Smooth*
vertex weights: softer joints on a low-poly body, on automatic and imported weights alike. Vertices
at one place (seams) keep sharing their weights. On a mesh already bound, either one alone changes
just that. Exported glTF keeps the weights as made; a glTF player bends them linearly.

`pose_bones` turns bones by XYZ degrees from their rest pose, about their parent's axes, so a forearm
bends the same way however the upper arm is turned. `reach` turns a chain so its end gets to a point or
an object: two bones (an arm or a leg) bend at the middle joint toward `bend`, longer chains (a spine,
a tail) curl evenly; `pole` names an object for the middle joint to point toward instead. With `time`
the pose is keyed, so a few poses make an animation; moving the root bone moves the whole character.

`set_ik` makes a reach live, as Blender's IK constraint: at every moment of the animation the chain
of `chain` bones ending at `bone` turns so its tail touches the `target` object's origin, wherever the
target is then. Key the targets and the limbs follow: feet that stay planted on markers while the hips
sway and travel, a hand that holds a door handle as the door swings, a tail that reaches for a moving
ball. The knee or elbow points toward a `pole` object (one in front of each knee, keyed or parented to
the body), or along `bend`, given as a world direction now and kept relative to the body, so it turns
when the character turns. `influence` mixes the reach with the keyed pose (0 keyed, 1 reaching), and
rotation keys on the chain still decide which way it bends when there is neither pole nor bend. A
target the chain cannot reach is pointed at as far as the bones go. `keep_rotation` keeps the bones
below the chain (a foot below the shin) turned in the world as they were before the reach, so a foot
stays flat on the ground as the hips go down, like Blender's IK with *rotation* on a foot target. Reaches go after tracking, so a
hand can reach for a tracked lamp and a camera can track the hand. Viewer, renders and scene files
show and keep them; glTF export bakes the turned bones into keys 30 times a second, so other programs
play the same motion.

Exported glTF files carry the skeleton as a skin: joints, weights and the bones' animation, which
Blender imports as an armature with a vertex group per bone and plays back the same.

`import_gltf` brings rigged characters in from other programs (Mixamo, Blender, Maya, game assets):
each joint of a skin becomes a bone, parented as in the file and turned so that it has no rotation of
its own at rest (so `pose_bones` angles are from the file's rest pose), and the skinned meshes are
bound to them with the file's own weights (up to eight per vertex, the strongest four kept). Each of
the file's animations becomes a [clip](#animation-clips) for the bones and any object it moves,
sampled at the file's keys, at least 30 times a second and every 2 degrees of turning where it
interpolates, then thinned where straight lines between keys give the same motion. The first one
plays from time 0; `animation` picks another (a walk, a run), or `"none"`.
The character moves as one: its skeleton rides on the mesh it bends, or, for a character made of
parts (a body, arms, a helmet), on a group named after the file that holds the parts and the
skeleton (`Knight.glb` makes `Knight`). So `set_transform`, `set_keyframe`, `follow_path` and
`place_on` on the character take its bones, and with them its skin, along; the skin bends exactly
as before. Where a skeleton sits elsewhere, moving the mesh warns and names what carries it. The
result gives the import's `dimensions` and `bounds`, and warns when it reaches below the ground, as
models made around their middle (most glTF samples) do.
On the Khronos sample characters (Fox, CesiumMan, BrainStem, RiggedFigure) every posed vertex is
within 0.01% of the model's size of where the glTF specification puts it (BrainStem, the fastest
mover, 0.18 mm on a 2.4 m figure), at every time tried; Blender's import is within 0.03%.

Animations often come in files of their own: a `character@Walk.fbx` next to the character, Mixamo
animations downloaded without skin, or an animation pack for a whole family of characters on one rig.
Import the character first, then the animation file with `rig` set to one of its bones or its
skinned mesh: no objects are made, and each of the file's animations becomes a clip for that
character's bones (imported without `rig`, the file brings in its own skeleton playing them, and
says so), matched by name (exactly, else without a `mixamorig:` or `Armature|` prefix, a
`.001` suffix or case, so the second copy of a character works too). The keys are taken relative to
the file's own rest pose and put onto the character's rest pose, as Blender plays an action on
another armature with the same bones: a character that has been moved or turned plays them where it
stands, and one with slightly longer or shorter bones keeps its own proportions. A file named with
an `@` gives its one animation the name after it (`nurse@Hold_Clipboard.fbx` makes the clip
`Hold_Clipboard`), and so does a file whose one animation has only an exporter's name (Mixamo's
`mixamo.com`, `Take 001`): `Walking.fbx` makes `Walking`. The first one starts playing unless the character already plays a clip (then
`animation` chooses one to start, or `play_clip` plays them later). Over the KayKit characters, all
538 loads of their animation packs (8 per rig, in FBX and glTF) match every bone, and a walk put
on the nurse moves every bone to within 0.1 mm of where the pack's own mannequin puts it.

Animations made for another skeleton are retargeted: a Mixamo walk onto a KayKit or Unity character,
an animation made in a T-pose onto a character modeled in an A-pose. This happens by itself when
fewer than half the character's bones are named as in the file, or when the bones named alike sit
otherwise at rest (a smaller or differently posed skeleton with Mixamo's names); `retarget: true` or
`false` decides it instead. Bones are paired by the body part their names say (hips, spine and chest,
neck, head, shoulder, upper arm, forearm, hand or wrist, thigh, shin, foot, toe, and each finger
joint, on either side), as Mixamo, Unity, Unreal, 3ds Max Biped, Rigify and KayKit name them, then by
name. Bones whose names say nothing are paired with `bone_map`, `{"file bone": "character bone"}`;
the result lists every pair under `retargeted`. The file is first turned to face the way the
character does. Then each paired bone takes the direction its file bone has at rest, and turns from
there in the world as its file bone turns. The hips' travel, and any other bone's shift, is scaled by
how much longer or shorter the character's bones are. Bones left unpaired (a jaw, a prop slot) keep
their rest pose relative to the bone above them. So a T-pose walk played on an A-pose character
swings the arms from the T-pose's directions, as Mixamo's own animations expect, and a character at
0.6 times the size travels 0.6 times as far. Sixteen Mixamo animations (walks, runs, jumps, idles, a victory dance) each load this way,
in under 0.3 s, onto two KayKit characters (18 of 23 bones paired), Unity's humanoid (54 of 61, the
fingers joint by joint), a Mixamo-named child of another size and rest pose (all 22) and a Mixamo
character with horns and a skirt (all 99). Loading the file's own skeleton with `retarget: true`
puts every bone where the file does, to within 2 mm in the tests.

## Animation clips

A clip is a named piece of animation kept with the scene: one walk cycle, a wave, a jump, a door
swinging open. `create_clip` makes one from keyframes (it moves the keys of every keyed object, or of
the objects named, into the clip), and `play_clip` puts it on the timeline: from a `start`, `repeat`
times through or looped `until` a time, at a `speed`, fading in over `blend` seconds from whatever
played before. Plays without a start follow the last one and blend in over 0.3 s, so walk, then run,
then stand is three calls. A clip that travels (a walk that carries its root forward) keeps going on
each repeat, and the play after it carries on from where it got to instead of jumping back. Smooth
keys keep their pace across the seam of a repeating clip (Blender's cycle-aware keying), and a
looping play keeps moving while the next one fades in over it, so walk into run has no stall. An
object's own keys override a clip on the channels they key, as an action does over NLA strips in
Blender.

Walk and run cycles report their `ground_speed`: how fast what touches the ground slides back under
the character while it is down, measured on the mesh the bones bend (or for a bare skeleton, at the
tips of its feet). `pace_path: true` fits a walk to a path with it: send the root bone, or whatever
carries the character, along `follow_path`, and the walk plays at the speed that keeps the feet
planted for as long as the path lasts. On the Khronos sample characters the ground speeds are within
3% of an independent measurement from the skinned mesh (the Fox's walk 1.22 m/s and run 2.83 m/s,
CesiumMan 0.92 m/s), and the Fox paced along a 12 m path drifts 0.06 m/s at its planted paws where
its walk at its own speed drifts 0.29 m/s.

Imported glTF files bring every animation in as a clip. Export writes the timeline as the first
animation and each clip as a named one after it, which Blender imports as actions; scene files keep
the clips and their plays, and the viewer plays them.

### Things that move when clicked

`set_on_click` gives an object something to do when it is clicked in Shapeword's window: `turn` it (a door by
-100 degrees around its hinge), `slide` it (a drawer) or play a `clip`. `clicked` names what to click when it is not
the object itself: the door and its handle, or a light switch. The first click plays the movement and stops at its end, the second plays it
back; one that ends where it began (a wheel turning once) plays again. The movement is an ordinary clip, saved with
the scene, so `play_clip` can put it on the timeline for a render.

`explode_objects` moves the parts of a model away from its middle, the outer ones furthest. Given `seconds` it is an
animation, with `back` and `hold` one that closes again. To look inside without changing the scene, click the model in
the window and press **E**.

## Shape keys

A shape key is another shape of the same mesh: a smile on a face, a squashed ball, a bulge in a
pipe. Each has a weight: 0 is the mesh as it is, 1 the whole shape, 0.5 halfway, and weights add, so
a smile and a blink show together. `create_shape_key` makes one from the object's deformers (a twist,
bend, taper or displace becomes a key, and the modifier is set to do nothing, so the object looks the
same with the key at 1), from another object with the same number of vertices (Blender's Join as
Shapes), or with `pull`: the surface around a point moves by an offset, fading smoothly to nothing at
a radius, for a nose, a cheek or a knot in a rope. `set_shape_key` sets weights, or keys them at a
time, which `create_clip` takes into clips with the rest of the motion.

Keys are made on the mesh after its modifiers and before its skin, so a character's mouth opens and
then its head turns with the bones, as in Blender. A modifier change that alters the vertex count
(more subdivision) stops the keys fitting; `get_scene` says so, and they do nothing until the count
is back. Scene files and the viewer keep them. glTF morph targets come in as shape keys (with their
names from `extras.targetNames`, sparse targets and STEP, LINEAR or CUBICSPLINE weight animation), and
export writes them back, with the weights keyed. On the Khronos morph samples (AnimatedMorphCube,
MorphStressTest, MorphPrimitivesTest, SimpleMorph), the imported mesh matches the glTF specification's
own result to 0.000 mm at every time tried, and the same files exported by Shapeword and read by
Blender stay within 0.001 mm.

## Collections

Collections organize a scene without moving anything: `set_collection` puts objects (with their
children) into one, and `set_visibility`, `delete_objects`, `export_gltf` and `get_scene` accept
`collection` in place of or next to `names`. Large scenes stay readable for agents: `get_scene` lists at
most 150 objects unless filtered by `names`, `collection` or `parent`, and `summary: true` returns only
counts by collection, kind and large group.

## Ready-made things

`create_tree`, `create_rock`, `create_furniture` and `create_backdrop` build finished objects from simple
shapes in one call. Each stands on the ground: its origin is the middle of its footprint at z = 0, so a
location on the floor puts it on the floor, and `place_on` and `scatter_objects` work as with anything
else. Parts with their own material (a tree's crown, a sofa's cushions and legs, a lamp's shade and light)
are children named after the object, such as `Oak crown`, so they move, scale and scatter with it and can
be restyled with `set_material`. The same seed always gives the same tree or rock; scatter two or three
different ones for a natural wood. Trees, bushes and houseplants are grown: a trunk or stems, branches, twigs,
and thousands of small leaves or needles, with gaps that let light through, so they need no leaves added.
Low-poly trees keep a faceted crown on three to five boughs. A `houseplant` stands in a pot (`pot_color`) with
soil. Rocks are cut by two or three planes into flat facets and sharp edges, as broken stone is. Chairs, sofas, armchairs and benches face -Y, and the backdrop's wall stands at +Y.
`create_furniture` takes a `material` preset for its main part: a walnut table, a leather sofa (cushions
included, unless `accent_color` gives them their own), a brass lamp.

Tables, chairs, sofas and armchairs come in three styles (`style`): `modern`, the default, with slim tapered legs and
soft cushions; `classic`, with turned legs, spindles and rolled arms; and `simple`, the straight blocks of earlier
versions. Scenes saved before keep the furniture they have; made again with `set_recipe`, it gets the new shape.

What makes a room look lived in:

| Give | And get |
|---|---|
| `bookcase` with `filled` 0.8 | Books that stand, lean and lie, a few ornaments, some gaps. 0, the default, is empty |
| `sofa` or `armchair` with `cushions` 3 | Loose cushions leaning in the corners, each an object of its own to color |
| `chair` with `accent_color` | A seat cushion |
| `lounge_chair` | An open wooden frame that leans back, with loose cushions |
| `counter` with `splashback` 0.5 | A cabinet with drawers, doors and worktop, and glazed tiles 50 cm high on a low wall of their own |
| `curtains` | A pair on a rod, down to the floor. `drawn` 1 closes them. Their back (+Y) goes to the wall |
| `picture` | A frame with a mount and one of three abstract prints, picked by `seed`, or your own `image` |
| `books`, `cushion` | A row of books, and a loose cushion that stands up |

`seed` picks another arrangement. Every piece is exactly as large as its `dimensions` say.

### Bodies from joints

`create_body` (in `apply_scene`: `"make": {"body": {...}}`) makes a fox, a dragon, a baker or a robot from the same
few words: the joints of a stick figure, each with its place, its thickness and the joint it hangs from.

```json
{"objects": {"Cat": {"make": {"body": {
  "Hips":     {"at": [0, 0.12, 0.2], "size": [0.09, 0.13, 0.12], "color": "#c98a4b", "fur": 0.01},
  "Chest":    {"from": "Hips", "at": [0, -0.08, 0.2], "size": [0.09, 0.12, 0.13]},
  "Head":     {"from": "Chest", "at": [0, -0.17, 0.3], "size": [0.09, 0.085, 0.08], "fur": 0.005},
  "Muzzle":   {"from": "Head", "at": [0, -0.21, 0.285], "size": [0.035, 0.03, 0.028], "color": "#f1e6d4"},
  "Ear.L":    {"from": "Head", "at": [0.028, -0.165, 0.33], "size": [0.04, 0.02, 0.03], "fur": 0.002},
  "Tip.L":    {"from": "Ear.L", "at": [0.036, -0.165, 0.365], "size": 0.007},
  "Elbow.L":  {"from": "Chest", "at": [0.035, -0.07, 0.12], "size": [0.035, 0.045, 0.05]},
  "Paw.L":    {"from": "Elbow.L", "at": [0.035, -0.1, 0.014], "size": [0.03, 0.045, 0.026]},
  "Knee.L":   {"from": "Hips", "at": [0.04, 0.09, 0.12], "size": [0.045, 0.08, 0.07]},
  "Hock.L":   {"from": "Knee.L", "at": [0.04, 0.17, 0.06], "size": 0.024},
  "Foot.L":   {"from": "Hock.L", "at": [0.04, 0.12, 0.013], "size": [0.028, 0.05, 0.024]},
  "Tail":     {"from": "Hips", "at": [0, 0.27, 0.2], "size": 0.024, "fur": 0.014},
  "Tail end": {"from": "Tail", "at": [0, 0.37, 0.32], "size": 0.018}},
  "eyes": [{"on": "Head", "at": [0.022, -0.2, 0.308], "size": 0.018, "look": [0.4, -1, 0], "color": "#7d9a3a", "pupil": "slit"}]}}}}
```

- **Skin.** It runs smoothly from one thickness to the next. `"join": "hard"` makes a part a shell of its own, for robots and
  armor. Names ending in `.L` make the right side too.
- **Colors** run into each other from joint to joint; `fade` 0 gives a sharp edge, such as a sleeve's. `marks` paint a bib, a
  mask or spots.
- **Details.** `carve` cuts a mouth or the inside of an ear, `eyes` sit under lids, `webs` stretch skin between joints for wings
  and fins, and `fur` is a length for each joint.
- **Pose.** `turn` on a joint turns everything that hangs from it. With `bones`, every joint becomes a bone of the same name, to
  be keyed with `pose_bones` and exported to glTF.
- **Changes** name only what differs: `{"Cat": {"make": {"body": {"Tail": {"size": 0.04}}}}}`.

A detailed animal has around 400,000 triangles and one color picture of 2048 pixels; `triangles` sets a limit for games.

### Choosing by eye

Proportions, a pose or a color are easier to see than to work out. `try_values` gives a few values a range and shows up to nine
small numbered versions in one picture. The scene stays as it is until one is picked.

```json
{"vary": {"width": {"from": 0.07, "to": 0.11}, "coat": ["#c98a4b", "#6b5a4a"]},
 "change": {"objects": {"Cat": {"make": {"body": {"Head": {"size": ["=width", 0.085, 0.08]}, "Hips": {"color": "=coat"}}}}}}}
```

`{"pick": 6}` applies version 6; with `"narrow": true` it also shows nine more, closer around it.

### Grass, fur and hair

`grow_hair` covers ground of any size: where `max_strands` is too low for the density, grass grows only where the active
camera sees it, as dense as asked near the camera, thinner and with wider blades beyond. Grow it again after moving the
camera or changing the ground.

`grow_hair` grows thousands of thin strands out of an object's surface, as one child object of kind
`hair` (`Lawn grass`, `Bear fur`, `Head hair`) that moves, turns and scales with it:

- **grass**: slightly folded blades, 15 cm long, that taper to a point, only where the surface faces up
  (`max_slope` 60 degrees): a lawn on a plane, a meadow on displaced terrain, moss on top of a rock.
  Blades are colored dark at the root and lighter at the tip.
- **fur**: short dense strands all over the surface: an animal, a rug, a teddy bear.
- **hair**: long fine strands combed down the surface, parting at the crown: a head, a mop, a tassel.
  Give it a `max_slope` (around 100 on a ball-shaped head) to keep the face and neck bare.

Strands start at random points spread evenly by area (`density` per square meter, up to `max_strands`,
at most 300,000), leave the surface along its normal, a little tilted at random, and bend under gravity
(`droop`), wind round (`curl`) and gather at the tips with their neighbors (`clump`). `randomness` varies
their length and direction. The same seed gives the same strands, and growing again with the same name
replaces them in place, so tune the look and grow again. `color` is the root and `tip_color` the tip:
between them the strand is shaded through a small gradient picture laid on with the strands' texture
coordinates, which exports to glTF as it is. Strands are real triangles, so they render, cast shadows
and export like any mesh: 30,000 blades are about 400,000 triangles. On a character bound to bones
(`bind_skin`), strands grow from its rest shape and each is bound to the bones under its root, so fur
and hair stay on the skin as it bends: a bent elbow keeps its fur within a few millimeters of the arm.

## Material presets

`material` on `set_material` and every create tool sets a whole real surface at once: color, roughness,
metallic, pattern, relief and glass. Ground and stone: grass, soil, sand, snow, stone, concrete, asphalt,
brick, marble, plaster, tiles. Wood: oak, walnut, pine. Soft and plain: fabric, leather, rubber, plastic,
ceramic, paper, wax. Metal: brushed_steel, chrome, aluminum, gold, brass, copper, iron. Glass: glass,
frosted_glass, water. 3D printed, with 0.2 mm layers going up the object: pla, matte_pla, silk_pla, petg,
clear_petg. Other arguments given with it adjust it (`material: "plastic"` with a color). A preset in another color
keeps its character: its second color shifts with the first, unless `pattern_color` is given too.

## Patterns

A material can carry a procedural pattern in a second color: checker, stripes, bricks, tiles, wood,
planks, marble, noise or grass, with `pattern_scale` the size of one repeat in meters. Patterns are box-projected in the object's
own frame, so they move and scale with the object without stretching. Where a curved surface turns from
one side of the box to the next (a ball, a cylinder, a rounded edge) the sides blend by the surface's
direction, as Blender's box mapping with a blend does, so marble, wood and noise show no seam; flat faces
still take one side alone. Wood is solid wood: its grain runs along the
longest side of each separate part of the object, so up a table's legs and along its top. On anything broader
than 1.25 m across the grain (a floor, a wall) it shows as planks: boards, four across each
repeat, with staggered ends, a shade of their own and dark joints, along the object's
longer horizontal side (`pattern_scale` 0.6 gives 15 cm floorboards). `planks` asks for those on anything. Scenes saved
before 1.37 keep their boards. Tiles are square, two across
each repeat like checker squares (`pattern_scale` 0.3 gives 15 cm kitchen tiles), each glazed a slightly
different shade, with grout lines in the second color. Grass is a lawn from standing height: soft patches metres
across and a grain of blades (`grow_hair` grows real ones close to the camera). One C++ implementation bakes a seamless tile used both by the viewer
and by glTF export (as an embedded PNG with matching UVs), so exported files look like the viewer.

`flat_shading: true` lights every face as one flat plane, the faceted look of low-poly trees, rocks and
islands. It is applied to the shown mesh (after any modifiers), so the viewer, renders and glTF export
all show it; scattered copies share one faceted mesh. `smooth_angle` (degrees) shades by angle instead,
like Blender's auto smooth: smooth across edges whose faces meet at less than it, crisp at sharper ones
(30 for a machined part, 180 for smooth everywhere). Texture seams stay where they are.

`bump` (meters, up to 0.1) gives a pattern relief: mortar sits back from the bricks, board joints and
tile gaps are grooves, marble veins and noise become shallow dents. The surface stays flat; only the
light follows the relief, in the viewer, in renders and in glTF export (as a baked normal map, which
Blender reads).

## Node materials

A material can be a small graph of nodes, written as JSON in `set_material`'s `graph`, as Blender's
shader nodes are drawn: noise, voronoi cells, waves, gradients, checker, the patterns, color ramps,
mixing (mix, multiply, screen, overlay and the other blend modes), math, map range, separate and
combine, hue/saturation/value, invert and mapping, fed by texture coordinates, and feeding base color,
roughness, metallic, bump, emission and alpha. Settings that are one number for the whole surface
(bump depth, emission strength, transmission, ior, subsurface, alpha cutoff) go in `output` too.

```json
{"coordinates": "box", "scale": 0.5,
 "nodes": {"n": {"type": "noise", "scale": 4, "detail": 5},
           "r": {"type": "color_ramp", "fac": "n", "stops": [[0.3, "#5a4632"], [0.7, "#a08060"]]}},
 "output": {"base_color": "r", "roughness": 0.7, "bump": "n", "bump_depth": 0.004}}
```

An input is a number, a color (`"#rrggbb"`), a vector (`[x, y, z]`), or another node by name
(`"n"`, or `"n.color"` for one of its outputs); a color read as a number is its brightness, as in
Blender. `coordinates` says where the graph reads the surface: `box` (default) lays it on the object's
sides as patterns are, in repeats of `scale` meters, and its noise and cells repeat seamlessly there;
`object` and `world` read the 3D point (meters in the object's own sized frame, or in the world);
`uv` reads the mesh's texture coordinates. The `coordinates` node gives all of them, and the surface's
normal, inside one graph. Mistakes come back with what was wrong and what would do: an unknown node type
with the list of types, a loop between nodes, an input of the wrong kind.

`get_material` returns a material as a graph: an object's own (`name`), or a preset (`material: "brick"`),
so the AI can open one of the 36 presets, change a color stop or the scale of its noise, and give it back
to `set_material`. Presets given back as graphs render as they did (renders of nine of them, from
brick and oak to glass and wax, match the preset to the level). The graph is compiled once into a short
program that the path tracer runs for each ray and the viewer runs in its fragment shader, so the two
show the same surface; it is kept in scene files (and checked when read, as untrusted input), and glTF
export bakes it to textures: one repeating tile when it reads only box coordinates (512 pixels, on the
box-projected texture coordinates), otherwise a 1024-pixel picture over the object's own unwrapped
layout, with base color, roughness and metallic, emission and a normal map from the bump. Giving
`color`, `roughness` or `metallic` that the graph sets is refused (change the graph instead); a pattern
or an image replaces the graph.

## Text, images, lights and animation

- **Text** uses fonts installed on the computer (only the system font folders are read). Missing glyphs
  are skipped and reported. Text is an ordinary mesh: bevel, booleans and patterns work on it.
  `bevel` rounds the letters' front and back edges as Blender's bevel depth does, bevelling the outline
  before extruding: the sides keep the letter shapes, and strokes too thin for the full rounding get as
  much as fits (about 0.02 times the size looks cast or moulded). `create_extrusion` has the same for
  signs, plaques and logos.
- **Images** are PNG or JPEG files (at most 64 MB and 8192 pixels a side). `tile` repeats the picture
  every `image_scale` meters, `fit` stretches it once over each side, `uv` uses the mesh's own
  coordinates (imported models). The original file is embedded in exported glTF.
- **Texture maps** add the detail of photo-scanned and game materials, each laid on like the image
  (`image_mapping`, `image_scale`), so a pack of maps tiles or wraps together:
  - `normal_map` (OpenGL / glTF style, green up) gives dents, grooves, weave and pores that catch the
    light without changing the shape; `normal_strength` 0-10 tones it down or up. On the mesh's own
    UVs it uses MikkTSpace tangents, the frames Blender and glTF bake normal maps against.
  - `roughness_map` and `metallic_map` scale `roughness` and `metallic` (set to 1 when a map arrives
    alone). Grey pictures work, and so does glTF's packed picture (roughness in green, metallic in
    blue) given to both.
  - `occlusion_map` darkens creases in the viewer and in export (`occlusion_strength` 0-1); the path
    tracer finds the real shadows itself.
  - `emission_map` says which parts glow, times `emission` (white when none is set); in `render_image`
    only those parts light the scene.
  - "none" removes a map. Maps and a procedural `pattern` do not mix: setting one clears the other.

  `import_gltf` also loads files that require the extensions it reads (texture transforms, emissive
  strength, transmission, IOR) and quantized meshes (`KHR_mesh_quantization`, as optimizers write);
  it refuses only files that require something else, saying which. Meshes compressed with meshopt
  (`EXT_meshopt_compression` or `KHR_meshopt_compression`, as gltfpack writes) and with Draco
  (`KHR_draco_mesh_compression`, as Blender, Sketchfab and Cesium write) are decompressed: Draco
  files match their uncompressed versions to within its quantization (a fraction of a millimeter),
  skinned and animated characters included. Unlit materials (`KHR_materials_unlit`) come in as
  glowing surfaces of their color, the older specular-glossiness materials
  (`KHR_materials_pbrSpecularGlossiness`) are turned into metallic and roughness by Khronos' formula,
  pixel by pixel when they have pictures, and meshes placed many times (`EXT_mesh_gpu_instancing`,
  up to 20,000 copies) become one object per copy. Clearcoat, sheen, iridescence and the other extra
  layers are left out with a warning that names them.
  `import_gltf` reads all five maps with their texture transforms (`KHR_texture_transform`) and
  their samplers' repeat, clamp or mirror wrapping, and `export_gltf` writes them back, packing
  separate roughness and metallic pictures into one. Scene files keep them. Maps on a second set of
  texture coordinates (`TEXCOORD_1`, where lightmaps and baked occlusion often live, or an FBX
  file's second UV layer) are laid on by that set in renders and the viewer; booleans,
  subdivision, solidify, cuts, mirrors and arrays keep both sets, and `export_gltf` writes both.
  `set_material` `second_uv` lists the maps that use it (`["occlusion"]`; `[]` for none). A file
  that points a map at a set it does not carry gets a warning and the map uses the first.
  `image_wrap` (`repeat`, `clamp`, `mirror`) sets the wrapping of pictures on the mesh's own UVs.
- **See-through parts** come from the image's alpha channel times `opacity`, as `alpha_mode` says:
  - `mask` cuts the surface out where alpha is below `alpha_cutoff` (default 0.5): a leaf, a fence,
    lace, a stencil or a decal on a plain plane. Rays pass through the holes, so shadows have them
    too. A PNG with transparent pixels is cut out by default; `alpha_mode` `opaque` keeps it whole.
  - `blend` lets light through in proportion: a sheer curtain or veil, tinted film, smoke and cloud
    cards. `opacity` below 1 sets it by default. In renders a ray passes such a surface as often as
    it lets light through, spread evenly over each pixel's samples, and shadows are dimmed by exactly
    its share, so it renders without extra grain. The viewer blends it over what is behind, inner
    faces first so a glass's far side shows through its near side, and casts its shadow where it
    is at least half there.
  - For glass use `transmission` instead: it bends and tints light, which blend does not.

  glTF's `alphaMode`, `alphaCutoff` and base color alpha come in with `import_gltf` and go out with
  `export_gltf`; scene files keep them. The viewer keeps thin cut-out details such as twigs, wire
  and lettering from fading out at a distance.
- **Lights** follow Blender: power in watts, spot cone size and blend (the soft edge spans the same
  angles as in Cycles), pointing along their -Z axis.
  In the viewer the sun (`set_environment`) casts shadows over the whole scene and, close to what
  the view is on, a second sharper set; up to 8 lamps are drawn and the 4 brightest cast shadows of
  their own; all are exported. The viewer also darkens corners and contacts a little (ambient
  occlusion from the depth of the picture).
- **Cameras** use a focal length on a 36 mm sensor. Press C in the viewer to look through the active one.
- **Imported scenes** keep their shape: `import_gltf` parents each part to the one above it in the
  file (a lid stays on its crate when the crate moves, and an animated parent carries its children),
  makes a group of a node that holds several parts, and brings in the file's point, spot, area and
  sun lights (`KHR_lights_punctual`, its candela turned back into watts) and perspective cameras. The
  first sun light sets the scene's sun. Vertex colors (`COLOR_0`) become a small color picture on
  the mesh, so they render, export and save like any image; tinted glass (`KHR_materials_volume`)
  takes its color from the thickness and the attenuation color.
- <a id="fbx-files"></a>**FBX files** load with the same `import_gltf` tool: give it a `.fbx` path.
  Binary FBX 7.0 to 7.7 is read (what Blender, Maya, 3ds Max, Unity and Mixamo write); ASCII FBX is
  refused with a hint to save it as binary. The file's axes and units are worked out from its own
  settings, so Y-up files in centimeters and Z-up files in meters both stand up the right size. It
  brings in the model hierarchy with FBX's pre- and post-rotations, pivots and offsets, polygons of
  any number of corners (concave ones cut by ear clipping), normals, UVs and vertex colors, one part
  per material, materials (diffuse color and factor, opacity, emission, shininess turned into
  roughness as Blender does) with their diffuse, normal and emission pictures (embedded in the file,
  or files next to it), skins with up to four bones per vertex, shape keys (their weights animated
  too), and every animation stack as a clip, in the old or FBX 2019's time base as the header says (an
  animation longer than an hour is left out with a note, not the file). Point, spot and directional
  lights and perspective cameras come in with Blender's units: Intensity 100 is 1 W (a sun of strength
  1), a spot's OuterAngle is its full cone, a camera's FocalLength is its lens on its film size;
  MotionBuilder's own view cameras ('Producer ...') are left out. Scale glTF cannot hold is reported: a
  parent's scale that FBX keeps off its children or applies per axis (InheritType 0 or 2, from
  MotionBuilder and Maya), and a skeleton sheared by an unevenly scaled, turned parent. A skeleton that
  bends no mesh (a rig exported on its own, an animation file's bones) comes in as bones, as Blender
  brings it in as an armature, with its animations; the result says so and names `rig`, which puts
  those animations onto a character in the scene instead. Over the 8,801 FBX files of the KayKit asset
  packs every one imports, in 16 ms each at the median (two hold only an animation: they come in as
  their skeleton playing it, with a note that `rig` puts it onto the character).
- **Animation** keys an object's location, rotation and scale at times in seconds. Smooth keys ease in
  and out without overshoot and follow the same curves as Blender's default (auto-clamped handles with
  continuous acceleration: the speeds at a run of keys are solved together so the motion's acceleration
  does not jump at a key); `ease_in` speeds up into the next key
  (a fall), `ease_out` slows into it (a throw), `ease_in_out` stops at both keys even in the middle
  of a motion. Three more follow Blender's easing modes: `back` overshoots the next key by a tenth and
  settles (a pop, a snap into place), `bounce` lands on it and bounces three times, ever lower (a
  dropped ball, a crate falling), `elastic` springs past it and wobbles in (a spring, jelly). Exports
  sample those at 120 fps and at each landing, so glTF players show the same bounces. Keys set only
  the channels given, so squash can be keyed around a contact on its own. An object's own transform is its rest
  pose; keyed channels override it, and modifiers use the rest pose. Export bakes smooth curves at
  30 fps. Keys can be gathered into [clips](#animation-clips) that loop, follow each other and blend.
- **Paths** (`follow_path`) send an object along a smooth curve through points (or straight from point
  to point) between two times: a car on a road, a train on a track, a camera fly-through, a bird
  circling (`closed: true` makes laps). It moves at an even speed along the curve, easing in and out
  unless `timing` is `linear`, and turns to face the way it goes while staying upright, tilting up and
  down slopes. Its front is -Z for cameras and lights and -Y for anything else (what Blender's front
  view sees); `facing` names another axis for models built pointing elsewhere. The path is in the
  parent's space, so a path on a moving parent rides along with it. `bank` leans it into the turns,
  the given angle at the path's sharpest turn and less on gentler ones (a bike 20-40 degrees, a plane
  30-60, a car's body roll 2-5), averaged over each stretch of the curve so it does not rock between
  points. `follow_up` carries its up along the path without twisting (parallel transport, a
  rotation-minimizing frame), so it goes upside down through a loop or a corkscrew and comes round
  without a twist; on a closed path the twist left at the end of a lap is spread over the lap.
- **Tracking** (`track_object`) keeps objects facing another one: a camera that keeps a moving car in
  the frame, a spot following a dancer, a turret watching a target. It aims at the middle of the
  target's shape and stays upright, from any parent; combined with a path it makes a tracking shot.
  Paths replace location keys and tracking replaces rotation keys while they last. Scene files keep
  both; glTF export samples them at 30 fps, so other programs play the same motion.

## Scene files and parents

`save_scene` writes everything needed to continue later into one `.shapeword` file: each object's own
shape, modifier stack, material (images embedded as their original files), lights, cameras, environment,
animation, parents, the active camera and the time. Modifier results are recomputed on opening. Without
a path it saves to the scene's current file; replacing any other existing file needs `overwrite: true`.
Saves write a temporary file first, so a failed save never damages the old one. Opened files are
treated as untrusted and fully checked. `shapeword scene.shapeword` or `shapeword --mcp scene.shapeword`
starts with a saved scene; the window title marks unsaved changes with `*`.

With `folder: true` the scene is saved as a folder of that name instead, to keep in git. `scene.json` holds
everything but the bulk data, one field a line; meshes, pictures and other data are files in `assets/`, named
by their content, so changing a color touches one line and no asset. Files in `assets/` that the scene no longer
uses are removed when it is saved; other files are left alone. `open_scene` opens the folder as it does a file.
Objects refer to each other by name, and to meshes, pictures and recipes by a name made from their content, so
adding or deleting an object changes no lines but its own, and git merges two such changes by itself. If one side
deleted what the other still speaks of, `open_scene` says which name is missing. The objects of a folder come back in
the order of their names. Folders saved by earlier versions still open. The folder is written file by file,
`scene.json` last.

A child's location, rotation and scale are relative to its parent, and it follows the parent's movement
and animation. `set_parent` keeps children where they are by default. Deleting a parent keeps its
children in place. Exported glTF files keep the hierarchy; a hidden parent becomes an empty node.
Modifiers keep measuring in the object's own scale, but mirror planes and boolean cutters are in the
world, so moving a cutter's parent moves the cut.

## STL, 3MF, OBJ and PLY (3D printing, scans)

`export_mesh` with a `.stl` path writes a binary STL with Z up in millimeters (`units` cm or m if the
slicer wants them), the posed shapes of the named objects, a collection or everything visible, each
with its modifiers applied. The result gives the printed size and warns about each part that is not
watertight (an open plane, a lathe without a bottom), since slicers cannot fill those. With
`repair: true` those parts are mended in the file (the scene stays as it is): hairline gaps are welded
shut, and a part with real holes is rebuilt as one closed shell from cells 1/200 of its size. A `.3mf`
path writes 3MF, what PrusaSlicer, Bambu Studio, OrcaSlicer and Cura open and what Claude's 3D Builds
imports and exports: Z up in millimeters (or `units`), each object its own part with its name and its
color, vertices shared as the format asks, so a slicer can place, color or print the parts apart. With a `.obj`
path it writes Y-up OBJ in meters with a `.mtl` file: colors, roughness, metallic, glass and glow as
Blender reads them, and image textures next to it: the color picture (`map_Kd`), see-through
(`d`, `map_d`), normal (`norm`), roughness and metallic (`map_Pr`, `map_Pm`) and glow (`map_Ke`) maps.

`import_mesh` reads OBJ files with their objects, groups, materials, UVs and textures (only from the
OBJ's own folder), the same maps and `map_Bump` when it holds normals (a height bump map is
reported and left out), and ASCII or binary STL files, taken as millimeters unless `scale` says otherwise.
Faces with more than three corners are cut into triangles by ear clipping, so concave ones (an L, a
star) keep their shape, and a face that comes back to a vertex it passed (`f 1 2 3 4 1 5 6 7 8 5`, as
some programs write faces with holes) is filled as an outline with holes in it. OBJ files are read as
forgivingly as Blender reads them: a number that is missing or unreadable is 0 (the vertex still
counts, so later faces name the right ones), a face that names a vertex that does not exist is
skipped, and a line ending in a backslash goes on in the next; each kind is reported once, with the
first line it happened on. A 550k-triangle OBJ loads in about 3 s.

3MF files are read with their own units (micron to foot), every part the build places with its name,
the transforms of build items and components (a mirrored part keeps facing out), parts kept in model
files of their own (the production extension Bambu Studio and OrcaSlicer write) and colors from base
materials and color groups; a part with several colors stays one object, its colors a picture on its surface. Files saved by Bambu Studio,
OrcaSlicer and PrusaSlicer also give their filament colors: each part has the one it is set to print in, and
colors painted on by hand are read, also where a stroke crosses a triangle. Support parts
are left out, texture coordinates are reported and left out, and the zip and XML are checked as
untrusted: no document types or entities, sizes, nesting and triangles placed by components capped.

### A new version of a design

A design changes while its scene is being made. `import_mesh` with `update: true` puts the shapes of the new
file in place of the old ones, part by part, by the parts' names in the file. Where the model stands, how it is
turned and scaled, its parents, keyframes, lights and cameras stay. So do a finish or color given here; a
part that still has the file's color gets the new file's. New parts are added beside the others, parts the
file no longer has are removed, and a part reshaped here (cut with a boolean, sculpted) is reported.
The file may have another name than before when only one imported model is in the scene; otherwise
`names` says which objects it replaces. Scene files remember the import (the file's name, not its folder).

### Pictures of a print

`present_model` takes the `path` of a 3MF or STL (or `names` of objects in the scene) and does the rest:
the parts look printed in `filament` (pla by default for a file; matte_pla, silk_pla, petg, clear_petg), in their own
colors, with visible layers; the model stands at its true size in a `setting` (studio, desk beside a
mug and a notebook, shelf beside books, or wall); and it has four cameras: the main picture, a close-up
with a soft background, a turntable of 4 seconds and, with several parts, an exploded view. It returns a quick
look. With `folder` it saves the finished main picture and close-up; `pictures` asks for the `turntable` and
`exploded` videos too, which take minutes each (`device: "gpu"` helps on a graphics card); `draft: true` makes small, quick ones first. `shape` makes them landscape, wide, square or portrait, and
`rotation` stands up what was printed on its side. When a model lies on the wall as it lay on the printer's bed, or would
fall over, the result has a `suggested_rotation`.

Call it again with another setting, filament or shape and the stage is replaced; with the path of a new
version of the same file, the model is. Everything else in the scene is hidden, not deleted, and the stage
is ordinary objects in the collection "Presentation".

### Checking a print

`check_print` looks over objects the way a filament printer will meet them, as they stand: the bed is
at their lowest point. It reports the printed size, the volume and a rough filament weight (PLA, the
shell solid and the inside at `infill`, 15% by default), and warns, naming the part, where on it and
the fix, about:

| Kind | What |
|---|---|
| `not_watertight` | Holes or open edges: slicers refuse or misfill them (`export_mesh` `repair: true`) |
| `too_big` / `turn_to_fit` | Larger than `build_volume` (256 mm cubed by default), or fitting only turned a quarter |
| `thin_wall` | Walls thinner than `min_wall` (0.8 mm) over a share of the surface, measured by rays cast inward to a far side facing back (within 30 degrees, so the flared lip of a rim is an edge, not a wall); thinner than the `nozzle` (0.4 mm) they do not print at all |
| `overhang` | Surface hanging over more than `max_overhang` (45 degrees from vertical) above the bed, which needs supports; it names the side that, turned down, would need least |
| `small_contact` | A part touching the bed on a speck (a ball): it comes loose without a flat bottom or a brim |
| `floating` | A part in mid-air that touches neither the bed nor another part |

Lengths in its arguments and results are millimeters.

PLY files (what 3D scanners, photogrammetry and point-cloud tools write) are read in ASCII and in
binary of either byte order, taken as Z up and in meters as Blender reads them. Faces may come
before the vertices they name and coordinates in any order and of any number type; triangle strips
are unrolled; extra elements and properties are passed over. Vertex colors (or colors per face) come
in as a small palette picture, as glTF vertex colors do, since Shapeword meshes keep no colors of
their own: each face gets the average of its corners. Texture coordinates (`s t` or `u v`) are kept
with the picture a `comment TextureFile` line names, read from the PLY's own folder. Files of only
edges or points are refused, as for OBJ.

Imported shapes get their origin at their middle, and the file's normals or, without them, smooth or crisp
normals by the angles between faces.

## Final rendering

`render_image` path-traces the scene on the CPU, using all cores, so it also works with
`--headless` (or on the graphics card: see [On the graphics card](#on-the-graphics-card)). Every lamp casts soft shadows (lamps have Blender's 10 cm radius and the sun a 1.5 degree
disk), light bounces between surfaces, and metals and glossy surfaces reflect the other objects. Materials,
patterns, images, the environment and light units are the viewer's, so a render looks like a cleaner
version of `capture_view`. Samples per pixel trade time for noise: 16 for a quick look, 64 by default,
256 or more for a clean result. Sampling is adaptive: every 8x8 block of pixels takes at least an eighth
of the samples and stops once it is smooth, so walls and sky finish early and the time goes to shadows,
glass and lit corners. `max_seconds` stops early with fewer samples; the warning then says how long all
of them would take and what to change. Rooms render quickly too: a light
that could add only a little at a point (a far lamp, a faint glow, a deep bounce) has its shadow tested
only now and then and counts for more when it is, which is the same on average for far fewer rays;
shadow rays rule out opaque surfaces before stepping through glass; and the sky is sampled from a
table read in one step. Images are the same
whatever the number of threads.

The first bounces of every sample use a scrambled Sobol sequence (Burley's shuffled Owen
scrambling) instead of plain random numbers, so samples spread evenly over the lamps, the sky and
each surface's reflection and the noise falls faster for the same samples. Rough metals keep the
light that plain GGX loses between microfacets (Turquin's energy compensation), so a brushed metal
is as bright as a polished one, as it is in Cycles, and frosted glass the same way: a white glass
ball in even light is as bright as the light around it, at every roughness. `bounces` (default 6, up to 32) is how often
light may bounce; `clamp` (default 10, 0 for none) caps the light a single indirect sample can add,
which removes fireflies at the cost of a little light, like Cycles' indirect light clamp. After a
diffuse bounce, mirror-like surfaces are treated as a little rough (path regularization), which turns
the bright speckles of caustics into a soft glow. A smooth-shaded ball made of flat triangles casts
its shadow from the smooth surface, not from the facets (Hanika's shadow terminator fix), so the edge
of its lit side does not show steps. Renders larger than 2048 pixels are saved to a PNG and returned
shrunk. While a render runs, the MCP server and its window wait for it.

### The second look

With `purpose: "final"` the first call in a scene saves nothing yet. It returns a small picture (up to 900 pixels
and 25 seconds) for a critical look, with what can be measured in it: which things show and how much of the
picture each fills, dim or flat light, one color over most of it, bare stretches of floor or wall, things made of
one plain shape, cut off by the frame or not in the picture at all, what hardly shows (hidden behind other things, a sliver at
the edge, too far away, or few of a group of scattered copies, with how many can be seen), a product or a room that is lit by hand although a
[look](#light-in-one-setting) would do it, what makes a [room](#light-in-one-setting) look like a stage set, every warning of `check_scene` once more, and
four questions for whoever knows what was asked for. Write down all that is wrong, correct it, and make the same
call again with that list as `corrected`: it then renders and saves. It comes once per scene, so not again after a later change, and not for a scene opened from a
file. `purpose: "review"` gives it whenever you ask, `purpose: "draft"` renders a quick small picture, and without
`purpose` the picture is rendered at once.

The final picture itself warns when its main thing is cut off by one edge, as happens when something was made taller
under a camera that stands still. Give the camera `frames` and it follows.

### On the graphics card

`render_image` with `device: "gpu"` renders on the graphics card through Vulkan compute shaders, so
it runs on any card with a Vulkan driver: NVIDIA, AMD and Intel, built-in graphics included. It takes the
CPU renderer's light paths line for line (the same materials, lights, sky sampling, glass and depth of
field, the same Sobol sampling of the first bounces), and the processor still prepares the scene,
samples adaptively and denoises, so the picture is the CPU's, give or take the grain: the tests render
the same scenes on both and compare them block by block, in CI on Mesa's software Vulkan (lavapipe).
The card takes plain materials (color, roughness, metallic, glow, glass), the patterns with their
relief (checker, stripes, bricks, tiles, wood, marble, noise), node materials (every node, all four
kinds of coordinates, relief and glow), pictures and texture maps (color, normal, roughness, metallic and
emission; tiled, fitted or on either set of uvs), see-through and cut-out surfaces with their shadows (by
a picture's alpha, `opacity` or a node material's `alpha`), subsurface scattering, every kind of light (sun, point, spot, area,
glowing surfaces), the studio, the daylight sky and HDRI pictures, depth of field, fog (even or lying
on the ground, with the beams and shadows in it), volumes (smoke, fire, clouds, murky liquids) and motion
blur, of things and of the camera. Scenes with volumes so folded that one ray crosses their surfaces more
than 63 times, or with more than 8 million moving triangles (counted once for each moment of the motion
blur), render on the processor, and the result's `gpu_note` says which object or setting kept them
there; so do machines without Vulkan. `device:
"auto"` uses the card when it can. The result's `device` names the card that rendered. Even built-in
graphics help: on an Intel UHD 730 a room with lamps, glass and metal (640x480, 64 samples) took 14 s
against 25 s on the processor beside it, a scene where every surface is a node material 23-30 s against
62-65 s, a ball and floor under five 2048-pixel maps 4 s against 7 s, a tree of 4,000 cut-out
leaves 1.8 s against 3.1 s, a metal wheel and a box blurred by their motion 3.6 s against 6.5 s, smoke, a fire and a murky glass 12 s against 13 s, lamps in fog 7 s against
11 s, and the processor stays free for other work meanwhile.
The first render on the card after installing or updating takes longer while the driver compiles the
renderer (about 10 s on the UHD 730, and 10-30 s more the first time a scene has node materials, pictures,
see-through surfaces, subsurface scattering, fog or volumes, the longest with several of them); the
driver keeps the result. Hardware ray tracing (ray queries on RT cards) is to come as a faster
path over the same design, tested on a card that has it.

`set_environment` `exposure` brightens or darkens the picture in stops, like a camera (+1 doubles the
light), in renders and the viewer alike. `view_transform` chooses how light becomes screen colors:
`standard` (default) clips everything brighter than white, and `agx`, Blender's default view, rolls
bright light off softly and desaturates it toward white like film, so a white product under strong
light keeps its shading. It is fitted to Blender 5.2's own AgX output: on colors left out of the fit it
is within 1.2/255 on average. Renders and camera captures that come out mostly white or black warn, and say
which of these to change.

### Light in one setting

`set_environment` `look` lights a room, a street in the evening or a product the way a photographer would. It works in
`apply_scene`'s `environment` too.

- **`interior`** is a room by day: soft light as large as the window in each window, the sun through the largest
  one onto the wall the camera faces, a weak fill, and film tones.
- **`evening`** is a room or a street with its lamps on: a setting sun that leaves the lamps their share, the dusk sky, weak violet
  light in the windows, and `bloom` 0.3. The lamps are yours to make; `create_furniture`'s table and floor lamps shine warm and
  as strong as this light needs.
- **`product`** is a thing on a backdrop in a photo studio: a tall narrow strip light on each side that draws a long crisp
  streak down whatever is glossy, a soft light overhead, a wide dim one from behind the camera so that the front keeps its
  color, and a light of its own for the wall behind. All of it is laid out from the size of the product and the camera, and
  stays out of the picture. `light_from` (`left` or `right`) makes that side the main light and the other a weaker one,
  with a crisp highlight on that side and a soft shadow to the other; without it both sides are about as bright. The strips are
  narrow and bright and stand outside the picture, leaning back with `light_from`, so that upright sides mirror them over
  more than half their height while the ground beside them does not burn out and the backdrop stays even from top to bottom. The exposure is measured on
  the surroundings as if they were white, so white ground comes out white without burning out, and a dark backdrop stays dark.
- **`none`** removes the lights a look made. The sky, sun and exposure stay; undo brings the earlier ones back.

Shapeword finds the room by itself: a floor with a wall at least 2 m high on one of its sides. Windows may be holes or
glass. A wall left out for the camera gets the fill, and in a room with a ceiling a dark board out of view keeps the
sun from shining in there. When something outside stands between the sun and the window, the sun is moved a little aside
or higher, to a gap. The exposure is measured through the active camera with a small quick render. The result
says what was found and made.

The lights are ordinary objects in the collection `Look`, so they can be changed like any other. Asking for a look again
replaces them, which is worth doing after large changes to the room or the camera. Your own lights are left alone, and
whatever you give in the same call (`exposure`, `sky` and so on) is used instead of the look's value. One thing is
different: a `sun_direction` whose light misses the walls the camera looks at is turned to them, and the result says so. To
have yours all the same, give it in a call after the look, without `look`.

A room gets warnings about what makes it look like a stage set, each with what to do about it: a sun that you aimed
and that falls on the floor, a dining chair beside a sofa, sky over the walls (with the size and place of the missing ceiling), a view past the end of a
wall, a foreground of bare floor (with a better place for the camera), a cropped window, a chair that stands apart, and
ground outside that ends in view. The second look before the final picture says the same. A room seen from above, like a
doll's house, is left alone.

`bloom` (0 to 1) lets light brighter than white spill over its surroundings, as in a photograph: lamps, neon and the
sun glow, white paper does not. It shows in `render_image` only, not in `capture_view` or the live window.

### Glass, glow and denoising

- **Glowing surfaces** (`emission` color, `emission_strength`) are light sources in renders: a light
  panel, a lamp shade or a neon ring lights what is around it. Light from them is found both by aiming
  at them and by bouncing (combined with multiple importance sampling), so small and large glowing
  surfaces both render cleanly. Cut-away parts give no light and see-through parts give their share. In
  the viewer they glow but do not light other objects.
- **Glass** (`transmission` 1, `ior` 1.0-3.0, 1.45 by default) refracts and reflects by its Fresnel
  term; `color` tints the light passing through and `roughness` frosts it (a GGX microfacet model).
  What the camera sees through the first two surfaces of glass (a window pane) and what they mirror are
  both followed and weighed, so panes and what is behind them render without grain on the processor.
  Shadows of glass are lighter and tinted: a clear pane takes next to nothing of the sun falling into a room. The viewer draws glass see-through and tinted, without
  refraction.
- **Denoising** (`denoise`, on by default) removes the remaining grain with a small neural network that knows each
  pixel's surface color and normal. Its weights are those Intel publishes with Open Image Denoise, and its pictures match
  that library's; they are part of the program, so there is nothing to install. Rooms come out clean from very few
  samples, and more samples bring out finer shadows and textures. It takes a few seconds for a picture of 1200 x 800.
  `denoise: false` shows the raw samples. The WebAssembly module leaves the weights out and uses a simpler filter,
  which needs 32-64 samples.
- **Open Image Denoise** (optional) itself, Intel's library, gives the same picture and may be faster. Shapeword does
  not come with it and does not download it. To use it, unpack
  [its release for your system](https://github.com/RenderKit/oidn/releases) (version 2) and either name the folder
  `oidn` and put it beside the Shapeword program, or set the environment variable `SHAPEWORD_OIDN` to the folder's full path
  and restart the AI app. `render_image` then says `"denoiser": "Open Image Denoise ..."`; if the library does not load, it uses
  the built-in filter and says why in `denoiser_note`. It runs on the processor, also for renders on the graphics card.

glTF export writes these as `emissiveFactor`, `KHR_materials_emissive_strength`,
`KHR_materials_transmission` and `KHR_materials_ior`, which Blender, three.js and others read;
import reads them back.

### Sky, depth of field and animation

- **Surroundings** (`set_environment` `sky`): `studio` is the soft grey photo studio (the default).
  `sky` is a daylight sky that follows `sun_direction`: deep blue overhead and pale at the horizon at
  noon, orange around a low sun, dark at night. `dusk` is the sky while the sun sets: orange toward it, pink and
  violet across from it, deep blue overhead. `image` surrounds the scene with an equirectangular
  panorama: a Radiance `.hdr` HDRI (keeps real light levels, so a sun in it casts sharp shadows) or a
  PNG/JPEG panorama, turned with `sky_rotation`. The middle of the picture faces +X, as in Blender.
  `ambient` sets how strongly the surroundings light the scene. `show_sky` shows them behind the scene
  instead of the background color (on by default for sky and image). Choosing a picture aims the sun at
  its brightest spot so viewer shadows match; set `sun_strength` 0 to light renders by the picture
  alone. Renders sample the panorama by brightness (combined with bounce sampling by multiple
  importance sampling), so a small bright sun gives little noise. The viewer shows the surroundings in
  reflections (blurred by roughness) and as soft fill light. Panoramas are untrusted files: at most
  256 MB and 8192 x 4096 pixels, shrunk to 4096 wide; scene files embed the original file.
- **Depth of field** (`set_camera` `fstop`): a thin lens whose opening is the focal length over the
  f-number, as on a real camera, so long lenses close up blur most. The focus is on `focus_on` (an
  object's center), else `focus_distance` meters along the view, else whatever is in the middle of the
  picture; `render_image` reports the distance it used. Only renders show it.
- **Animation frames**: `render_image` with `frame_start`, `frame_end` and `fps` (default 24) renders
  each frame at time frame / fps to numbered PNGs (`walk_####.png`, # for the digits; at most 1000
  frames) and returns a contact sheet of up to 16 frames spread over the range. `gif: true` also writes
  a looping GIF beside them (`walk.gif`, at most 800 pixels wide, a fixed palette with ordered
  dithering so colors hold still between frames). Existing files are kept unless `overwrite` is given.
  Without `frame_end` the frames run to the end of the animation.
- **Video**: `video: true` also writes an H.264 `.mp4` beside the frames (`walk.mp4`), playable
  anywhere, at the frames' size (made even; tiny frames are scaled up) and fps. It is written to a
  `.partial.mp4` first, so a stopped render never leaves a broken file. On Windows its own encoder (Media
  Foundation) makes it, so nothing else needs installing; on Linux and macOS the ffmpeg program does, if it is
  installed.
- **Stopping and progress**: when the AI app cancels a call, a render, a falling simulation or cloth stops within
  moments and the scene stays as it was. An app that asks for progress is told how far such a call is, at most
  twice a second.
- **Motion blur** (`motion_blur` 0-1, the fraction of a frame the shutter stays open, 0.5 like a film
  camera): moving objects, bones, shape keys and a moving camera smear along their path. Each sample
  sees the scene at its own moment of the shutter (up to 16 moments, spread so even a few samples cover
  it all); only what moves is set up again for each moment. The result says how many objects moved.
- **Resume** (`skip_existing: true`): frames already on disk are kept and only the missing ones are
  rendered, so a long render that was stopped picks up where it left off; the contact sheet and video
  still cover every frame.
- **Previews**: `capture_view` takes `frame_start`, `frame_end` and `fps` too and draws the frames
  with the viewer's renderer in a fraction of a second, from a view that holds still over the whole
  move; `path` saves them as an `.mp4` or `.gif`. Check the timing this way before a final render.
- **Area lights** (`create_light` `type: "area"`, `size`, `size_y`) are glowing rectangles shining from
  their -Z side, like Blender's: soft light and soft shadows, highlights shaped like the panel. Points
  on the panel are chosen by how large they look from the lit point (Cycles does the same), so a panel
  close to a wall lights it with little grain and the `clamp` takes almost nothing from it. glTF has
  no area lights, so export writes a half-space spot light with the panel's size in the node's `extras`.
- **Fog** (`set_environment` `fog` density per meter, `fog_color`) fills the box around the scene and
  its lights: far things fade, and lamps light the air around them, so beams and glows show. Lamp light
  in the fog is sampled along each ray where it is brightest, which keeps beams smooth. `fog_height`
  makes ground fog: the density falls by e every that many meters above z = 0 (in Blender a node setup
  on the world volume's density), computed exactly rather than stepped. `fog_anisotropy` 0.3-0.8
  scatters light mostly forward, so the air glows around a low sun or a lamp seen through it. The
  viewer shows a matching haze, thinning with height too.
- **Volumes** (`set_material` `volume_density` per meter) fill an object with a medium instead of a
  surface, as a Principled Volume in Blender: smoke and mist, a cloud, fire, dust. `color` is the share of
  light it scatters (white cloud, black soot), `emission` makes it glow (fire, glowing gas: a glowing
  volume gives off emission times its depth, saturating where it is thick), `volume_anisotropy` aims
  the scattering (Henyey-Greenstein, as Cycles). With `transmission` the object stays glass and is
  filled with the volume: water, juice, a tinted liquid. `volume_noise` 0-1 breaks the volume into
  puffs (3D noise of `volume_noise_size` meters) that thin toward its sides, so a ball or box becomes a
  cloud or a plume of smoke. The object must be closed (set_material warns if not). Even volumes are
  sampled exactly; noisy ones by delta tracking, and their shadows by ratio tracking, both unbiased.
  Volumes cast shadows and are lit by the sun, lamps and the sky; they are not themselves sampled as
  lights, so a fire lighting a room takes more samples. The viewer draws a volume as a soft see-through
  shape of its average density, without the puffs, and does not show the medium inside glass. glTF
  exports a volume as a see-through stand-in (`BLEND` at the viewer's opacity) with the settings in the
  material's `extras.shapeword_volume`, which Shapeword reads back.
- **Subsurface scattering** (`subsurface` 0-1, `subsurface_radius` in meters) lets light into a material,
  where it wanders before coming out elsewhere: candles glow where a lamp is behind them, jade and soap
  look soft, thin parts light up. It is a random walk with Blender's own color mapping (a thick block
  keeps the surface color) and refracted entry, checked against Blender 5.2 Cycles on the same scene.
- **Glass** has its own allowance of 12 surfaces besides `max_bounces`, so a bottle with liquid inside
  (eight surfaces deep) stays clear instead of turning dark and grainy. Lamps show as highlights in
  glass and mirror-smooth surfaces (their 10 cm sphere), as in Blender; the camera does not see them
  directly. A glass color tints the light through a closed piece once, so `#f0b860` perfume looks
  `#f0b860`, as in Blender.

### Renders while you are away

Modeling takes milliseconds; a 4K picture with many samples or a few hundred frames take minutes to hours. Ask for
*"render this in 4K tonight"* and the AI queues it with `queue_render`:

```json
{"name": "Street", "render": {"path": "renders/street.png", "width": 3840, "height": 2160, "samples": 512}}
{"render": {"path": "renders/walk_####.png", "frame_start": 0, "frame_end": 239, "video": true}, "after": "22:00"}
```

- `render` takes the arguments of `render_image`, checked at once, so a mistake does not wait until the morning. A picture
  may take up to 36000 seconds here (default 3600), and the graphics card is used when it can take the scene.
- The queue keeps a copy of the scene. You can go on changing it, close it, or close the AI app.
- **When**: once keyboard and mouse have not been touched for 10 minutes (`unused_minutes`), on mains power, and
  not before `after`. A film or a game that fills the screen counts as use. `when: "now"` renders at once in the
  background, whatever you do.
- **When you are back** it pauses within a second or so and gives the processor back; it goes on from the same sample when
  you leave again. What it holds in memory stays there while it is paused.
- The pictures appear in their folder when all of them are done. If a file of that name was made there in the
  meantime, they stay in the queue's folder and the list says so.
- **See it**: the window lists the renders in its corner (R hides them), `render_queue` tells the AI and shows it the
  finished picture, and `shapeword --renders` and `--cancel-render` do without either.

The computer must stay on. While it renders, the queue keeps it from falling asleep by itself, but while it waits it does
not: set sleep to more than those 10 minutes. After a restart it goes on as soon as an AI app starts Shapeword or you open
its window; an animation keeps the frames it had, a single picture starts over. On Linux the queue can tell that nobody is there under X11 and
GNOME; elsewhere use `when: "now"` with `after`.

Waiting renders are in `%LOCALAPPDATA%\Shapeword\renders` (macOS: `~/Library/Application Support/Shapeword/renders`,
Linux: `~/.local/share/shapeword/renders`, or the folder in `SHAPEWORD_QUEUE`; the Microsoft Store
version has them in its package's folder), each in a folder of its own. The scene is deleted when its render is done.

## Layout

Agents place things best when they do not have to compute heights and spacings themselves:

- `place_on` moves objects until they touch a surface: a cup onto a table, books onto a shelf (later
  objects rest on earlier ones, so a list stacks), a picture against a wall with `direction`. Contact is
  tested at the vertices of both shapes, both ways, so a small object lands on a large face and a pole
  tip under a large object stops it. Objects that start partly inside something are moved out of it.
  `align` tilts them to the surface, fitted as a plane through the ground under the whole footprint, so a
  crate on bumpy ground sits at the slope's average and not on one bump; `onto` limits the surface to one object and first brings them
  over it. Children travel with their parent.
- `align_objects` and `distribute_objects` work on world bounding boxes, like Blender's align tools.
- `scatter_objects` keeps copies from running into each other (`keep_apart`, on by default; turn it
  off for grass, leaves and pebbles that may overlap), stands each on its lowest point however it is
  turned, and lowers upright copies on a slope until their low side touches. It places copies over the parts of a surface that face up within `max_slope`, weighted
  by area, at least `min_distance` apart, not under other objects (`uncovered_only`) and not into
  them (`avoid_objects`: every object, or only the ones named, such as a path or a house; named ones count when they are hidden too, so a hidden marker can keep a clearing free), and only where the surface holds them up, not over an edge or on a rim (fruit lands in a crate, not on its walls). When copies do not fit, the warning names what covered or blocked the spots. Objects attached to the source (its children) are copied with it, so a tree
  built from a trunk and a crown scatters whole. The copies share the original's meshes and hang from
  one group object, so a thousand trees are cheap and move as one. They follow the surface when it changes
  (see `set_relations` above). The same `seed` always gives the same layout.
  `source` may be a list (three different trees, two rocks): the count is shared between them, they keep
  apart from each other too, all hang from one group, and the result says how many of each were placed.
- `place_along_path` places copies at even steps along a path through `points`: smooth by default,
  cornered with `smooth: false`, `closed` for a loop. With `count` the first copy stands at the start and
  (on an open path) the last at the end; with `spacing` a closed loop is evened out so it closes. Each
  copy stands with its lowest point on the path and turns about the vertical so its `forward` axis runs
  along it (`follow: "tilt"` also leans it with the slope and banking, for rails and sleepers; `"none"`
  keeps its turn); `offset` moves copies to the left of the direction of travel (negative: right), so
  lamps follow a road given by its centre line. Like scattered copies they share the source's meshes,
  bring its children, and hang from one group.
- `drop_objects` lets things fall under gravity and settle on everything else and on each other:
  fruit into a bowl, a heap of rocks, dice on a table, books tipping over. Each falling object collides
  as a set of convex hulls, one for each of its parts (children) and for each separate piece of a mesh
  (up to 16), so a table lands on its legs and a chair falls through nothing between them. With
  `compound: false` it collides as one hull around everything, as Blender's rigid bodies do by default.
  Everything else that is visible collides as its exact triangles, so things land inside bowls and under
  tables. Friction and bounce follow Blender's defaults (0.5 and 0), with its damping, 240 steps a
  second and ten solver passes. `each` sets them per object, with `density` (an iron ball and a cork
  ball on a seesaw), and gives a start `velocity` in m/s and `spin` in degrees a second (a thrown die,
  a rolled ball). A ball (a piece whose corners all lie on one sphere) collides as a true sphere, so
  it rolls smoothly instead of tipping from facet to facet. `rolling` is rolling resistance, which
  Blender's rigid bodies lack: rolled and spun things slow down and stop as on a real floor. It is
  0.05 by default (a wooden floor: a ball rolled at 2 m/s stops after about 4.5 m), 0.005 for a ball
  that should roll far (bowling, billiards), and 0.2 for carpet, grass or sand; `each` sets it per
  object too. Objects that have been still for half a second sleep and wake when something hits
  them, so a settled heap costs nothing while the rest still moves. It stops once everything sleeps,
  then nudges touching faces a fraction of a millimeter apart so they do not show through each other. `animate: true` records the
  fall as keys (Euler angles kept continuous, so tumbling plays back smoothly).
  - Whatever moves from `start` on (keyframes, a path, clips playing, a character bent by its bones)
    pushes and carries what falls and is not pushed back, as Blender's "animated" rigid bodies are:
    a paddle sweeps crates along, a lift raises a box, a turntable turns what stands on it, a walking
    character kicks a ball away. It is posed 60 times a second and moves straight between poses, and
    things on it are carried by its friction. Something it reaches wakes up, so a settled heap can be
    knocked over later. While anything moves, the fall runs for the whole `time`. The result lists
    the `moving` objects. `start` (without `animate` too) picks the moment the fall begins.
- `raycast` and `measure` answer "what is under this point" and "do these touch or float".

## Cloth

`simulate_cloth` makes meshes into cloth and lets it fall: a tablecloth over a table, a blanket on a
bed, a towel over a chair, a curtain hanging from its rail, a flag streaming from a pole. Start from a
plane placed above where it should land, or where it hangs. The mesh is refined first, into triangles
about `resolution` apart (by default about 5,000 vertices over all the cloths: 3 cm on a 2 m
tablecloth), so a plain plane is enough. Everything else that is visible holds it up as its exact
shape, as does the ground. The cloth stops when it is still or `time` runs out (8 s by default). It
then replaces the mesh, smooth-shaded, with any modifiers applied.

- `fabric`: silk, cotton (the default), denim, leather or rubber, after Blender's presets.
  - Silk flows in fine folds.
  - Cotton drapes.
  - Denim folds in wider curves.
  - Leather holds a 25 cm overhang out stiffly.
  - Rubber is heavy.
- `pin` holds one side where it is: `top` for a curtain on its rail, or the side at the pole for a
  flag. `wind` [x, y, z] in m/s blows on it with gusts, and a flag streams and ripples at 4-10 m/s.
- Things that move (keyframes, a path, clips playing, a character bent by its bones) move through the
  cloth and carry it: a box sliding under a tablecloth drags it along, and a walking character
  pushes a skirt or a cape aside. `start` picks the moment on the timeline the cloth begins at, with
  everything where it is then.
- `pin_to` holds the pinned side on an object and carries it along: a cape (a plane behind a
  character, its top at the shoulders) with `pin: "top"` and `pin_to` the character, or a flag on a
  turning pole. Each pinned vertex keeps where it was beside the object's nearest triangle and moves
  and turns with that triangle, so nothing jumps when it starts. Without `pin`, the vertices
  touching the object are the ones held. The cloth starts where it is at `start`: parent the cape to
  the character first (`set_parent`) and it starts on its back even when the character walks a path,
  and is then taken off it, as its own motion carries it. A pinned side that starts more than half a
  meter from the object gets a warning.
- `friction` (0.5) and `thickness` (8 mm, the gap kept to what it lies on) are as in Blender's
  collision settings. `self_collision` (on by default) keeps folds from passing through each other.
- `animate: true` records the motion from `start` as shape keys, `fps` (24) of them a second, each
  fading into the next. The fall or the flapping then plays in the viewer, renders, saves and exports
  to glTF as morph targets.

**How it works**

- Positions are solved directly (XPBD), 15 steps a frame at 60 frames a second.
- Stretching: each edge keeps its length, solved in three sweeps in alternating directions, so a
  hanging cloth does not stretch under its own weight.
- Bending: each pair of triangles resists the curvature across the edge they share. The stiffness is
  weighted by their area, so a fabric bends about the same at any resolution (Blender's implicit solver
  works in angles for the same reason).
- Pinned cloth: every free point is tethered to its nearest pinned one, so a long curtain does not sag
  longer.
- Collisions:
  - the cloth's points against the scene's triangles;
  - its edges against the scene's sharp edges;
  - the scene's corners against its triangles, so a table's rim and corners cannot cut through it.

  All of them have friction.
- Moving objects: their triangles are posed every frame and swept across its 15 steps, and the
  cloth is checked against where they are at each step. Friction is measured against the surface's
  own motion, so cloth lying on a moving top travels with it, and the cloth may leave a surface as
  fast as the surface pushes it.

**Warnings and limits**

- It warns about:
  - cloth still moving at the end with no wind blowing (give a longer `time`);
  - stretching of more than 5 %, which usually means it is caught on something sharp;
  - a pinned side with no vertex on it.
- It refuses meshes that are bound to bones, have shape keys or are animated.
- It refuses moving objects of more than 200,000 triangles, and a `pin_to` object with no cloth
  vertex near it when no `pin` side is given.
- It refuses runs over 500,000 vertex-seconds: make `resolution` larger or `time` shorter.

## Several agents on one scene

Commands run one at a time, so agents that share a connection (for example Claude Code subagents) never
interleave half-done changes. Every result reports the scene's `revision`, which goes up with each
change. A changing command can pass `expected_revision`, the revision its plan is based on. If the command
would change an object, or the environment, that has changed since then, it does nothing and names it, so
the agent can look again and decide instead of overwriting another agent's work. Changes to different objects
go through, and an object that only follows another one (a vase on a table that grows) does not count as
changed by the command. `run_tools`, `undo`, `redo` and commands that replace the whole scene need the exact revision. Undo history and the animation time are shared by all agents.

Every command checks its arguments and either succeeds completely or changes nothing.
Error messages are written for the AI: they name the bad argument and what was expected.

## Watching the AI build

The **Shapeword** entry in the Start menu (or `shapeword --watch`, or just `shapeword`) opens a window
that shows the scene of a running AI session and follows it as it changes. Open it before or after the
AI starts; close and reopen it at any time, the session goes on without it.

- Until a session has a scene, the window shows an empty grid and its title says it is waiting.
- The view goes to what is being built: each step moves it to the things that were added, or else moved or reshaped,
  with some room around them, and turns it when a wall or a roof hides them. Move the view yourself and it stays where you put it;
  **F** shows the whole scene and follows the building again.
- With several sessions (say Claude Desktop and two Claude Code projects) it stays on the one it shows
  while that one keeps changing, and moves to another once the shown one has been quiet for 10 seconds
  and the other changes. **Tab** picks one to stay on; after the last one it goes back to following
  automatically. The title names the session, its scene file and its object count.
- Several agents working on one scene (such as Claude Code subagents, which share their session's
  Shapeword) show up as one session: the window shows every change, whoever made it.
- When the AI client stops, the last scene stays with *(session ended)* in the title until another
  session starts building.
- The window never changes the scene: orbit, zoom, look through the camera (C) and play the animation (Space)
  as in any viewer, while the AI's commands stay the only changes.
- **Pointing**: click something, or several things with Shift held, and tell the AI "make this one red" or "a
  window here". `get_pointed` gives it the objects and the exact places, which stay marked in the window. A click
  on nothing takes the marks away. While something is marked or taken apart, the window stays with its session.
- A click also plays what `set_on_click` gave the object (a door opens), and **E** takes the clicked model apart, or
  the one with the most parts when nothing is marked, and puts it back together. Both only show in the window.
- Renders that wait until you are away, and those done in the last 12 hours, are listed in the lower left corner
  ([Renders while you are away](#renders-while-you-are-away)). **R** hides the list.
- Opening it a second time brings the open window to the front.

The session shares its scene over a local named pipe that only your Windows account can open; nothing
goes over the network. The first update carries the scene as shown (modifier results included), later
ones only what changed: moving an object sends a few kilobytes, however large the scene. A window that
falls behind gets the latest state, not a backlog. Every update is checked like a scene file before it
is shown.

## Command line

```
shapeword                          watch the AI build (the Start menu entry; same as --watch)
shapeword scene.shapeword          viewer with a saved scene
shapeword --demo                   viewer with the demo scene
shapeword --screenshot out.png     render the demo scene to a PNG and exit
shapeword --mcp                    MCP server on stdin/stdout, with its own viewer window
shapeword --mcp --headless         MCP server without a window (capture_view still works); what
                                   --setup registers, so you watch through the Start menu entry
shapeword --mcp --demo             MCP server starting from the demo scene
shapeword --mcp scene.shapeword    MCP server starting from a saved scene
shapeword --setup                  register with Claude Desktop and Claude Code
          [--client desktop|code|all] [--window] [--remove] [--dry-run] [--config <file>]
shapeword --run script.json        run a list of tool calls, saving files in the current folder
          [--out <folder>]
shapeword --renders                list the queued renders
shapeword --cancel-render <n|all>  take a render out of the queue
shapeword --tool-docs              print the tool reference as Markdown
shapeword --version
```

In MCP mode stdout carries only protocol messages; logs go to stderr. The server exits when the client
disconnects or the window is closed.

## Viewer controls

| Input | Action |
|---|---|
| Click | Point at something for the AI; play its movement, if it has one |
| Shift + click | Point at several things |
| E | Take the clicked model apart, and put it back together |
| Left or middle drag | Pan |
| Right drag, or Shift + drag | Orbit: around the middle of the scene when all of it shows, else around what is under the cursor |
| Scroll | Zoom toward what is under the cursor |
| F / Home | Frame the scene and follow it again |
| C | Look through the active camera (any orbit or zoom leaves it) |
| Space | Play or pause the animation in a loop |
| Z | Solid, wireframe (edges behind faint) or x-ray (see-through surfaces, all edges) |
| Tab | Watch window: switch between AI sessions |
| R | Watch window: hide or show the list of queued renders |
| Esc | Quit |

The camera follows the scene as the AI adds things, until you move it yourself. The window draws only when
something changes, so it costs next to nothing while it stands still. On a computer that cannot keep up it
leaves out the soft shading in corners while the view moves, and adds it when the view stops.

## Build

Requirements (Windows): Visual Studio 2022 or newer with the *Desktop development with C++* workload,
CMake 3.25+, Ninja and Git. GLM, GLFW, nlohmann/json and Manifold are downloaded on the first configure;
`stb_image`, `stb_image_write` and `stb_truetype` are vendored in `third_party/`.

```powershell
./build.ps1 -Test              # debug build + tests
./build.ps1 release -Run       # release build, then start the viewer
./build.ps1 release -Package   # release build + build/release/package/Shapeword-<version>-windows-x64.zip
./build.ps1 asan -Test         # AddressSanitizer build + tests (needs Visual Studio's "C++ AddressSanitizer" component)
```

## Robustness and performance

Every file Shapeword reads is treated as untrusted: glTF (`.glb`, `.gltf` and its buffers), OBJ and its
`.mtl`, STL, 3MF (its zip and XML), PLY, scene files, PNG, JPEG and HDR images. `shapeword_fuzz` (built with the tests) feeds each reader, every tool and the
MCP protocol thousands of mutated inputs made from a rich seed scene, and checks that each is either
read or refused with a clear error, never a crash; scene states the tools produce must also save and
open again. A short run of every target is part of the tests; longer campaigns:

```powershell
build/release/tests/shapeword_fuzz.exe all --iterations 5000
build/release/tests/shapeword_fuzz.exe glb --seed 7 --from 1200 --iterations 1   # repeat one finding
```

Large scenes stay interactive: names and lookups are near-constant time, and ray queries (layout tools
and the path tracer) use a two-level index in which each distinct mesh is indexed once and shared by all
its copies, so scattering 5,000 objects takes about 0.5 s and resting objects on them about 10 ms.
Imported glTF files share meshes the same way. Meshes used once are baked into one world-space tree;
both levels are 4-wide trees whose boxes are tested four at a time with SSE.

Modifier results are kept until something they depend on changes. Most stacks work in the object's
own space, so moving or turning an object reuses them: moving a subdivided 1M-triangle ball takes
2 ms. Only mirror planes, boolean cutters and conform targets sit in the world, so a stack with one
of those is made again when its object moves.

### Blender's own importer tests

Blender keeps the files its importer tests read (87 FBX, 42 OBJ, 4 STL and 31 PLY files from
Blender, Maya, 3ds Max, MotionBuilder, Unity and ZBrush, many with known problems) in the
[blender-test-data](https://projects.blender.org/blender/blender-test-data) repository.
`bench/blender_io.py` imports each in Blender 5.2 and in Shapeword and compares the world-space
triangles, bounds, surface area and animation length; where they differ on an FBX file,
`bench/fbx_spec.py` places the meshes by the FBX format's own rules (checked against ufbx's expected
results) as a third opinion. Of the 164 files, 135 come in as in Blender and 10 more
as the format says where Blender does not (geometric offsets on meshes shared by several models, a
mesh moved after it was bound to its skin, a degenerate triangle Blender drops). Left over: one
MotionBuilder file using InheritType 0 (reported), material animation (not read), an OBJ face that
names all its vertices twice (kept, which Blender drops), and
eleven OBJ and three PLY files of only curves, edges or points (refused: Shapeword imports shapes),
and two PLY files whose vertices lack a coordinate (refused by Blender too).

### Against Blender

`bench/` runs the same work in Shapeword (driven over MCP, as an AI drives it) and in Blender 5.2
(through bpy, timing the evaluated result); see [bench/README.md](../bench/README.md). Medians of three
to five runs on one desktop CPU:

| Work | Shapeword 1.31 | Blender 5.2 |
|---|---|---|
| 40 holes through a 64x32 sphere (boolean) | 0.20 s | 2.3 s |
| Move one of those 40 holes, kept as modifiers | 0.23-0.38 s | 2.2 s |
| Subdivide a torus, level 4 (295k triangles) | 27 ms | 35 ms |
| Array of 1,000 spheres (960k triangles) | 29 ms | 29 ms |
| Terrain: subdivide a plane 5 levels and displace | 1.4 ms | 2.3 ms |
| Export and import those 960k triangles as glTF | 0.6 s | 7.4 s |
| Import a KayKit rig with 29 animations from a 4.4 MB FBX | 0.67 s | 0.77 s |
| Bevel the cut edges of the 40 holes (3 segments) | 0.14 s | 90 ms |
| Decimate a subdivided ball (262k triangles) to a tenth | 0.58 s | 1.9 s |
| Weld 1,000 touching cubes into one bar | 14 ms | 15 ms |
| Remesh the 40-hole ball from 2 cm voxels (181k triangles) | 0.16 s | 0.12 s |
| Drop 100 cubes and balls onto the ground and each other (5 s of falling) | 0.54 s | 6.3 s |
| Inset and extrude the top of a 64k-triangle ball (edit mode, bmesh in Blender) | 0.16 s | 0.15 s |
| Bind a 32k-vertex capsule to 16 bones with automatic weights | 0.07 s | 3.2 s |
| Bend all 16 joints and evaluate the bent mesh | 2.2 ms | 0.8 ms |
| Import a rigged capsule (32k vertices, 16 bones, 2 s of keys) from glTF | 27 ms | 0.19 s |
| Loop a rig's animation 4 times, then 4 more at double speed blended in, baked to glTF | 25 ms | 0.58 s |
| Import a 32k-vertex ball with 8 shape keys and their keyed weights (glTF) | 73 ms | 0.15 s |
| Render 48 frames (320x240, 16 samples) with motion blur to an H.264 .mp4 (Cycles CPU) | 20 s | 60 s |
| Preview those 48 frames as an .mp4 (`capture_view`; Blender's Workbench) | 0.3-0.6 s | 0.8 s |
| Import a ball and floor with five 2048x2048 texture maps (glTF) | 0.26 s | 0.62 s |
| Render that scene at 640x480, 64 samples (Cycles CPU) | 6.3 s | 17 s |
| Import a tree of 4,000 leaf cards cut out of a PNG (glTF) | 0.22 s | 8.1 s |
| Render that tree at 640x480, 64 samples (Cycles CPU) | 5.6 s | 10.3 s |
| Render ground fog, a spot light's beam, smoke, glowing gas and water in glass at 640x480, 64 samples (Cycles CPU) | 7.5 s | 23 s |
| Render a glass bottle in a studio at 600x750, 256 samples, on the built-in Intel UHD 730 graphics (`device: "gpu"`; Cycles CPU) | 34 s | 66 s |
| Render a room lit by a lamp and a window at 640x480, 256 samples, on the same graphics (Cycles CPU) | 25 s | 80 s |
| Render a field of 300k-triangle rocks with a chrome ball at 640x480, 256 samples, on the same graphics (Cycles CPU) | 8.1 s | 45 s |
| Make a table 20 cm taller with 199 things on it, which follow (a script that moves each in Blender) | 8 ms | 3 ms |
| Drape a 2 m cotton tablecloth (4,225 vertices) over a table (Blender cloth, 5 s at quality 5) | 5.2 s | 23 s |

The three graphics card rows were measured with 1.33 (`bench/render.py --gpu`, every pixel taking every
sample, no denoiser); on the processor beside it the same renders took 68 s, 62 s and 29 s, and at the
same samples the noise is the processor's: lower than Cycles' in the bottle and the room, higher in
the rocks. The other render rows were measured with 1.25. 1.26 and later sample better (Owen-scrambled Sobol points and energy
compensation): at the same samples a render takes about 12% longer and has 23% less noise, so it
reaches the same noise about 1.27 times sooner. The boolean, glTF, drop, bevel and skinning rows were run
against 1.26 side by side, alternating, and 1.27 was as fast or faster in each; the machine was busy, so
they are the quieter of two rounds. The bevel of the holes is the one clear loss, though 1.17 halved its rounds (51k triangles against
Blender's 27k, from 105k) and 1.27 made it about a third faster; both bevel times were measured on a busier
machine than the rest of the table. Things Blender has no single step for: scattering 5,000 stones
0.5 s, the full scene check over them 0.1 s, a `capture_view` of them 0.25 s, and a small edit in that
scene about 3 ms per command. In the volumes scene Shapeword's picture is also less grainy at the same
samples: for the same noise it is 4.4 times faster than Cycles at 64 samples and 9.9 times at 256, and
the two engines' 512-sample references differ by 2.2/255 on average.

A second comparison of every feature against Blender's own code and output (1.31) brought these in
line: frosted glass in even light now stays within 1-8% of the light around it (it gained up to 99%),
a panel lamp 5 cm from a wall renders with about a quarter of the noise at 16 samples (Cycles: a fifth),
smooth keys match Blender's curves to 0.5 mm, bent and displaced shapes show no shading seam (they
showed 11-33 degree steps), and the smart UV projection stretches the picture 2-5% less than
Blender's on a ball, a torus, a rock and a bent cylinder. OBJ import is about twice as fast (550k
triangles in 2.7-3.4 s; Blender 3.1 s). Phase 55 followed with Blender's limit surface for subdivision
(a cube and a cylinder now match its size to 0.2%), bones that turn along the shortest arc between keys
as Blender's do (a swing that took a 33 degree detour now matches), AgX within 1.2/255 of Blender's, and
3D text bevelled before it is extruded, as Blender does it (rounded letters failed before). Phase 56
brought Blender's animated (kinematic) rigid bodies and cloth colliders: a keyed paddle now sweeps
dropped crates along (it passed through them before), a turntable turns a crate on it 89 of 90
degrees, and a cape pinned to a walking character follows the walk without its collar jumping.
Phase 57 read Blender's Draco-compressed glTF: a helmet, a truck and a boombox exported by Blender 5.2
with and without Draco render within 0.11/255 of each other, and Khronos' Draco samples (skinned
characters included) match their plain versions to 0.4 mm.

## Source layout

```
src/core       Mesh, Bounds, Transform, Scene, lights, cameras, keyframe animation. Pure data, no GPU or I/O.
src/ops        Geometry operations: primitives, box/extrusion/lathe/tube, text, booleans, bevel,
               subdivision, pattern baking, node material graphs (compiler and interpreter),
               sculpting, modifier evaluation, BVH and scene ray queries.
src/io         glTF: binary export with textures, lights, cameras, hierarchy and animation; import of
               .glb and .gltf (untrusted input, bounds-checked); STL, 3MF and OBJ in and out; .shapeword
               scene files; PNG/JPEG decoding; system font discovery.
src/render     Path tracer: metallic-roughness BRDF, glass, glowing surfaces as lights, soft
               lamp and sun shadows, multi-threaded, and the edge-aware denoiser; its GPU twin in
               shaders/trace.comp (Vulkan compute, compiled to SPIR-V at build time) and gpu.cpp.
src/commands   Named commands with JSON arguments, validation and undo/redo.
src/mcp        MCP (JSON-RPC 2.0) protocol handling, independent of transport.
src/viewer     GLFW window, orbit camera, OpenGL 3.3 renderer with sun shadows, lamps and textures,
               animation playback, off-screen PNG capture.
app            The shapeword executable: viewer and watch window, MCP stdio server, live sharing over a
               local pipe, client setup, scripts, tool docs; shapeword-viewer.exe, the Start menu launcher.
tests          Headless tests for core, ops, commands, export and MCP; the fuzzer (shapeword_fuzz).
examples       Scripts run with shapeword --run (and by the tests).
docs           TOOLS.md (generated tool reference), GUIDE.md (this guide), ROADMAP.md, images.
bench          Timing tests: the same work in Shapeword and in Blender, and path tracer against Cycles.
packaging      install.ps1, the per-user installer packed into the ZIP; the icon (icon/make_icon.py draws it).
.github        The GitHub Actions workflow: release and debug builds with tests, and the ZIP, on every push.
```

## Conventions

- Z is up, units are meters, the ground is the XY plane at z = 0.
- Rotations are XYZ Euler angles in degrees (as in Blender).
- Primitive defaults match Blender's (cube size 2, sphere radius 1 with 32 segments and 16 rings, ...).
- Materials are metallic/roughness with emission and transmission, as in glTF and Blender's Principled BSDF.
- Lights and cameras look along their local -Z axis with +Y up, as in Blender and glTF.
- Colors are sRGB hex at the API and linear inside.
- Hidden objects are not drawn, captured or exported.
- Generated and boolean meshes get auto-smooth normals: edges sharper than 40 degrees stay crisp.
- Meshes are immutable once shared: copies share geometry, and undo snapshots are cheap.
