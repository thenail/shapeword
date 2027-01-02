# Shapeword roadmap

Each phase is one release of new capability; see the [README](../README.md) and the [guide](GUIDE.md).

1. **Foundation**: data model, primitives, viewer *(done)*
2. **MCP control**: command layer, undo/redo, MCP server, capture_view *(done)*
3. **Modeling**: booleans (Manifold), extrusion, lathe, rounded boxes, array, mirror, materials, glTF export *(done)*
4. **Non-destructive stack**: modifier stack the AI can adjust, general edge bevel, glTF import *(done)*
5. **Advanced**: Catmull-Clark subdivision, tubes along paths, procedural patterns with textured export,
   sun shadows, focused captures *(done)*
6. **Scenes**: 3D text, point and spot lights, cameras, environment, image textures, glTF texture
   import, keyframe animation with playback and export *(done)*
7. **Saving and structure**: `.shapeword` scene files, parenting with hierarchical glTF export,
   change checks for several agents *(done)*
8. **Final rendering**: CPU path tracer behind `render_image`, matching the viewer's materials and lights *(done)*
9. **Glass, glow and clean renders**: emissive materials that light the scene, refractive glass with
   tinted shadows, an edge-aware denoiser, glTF material extensions *(done)*
10. **Layout**: resting objects on surfaces, align and distribute, scattering with shared meshes,
   raycasts and measurements *(done)*
11. **Deformers**: bend, twist, taper, displace and solidify modifiers *(done)*
12. **Surfaces and organization**: uv_project (box, plane, cylinder, sphere, smart unwrapping),
    collections, filtered and summarized scene listings *(done)*
13. **Light and camera**: HDRI and procedural sky lighting with importance sampling, depth of field,
    rendering animation frames *(done)*
14. **Release 1.0**: installer and client setup, performance on large scenes, fuzzing of every reader
    and tool, examples and the tool reference *(done)*
15. **Faster renders and finish**: 4-wide SIMD ray index and adaptive sampling (1.5-2x faster renders),
    flat shading, wooden boards, tubes with their origin at their middle *(done)*
16. **Second test drive fixes**: scattering multi-part objects, the conform modifier, clear glass through
    many surfaces, ease_in/ease_out keys, animated GIF output *(done)*; 1.2.1 after a side-by-side test
    with Blender 5.2 Cycles (same scenes: Shapeword 1.3-2.4x faster at the same sample limit): lamp
    highlights in glass and mirrors, and `export_gltf` `aspect_ratio` so cameras frame the same in Blender;
    1.2.2: tinted glass colors light once per piece (the square root at each surface), as Blender does;
    1.2.3: light reaching a surface through glass (from lamps, glowing surfaces and sky pictures) is
    counted once, not twice
17. **Light, surface and checks**: area lights, bump from patterns (also as glTF normal maps), fog with
    lit beams, subsurface scattering, each compared with Blender 5.2 Cycles on the same scene (average
    pixel differences 2-5 of 255, Shapeword 2-6x faster); `check_scene` and warnings on capture, render
    and export for z-fighting, floating and hidden objects, lights and cameras inside objects, and
    glass without thickness *(done)*
18. **Second look**: warnings when a render or camera capture is mostly blown-out white or black; a
    tiles pattern with grout; `scatter_objects` `avoid_objects` takes a list of names; the viewer's
    ground shadow no longer doubles shadows on terrain, its reflections at grazing angles follow the
    same curve as renders, and its fog glows as brightly as in renders under a daylight sky *(done)*
19. **Ready-made things**: trees in four styles, rocks, eight kinds of furniture and a seamless studio
    backdrop, each in one call *(done)*
20. **Third look**: exposure and an AgX view transform (white products no longer burn out), 31 material
    presets, the ground plane no longer hides terrain below z = 0 from `raycast` and `place_on`, cameras
    and lights placed at a height above uneven ground, scatter warnings that name what covers or blocks
    spots, copies kept off edges and rims, armchair and crate *(done)*
21. **Faster rooms**: shadow rays only now and then for light that adds little, opaque surfaces and glass
    tested apart, the sky sampled from an alias table, adaptive sampling checked more often; the
    test-drive living room (two shaded lamps, a sunlit window) renders 1.6x faster at the same quality,
    other scenes 1.1-1.3x *(done)*
