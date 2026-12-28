# Shapeword tool reference

The MCP tools of Shapeword 1.37.0, generated with `shapeword --tool-docs`: do not edit by hand.
An AI client sees the same text in the tools' descriptions and argument schemas.

- [check_scene](#check_scene)
- [get_scene](#get_scene)
- [create_primitive](#create_primitive)
- [set_transform](#set_transform)
- [set_material](#set_material)
- [get_material](#get_material)
- [rename_object](#rename_object)
- [duplicate_object](#duplicate_object)
- [set_collection](#set_collection)
- [set_parent](#set_parent)
- [delete_objects](#delete_objects)
- [clear_scene](#clear_scene)
- [create_extrusion](#create_extrusion)
- [create_lathe](#create_lathe)
- [create_tube](#create_tube)
- [create_loft](#create_loft)
- [create_terrain](#create_terrain)
- [create_text](#create_text)
- [list_fonts](#list_fonts)
- [boolean](#boolean)
- [array_object](#array_object)
- [mirror_object](#mirror_object)
- [import_gltf](#import_gltf)
- [export_gltf](#export_gltf)
- [export_mesh](#export_mesh)
- [check_print](#check_print)
- [import_mesh](#import_mesh)
- [edit_faces](#edit_faces)
- [sculpt](#sculpt)
- [create_tree](#create_tree)
- [create_rock](#create_rock)
- [create_furniture](#create_furniture)
- [create_backdrop](#create_backdrop)
- [grow_hair](#grow_hair)
- [create_body](#create_body)
- [try_values](#try_values)
- [add_modifier](#add_modifier)
- [set_modifier](#set_modifier)
- [remove_modifier](#remove_modifier)
- [move_modifier](#move_modifier)
- [apply_modifiers](#apply_modifiers)
- [set_visibility](#set_visibility)
- [create_light](#create_light)
- [set_light](#set_light)
- [create_camera](#create_camera)
- [set_camera](#set_camera)
- [set_environment](#set_environment)
- [set_keyframe](#set_keyframe)
- [delete_keyframes](#delete_keyframes)
- [follow_path](#follow_path)
- [track_object](#track_object)
- [set_time](#set_time)
- [save_scene](#save_scene)
- [open_scene](#open_scene)
- [render_image](#render_image)
- [drop_objects](#drop_objects)
- [place_on](#place_on)
- [align_objects](#align_objects)
- [distribute_objects](#distribute_objects)
- [scatter_objects](#scatter_objects)
- [place_along_path](#place_along_path)
- [raycast](#raycast)
- [measure](#measure)
- [create_bones](#create_bones)
- [bind_skin](#bind_skin)
- [pose_bones](#pose_bones)
- [set_ik](#set_ik)
- [create_clip](#create_clip)
- [play_clip](#play_clip)
- [set_on_click](#set_on_click)
- [explode_objects](#explode_objects)
- [create_shape_key](#create_shape_key)
- [set_shape_key](#set_shape_key)
- [simulate_cloth](#simulate_cloth)
- [set_recipe](#set_recipe)
- [set_relations](#set_relations)
- [apply_scene](#apply_scene)
- [get_scene_document](#get_scene_document)
- [present_model](#present_model)
- [tool_help](#tool_help)
- [undo](#undo)
- [redo](#redo)
- [run_tools](#run_tools)
- [capture_view](#capture_view)
- [get_pointed](#get_pointed)
- [queue_render](#queue_render)
- [render_queue](#render_queue)

## check_scene

Look for mistakes that are hard to see: faces of two objects in the same plane (they flicker, 'z-fighting', in viewers and in Blender), objects floating a little above what they should stand on, objects hidden completely inside others or partly buried under terrain, lights and cameras inside objects (a lamp inside an opaque shade or bulb gives no light), glass without thickness, two objects that run deep into each other ('intersecting'), something standing on legs or a base that would tip over ('tips_over'), a stem, straw or spoon that goes through the side of what it stands in ('pierces'), and an active camera whose view is mostly filled by one object right in front of it. Each issue names the objects and how to fix it. apply_scene (with its picture), capture_view, render_image and export_gltf report these as warnings too, each the first time only; call this after building a scene, or to see the full list.

Read-only: it does not change the scene.

No arguments.

## get_scene

List every object in the scene with its name, kind, location, rotation, scale, material and world-space dimensions, plus the bounds of the whole scene. Call this first to see what exists, and whenever you need exact positions or sizes. In large scenes list only what you need: 'collection', 'names' or 'parent' (an object's children) filter the list, and 'summary' gives just counts by collection, kind and group. Without a filter at most 150 objects are listed.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | List only the objects in this collection. |
| `names` | string[] |  | List only these objects, each with the recipe that made it and its relations (see set_recipe, set_relations). |
| `parent` | string |  | List only this object's children. |
| `summary` | boolean |  | Counts only, no object details. Default false. |

## create_primitive

Add a primitive shape to the scene. Shapes are centered on their location and use Blender's default sizes: cube and plane size 2 (so a default cube spans -1..1), sphere radius 1, cylinder and cone radius 1 and depth 2 along Z, torus major radius 1 and minor radius 0.25 lying in the XY plane. A box has separate X, Y and Z dimensions and can have rounded edges (bevel), which looks far more realistic for furniture, devices and buildings than a sharp cube. To rest it on the ground or on an object use set_relations 'on' or place_on; do not work out z. Pass only the size arguments that belong to the chosen shape. Returns the created object; its name may get a suffix such as .001 if the name is taken.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bevel` | number |  | box: radius of the rounded edges in meters, at most half the smallest dimension. Default 0 (sharp). |
| `bevel_segments` | integer |  | box: smoothness of the rounding, 1 gives a chamfer. Default 4. |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `depth` | number |  | cylinder, cone: height along Z in meters. Default 2. |
| `dimensions` | number[3] |  | box: [x, y, z] size in meters. Default [2, 2, 2]. |
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `major_radius` | number |  | torus: distance from center to tube center. Default 1. |
| `major_segments` | integer |  | torus: divisions around the ring. Default 48. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `minor_radius` | number |  | torus: tube radius. Default 0.25. |
| `minor_segments` | integer |  | torus: divisions around the tube. Default 12. |
| `name` | string |  | Object name. Defaults to the shape name, e.g. "Cube". |
| `radius` | number |  | uv_sphere, cylinder, cone: radius in meters. Default 1. |
| `rings` | integer |  | uv_sphere: divisions from pole to pole. Default 16. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `segments` | integer |  | uv_sphere, cylinder, cone: divisions around Z. Default 32. |
| `shape` | `box`, `cube`, `plane`, `uv_sphere`, `cylinder`, `cone`, `torus` | yes |  |
| `size` | number |  | cube, plane: edge length in meters. Default 2. |

## set_transform

Set an object's location, rotation and/or scale. Values are absolute, not relative; arguments you leave out keep their current value. Aim lights and cameras with 'look_at'.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string | yes | Name of the object to change. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |

## set_material

Set the surface of one or more objects: base color, roughness, metallic, a pattern (wood, marble, bricks, tiles, checker, stripes, noise), a glow (emission) and/or glass (transmission, ior). Arguments you leave out keep their current value. Typical values: polished metal roughness 0.2 metallic 1; brushed metal 0.4 / 1; glossy plastic or paint 0.25 / 0; wood 0.6 / 0; rubber or fabric 0.9 / 0; clear glass transmission 1 roughness 0.02 ior 1.5; water transmission 1 ior 1.33; a light panel emission '#FFF4E0' emission_strength 10. volume_density turns an object into smoke, a cloud, mist or fire (a ball with volume_noise 1 is a cloud), or with transmission into glass filled with a tinted liquid.

| Argument | Type | Required | Description |
|---|---|---|---|
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Default 0 (flat). |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  |  |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `names` | string[] | yes | Names of the objects to change. |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `planks`, `marble`, `noise`, `grass` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is solid wood with its grain along each part of the object (up a table's legs, along its top), and shows as planks on anything as broad as a floor or a wall; planks are floorboards along the object's longer horizontal side (4 across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors; grass is a lawn seen from standing height, soft patches and fine blades (3 m pattern_scale; for real blades close to the camera use grow_hair). Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.6 for wood, giving 15 cm floorboards; 0.25 for bricks). Default 0.5. |
| `roughness` | number (0 to 1) |  | 0 = mirror-smooth, 1 = fully matte. Default 0.5. |
| `roughness_map` | string |  | PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. "none" removes it. |
| `second_uv` | `image`, `normal`, `roughness`, `metallic`, `occlusion`, `emission`[] |  | The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves. |
| `smooth_angle` | number (0 to 180) |  | Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading. |
| `subsurface` | number (0 to 1) |  | Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image. |
| `subsurface_radius` | number |  | With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05. |
| `transmission` | number (0 to 1) |  | Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between. |
| `volume_anisotropy` | number (-0.95 to 0.95) |  | With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back. |
| `volume_density` | number (0 to 1000) |  | Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape. |
| `volume_noise` | number (0 to 1) |  | With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up. |
| `volume_noise_size` | number |  | With volume_noise: the size of a puff in meters. Default 1. |

## get_material

Open a material as a node graph to change and give back with set_material 'graph': an object's (name) or a preset's (material: brick, oak, marble, ...). A graph is {"coordinates": box|object|world|uv, "scale": meters per repeat (box), "nodes": {name: {"type": ..., inputs}}, "output": {...}}. box (default) lays the graph on each side of the object as patterns are, tiling every 'scale' meters (noise, voronoi and patterns tile with it); object and world are positions in meters (object moves with it); uv the mesh's own texture coordinates. A node input is a number, a color ("#rrggbb" or linear [r, g, b]) or another node's name, "node" for its first output or "node.output"; a vector input left out reads the coordinates. Outputs: base_color, roughness, metallic, bump (a height 0..1: 1 top, 0 grooves) with bump_depth in meters, emission (times emission_strength), alpha (with alpha_mode mask or blend); as plain numbers also transmission, ior, subsurface, subsurface_radius. Example, weathered stone: {"coordinates": "object", "nodes": {"n": {"type": "noise", "scale": 3, "detail": 5}, "c": {"type": "color_ramp", "fac": "n", "stops": [[0.35, "#4a4640"], [0.65, "#a09a90"]]}}, "output": {"base_color": "c", "roughness": 0.8, "bump": "n", "bump_depth": 0.004}}. Nodes:
- coordinates: the point being shaded: the graph's own coordinates, the object's frame and the world's in meters, the world normal, the mesh's uv. Outputs: coordinates, object, world, normal, uv.
- value: a number. Inputs: value. Outputs: value.
- color: a color. Inputs: color. Outputs: color.
- noise: fractal Perlin noise 0..1 (fac) and three of it as a color; scale = features per unit, detail = octaves (0..15), roughness = each octave's strength. Inputs: vector, scale, detail, roughness, distortion. seed: a whole number. Outputs: fac, color.
- voronoi: cells: distance to the nearest cell's point (or the second nearest, or to the edge between them) and a random color per cell. Inputs: vector, scale, randomness. feature: f1|f2|edge. seed: a whole number. Outputs: distance, color.
- wave: bands or rings, `scale` per unit, wavered by noise (distortion). Inputs: vector, scale, distortion, detail. kind: bands|rings. axis: x|y|z|diagonal. profile: sine|saw|triangle. Outputs: fac.
- gradient: 0..1 along an axis: linear, quadratic, easing, diagonal, spherical (1 at the origin to 0 at 1 m) or radial (around the axis). Inputs: vector. kind: linear|quadratic|easing|diagonal|spherical|radial. axis: x|y|z. Outputs: fac.
- checker: a 3D checkerboard, `scale` squares per unit. Inputs: vector, scale, color1, color2. Outputs: color, fac.
- pattern: the material patterns, one repeat per unit (x, y of the vector): color1 the main color, color2 the mortar, grout, grain or veins; height 1 on top, 0 in the grooves. Inputs: vector, scale, color1, color2. pattern: bricks|tiles|wood|marble|noise|checker|stripes|timber|grass. Outputs: color, height.
- color_ramp: maps 0..1 to colors: stops [[position, color], ...] (2 to 32). Inputs: fac. interpolation: linear|constant|ease. Outputs: color.
- mix: blends b over a by fac; works for numbers too. Inputs: fac, a, b. blend: mix|multiply|add|subtract|screen|overlay|darken|lighten|difference|divide. clamp: true to clamp 0..1. Outputs: result.
- math: math on numbers or per part of vectors and colors (smoothstep: of a between edges b and c). Inputs: a, b, c. operation: add|subtract|multiply|divide|multiply_add|power|logarithm|sqrt|absolute|minimum|maximum|less_than|greater_than|sign|round|floor|ceil|fraction|modulo|snap|sine|cosine|smoothstep|dot|cross|length|distance|normalize. clamp: true to clamp 0..1. Outputs: value.
- map_range: remaps value from [from_min, from_max] to [to_min, to_max]. Inputs: value, from_min, from_max, to_min, to_max, steps. kind: linear|stepped|smoothstep|smootherstep. clamp: true to clamp 0..1. Outputs: result.
- separate: splits a vector or color into numbers (x, y, z are also r, g, b). Inputs: vector. Outputs: x, y, z.
- combine: three numbers into a vector or color (r, g, b are also accepted as x, y, z). Inputs: x, y, z. Outputs: vector.
- hsv: shifts hue (0.5 keeps it), scales saturation and value. Inputs: color, hue, saturation, value, fac. Outputs: color.
- invert: 1 - color. Inputs: color, fac. Outputs: color.
- mapping: scales, then turns (degrees, XYZ) and moves coordinates. Inputs: vector, location, rotation, scale. Outputs: vector.


Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `material` | string |  | A preset to open instead (the names set_material's 'material' takes). |
| `name` | string |  | An object whose material to open. |

## rename_object

Give an object a new name. Fails if another object already uses that name.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | Current name. |
| `new_name` | string | yes | New name. |

## duplicate_object

Copy an object, including its shape, transform and color. Optionally place the copy with location, rotation or scale (absolute values). Use it for repeated parts such as table legs.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `name` | string | yes | Name of the object to copy. |
| `new_name` | string |  | Name for the copy. Defaults to the original name plus a suffix like .001. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |

## set_collection

Put objects into a named collection to organize the scene ("Furniture", "Trees", "Walls"), or take them out with an empty name. An object is in at most one collection. Collections are separate from parenting: they do not move anything. Other commands take 'collection' to act on all of its objects: set_visibility, delete_objects, export_gltf and get_scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string | yes | The collection's name; empty to take them out of any. |
| `expected_revision` | integer (at least 0) |  |  |
| `names` | string[] | yes | Objects to move into the collection. |
| `with_children` | boolean |  | Also put their children (and theirs) in it. Default true. |

## set_parent

Attach objects to a parent so they move, turn, scale and animate with it: a shade on its lamp, wheels on a car, a camera on a moving rig, everything on a table. By default the children stay where they are. Afterwards a child's location, rotation and scale are relative to its parent (get_scene also shows its world_location); a child at location [0, 0, 1] sits 1 m above its parent's origin, along the parent's own up axis. 'parent' null detaches them, keeping their place. Deleting a parent keeps its children where they are.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `keep_transform` | boolean |  | true (default): keep the children's place in the world. false: keep their location, rotation and scale values, now taken relative to the parent. |
| `names` | string[] | yes | The objects to attach (or detach). |
| `parent` | string or null | yes | The new parent's name, or null for none. |

## delete_objects

Delete objects by name, or a whole collection. Nothing is deleted if any name is wrong.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  |  |
| `names` | string[] |  | Objects by name. |

## clear_scene

Delete every object to start over. Can be undone.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |

## create_extrusion

Create a solid by extruding a flat outline straight up along Z, like a cookie cutter: use it for custom profiles such as L-shaped walls, letters, gears, brackets or floor plans. The outline is a list of [x, y] points in meters forming a simple polygon (it must not cross itself; either winding works; do not repeat the first point at the end). The solid is centered on z = 0 in its own space, so rest it with set_relations 'on' or place_on. Sharp corners stay crisp. 'holes' cuts outlines through it: a washer, a picture frame, a gear's bore, a wall with window openings.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bevel` | number |  | Rounds the top and bottom edges by this many meters, like Blender's bevel depth (the sides keep the outline; at most half the height; less is used where the outline is too thin). Default 0 (sharp). |
| `bevel_segments` | integer |  | Steps of that rounding, 1 (a chamfer) to 16. Default 4. |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `expected_revision` | integer (at least 0) |  |  |
| `height` | number | yes | Extrusion height along Z in meters. |
| `holes` | number[2][][] |  | Outlines cut all the way through, each a list of [x, y] points inside the outline. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `name` | string |  | Object name. |
| `points` | number[2][] | yes | Outline as [[x, y], ...] in meters. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |

## create_lathe

Create a round solid by spinning a profile 360 degrees around the Z axis, like a potter's wheel: use it for vases, bottles, bowls, cups, lamp shades, chess pieces, columns and wheels. The profile is a list of [radius, z] points in meters, ordered from bottom to top. Start and end on the axis (radius 0) for a closed solid; to give a cup a wall thickness, go up the outside and back down the inside. The Z values are used as given (not centered). smooth: true makes the profile a curve through its points (a vase's belly and neck from a few points) instead of straight runs.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `name` | string |  | Object name. |
| `profile` | number[2][] | yes | Profile as [[radius, z], ...] in meters, radius >= 0. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `segments` | integer |  | Divisions around Z. Default 48. |
| `smooth` | boolean |  | A curve through the profile points instead of straight runs between them. Default false. |

## create_tube

Create a tube that follows a path through 3D points: pipes, cables, wires, mug and drawer handles, chair frames, railings, bent rods, rings (closed: true). The path is a smooth curve through the points unless smooth is false, which gives straight runs with mitred corners. Leave location out and the points are world positions; give one and the path is moved by it. The tube's origin (its reported location, and the point it turns and scales around) is the middle of the tube. Give 'profile' to sweep a custom cross-section (e.g. a flat bar) instead of a round one. Give 'radii', one per point, for a tube that thickens or thins along its path (horns, tusks, tree branches, tapered handles, tentacles). Keep the bend radius larger than the tube radius or the surface folds into itself.

| Argument | Type | Required | Description |
|---|---|---|---|
| `closed` | boolean |  | Join the end back to the start (a ring). Default false. |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `name` | string |  | Object name. |
| `points` | number[3][] | yes | Path as [[x, y, z], ...] in meters. |
| `profile` | number[2][] |  | Custom cross-section as [[x, y], ...] in meters around the path: x sideways, y up. |
| `radii` | number[] |  | Instead of 'radius': a radius in meters at each point (as many as the points), eased smoothly between them. With 'profile': the profile's size at each point (1 as drawn). |
| `radius` | number |  | Round tube radius in meters. Default 0.05. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `sides` | integer |  | Divisions around a round tube. Default 16. |
| `smooth` | boolean |  | Curve through the points. Default true. |

## create_loft

Create a smooth body through cross-sections: car bodies, boat hulls, fuselages, bottles with a square foot and a round neck, shoes, vases, handles, limbs. Give 'sections' from one end to the other, each with its place 'at' and either a 'size' [width, height] with 'round' (1 an ellipse, 0.3 a box with soft corners, 0 a rectangle), or its own outline in 'points'. The surface curves through all of them. Each stands across the line through their places: along a level line x of a section points right, seen from the first toward the last, and y up; along an upright one they are the world's x and y. A size of [0, 0] ends in a point. Six to ten sections shape a car: change size, height of 'at' and round from one to the next. Leave location out and 'at' are world positions.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `ends` | `flat`, `round`, `open` |  | How the first and last section are closed. Default flat. |
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `name` | string |  | Object name. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `sections` | object[] | yes | The cross-sections in order. |
| `sides` | integer (8 to 512) |  | Divisions around. Default 48. |
| `smooth` | boolean |  | Curve through the sections (default) or run straight from one to the next. |

## create_terrain

Create natural ground: hills, mountains, dunes, a canyon or an island, worn by running water (erosion), with valleys, ridges and washed-out feet. 'peaks' put hills (or hollows, with a negative height) where they are wanted, and 'flats' level the ground for a house, a clearing or a lake. Another seed gives other ground. Its lowest place is at the location's height, except with a flat's own height, which is kept. Then scatter_objects plants trees over it (max_slope keeps them off the cliffs), and place_on sets things on it. For rock on steep and grass on level ground give it a node material that mixes by the normal's z.

| Argument | Type | Required | Description |
|---|---|---|---|
| `base` | number (at least 0) |  | Make it a closed block this many meters thick below the lowest place, for 3D printing or a diorama. Default 0: a surface. |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `detail` | integer (8 to 1000) |  | Cells along the longer side. Default 200 (80,000 triangles). |
| `erosion` | number (0 to 1) |  | 0 as formed, 0.5 (default), 1 deeply worn. |
| `expected_revision` | integer (at least 0) |  |  |
| `feature` | number |  | Meters from one hill or ridge to the next, about. Default a third of the size. |
| `flats` | object[] |  | [{at: [x, y], radius, height}]: level ground there; without a height at that of the ground around. |
| `height` | number (at least 0) |  | Meters from the lowest place to the highest, about. Default a fifth of the size. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `name` | string |  | Object name. |
| `peaks` | object[] |  | [{at: [x, y], radius, height}] from the terrain's middle, added to the ground. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `seed` | integer (at least 0) |  | Default 1. |
| `size` | any |  | Meters: [x, y], or one number for a square. Default 100. |
| `style` | `hills`, `mountains`, `dunes`, `canyon`, `island` |  | Default hills. |

## create_text

Create solid 3D text in an installed font: signs, labels, logos, house numbers, engraved or raised lettering (combine with a boolean). The text lies flat in the XY plane reading along +X, extruded upward by 'depth', like Blender's text. To stand it up facing the front view, use rotation [90, 0, 0]; its baseline then runs along X at the location's height. Use list_fonts to see which fonts are installed.

| Argument | Type | Required | Description |
|---|---|---|---|
| `align` | `left`, `center`, `right` |  | Where x = 0 is on each line. Default center. |
| `bevel` | number |  | Rounds the letters' front and back edges by this many meters, like Blender's bevel depth (the sides keep the outline; at most half the depth; less is used where strokes are too thin; about 0.02 times the size looks like cast or moulded letters). Default 0 (sharp). |
| `bevel_segments` | integer |  | Steps of that rounding, 1 (a chamfer) to 16. Default 4. |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `depth` | number |  | Thickness in meters. Default 0.1 times the size. |
| `expected_revision` | integer (at least 0) |  |  |
| `font` | string |  | Installed font by name, e.g. "Arial", "Arial Bold", "Georgia Italic". Default: a common sans-serif font. |
| `letter_spacing` | number |  | Extra space between letters, as a fraction of the size. Default 0. |
| `line_spacing` | number |  | Line distance as a multiple of the font's normal one. Default 1. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` or object |  | A ready-made real surface, adjusted by color, roughness and metallic given beside it. Or any of set_material's fields: {"preset": "oak", "pattern_scale": 2}. |
| `metallic` | number (0 to 1) |  | 0 non-metal, 1 metal. Default 0. |
| `name` | string |  | Object name. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `roughness` | number (0 to 1) |  | 0 mirror-smooth, 1 fully matte. Default 0.5. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `size` | number |  | Font size (em height) in meters; capital letters are about 0.7 of it. Default 1. |
| `text` | string | yes | The text; \n starts a new line. |
| `vertical_align` | `baseline`, `bottom`, `center`, `top` |  | Where y = 0 is: the first line's baseline (default) or the text's bottom, center or top. |

## list_fonts

List the fonts installed on this computer that create_text can use, by family with their styles.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `filter` | string |  | Only families whose name contains this text (any case). |

## boolean

Combine solids, using their current positions in the scene. 'difference' cuts the tools out of the target (holes, slots, hollowing a box into a drawer); 'union' merges the tools into the target into one seamless object; 'intersect' keeps only the volume shared by all of them. The target keeps its name, transform and material and gets the new shape; the tools are deleted unless keep_tools is true. Every object must be a closed solid: planes and open lathe profiles do not work. To cut a hole all the way through, make the tool longer than the target is thick.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `keep_tools` | boolean |  | Keep the tool objects. Default false. |
| `operation` | `difference`, `union`, `intersect` | yes |  |
| `target` | string | yes | Object that receives the result. |
| `tools` | string[] | yes | Objects to cut away, merge in or intersect with. |

## array_object

Turn an object into a row of evenly spaced copies that stay one object: fence posts, shelves, stairs, keyboard keys, windows. 'offset' is the world-space step in meters from one copy to the next; the first copy stays where the object is. Nest calls for a grid (array along X, then along Y).

| Argument | Type | Required | Description |
|---|---|---|---|
| `count` | integer (2 to 1000) | yes | Total number of copies, including the original. |
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | Object to repeat. |
| `offset` | number[3] | yes | [x, y, z] world-space distance between neighbouring copies in meters. |

## mirror_object

Add a mirror image to an object, so the object becomes both halves: model one side of a symmetric thing (a chair's left legs, a car's left wheel) and mirror it. The mirror plane is perpendicular to the world axis and passes through 'center' (default the world origin): mirroring a leg at x = 0.8 across x gives legs at x = 0.8 and x = -0.8. An object that already crosses the plane overlaps its mirror image.

| Argument | Type | Required | Description |
|---|---|---|---|
| `axis` | `x`, `y`, `z` | yes | World axis to mirror along. |
| `center` | number[3] |  | [x, y, z] point the mirror plane passes through. Default [0, 0, 0]. |
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | Object to mirror. |

## import_gltf

Load the meshes of a glTF file (.glb or .gltf) or a binary FBX file (.fbx, as asset packs, Mixamo, Unity and Maya give them; its units and axes are converted) as new objects, converted to Z-up. Colors, metallic and roughness are kept, with the model's textures and texture coordinates. Parts keep their parents from the file. Point and spot lights and perspective cameras come too, and a directional light becomes the sun. Rigged characters come with their skeleton: each joint becomes a bone (parented as in the file, with no rotation of its own at rest, so pose_bones angles are from the file's rest pose) and skinned meshes bend with them using the file's own weights; the skeleton rides on the mesh it bends, so moving, keying or sending the character along a path takes its bones along. To put an animation file onto a character already in the scene, use 'rig' instead. Each of the file's animations (a walk, a run, an idle) becomes a clip in the scene's clip library, and the first (or the one named by 'animation'; "none" for none) is played from time 0: loop, sequence and blend them with play_clip. A relative path is read from Shapeword's working directory. Use 'scale' for glTF files made in other units (0.01 for centimeters); FBX files carry their unit. Returns the created objects with their dimensions and bounds, and warns when the model reaches below the ground, as models made around their middle do.

| Argument | Type | Required | Description |
|---|---|---|---|
| `animation` | string |  | Which of the file's animations to play from time 0, by name or number from 0, or "none". Default: the first. All of them become clips. |
| `bone_map` | object |  | With 'rig': pairs the file's bones with the character's, as {"file bone": "character bone"}, before any guess, and retargets. For skeletons whose names do not say the body part. |
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] offset added to every imported object. Default [0, 0, 0]. |
| `path` | string | yes | File ending in .glb, .gltf or .fbx. |
| `retarget` | boolean |  | With 'rig': true retargets even when the bones are named alike (a skeleton of other proportions or rest pose with the same names); false only matches names. Default: retarget when fewer than half the character's bones are named as in the file, or when they sit otherwise at rest (another size or pose). |
| `rig` | string |  | Load only the file's animations, as clips for a character already in the scene: the name of one of its bones or of its skinned mesh. For animation files (a walk.fbx or character@Run.fbx next to the character, Mixamo animations without skin, an animation pack for the same rig). Bones are matched by name; the keys are put onto the character's own rest pose, so it plays them where it stands. A humanoid's animations made for another skeleton (Mixamo's onto a KayKit or Unity character, a T-pose onto an A-pose) are retargeted: bones are paired by the body part their names say, the file is turned to face as the character does, each bone first takes the file's rest pose and the hips' travel is scaled to the character's size. The result lists the pairs. Not with location or scale. |
| `scale` | number |  | Uniform size factor for the whole import. Default 1. |

## export_gltf

Save the scene, or some objects, as a binary glTF file (.glb) that Blender, three.js, Unity, Unreal, Windows 3D Viewer and web pages can open. Colors, roughness and metallic are kept; the file is converted to glTF's Y-up convention. A relative path is saved in Shapeword's export directory. An existing file is only replaced when overwrite is true.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `aspect_ratio` | number (0.1 to 10) |  | Width / height of the pictures the cameras are for, so other programs frame them as render_image does: 1.5 for 1200x800, 0.8 for a 600x750 portrait. glTF keeps only a vertical angle of view. Default 1.7778 (16:9). |
| `collection` | string |  | Export this collection (with or instead of 'names'). |
| `names` | string[] |  | Objects to export. Default: all objects. |
| `overwrite` | boolean |  | Replace an existing file. Default false. |
| `path` | string | yes | File path ending in .glb, e.g. "chair.glb". |

## export_mesh

Save objects as an STL or 3MF file for 3D printing (slicers, Claude's 3D Builds) or as a Wavefront OBJ with its .mtl materials, which nearly every 3D program opens. Run check_print first for a part meant to be printed. Objects are written as shown, with modifiers applied and placed in the world (at the scene's current time if animated); named objects bring their visible children (a sofa its cushions). STL keeps only the shape, Z up, in millimeters by default as slicers expect; the result says which parts are not watertight (holes make prints fail: close them, or pass repair: true). 3MF is the same with each object as its own named part in its color. OBJ is Y up like Blender's, in meters, with colors, roughness, metallic, glow, glass and image textures (patterns are written as their main color; use export_gltf to keep them). A relative path is saved in Shapeword's export directory; existing files are only replaced with overwrite: true. repair: true mends parts that are not watertight in the file (the scene is left as it is): small gaps are welded shut, and a part with real holes, overlaps or inner walls is rebuilt as one closed shell.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Export this collection (with or instead of 'names'). |
| `names` | string[] |  | Objects to export, with their visible children. Default: all visible objects. |
| `overwrite` | boolean |  | Replace existing files. Default false. |
| `path` | string | yes | File path ending in .stl, .3mf or .obj, e.g. "vase.stl". |
| `repair` | boolean |  | Make every part watertight in the file: weld gaps, or rebuild the part as a closed shell. Default false. |
| `units` | `mm`, `cm`, `m` |  | Units of the numbers in the file. Default: mm for STL and 3MF (what slicers assume), m for OBJ. |

## check_print

Check objects before 3D printing them on a filament (FDM) printer, as they stand: the bed is at their lowest point. Reports the printed size, volume and a rough filament weight, and warns, naming the part, where it is and the fix, about holes, a print larger than the build volume, walls thinner than min_wall (or than the nozzle, which do not print at all), surface hanging over more than max_overhang that needs supports (and which side down would need least), a part touching the bed on a speck, and a part in mid-air. Lengths in the arguments and the result are millimeters. Then export_mesh to .3mf or .stl.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `build_volume` | number[3] |  | The printer's reach [x, y, z] in mm. Default [256, 256, 256]. |
| `collection` | string |  | Check this collection (with or instead of 'names'). |
| `infill` | number (0 to 1) |  | Infill share for the filament estimate. Default 0.15. |
| `max_overhang` | number (0 to 89) |  | Degrees from vertical a surface may hang without supports. Default 45. |
| `min_wall` | number |  | Thinnest wall that prints well, in mm. Default 0.8. |
| `names` | string[] |  | Objects to check, with their visible children. Default: all visible objects. |
| `nozzle` | number |  | Nozzle width in mm. Default 0.4. |

## import_mesh

Load a Wavefront OBJ (with its .mtl materials and image textures, read only from the same folder), an STL, a 3MF or a PLY file as new objects. 3MF files keep their units, parts, part names and colors; a part with several colors keeps them as a picture on its surface; filament colors set or painted in Bambu Studio, OrcaSlicer or PrusaSlicer are read. OBJ files are taken as Y up and turned Z up; each 'o' or group becomes an object, split where the material changes. STL files carry no units: they are read as millimeters (scale 0.001), as 3D-printing files nearly always are, unless you give 'scale'. PLY files (3D scans, point-cloud tools) are taken as Z up and in meters, as Blender reads them; their vertex colors and texture coordinates are kept, edges and points skipped. Each object's origin is the middle of its shape. A relative path is read from Shapeword's working directory. Check the size of what you got with get_scene. When the design has changed (a new version from Claude's 3D Builds or a slicer), import it again with update: true: the new shapes take the place of the old ones, and where they stand, their materials, lights, cameras and animation stay.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] offset added to every imported object. Default [0, 0, 0]. |
| `names` | string[] |  | With update: the objects of the old version. Needed only when models from several files are in the scene and none has this file's name. |
| `path` | string | yes | File ending in .obj, .stl, .3mf or .ply. |
| `scale` | number |  | Meters per unit of the file: 0.001 for millimeters, 0.01 for centimeters, 1 for meters. Default 1 for OBJ and PLY, 0.001 for STL. A 3MF file names its own unit; scale multiplies it (default 1). |
| `update` | boolean |  | This file is a new version of a model already in the scene: put its shapes in place of the old ones, part by part by their names in the file. New parts are added beside them and parts the file no longer has are removed. Default false. |

## edit_faces

Pick flat faces of a mesh object and extrude, inset, scale or move them, as in Blender's edit mode: pull a tower out of a roof, inset a panel and push it in for a recess, a window or a drawer front, raise a step, taper a block into a wedge. Pick faces by the way they face (facing: "up" for the top), by a box their centers lie in (within), or the one nearest a point (at); outermost keeps only the farthest ones. Operations run in the order inset, extrude, scale, move, on the picked faces where they end up, so inset 0.1 with extrude -0.05 cuts a recessed panel. Without an operation it only reports what it would pick. grid splits each picked face into cells edited one by one (a facade of windows). All values are in world meters and directions. It changes the object's own shape: modifiers stay and apply on top.

| Argument | Type | Required | Description |
|---|---|---|---|
| `all` | boolean |  | Every face (with individual: true, inset or extrude each face on its own). |
| `angle` | number (0 to 180) |  | With facing: how far in degrees a face may turn away from it. Default 20. |
| `at` | number[3] |  | Only the one face nearest to this world point. |
| `expected_revision` | integer (at least 0) |  |  |
| `extrude` | number |  | Pull the picked faces out along their normals by this many meters, building walls to the rest; negative pushes them in. |
| `facing` | `up`, `down`, `+x`, `-x`, `+y`, `-y`, `front`, `back`, `left`, `right` or number[3] |  | Faces whose outside points this way in the world: up (+z), down (-z), front (-y, toward Blender's front view), back (+y), left (-x), right (+x), or a direction [x, y, z]. |
| `grid` | integer[2] |  | [columns, rows]: split each picked face (four corners) into cells first, columns across its width (along its bottom edge on a wall) and rows up its height; each cell is then inset and extruded on its own: a wall of windows, drawers, tiles, keys. Touching faces must split their shared edge alike. |
| `individual` | boolean |  | Each picked face gets its own border, walls and center, instead of touching faces moving together as one region. Default false. |
| `inset` | number (at least 0) |  | Cut a border this many meters wide inside the picked faces; they shrink inside it. |
| `move` | number[3] |  | Move the picked faces by [x, y, z] meters, stretching the faces around them. |
| `name` | string | yes | Mesh object to edit. |
| `outermost` | boolean |  | With facing: only the faces farthest out that way (the very top, not every upward ledge). Default false. |
| `scale` | number or number[3] |  | Scale the picked faces about their center: one factor or [x, y, z] along the world axes (0 brings them to a point or a line). |
| `within` | object |  | Faces whose centers lie inside this world box: {"min": [x, y, z], "max": [x, y, z]}. |

## sculpt

Sculpt a mesh object's surface with strokes described in words, as a sculptor's brush would make them: raise a bump or a horn, carve a hollow or an eye socket, inflate, smooth, flatten, pinch a ridge tight, cut a crease, lay a cloth fold, draw wrinkles, roughen stone or bark. Each stroke works around a point (at), along a path of points (a brow, a seam, a fold line), over faces picked as edit_faces picks them (faces), or everywhere, reaching 'radius' meters with a soft edge (falloff). Points should lie on or near the surface (a raycast or measure finds them). The surface gets finer where strokes reach (edges longer than 'detail' are cut in half, following its curve), so start from a plain primitive: a ball becomes a head, a box a rock. Strokes run in order. Strength is meters for raise, carve, inflate, crease, fold, wrinkles and roughen, and 0..1 for smooth, flatten and pinch. All in world meters. It changes the object's own shape (joined into one surface; texture coordinates are dropped); modifiers stay on top.

| Argument | Type | Required | Description |
|---|---|---|---|
| `detail` | number |  | Longest edge in meters where strokes reach: smaller is finer and slower. Default: each stroke's radius / 6 (radius / 10 for crease, wrinkles and roughen). |
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | Mesh object to sculpt. |
| `strokes` | object[] | yes |  |

## create_tree

Add a finished tree or bush: a trunk with a leafy crown (the crown is a child object named '<name> crown'). Styles: round (a broadleaf tree), pine (whorls of branches with needles), low_poly (faceted, for stylized scenes), bush (leafy down to the ground, without a trunk) and houseplant (leafy stems in a pot, for rooms). They have real branches and leaves: do not add leaves to them. Different seeds give differently shaped trees: make two or three and scatter_objects each for a natural wood. Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the floor (or use place_on).

| Argument | Type | Required | Description |
|---|---|---|---|
| `bare_trunk` | number (0 to 0.8) |  | pine: share of the height without branches. Default 0.12 (to 5 m) to 0.36 (from 12 m). |
| `expected_revision` | integer (at least 0) |  |  |
| `height` | number |  | Meters from the ground to the top. Default 4 (bush and houseplant 1). |
| `leaf_color` | string |  | sRGB hex leaf color. Default a green that suits the style. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `name` | string |  | Object name. Default "Tree". |
| `pot_color` | string |  | houseplant: sRGB hex color of the pot. Default terracotta "#b5623f". |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `seed` | integer (at least 0) |  | Picks the shape. Default 1. |
| `style` | `round`, `pine`, `low_poly`, `bush`, `houseplant` |  | Default round. |
| `trunk_color` | string |  | sRGB hex bark color. Default a brown "#5b4331". |

## create_rock

Add a natural rock or boulder with broken faces and worn edges, lying half in the ground, mottled grey. Different seeds give different rocks; faceted gives the low-poly look. For a rocky field, make a few and scatter_objects them with a scale_range. Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the floor (or use place_on).

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex color. Default grey "#8c8780". |
| `expected_revision` | integer (at least 0) |  |  |
| `faceted` | boolean |  | Low-poly faces. Default false. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `name` | string |  | Object name. Default "Rock". |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `seed` | integer (at least 0) |  | Picks the shape. Default 1. |
| `size` | number |  | Meters across the longest side. Default 1; a pebble 0.05, a boulder 2. |

## create_furniture

Add a finished piece of furniture: table, chair, stool, bench, bookcase, sofa or armchair (frame, cushions and legs as parts), lounge_chair (a wooden frame with cushions), counter (a kitchen cabinet with worktop), curtains (a pair on a rod), cushion, picture (a framed abstract print or your 'image'), books (a row), crate (an open slatted box; shallow, height 0.12, for a market display), table_lamp or floor_lamp (a glowing shade with a warm light inside, parts '<name> shade' and '<name> light'). Chairs, sofas, armchairs, counters, pictures, curtains and benches face -Y: turn them with rotation [0, 0, angle]. Change a part's look later with set_material. Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the floor (or use place_on).

| Argument | Type | Required | Description |
|---|---|---|---|
| `accent_color` | string |  | sRGB hex color of the cushions (a chair gets one), lamp shade, counter's tiles, curtain rod or bookcase's ornaments. |
| `color` | string |  | sRGB hex main color: wood, fabric, a lamp's base, a counter's doors. |
| `cushions` | integer (0 to 12) |  | sofa, armchair: loose cushions, parts '<name> cushion 1', ... Default 0. |
| `dimensions` | number[3] |  | [width x, depth y, height z] in meters. Defaults: table [1.6, 0.9, 0.75], chair [0.45, 0.5, 0.9], stool [0.36, 0.36, 0.65], bench [1.4, 0.38, 0.45], bookcase [0.9, 0.32, 1.8], sofa [2, 0.9, 0.82], armchair [0.9, 0.85, 0.8], crate [0.5, 0.35, 0.25], table_lamp [0.3, 0.3, 0.5], floor_lamp [0.4, 0.4, 1.6], lounge_chair [0.7, 0.78, 0.8], counter [1.5, 0.62, 0.9] without splashback, curtains [2.2, 0.14, 2.3], cushion [0.45, 0.15, 0.45], picture [0.8, 0.03, 0.55], books [0.3, 0.17, 0.24]. |
| `drawn` | number (0 to 1) |  | curtains: 0 open (default), 1 closed. |
| `expected_revision` | integer (at least 0) |  |  |
| `filled` | number (0 to 1) |  | bookcase: how full of books and ornaments. Default 0; 0.8 looks lived in. |
| `image` | string |  | picture: a PNG or JPEG file to frame instead of the abstract print. |
| `kind` | `table`, `chair`, `stool`, `bench`, `bookcase`, `sofa`, `armchair`, `crate`, `table_lamp`, `floor_lamp`, `lounge_chair`, `counter`, `curtains`, `cushion`, `picture`, `books` | yes |  |
| `light` | boolean |  | Lamps: a glowing shade with a light inside. Default true. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water`, `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg` |  | Surface of the main part (the wood, a sofa's frame and cushions, a lamp's base): walnut or pine instead of oak, leather or fabric for a sofa, brass for a lamp. 'color' with it tints it. |
| `name` | string |  | Object name. Default the kind, e.g. "Table". |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `seed` | integer (at least 0) |  | Picks another arrangement of books, print, cushions or tiles. Default 1. |
| `splashback` | number (0 to 3) |  | counter: meters of glazed tiles above it, on a low wall of their own. Default 0. |
| `style` | `modern`, `simple`, `classic` |  | table, chair, sofa, armchair: modern (default), classic (turned legs, rolled arms) or simple (straight blocks). |

## create_backdrop

Add a seamless photo-studio backdrop: a floor that curves up into a wall at the back (+Y), with no corner or horizon line behind the subject. Put products on its floor (z = 0 at its location) and look at them from -Y. Its origin is the middle of its footprint on the ground.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex color. Default light grey "#dcdcdc"; a darker or colored backdrop keeps a product from looking washed out. |
| `depth` | number |  | Footprint along Y in meters, floor and curve. Default 3. |
| `expected_revision` | integer (at least 0) |  |  |
| `height` | number |  | Height of the wall at the back in meters. Default 2.5. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `name` | string |  | Object name. Default "Backdrop". |
| `radius` | number |  | Radius of the curve from floor to wall in meters. Default 0.8. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `width` | number |  | Along X in meters. Default 4. |

## grow_hair

Grow grass, fur or hair on an object's surface: thousands of thin strands as one child object of kind 'hair' (default name '<target> grass', '<target> fur' or '<target> hair') that moves with it. grass: folded blades 15 cm long on the parts that face up (a lawn on a plane, a meadow on terrain, moss on a rock); fur: short dense strands all over (an animal, a rug, a teddy); hair: long fine strands that hang (a head, a mop, a tassel). Strands are spread evenly by area and the same seed gives the same strands; growing again with the same name replaces them. Ground of any size: where the limit is too low, grass grows only where the active camera sees it, dense near and thinner far away, so grow it last. Strands are colored from 'color' at the root to 'tip_color' at the tip.

| Argument | Type | Required | Description |
|---|---|---|---|
| `clump` | number (0 to 1) |  | How much neighboring tips gather into tufts or locks. Default 0 (hair 0.3). |
| `color` | string |  | sRGB hex color at the root. Default grass "#3d6b24", fur "#7a5a3c", hair "#3a2a1f". |
| `curl` | number (0 to 1) |  | 0 straight, 1 tight curls. Default 0. |
| `density` | number |  | Strands per square meter. Default grass 2000, fur 20000, hair 30000. |
| `droop` | number (0 to 1) |  | 0 stands straight out, 1 hangs down. Default grass 0.15, fur 0.2, hair 0.6. |
| `expected_revision` | integer (at least 0) |  |  |
| `length` | number |  | Strand length in meters. Default grass 0.15, fur 0.03, hair 0.3. |
| `max_slope` | number (0 to 180) |  | Steepest surface in degrees from facing up that grows strands. Default grass 60, fur and hair 180 (everywhere). |
| `max_strands` | integer (1 to 300000) |  | Upper limit on the strand count. Default 100000, for grass before a camera 200000. |
| `name` | string |  | Name of the hair object. Default '<target> <style>'. |
| `randomness` | number (0 to 1) |  | Spread of length and direction. Default 0.4. |
| `seed` | integer (at least 0) |  | Picks the strands. Default 1. |
| `style` | `grass`, `fur`, `hair` |  | Default grass. |
| `target` | string | yes | The object to grow on (a mesh). |
| `thickness` | number |  | Meters across a blade or strand at the root. Default grass 0.008, fur 0.0015, hair 0.001. |
| `tip_color` | string |  | sRGB hex color at the tip. Default grass "#9dbf55", otherwise the root color. |

## create_body

Make any animal, person, creature, robot or figure from a stick figure: joints with a place and a size, each hanging from another, become one closed, finished body with soft-edged color areas, fur, carved mouth and ears, real eyes and bones. Joints flow into each other (join soft) or are pieces of their own (join hard: a robot). In apply_scene: "make": {"body": joints, ...}. Read tool_help topic 'bodies' first.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bones` | boolean |  | Also a bone for each joint, "<name> <joint>", that turns what hangs from it: for pose_bones, clips and games. Default false: joints' 'turn' poses it without. |
| `carve` | object[] |  | Hollows, the same way: mouth, nostrils, ears, panel gaps: {"on", "at", "size", "turn", "soft"}. |
| `detail` | number |  | Meters between points of the skin. Default 1/330 of its length. |
| `expected_revision` | integer (at least 0) |  |  |
| `eyes` | object[] |  | {"on": "Head", "at": the eyeball's middle, "size": its width, "look": direction, "color", "iris": share 0.8, "open": 0.7 (0: a bare ball without lids), "tilt": degrees the outer corner is up, "pupil": round or slit}; the other side is made too. |
| `fur` | object |  | How it lies where joints or marks have fur: strands (to 150000), lift 0 flat to 1 up, clump, droop, tips (lighter, below 0 darker), random, flow_from: the joint it lies away from (the nose). |
| `join` | `soft`, `hard` |  | For joints that do not say. Default soft. |
| `joints` | object | yes | By name, all at rest: {"Hips": {"at": [0, 0, 1], "size": [0.34, 0.24, 0.2], "color": "#c0392b"}, "Knee.L": {"from": "Hips", "at": [0.1, 0, 0.5], "size": 0.11}}. at: its middle [x, y, z]; from: the joint it hangs from (all but one); size: how thick it is there, across [x, y, z] or one number; the body runs from joint to joint and from size to size. Names ending in .L are made on the right too; say "Knee.R" only for what differs. Also: turn [x, y, z] degrees, turns all that hangs from it (poses); color, fur (length in meters), roughness, metallic: go on to the joints that hang from it until another is given; fade: how softly its color takes over, 0 a sharp edge (a sleeve) to 1; glow; round 1 to 0 (box); join soft or hard; limb: thickness of a straight part from the joint before (rods, robots); limb_color; blend: how widely it flows into a joint it branches from, default 1. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `marks` | object[] |  | Areas of other color or fur, painted in order: {"on": joint, "at": [x, y, z] or a path of points, "size", "turn", "soft": edge 0 to 1, "color", "fur"}. All within that ellipsoid of the skin takes it. Off the middle it is on both sides (mirror false: not). |
| `mottle` | number |  | Uneven color, 0 to 1. Default 0. |
| `name` | string |  | Object name. Default "Body". |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `seed` | integer |  |  |
| `triangles` | integer |  | At most so many in the skin, for games. |
| `webs` | object[] |  | Thin skin stretched between joints, a fan from the first: wings, fins, webbed feet: {"joints": ["Wrist.L", "Finger 1.L", "Finger 2.L", "Hips"], "thick": meters, "color"}; the other side is made too. |

## try_values

Choose by eye instead of guessing numbers: one picture of up to nine numbered small versions of the scene with other values, for proportions, a face, a pose, colors, light, a camera. Number 1 is the scene as it is. The scene stays as it is until you pick.

| Argument | Type | Required | Description |
|---|---|---|---|
| `change` | object |  | apply_scene's arguments with formulas of those names: {"objects": {"Fox": {"make": {"body": {"Ear.L": {"size": ["=ear", 0.02, "=ear*1.6"]}}}}}, "environment": {"exposure": "=e"}}. Not needed when they are 'vars'. |
| `count` | integer (2 to 9) |  | Versions in the picture. Default 9. |
| `expected_revision` | integer (at least 0) |  |  |
| `narrow` | boolean |  | With pick: then show the same values again, closer around the picked ones. |
| `pick` | integer (1 to 9) |  | Apply this number of the last picture (1: leave the scene as it is). |
| `vary` | object |  | The values to try, by a name of your own: {"ear": {"from": 0.05, "to": 0.12}, "coat": ["#a4501c", "#8a3a10"]}. from and to can be numbers, colors or [x, y, z]. A name in apply_scene's 'vars' changes that. One to three at once are easiest to judge. |
| `view` | object |  | capture_view's arguments: {"view": "front", "focus": ["Fox eyes"]}. Default: the scene's camera, or perspective. |

## add_modifier

Add a non-destructive modifier to the end of an object's modifier stack. The object's own shape is kept; modifiers are re-applied automatically whenever anything they depend on changes, and can be adjusted (set_modifier), reordered, removed or applied later. Prefer this over boolean, array_object and mirror_object when the design may still change. Types: 'bevel' rounds the sharp edges of any solid (after booleans too: put bevel last); 'array' repeats the shape; 'mirror' adds the mirror image across world planes; 'subdivision' smooths a blocky shape into an organic one (start from a box, then subdivide: a cube becomes a rounded pebble; add a bevel or more geometry first to keep parts tighter); 'boolean' cuts, merges or intersects with another object, which is hidden by default and can still be moved to move the hole. Deformers: 'bend' curves a shape along an axis (an arch, a ring with angle 360), 'twist' turns it (columns, drill bits), 'taper' narrows or flares one end (table legs, vases, spires), 'displace' roughens the surface with noise (rocks, terrain, bark; subdivide first so there are vertices to move), 'solidify' gives open surfaces a wall thickness (a lampshade from an open cylinder), 'conform' lays a shape onto another object's surface like a sheet (a road over hills, a label hugging a bottle: put it in front and give 'direction' toward the bottle); it keeps the shape's thickness. Bend, twist and taper add the slices they need by themselves. 'uv_project' gives the shape texture coordinates (put it last) so an image set with image_mapping 'uv' wraps around it: cylinder (a label), sphere (a globe), smart (any shape), and for characters and curved organic shapes 'unwrap', which cuts seams and flattens the surface in a few large pieces with little stretch, like a sewing pattern (add 'seams' paths to choose where it is cut); it is switched to 'uv' mapping for you. Mesh cleanup: 'weld' merges vertices that lie on top of each other (an imported STL made of loose triangles becomes one surface), 'decimate' keeps a share of the triangles for a lighter model of nearly the same shape, 'remesh' rebuilds the surface from a grid of small cells into one closed, watertight shell (overlapping parts merge, holes and cracks close: ready for 3D printing; detail smaller than voxel_size is lost). Pass only the arguments of the chosen type.

| Argument | Type | Required | Description |
|---|---|---|---|
| `along` | `x`, `y`, `z`, `any` |  | bevel: only edges running along this axis of the object, such as "z" for a box's upright corners. Default "any". |
| `angle` | number |  | bevel: only edges whose faces meet at more than this many degrees are beveled (default 30). bend: total bend in degrees, negative bends the other way (default 45; 90 makes an L, 180 a U, 360 a ring). twist: turn of the top end in degrees (default 90). array: turns the copies about 'axis' through 'center' over this many degrees in all, for a ring of chairs, petals or spokes (360 closes the ring; offset then defaults to 0, and with an offset along the axis it makes a spiral stair). |
| `axes` | `x`, `y`, `z`[] |  | mirror: world axes to mirror across, e.g. ["x", "y"] for four table legs from one. Default ["x"]. |
| `axis` | `x`, `y`, `z`, `normal` |  | bend, twist, taper: the object's own axis the shape runs along; its low end stays put. uv_project plane, cylinder, sphere: the axis to look along or wrap around. array with angle: the world axis the copies turn about. Default "z". displace: "normal" (default) moves the surface in and out; an axis moves it only along that axis of the object ("z" for terrain heights). |
| `bisect` | boolean |  | mirror: first cut away the smaller part of the shape that lies across the mirror plane, so a model built a bit past the middle mirrors cleanly. Default false. |
| `center` | number[3] |  | mirror: world point the mirror planes pass through. array with angle: world point the copies turn around. Default [0, 0, 0]. |
| `count` | integer (2 to 1000) |  | array: total number of copies. Default 2. |
| `crease` | number (0 to 1) |  | subdivision: keeps edges sharper than crease_angle from rounding off: 1 keeps them sharp (a smooth body with crisp seams), 0.5 rounds them a little, 0 (default) rounds everything. |
| `crease_angle` | number (1 to 179) |  | subdivision: edges whose faces meet at more than this many degrees are creased. Default 30. |
| `direction` | number[3] |  | conform: world direction from this object toward the surface. Default [0, 0, -1] (down onto what is below). |
| `distance` | number (at least 0) |  | weld: vertices closer than this many meters become one. Default 0.0001. |
| `expected_revision` | integer (at least 0) |  |  |
| `factor` | number (0 to 100) |  | taper: width at the high end compared with the low end: 0.5 halves it, 0 comes to a point, 2 flares out. Default 0.5. |
| `gap` | number |  | conform: meters to stay off the surface (a few millimeters keeps a label from flickering into it). Default 0. |
| `hide_object` | boolean |  | boolean: hide the tool object. Default true. |
| `levels` | integer (1 to 5) |  | subdivision: smoothing steps; each multiplies the face count by 4. Default 2. |
| `merge` | boolean |  | mirror: join the two halves where they meet the plane, so the seam shades smoothly (default true). array: join copies where they touch (default false). |
| `midlevel` | number (0 to 1) |  | displace: the noise level that stays put: 0.5 (default) moves the surface both in and out, 0 only out (bumps on a flat floor), 1 only in (dents). |
| `modifier_name` | string |  | Name for the modifier. Defaults to the type, e.g. "Bevel". |
| `name` | string | yes | Object to modify. |
| `object` | string |  | boolean: name of the tool object (a closed solid). conform: the object to lay this one onto (terrain, a table, a bottle). It stays a normal object you can move, resize or edit; the result follows. |
| `offset` | number[3] |  | array: step between copies in meters along the object's own axes (it turns with the object; its scale does not change it). Default: the object's width along X, so copies touch. |
| `operation` | `difference`, `union`, `intersect` |  | boolean: default "difference". |
| `profile` | number (0 to 1) |  | bevel: shape of the rounding: 0.5 (default) a round fillet, 0.25 a straight chamfer, 0.7-0.9 a squarer, machined look, below 0.25 hollowed in like a cove molding. |
| `projection` | `smart`, `box`, `plane`, `cylinder`, `sphere`, `unwrap` |  | uv_project: smart (default) lays the surface flat in patches facing about the same way, for any shape; unwrap cuts the surface along seams and flattens it in as few, large pieces as lie flat with little stretch, like a sewing pattern (characters, animals, organic and curved shapes; textures painted or baked onto it); box projects each face from its side; plane one image along 'axis'; cylinder wraps around 'axis' (labels on bottles and cans); sphere wraps like a globe. |
| `ratio` | number (0.0001 to 1) |  | decimate: share of the triangles to keep, e.g. 0.1 for a tenth. Default 0.5. |
| `seam_angle` | number (0 to 180) |  | uv_project unwrap: edges whose faces meet at more than this many degrees become seams. Default 60; 180 cuts only where needed to lie flat. |
| `seams` | number[3][][] |  | uv_project unwrap: extra seams, each a path of world points [x, y, z] on the surface where the object is now; the cut runs along the edges between the vertices nearest them and moves with the object. Put them where they will not be seen: under the arms, down the back, round the base. [] removes them. |
| `seed` | integer (at least 0) |  | displace: picks another bump pattern. Default 0. |
| `segments` | integer (1 to 32) |  | bevel: smoothness of the rounding; 1 gives a flat chamfer. Default 3. |
| `simple` | boolean |  | subdivision: only split the faces, keeping the shape and its flat sides (for displace or bend to work on). Default false. |
| `size` | number |  | displace: size of the bumps in meters. Default 30% of the object's largest dimension. |
| `strength` | number |  | displace: how far the surface moves in and out, in meters. Default 5% of the object's largest dimension. |
| `thickness` | number |  | solidify: wall thickness in meters, growing inward from the surface. Default 2% of the object's largest dimension. |
| `tile_size` | number (at least 0) |  | uv_project box and plane: repeat the image every this many meters. Default 0: stretched once over the object. |
| `toward` | `x`, `y`, `z` |  | bend: the axis the shape curves toward (positive side for a positive angle). Default "x" ("z" when axis is x). |
| `type` | `bevel`, `subdivision`, `array`, `mirror`, `boolean`, `bend`, `twist`, `taper`, `displace`, `solidify`, `uv_project`, `conform`, `weld`, `decimate`, `remesh` | yes |  |
| `uv_set` | `1`, `2` |  | uv_project: which set of texture coordinates it makes, keeping the other: 1 (default) the one pictures use, 2 a second layout for maps that ask for it (a lightmap or occlusion map: set_material 'second_uv'), as Blender's second UV map. |
| `voxel_size` | number |  | remesh: size of the cells the surface is rebuilt from, in meters; detail smaller than this is lost. Default 1% of the object's largest dimension. |
| `width` | number |  | bevel: rounding radius in meters. Default 5% of the object's smallest dimension. Reduced automatically if it does not fit. |
| `within` | array or null |  | bevel: only edges inside this box, two opposite corners [[x, y, z], [x, y, z]] in the object's own space in meters (scaled), such as only a table top's upper edges; null for everywhere. |

## set_modifier

Change settings of an existing modifier: any of its type's arguments, 'enabled' to switch it off and on, or 'new_name'. Arguments you leave out keep their value; add_modifier explains each.

| Argument | Type | Required | Description |
|---|---|---|---|
| `along` | `x`, `y`, `z`, `any` |  |  |
| `angle` | number |  |  |
| `axes` | `x`, `y`, `z`[] |  |  |
| `axis` | `x`, `y`, `z`, `normal` |  |  |
| `bisect` | boolean |  |  |
| `center` | number[3] |  |  |
| `count` | integer (2 to 1000) |  |  |
| `crease` | number (0 to 1) |  |  |
| `crease_angle` | number (1 to 179) |  |  |
| `direction` | number[3] |  |  |
| `distance` | number (at least 0) |  |  |
| `enabled` | boolean |  |  |
| `expected_revision` | integer (at least 0) |  |  |
| `factor` | number (0 to 100) |  |  |
| `gap` | number |  |  |
| `levels` | integer (1 to 5) |  |  |
| `merge` | boolean |  |  |
| `midlevel` | number (0 to 1) |  |  |
| `modifier` | string | yes | Name of the modifier, as get_scene lists it. |
| `name` | string | yes | Object that has the modifier. |
| `new_name` | string |  |  |
| `object` | string |  |  |
| `offset` | number[3] |  |  |
| `operation` | `difference`, `union`, `intersect` |  |  |
| `profile` | number (0 to 1) |  |  |
| `projection` | `smart`, `box`, `plane`, `cylinder`, `sphere`, `unwrap` |  |  |
| `ratio` | number (0.0001 to 1) |  |  |
| `seam_angle` | number (0 to 180) |  |  |
| `seams` | number[3][][] |  |  |
| `seed` | integer (at least 0) |  |  |
| `segments` | integer (1 to 32) |  |  |
| `simple` | boolean |  |  |
| `size` | number |  |  |
| `strength` | number |  |  |
| `thickness` | number |  |  |
| `tile_size` | number (at least 0) |  |  |
| `toward` | `x`, `y`, `z` |  |  |
| `uv_set` | `1`, `2` |  |  |
| `voxel_size` | number |  |  |
| `width` | number |  |  |
| `within` | array or null |  |  |

## remove_modifier

Remove a modifier from an object's stack. Removing a boolean modifier shows its tool object again unless another boolean modifier still uses it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `modifier` | string | yes | Name of the modifier to remove. |
| `name` | string | yes | Object that has the modifier. |

## move_modifier

Move a modifier to another position in the stack (0 = applied first). Order matters: a bevel after a boolean also rounds the cut edges.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `index` | integer (at least 0) | yes | New position, 0-based. |
| `modifier` | string | yes | Name of the modifier to move. |
| `name` | string | yes | Object that has the modifier. |

## apply_modifiers

Make the object's current modified shape its own shape and clear its modifier stack. Only needed before operations that should see the final shape as a fixed starting point; exporting and rendering already use the modified shape. Boolean tool objects are left in the scene, hidden.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | Object whose modifiers to apply. |

## set_visibility

Show or hide objects, by name or a whole collection. Hidden objects are not drawn, captured or exported, but still work as boolean tools. get_scene lists them with "visible": false.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  |  |
| `names` | string[] |  | Objects by name. |
| `visible` | boolean | yes |  |

## create_light

Add a point, spot or area light to light part of the scene: desk and ceiling lamps, candles, spotlights on a product, window light (area). For a product on a backdrop, a room or an evening street, first ask set_environment for a look: it places softboxes and window light. The scene's sun and soft studio light (set_environment) light everything already; add lights for local, colored or dramatic light, and lower the environment's ambient for a dark mood. Only the sun casts shadows in the viewer.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex light color, e.g. "#ffd8a8" for warm bulb light. Default white. |
| `expected_revision` | integer (at least 0) |  |  |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string |  | Object name. Default "Light". |
| `power` | number |  | Watts, as in Blender: 100 is a dim lamp, 1000 lights a room from 3-4 m away. Default 1000. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `size` | number |  | area: width of the rectangle in meters (and its height unless size_y is given). Larger is softer. Default 1. |
| `size_y` | number |  | area: height of the rectangle in meters. Default: as size, or as it was. |
| `spot_blend` | number |  | spot: softness of the cone's edge, 0 (hard) to 1. Default 0.15. |
| `spot_size` | number |  | spot: full cone angle in degrees (1-180). Default 45. |
| `type` | `point`, `spot`, `area` |  | point shines in all directions; spot shines a cone along its -Z axis (down with no rotation; aim it with look_at); area is a glowing rectangle shining from its -Z side, like a softbox, a ceiling panel or light from a window: the softest light and shadows, best for products and interiors. |

## set_light

Change a light's type, color, power, spot cone or area size. Move or aim it with set_transform.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex light color, e.g. "#ffd8a8" for warm bulb light. Default white. |
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | The light to change. |
| `power` | number |  | Watts, as in Blender: 100 is a dim lamp, 1000 lights a room from 3-4 m away. Default 1000. |
| `size` | number |  | area: width of the rectangle in meters (and its height unless size_y is given). Larger is softer. Default 1. |
| `size_y` | number |  | area: height of the rectangle in meters. Default: as size, or as it was. |
| `spot_blend` | number |  | spot: softness of the cone's edge, 0 (hard) to 1. Default 0.15. |
| `spot_size` | number |  | spot: full cone angle in degrees (1-180). Default 45. |
| `type` | `point`, `spot`, `area` |  | point shines in all directions; spot shines a cone along its -Z axis (down with no rotation; aim it with look_at); area is a glowing rectangle shining from its -Z side, like a softbox, a ceiling panel or light from a window: the softest light and shadows, best for products and interiors. |

## create_camera

Add a camera: a saved viewpoint for final images. capture_view with view "camera" renders through the active camera (or 'camera' names one), without the grid. Place it with 'location' and aim it with 'look_at'; with neither it sits where Blender's default camera does and looks at the origin. The first camera becomes the active one.

| Argument | Type | Required | Description |
|---|---|---|---|
| `active` | boolean |  | Make this the scene's camera, used by capture_view with view "camera" and exported as the main view. |
| `clip_end` | number |  | Farthest visible distance in meters. Default 1000. |
| `clip_start` | number |  | Nearest visible distance in meters. Default 0.1. |
| `expected_revision` | integer (at least 0) |  |  |
| `focus_distance` | number |  | With fstop: keep sharp what is this many meters in front of the camera. 0 (default): focus on whatever is in the middle of the picture. |
| `focus_on` | string |  | With fstop: the object to keep sharp (its center). "" stops following an object. |
| `fstop` | number |  | Depth of field in render_image: f-number 1.4 to 2.8 blurs strongly (best close up with a long lens), 5.6 a little, 16 hardly, 0 (default) not at all. Blur needs more samples (128+) to look smooth. |
| `lens` | number |  | Focal length in mm on a 36 mm sensor, as in Blender: 24 wide, 50 normal (default), 85+ telephoto. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string |  | Object name. Default "Camera". |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |

## set_camera

Change a camera's lens, clipping or depth of field, or make it the active camera. Move or aim it with set_transform. Depth of field: fstop 2 with focus_on "Vase" keeps the vase sharp and blurs what is nearer and farther, in render_image.

| Argument | Type | Required | Description |
|---|---|---|---|
| `active` | boolean |  | Make this the scene's camera, used by capture_view with view "camera" and exported as the main view. |
| `clip_end` | number |  | Farthest visible distance in meters. Default 1000. |
| `clip_start` | number |  | Nearest visible distance in meters. Default 0.1. |
| `expected_revision` | integer (at least 0) |  |  |
| `focus_distance` | number |  | With fstop: keep sharp what is this many meters in front of the camera. 0 (default): focus on whatever is in the middle of the picture. |
| `focus_on` | string |  | With fstop: the object to keep sharp (its center). "" stops following an object. |
| `fstop` | number |  | Depth of field in render_image: f-number 1.4 to 2.8 blurs strongly (best close up with a long lens), 5.6 a little, 16 hardly, 0 (default) not at all. Blur needs more samples (128+) to look smooth. |
| `lens` | number |  | Focal length in mm on a 36 mm sensor, as in Blender: 24 wide, 50 normal (default), 85+ telephoto. |
| `name` | string | yes | The camera to change. |

## set_environment

Set the scene-wide lighting: what surrounds the scene (sky), the sun (direction, color, strength; it casts the shadows), how strongly the surroundings light the scene (ambient) and the background. sky "studio" (default) is a soft grey photo studio. sky "sky" is a daylight sky that follows the sun: blue at noon, orange and warm with a low sun, dark at night; it lights the scene and shows in reflections and (show_sky) behind the scene. sky "image" surrounds the scene with a panorama picture ('image': an equirectangular .hdr HDRI, or a PNG/JPEG panorama) for realistic light and reflections; the sun is aimed at the picture's own sun when it has one. A night lit by lamps: sun_strength 0, ambient 0.15, background "#0b0d14". sky "dusk" is the sky while the sun sets, on every side: orange toward the sun, pink and violet across from it. For a room, a street or a product 'look' does all of this. Arguments you leave out keep their value.

| Argument | Type | Required | Description |
|---|---|---|---|
| `ambient` | number |  | How strongly the surroundings (studio, sky or picture) light the scene and show in reflections, 0 (none) to 10. Default 1. |
| `background` | string |  | sRGB hex color behind the scene when the sky is not shown. Default "#292929". |
| `bloom` | number (0 to 1) |  | Glow around light brighter than white (lamps, neon) in render_image: 0 (default) none, 0.3 soft, 1 strong. |
| `expected_revision` | integer (at least 0) |  |  |
| `exposure` | number |  | Brightness of the picture in stops, like a camera's exposure, for renders and the viewer: -1 halves it, +1 doubles it, -10 to 10. Default 0. The quickest fix when a picture comes out too bright or too dark. |
| `fog` | number |  | Haze filling the space around the scene (the box around all objects and lamps), in render_image: light from lamps, spots and the sun through windows shows as beams, and far things fade. How much it scatters per meter: 0 (default) none, 0.02-0.1 light haze, 0.2-0.5 thick fog, up to 10. Needs more samples (256+) to look smooth. The viewer shows a simple haze. |
| `fog_anisotropy` | number |  | Which way the fog scatters light, -0.95 to 0.95. 0 (default) evenly; 0.3-0.8 forward, so beams and the air around the sun and lamps glow as in real haze. |
| `fog_color` | string |  | sRGB hex color of the fog: default white; a color tints it (smoke, dust). |
| `fog_height` | number |  | Ground fog: it thins to about a third every this many meters above z = 0, so it lies in valleys and low over water. 0 (default) the same everywhere. |
| `image` | string |  | sky "image": the panorama file, .hdr (best: real light levels), .png or .jpg, twice as wide as tall. Relative paths are in the working folder. Giving it chooses sky "image". |
| `light_from` | `left`, `right` |  | look "product": soft main light from this side of the picture, weaker from the other. Default: about even. |
| `look` | `interior`, `evening`, `product`, `none` |  | Light it as a photographer would. interior: a room by day; evening: a room or street with its lamps on at sunset. Puts soft light in the windows, a fill on the open side, aims the sun through the largest window onto the wall in view (so leave out sun_direction), sets sky, film tones and bloom. Make the lamps yourself. product: things on a backdrop, as in a photo studio: strip lights for long crisp reflections, soft light, a bright wall behind; light_from picks the brighter side. All measure the exposure through the camera. What you give beside it holds; your lights are left alone. Ask again after large changes: it replaces its own lights. none takes them away. |
| `shadows` | boolean |  | Whether the sun casts shadows. Default true. |
| `show_sky` | boolean |  | Show the sky behind the scene instead of the background color. Default: true for sky and image, false for studio. |
| `sky` | `studio`, `sky`, `dusk`, `image` |  | What surrounds and lights the scene. Default "studio". |
| `sky_rotation` | number |  | sky "image": degrees to turn the panorama about the vertical axis. Default 0. |
| `sun_color` | string |  | sRGB hex sunlight color. Default white. |
| `sun_direction` | number[3] |  | [x, y, z] pointing from the scene toward the sun; z > 0 is above the horizon. Clear glass lets the sun through: if none falls into a room, something solid is in its way (a tree or house outside, a wall, the roof), so move that or turn the sun, and keep the window pane. Default [0.45, -0.35, 0.82]. |
| `sun_strength` | number |  | 0 (off) to 100, as in Blender. Default 3. |
| `view_transform` | `standard`, `agx` |  | How light becomes screen colors. "standard" (default) clips anything brighter than white to pure white; "agx" (Blender's default) rolls bright light off softly like film, so white walls and sunlit or lamp-lit surfaces keep their shading. Use agx for bright or high-contrast scenes; a look sets its own. |

## set_keyframe

Animate an object: record its location, rotation and/or scale at a time in seconds. Between keys the values ease smoothly (or move linearly, or hold and jump with "step"); before the first key and after the last they hold. A key at the same time is replaced. Typical use: a key at 0 and at 2 to move something over two seconds; three or more keys for a path. Animated values override the object's own transform (set_transform then changes only channels without keys). Cameras and lights can be aimed per key with 'look_at' (an object is aimed at where it is at that time). Modifiers such as boolean use the objects' unanimated placement. A bounce: at the top use ease_in (it falls faster and faster), at the floor ease_out (it slows as it rises). Keys set only the channels you give, so for squash and stretch key 'scale' on its own just before, at and just after the contact rather than together with every location key. Watch the result with capture_view 'time', or press Space in the viewer to play.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `interpolation` | `smooth`, `linear`, `step`, `ease_in`, `ease_out`, `ease_in_out`, `back`, `bounce`, `elastic` |  | How values move from this key to the next. Default smooth (slow at both keys). ease_in starts slow and speeds up into the next key (falling, a car pulling away); ease_out starts fast and slows into it (thrown up, braking); ease_in_out stops at both keys even mid-motion; back overshoots the next key a little and settles (a pop, a snap into place); bounce lands on the next key and bounces three times, ever lower (a dropped ball, a falling crate); elastic springs past it and wobbles in (a spring, jelly, a boing); linear keeps one speed; step holds, then jumps. |
| `location` | number[3] |  | [x, y, z] of the origin in meters, relative to the parent if there is one. |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string | yes | The object to animate. |
| `rotation` | number[3] |  | [x, y, z] Euler degrees. |
| `scale` | number[3] |  | [x, y, z] factors. |
| `time` | number (at least 0) | yes | Seconds from the start, e.g. 0, 1.5, 4. |

## delete_keyframes

Remove keyframes from an object: all of them, one channel's, or only those at one time. When a channel loses its last key the object goes back to its own (unanimated) transform for it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `channel` | `location`, `rotation`, `scale` |  | Only this channel. Default all. |
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | The animated object. |
| `time` | number (at least 0) |  | Only keys at this time (within a millisecond). Default all times. |

## follow_path

Animate an object along a path: from 'start' to 'end' seconds it travels once along a curve through the points (a car on a road, a train on its track, a bird circling, a camera fly-through) and turns to face the way it goes, upright unless 'bank' leans it into the turns (a bike, a plane, a bobsleigh) or 'follow_up' lets it roll with the path (a roller coaster through a loop, a plane in a barrel roll). Before 'start' it waits at the first point, after 'end' it stays at the last; closed: true makes one lap back to the start. Points are in the parent's space if the object has a parent, else in the world. The path replaces the object's location keys, and while it faces along the path its rotation keys; scale keys still apply. Point a camera that follows a path at something with track_object. remove: true takes the path away.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bank` | number (-80 to 80) |  | Lean into the turns: the most it leans, in degrees, at the path's sharpest turn, less on gentler ones (a bike 20-40, a plane 30-60, a car 2-5 for body roll; negative leans outward). Default 0: upright. |
| `closed` | boolean |  | Come back to the first point at the end: a lap. Default false. |
| `end` | number (at least 0) |  | When it arrives, in seconds. Default 'start' + 5. |
| `expected_revision` | integer (at least 0) |  |  |
| `facing` | `x`, `-x`, `y`, `-y`, `z`, `-z` |  | Which of the object's own axes is its front. Default -z for cameras and lights (the way they look) and -y for anything else (the side the front view sees, as in Blender): a car or a character modeled facing -y needs nothing. A model built facing +x takes "x". |
| `follow_up` | boolean |  | Let its up turn with the path (carried along without twisting), so it goes upside down through a loop or a corkscrew. Default false: it stays upright and only turns about the vertical. |
| `name` | string | yes | The object that moves. |
| `orient` | boolean |  | Turn to face the way it travels. false keeps its own rotation (or its rotation keys). Default true. |
| `points` | number[3][] |  | Where the path goes, [[x, y, z], ...] in meters, at least two. |
| `remove` | boolean |  | Take the path away instead; the object goes back to its own location (or its location keys). |
| `smooth` | boolean |  | A smooth curve through the points. false goes straight from point to point and turns at each. Default true. |
| `start` | number (at least 0) |  | When it sets off, in seconds. Default 0. |
| `timing` | `smooth`, `linear` |  | smooth speeds up from the start and slows into the end; linear keeps one speed all the way (a lap that loops). Default smooth, or linear for a closed path. |

## track_object

Keep objects facing another object all the time, wherever either of them moves: a camera that keeps a moving car in the frame, a spotlight following a dancer, heads or turrets turning to watch something. They aim at the middle of the target's shape and stay upright. This replaces their rotation (and rotation keys) while it lasts; combine it with follow_path or location keys for a moving camera that keeps looking at its subject. stop: true ends it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  |  |
| `facing` | `x`, `-x`, `y`, `-y`, `z`, `-z` |  | Which of the object's own axes is its front. Default -z for cameras and lights (the way they look) and -y for anything else (the side the front view sees, as in Blender): a car or a character modeled facing -y needs nothing. A model built facing +x takes "x". |
| `names` | string[] |  | Objects by name. |
| `stop` | boolean |  | Stop tracking instead; they keep their own rotation (or rotation keys) again. |
| `target` | string |  | The object to keep facing. |

## set_time

Move the scene to a moment of its animation, in seconds: the viewer and capture_view show it, and get_scene reports animated objects where they are then. Not an undo step.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `time` | number (at least 0) | yes | Seconds from the start. |

## save_scene

Save the whole scene to a .shapeword file so work can be continued later with open_scene: every object with its shape, modifiers, material and images, lights, cameras, environment and animation. Without 'path' it saves to the file last saved or opened. Saving over another existing file needs overwrite: true. A relative path is saved in Shapeword's working directory. (For other programs, use export_gltf instead.) folder: true saves it as a folder instead, to keep in git: scene.json, text with each object apart, and the meshes and pictures as files that change only when they do.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `folder` | boolean |  | Save as a folder of that name. Default: as the scene was last saved. |
| `overwrite` | boolean |  | Replace an existing file other than the scene's own. Default false. |
| `path` | string |  | File path ending in .shapeword, e.g. "kitchen.shapeword". Default: the scene's current file. |

## open_scene

Replace the current scene with one saved in a .shapeword file. The current scene is not saved first (save_scene it if it matters), but undo brings it back. A relative path is read from Shapeword's working directory. Call get_scene afterwards to see what is in it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `path` | string | yes | File path ending in .shapeword (or the folder, if it was saved as one). |

## render_image

Render a final, photographic image through a camera by path tracing: soft shadows, light bouncing between surfaces, real reflections, glowing materials that light their surroundings, and glass that bends light. The remaining grain is filtered away. Slower than capture_view (seconds to minutes); use capture_view while building and render_image for the result. Uses the active camera unless 'camera' names one. The camera's fstop and focus (set_camera) blur what is out of focus. Give 'path' to also save a PNG; renders larger than 2048 pixels must be saved and come back shrunk. Animation: frame_start and frame_end (with fps, default 24) render every frame to numbered PNG files ('path' such as "renders/walk_####.png", # marking the frame number) and return a contact sheet of up to 16 of them; each frame takes up to max_seconds, so lower samples or size for long sequences. Ask for the picture or animation you will hand over with purpose "final": the first time in a scene that saves nothing yet, but returns a small picture with what Shapeword finds wrong and questions to look at it with. Correct what you find, then make the same call again to render and save it.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bounces` | integer (1 to 32) |  | Light bounces after the first surface: more brightens deep interiors and lights things through several glass panes, and takes longer. Default 6. |
| `camera` | string |  | Camera to render through. Default: the active camera. |
| `clamp` | number (0 to 1000) |  | Brightest light one sample may add after bouncing off a rough surface: lower removes rare bright speckles but dims strongly bounced light. Default 10; 0 for no limit. |
| `corrected` | string[] |  | With purpose final, after a second look: the list you made of all that was wrong, one line each, most visible first, saying what you did about it. |
| `denoise` | boolean |  | Smooth away the remaining noise, keeping edges. Default true; turn off to see the raw samples. |
| `device` | `cpu`, `gpu`, `auto` |  | Where to render: cpu (default), or gpu for the graphics card through Vulkan (built-in graphics too), which leaves the processor free and gives the same picture, give or take the grain. What the card cannot take is rendered on the processor, and the result's gpu_note says why. auto: the card when it can. |
| `fps` | number (1 to 240) |  | Frames per second of the animation. Default 24. |
| `frame_end` | integer (at least 0) |  | The last frame to render, inclusive. At most 1000 frames at a time. |
| `frame_start` | integer (at least 0) |  | Render an animation from this frame (time = frame / fps). Needs frame_end and path. |
| `gif` | boolean |  | Frames: also save the animation as one looping GIF next to them ("renders/walk_####.png" gives "renders/walk.gif"), at most 800 pixels wide. Default false. |
| `height` | integer (16 to 4096) |  | Image height in pixels. Default 768. |
| `max_seconds` | number (1 to 600) |  | Stop early, with fewer samples, after this long. Default 60. |
| `motion_blur` | number (0 to 1) |  | Smear what moves during the shot, as a real camera does: how long the shutter stays open, as a share of one frame at fps (0.5 as in Blender and film; 1 smears the whole frame). Objects, bones, shape keys and the camera itself blur along their motion. Default 0: sharp. |
| `overwrite` | boolean |  | Replace existing files at 'path'. Default false. |
| `path` | string |  | Also save the image here, as a .png file. With frames: the file name pattern, # marking the frame number ("walk_####.png"); without #, "_####" is added before .png. |
| `purpose` | `draft`, `review`, `final` |  | final: the finished picture; the first time in a scene it is a second look first, and nothing is saved. review: that second look by itself, whenever you want it (a scene opened from a file counts as looked at). draft: a quick one, 640 x 480 with 32 samples unless you give others. Without it the picture is rendered as asked. |
| `samples` | integer (1 to 4096) |  | Samples per pixel at most: 16 for a quick look, 64 (default) for a clean image, 128-256 for the finest shadows, glass and textures. Smooth parts (walls, sky) stop early. |
| `skip_existing` | boolean |  | Frames: keep frames already saved at 'path' instead of rendering them again, to finish a long sequence over several calls (render 0-99, then 0-199 with skip_existing...). The GIF and video still get every frame. Default false. |
| `time` | number (at least 0) |  | Seconds into the animation. Default: the scene's time. |
| `video` | boolean |  | Frames: also save the animation as an H.264 .mp4 video next to them ("renders/walk_####.png" gives "renders/walk.mp4"), full size. Default false. |
| `width` | integer (16 to 4096) |  | Image width in pixels. Default 1024. |

## drop_objects

Let objects fall under gravity and settle where they come to rest, tumbling, sliding and piling onto each other and onto everything else: fruit into a bowl, a heap of rocks, books tipped over on a shelf, dice on a table. Raise or turn them first (set_transform, scatter_objects) so they fall from where you want; they start at rest unless 'each' throws them. Each one (with everything attached to it) collides as the convex outlines of its parts and separate pieces, so a chair stands on four legs, but a cup cannot catch anything inside it; everything else that is visible stays put and collides as its exact shape, so things can land inside a bowl or under a table. Whatever moves from 'start' on (keyframes, a path, clips, a character bent by its bones: a swinging paddle, a moving platform, a kicking foot) pushes and carries them, and is not pushed back. 'each' sets per object how it grips, bounces and weighs, and how it is thrown. animate: true also records the fall as keyframes from 'start', to play or render. keep: true lets them fall again from the same places when what they lie in or on changes. For neat placement on one surface place_on is quicker.

| Argument | Type | Required | Description |
|---|---|---|---|
| `animate` | boolean |  | Record the fall as location and rotation keys (replacing those they have), from 'start'. Default false: they just end up settled. |
| `bounce` | number (0 to 1) |  | How much speed a hit gives back: 0 (default) lands dead, 0.5 a lively ball. |
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `compound` | boolean |  | Each part and separate piece of an object collides as its own outline (default true). false: one outline around all of it, as Blender's default convex hull. |
| `each` | object |  | Per object, by name: {"friction", "bounce", "rolling" (as above, instead of the shared values), "density" (relative weight, default 1: 8 for iron among wooden blocks, 0.1 for a balloon), "velocity" [x, y, z] m/s and "spin" [x, y, z] degrees per second at the start (a throw, a rolled die)}. Where two meet, friction is between theirs and bounce the livelier. |
| `expected_revision` | integer (at least 0) |  |  |
| `fps` | number (1 to 60) |  | With animate: keys per second. Default 24. |
| `friction` | number (0 to 2) |  | How much they grip what they touch: 0 ice, 0.5 (default) wood or plastic, 1 rubber. |
| `ground` | boolean |  | The ground plane z = 0 catches them. Default true. |
| `keep` | boolean |  | Keep them settled: they fall again whenever what they lie in, on or among moves or changes shape (a fuller bowl, a wider shelf). Default false. |
| `names` | string[] |  | Objects by name. |
| `rolling` | number (0 to 0.5) |  | Rolling resistance: how soon rolled or spun things stop turning. 0.005 a ball that should roll far (bowling, billiards), 0.05 (default) settles within seconds like a wooden floor, 0.2 carpet, grass or sand. |
| `start` | number (at least 0) |  | When the fall begins on the scene's timeline, in seconds: animated objects are where they are then and move on from there; with animate, the keys start there. Default 0. |
| `time` | number (0.1 to 60) |  | Seconds of falling at most; it stops sooner once everything is still. Default 10. |

## place_on

Move objects straight down until they rest on whatever is below them: another object or the ground. Use it instead of computing heights: a cup on a table, books on a shelf, a car on a road, a lamp on a desk. Cameras and lights go 'height' above the surface (a camera at eye height on hilly ground; aim it afterwards with set_transform look_at). 'onto' rests them on one object only (and first moves them over it if they are beside it). 'align' also tilts them to the surface (rocks on a slope, a sign on a ramp). 'direction' pushes another way instead, e.g. [1, 0, 0] against a wall. Objects are placed one after another, so later ones can rest on earlier ones (stacking). Children move along with their parent. Contact is found at vertices, so a very coarse shape resting on a single sharp edge may sink in slightly. They stay on it from then on: when it moves or changes size they follow (see set_relations).

| Argument | Type | Required | Description |
|---|---|---|---|
| `align` | boolean |  | Tilt each object so its up axis follows the surface under its middle. Default false. |
| `direction` | number[3] |  | Direction to move in, world space. Default [0, 0, -1] (down). |
| `expected_revision` | integer (at least 0) |  |  |
| `gap` | number |  | Stop this many meters short of the surface. Default 0. |
| `ground` | boolean |  | The ground plane z = 0 holds up what has nothing else below it. Default true, or false when 'onto' is given. |
| `height` | number |  | Cameras and lights: meters above the surface to put them. Default 1.6 (eye height). |
| `keep` | boolean |  | Stay on it when it changes later. Default true; false moves them just this once. |
| `names` | string[] | yes | Objects to move, in order. |
| `onto` | string |  | Rest only on this object, ignoring everything else. |

## align_objects

Line objects up along world axes by their bounding boxes: same bottom (side 'min' on 'z'), centered on each other ('center'), flush right edges ('max' on 'x'). They line up with 'to' (an object), with 'value' (a coordinate), or by default with the box around all of them. Each object moves as a whole, with its children. With 'to' they stay lined up when that object changes later.

| Argument | Type | Required | Description |
|---|---|---|---|
| `axes` | `x`, `y`, `z`[] | yes | World axes to align along, e.g. ["x", "y"] to center in plan. |
| `expected_revision` | integer (at least 0) |  |  |
| `keep` | boolean |  | With 'to': stay in line with it. Default true. |
| `names` | string[] | yes | Objects to move. |
| `side` | `min`, `center`, `max` | yes | Which part of each box lines up: min (left/front/bottom), center, or max (right/back/top). |
| `to` | string |  | Line up with this object's box (it does not move). |
| `value` | number |  | Line up with this world coordinate instead. |

## distribute_objects

Space objects evenly along a world axis by their bounding boxes, in their current order along it. Without 'gap' the first and last stay put and the ones between get equal gaps (needs 3 or more). With 'gap' they are lined up from the first one with exactly that space between neighbors (a row of chairs 0.3 m apart; 0 makes them touch), and each keeps that distance to the one before it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `axis` | `x`, `y`, `z` | yes | World axis to space them along. |
| `expected_revision` | integer (at least 0) |  |  |
| `gap` | number |  | Meters between neighboring boxes. Default: equal gaps between the first and last. |
| `keep` | boolean |  | With 'gap': keep the distance when one of them moves or changes size. Default true. |
| `names` | string[] | yes | Objects to space out. |

## scatter_objects

Scatter copies of an object over the surface of another: trees on terrain, flowers in a bed, crowds on a square. Copies rest on the surface with their bottom, with random turns and sizes, and by default only where the surface is not covered by other objects and holds them up. Objects attached to the source (set_parent: a crown on a trunk, a shade on a lamp) are copied with it, so build multi-part things as a parent with children and scatter the parent. Copies share the original's meshes and are attached to a group object ('group'), which you can move or hide as one, and stay on the surface when it changes. To change the scatter itself (count, seed, spacing) use set_recipe on the group. Make the camera first: copies keep out of its way.

| Argument | Type | Required | Description |
|---|---|---|---|
| `align_to_normal` | boolean |  | Tilt copies to the surface (rocks, grass on a slope). Default false: they stand upright (trees, people). |
| `avoid_objects` | boolean or string[] |  | Skip spots where a copy's bounding box would run into another object's (a tree through a table or a wall): true for every object, a list of names (a path, a house) for only those, false for none. Default true. |
| `clear_view` | boolean |  | No copy right in front of the camera. Default true. |
| `count` | integer (1 to 5000) | yes | How many copies to place. |
| `expected_revision` | integer (at least 0) |  |  |
| `group` | string |  | Name of the group object the copies are attached to. Default: '<source> scatter'. An existing empty group is reused. |
| `hide_source` | boolean |  | Hide the original (it stays where it is). Default false. |
| `in_view` | integer (at least 0) |  | At least this many stand where the camera sees them well. Default 0: by chance, often one in ten. |
| `keep_apart` | boolean |  | Copies do not run into each other: each keeps its footprint clear of the others (trees, rocks, crates). Default true; false lets them overlap freely (grass tufts, leaves, pebbles). |
| `max_slope` | number (0 to 180) |  | Steepest surface in degrees from flat to use. Default 45: only ground-like parts; 90 includes walls; 180 everything. |
| `min_distance` | number (at least 0) |  | Least meters between copies' base points. Default 0. Those that do not fit are left out. |
| `rotation_random` | number (0 to 360) |  | Random turn about the up axis, up to this many degrees. Default 360. |
| `scale_range` | number[2] |  | [smallest, largest] size factor applied to the original's scale. Default [1, 1]. |
| `seed` | integer (at least 0) |  | Change it for a different arrangement. Default 1. |
| `source` | string or string[] | yes | The object to copy, or a list of them to mix (oak, birch and pine; three kinds of rock): the count is shared evenly, all go into one group, and later kinds keep clear of earlier copies. |
| `target` | string | yes | The object whose surface receives the copies. |
| `uncovered_only` | boolean |  | Skip spots with another object above them (under a house or a table). Default true. |

## place_along_path

Place copies of an object at even steps along a path: fence posts and rails, street lamps beside a road, trees along an avenue, stepping stones, columns around a curved colonnade, sleepers under a track. The path runs through 'points' in world meters, smoothly by default. Give 'count' (copies from end to end, the first at the start and on an open path the last at the end) or 'spacing' in meters. Each copy stands with its lowest point on the path (its origin's x and y on it) and by default turns about the vertical to face along it ('follow'): its 'forward' axis, as the source stands now, runs along the path. 'offset' moves copies sideways, to the left of the direction of travel (negative: right), for lamps beside a road given by its centre line. Objects attached to the source come with it; copies share its meshes and hang from a group object ('group') that moves or hides them as one. The original stays where it is (hide it with 'hide_source').

| Argument | Type | Required | Description |
|---|---|---|---|
| `closed` | boolean |  | The path returns to its first point (a ring of columns, a fence round a field). Default false. |
| `count` | integer (1 to 5000) |  | How many copies. Give this or 'spacing'. |
| `expected_revision` | integer (at least 0) |  |  |
| `follow` | `upright`, `tilt`, `none` |  | upright (default): turn about the vertical to face along the path; tilt: also lean with its slope and banking (rails, sleepers on a hill); none: keep the source's turn. |
| `forward` | `x`, `y`, `-x`, `-y` |  | The source's axis that runs along the path, as it stands now: the one it is long along (a rail, a bench) or faces. Default "x". |
| `group` | string |  | Name of the group object the copies hang from. Default '<source> along path'. An existing empty group is reused. |
| `hide_source` | boolean |  | Hide the original afterwards. Default false. |
| `offset` | number |  | Meters to the left of the path (negative: right). Default 0. |
| `points` | number[3][] | yes | The path, in world meters: [[x, y, z], ...]. Give ground height in z for things standing on the ground. |
| `smooth` | boolean |  | A smooth curve through the points (default true), or straight lines from point to point (false: a fence with corners). |
| `source` | string | yes | The object to copy. |
| `spacing` | number |  | Meters between copies along the path. On a closed path it is adjusted a little so the copies close the loop evenly. |

## raycast

Find the first surface along a line: what is below a point (the default direction is straight down), how high the ground or a table is at a spot, whether a path is clear, what a camera looks at. Returns the object, the point, the surface normal and the distance. The ground plane z = 0 counts where the line meets nothing else, unless 'ground' is false.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `direction` | number[3] |  | Direction [x, y, z]. Default [0, 0, -1]. |
| `ground` | boolean |  | The ground plane z = 0 counts where the line meets nothing else. Default true. |
| `ignore` | string[] |  | Objects (and their children) to look through. |
| `origin` | number[3] | yes | Start point [x, y, z]. |
| `to` | number[3] |  | Instead of a direction: look toward this point, and no farther. |

## measure

Measure between two objects (each with its children) by their bounding boxes: the gap along each world axis (negative where they overlap), the shortest distance between the boxes (0 when they touch or overlap), and the distance between their centers. Use it to check clearances and whether things touch or float.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `from` | string | yes | First object. |
| `to` | string | yes | Second object. |

## create_bones

Make a skeleton for posing and animating: bones from a head point to a tail point, in world meters, each joined to a parent bone so it turns with it (a forearm with the upper arm). Then bind one smooth mesh (a subdivided body, a tail, a snake, a tentacle) to them with bind_skin so it bends with them, or hang rigid parts on a bone with 'parts' (a head ball on the head bone, a wheel arm on a crane bone): parts are parented and turn with the bone. Pose with pose_bones. Bones are made with no rotation, so a pose of [0, 0, 45] means 45 degrees from how they were made, about the axes of their parent bone. Put joints where things bend: a bone runs from one joint to the next (upper arm from shoulder to elbow, forearm from elbow to wrist), inside the mesh. 'mirror' makes the other side too: give the left limbs (+x, names with Left, .L or _L) and the right ones are made with the names swapped. Bones are not drawn in renders.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bones` | object[] | yes | Parents before their children. |
| `expected_revision` | integer (at least 0) |  |  |
| `mirror` | boolean |  | Also make the mirror image across x = 0 of every bone off the middle, named with Left/Right, .L/.R or _L/_R swapped. Its parts are the objects with the swapped names, if they exist. |

## bind_skin

Bind meshes to bones so they bend with them, with automatic weights as Blender's: each part follows the bones nearest to it that it can reach without leaving the mesh (one leg does not pull the other), blending smoothly at the joints. The shape after its modifiers is what bends, so subdivision and bevels bend too. The mesh then follows only its bones: move the root bone to move the character. Bind with the bones in their rest pose (as made). The result counts the vertices each bone moves; a bone that moves none is outside the mesh or hidden by nearer ones. 'preserve_volume' bends with dual quaternions (Blender's Preserve Volume): twisted wrists and sharply bent elbows and knees keep their thickness instead of pinching. 'smooth' blurs the weights over the surface for softer joints (also on imported weights). On meshes already bound, 'preserve_volume' or 'smooth' alone changes just that and keeps the binding. 'unbind' frees the meshes again.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bones` | string[] |  | The bones to follow. Default every bone under 'root', or every bone in the scene. |
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  |  |
| `names` | string[] |  | Objects by name. |
| `preserve_volume` | boolean |  | Dual quaternion skinning: joints keep their volume when bent or twisted. Default false (linear, as glTF players bend). |
| `root` | string |  | A bone: it and every bone below it. |
| `smooth` | integer (0 to 20) |  | Rounds of weight smoothing over the surface (0 none, 2-5 softer joints). |
| `unbind` | boolean |  | Free the meshes from their bones; they keep their unbent shape. |

## pose_bones

Pose a skeleton: turn bones by XYZ Euler degrees from their rest pose (about their parent bone's axes, so a forearm bends the same way however the upper arm is turned), and/or let a hand or foot reach for a point or an object ('reach': the chain of bones above it turns so its tail gets there; an arm or leg is 2 bones, 'bend' says which way the elbow or knee points). Bound meshes bend and parts follow. With 'time' the pose is keyframed (as set_keyframe rotation keys) to make an animation; keys hold before the first and after the last, so key the starting pose too. Without 'time' the pose is the bones' still pose. 'rest' first puts every bone back as it was made.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `interpolation` | `smooth`, `linear`, `step`, `ease_in`, `ease_out`, `ease_in_out`, `back`, `bounce`, `elastic` |  | With 'time': how the keys move to the next one. Default smooth. |
| `pose` | object |  | Bone name -> rotation [x, y, z] in degrees from rest, e.g. {"Forearm.L": [-90, 0, 0], "Head": [0, 0, 30]}. |
| `reach` | any |  | A goal or a list of up to 8: {"bone": the last bone of the chain (a hand, a foot), "target": [x, y, z] or an object name, "chain": bones that turn (default 2: an arm or leg; 1 aims just this bone), "bend": [x, y, z] a direction for the middle joint (default: the way it bends now; a straight limb bends toward +y, backward for a figure facing -y: give [0, -1, 0] for knees), or "pole": an object the middle joint points toward}. For a reach that holds while things move (a foot planted on a moving marker) use set_ik. |
| `rest` | boolean |  | First put every bone in the scene back to its rest pose (rotation [0, 0, 0]). |
| `time` | number (at least 0) |  | Keyframe the pose at this time in seconds instead of setting the still pose. |

## set_ik

Give a bone a live reach (inverse kinematics, Blender's IK constraint): at every moment of the animation the chain of bones ending at it turns so its tail touches the target object's origin, wherever the target is then. Key or path the target (an empty-like small object, often hidden) and the limb follows: feet that stay planted while the body moves, a hand that holds a moving handle, a tail or tentacle reaching for something. 'pole' names an object the elbow or knee points toward (put one in front of each knee); without it 'bend' gives that direction, kept relative to the body so it turns with the character. keep_rotation: true keeps the bones hanging from it (the foot below a shin) turned as in the keyed pose, so a foot stays flat while the knee bends. 'influence' mixes it with the keyed pose. Bound meshes bend with it in the viewer, renders and exports (baked into the glTF's keys). remove: true takes it away.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bend` | number[3] |  | Without 'pole': the world direction the middle joints point now, e.g. [0, -1, 0] for knees of a figure facing -y. Kept relative to the body. Default: the way the limb bends in its keyed pose. |
| `bone` | string | yes | The last bone of the chain: a hand, a foot, the tip of a tail. |
| `chain` | integer (1 to 10) |  | How many bones turn, from this one up: 2 for an arm or leg (default), 1 aims just this bone, more for a spine or tail. |
| `expected_revision` | integer (at least 0) |  |  |
| `influence` | number (0 to 1) |  | 1 (default) reaches fully, 0 keeps the keyed pose, between mixes them. |
| `keep_rotation` | boolean |  | true: the bones hanging from this one (a foot below the shin, a hand below the forearm) keep the way they face in the world in the keyed pose, instead of tilting as the chain bends. Default false. |
| `pole` | string |  | An object the middle joints point toward (knee or elbow direction); it may move too. |
| `remove` | boolean |  | Take the reach away; the bones go back to their own pose and keys. |
| `target` | string |  | The object whose origin it reaches for. |

## create_clip

Make a named animation clip from keyframes, to play any number of times with play_clip: key one walk cycle (or a wave, a jump, a door swinging) once, make it a clip, then loop it, sequence it with other clips and blend between them. Takes the keys of the named objects (default: every object with keys) between start and end (default: their first and last key) and, unless keep_keys is true, moves them into the clip, so the objects stand still until the clip is played. delete: true removes a clip and its plays. Imported glTF animations are clips already. Walk and run cycles report their ground_speed (how fast their planted feet move under the body) and heading.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Take the keys of this collection's objects. |
| `delete` | boolean |  | Delete the clip 'name' and every play of it instead. |
| `end` | number (at least 0) |  | Seconds: the clip's end. Default: the last key. |
| `expected_revision` | integer (at least 0) |  |  |
| `keep_keys` | boolean |  | Leave the keys on the objects too. Default false (they move into the clip). |
| `name` | string | yes | The clip's name, e.g. "Walk". A name in use gets a suffix ("Walk.001"). |
| `names` | string[] |  | Objects whose keys go into the clip (bones of a skeleton, parts of a machine). Default: every object with keys. |
| `start` | number (at least 0) |  | Seconds: keys from here become the clip's time 0. Default: the first key. |

## play_clip

Play an animation clip (from create_clip or an imported glTF file) on the timeline: from 'start', 'repeat' times through or looped 'until' a time, at 'speed', fading in over 'blend' seconds from what played before. A walk that moves forward keeps going on each repeat. Plays without a start follow the last play on the same objects, blending in over 0.3 s, so walk, then run, then idle is three calls. pace_path: true fits a walk or run to the path its character follows (follow_path on its root bone or on what carries it): the speed is set from the clip's ground_speed so the feet do not slide, and it loops over the path's time. An object's own keys override a clip on the same channel. clear: true removes the clip's plays (all plays without 'clip'). Returns the timeline.

| Argument | Type | Required | Description |
|---|---|---|---|
| `blend` | number (at least 0) |  | Seconds to fade in from the pose before. Default 0.3 after another play, else 0. |
| `clear` | boolean |  | Remove the plays of 'clip' (or of every clip) instead. |
| `clip` | string |  | The clip's name. |
| `expected_revision` | integer (at least 0) |  |  |
| `pace_path` | boolean |  | Fit a walk or run to the path its character follows: speed from ground_speed, looping over the path's time. |
| `repeat` | number |  | Times through the clip; 2.5 stops halfway through the third. Default 1. |
| `speed` | number |  | Playback speed: 2 plays it twice as fast. Default 1. |
| `start` | number (at least 0) |  | Seconds. Default: where the last play on the clip's objects ends (0 if none). |
| `until` | number (at least 0) |  | Loop until this time (seconds) instead of giving 'repeat'. |

## set_on_click

Make something move when the user clicks it in the Shapeword window: a lid that opens, a drawer that slides out, a wheel that spins. The next click plays it backward (a full turn just plays again). Give the motion as 'turn' (around a hinge) and/or 'slide', or an existing 'clip' to play. 'names' move together, with all their children; clicking any of them or a child starts it, or with 'clicked' other objects do (a button, a handle, a light switch). The motion is kept as a clip, so play_clip shows the same in renders. Clicking only moves things in the window: the scene stays as it is. clip null takes it away.

| Argument | Type | Required | Description |
|---|---|---|---|
| `clicked` | string[] |  | Click these instead to start the motion. |
| `clip` | string or null |  | Play this clip instead of a new motion; null: a click no longer moves anything. |
| `easing` | `linear`, `ease_in`, `ease_out`, `ease_in_out`, `back`, `bounce`, `elastic` |  | Default ease_in_out. |
| `expected_revision` | integer (at least 0) |  |  |
| `names` | string[] | yes | What moves. With 'clip': what is clicked. |
| `seconds` | number (0.05 to 60) |  | How long it takes. Default 1. |
| `slide` | number[3] |  | Move by [x, y, z] meters in the world. |
| `turn` | object |  | Turn around a hinge. |

## explode_objects

Animate an exploded view: the parts of a model glide apart so that each can be seen, and with back: true together again. Name the model (any of its parts will do: all under its topmost parent, or else in its collection, are taken) or several parts. They go away from the middle, never into the ground, as location keys to play, render or export. Frame the camera for the wider model. The user can also do this just to look, without changing the scene: click a model in the Shapeword window and press E.

| Argument | Type | Required | Description |
|---|---|---|---|
| `back` | boolean |  | Put them together again after 'hold'. Default false. |
| `distance` | number (0.05 to 20) |  | How far apart: 1 (default) puts each part twice as far from the middle as it is. |
| `expected_revision` | integer (at least 0) |  |  |
| `hold` | number (0 to 300) |  | With back: seconds they stay apart. Default 1. |
| `names` | string[] | yes | One part or parent for a whole model, or the parts themselves. |
| `seconds` | number (0.05 to 60) |  | How long they take. Default 1.5. |
| `start` | number (0 to 3000) |  | Seconds on the timeline. Default 0. |

## create_shape_key

Give a mesh another shape it can blend into: a smile, a blink, a breath, a bulge, a dent, a door panel pushed in. Shape keys (Blender's name; glTF calls them morph targets) are offsets of the mesh's vertices, blended in by a weight (set_shape_key; 1 is the whole shape, 0.5 half, keys add up) that can be keyed and played in clips. Make one from deformer modifiers (from_modifiers: add a displace, bend, twist or taper modifier, then turn it into a key: the modifier is set to do nothing and the key, at weight 1, keeps the look), from another object with the same vertices (from_object: a duplicate reshaped with edit_faces move or scale, or any change that keeps the vertex count), or by pulling the surface near a point (pull: a soft bulge or dent, like Blender's proportional editing). Keys are made for the shape after the modifiers and before bones bend it, so they work on skinned characters too. delete: true removes a key.

| Argument | Type | Required | Description |
|---|---|---|---|
| `delete` | boolean |  | Remove the key 'key' instead, with its keyframes. |
| `expected_revision` | integer (at least 0) |  |  |
| `from_modifiers` | string[] |  | Deformer modifiers (bend, twist, taper, displace; by name, as get_scene lists them) whose change becomes the key; they stay, set to do nothing. |
| `from_object` | string |  | Another mesh with the same number of vertices: its shape (in its own space, as Blender's Join as Shapes) is the key. |
| `key` | string | yes | The shape key's name, e.g. "Smile". An existing key of that name is replaced. |
| `name` | string | yes | The mesh. |
| `pull` | object |  | Move the surface near a point: vertices at 'at' move by 'by', those further away less, those beyond 'radius' not at all. |
| `value` | number (-10 to 10) |  | The key's weight to start with. Default 1 from_modifiers (the object looks the same), else 0. |

## set_shape_key

Set how much of each shape key a mesh shows: 0 none, 1 the whole shape (a full smile), 0.5 half; keys add up, and values beyond 0..1 exaggerate or reverse a shape. With 'time' the weights are keyframed instead (like set_keyframe), to make a blink, lip sync or a breathing chest; such keys go into clips with create_clip. Without 'time' they are the weights the mesh rests with. remove_keys deletes the keyframes of those keys.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `interpolation` | `smooth`, `linear`, `step`, `ease_in`, `ease_out`, `ease_in_out`, `back`, `bounce`, `elastic` |  | With 'time': how the weights move to the next key. Default smooth. |
| `name` | string | yes | The mesh. |
| `remove_keys` | string[] |  | Delete the keyframes of these shape keys. |
| `time` | number (at least 0) |  | Keyframe the weights at this time in seconds. |
| `values` | object |  | Key name -> weight, e.g. {"Smile": 1, "Blink": 0}. |

## simulate_cloth

Make objects cloth and let them fall, drape and fold over everything else: a tablecloth, a curtain (pin 'top'), a flag (pin the side at the pole, add wind). Start from a plane or a few planes placed above or where they hang (a curtain: a plane stood upright); the mesh is refined to 'resolution' first, so a plain plane is fine. fabric sets weight and stiffness like Blender's presets: silk flows, cotton (default) drapes, denim and leather fold in wide stiff curves, rubber is heavy and springy. Everything else visible holds it up as its exact shape, as does the ground. Whatever moves in the scene from 'start' on (animated, on a path, playing clips, or bent by its bones: a walking character, a swinging door) moves through the cloth and drags it along. 'pin_to' holds the pinned vertices on an object and carries them with it: a cape (a plane behind a character, its top at the shoulders) with pin 'top' and pin_to the character follows the walk (parent the cape to the character first, so it starts on its back wherever the walk has taken it at 'start'); without 'pin', the vertices touching the object are held. The objects end up draped (their modifiers applied); animate: true instead records the motion as shape keys from 'start' to play, render or export.

| Argument | Type | Required | Description |
|---|---|---|---|
| `animate` | boolean |  | Record the motion as shape keys from 'start' instead of just ending up draped. Default false. |
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  |  |
| `fabric` | `cotton`, `silk`, `denim`, `leather`, `rubber` |  | What the cloth is like. Default cotton. |
| `fps` | number (1 to 60) |  | With animate: recorded shapes per second. Default 24. |
| `friction` | number (0 to 2) |  | How much it grips what it lies on: 0 slides off, 0.5 (default), 1 sticks. |
| `ground` | boolean |  | The ground plane z = 0 catches it. Default true. |
| `names` | string[] |  | Objects by name. |
| `pin` | `top`, `bottom`, `+x`, `-x`, `+y`, `-y` |  | Hold one side of each cloth where it is: 'top' for a curtain on its rail or a towel on a hook, the side at the pole for a flag. Default none. |
| `pin_to` | string |  | An object the pinned vertices hold on to and move with (a character for a cape or a skirt's waist, a moving pole for a flag). With 'pin', that side stays where it is beside the nearest part of it and moves with that part; without, every vertex within 'resolution' of it is held. |
| `resolution` | number (0.005 to 1) |  | Spacing of the cloth's vertices in meters: smaller folds finer and takes longer. Default: about 5,000 vertices over all the cloths (a 2 m tablecloth: 3 cm). |
| `self_collision` | boolean |  | Folds keep apart instead of passing through each other. Default true. |
| `start` | number (at least 0) |  | When the simulation begins on the scene's timeline, in seconds: animated objects are where they are then, and move on from there. With animate, the recorded motion starts there. Default 0. |
| `thickness` | number (0.001 to 0.1) |  | How far it stays from what it lies on, in meters. Default 0.008. |
| `time` | number (0.1 to 30) |  | Seconds simulated at most; without wind it stops sooner once the cloth is still. Default 8. |
| `wind` | number[3] |  | Wind in meters per second, with gusts, e.g. [6, 0, 0]: a flag streams and ripples in 4-10. |

## set_recipe

Change how an object was made and rebuild it in place: a table's dimensions, a box's bevel, a text's words, a tree's seed, a vase's profile. Use this instead of scaling (which stretches details) or deleting and making it again: its name, placement, material, modifiers, animation and children stay, and edit_faces changes are made again on the new shape. On the group of scatter_objects' copies it scatters them again. Works on anything a create tool made; get_scene with 'names' shows each object's recipe. What it stands on and what stands on it (place_on, set_relations) stays true; other shapes centered on their location grow both ways.

| Argument | Type | Required | Description |
|---|---|---|---|
| `arguments` | object | yes | Only the arguments to change, as its create tool takes them, e.g. {"dimensions": [1.6, 0.9, 0.95]}; null puts one back to its default. Not placement (set_transform) or, for shapes, material (set_material). |
| `expected_revision` | integer (at least 0) |  |  |
| `name` | string | yes | Object to rebuild. |

## set_relations

Say where objects stand relative to others, instead of giving coordinates, and keep it true: a vase on a table, a sofa against a wall, a lamp beside the sofa, a chair facing the desk. When the other object moves, turns or changes size, they follow. Give several at once as long as each decides something else: 'on' the height (with 'at' also where on it), 'against' and 'beside' one horizontal axis, 'between' x and y, 'facing' the turn about Z; the rest stays as it is. Given ones replace those of the same kind. place_on, align_objects with 'to' and distribute_objects with 'gap' set relations too. set_transform on something a relation decides ends that relation; get_scene with 'names' shows them. Over time, in animations, use set_parent instead.

| Argument | Type | Required | Description |
|---|---|---|---|
| `against` | any |  | Touch this object's surface from the side: a name, {"object", "side", "gap"}, or two of them for a corner. side is which side of it they stand on: "+x", "-x", "+y", "-y" (default: the one they are on). |
| `at` | any |  | Where on it: [x, y] as fractions of its top ([0.5, 0.5] the middle, [0, 0] its left front corner), or "+x", "-x", "+y", "-y" flush with that edge. With 'inside': [x, y, z], z the height to settle down from. Default: where they are; inside, the middle. |
| `beside` | any |  | Next to this object's box and centered on it: a name or {"object", "side", "gap", "centered"}. |
| `between` | string[2] |  | Between the middles of two objects, seen from above. |
| `elevation` | number |  | With 'frames': degrees above level it looks down from. Default: as it stands. |
| `expected_revision` | integer (at least 0) |  |  |
| `facing` | string |  | Turn about Z so their front (-Y, see track_object) faces this object. |
| `frames` | string[] |  | A camera: stand where all of these fill its picture, and keep it so when they move or change. |
| `from` | any |  | With 'frames', the side it looks from: front (-Y), back, left, right, or a direction [x, y]. Default: the side it is on. |
| `gap` | number |  | Meters kept clear of what they are on or inside. Default 0. For a camera or light, its height above it: needed. |
| `inside` | string |  | Rest within this object: liquid in a glass, a book on a shelf of a bookcase. |
| `margin` | number (0 to 0.45) |  | With 'frames': the share of the picture kept free on each side. Default 0.08. |
| `names` | string[] | yes | Objects to place; each gets the same relations. |
| `nudge` | number[3] |  | Meters off from where the relations put them, in the world. |
| `on` | string |  | Rest on top of this object, or "ground" for z = 0. Beside it, they are first moved over its middle. |
| `remove` | `on`, `inside`, `against`, `beside`, `between`, `aligned`, `facing`, `frames`, `settle`, `all`[] |  | Relations to end; they stay where they are. |
| `settle` | boolean |  | Fall from where it is and come to rest, as drop_objects does; it and what fell with it fall again when what they lie in changes. false ends it. |
| `t` | number (0 to 1) |  | With 'between': 0 at the first, 1 at the second. Default 0.5. |
| `tilt` | boolean |  | Lean with the surface under them (rocks on a slope). Default false. |

## apply_scene

Build or change any part of the scene in one call by describing it: every object by name with how it is made, its material and what it stands on, against or beside. New names are created, existing ones get only the fields you give, null deletes. This is the main tool: put a whole room or product in one call, and later changes too ({"Table": {"make": {"dimensions": [1.6, 0.9, 0.95]}}} makes the table taller and everything on it follows). All or nothing, one undo step. The result gives where each object came to stand, a picture through the scene's camera, and check_scene's warnings: no capture_view or check_scene is needed after it.
Say rules instead of listing things: entries can repeat, any value can be a formula, and parts are made once and used many times. Use this wherever things repeat, vary or are computed (books that fill a shelf, fringe, windows, slats, spokes, gear teeth, folds of cloth): thousands of small objects are fine, and a few lines give the detail that makes a scene believable. The arguments 'vars' and 'parts' say how.
An entry's fields:
make: the kind and its create tool's arguments: {"shape": "box", "dimensions": [x, y, z], "bevel": 0.01} (create_primitive), {"furniture": "table", ...}, {"extrusion": points, "height": 1}, {"lathe": profile}, {"tube": points, "radius": 0.02}, {"text": "HELLO", "size": 0.3}, {"tree": "pine", "height": 5}, {"rock": size}, {"backdrop": width}, or {"copy": "Chair"} for another like it. On an existing object only the arguments given change, and the kind can be left out.
light, camera: instead of make, create_light's or create_camera's settings: {"light": {"type": "area", "power": 60}}; aim with look_at.
material: a preset name, or set_material's fields with 'preset'; only the fields given change.
on, at, inside, against, beside, between, facing, tilt, gap, nudge: as in set_relations; they give the height, so say "on" for everything that rests on something ("ground" for z = 0) and leave z out of location: [x, y]. A camera or light goes on something with gap, its height above it.
settle: true lets it fall from its location and come to rest, again whenever what it fell into or onto changes (fruit in a bowl, a heap of books).
frames (cameras): [names] to fill the picture with, now and after changes; with from (front, back, left, right or [x, y]), elevation in degrees and margin. Then give no location or look_at.
make {"scatter": "Tree" or [several], "over": "Hill", "count": 200, ...} (scatter_objects' arguments): the entry is the group of all copies; change count, seed or spacing there and they are scattered again; copies follow changes of the source.
location, rotation, scale: as in set_transform, for what no relation decides; relative to 'parent' if it has one. A tube's or loft's location moves its points as you wrote them, so a part's points can be given in its parent's space (a stem from inside its vase, a handle from its cup's wall) with no location at all.
modifiers: the whole list, each with its type and add_modifier's settings. edits: the whole list of edit_faces' arguments, with places as if the object stood unturned at the origin.
parent, collection, visible; animation: {"keys": [set_keyframe's arguments], "path": follow_path's, "track": name}.

| Argument | Type | Required | Description |
|---|---|---|---|
| `again` | integer (at least 1) |  | After a rejected call: the number its description was kept as. Then give only what to correct in it; null takes a field or object out. |
| `capture` | boolean or object |  | The picture: capture_view's arguments, e.g. {"view": "perspective", "focus": ["Desk"]}; false for none. Default: the scene's camera, or perspective. |
| `clips` | object |  | Animation clips by name: {"Wave": {"length": 1, "tracks": {"Arm": [{"time": 0, "rotation": [0, 0, 0]}, {"time": 0.5, "rotation": [0, 40, 0]}]}, "plays": [{"start": 0, "repeat": 4}]}}. A key takes time (from the clip's start), location, rotation, scale, shapes and interpolation. null deletes a clip. |
| `dry_run` | boolean |  | Work it out and report without changing the scene. Default false. |
| `environment` | object |  | set_environment's settings to change. |
| `expected_revision` | integer (at least 0) |  |  |
| `mode` | `merge`, `replace` |  | merge (default) changes only what is listed. replace makes the scene exactly this document: objects not listed are deleted, fields not given go back to their default. |
| `objects` | object |  | Entries by name, e.g. {"Floor": {"make": {"shape": "box", "dimensions": [5, 4, 0.1]}, "material": "oak", "location": [0, 0, -0.05]}, "Table": {"make": {"furniture": "table"}, "material": "walnut", "on": "Floor", "location": [0, 1]}, "Vase": {"make": {"lathe": [[0, 0], [0.05, 0], [0.07, 0.1], [0.03, 0.22]]}, "material": {"color": "#2f5d8a", "roughness": 0.2}, "on": "Table", "at": [0.3, 0.5]}, "Old chair": null}. |
| `parts` | object |  | Things made once and used many times, with parameters: {"House": {"params": {"floors": 5, "color": "#aa6655"}, "let": {"h": "=floors*3"}, "main": "Body", "objects": {"Body": {"make": {"shape": "box", "dimensions": [8, 6, "=h"]}, "material": {"color": "=color"}}, "Window {f} {c}": {"repeat": {"f": "=floors", "c": 3}, "make": ..., "location": ["=(c-1)*2.4", -3, "=f*3+1.6-h/2"]}}}}. Use one as an entry of 'objects': "House 1": {"part": "House", "floors": 6, "location": [0, 8], "on": "ground", "rotation": [0, 0, 90]}, also with repeat. The part's main object gets the entry's name, location, relations and other fields. The rest are its children, called "House 1 Window 0 2", with their location relative to its origin (a box's is its center, an extrusion's its underside). Inside a part, objects call each other by their short names, and may be parts themselves. rand differs from one use to the next. Later: {"House 1": {"floors": 7}} changes only that house, {"parts": {"House": {"params": {"floors": 7}}}} all that do not say otherwise. Formulas and repeats: see 'vars'. |
| `vars` | object |  | Named values for formulas, e.g. {"storey": 3, "h": "=storey*5", "w(i)": "=rand(0.02, 0.045, i)"}; "w(i)" is a function. Change one later and all that uses it follows; null removes it. Formulas: any value anywhere in 'objects' that starts with "=": "location": ["=i*0.3", 0, "=h/2"]; {expr} works inside names and other text ({{ and }} are braces). Python-like: + - * / // % **, comparisons, a if c else b, lists, [f(t) for t in range(n)], sin cos tan (radians) atan2 hypot sqrt abs min max sum len range round floor ceil int clamp(x,lo,hi) lerp(a,b,t) mix("#a00000", "#0000a0", t) pi tau, rand(lo, hi, keys...) and choice(list, keys...): the same keys give the same value, no keys a new one for each object. A formula can give a whole list, such as an outline: {"extrusion": "=[[r(t)*cos(t*tau/n), r(t)*sin(t*tau/n)] for t in range(n)]", "height": 0.02}. Repeats: "Book {k} {i}": {"repeat": {"k": 5, "i": "=n[k]"}, "let": {"x": "=sum([w(j) for j in range(i)])"}, "if": "=x < 0.9", "make": ..., "location": ...} in 'objects' makes one object for each turn. Each value of repeat is a count (from 0), a list or a formula; one may use the others. let names values for this entry, if leaves some out. Later {"Book {k} {i}": {"material": ...}} changes all books, null deletes them, and only what differs is changed. Answers and get_scene_document name a repeat once, for all of its objects; other tools take that name in 'names' too. |

## get_scene_document

Read the scene, or some objects, as the document apply_scene takes: how each thing is made, its material and what it stands on. Change what you want and give only that to apply_scene.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Only the objects in this collection. |
| `names` | string[] |  | Only these objects. |
| `solved` | boolean |  | Also where each came to stand, in the world: location and box (min, max). Default false. |

## present_model

Turn a 3D print design into finished pictures in one call: a 3MF or STL file from Claude's 3D Builds, a slicer or CAD, or objects already in the scene. It gives the parts a printed look with visible layers, stands the model at its true size in a studio, on a desk, on a shelf or against a wall, lights it, and sets up cameras for a main picture, a close-up, a turntable and, with several parts, an exploded view. Without 'folder' it returns a quick look; with 'folder' it saves the finished main picture and close-up there, in about a minute. 'pictures' asks for the videos too; each can take several minutes, so look at one with "draft": true first. Call it again to change the setting, filament or shape: the old stage is replaced and the model kept. With the path of a new version of the same file the new design takes the old one's place. Other objects in the scene are hidden, not deleted. Everything it adds is ordinary objects in the collection 'Presentation', to adjust as you like.

| Argument | Type | Required | Description |
|---|---|---|---|
| `background` | string |  | sRGB hex color of the backdrop or wall. |
| `color` | string |  | sRGB hex color for all of it. Default: the colors it has. |
| `device` | `cpu`, `gpu`, `auto` |  | Where to render, as in render_image. Default cpu; gpu is usually much faster for the videos. |
| `draft` | boolean |  | With 'folder': small, grainy and quick versions, videos at 12 frames per second, to check framing and motion before the finished ones. Default false. |
| `expected_revision` | integer (at least 0) |  |  |
| `filament` | `pla`, `matte_pla`, `silk_pla`, `petg`, `clear_petg`, `none` |  | What it looks printed in, keeping the parts' colors; the layers go up the way the file has it. none keeps the materials as they are. Default: pla for a file, none for objects in the scene. |
| `folder` | string |  | Render the finished pictures and videos into this folder (made if needed). |
| `names` | string[] |  | Objects in the scene to present, instead of a file. |
| `overwrite` | boolean |  | Replace files already in 'folder'. Default false. |
| `path` | string |  | The model's file: .3mf, .stl, .obj or .ply. Without it: 'names', what was presented last, or else all visible objects. |
| `pictures` | `picture`, `closeup`, `turntable`, `exploded`[] |  | With 'folder': which to render. Default: picture and closeup. turntable (4 s) and exploded (3.5 s) are videos and take minutes. |
| `preview` | boolean |  | Without 'folder': return a quick picture. Default true. |
| `rotation` | number[3] |  | [x, y, z] degrees to turn the model from how the file has it: a hook printed on its side stands up with [90, 0, 0]. Its front is -Y. Default: as it was, and then the result may have a suggested_rotation to give here. |
| `samples` | integer (1 to 4096) |  | With 'folder': samples per pixel. Default 64 for pictures, 16 for videos. |
| `scale` | number |  | With 'path': meters per unit of the file, as in import_mesh, if the size comes out wrong. |
| `setting` | `studio`, `desk`, `shelf`, `wall` |  | Where it is shown: studio (default), a seamless backdrop; desk, beside a mug and a notebook; shelf, beside books; wall, hung with its back (+Y) to a wall. |
| `shape` | `landscape`, `wide`, `square`, `portrait` |  | Of the pictures: landscape 4:3 (default), wide 16:9, square or portrait 3:4. |

## tool_help

The full description and arguments of tools, before you use one whose arguments you do not know, and guides by topic. The tool list says only what each tool is for. Ask for all you will need in one call. Without arguments: every tool in a line, and the topics.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `tools` | string[] |  | Tool names, e.g. ["edit_faces", "set_keyframe"]. apply_scene's 'make', 'modifiers' and 'keys' take these tools' arguments too. |
| `topics` | `ready_made`, `modeling`, `materials`, `glass_and_glow`, `volumes`, `images`, `light_and_camera`, `animation`, `bodies`, `characters`, `clips`, `shape_keys`, `layout`, `checking`, `structure`, `saving`, `final_images`, `large_scenes`, `several_agents`[] |  | Guides: how to go about it, and with which tools. |

## undo

Undo the most recent scene changes. Use it to back out of a change that did not look right.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `steps` | integer (at least 1) |  | How many changes to step through. Default 1. |

## redo

Redo changes that were undone. Only possible until a new change is made.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `steps` | integer (at least 1) |  | How many changes to step through. Default 1. |

## run_tools

Run many tool calls in one call: use it whenever you already know the next several steps (all the furniture of a room, a set of lights, building something and then looking at it). Steps run in order and later ones can use objects that earlier ones made, by the names you gave them. All tools and argument names are checked before anything runs. If a step fails the rest are not run, the steps before it stay, and the result says which one failed: fix it and continue from there. The whole call is one undo step. The result is short: each step's object names and notes, every warning once, and only the last picture, so end with one capture_view.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  |  |
| `steps` | object[] | yes | The calls, e.g. [{"tool": "create_furniture", "arguments": {"kind": "table", "name": "Desk"}}, {"tool": "capture_view"}]. Any tool but run_tools, undo and redo. |

## capture_view

Render the scene to an image so you can see it. 'current' shows the scene from a three-quarter view above (or, when Shapeword was started with its own window, what that window shows); the other views look from that side and frame the whole scene, or only the 'focus' objects. Front looks along +Y, right looks along -X, top looks down. 'camera' renders through the scene's active camera (or the one named in 'camera') as a final image, without the grid and the markers that show lights and cameras. 'time' shows a moment of the animation (default: the scene's time, see set_time). 'shading' wireframe or xray shows the edges of the meshes, or sees through the surfaces. Frames: frame_start (and frame_end, default the end of the animation) with a 'path' ending in .mp4 or .gif save a quick preview of the animation drawn this way, in seconds where render_image takes minutes, to check timing and motion before the final render; it returns a contact sheet of up to 16 frames.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `camera` | string |  | Render through this camera object (implies view "camera"). |
| `focus` | string[] |  | Names of objects to zoom in on (framed from the chosen view) instead of the whole scene. Use it to inspect details. |
| `fps` | number (1 to 240) |  | Frames per second of the preview. Default 24. |
| `frame_end` | integer (at least 0) |  | The preview's last frame, inclusive. Default: the end of the animation. At most 1000 frames. |
| `frame_start` | integer (at least 0) |  | Preview the animation from this frame (time = frame / fps) into the video or GIF at 'path'. |
| `height` | integer (64 to 2048) |  | Image height in pixels. Default 768. |
| `overwrite` | boolean |  | Replace an existing file at 'path'. Default false. |
| `path` | string |  | Frames: the preview file, ending in .mp4 (H.264 video) or .gif. |
| `shading` | `solid`, `wireframe`, `xray` |  | solid (default): lit surfaces. wireframe: only the edges, those behind surfaces faint, to check how a mesh is built (where it is dense, where a bevel or subdivision went). xray: surfaces see-through with every edge over them, to find what is hidden inside or behind something. |
| `time` | number (at least 0) |  | Seconds into the animation to show. Default: the scene's time. |
| `view` | `current`, `perspective`, `front`, `back`, `left`, `right`, `top`, `bottom`, `camera` |  | Viewpoint. Default "current". |
| `width` | integer (64 to 2048) |  | Image width in pixels. Default 1024. |

## get_pointed

What the user points at: what they clicked in the Shapeword window, for words such as "this", "that one" or "here". Gives each object's name with what it is part of, the point clicked in world coordinates, which side it is on and the surface's direction there, the first clicked first; a click beside every object is a point on the ground. The points follow the objects when these move. Use the name for "make this taller" and the point for "put a lamp here". What is pointed at stays until the user clicks something else, so look at seconds_ago when it may be old.

Read-only: it does not change the scene.

No arguments.

## queue_render

Queue a render to be made when nobody uses the computer: large pictures, many samples and animations, for "render this tonight". Keeps a copy of the scene as it is now, so the work can go on, and returns at once. By default it starts when keyboard and mouse have rested for 10 minutes and the computer is plugged in, pauses as soon as somebody is back, and goes on when they leave again; the AI app may be closed. 'render' takes render_image's arguments with a 'path' to save to; max_seconds may be up to 36000 here (default 3600, for each picture) and device is auto unless given (cpu with now). Look at a small render_image first: a mistake shows only in the morning. See how far it is, the finished picture, or stop it with render_queue. The computer must stay on (the queue keeps it from falling asleep only while it renders); after a restart it goes on when an AI app starts Shapeword or its window is opened.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `after` | string |  | Not before this time of day on the user's clock, "22:00". |
| `name` | string |  | What to call it in the list. Default: the file's name. |
| `render` | object | yes | render_image's arguments, such as {"path": "renders/final.png", "width": 3840, "height": 2160, "samples": 512} or {"path": "renders/walk_####.png", "frame_start": 0, "frame_end": 239, "video": true}. |
| `unused_minutes` | number (1 to 240) |  | How long nobody must have touched keyboard and mouse. Default 10. |
| `when` | `unused`, `now` |  | unused (default): while nobody uses the computer. now: at once, in the background, also while it is used and on battery. |

## render_queue

The renders queued with queue_render: which wait and for what, how far the one being made is, and which are done and where they are. 'show' returns a finished one's picture (an animation's contact sheet); 'cancel' stops one or all that are not finished. The user sees the same list in the Shapeword window.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `cancel` | any |  | The number of a render to stop and take out, or "all". |
| `show` | integer (at least 1) |  | The number of a finished render, to look at it. |
