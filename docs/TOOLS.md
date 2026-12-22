# Shapeword tool reference

The MCP tools of Shapeword 1.33.0, generated with `shapeword --tool-docs`: do not edit by hand.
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
- [create_text](#create_text)
- [list_fonts](#list_fonts)
- [boolean](#boolean)
- [array_object](#array_object)
- [mirror_object](#mirror_object)
- [import_gltf](#import_gltf)
- [export_gltf](#export_gltf)
- [export_mesh](#export_mesh)
- [import_mesh](#import_mesh)
- [edit_faces](#edit_faces)
- [sculpt](#sculpt)
- [create_tree](#create_tree)
- [create_rock](#create_rock)
- [create_furniture](#create_furniture)
- [create_backdrop](#create_backdrop)
- [grow_hair](#grow_hair)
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
- [create_shape_key](#create_shape_key)
- [set_shape_key](#set_shape_key)
- [simulate_cloth](#simulate_cloth)
- [undo](#undo)
- [redo](#redo)
- [capture_view](#capture_view)

## check_scene

Look for mistakes that are hard to see: faces of two objects in the same plane (they flicker, 'z-fighting', in viewers and in Blender), objects floating a little above what they should stand on, objects hidden completely inside others or partly buried under terrain, lights and cameras inside objects (a lamp inside an opaque shade or bulb gives no light), glass without thickness, two objects that run deep into each other ('intersecting'), something standing on legs or a base that would tip over ('tips_over'), and an active camera whose view is mostly filled by one object right in front of it. Each issue names the objects and how to fix it. capture_view, render_image and export_gltf report these as warnings too; call this after building a scene, or to see the full list.

Read-only: it does not change the scene.

No arguments.

## get_scene

List every object in the scene with its name, kind, location, rotation, scale, material and world-space dimensions, plus the bounds of the whole scene. Call this first to see what exists, and whenever you need exact positions or sizes. In large scenes list only what you need: 'collection', 'names' or 'parent' (an object's children) filter the list, and 'summary' gives just counts by collection, kind and group. Without a filter at most 150 objects are listed.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | List only the objects in this collection. |
| `names` | string[] |  | List only these objects. |
| `parent` | string |  | List only this object's children. |
| `summary` | boolean |  | Counts only, no object details. Default false. |

## create_primitive

Add a primitive shape to the scene. Shapes are centered on their location and use Blender's default sizes: cube and plane size 2 (so a default cube spans -1..1), sphere radius 1, cylinder and cone radius 1 and depth 2 along Z, torus major radius 1 and minor radius 0.25 lying in the XY plane. A box has separate X, Y and Z dimensions and can have rounded edges (bevel), which looks far more realistic for furniture, devices and buildings than a sharp cube. To rest a shape on the ground (z = 0), set its z location to half its height. Pass only the size arguments that belong to the chosen shape. Returns the created object; its name may get a suffix such as .001 if the name is taken.

| Argument | Type | Required | Description |
|---|---|---|---|
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bevel` | number |  | box: radius of the rounded edges in meters, at most half the smallest dimension. Default 0 (sharp). |
| `bevel_segments` | integer |  | box: smoothness of the rounding, 1 gives a chamfer. Default 4. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat). |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `depth` | number |  | cylinder, cone: height along Z in meters. Default 2. |
| `dimensions` | number[3] |  | box: [x, y, z] size in meters. Default [2, 2, 2]. |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `major_radius` | number |  | torus: distance from center to tube center. Default 1. |
| `major_segments` | integer |  | torus: divisions around the ring. Default 48. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `minor_radius` | number |  | torus: tube radius. Default 0.25. |
| `minor_segments` | integer |  | torus: divisions around the tube. Default 12. |
| `name` | string |  | Object name. Defaults to the shape name, e.g. "Cube". |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `marble`, `noise` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is boards with their grain along the object's longer horizontal side (4 boards across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors. Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.5 for wood, giving 12.5 cm floorboards; 2 for a tabletop or furniture made of wide boards; 0.25 for bricks). Default 0.5. |
| `radius` | number |  | uv_sphere, cylinder, cone: radius in meters. Default 1. |
| `rings` | integer |  | uv_sphere: divisions from pole to pole. Default 16. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `roughness` | number (0 to 1) |  | 0 = mirror-smooth, 1 = fully matte. Default 0.5. |
| `roughness_map` | string |  | PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. "none" removes it. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `second_uv` | `image`, `normal`, `roughness`, `metallic`, `occlusion`, `emission`[] |  | The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves. |
| `segments` | integer |  | uv_sphere, cylinder, cone: divisions around Z. Default 32. |
| `shape` | `box`, `cube`, `plane`, `uv_sphere`, `cylinder`, `cone`, `torus` | yes |  |
| `size` | number |  | cube, plane: edge length in meters. Default 2. |
| `smooth_angle` | number (0 to 180) |  | Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading. |
| `subsurface` | number (0 to 1) |  | Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image. |
| `subsurface_radius` | number |  | With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05. |
| `transmission` | number (0 to 1) |  | Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between. |
| `volume_anisotropy` | number (-0.95 to 0.95) |  | With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back. |
| `volume_density` | number (0 to 1000) |  | Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape. |
| `volume_noise` | number (0 to 1) |  | With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up. |
| `volume_noise_size` | number |  | With volume_noise: the size of a puff in meters. Default 1. |

## set_transform

Set an object's location, rotation and/or scale. Values are absolute, not relative; arguments you leave out keep their current value. Aim lights and cameras with 'look_at'.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string | yes | Name of the object to change. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |

## set_material

Set the surface of one or more objects: base color, roughness, metallic, a pattern (wood, marble, bricks, tiles, checker, stripes, noise), a glow (emission) and/or glass (transmission, ior). Arguments you leave out keep their current value. Typical values: polished metal roughness 0.2 metallic 1; brushed metal 0.4 / 1; glossy plastic or paint 0.25 / 0; wood 0.6 / 0; rubber or fabric 0.9 / 0; clear glass transmission 1 roughness 0.02 ior 1.5; water transmission 1 ior 1.33; a light panel emission '#FFF4E0' emission_strength 10. volume_density turns an object into smoke, a cloud, mist or fire (a ball with volume_noise 1 is a cloud), or with transmission into glass filled with a tinted liquid.

| Argument | Type | Required | Description |
|---|---|---|---|
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat). |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `names` | string[] | yes | Names of the objects to change. |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `marble`, `noise` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is boards with their grain along the object's longer horizontal side (4 boards across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors. Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.5 for wood, giving 12.5 cm floorboards; 2 for a tabletop or furniture made of wide boards; 0.25 for bricks). Default 0.5. |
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

Open a material as a node graph to change and give back with set_material 'graph': an object's (name) or a preset's (material: brick, oak, marble, ...). Every preset is a graph you can start from. A graph is {"coordinates": box|object|world|uv, "scale": meters per repeat (box), "nodes": {name: {"type": ..., inputs}}, "output": {...}}. box (default) lays the graph on each side of the object as patterns are, tiling every 'scale' meters (noise, voronoi and patterns tile with it); object and world are positions in meters (object moves with it); uv the mesh's own texture coordinates. A node input is a number, a color ("#rrggbb" or linear [r, g, b]) or another node's name, "node" for its first output or "node.output"; a vector input left out reads the coordinates. Outputs: base_color, roughness, metallic, bump (a height 0..1: 1 top, 0 grooves) with bump_depth in meters, emission (times emission_strength), alpha (with alpha_mode mask or blend); as plain numbers also transmission, ior, subsurface, subsurface_radius. Example, weathered stone: {"coordinates": "object", "nodes": {"n": {"type": "noise", "scale": 3, "detail": 5}, "c": {"type": "color_ramp", "fac": "n", "stops": [[0.35, "#4a4640"], [0.65, "#a09a90"]]}}, "output": {"base_color": "c", "roughness": 0.8, "bump": "n", "bump_depth": 0.004}}. Nodes:
- coordinates: the point being shaded: the graph's own coordinates, the object's frame and the world's in meters, the world normal, the mesh's uv. Outputs: coordinates, object, world, normal, uv.
- value: a number. Inputs: value. Outputs: value.
- color: a color. Inputs: color. Outputs: color.
- noise: fractal Perlin noise 0..1 (fac) and three of it as a color; scale = features per unit, detail = octaves (0..15), roughness = each octave's strength. Inputs: vector, scale, detail, roughness, distortion. seed: a whole number. Outputs: fac, color.
- voronoi: cells: distance to the nearest cell's point (or the second nearest, or to the edge between them) and a random color per cell. Inputs: vector, scale, randomness. feature: f1|f2|edge. seed: a whole number. Outputs: distance, color.
- wave: bands or rings, `scale` per unit, wavered by noise (distortion). Inputs: vector, scale, distortion, detail. kind: bands|rings. axis: x|y|z|diagonal. profile: sine|saw|triangle. Outputs: fac.
- gradient: 0..1 along an axis: linear, quadratic, easing, diagonal, spherical (1 at the origin to 0 at 1 m) or radial (around the axis). Inputs: vector. kind: linear|quadratic|easing|diagonal|spherical|radial. axis: x|y|z. Outputs: fac.
- checker: a 3D checkerboard, `scale` squares per unit. Inputs: vector, scale, color1, color2. Outputs: color, fac.
- pattern: the material patterns, one repeat per unit (x, y of the vector): color1 the main color, color2 the mortar, grout, grain or veins; height 1 on top, 0 in the grooves. Inputs: vector, scale, color1, color2. pattern: bricks|tiles|wood|marble|noise|checker|stripes. Outputs: color, height.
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | Current name. |
| `new_name` | string | yes | New name. |

## duplicate_object

Copy an object, including its shape, transform and color. Optionally place the copy with location, rotation or scale (absolute values). Use it for repeated parts such as table legs.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `name` | string | yes | Name of the object to copy. |
| `new_name` | string |  | Name for the copy. Defaults to the original name plus a suffix like .001. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |

## set_collection

Put objects into a named collection to organize the scene ("Furniture", "Trees", "Walls"), or take them out with an empty name. An object is in at most one collection. Collections are separate from parenting: they do not move anything. Other commands take 'collection' to act on all of its objects: set_visibility, delete_objects, export_gltf and get_scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string | yes | The collection's name; empty to take them out of any. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `names` | string[] | yes | Objects to move into the collection. |
| `with_children` | boolean |  | Also put their children (and theirs) in it. Default true. |

## set_parent

Attach objects to a parent so they move, turn, scale and animate with it: a shade on its lamp, wheels on a car, a camera on a moving rig, everything on a table. By default the children stay where they are. Afterwards a child's location, rotation and scale are relative to its parent (get_scene also shows its world_location); a child at location [0, 0, 1] sits 1 m above its parent's origin, along the parent's own up axis. 'parent' null detaches them, keeping their place. Deleting a parent keeps its children where they are.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `keep_transform` | boolean |  | true (default): keep the children's place in the world. false: keep their location, rotation and scale values, now taken relative to the parent. |
| `names` | string[] | yes | The objects to attach (or detach). |
| `parent` | string or null | yes | The new parent's name, or null for none. |

## delete_objects

Delete objects by name, or a whole collection. Nothing is deleted if any name is wrong.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `names` | string[] |  | Objects by name. |

## clear_scene

Delete every object to start over. Can be undone.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |

## create_extrusion

Create a solid by extruding a flat outline straight up along Z, like a cookie cutter: use it for custom profiles such as L-shaped walls, letters, gears, brackets or floor plans. The outline is a list of [x, y] points in meters forming a simple polygon (it must not cross itself; either winding works; do not repeat the first point at the end). The solid is centered on z = 0 in its own space, so set the z location to half the height to rest it on the ground. Sharp corners stay crisp. 'holes' cuts outlines through it: a washer, a picture frame, a gear's bore, a wall with window openings.

| Argument | Type | Required | Description |
|---|---|---|---|
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bevel` | number |  | Rounds the top and bottom edges by this many meters, like Blender's bevel depth (the sides keep the outline; at most half the height; less is used where the outline is too thin). Default 0 (sharp). |
| `bevel_segments` | integer |  | Steps of that rounding, 1 (a chamfer) to 16. Default 4. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat). |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `height` | number | yes | Extrusion height along Z in meters. |
| `holes` | number[2][][] |  | Outlines cut all the way through, each a list of [x, y] points inside the outline. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `name` | string |  | Object name. |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `marble`, `noise` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is boards with their grain along the object's longer horizontal side (4 boards across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors. Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.5 for wood, giving 12.5 cm floorboards; 2 for a tabletop or furniture made of wide boards; 0.25 for bricks). Default 0.5. |
| `points` | number[2][] | yes | Outline as [[x, y], ...] in meters. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `roughness` | number (0 to 1) |  | 0 = mirror-smooth, 1 = fully matte. Default 0.5. |
| `roughness_map` | string |  | PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. "none" removes it. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `second_uv` | `image`, `normal`, `roughness`, `metallic`, `occlusion`, `emission`[] |  | The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves. |
| `smooth_angle` | number (0 to 180) |  | Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading. |
| `subsurface` | number (0 to 1) |  | Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image. |
| `subsurface_radius` | number |  | With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05. |
| `transmission` | number (0 to 1) |  | Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between. |
| `volume_anisotropy` | number (-0.95 to 0.95) |  | With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back. |
| `volume_density` | number (0 to 1000) |  | Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape. |
| `volume_noise` | number (0 to 1) |  | With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up. |
| `volume_noise_size` | number |  | With volume_noise: the size of a puff in meters. Default 1. |

## create_lathe

Create a round solid by spinning a profile 360 degrees around the Z axis, like a potter's wheel: use it for vases, bottles, bowls, cups, lamp shades, chess pieces, columns and wheels. The profile is a list of [radius, z] points in meters, ordered from bottom to top. Start and end on the axis (radius 0) for a closed solid; to give a cup a wall thickness, go up the outside and back down the inside. The Z values are used as given (not centered). smooth: true makes the profile a curve through its points (a vase's belly and neck from a few points) instead of straight runs.

| Argument | Type | Required | Description |
|---|---|---|---|
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat). |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `name` | string |  | Object name. |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `marble`, `noise` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is boards with their grain along the object's longer horizontal side (4 boards across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors. Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.5 for wood, giving 12.5 cm floorboards; 2 for a tabletop or furniture made of wide boards; 0.25 for bricks). Default 0.5. |
| `profile` | number[2][] | yes | Profile as [[radius, z], ...] in meters, radius >= 0. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `roughness` | number (0 to 1) |  | 0 = mirror-smooth, 1 = fully matte. Default 0.5. |
| `roughness_map` | string |  | PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. "none" removes it. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `second_uv` | `image`, `normal`, `roughness`, `metallic`, `occlusion`, `emission`[] |  | The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves. |
| `segments` | integer |  | Divisions around Z. Default 48. |
| `smooth` | boolean |  | A curve through the profile points instead of straight runs between them. Default false. |
| `smooth_angle` | number (0 to 180) |  | Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading. |
| `subsurface` | number (0 to 1) |  | Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image. |
| `subsurface_radius` | number |  | With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05. |
| `transmission` | number (0 to 1) |  | Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between. |
| `volume_anisotropy` | number (-0.95 to 0.95) |  | With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back. |
| `volume_density` | number (0 to 1000) |  | Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape. |
| `volume_noise` | number (0 to 1) |  | With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up. |
| `volume_noise_size` | number |  | With volume_noise: the size of a puff in meters. Default 1. |

## create_tube

Create a tube that follows a path through 3D points: pipes, cables, wires, mug and drawer handles, chair frames, railings, bent rods, rings (closed: true). The path is a smooth curve through the points unless smooth is false, which gives straight runs with mitred corners. Leave location out and the points are world positions; give one and the path is moved by it. The tube's origin (its reported location, and the point it turns and scales around) is the middle of the tube. Give 'profile' to sweep a custom cross-section (e.g. a flat bar) instead of a round one. Give 'radii', one per point, for a tube that thickens or thins along its path (horns, tusks, tree branches, tapered handles, tentacles). Keep the bend radius larger than the tube radius or the surface folds into itself.

| Argument | Type | Required | Description |
|---|---|---|---|
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat). |
| `closed` | boolean |  | Join the end back to the start (a ring). Default false. |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `name` | string |  | Object name. |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `marble`, `noise` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is boards with their grain along the object's longer horizontal side (4 boards across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors. Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.5 for wood, giving 12.5 cm floorboards; 2 for a tabletop or furniture made of wide boards; 0.25 for bricks). Default 0.5. |
| `points` | number[3][] | yes | Path as [[x, y, z], ...] in meters. |
| `profile` | number[2][] |  | Custom cross-section as [[x, y], ...] in meters around the path: x sideways, y up. |
| `radii` | number[] |  | Instead of 'radius': a radius in meters at each point (as many as the points), eased smoothly between them. With 'profile': the profile's size at each point (1 as drawn). |
| `radius` | number |  | Round tube radius in meters. Default 0.05. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `roughness` | number (0 to 1) |  | 0 = mirror-smooth, 1 = fully matte. Default 0.5. |
| `roughness_map` | string |  | PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. "none" removes it. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `second_uv` | `image`, `normal`, `roughness`, `metallic`, `occlusion`, `emission`[] |  | The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves. |
| `sides` | integer |  | Divisions around a round tube. Default 16. |
| `smooth` | boolean |  | Curve through the points. Default true. |
| `smooth_angle` | number (0 to 180) |  | Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading. |
| `subsurface` | number (0 to 1) |  | Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image. |
| `subsurface_radius` | number |  | With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05. |
| `transmission` | number (0 to 1) |  | Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between. |
| `volume_anisotropy` | number (-0.95 to 0.95) |  | With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back. |
| `volume_density` | number (0 to 1000) |  | Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape. |
| `volume_noise` | number (0 to 1) |  | With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up. |
| `volume_noise_size` | number |  | With volume_noise: the size of a puff in meters. Default 1. |

## create_text

Create solid 3D text in an installed font: signs, labels, logos, house numbers, engraved or raised lettering (combine with a boolean). The text lies flat in the XY plane reading along +X, extruded upward by 'depth', like Blender's text. To stand it up facing the front view, use rotation [90, 0, 0]; its baseline then runs along X at the location's height. Use list_fonts to see which fonts are installed.

| Argument | Type | Required | Description |
|---|---|---|---|
| `align` | `left`, `center`, `right` |  | Where x = 0 is on each line. Default center. |
| `alpha_cutoff` | number (0 to 1) |  | mask: alpha below this is cut away. Default 0.5. |
| `alpha_mode` | `opaque`, `mask`, `blend` |  | See-through parts, from the image's transparent pixels times 'opacity'. mask cuts the surface out where they are below alpha_cutoff (leaves and grass cards, fences, lace, stencils, decals); blend lets light through in proportion (sheer curtains, tinted plastic film, smoke and cloud cards); opaque ignores them. A PNG with transparent pixels is cut out (mask) by default; say opaque to keep the surface whole. |
| `bevel` | number |  | Rounds the letters' front and back edges by this many meters, like Blender's bevel depth (the sides keep the outline; at most half the depth; less is used where strokes are too thin; about 0.02 times the size looks like cast or moulded letters). Default 0 (sharp). |
| `bevel_segments` | integer |  | Steps of that rounding, 1 (a chamfer) to 16. Default 4. |
| `bump` | number (0 to 0.1) |  | Relief of the pattern in meters: the pattern_color parts (brick mortar, tile grout, board joints, stone veins, the second color of checker squares) lie this much lower, so light catches their edges. 0.003-0.01 for bricks, tiles and floorboards. Changes the shading, not the shape. Default 0 (flat). |
| `color` | string |  | sRGB hex base color such as "#ff8800". |
| `depth` | number |  | Thickness in meters. Default 0.1 times the size. |
| `emission` | string |  | sRGB hex color the surface glows with (lamp shades, screens, neon, light panels, embers); 'none' turns it off. In render_image glowing surfaces light their surroundings. |
| `emission_map` | string |  | PNG or JPEG picture of where and in what color the surface glows (screens, lit windows, signs), laid on like the image; it multiplies 'emission' (white if not set) and emission_strength. "none" removes it. |
| `emission_strength` | number |  | Brightness of the glow: 0.5-1 (default 1) for screens and signs that keep their color (from about 2 they render white), 3-6 for neon, 5-20 for lamps and panels that light a room, up to 1000. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `flat_shading` | boolean |  | true lights every face as one flat plane, so edges show crisply: the faceted low-poly look (low-poly trees, rocks, terrain, gems). false (default) blends light smoothly across edges, as it does on a sphere. |
| `font` | string |  | Installed font by name, e.g. "Arial", "Arial Bold", "Georgia Italic". Default: a common sans-serif font. |
| `graph` | object |  | A node material: {coordinates, scale, nodes, output} as get_material describes and returns (noise, voronoi, waves, gradients, patterns, color ramps, mixing and math feeding base_color, roughness, metallic, bump, emission and alpha). It replaces the whole look, like 'material'; open a preset or an object's material with get_material, change it and give it back here. |
| `image` | string |  | PNG or JPEG file to show on the surface instead of the color and pattern (a photo texture, label, poster, logo); "none" removes it. A relative path is read from Shapeword's working folder. |
| `image_mapping` | `tile`, `fit`, `uv` |  | tile (default) repeats the image every image_scale meters, like wallpaper or tiles; fit stretches one copy over each side of the object (a poster on a thin box, a label); uv uses the model's own texture coordinates (imported models). |
| `image_scale` | number |  | tile: width in meters of one copy of the image. Default 1. |
| `image_wrap` | `repeat`, `clamp`, `mirror` |  | uv: what shows where the model's texture coordinates run past the picture's edge: repeat (default), clamp (the edge pixels stretch on) or mirror (every other copy flipped), as glTF's wrap modes. |
| `ior` | number (1 to 3) |  | Index of refraction for glass: 1.45 (default) glass, 1.33 water, 1.5 acrylic, 2.42 diamond. |
| `letter_spacing` | number |  | Extra space between letters, as a fraction of the size. Default 0. |
| `line_spacing` | number |  | Line distance as a multiple of the font's normal one. Default 1. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made real surface that sets color, roughness, metallic, pattern, relief and glass together, right for that material: use it for anything made of one of these (grass or soil for ground, oak for furniture, brushed_steel for appliances, glass for windows). Other arguments given with it adjust it, e.g. material "plastic" with color "#2060c0" for blue plastic, or material "fabric" with a color for a sofa. |
| `metallic` | number (0 to 1) |  | 0 = non-metal (plastic, wood, paint), 1 = metal. Default 0. |
| `metallic_map` | string |  | PNG or JPEG metalness map (grey: white metal, black not; or glTF's packed picture, read from its blue channel), laid on like the image. It multiplies 'metallic', which is set to 1 when the map is given without it. "none" removes it. |
| `name` | string |  | Object name. |
| `normal_map` | string |  | PNG or JPEG normal map (the purple-blue picture that comes with photo-scanned and game textures, OpenGL / glTF style with green up) laid on like the image: small dents, grooves, weave and pores catch the light without changing the shape. "none" removes it. |
| `normal_strength` | number (0 to 10) |  | How strongly the normal map tilts the surface: 0 flat, 1 (default) as painted, 2 twice as deep. |
| `occlusion_map` | string |  | PNG or JPEG ambient occlusion map (dark in crevices), laid on like the image: the viewer keeps fill light out of the crevices; renders find them by themselves. "none" removes it. |
| `occlusion_strength` | number (0 to 1) |  | How much the occlusion map darkens: 0 not at all, 1 (default) fully. |
| `opacity` | number (0 to 1) |  | How much of the surface is there, 0-1, times the image's alpha (glTF's base color alpha). Below 1 without an alpha_mode makes it blend: 0.3 for a sheer curtain or veil. Use transmission for glass instead. |
| `pattern` | `none`, `checker`, `stripes`, `bricks`, `tiles`, `wood`, `marble`, `noise` |  | Surface pattern mixing 'color' with 'pattern_color': the pattern is projected in the object's own axes and moves with it; wood is boards with their grain along the object's longer horizontal side (4 boards across each pattern_scale, with staggered ends and dark joints in pattern_color); bricks use pattern_color as the mortar; tiles are square tiles (two across each pattern_scale, like checker squares: 0.3 gives 15 cm kitchen tiles) with grout lines in pattern_color, for backsplashes, bathrooms and floors. Default "none". |
| `pattern_color` | string |  | sRGB hex second color of the pattern, e.g. dark grain or veins. |
| `pattern_scale` | number |  | Size in meters of one repeat of the pattern (e.g. 0.5 for wood, giving 12.5 cm floorboards; 2 for a tabletop or furniture made of wide boards; 0.25 for bricks). Default 0.5. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `roughness` | number (0 to 1) |  | 0 = mirror-smooth, 1 = fully matte. Default 0.5. |
| `roughness_map` | string |  | PNG or JPEG roughness map (grey: white matte, black glossy; or glTF's packed metallic-roughness picture, read from its green channel), laid on like the image. It multiplies 'roughness', which is set to 1 when the map is given without it. "none" removes it. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `second_uv` | `image`, `normal`, `roughness`, `metallic`, `occlusion`, `emission`[] |  | The pictures that are laid on by the model's second texture coordinates (glTF TEXCOORD_1, FBX's second UV layer, or a uv_project modifier with uv_set 2), as lightmaps and baked occlusion often are; [] lays them all on by the first. Imported models set it themselves. |
| `size` | number |  | Font size (em height) in meters; capital letters are about 0.7 of it. Default 1. |
| `smooth_angle` | number (0 to 180) |  | Shades the surface anew: smooth across edges whose faces meet at less than this many degrees, crisp at sharper ones (30 for a machined part, 60 for a smooth one with a few hard edges, 180 smooth everywhere). 0 (default) keeps the shape's own shading. |
| `subsurface` | number (0 to 1) |  | Light that enters the surface, spreads inside and comes out elsewhere, so it glows softly where it is thin and shadows are colored: candle wax, skin, soap, milk, jade, fruit, leaves. 0 (default) none, 1 fully. Shows in render_image. |
| `subsurface_radius` | number |  | With subsurface: how far light travels inside, in meters. About 0.01-0.05 for skin, wax and fruit, more for milky liquids. Default 0.05. |
| `text` | string | yes | The text; \n starts a new line. |
| `transmission` | number (0 to 1) |  | Glass: 1 lets light through (clear glass, water; 'color' tints it, keep roughness low), 0 (default) is opaque. Rough glass (roughness 0.2-0.5) is frosted. A liquid in a glass (wine, water in a vase): make it a glass object of its own, its sides and bottom reaching about halfway into the glass wall; where they overlap, light passes from the glass straight into the liquid, as in a real filled glass, with no layer of air between. |
| `vertical_align` | `baseline`, `bottom`, `center`, `top` |  | Where y = 0 is: the first line's baseline (default) or the text's bottom, center or top. |
| `volume_anisotropy` | number (-0.95 to 0.95) |  | With volume_density: which way it scatters light. 0 (default) evenly; 0.3-0.8 mostly forward, so it glows bright when looking toward the light (clouds, mist, dust in beams); negative scatters back. |
| `volume_density` | number (0 to 1000) |  | Makes the object a volume: its inside scatters light like smoke, a cloud, mist or murky water, and its surface is no longer drawn (with transmission it stays glass, filled with the volume: tinted water, a liquid). How much per meter: about 0.5-2 for mist and smoke, 5-20 for a dense cloud, 0.05-0.5 for murky water in glass. color is the share of light it scatters (white: a bright cloud; dark: soot that absorbs); emission with emission_strength makes it glow (fire, glowing gas). 0 (default) none. Shows in render_image; the viewer shows a see-through shape. |
| `volume_noise` | number (0 to 1) |  | With volume_density: breaks it into puffs with a 3D noise and thins it toward the object's sides, so a box or ball becomes a cloud or a smoke plume. 0 (default) even, 1 fully broken up. |
| `volume_noise_size` | number |  | With volume_noise: the size of a puff in meters. Default 1. |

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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `keep_tools` | boolean |  | Keep the tool objects. Default false. |
| `operation` | `difference`, `union`, `intersect` | yes |  |
| `target` | string | yes | Object that receives the result. |
| `tools` | string[] | yes | Objects to cut away, merge in or intersect with. |

## array_object

Turn an object into a row of evenly spaced copies that stay one object: fence posts, shelves, stairs, keyboard keys, windows. 'offset' is the world-space step in meters from one copy to the next; the first copy stays where the object is. Nest calls for a grid (array along X, then along Y).

| Argument | Type | Required | Description |
|---|---|---|---|
| `count` | integer (2 to 1000) | yes | Total number of copies, including the original. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | Object to repeat. |
| `offset` | number[3] | yes | [x, y, z] world-space distance between neighbouring copies in meters. |

## mirror_object

Add a mirror image to an object, so the object becomes both halves: model one side of a symmetric thing (a chair's left legs, a car's left wheel) and mirror it. The mirror plane is perpendicular to the world axis and passes through 'center' (default the world origin): mirroring a leg at x = 0.8 across x gives legs at x = 0.8 and x = -0.8. An object that already crosses the plane overlaps its mirror image.

| Argument | Type | Required | Description |
|---|---|---|---|
| `axis` | `x`, `y`, `z` | yes | World axis to mirror along. |
| `center` | number[3] |  | [x, y, z] point the mirror plane passes through. Default [0, 0, 0]. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | Object to mirror. |

## import_gltf

Load the meshes of a glTF file (.glb or .gltf) or a binary FBX file (.fbx, as asset packs, Mixamo, Unity and Maya give them; its units and axes are converted) as new objects, converted to Z-up. Colors, metallic and roughness are kept, with the model's textures and texture coordinates. Parts keep their parents from the file (wheels hang from a car's body; a node that only holds parts together becomes a group). Point and spot lights and perspective cameras come too, and a directional light becomes the sun. Rigged characters come with their skeleton: each joint becomes a bone (parented as in the file, with no rotation of its own at rest, so pose_bones angles are from the file's rest pose) and skinned meshes bend with them using the file's own weights; the skeleton rides on the mesh it bends, so moving, keying or sending the character along a path takes its bones along. A skeleton without a mesh (a rig on its own, an animation file's bones) comes in as bones; to put an animation file onto a character already in the scene, use 'rig' instead. Each of the file's animations (a walk, a run, an idle) becomes a clip in the scene's clip library (one with only an exporter's name, as Mixamo's "mixamo.com", is named after the file), and the first (or the one named by 'animation'; "none" for none) is played from time 0: loop, sequence and blend them with play_clip. A relative path is read from Shapeword's working directory. Use 'scale' for glTF files made in other units (0.01 for centimeters); FBX files carry their unit. Returns the created objects with their dimensions and bounds, and warns when the model reaches below the ground, as models made around their middle do.

| Argument | Type | Required | Description |
|---|---|---|---|
| `animation` | string |  | Which of the file's animations to play from time 0, by name or number from 0, or "none". Default: the first. All of them become clips. |
| `bone_map` | object |  | With 'rig': pairs the file's bones with the character's, as {"file bone": "character bone"}, before any guess, and retargets. For skeletons whose names do not say the body part. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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

Save objects as an STL file for 3D printing (slicers such as PrusaSlicer, Cura and Bambu Studio) or as a Wavefront OBJ with its .mtl materials, which nearly every 3D program opens. Objects are written as shown, with modifiers applied and placed in the world (at the scene's current time if animated); named objects bring their visible children (a sofa its cushions). STL keeps only the shape, Z up, in millimeters by default as slicers expect; the result says which parts are not watertight (holes make prints fail: close them, build the part from closed solids, or pass repair: true). OBJ is Y up like Blender's, in meters, with colors, roughness, metallic, glow, glass and image textures (patterns are written as their main color; use export_gltf to keep them). A relative path is saved in Shapeword's export directory; existing files are only replaced with overwrite: true. repair: true mends parts that are not watertight in the file (the scene is left as it is): small gaps are welded shut, and a part with real holes, overlaps or inner walls is rebuilt as one closed shell (a remesh with cells of 1/200 of its size).

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Export this collection (with or instead of 'names'). |
| `names` | string[] |  | Objects to export, with their visible children. Default: all visible objects. |
| `overwrite` | boolean |  | Replace existing files. Default false. |
| `path` | string | yes | File path ending in .stl or .obj, e.g. "vase.stl". |
| `repair` | boolean |  | Make every part watertight in the file: weld gaps, or rebuild the part as a closed shell. Default false. |
| `units` | `mm`, `cm`, `m` |  | Units of the numbers in the file. Default: mm for STL (what slicers assume), m for OBJ. |

## import_mesh

Load a Wavefront OBJ (with its .mtl materials and image textures, read only from the same folder), an STL or a PLY file as new objects. OBJ files are taken as Y up (as Blender and most programs write them) and turned Z up; each 'o' or group becomes an object, split where the material changes. STL files carry no units: they are read as millimeters (scale 0.001), as 3D-printing files nearly always are, unless you give 'scale'. PLY files (3D scans, point-cloud tools) are taken as Z up and in meters, as Blender reads them; their vertex colors and texture coordinates are kept, edges and points skipped. Each object's origin is the middle of its shape. A relative path is read from Shapeword's working directory. Check the size of what you got with get_scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `location` | number[3] |  | [x, y, z] offset added to every imported object. Default [0, 0, 0]. |
| `path` | string | yes | File ending in .obj, .stl or .ply. |
| `scale` | number |  | Meters per unit of the file: 0.001 for millimeters, 0.01 for centimeters, 1 for meters. Default 1 for OBJ and PLY, 0.001 for STL. |

## edit_faces

Pick flat faces of a mesh object and extrude, inset, scale or move them, as in Blender's edit mode: pull a tower out of a roof, inset a panel and push it in for a recess, a window or a drawer front, raise a step, taper a block into a wedge. Pick faces by the way they face (facing: "up" for the top), by a box their centers lie in (within), or the one nearest a point (at); outermost keeps only the farthest ones. Operations run in the order inset, extrude, scale, move, on the picked faces where they end up, so inset 0.1 with extrude -0.05 cuts a recessed panel. Without an operation it only reports what it would pick. grid splits each picked face into cells edited one by one (a facade of windows). All values are in world meters and directions. It changes the object's own shape: modifiers stay and apply on top.

| Argument | Type | Required | Description |
|---|---|---|---|
| `all` | boolean |  | Every face (with individual: true, inset or extrude each face on its own). |
| `angle` | number (0 to 180) |  | With facing: how far in degrees a face may turn away from it. Default 20. |
| `at` | number[3] |  | Only the one face nearest to this world point. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | Mesh object to sculpt. |
| `strokes` | object[] | yes |  |

## create_tree

Add a finished tree or bush: a trunk with a leafy crown (the crown is a child object named '<name> crown'). Styles: round (a broadleaf tree), pine (tiers of branches), low_poly (faceted, for stylized scenes) and bush (a leafy mound without a trunk). Different seeds give differently shaped trees: make two or three and scatter_objects each for a natural wood. Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the floor (or use place_on).

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `height` | number |  | Meters from the ground to the top. Default 4 (bush 1). |
| `leaf_color` | string |  | sRGB hex leaf color. Default a green that suits the style. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `name` | string |  | Object name. Default "Tree". |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `seed` | integer (at least 0) |  | Picks the shape. Default 1. |
| `style` | `round`, `pine`, `low_poly`, `bush` |  | Default round. |
| `trunk_color` | string |  | sRGB hex bark color. Default a brown "#5b4331". |

## create_rock

Add a natural rock or boulder with a flat base, lumpy and mottled grey. Different seeds give different rocks; faceted gives the low-poly look. For a rocky field, make a few and scatter_objects them with a scale_range. Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the floor (or use place_on).

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex color. Default grey "#8c8780". |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `faceted` | boolean |  | Low-poly faces instead of a smooth lumpy surface. Default false. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `name` | string |  | Object name. Default "Rock". |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `seed` | integer (at least 0) |  | Picks the shape. Default 1. |
| `size` | number |  | Meters across the longest side. Default 1; a pebble 0.05, a boulder 2. |

## create_furniture

Add a finished piece of furniture with realistic proportions and rounded edges: table, chair, stool, bench, bookcase (with shelves), sofa or armchair (frame, cushions and legs as parts), crate (an open slatted box: scatter_objects fruit onto it, and make it shallow, height 0.12, for a market display), table_lamp or floor_lamp (a glowing shade with a warm light inside, parts '<name> shade' and '<name> light'). Wooden pieces are wood-patterned. Chairs, sofas, armchairs and benches face -Y: turn them with rotation [0, 0, angle]. Change a part's look later with set_material. Its origin is the middle of its footprint on the ground, so a location with z = 0 stands it on the floor (or use place_on).

| Argument | Type | Required | Description |
|---|---|---|---|
| `accent_color` | string |  | sRGB hex color of sofa or armchair cushions, or a lamp shade. |
| `color` | string |  | sRGB hex main color: the wood, the sofa's fabric, a lamp's base. |
| `dimensions` | number[3] |  | [width x, depth y, height z] in meters. Defaults: table [1.6, 0.9, 0.75], chair [0.45, 0.5, 0.9], stool [0.36, 0.36, 0.65], bench [1.4, 0.38, 0.45], bookcase [0.9, 0.32, 1.8], sofa [2, 0.9, 0.82], armchair [0.9, 0.85, 0.8], crate [0.5, 0.35, 0.25], table_lamp [0.3, 0.3, 0.5], floor_lamp [0.4, 0.4, 1.6]. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `kind` | `table`, `chair`, `stool`, `bench`, `bookcase`, `sofa`, `armchair`, `crate`, `table_lamp`, `floor_lamp` | yes |  |
| `light` | boolean |  | Lamps: a glowing shade with a light inside. Default true. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `material` | `grass`, `soil`, `sand`, `snow`, `stone`, `concrete`, `asphalt`, `brick`, `marble`, `plaster`, `tiles`, `oak`, `walnut`, `pine`, `fabric`, `leather`, `rubber`, `plastic`, `ceramic`, `paper`, `wax`, `brushed_steel`, `chrome`, `aluminum`, `gold`, `brass`, `copper`, `iron`, `glass`, `frosted_glass`, `water` |  | A ready-made surface for the main part (the wood, a sofa's frame and cushions, a lamp's base): walnut or pine instead of the default oak-like wood, leather or fabric for a sofa, brass or chrome for a lamp. 'color' given with it tints it. |
| `name` | string |  | Object name. Default the kind, e.g. "Table". |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |

## create_backdrop

Add a seamless photo-studio backdrop: a floor that curves up into a wall at the back (+Y), with no corner or horizon line behind the subject. Put products on its floor (z = 0 at its location) and look at them from -Y. Its origin is the middle of its footprint on the ground.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex color. Default light grey "#dcdcdc"; a darker or colored backdrop keeps a product from looking washed out. |
| `depth` | number |  | Footprint along Y in meters, floor and curve. Default 3. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `height` | number |  | Height of the wall at the back in meters. Default 2.5. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `name` | string |  | Object name. Default "Backdrop". |
| `radius` | number |  | Radius of the curve from floor to wall in meters. Default 0.8. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `width` | number |  | Along X in meters. Default 4. |

## grow_hair

Grow grass, fur or hair on an object's surface: thousands of thin strands as one child object of kind 'hair' (default name '<target> grass', '<target> fur' or '<target> hair') that moves with it. grass: folded blades 15 cm long on the parts that face up (a lawn on a plane, a meadow on terrain, moss on a rock); fur: short dense strands all over (an animal, a rug, a teddy); hair: long fine strands that hang (a head, a mop, a tassel). Strands are spread evenly by area and the same seed gives the same strands; growing again with the same name replaces them, so tune and grow again. Strands are colored from 'color' at the root to 'tip_color' at the tip.

| Argument | Type | Required | Description |
|---|---|---|---|
| `clump` | number (0 to 1) |  | How much neighboring tips gather into tufts or locks. Default 0 (hair 0.3). |
| `color` | string |  | sRGB hex color at the root. Default grass "#3d6b24", fur "#7a5a3c", hair "#3a2a1f". |
| `curl` | number (0 to 1) |  | 0 straight, 1 tight curls. Default 0. |
| `density` | number |  | Strands per square meter. Default grass 2000, fur 20000, hair 30000. |
| `droop` | number (0 to 1) |  | 0 stands straight out, 1 hangs down. Default grass 0.15, fur 0.2, hair 0.6. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `length` | number |  | Strand length in meters. Default grass 0.15, fur 0.03, hair 0.3. |
| `max_slope` | number (0 to 180) |  | Steepest surface in degrees from facing up that grows strands. Default grass 60, fur and hair 180 (everywhere). |
| `max_strands` | integer (1 to 300000) |  | Upper limit on the strand count. Default 100000. |
| `name` | string |  | Name of the hair object. Default '<target> <style>'. |
| `randomness` | number (0 to 1) |  | Spread of length and direction. Default 0.4. |
| `seed` | integer (at least 0) |  | Picks the strands. Default 1. |
| `style` | `grass`, `fur`, `hair` |  | Default grass. |
| `target` | string | yes | The object to grow on (a mesh). |
| `thickness` | number |  | Meters across a blade or strand at the root. Default grass 0.008, fur 0.0015, hair 0.001. |
| `tip_color` | string |  | sRGB hex color at the tip. Default grass "#9dbf55", otherwise the root color. |

## add_modifier

Add a non-destructive modifier to the end of an object's modifier stack. The object's own shape is kept; modifiers are re-applied automatically whenever anything they depend on changes, and can be adjusted (set_modifier), reordered, removed or applied later. Prefer this over the one-off boolean, array_object and mirror_object commands when the design may still change. Types: 'bevel' rounds the sharp edges of any solid (after booleans too: put bevel last); 'array' repeats the shape; 'mirror' adds the mirror image across world planes; 'subdivision' smooths a blocky shape into an organic one (start from a box, then subdivide: a cube becomes a rounded pebble; add a bevel or more geometry first to keep parts tighter); 'boolean' cuts, merges or intersects with another object, which is hidden by default and can still be moved to move the hole. Deformers: 'bend' curves a shape along an axis (a bent pipe, a horn, an arch, a ring with angle 360), 'twist' turns it (twisted columns, drill bits, candy), 'taper' narrows or flares one end (table legs, vases, spires), 'displace' roughens the surface with noise (rocks, terrain, bark; subdivide first so there are vertices to move), 'solidify' gives open surfaces a wall thickness (a lampshade from an open cylinder, a bowl from a half sphere, a slab from a plane), 'conform' lays a shape onto another object's surface like a sheet (a path or road following hills, a rug over steps, a label or lettering hugging a curved bottle: put it in front and give 'direction' toward the bottle); it keeps the shape's thickness. Bend, twist and taper add the slices they need by themselves, so a plain box bends smoothly. 'uv_project' gives the shape texture coordinates (put it last) so an image set with image_mapping 'uv' wraps around it: a label around a bottle (cylinder), a map on a globe (sphere), any texture on any shape (smart), and for characters, animals and curved organic shapes 'unwrap', which cuts seams and flattens the surface in a few large pieces with little stretch, like a sewing pattern (add 'seams' paths to choose where it is cut); it is switched to 'uv' mapping for you. Mesh cleanup: 'weld' merges vertices that lie on top of each other (an imported STL made of loose triangles becomes one surface), 'decimate' keeps a share of the triangles for a lighter model of nearly the same shape, 'remesh' rebuilds the surface from a grid of small cells into one closed, watertight shell (overlapping parts merge, holes and cracks close: ready for 3D printing; detail smaller than voxel_size is lost). Pass only the arguments of the chosen type.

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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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

Change settings of an existing modifier: any of its type's arguments, 'enabled' to switch it off and on, or 'new_name'. Arguments you leave out keep their value.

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
| `enabled` | boolean |  |  |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `factor` | number (0 to 100) |  | taper: width at the high end compared with the low end: 0.5 halves it, 0 comes to a point, 2 flares out. Default 0.5. |
| `gap` | number |  | conform: meters to stay off the surface (a few millimeters keeps a label from flickering into it). Default 0. |
| `levels` | integer (1 to 5) |  | subdivision: smoothing steps; each multiplies the face count by 4. Default 2. |
| `merge` | boolean |  | mirror: join the two halves where they meet the plane, so the seam shades smoothly (default true). array: join copies where they touch (default false). |
| `midlevel` | number (0 to 1) |  | displace: the noise level that stays put: 0.5 (default) moves the surface both in and out, 0 only out (bumps on a flat floor), 1 only in (dents). |
| `modifier` | string | yes | Name of the modifier, as get_scene lists it. |
| `name` | string | yes | Object that has the modifier. |
| `new_name` | string |  |  |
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
| `uv_set` | `1`, `2` |  | uv_project: which set of texture coordinates it makes, keeping the other: 1 (default) the one pictures use, 2 a second layout for maps that ask for it (a lightmap or occlusion map: set_material 'second_uv'), as Blender's second UV map. |
| `voxel_size` | number |  | remesh: size of the cells the surface is rebuilt from, in meters; detail smaller than this is lost. Default 1% of the object's largest dimension. |
| `width` | number |  | bevel: rounding radius in meters. Default 5% of the object's smallest dimension. Reduced automatically if it does not fit. |
| `within` | array or null |  | bevel: only edges inside this box, two opposite corners [[x, y, z], [x, y, z]] in the object's own space in meters (scaled), such as only a table top's upper edges; null for everywhere. |

## remove_modifier

Remove a modifier from an object's stack. Removing a boolean modifier shows its tool object again unless another boolean modifier still uses it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `modifier` | string | yes | Name of the modifier to remove. |
| `name` | string | yes | Object that has the modifier. |

## move_modifier

Move a modifier to another position in the stack (0 = applied first). Order matters: a bevel after a boolean also rounds the cut edges.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `index` | integer (at least 0) | yes | New position, 0-based. |
| `modifier` | string | yes | Name of the modifier to move. |
| `name` | string | yes | Object that has the modifier. |

## apply_modifiers

Make the object's current modified shape its own shape and clear its modifier stack. Only needed before operations that should see the final shape as a fixed starting point; exporting and rendering already use the modified shape. Boolean tool objects are left in the scene, hidden.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | Object whose modifiers to apply. |

## set_visibility

Show or hide objects, by name or a whole collection. Hidden objects are not drawn, captured or exported, but still work as boolean tools. get_scene lists them with "visible": false.

| Argument | Type | Required | Description |
|---|---|---|---|
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `names` | string[] |  | Objects by name. |
| `visible` | boolean | yes |  |

## create_light

Add a point, spot or area light to light part of the scene: desk and ceiling lamps, candles, spotlights on a product, softboxes and light from windows (area). The scene's sun and soft studio light (set_environment) light everything already; add lights for local, colored or dramatic light, and lower the environment's ambient for a dark mood. Only the sun casts shadows in the viewer.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex light color, e.g. "#ffd8a8" for warm bulb light. Default white. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string |  | Object name. Default "Light". |
| `power` | number |  | Watts, as in Blender: 100 is a dim lamp, 1000 lights a room from 3-4 m away. Default 1000. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `size` | number |  | area: width of the rectangle in meters (and its height unless size_y is given). Larger is softer. Default 1. |
| `size_y` | number |  | area: height of the rectangle in meters. Default: the same as size. |
| `spot_blend` | number |  | spot: softness of the cone's edge, 0 (hard) to 1. Default 0.15. |
| `spot_size` | number |  | spot: full cone angle in degrees (1-180). Default 45. |
| `type` | `point`, `spot`, `area` |  | point shines in all directions; spot shines a cone along its -Z axis (down with no rotation; aim it with look_at); area is a glowing rectangle shining from its -Z side, like a softbox, a ceiling panel or light from a window: the softest light and shadows, best for products and interiors. |

## set_light

Change a light's type, color, power, spot cone or area size. Move or aim it with set_transform.

| Argument | Type | Required | Description |
|---|---|---|---|
| `color` | string |  | sRGB hex light color, e.g. "#ffd8a8" for warm bulb light. Default white. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | The light to change. |
| `power` | number |  | Watts, as in Blender: 100 is a dim lamp, 1000 lights a room from 3-4 m away. Default 1000. |
| `size` | number |  | area: width of the rectangle in meters (and its height unless size_y is given). Larger is softer. Default 1. |
| `size_y` | number |  | area: height of the rectangle in meters. Default: the same as size. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `focus_distance` | number |  | With fstop: keep sharp what is this many meters in front of the camera. 0 (default): focus on whatever is in the middle of the picture. |
| `focus_on` | string |  | With fstop: the object to keep sharp (its center). "" stops following an object. |
| `fstop` | number |  | Depth of field in render_image, as a lens f-number: 1.4 to 2.8 blurs strongly (close-ups with a long lens, e.g. 85 mm, show it best), 5.6 a little, 16 keeps nearly all sharp. 0 (default) keeps everything sharp. Blur needs more samples (128+) to look smooth. The viewer always shows everything sharp. |
| `lens` | number |  | Focal length in mm on a 36 mm sensor, as in Blender: 24 wide, 50 normal (default), 85+ telephoto. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string |  | Object name. Default "Camera". |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |

## set_camera

Change a camera's lens, clipping or depth of field, or make it the active camera. Move or aim it with set_transform. Depth of field: fstop 2 with focus_on "Vase" keeps the vase sharp and blurs what is nearer and farther, in render_image.

| Argument | Type | Required | Description |
|---|---|---|---|
| `active` | boolean |  | Make this the scene's camera, used by capture_view with view "camera" and exported as the main view. |
| `clip_end` | number |  | Farthest visible distance in meters. Default 1000. |
| `clip_start` | number |  | Nearest visible distance in meters. Default 0.1. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `focus_distance` | number |  | With fstop: keep sharp what is this many meters in front of the camera. 0 (default): focus on whatever is in the middle of the picture. |
| `focus_on` | string |  | With fstop: the object to keep sharp (its center). "" stops following an object. |
| `fstop` | number |  | Depth of field in render_image, as a lens f-number: 1.4 to 2.8 blurs strongly (close-ups with a long lens, e.g. 85 mm, show it best), 5.6 a little, 16 keeps nearly all sharp. 0 (default) keeps everything sharp. Blur needs more samples (128+) to look smooth. The viewer always shows everything sharp. |
| `lens` | number |  | Focal length in mm on a 36 mm sensor, as in Blender: 24 wide, 50 normal (default), 85+ telephoto. |
| `name` | string | yes | The camera to change. |

## set_environment

Set the scene-wide lighting: what surrounds the scene (sky), the sun (direction, color, strength; it casts the shadows), how strongly the surroundings light the scene (ambient) and the background. sky "studio" (default) is a soft grey photo studio, best for products and models. sky "sky" is a daylight sky that follows the sun: blue at noon, orange and warm with a low sun, dark at night; it lights the scene and shows in reflections and (show_sky) behind the scene. sky "image" surrounds the scene with a panorama picture ('image': an equirectangular .hdr HDRI, or a PNG/JPEG panorama) for realistic light and reflections; the sun is aimed at the picture's own sun when it has one. Examples: warm evening: sky "sky", sun_direction [-1, -0.4, 0.15], sun_color "#ffb070"; night interior lit by lamps: sun_strength 0, ambient 0.15, background "#0b0d14". Arguments you leave out keep their value.

| Argument | Type | Required | Description |
|---|---|---|---|
| `ambient` | number |  | How strongly the surroundings (studio, sky or picture) light the scene and show in reflections, 0 (none) to 10. Default 1. |
| `background` | string |  | sRGB hex color behind the scene when the sky is not shown. Default "#292929". |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `exposure` | number |  | Brightness of the picture in stops, like a camera's exposure, for renders and the viewer: -1 halves it, +1 doubles it, -10 to 10. Default 0. The quickest fix when a picture comes out too bright or too dark. |
| `fog` | number |  | Haze filling the space around the scene (the box around all objects and lamps), in render_image: light from lamps, spots and the sun through windows shows as beams, and far things fade. How much it scatters per meter: 0 (default) none, 0.02-0.1 light haze, 0.2-0.5 thick fog, up to 10. Needs more samples (256+) to look smooth. The viewer shows a simple haze. |
| `fog_anisotropy` | number |  | Which way the fog scatters light, -0.95 to 0.95. 0 (default) evenly; 0.3-0.8 mostly forward, so beams and the air around the sun and lamps glow bright when looking toward them, as in real haze. |
| `fog_color` | string |  | sRGB hex color of the fog: white (default) scatters all light alike; a color tints it (smoke, dust). |
| `fog_height` | number |  | Ground fog: the fog thins with height, to about a third every this many meters above the ground (z = 0), so it lies in valleys and low over water while the sky above stays clear. 0 (default) the same everywhere. |
| `image` | string |  | sky "image": the panorama file, .hdr (best: real light levels), .png or .jpg, twice as wide as tall. Relative paths are in the working folder. Giving it chooses sky "image". |
| `shadows` | boolean |  | Whether the sun casts shadows. Default true. |
| `show_sky` | boolean |  | Show the sky behind the scene instead of the background color. Default: true for sky and image, false for studio. |
| `sky` | `studio`, `sky`, `image` |  | What surrounds and lights the scene. Default "studio". |
| `sky_rotation` | number |  | sky "image": degrees to turn the panorama about the vertical axis, to bring its sun or view where you want it. Default 0. |
| `sun_color` | string |  | sRGB hex sunlight color. Default white. |
| `sun_direction` | number[3] |  | [x, y, z] pointing from the scene toward the sun; z > 0 is above the horizon. Default [0.45, -0.35, 0.82]. |
| `sun_strength` | number |  | 0 (off) to 100, as in Blender. Default 3. |
| `view_transform` | `standard`, `agx` |  | How light becomes screen colors. "standard" (default) clips anything brighter than white to pure white; "agx" (Blender's default) rolls bright light off softly like film, so white products, white walls and sunlit or lamp-lit surfaces keep their shading. Use agx for product shots and bright or high-contrast scenes. |

## set_keyframe

Animate an object: record its location, rotation and/or scale at a time in seconds. Between keys the values ease smoothly (or move linearly, or hold and jump with "step"); before the first key and after the last they hold. A key at the same time is replaced. Typical use: a key at 0 and at 2 to move something over two seconds; three or more keys for a path. Animated values override the object's own transform (set_transform then changes only channels without keys). Cameras and lights can be aimed per key with 'look_at' (an object is aimed at where it is at that time). Modifiers such as boolean use the objects' unanimated placement. A bounce: at the top use ease_in (it falls faster and faster), at the floor ease_out (it slows as it rises). Keys set only the channels you give, so for squash and stretch key 'scale' on its own just before, at and just after the contact rather than together with every location key. Watch the result with capture_view 'time', or press Space in the viewer to play.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `interpolation` | `smooth`, `linear`, `step`, `ease_in`, `ease_out`, `ease_in_out`, `back`, `bounce`, `elastic` |  | How values move from this key to the next. Default smooth (slow at both keys). ease_in starts slow and speeds up into the next key (falling, a car pulling away); ease_out starts fast and slows into it (thrown up, braking); ease_in_out stops at both keys even mid-motion; back overshoots the next key a little and settles (a pop, a snap into place); bounce lands on the next key and bounces three times, ever lower (a dropped ball, a falling crate); elastic springs past it and wobbles in (a spring, jelly, a boing); linear keeps one speed; step holds, then jumps. |
| `location` | number[3] |  | [x, y, z] position of the object's origin in meters (relative to its parent, if it has one). |
| `look_at` | number[3] or string |  | Lights and cameras: aim at this [x, y, z] point or at the center of the named object (sets the rotation). |
| `name` | string | yes | The object to animate. |
| `rotation` | number[3] |  | [x, y, z] Euler angles in degrees, applied X then Y then Z. |
| `scale` | number[3] |  | [x, y, z] scale factors. [1, 1, 1] is unscaled. |
| `time` | number (at least 0) | yes | Seconds from the start, e.g. 0, 1.5, 4. |

## delete_keyframes

Remove keyframes from an object: all of them, one channel's, or only those at one time. When a channel loses its last key the object goes back to its own (unanimated) transform for it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `channel` | `location`, `rotation`, `scale` |  | Only this channel. Default all. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `name` | string | yes | The animated object. |
| `time` | number (at least 0) |  | Only keys at this time (within a millisecond). Default all times. |

## follow_path

Animate an object along a path: from 'start' to 'end' seconds it travels once along a curve through the points (a car on a road, a train on its track, a bird circling, a camera fly-through) and turns to face the way it goes, upright unless 'bank' leans it into the turns (a bike, a plane, a bobsleigh) or 'follow_up' lets it roll with the path (a roller coaster through a loop, a plane in a barrel roll). Before 'start' it waits at the first point, after 'end' it stays at the last; closed: true makes one lap back to the start. Points are in the parent's space if the object has a parent, else in the world. The path replaces the object's location keys, and while it faces along the path its rotation keys; scale keys still apply. Point a camera that follows a path at something with track_object. remove: true takes the path away.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bank` | number (-80 to 80) |  | Lean into the turns: the most it leans, in degrees, at the path's sharpest turn, less on gentler ones (a bike 20-40, a plane 30-60, a car 2-5 for body roll; negative leans outward). Default 0: upright. |
| `closed` | boolean |  | Come back to the first point at the end: a lap. Default false. |
| `end` | number (at least 0) |  | When it arrives, in seconds. Default 'start' + 5. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `facing` | `x`, `-x`, `y`, `-y`, `z`, `-z` |  | Which of the object's own axes is its front. Default -z for cameras and lights (the way they look) and -y for anything else (the side the front view sees, as in Blender): a car or a character modeled facing -y needs nothing. A model built facing +x takes "x". |
| `names` | string[] |  | Objects by name. |
| `stop` | boolean |  | Stop tracking instead; they keep their own rotation (or rotation keys) again. |
| `target` | string |  | The object to keep facing. |

## set_time

Move the scene to a moment of its animation, in seconds: the viewer and capture_view show it, and get_scene reports animated objects where they are then. Not an undo step.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `time` | number (at least 0) | yes | Seconds from the start. |

## save_scene

Save the whole scene to a .shapeword file so work can be continued later with open_scene: every object with its shape, modifiers, material and images, lights, cameras, environment and animation. Without 'path' it saves to the file last saved or opened. Saving over another existing file needs overwrite: true. A relative path is saved in Shapeword's working directory. (For other programs, use export_gltf instead.)

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `overwrite` | boolean |  | Replace an existing file other than the scene's own. Default false. |
| `path` | string |  | File path ending in .shapeword, e.g. "kitchen.shapeword". Default: the scene's current file. |

## open_scene

Replace the current scene with one saved in a .shapeword file. The current scene is not saved first (save_scene it if it matters), but undo brings it back. A relative path is read from Shapeword's working directory. Call get_scene afterwards to see what is in it.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `path` | string | yes | File path ending in .shapeword. |

## render_image

Render a final, photographic image through a camera by path tracing: soft shadows from the sun and every lamp, light bouncing between surfaces (color bleeding, lit shadows), real reflections of other objects, glowing materials that light their surroundings, and glass that bends light and casts tinted, lighter shadows. The remaining grain is filtered away (denoise, on by default) while edges and textures stay sharp. Slower than capture_view (seconds to minutes); use capture_view while building and render_image for the result. Uses the active camera unless 'camera' names one. The camera's fstop and focus (set_camera) blur what is out of focus. Give 'path' to also save a PNG; renders larger than 2048 pixels must be saved and come back shrunk. Animation: frame_start and frame_end (with fps, default 24) render every frame to numbered PNG files ('path' such as "renders/walk_####.png", # marking the frame number) and return a contact sheet of up to 16 of them; each frame takes up to max_seconds, so lower samples or size for long sequences.

Read-only: it does not change the scene.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bounces` | integer (1 to 32) |  | Light bounces after the first surface: more brightens deep interiors and lights things through several glass panes, and takes longer. Default 6. |
| `camera` | string |  | Camera to render through. Default: the active camera. |
| `clamp` | number (0 to 1000) |  | Brightest light one sample may add after bouncing off a rough surface (as Cycles' clamp indirect): lower removes rare bright speckles but dims strongly bounced light. Default 10; 0 for no limit. |
| `denoise` | boolean |  | Smooth away the remaining noise, keeping edges. Default true; turn off to see the raw samples. |
| `device` | `cpu`, `gpu`, `auto` |  | Where to render: cpu (default), or gpu for the graphics card through Vulkan (any card with a Vulkan driver, built-in graphics too), which leaves the processor free. The card gives the same picture, give or take the grain, for plain and node materials, patterns, pictures and texture maps, see-through and cut-out surfaces, subsurface scattering, glass, fog, volumes, every light, the skies, depth of field and motion blur; what it cannot take (volumes folded very often, very detailed moving meshes) is rendered on the processor, and the result's gpu_note says why. auto: the card when it can. |
| `fps` | number (1 to 240) |  | Frames per second of the animation. Default 24. |
| `frame_end` | integer (at least 0) |  | The last frame to render, inclusive. At most 1000 frames at a time. |
| `frame_start` | integer (at least 0) |  | Render an animation from this frame (time = frame / fps). Needs frame_end and path. |
| `gif` | boolean |  | Frames: also save the animation as one looping GIF next to them ("renders/walk_####.png" gives "renders/walk.gif"), at most 800 pixels wide, to watch or share it. Default false. |
| `height` | integer (16 to 4096) |  | Image height in pixels. Default 768. |
| `max_seconds` | number (1 to 600) |  | Stop early, with fewer samples, after this long. Default 60. |
| `motion_blur` | number (0 to 1) |  | Smear what moves during the shot, as a real camera does: how long the shutter stays open, as a share of one frame at fps (0.5 as in Blender and film; 1 smears the whole frame). Objects, bones, shape keys and the camera itself blur along their motion. Default 0: sharp. |
| `overwrite` | boolean |  | Replace existing files at 'path'. Default false. |
| `path` | string |  | Also save the image here, as a .png file. With frames: the file name pattern, # marking the frame number ("walk_####.png"); without #, "_####" is added before .png. |
| `samples` | integer (1 to 4096) |  | Samples per pixel at most: 16 for a quick look, 64 (default) for a good image, 256+ for a clean final one. Smooth parts of the picture (walls, sky) stop early, so the time goes where the noise is. |
| `skip_existing` | boolean |  | Frames: keep frames already saved at 'path' instead of rendering them again, to finish a long sequence over several calls (render 0-99, then 0-199 with skip_existing...). The GIF and video still get every frame. Default false. |
| `time` | number (at least 0) |  | Seconds into the animation. Default: the scene's time. |
| `video` | boolean |  | Frames: also save the animation as an H.264 .mp4 video next to them ("renders/walk_####.png" gives "renders/walk.mp4"), full size, which plays in any player, browser or video editor. Default false. |
| `width` | integer (16 to 4096) |  | Image width in pixels. Default 1024. |

## drop_objects

Let objects fall under gravity and settle where they come to rest, tumbling, sliding and piling onto each other and onto everything else: fruit into a bowl, a heap of rocks or crates, books tipped over on a shelf, pillows on a sofa, dice thrown on a table. Raise or turn them first (set_transform, scatter_objects) so they fall from where you want; they start at rest unless 'each' throws them. Each one (with everything attached to it) collides as the convex outlines of its parts and separate pieces, so a chair stands on four legs, but a cup cannot catch anything inside it; everything else that is visible stays put and collides as its exact shape, so things can land inside a bowl or under a table. Whatever moves from 'start' on (keyframes, a path, clips, a character bent by its bones: a swinging paddle, a moving platform, a kicking foot) pushes and carries them, and is not pushed back. 'each' sets per object how it grips, bounces and weighs, and how it is thrown. animate: true also records the fall as keyframes from 'start', to play or render. For neat placement on one surface place_on is quicker.

| Argument | Type | Required | Description |
|---|---|---|---|
| `animate` | boolean |  | Record the fall as location and rotation keys (replacing those they have), from 'start'. Default false: they just end up settled. |
| `bounce` | number (0 to 1) |  | How much speed a hit gives back: 0 (default) lands dead, 0.5 a lively ball. |
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `compound` | boolean |  | Each part and separate piece of an object collides as its own outline (default true). false: one outline around all of it, as Blender's default convex hull. |
| `each` | object |  | Per object, by name: {"friction", "bounce", "rolling" (as above, instead of the shared values), "density" (relative weight, default 1: 8 for iron among wooden blocks, 0.1 for a balloon), "velocity" [x, y, z] m/s and "spin" [x, y, z] degrees per second at the start (a throw, a rolled die)}. Where two meet, friction is between theirs and bounce the livelier. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `fps` | number (1 to 60) |  | With animate: keys per second. Default 24. |
| `friction` | number (0 to 2) |  | How much they grip what they touch: 0 ice, 0.5 (default) wood or plastic, 1 rubber. |
| `ground` | boolean |  | The ground plane z = 0 catches them. Default true. |
| `names` | string[] |  | Objects by name. |
| `rolling` | number (0 to 0.5) |  | Rolling resistance: how soon rolled or spun things stop turning. 0.005 a ball that should roll far (bowling, billiards), 0.05 (default) settles within seconds like a wooden floor, 0.2 carpet, grass or sand. |
| `start` | number (at least 0) |  | When the fall begins on the scene's timeline, in seconds: animated objects are where they are then and move on from there; with animate, the keys start there. Default 0. |
| `time` | number (0.1 to 60) |  | Seconds of falling at most; it stops sooner once everything is still. Default 10. |

## place_on

Move objects straight down until they rest on whatever is below them: another object or the ground. Use it instead of computing heights: a cup on a table, books on a shelf, a car on a road, a lamp on a desk. Cameras and lights go 'height' above the surface (a camera at eye height on hilly ground; aim it afterwards with set_transform look_at). 'onto' rests them on one object only (and first moves them over it if they are beside it). 'align' also tilts them to the surface (rocks on a slope, a sign on a ramp). 'direction' pushes another way instead, e.g. [1, 0, 0] against a wall. Objects are placed one after another, so later ones can rest on earlier ones (stacking). Children move along with their parent. Contact is found at vertices, so a very coarse shape resting on a single sharp edge may sink in slightly.

| Argument | Type | Required | Description |
|---|---|---|---|
| `align` | boolean |  | Tilt each object so its up axis follows the surface under its middle. Default false. |
| `direction` | number[3] |  | Direction to move in, world space. Default [0, 0, -1] (down). |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `gap` | number |  | Stop this many meters short of the surface. Default 0. |
| `ground` | boolean |  | The ground plane z = 0 holds up what has nothing else below it. Default true, or false when 'onto' is given. |
| `height` | number |  | Cameras and lights: meters above the surface to put them. Default 1.6 (eye height). |
| `names` | string[] | yes | Objects to move, in order. |
| `onto` | string |  | Rest only on this object, ignoring everything else. |

## align_objects

Line objects up along world axes by their bounding boxes: same bottom (side 'min' on 'z'), centered on each other ('center'), flush right edges ('max' on 'x'). They line up with 'to' (an object), with 'value' (a coordinate), or by default with the box around all of them. Each object moves as a whole, with its children.

| Argument | Type | Required | Description |
|---|---|---|---|
| `axes` | `x`, `y`, `z`[] | yes | World axes to align along, e.g. ["x", "y"] to center in plan. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `names` | string[] | yes | Objects to move. |
| `side` | `min`, `center`, `max` | yes | Which part of each box lines up: min (left/front/bottom), center, or max (right/back/top). |
| `to` | string |  | Line up with this object's box (it does not move). |
| `value` | number |  | Line up with this world coordinate instead. |

## distribute_objects

Space objects evenly along a world axis by their bounding boxes, in their current order along it. Without 'gap' the first and last stay put and the ones between get equal gaps (needs 3 or more). With 'gap' they are lined up from the first one with exactly that space between neighbors (a row of chairs 0.3 m apart; 0 makes them touch).

| Argument | Type | Required | Description |
|---|---|---|---|
| `axis` | `x`, `y`, `z` | yes | World axis to space them along. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `gap` | number |  | Meters between neighboring boxes. Default: equal gaps between the first and last. |
| `names` | string[] | yes | Objects to space out. |

## scatter_objects

Scatter copies of an object over the surface of another: trees on terrain, rocks on a beach, flowers in a bed, books on a table, crowds on a square. Copies rest on the surface with their bottom, get random turns about their up axis and random sizes, keep 'min_distance' apart, and by default only go where the surface faces up within 'max_slope' and is not covered by other objects, and only where the surface holds them up (not hanging over an edge or perched on a rim). The same 'seed' gives the same result. Objects attached to the source (set_parent: a crown on a trunk, a shade on a lamp) are copied with it, so build multi-part things as a parent with children and scatter the parent. Copies share the original's meshes and are attached to a group object ('group'), which you can move or hide (set_visibility) as one. The original stays where it is (hide it and its parts with 'hide_source').

| Argument | Type | Required | Description |
|---|---|---|---|
| `align_to_normal` | boolean |  | Tilt copies to the surface (rocks, grass on a slope). Default false: they stand upright (trees, people). |
| `avoid_objects` | boolean or string[] |  | Skip spots where a copy's bounding box would run into another object's (a tree through a table or a wall): true for every object, a list of names (a path, a house) for only those, false for none. Default true. |
| `count` | integer (1 to 5000) | yes | How many copies to place. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `group` | string |  | Name of the group object the copies are attached to. Default: '<source> scatter'. An existing empty group is reused. |
| `hide_source` | boolean |  | Hide the original afterwards. Default false. |
| `keep_apart` | boolean |  | Copies do not run into each other: each keeps its footprint clear of the others (trees, rocks, crates). Default true; false lets them overlap freely (grass tufts, leaves, pebbles). |
| `max_slope` | number (0 to 180) |  | Steepest surface in degrees from flat to use. Default 45: only ground-like parts; 90 includes walls; 180 everything. |
| `min_distance` | number (at least 0) |  | Least distance in meters between copies' base points. Default 0. Fewer copies are placed if they do not fit. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `mirror` | boolean |  | Also make the mirror image across x = 0 of every bone off the middle, named with Left/Right, .L/.R or _L/_R swapped. Its parts are the objects with the swapped names, if they exist. |

## bind_skin

Bind meshes to bones so they bend with them, with automatic weights as Blender's: each part follows the bones nearest to it that it can reach without leaving the mesh (one leg does not pull the other), blending smoothly at the joints. The shape after its modifiers is what bends, so subdivision and bevels bend too. The mesh then follows only its bones: move the root bone to move the character. Bind with the bones in their rest pose (as made). The result counts the vertices each bone moves; a bone that moves none is outside the mesh or hidden by nearer ones. 'preserve_volume' bends with dual quaternions (Blender's Preserve Volume): twisted wrists and sharply bent elbows and knees keep their thickness instead of pinching. 'smooth' blurs the weights over the surface for softer joints (also on imported weights). On meshes already bound, 'preserve_volume' or 'smooth' alone changes just that and keeps the binding. 'unbind' frees the meshes again.

| Argument | Type | Required | Description |
|---|---|---|---|
| `bones` | string[] |  | The bones to follow. Default every bone under 'root', or every bone in the scene. |
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `names` | string[] |  | Objects by name. |
| `preserve_volume` | boolean |  | Dual quaternion skinning: joints keep their volume when bent or twisted. Default false (linear, as glTF players bend). |
| `root` | string |  | A bone: it and every bone below it. |
| `smooth` | integer (0 to 20) |  | Rounds of weight smoothing over the surface (0 none, 2-5 softer joints). |
| `unbind` | boolean |  | Free the meshes from their bones; they keep their unbent shape. |

## pose_bones

Pose a skeleton: turn bones by XYZ Euler degrees from their rest pose (about their parent bone's axes, so a forearm bends the same way however the upper arm is turned), and/or let a hand or foot reach for a point or an object ('reach': the chain of bones above it turns so its tail gets there; an arm or leg is 2 bones, 'bend' says which way the elbow or knee points). Bound meshes bend and parts follow. With 'time' the pose is keyframed (as set_keyframe rotation keys) to make an animation; keys hold before the first and after the last, so key the starting pose too. Without 'time' the pose is the bones' still pose. 'rest' first puts every bone back as it was made.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `pace_path` | boolean |  | Fit a walk or run to the path its character follows: speed from ground_speed, looping over the path's time. |
| `repeat` | number |  | Times through the clip; 2.5 stops halfway through the third. Default 1. |
| `speed` | number |  | Playback speed: 2 plays it twice as fast. Default 1. |
| `start` | number (at least 0) |  | Seconds. Default: where the last play on the clip's objects ends (0 if none). |
| `until` | number (at least 0) |  | Loop until this time (seconds) instead of giving 'repeat'. |

## create_shape_key

Give a mesh another shape it can blend into: a smile, a blink, a breath, a bulge, a dent, a door panel pushed in. Shape keys (Blender's name; glTF calls them morph targets) are offsets of the mesh's vertices, blended in by a weight (set_shape_key; 1 is the whole shape, 0.5 half, keys add up) that can be keyed and played in clips. Make one from deformer modifiers (from_modifiers: add a displace, bend, twist or taper modifier, then turn it into a key: the modifier is set to do nothing and the key, at weight 1, keeps the look), from another object with the same vertices (from_object: a duplicate reshaped with edit_faces move or scale, or any change that keeps the vertex count), or by pulling the surface near a point (pull: a soft bulge or dent, like Blender's proportional editing). Keys are made for the shape after the modifiers and before bones bend it, so they work on skinned characters too. delete: true removes a key.

| Argument | Type | Required | Description |
|---|---|---|---|
| `delete` | boolean |  | Remove the key 'key' instead, with its keyframes. |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `interpolation` | `smooth`, `linear`, `step`, `ease_in`, `ease_out`, `ease_in_out`, `back`, `bounce`, `elastic` |  | With 'time': how the weights move to the next key. Default smooth. |
| `name` | string | yes | The mesh. |
| `remove_keys` | string[] |  | Delete the keyframes of these shape keys. |
| `time` | number (at least 0) |  | Keyframe the weights at this time in seconds. |
| `values` | object |  | Key name -> weight, e.g. {"Smile": 1, "Blink": 0}. |

## simulate_cloth

Make objects cloth and let them fall, drape and fold over everything else: a tablecloth over a table, a blanket or sheet on a bed, a towel over a chair, a curtain hanging from its rail (pin 'top'), a flag on a pole (pin the side at the pole, add wind). Start from a plane or a few planes placed above or where they hang (a curtain: a plane stood upright); the mesh is refined to 'resolution' first, so a plain plane is fine. fabric sets weight and stiffness like Blender's presets: silk flows, cotton (default) drapes, denim and leather fold in wide stiff curves, rubber is heavy and springy. Everything else visible holds it up as its exact shape, as does the ground. Whatever moves in the scene from 'start' on (animated, on a path, playing clips, or bent by its bones: a walking character, a swinging door) moves through the cloth and drags it along. 'pin_to' holds the pinned vertices on an object and carries them with it: a cape (a plane behind a character, its top at the shoulders) with pin 'top' and pin_to the character follows the walk (parent the cape to the character first, so it starts on its back wherever the walk has taken it at 'start'); without 'pin', the vertices touching the object are held. The objects end up draped (their modifiers applied); animate: true instead records the motion as shape keys from 'start' to play, render or export.

| Argument | Type | Required | Description |
|---|---|---|---|
| `animate` | boolean |  | Record the motion as shape keys from 'start' instead of just ending up draped. Default false. |
| `collection` | string |  | Every object in this collection (with or instead of 'names'). |
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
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

## undo

Undo the most recent scene changes. Use it to back out of a change that did not look right.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `steps` | integer (at least 1) |  | How many changes to step through. Default 1. |

## redo

Redo changes that were undone. Only possible until a new change is made.

| Argument | Type | Required | Description |
|---|---|---|---|
| `expected_revision` | integer (at least 0) |  | Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has changed the scene since, the command does nothing and fails, so you can look again before editing. Use it when other agents may edit the same scene. |
| `steps` | integer (at least 1) |  | How many changes to step through. Default 1. |

## capture_view

Render the scene to an image so you can see it. Use it after building or changing something to check shapes, proportions, placement and colors. 'current' shows the scene from a three-quarter view above (or, when Shapeword was started with its own window, what that window shows); the other views look from that side and frame the whole scene, or only the 'focus' objects. Front looks along +Y, right looks along -X, top looks down. 'camera' renders through the scene's active camera (or the one named in 'camera') as a final image, without the grid and the markers that show lights and cameras. 'time' shows a moment of the animation (default: the scene's time, see set_time). 'shading' wireframe or xray shows the edges of the meshes, or sees through the surfaces. Frames: frame_start (and frame_end, default the end of the animation) with a 'path' ending in .mp4 or .gif save a quick preview of the animation drawn this way, in seconds where render_image takes minutes, to check timing and motion before the final render; it returns a contact sheet of up to 16 frames.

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