22. **Clean walls, clearer warnings**: the denoiser no longer leaves soft blotches on lamp-lit walls,
    an out-of-time render says how long it would need, `check_scene` finds objects buried under
    uneven ground and cameras blocked by something right in front of them (or standing among scattered
    trees), furniture takes material presets, a finer plaster, and `place_on` names what an object
    was inside *(done)*
23. **Test drive 6 fixes**: scattered copies kept off roads laid over hills, check_scene finds objects
    left hanging above what they belong on, place_on says what it left behind, and the emission advice
    keeps screens and signs in their color (0.5-1) *(done)*
24. **Watch the AI build**: a Start menu entry opens a window that follows a running AI session live
    (several sessions: the busy one, or Tab to pick), over a local pipe only your account can open, sending
    only what changed; Shapeword now starts without its own window by default, and has an icon *(done)*
25. **Test drive 7 fixes** (watching as a new user would): the window shows `set_time`, watching no
    longer slows the AI's commands on huge meshes (the update is encoded off the main thread), the grid
    no longer shows through floors at z = 0 in the window and in `capture_view`, a single `name` is
    accepted where a command takes `names`, overlapping scattered copies get advice that fits them, and
    every push is built and tested on GitHub Actions *(done)*
26. **Files for 3D printing and timing against Blender**: STL and OBJ export (millimeters, open parts
    named) and import, a benchmark suite that runs the same work in Blender, and the slow parts made
    fast: subdivision 12x, boolean with many tools 5x (also as modifiers), the scene check 4x and
    captures of big scenes 3x, arrays 2x, glTF, OBJ and STL export of big meshes 3-7x *(done)*
27. **Bevel anywhere and mesh repair**: bevel on curved surfaces (holes drilled into balls and through
    cans), `weld`, `decimate` and `remesh` modifiers timed against Blender's (decimate 3x faster),
    `export_mesh` `repair: true` that makes every part watertight, and auto-smooth normals 3x faster *(done)*
28. **Curves and paths**: `follow_path` sends objects and cameras along smooth curves facing the way
    they go, and `track_object` keeps a camera, light or anything else facing an object as both move,
    saved in scene files and baked into glTF *(done)*
29. **Physics drop**: `drop_objects` lets things fall and settle on each other and on everything else
    (convex hull bodies against exact scenery, Blender's defaults), 6x faster than Blender's rigid
    body bake, optionally recorded as keyframes *(done)*
30. **Face editing**: `edit_faces` picks faces by direction, box or point and insets, extrudes,
    scales or moves them, with grids of cells for windows and drawers, as fast as Blender's bmesh *(done)*
31. **A leaner curved bevel**: rounds on curved surfaces with half the triangles (54k for the 40
    holes, from 105k) and faster to make *(done)*
32. **Bones and posing**: `create_bones` (mirror, parts), `bind_skin` with automatic weights
    (visibility-limited, Blender-width blend), `pose_bones` (Euler from rest, two-bone and FABRIK reach,
    keyed), glTF skins that Blender plays back, binding 40x faster than Blender's bone heat *(done)*
33. **Rigged glTF in**: skins' joints as bones (no rest rotation of their own), the file's
    weights kept, one animation (by name) as keys sampled at 30 fps and every 2 degrees, then thinned; the
    Khronos sample characters within 0.01% of the spec's pose; 7x faster than Blender's importer *(done)*
34. **Animation clips**: `create_clip` and `play_clip` loop, sequence, speed up and blend
    named clips (NLA strips without the editor), every glTF animation imported as a clip and clips
    exported as named animations, and walks paced to their path from the ground speed measured on the
    mesh, so feet stay planted *(done)*
35. **Shape keys**: `create_shape_key` from deformers, another mesh or a pull around a
    point, `set_shape_key` weights set or keyed, played in clips, applied before the skin, kept in scene
    files and the viewer, and glTF morph targets in and out (sparse, CUBICSPLINE) matching the spec to
    0.000 mm *(done)*
36. **Animation rendering**: `render_image` motion blur (each sample at its own moment of the
    shutter: objects, bones, shape keys and the camera), H.264 `.mp4` video through Windows' own encoder,
    `skip_existing` to resume a stopped render, frames to the end of the animation by default, and
    `capture_view` previews of the frames as `.mp4` or `.gif` in a fraction of a second; 3x faster than
    Cycles to a finished video *(done)*
37. **Texture maps**: normal (MikkTSpace tangents on UVs), roughness, metallic, occlusion and emission
    maps on `set_material`, laid on like the image; glTF in (packed metal-rough pictures, texture
    transforms, texture coordinate sets) and out, scene files, the viewer and the path tracer, with
    tangents kept between renders; a five-map scene imports 2.4x and renders 2.7x faster than in Blender
    and Cycles *(done)*
38. **Alpha transparency**: cut-out (mask with a cutoff) and see-through (blend with an opacity)
    surfaces from image alpha and `opacity`, in the path tracer (a hit filter in the BVH, evenly
    spread blend choices, exact see-through shadows), the viewer (sharper-mip cut-outs, sorted blend)
    and scene files, with glTF `alphaMode` in and out; `scatter_objects` copies tilted to a surface no
    longer bunch at a ball's top and bottom; modifier results are kept when objects move (120 ms to
    2 ms for a subdivided ball); a bevel too fine for its object stops with a message instead of
    taking minutes; a tree of 4,000 leaf cards imports 37x faster than Blender and renders 1.8x
    faster than Cycles *(done)*
