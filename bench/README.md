# Timing tests

The same work in Shapeword and in Blender, to see where Shapeword is slow and to keep it from getting
slower. Needs Python 3 and Blender 5.2; the render comparison also needs Pillow (`pip install pillow`).

## Modeling: `ops.py`

```powershell
python bench/ops.py shapeword build/release/app/shapeword.exe --repeat 3 --out sw.json
& "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" -b --factory-startup --python bench/ops.py -- blender --repeat 3 --out bl.json
```

`--only boolean_40,array_1000` runs some cases. Each case starts from an empty scene and reports the
median time and the triangle count of the result, so you can check that both sides did the same work.

- Shapeword is driven over MCP exactly as an AI client drives it, so every time includes the JSON
  round trip (well under a millisecond).
- Blender runs headless through bpy. A modifier's time is the time to evaluate the dependency graph
  and get the evaluated mesh, which is when Blender actually does the work.

| Case | What it does |
|---|---|
| `boolean_40` | 40 thin cylinders (spread evenly over directions) cut out of a 64x32 sphere; in Blender one Boolean modifier with a collection operand, exact solver |
| `boolean_live_edit` | The same 40 holes kept as modifiers, then one hole moved: the time to cut again |
| `bevel_after_boolean` | A 1 cm, 3-segment bevel on the result (in Blender the boolean is applied first) |
| `decimate_sphere` | A 64x32 sphere subdivided 3 levels (262k triangles) decimated to a tenth |
| `weld_array` | 1,000 touching cubes in a row, welded at 0.1 mm into one bar |
| `remesh_boolean` | The 40-hole result rebuilt from 2 cm voxels (Blender's voxel remesh) |
| `drop_pile` | 100 cubes and balls in a loose block dropped onto the ground: `drop_objects` with 5 s at most, against Blender rigid bodies (convex hull, passive ground) stepped through 120 frames at 24 fps |
| `cloth_drape` | A 2 m plane dropped over a table (a top on four legs): `simulate_cloth` cotton at 2/64 m (4,225 vertices) for 5 s, against Blender cloth on a grid of 64 subdivisions with the cotton preset (quality 5, self collision, 8 mm collision distance) stepped through 120 frames at 24 fps |
| `subdivision_torus` | A 48x12 torus subdivided 4 levels (295k triangles) |
| `array_1000` | A 32x16 sphere repeated 1,000 times (960k triangles) |
| `terrain` | A 200 m plane subdivided 5 levels and displaced |
| `gltf_export_import` | The 960k-triangle array written as `.glb` and read back |
| `extrude_cap` | The top of a 256x128 sphere (faces within 40 degrees of up) inset 2 cm and pulled out 10 cm: `edit_faces` against bmesh `inset_region` and `extrude_face_region` |
| `skin_bind` | A 256x128 sphere scaled into a 4 m capsule (32k vertices) bound to a chain of 16 bones: `bind_skin` against Blender's parent with automatic weights (bone heat) |
| `skin_pose` | Then every bone of the chain turned 10 degrees: `pose_bones` against setting the pose bones' rotations and evaluating the armature modifier |
| `rig_import` | That capsule with two seconds of keys on all 16 bones, exported as `.glb` and imported: `import_gltf` against Blender's glTF importer, on the same file (the Shapeword run writes it, so run it first) |
| `clip_sequence` | That file's animation as a clip, four times through and then four times at double speed blended in over 0.3 s, baked into a `.glb`: `play_clip` and `export_gltf` against NLA strips and Blender's glTF exporter (scene animation); after `rig_import` |
| `morph_import` | A 32k-vertex ball with eight shape keys pulled out of it, their weights keyed over two seconds, exported as `.glb` (morph targets) and imported: `import_gltf` against Blender's glTF importer, on the same file (the Shapeword run writes it) |
| `table_edit` | A 0.7 m high table with 199 boxes on it made 20 cm taller: one `apply_scene` with the table's new dimensions, the boxes following, against a script that raises the top's vertices, finds what stands on it and moves each |
| `scatter_5000`, `check_scene_5000`, `capture_5000`, `command_latency` | Shapeword only: 5,000 stones scattered on a field, the scene check over them, a 1024x768 `capture_view`, and a small edit in that scene |

## Importers against Blender's own test files: `blender_io.py`

Blender's importer tests (FBX, OBJ, STL, PLY) live in the
[blender-test-data](https://projects.blender.org/blender/blender-test-data) repository, folder
`io_tests` (about 15 MB; how to fetch only that folder is at the top of the script). Each file is
imported in Blender 5.2 and in Shapeword with default options, at the first frame of its first
animation, and compared by world-space triangles, bounds (within 0.1% of the size) and surface area
(0.5%), plus the length of the longest animation. Bone, camera and light counts and base colors are
listed as notes: Shapeword drops leaf bones that move nothing.

```powershell
& "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" -b --factory-startup --python bench/blender_io.py -- blender DATA/io_tests --out bl_io.json
python bench/blender_io.py shapeword build/release/app/shapeword.exe DATA/io_tests --out sw_io.json
python bench/blender_io.py compare bl_io.json sw_io.json --html io_report.html
```

## Rendering: `render.py`

```powershell
python bench/render.py build/release/app/shapeword.exe build/release/tests/shapeword_bench.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" --samples 64,256 --reference 1024
```

The scenes in `scenes/` (a glass bottle in a studio, a closed room lit by a lamp and a window, a
field of rocks with a chrome ball, and `volumes`: ground fog with a spot light's beam, a block of
smoke, a glowing ball of gas and a glass of tinted water) are built in Shapeword through MCP, saved,
and exported as `.glb` for Blender. `blender_render.py` matches the lights, the studio surroundings
and the camera for Cycles (CPU); for `volumes` it builds the fog (with its height falloff as nodes) and
a Principled Volume in each volume object. `--scenes volumes` renders one scene. Then each engine renders:

- **fixed**: exactly N samples per pixel, no adaptive sampling and no denoiser, so the path tracers
  are compared on their own. Noise is the RMS difference (8-bit sRGB) from that engine's own
  1024-sample reference. Efficiency is how long each engine needs for the same noise: since noise falls
  with the square root of the samples, `(t_blender * noise_blender^2) / (t_shapeword * noise_shapeword^2)`.
  Above 1, Shapeword gets there sooner.
- **default**: each engine's defaults at the largest N, adaptive sampling and denoiser included, for
  time and a side-by-side picture.
- The two references are also compared with each other, to check that both engines rendered the
  same scene.

`--gpu` renders Shapeword's side on the graphics card (Vulkan) while Cycles stays on the CPU; scenes
the card renderer cannot take (volumes folded very often, very detailed moving meshes) fall back
to the processor, and the bench prints the reason.

Run timing tests on a quiet machine: other programs using the CPU change the results, the renders
most of all.

Results and temporary files go to `%TEMP%\shapeword_bench`.

## Animation: `animation.py`

```powershell
python bench/animation.py build/release/app/shapeword.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" --frames 48 --samples 16
```

Six balls and boxes hop, roll and turn across a floor for two seconds in front of a fixed camera. The
scene is built in Shapeword through MCP and exported as `.glb`, so Blender renders the same keyframes
(its glTF importer puts second 1 at frame 24, as Shapeword does at 24 fps). Both engines then make an
H.264 `.mp4` of frames 0-47 at 320x240:

- **final**: `render_image` with `motion_blur` 0.5 and `video` true, against Cycles (CPU, the same
  samples, adaptive sampling and denoiser on, motion blur with shutter 0.5, FFMPEG H.264).
- **preview**: `capture_view` over the frames into an `.mp4`, against Blender's Workbench engine
  (the solid viewport look) rendering the same frames to H.264.

Shapeword's time is from the request to the finished file; Blender's is its `render(animation=True)`
call (the whole run, with start-up and import, is printed too).

## Texture maps: `maps.py`

```powershell
python bench/maps.py build/release/app/shapeword.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" --size 2048 --samples 64
```

Five 2048x2048 pictures are painted with numpy: a color, a normal, a roughness, a metallic and an
emission map of metal panels with grooves, rivets, worn edges and glowing strips. They go on a ball
(UVs from `uv_project` sphere) and are tiled on a floor with `set_material`, and the scene is exported
as `.glb`. Then:

- **import**: that `.glb` read into an empty scene, `import_gltf` against Blender's glTF importer.
- **render**: the imported scene at 640x480, `render_image` against Cycles (CPU, the same samples,
  adaptive sampling and denoiser on both), and how far the two pictures are apart.

Last run: import 0.26 s against 0.62 s, render 6.3 s against 17.2 s, the pictures 3.7/255 apart on
average. The visible difference is the far floor, slightly softer in Shapeword. Needs numpy and Pillow.

## Cut-out leaves: `alpha.py`

```powershell
python bench/alpha.py build/release/app/shapeword.exe "C:\Program Files\Blender Foundation\Blender 5.2\blender.exe" --leaves 4000 --samples 64
```

A leaf picture is painted with numpy (a pointed oval with a midrib and veins, transparent around it)
and put on a small plane, cut out along its alpha (`alpha_mode` mask). 4,000 copies are scattered
over a ball, tilted out from it, as the crown of a tree on a trunk above the ground; the ball is then
removed and the scene exported as `.glb` (the leaves share one mesh). Then:

- **import**: that `.glb` read into an empty scene, `import_gltf` against Blender's glTF importer.
- **render**: the imported tree at 640x480, `render_image` against Cycles (CPU, the same samples,
  adaptive sampling and denoiser on both), and how far the two pictures are apart.

Last run: import 0.22 s against 8.1 s, render 5.6 s against 10.3 s, the pictures 4.4/255 apart on average; Shapeword's leaves come out slightly lighter. Needs numpy and Pillow.

## Test drives: `drives/drive.py`

```powershell
python bench/drives/drive.py --exe build/release/app/shapeword.exe --label new --out C:\temp\drives
```

How much work a scene is for an AI client. A fresh Claude Code session, with only the Shapeword tools and
none of your settings, builds each of the six scenes in `drives/scenes.json` from a written brief and then
makes one follow-up change ("make the desk 20 cm taller and 40 cm wider"). The script counts turns, calls,
tokens, typed heights and placement warnings, runs `check_scene` on both saved scenes and draws them, so look
at the pictures too: few calls for a poor scene is no gain. It needs Claude Code signed in and uses its quota:
the six scenes took about 20 minutes of sessions and $7.15 at API prices. `--budget` caps each scene.

Shapeword 1.32.0, one run per scene, Claude Opus 5.6 at medium effort, 2026-12-22 (`drives/baseline-1.32.json`):

| Scene | Build: calls (turns) | Typed heights | Change: calls (turns) | Typed heights | Input tokens | Output tokens |
|---|---|---|---|---|---|---|
| Living room | 72 (8) | 30 | 28 (3) | 15 | 1,287k | 22.0k |
| Forest | 58 (8) | 14 | 42 (6) | 8 | 1,762k | 18.4k |
| Product shot | 32 (7) | 2 | 8 (3) | 3 | 982k | 8.7k |
| Village | 108 (9) | 40 | 30 (5) | 8 | 2,105k | 29.6k |
| Bathroom | 56 (5) | 28 | 16 (3) | 11 | 920k | 19.7k |
| Desk | 56 (6) | 27 | 34 (4) | 18 | 1,136k | 18.3k |
| **Sum** | **382 (43)** | **141** | **158 (24)** | **63** | **8,193k** | **116.7k** |

- Input tokens count everything the model reads again each turn; 407k of the sum were new, the rest came from
  the prompt cache. The first turn alone is about 82k, nearly all of it the tool list and instructions.
- Typed heights are places given with a z other than 0, cameras and lamps left out. They include things that
  hang on a wall and parts of one object, not only things that rest on something. The tables here count every call,
  also rejected ones; they are counted again, more fairly, [at the end](#typed-heights-counted-again).
- Placement warnings (buried, or left behind when their support changed): 4 while building, 99 in the
  changes. 97 of those came from the forest, where each plant put back on the higher hills named its neighbors
  as left behind. Compare the other scenes separately.
- One run of a scene differs from the next, so compare sums, and rerun a scene before reading much into it.

The same six scenes since then, building and changing together, again one run each (2026-12-22): with
`run_tools`, recipes and relations (`drives/relations.json`), and with `apply_scene` as well
(`drives/document.json`):

| Scene | Calls: 1.32 | Relations | `apply_scene` | Input tokens: 1.32 | Relations | `apply_scene` |
|---|---|---|---|---|---|---|
| Living room | 100 | 24 | 15 | 1,287k | 922k | 863k |
| Forest | 100 | 29 | 41 | 1,762k | 984k | 1,760k |
| Product shot | 40 | 10 | 9 | 982k | 672k | 562k |
| Village | 138 | 18 | 51 | 2,105k | 1,088k | 1,720k |
| Bathroom | 72 | 8 | 7 | 920k | 684k | 562k |
| Desk | 90 | 11 | 6 | 1,136k | 662k | 532k |
| **Sum** | **540** | **100** | **129** | **8,193k** | **5,012k** | **5,999k** |

- Typed heights were 204, 168 and 190; turns 67, 57 and 63; the cost at API prices $7.15, $5.67 and $6.25.
- `apply_scene` did not save tokens over the build before it: the four smaller scenes took 14% fewer,
  the forest and the village 68% more. Most of the cost is the tool list, read again each turn, so what counts is the number of turns.
- In the forest, `scatter_objects` set no relations, so raising the hills meant placing every tree again. Since
  then scattered copies follow the ground: see the next table.
- Between the two runs `drive.py` learned to count heights inside `apply_scene`. After the last run one more
  fix went in (naming an object's kind again keeps its other arguments), which these numbers do not include.

With the short tool list and `tool_help`, scattered copies that follow the ground, and cameras that frame things
(`drives/kept.json`, one run each, 2026-12-23), against the `apply_scene` run above:

| Scene | Calls: before | Now | Input tokens: before | Now |
|---|---|---|---|---|
| Living room | 15 | 24 | 863k | 567k |
| Forest | 41 | 31 | 1,760k | 665k |
| Product shot | 9 | 8 | 562k | 295k |
| Village | 51 | 21 | 1,720k | 776k |
| Bathroom | 7 | 19 | 562k | 675k |
| Desk | 6 | 14 | 532k | 346k |
| **Sum** | **129** | **117** | **5,999k** | **3,325k** |

- The first turn is about 12,500 tokens; it was about 62,800. That is where most of the saving comes from: there were
  74 turns against 63. The cost at API prices was $4.81 against $6.25. The bathroom took more than before (19 calls against 7).
- The forest change took 11 calls and the village change 4: the plants came along when the hills rose.
- Typed heights were 181 against 190, so no real change. Placement warnings were 18 against 197, and nearly all the difference is the forest.
- 16 calls failed, against 4. Nine were tools listed without their arguments, called with lists and numbers written as
  text; four gave `look_at` inside `light` or `camera`; two put a camera on the ground; one gave no pattern as null. All of these are accepted now, after
  this run, so its numbers include the failures.

The same day again with those causes fixed (`drives/fixed.json`, one run each):

| | Before the fixes | After |
|---|---|---|
| Calls (failed) | 117 (16) | 115 (3) |
| Turns | 74 | 66 |
| Input tokens | 3,325k | 3,195k |
| Output tokens | 82.6k | 88.4k |
| Cost at API prices | $4.81 | $5.18 |
| Typed heights | 181 | 156 |
| Placement warnings | 18 | 91 |

- None of the three failures left is of the kinds that were fixed.
- The forest change took 27 calls against 11. The trees followed the hills, but stood up to 1.3 m too deep in the
  slopes, and the AI checked and corrected them. `scatter_objects` works out how far to sink a copy from the width of
  the whole tree, crown included, not of the trunk. Fixed after this run: the same change now puts them
  0.21 m deep at most, 0.08 m typically.
- 41 of the warnings are the forest's and 35 the living room's. Each picture repeats them, and many are about things set
  into each other on purpose, such as a window frame in its wall. Since this run each problem is written out once
  and then only counted.

And with those two changed (`drives/once.json`, 2026-12-23, one run each, before node materials, the graphics card and
sculpting were merged in):

| | `fixed.json` | `once.json` |
|---|---|---|
| Calls (failed) | 115 (3) | 105 (1) |
| Turns | 66 | 65 |
| Input tokens | 3,195k | 2,954k |
| Output tokens | 88.4k | 86.2k |
| Cost at API prices | $5.18 | $4.75 |
| Typed heights | 156 | 163 |
| Placement warnings | 91 | 88 |

- The forest change took 12 calls against 27: no tree had to be set down again.
- 77 of the warnings are the forest's, nearly all of them crowns that grow into each other, each named once. The other
  five scenes gave 11, against 50.

With crowns that may grow into each other, and `main` merged in (`drives/crowns.json`, 2026-12-23, one run each):

| | `once.json` | `crowns.json` |
|---|---|---|
| Calls (failed) | 105 (1) | 100 (0) |
| Turns | 65 | 63 |
| Input tokens | 2,954k | 2,957k |
| Output tokens | 86.2k | 87.5k |
| Cost at API prices | $4.75 | $4.96 |
| Typed heights | 163 | 165 |
| Placement warnings | 88 | 19 |

- The forest gave 2 warnings against 77. 13 of the 19 left are the desk's, nearly all about the leaves of its potted
  plant: they were scattered over a crown that was not itself scattered or made by `create_tree`.
- Fewer warnings did not make the scenes cheaper: tokens and cost are the same within what one run differs from the next.
- The merge brought node materials and sculpting. The village opened one material as a graph; nothing was sculpted.

With scattered copies that may touch what they were scattered on (`drives/leaves.json`, 2026-12-23, one run each):

| | `crowns.json` | `leaves.json` |
|---|---|---|
| Calls (failed) | 100 (0) | 102 (5) |
| Turns | 63 | 64 |
| Input tokens | 2,957k | 2,818k |
| Output tokens | 87.5k | 93.7k |
| Cost at API prices | $4.96 | $4.78 |
| Typed heights | 165 | 203 |
| Placement warnings | 19 | 5 |

- 4 of the 5 warnings left are the bathroom's: a lamp in its base, a band on a towel, knobs on a tap. The desk's plant had no scattered leaves
  this time; the living room's had, and none was named.
- The failed calls are five different slips (a bevel too wide for its edges, a preset and a bump out of range, two
  names that were not there).
- Forest, product shot and living room were run again: their first sessions got no tools. The first start of a newly
  copied program took 46 s here, later ones 0.3 s, and a session waits 60 s. Start a new build once by hand before
  the drives.

With rejected descriptions kept for correction (`drives/again.json`, 2026-12-23, one run each):

| | `leaves.json` | `again.json` |
|---|---|---|
| Calls (failed) | 102 (5) | 91 (0) |
| Turns | 64 | 57 |
| Input tokens | 2,818k | 2,528k |
| Output tokens | 93.7k | 81.4k |
| Cost at API prices | $4.78 | $4.42 |
| Placement warnings | 5 | 2 |

- No call was rejected, so none was corrected: what a correction saves was only tried by hand. The village description
  rejected in `leaves.json` took 110 characters to correct instead of 7,215 to send again.
- Four sessions that began on a busy computer got no tools; `drive.py` now starts such a session again.

Version 1.34.0 (`drives/1.34.json`, 2026-12-23, one run each), with 77 tools:

| | `again.json` | `1.34.json` |
|---|---|---|
| Calls (failed) | 91 (0) | 86 (3) |
| Turns | 57 | 63 |
| Input tokens | 2,528k | 2,637k |
| Output tokens | 81.4k | 77.7k |
| Cost at API prices | $4.42 | $4.42 |
| Placement warnings | 2 | 7 |

- The three failed calls were rejected descriptions, and the AI corrected each with `again` at the first try: 254, 112
  and 113 characters instead of 7,620, 1,861 and 7,546 to send again.
- Four of the seven warnings are the bathroom's (the taps' and shower's parts run into each other), two the living
  room's and one the village's.

Version 1.34.1 (`drives/1.34.1.json`, 2026-12-23, one run each), which changes only the viewer window: the tools are
those of 1.34.0, so the difference shows how much one run differs from the next.

| | `1.34.json` | `1.34.1.json` |
|---|---|---|
| Calls (failed) | 86 (3) | 145 (2) |
| Turns | 63 | 68 |
| Input tokens | 2,637k | 3,390k |
| Output tokens | 77.7k | 89.1k |
| Cost at API prices | $4.42 | $5.09 |
| Placement warnings | 7 | 29 |

- 27 of the 29 warnings are one thing: leaves scattered low in the living room's plant pot, each reported by itself.
- The village took 61 calls instead of 19, 31 of them `raycast` to measure the ground.
- Both failed calls were the village's AI trying a shell, which it does not have, to read a `tool_help` answer that
  Claude Code had saved to a file. No scene description was rejected.

### Which looks better: `drives/judge.py`

```powershell
python bench/drives/judge.py --exe build/release/app/shapeword.exe --out C:\temp\drives 1.34.1 new
```

Counts say nothing about the picture. This takes the scenes two test drives saved, renders both with the same program
through their own cameras, and has a Claude that is not told which is which compare each pair: does it show what the
brief asks for, which has fewer faults, which looks better, which is better all in all. Every pair is judged twice with
the pictures swapped, so a liking for the first picture cancels out and shows. With six scenes, before and after their
change, that is 12 pairs; the output says how likely the result is by chance, and a lead of 9 to 3 still is 15% likely.

### Typed heights, counted again

The counts above include calls that were rejected, so a description sent twice counted twice, and places relative to
a parent, which stay right when the parent moves. `drive.py` now counts only what was carried out, and parts with a
parent by themselves. The same logs counted this way (`drive.py --recount`; the result files hold these numbers as
`written_z` and `written_z_parts`):

| Run | As counted above | Free heights | Parts, relative to their parent |
|---|---|---|---|
| `baseline-1.32.json` | 204 | 195 | 9 |
| `relations.json` | 168 | 150 | 18 |
| `document.json` | 190 | 77 | 63 |
| `kept.json` | 181 | 38 | 96 |
| `fixed.json` | 156 | 69 | 82 |
| `once.json` | 163 | 45 | 94 |
| `crowns.json` | 165 | 83 | 82 |
| `leaves.json` | 203 | 73 | 98 |
| `again.json` | | 73 | 90 |
| `1.34.json` | | 56 | 74 |
| `1.34.1.json` | | 67 | 122 |

- Free heights are down from 195 to between 38 and 83 since `apply_scene`. The runs since then differ by chance more
  than by what was changed between them.
- The rise from 165 to 203 was not one: 32 of the 203 were in rejected calls. Without them it is 171 against 165.
- Things on a wall, placed with `against` and a height, count as free.