39. **Volumes**: `set_material` `volume_density`, `volume_anisotropy`, `volume_noise` and
    `volume_noise_size` fill a closed object with smoke, a cloud, glowing gas or (with transmission) a
    liquid in glass; fog gains `fog_height` (ground fog, exact) and `fog_anisotropy`. The path tracer
    finds every volume a ray crosses in one BVH pass, samples even media exactly and noisy ones by
    delta and ratio tracking, scatters with Henyey-Greenstein and samples lamps along each medium; the
    viewer draws volumes as soft see-through shapes; scene files and glTF (a stand-in plus extras)
    keep them. A malformed `create_shape_key` pull no longer crashes the server. A fog, smoke, gas and
    water scene renders 3.1x faster than Cycles at the same samples, and reaches the same noise 4.4-9.9x
    sooner *(done)*
40. **Cloth**: `simulate_cloth` drapes meshes as XPBD cloth (curvature bending, alternating stretch
    sweeps, tethers) over the scene's triangles, sharp edges and corners included, with self
    collision, pinned sides, wind, five fabrics and recording as shape keys; a cotton tablecloth
    drapes 4.4x faster than Blender's cloth *(done)*
41. **Fixes found against Blender**: keys made from a direction turn the short way; scattered copies
    keep apart, rest on their lowest point and sink on slopes; round friction cones; glTF files that
    require extensions Shapeword reads, and quantized meshes, load; looping clips keep their pace
    across the seam *(done)*
42. **Rendering**: Owen-scrambled Sobol sampling, energy compensation for rough metals and glass, a
    settable clamp with path regularization, `render_image` bounces, and a shadow terminator fix: 23%
    less noise at the same samples, the same noise 1.27x sooner *(done)*
43. **Modeling**: semi-sharp subdivision creases and a simple mode, UVs through subdivision and
    booleans, bevel profiles and corner patches, mirror merge and bisect, radial arrays and array
    merge, material `smooth_angle`, even-thickness solidify, displace axis and midlevel *(done)*
44. **Physics and layout**: `drop_objects` collides as a hull per part and piece, with per-object
    friction, bounce, density, velocity and spin; tree boughs and cut rocks; scattering from several
    sources; `check_scene` finds intersecting objects and ones that would tip over; `place_on` fits
    a plane under the feet *(done)*
45. **Preview and files**: glTF import keeps the hierarchy and groups and brings in lights, cameras,
    the sun, vertex colors, tinted glass and wrap modes; OBJ maps in and out; the viewer gains
    wireframe and x-ray shading, lamp shadows, a sharper sun shadow near the view and ambient
    occlusion *(done)*
46. **Rigging**: dual quaternion skinning (`preserve_volume`), weight smoothing, live IK (`set_ik`)
    with poles and bends that turn with the body, the `ease_in_out`, `back`, `bounce` and `elastic`
    easings, and paths that bank into turns or carry their up through loops *(done)*
47. **Rolling**: balls are true spheres to the physics and roll on; rolling resistance (`rolling`)
    brings rolled and spun things to rest; booleans give the same result every time (Manifold 3.5.5,
    with sliver caps flipped before bevelling); faster bevels, skinning and glTF export *(done)*
48. **Grass, fur and hair**: `grow_hair` grows folded grass blades, fur or combed hair out of any
    surface, spread by area, with droop, curl, clumps, a slope limit and root-to-tip colors *(done)*
49. **UV unwrapping**: `uv_project` `unwrap` cuts a surface into few large pieces (at sharp edges,
    then where it would stretch, and along `seams` paths) and flattens each with least-squares
    conformal maps, solved by a sparse Cholesky factorization *(done)*
50. **FBX import**: `import_gltf` reads binary FBX 7.0-7.7 with its axes and units, pre- and
    post-rotations and pivots, concave polygons, materials and pictures, skins, shape keys and
    animation stacks; all but two of 8,801 KayKit files import *(done)*
51. **Animation files**: `import_gltf` `rig` loads a file's animations (glTF or FBX) onto a character
    in the scene, bones matched by name and keys moved onto its own rest pose; all 538 loads of the
    KayKit animation packs match every bone *(done)*
52. **Faster unwrapping**: large patches solved by a multifrontal Cholesky factorization (dense
    fronts, a packed SSE2 kernel, branches and top fronts on all cores) and pieces flattened side by
    side: a 260,000-triangle ball unwraps four to five times faster *(done)*
53. **Animation retargeting**: animations made for another humanoid skeleton (Mixamo, Unity, KayKit)
    load onto a character's rig: bones paired by `bone_map`, then by body part read from their names,
    then by name, with facing, scale and rest pose corrected per bone and the hips' travel scaled
    *(done)*
54. **Second comparison with Blender**: rough glass keeps its energy, area lights sampled by solid
    angle as in Cycles, Blender's smooth key curves, seamless deformer shading, unlit,
    specular-glossiness and instanced glTF, faster OBJ import; the viewer moves closer to EEVEE
    (horizon-based ambient occlusion, cleaner sun shadows, exact sRGB, dither) *(done)*
55. **Rounded text and limit surface**: 3D text and extrusions bevelled before they are extruded,
    patterns without seams on curves, subdivision on Blender's limit surface (within 0.2%), bones
    turning along the shortest arc, `place_along_path`, meshopt-compressed glTF *(done)*
56. **Moving colliders**: cloth and `drop_objects` are pushed and carried by animated objects (keys,
    paths, clips, bones); `pin_to` holds a cape on a walking character; a keyed paddle sweeps crates
    along and a turntable turns one 89 of 90 degrees *(done)*
57. **Draco and a second UV set**: Draco-compressed glTF (`KHR_draco_mesh_compression`) within its
    quantization of the plain files; maps on a second set of texture coordinates (`TEXCOORD_1`,
    FBX's second UV layer) laid on by it, kept by modifiers and exported; `uv_project` `uv_set` 2
    *(done)*
58. **Test drive 8 fixes**: an imported character moves as one (its skeleton rides on the mesh it
    bends, or on a group named after the file), so `set_transform`, `follow_path`, `set_keyframe` and
    `place_on` take it along with the skin bending as before; exporter-named clips (mixamo.com,
    Take 001) named after the file; `import_gltf` reports size and bounds and warns below the ground;
    `check_scene` treats a character's parts as one; cloth starts where it is at `start` and comes off
    a moving parent *(done)*
59. **Blender's importer tests**: Blender's own FBX, OBJ and STL test files compared with Blender
    (`bench/blender_io.py`) and the FBX format's rules (`bench/fbx_spec.py`); FBX lights and cameras,
    animated shape key weights, FBX 2019's time base, overlong takes left out, warnings for scale glTF
    cannot hold; OBJ read as forgivingly as Blender, faces with holes; 114 of 135 files right, 10 of
    them where Blender is not *(done)*
60. **PLY**: `import_mesh` reads PLY files (ASCII and binary, either byte order, faces before
    vertices, triangle strips, any number types), Z up in meters as Blender reads them, with vertex or
    face colors as a palette picture, texture coordinates and their TextureFile picture, and the
    file's normals; 26 of Blender's 31 PLY test files as in Blender, the other five refused (edges or
    points only, or no z) *(done)*
61. **Skeletons without a mesh**: FBX rigs exported on their own and animation files' bones come in
    as bones with their animations, as in Blender (the result names `rig` for putting them on a
    character), and so does a glTF skin no mesh uses; Blender's four skeleton-only test files match
    it bone for bone, every head within 0.01% of the skeleton's size *(done)*
62. **Node materials**: a material as a small graph the AI writes as JSON (noise, voronoi, waves,
    gradients, checker and the seven patterns, color ramps, mixing in ten blend modes, math, map
    range, separate and combine, hue/saturation/value and mapping, read in box, object, world or UV
    coordinates) feeding base color, roughness, metallic, bump, emission and transparency; compiled
    once into a short program that the path tracer and the viewer's shader both run; kept in scene
    files and checked as untrusted input; baked to textures for glTF export (a repeating tile when the
    graph tiles, the object's unwrapped layout otherwise); `get_material` opens any of the 31 presets
    as a graph, and nine of them given back as graphs render as the preset does *(done)*
63. **GPU rendering**: `render_image` with `device: "gpu"` renders on the graphics card through
    Vulkan compute (loaded at run time, so any card with a Vulkan driver works, built-in graphics
    included, and machines without one render on the processor), running the CPU path tracer's own
    light paths over the scene the CPU prepares; the same picture as the CPU within the grain (8x8
    blocks 0.03-0.21 levels apart on average), checked in CI on Mesa's software Vulkan (lavapipe).
    It takes plain materials, glass, the patterns with their relief, node materials (every node and
    mode checked against the CPU), pictures and texture maps, see-through and cut-out surfaces, subsurface
    scattering, fog, volumes, every light, the skies, depth of field and motion blur (a ray index for
    each moment of the shutter, joined to the one for what stands still). Hardware ray tracing (ray queries on RT cards) comes later,
    tested on a card that has it *(done)*
64. **Sculpting for an AI**: `sculpt` shapes a surface with strokes described in words rather than
    drawn with a brush: raise, carve, inflate, smooth, flatten, pinch, crease, fold, wrinkles and
    roughen, around a point, along a path or over faces a picker selects, with falloff and strength;
    the surface is cut finer where strokes reach (edges halved along the surface's curve, without
    cracks), so creatures, rocks and cloth folds can be sculpted from a primitive *(done)*
66. **Fewer turns, a shorter tool list**: `run_tools` runs many tool calls in one call and one undo step;
    the create tools take every `set_material` setting as one `material` object instead of listing
    each, and arguments that many tools share are explained once *(done)*
67. **Recipes**: objects remember the tool call that made them, face edits included, also in scene files;
    `set_recipe` changes its arguments and rebuilds the object in place *(done)*
68. **Relations**: objects stay on, inside, against, beside, between or facing others when those move, turn or
    change size; `set_relations` says so without coordinates, and `place_on`, `align_objects` and
    `distribute_objects` keep what they did *(done)*
69. **The scene as a document**: `apply_scene` builds or changes any part of a scene from one description and
    `get_scene_document` reads it back; agents working on different objects no longer refuse each other's
    changes; `save_scene` can write a folder for version control *(done)*
70. **Scattered copies stay on their ground**: copies placed by `scatter_objects` are rooted on the surface and
    follow it when it is reshaped, moved or resized, also around a ball or crown; 5,000 stones in about 0.1 s
    *(done)*
71. **What was left of the scene document**: cameras that keep objects framed, piles that settle again, scatters as one
    entry that can be scattered again, clips as text, scene folders that refer by name, relations in the scene check, and
    a short tool list with `tool_help` for the rest *(done)*
72. **Trees stand on their trunks, problems are told once**: scattered copies sink into a slope by what touches it, not by
    the width of their crown; pictures name a problem of the scene check the first time only *(done)*
73. **Rejected descriptions are kept**: `apply_scene` keeps one it could not apply, so only the correction is sent, and
    names every wrong field or material at once; `drop_objects` beside something animated ends when that has ended and
    everything is at rest, and poses only what moves *(done)*
74. **3MF and print checks**: `export_mesh` writes 3MF (each object a named, colored part, vertices
    shared, millimeters) and `import_mesh` reads it (units, components and build transforms, parts in
    their own model files as Bambu Studio and OrcaSlicer write them, base materials and color groups),
    on a zip reader and writer of Shapeword's own; `check_print` reports size, volume and filament and
    warns about holes, the build volume, thin walls, overhangs (with the side down that needs least),
    a speck of bed contact and parts in mid-air. 3MF is what Claude's 3D Builds imports and exports,
    so designs go both ways *(done)*
75. **Pointing and playing**: a click in the window shows the AI what is meant (`get_pointed`), plays what `set_on_click`
    gave a part, and E takes a model apart, also as an animation with `explode_objects`; long work can be cancelled and
    says how far it is; `create_loft` and `create_terrain`; Open Image Denoise where the user has it; MP4 on Linux and
    macOS with ffmpeg; `bench/drives/judge.py` compares two versions' scenes blind *(done)*
76. **Render queue**: `queue_render` keeps a copy of the scene and renders it while nobody uses the computer, pausing
    when somebody is back and going on from the same sample; `render_queue` and a list in the window's corner say how
    far it is *(done)*
77. **A better first scene**: `wood` and the oak, walnut and pine presets are solid wood whose grain follows each part,
    and boards only on floors and walls (`planks` asks for them); plaster and snow without a repeat to see; presets keep
    their character in another color; in `apply_scene` a tube's `location` moves its points, with a parent and without, so
    stems and handles land where they were drawn; the scene check leaves fitted parts alone (a mirror in its frame), sees
    a stem go through the side of its vase, and tells what shows first *(done)*
78. **Greener outside**: bushes with leaves, `grass` as a lawn of soft patches and fine blades, a scene check that sees
    past leaves, and word to the AI that a window pane lets the sun in *(done)*
79. **From a print file to pictures**: `present_model` stages a 3MF or STL in a studio, on a desk, on a shelf or
    on a wall, with cameras for a main picture, a close-up, a turntable and an exploded view; printed finishes
    (`pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg`) with 0.2 mm layers; `import_mesh` `update` puts a new version of a
    design in place of the old one and keeps its look, lights, cameras and animation; the browser demo makes a
    product picture of a 3MF or STL dropped on it, on all processor cores; filament colors and colors painted in
    Bambu Studio, OrcaSlicer and PrusaSlicer are read *(done)*
80. **Clean final pictures and real branches**: a new noise filter that keeps edges and leaves no blotches, lamps in shades
    without specks; trees with branches, twigs and leaves, bushes, and `houseplant` in a pot; the window draws only what can be
    seen *(done)*
81. **Light and a second look**: `set_environment` `look` lights a room in one setting (`interior`, `evening`), with a dusk sky,
    bloom and measured exposure; before the final picture the AI gets what can be measured in it, and answers with what it
    corrected *(done)*
82. **Parts, repeats and formulas**: `apply_scene` takes named values, entries that repeat, formulas in any value, and parts
    with parameters that are made once and used many times; the scene keeps these rules, so one number changes a whole street
    and only what differs is touched *(done)*
83. **Clean pictures from few samples, product light, grass on whole landscapes**: the noise filter is a small neural network with
    the weights Intel publishes, part of the program; `set_environment` `look` `product` lights a thing on a backdrop as in a
    photo studio, and `evening` sets the sun off against cooler walls; `grow_hair` grows grass where the camera sees it *(done)*
84. **Looks that are found and used**: the product light can come from the left or the right (`light_from`) and lights the front
    too; the second look says when a product or a room is lit by hand although a look would do it; the final picture warns
    when its main thing is cut off *(done)*
85. **Furniture worth looking at**: chairs, tables, sofas and armchairs in three styles, lounge chairs, kitchen counters, curtains,
    cushions, pictures and books, bookcases filled with books and ornaments; every piece exactly as large as asked *(done)*
86. **Rooms composed like a photograph**: the evening and day looks find a way for the sun past what stands outside, and a room
    is told what makes it look like a stage set: a sun aimed at the floor, no ceiling, a wall missing in view, an empty
    foreground, a cropped window, a chair apart, ground that ends *(done)*
87. **Product light, second fitting**: closer, narrower strips that upright sides mirror over more than half their height, white ground
    that stays white without burning out, colors no more saturated than given, a clearer main side. The light from one side was then fitted by trying well over a
    hundred variants on dark, colorful, white and metal things and ranking the pictures blind, and then once more for a backdrop that is even from top to bottom *(done)*
88. **A wood to look into**: tall pines with bare trunks and needles that stay small, rocks with broken faces that lie half in the
    ground, scattered copies that keep out of the camera's way and can be placed where it sees them (`in_view`), and a line in the
    second look when hardly any of a group can be seen. It also names single things that hardly show, and leaves small ones in
    plain view alone *(done)*
89. **Glaze under lamps**: a very glossy surface that is no metal keeps its own color under soft lights and round lamps, where it lost about
    half of it before, and mirrors a soft light at full strength, on the processor and on the graphics card *(done)*
90. **Lamps that shine in the evening**: table and floor lamps have a warm glowing shade and light the wall and table beside them, the
    evening sun is calmer so that it no longer colors the whole room, and the tiles of a counter are truly glazed *(done)*
91. **Bodies from joints, and choosing by eye**: `create_body` makes any animal, person, creature or robot from the joints of a stick
    figure as one closed skin with colors, fur, eyes, wings and bones; `try_values` shows up to nine numbered versions of a scene in
    one picture. Patches of a texture no longer cover themselves when a model folds over itself, as legs do in front of a belly *(done)*
