<div align="center">

# Shapeword

**A 3D engine your AI drives.**

Describe a scene to Claude, or any MCP client, and it builds it in Shapeword while you watch:
modeling, materials, lights, layout, animation and a path-traced final render.

[![build](https://github.com/thenail/shapeword/actions/workflows/build.yml/badge.svg)](https://github.com/thenail/shapeword/actions/workflows/build.yml)
[![version](https://img.shields.io/badge/version-1.37.0-blue)](docs/ROADMAP.md)
[![license: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
![platforms: Windows, Linux, macOS](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-lightgrey)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)
[![MCP server](https://img.shields.io/badge/MCP-stdio%20server-8A2BE2)](https://modelcontextprotocol.io)
[![Shapeword on Glama](https://glama.ai/mcp/servers/thenail/shapeword/badges/score.svg)](https://glama.ai/mcp/servers/thenail/shapeword)

One small executable written in C++20, for Windows, Linux and macOS. No Python, no Blender and no API key.

*There are downloads for all three. The Linux and macOS ones pass the full test suite in CI, but I have no Mac or
Linux machine to try them on by hand: [reports are very welcome](https://github.com/thenail/shapeword/issues).*

**[Try it in your browser](https://demo.shapeword.app)** · [shapeword.app](https://shapeword.app) · [Microsoft Store](https://apps.microsoft.com/detail/9P6D63SP6M8M)

![A lunar lander with glowing panels, copper pipes and engine bells, standing on a lit landing pad](docs/images/lander.jpg)

</div>

## Gallery

**Watch them being built.** The browser demo puts these models together step by step: the [noodle bar](https://demo.shapeword.app/#noodlebar), [lander](https://demo.shapeword.app/#lander), [robot](https://demo.shapeword.app/#robot), [watch](https://demo.shapeword.app/#watch), [camera](https://demo.shapeword.app/#camera), [synthesizer](https://demo.shapeword.app/#synth), [orrery](https://demo.shapeword.app/#orrery), [glass sculpture](https://demo.shapeword.app/#glass), [stove](https://demo.shapeword.app/#stove) and [car](https://demo.shapeword.app/#car).

| | |
|---|---|
| ![A ramen bar at night with paper lanterns and blue neon signs](docs/images/noodlebar.jpg) | ![A modular synthesizer in a walnut case, with patch cables and glowing displays](docs/images/synth.jpg) |
| ![A brass orrery: an amber glass sun, glass planets and stone moons on toothed wheels](docs/images/orrery.jpg) | ![Three linked rings of blue, amber and green glass around a stack of chrome balls](docs/images/glass.jpg) |
| ![A round wood stove with white reeded tiles, a fire behind curved glass and birch logs below](docs/images/stove.jpg) | ![An electric car without its outer body: blue frame, brown seats, wheels, springs and cables in the open](docs/images/car.jpg) |
| ![A tin robot with glowing valves under a glass dome](docs/images/robot.jpg) | ![The robot being put together from the feet up](docs/images/robot-build.gif) |
| ![A watch movement with brass gears, steel bridges and ruby jewels](docs/images/watch.jpg) | ![A chrome rangefinder camera with a brass lens](docs/images/camera.jpg) |
| ![A hexagonal planter and saucer turning on a turntable, loaded from a 3MF print file](docs/images/print_turntable.gif) | **From a 3D print file to a turntable.** A planter and saucer checked with `check_print`, saved as 3MF and loaded back as a design from Claude's 3D Builds or a slicer would be, then rendered turning. Swap in your own 3MF to show off a print. |

![A toy rocket three times: grey as it comes out of its 3MF file, in silk red and silver on a shelf beside books, and close up with its printed layers showing](docs/images/present_print.jpg)

**From a 3D print file to product pictures, in one call.** Left, a 3MF without its colors; then two pictures `present_model` made of it.
It takes 3MF and STL files, from Claude's 3D Builds, a slicer or CAD, and you can try it [in the browser](https://demo.shapeword.app) with a print of your own.

*An AI built and rendered every image here with Shapeword. The lander, noodle bar, synthesizer, orrery, glass sculpture, stove, car, robot, watch
and camera come from the scripts in [showpieces/](showpieces/); the [turntable](examples/print_turntable.json) and the [rocket](examples/present_print.json) are example scripts
you can run yourself.*

## Why it suits an AI

- **It sees its work.** `capture_view` returns a picture of the scene in a fraction of a second.
  `render_image` path-traces a denoised final image, a GIF or an H.264 video.
- **It is told about its mistakes.** Every capture and render runs a scene check. The check warns
  about things that are hard to spot in a picture: flickering faces, objects floating or buried, a
  camera stuck behind something, or a roof left hanging above its house. Each warning names the
  objects and the fix.
- **A whole scene in one call.** `apply_scene` takes a whole room, or a change to it, as one description:
  what each thing is, what it is made of and what it stands on.
- **It never works out heights by hand.** `place_on`, `drop_objects` and `scatter_objects` put
  things where they belong. Ready-made trees, rocks and furniture arrive finished.
- **Nothing is lost.** Modifiers stay adjustable. Undo goes back 200 steps. Several agents can work
  on one scene without overwriting each other.
- **The tools describe themselves.** The AI starts with a short list of the 87 tools and asks `tool_help`
  for the arguments of those it needs. [docs/TOOLS.md](docs/TOOLS.md) is generated from the same descriptions.

## Who it is for

Shapeword is for scenes, pictures and motion: product shots, rooms and landscapes, game assets,
animated characters, turntables and short films. It runs on your machine, under any MCP client, and
headless in scripts and CI, so an agent can build and render 3D as one step of a larger job.

If you want to design something to make with your hands, such as a printed part, a shelf or a toy
with gears, start with [Claude's 3D Builds](https://claude.com/resources/articles/claude-3d-builds)
in claude.ai. It is made for that: physics and stress tests, parts lists and assembly steps.
The two work together through 3MF, which both read and write: a design from 3D Builds can be staged,
lit, rendered and animated in Shapeword (`present_model` does it in one call), and a part modeled in Shapeword, checked with
`check_print`, can be opened in 3D Builds or a slicer. Shapeword is an independent open-source
project, not part of Claude.

## Quick start

1. On Windows, paste this in PowerShell:

   ```powershell
   irm https://shapeword.app/install.ps1 | iex
   ```

   On Linux (x64) or macOS (Apple silicon), paste this in a terminal:

   ```sh
   curl -fsSL https://shapeword.app/install.sh | sh
   ```

   It downloads the newest release, checks it against the release's checksums, registers it with Claude Desktop
   and Claude Code, and makes a first picture. It needs no administrator rights; run it again to update.
2. Restart Claude. Open **Shapeword** from the Start menu (`shapeword --watch` on Linux and macOS) so you can watch.
3. Ask your AI:

   > *Build a breakfast table by a window: a coffee cup, a stack of pancakes and a vase of flowers in the morning
   > sun. Build it piece by piece so I can watch it come together, then render it.*

Or get it from the [Microsoft Store](https://apps.microsoft.com/detail/9P6D63SP6M8M), which also keeps it up to date (a new version can take some days to
get there). Start Claude once, then run `shapeword --setup` in a terminal instead of step 1.

To see what the installers do first, read [install.ps1](packaging/online/install.ps1) and
[install.sh](packaging/online/install.sh), or download a package from the
[releases](https://github.com/thenail/shapeword/releases) and [install it by hand](docs/GUIDE.md#by-hand).

For any other MCP client, configure a stdio server that runs `shapeword.exe --mcp`.
[Install](docs/GUIDE.md#install) covers the options, `--setup --dry-run` and uninstalling.

You can also try it without an AI. The `examples/` folder holds scripts of the same tool calls an AI
makes:

```powershell
shapeword --run examples/walk.json --out renders
```

## What it can do

| Area | Highlights |
|---|---|
| **Modeling** | Primitives and rounded boxes; [extrusions, lathes, lofts and tubes along 3D paths](docs/GUIDE.md#mcp-tools); terrain worn by water; 3D text in installed fonts; [face editing](docs/GUIDE.md#face-editing) (extrude, inset, grids of windows); [sculpting described in words](docs/GUIDE.md#sculpting) (raise, carve, crease, folds, wrinkles); booleans through Manifold; [grass, fur and hair](docs/GUIDE.md#grass-fur-and-hair) grown out of any surface |
| **Modifier stack** | [15 modifiers that stay adjustable](docs/GUIDE.md#modifiers): bevel, array, mirror, boolean, subdivision, bend, twist, taper, displace, solidify, conform, uv_project, weld, decimate, remesh |
| **Materials** | Metallic and roughness; [36 presets](docs/GUIDE.md#material-presets) that open as [node graphs](docs/GUIDE.md#node-materials) the AI can change; [procedural patterns](docs/GUIDE.md#patterns) such as wood, bricks and marble; image textures with [normal, roughness, metallic, occlusion and emission maps](docs/GUIDE.md#text-images-lights-and-animation); cut-out and see-through surfaces; glass; glow; subsurface scattering; volumes such as smoke, clouds, glowing gas and liquid in glass; flat shading |
| **Light and rendering** | Point, spot and area lights; a studio, a daylight sky or an HDRI panorama; fog, also ground fog that thins with height; depth of field; [a denoised path tracer](docs/GUIDE.md#final-rendering) on the CPU or [on the graphics card](docs/GUIDE.md#on-the-graphics-card) with motion blur, rendering to PNG, GIF and H.264 `.mp4`; a viewer with lamp shadows, ambient occlusion, wireframe and x-ray |
| **Animation** | Keyframes with bounce, elastic and overshoot easings; paths that bank into turns or loop the loop; tracking; [bones with automatic skinning](docs/GUIDE.md#bones-and-posing), volume-preserving joints, posing and live IK with poles; [animation clips](docs/GUIDE.md#animation-clips) that loop, sequence and blend, also loaded from animation files onto a character, retargeted from other skeletons; [shape keys](docs/GUIDE.md#shape-keys); [parts that move when clicked, and exploded views](docs/GUIDE.md#things-that-move-when-clicked) |
| **Layout** | [Rest objects on surfaces, drop them to fall and settle, align, distribute and scatter](docs/GUIDE.md#layout); raycast and measure; [ready-made things](docs/GUIDE.md#ready-made-things) |
| **Cloth** | [Tablecloths, blankets, curtains and flags](docs/GUIDE.md#cloth) that drape over the scene, hang from a pinned side, blow in the wind and ride on moving and walking things; silk, cotton, denim, leather and rubber; recorded as an animation if wanted |
| **Files** | glTF import (also Draco- and meshopt-compressed) and export, [FBX import](docs/GUIDE.md#fbx-files), including the hierarchy, lights, cameras, texture maps on one or two UV sets, vertex colors, transparency, rigs, clips and morph targets; [STL, 3MF, OBJ and PLY](docs/GUIDE.md#stl-3mf-obj-and-ply-3d-printing-scans) for 3D printing and scans, with [a print check](docs/GUIDE.md#checking-a-print) for thin walls, overhangs and parts in mid-air; [`.shapeword` scene files](docs/GUIDE.md#scene-files-and-parents) |
| **Watching** | [A Start-menu window shows the scene as the AI builds it](docs/GUIDE.md#watching-the-ai-build). It follows several AI sessions, and only changes go over the pipe. Click something in it to show the AI what you mean |
| **Rendering overnight** | [Large pictures and animations wait until nobody uses the computer](docs/GUIDE.md#renders-while-you-are-away), and pause when you are back |

## Shapeword and Blender

Shapeword is not a replacement for Blender. Blender is a full studio for people. Shapeword is a small
engine built for an AI to drive, and it covers the part of Blender that an AI building scenes needs
most. Both export glTF, so a scene can start in Shapeword and be finished in Blender.

| | Shapeword | Blender |
|---|---|---|
| **Made for** | An AI, through 87 MCP tools with built-in checks and warnings | People, through a full editor; an AI can drive it through Python |
| **Size** | One 6.6 MB executable | About 900 MB installed |
| **Platforms** | Windows x64, Linux x64, macOS (Apple silicon) | Windows, macOS, Linux |
| **License** | MIT | GPL |
| **Modeling** | Primitives, extrusions, lathes, lofts, tubes, terrain, text, booleans and face editing, all through tools | Full interactive mesh editing, curves and geometry nodes |
| **Sculpting** | Strokes described in words (raise, carve, inflate, smooth, flatten, pinch, crease, fold, wrinkles, roughen) around a point, along a path or over picked faces, on a surface that is cut finer where they reach | Brushes under a mouse or pen, with dynamic topology and multiresolution |
| **Modifiers** | 15 that stay adjustable | About 50, plus geometry nodes |
| **UV mapping** | Unwrapping into few pieces with little stretch, with seams by path, and projections (box, plane, cylinder, sphere, smart) | Interactive seams and unwrapping, plus projections |
| **Materials** | Node graphs the AI writes as JSON (noise, voronoi, waves, gradients, color ramps, mixing, math), metallic and roughness with 36 presets that open as graphs, 7 procedural patterns, image textures with normal, roughness, metallic, occlusion and emission maps, cut-out and see-through surfaces, glass, glow, subsurface scattering, volumes (smoke, clouds, glowing gas) | A node editor with any shader |
| **Rendering** | A path tracer with a denoiser, fog and volumes, on the CPU or on any Vulkan graphics card (the same picture), plus an OpenGL preview with shadows, ambient occlusion, wireframe and x-ray | Cycles on CPU and GPU, EEVEE and Workbench |
| **Animation** | Keyframes with easings, paths with banking, tracking, bones with automatic weights and dual quaternion skinning, live IK, clips (also from animation files, put onto a character by bone name or retargeted from another skeleton) and shape keys | All of these, plus graph editing, many more constraints, drivers and grease pencil |
| **Simulation** | Dropping objects to fall, roll and settle, and cloth, both pushed and carried by animated objects | Rigid and soft bodies, cloth, fluids, smoke and particles |
| **Hair and grass** | Grass, fur and hair strands grown with one tool: length, density, droop, curl, clumps, root-to-tip colors | Hair curves with combing, sculpting and physics, plus particle hair |
| **Layout help** | Place on surfaces, scatter, align, distribute, and a scene check that names mistakes | Snapping and manual placement |
| **File formats** | glTF (also Draco- and meshopt-compressed), OBJ, STL, 3MF and `.shapeword` scene files, plus FBX and PLY import | Those, plus FBX and PLY export, USD, Alembic and more |
| **Compositing and video** | Renders straight to PNG, GIF and H.264 `.mp4` | A compositor and a video editor |

## Fast where an AI needs it

`bench/` runs the same work in Shapeword, driven over MCP as an AI drives it, and in Blender 5.2
through bpy. The table shows a selection of results, as medians on one desktop CPU:

| Work | Shapeword 1.31 | Blender 5.2 |
|---|---|---|
| 40 holes through a sphere (boolean) | 0.20 s | 2.3 s |
| Export and import 960k triangles as glTF | 0.6 s | 7.4 s |
| Import a KayKit rig with 29 animations from a 4.4 MB FBX | 0.67 s | 0.77 s |
| Drop 100 cubes and balls, 5 s of falling | 0.54 s | 6.3 s |
| Bind a 32k-vertex mesh to 16 bones with automatic weights | 0.07 s | 3.2 s |
| Render 48 motion-blurred frames to an `.mp4` (Cycles CPU) | 20 s | 60 s |
| Render fog, smoke, glowing gas and water in glass, 64 samples (Cycles CPU) | 7.5 s | 23 s |
| Make a table with 199 things on it taller, the things following (Blender: a script that moves each) | 8 ms | 3 ms |
| Render a lamp-lit room, 256 samples, on built-in Intel graphics (Cycles CPU) | 25 s | 80 s |
| Drape a cotton tablecloth over a table | 5.2 s | 23 s |

The table edit is a loss in computing time: Shapeword finds out by itself what stands on the table, where the
Blender side is a script written for exactly that change. What it saves an AI is writing the script.

The room on the graphics card was measured with 1.33, the other render rows with 1.25. 1.26 and later sample better: at the same samples a render takes
about 12% longer and has 23% less noise, so it reaches the same noise about 1.27 times sooner.

Shapeword also loses on some work. The bevel of those holes takes 0.14 s against 90 ms, and
evaluating a posed rig takes 2 ms against 0.8 ms. [Against Blender](docs/GUIDE.md#against-blender)
has the full table, and [bench/README.md](bench/README.md) explains how to reproduce every row.

Every file Shapeword reads is treated as untrusted. A fuzzer feeds each importer, every tool and the
MCP protocol thousands of mutated inputs, and part of that run is in the test suite. See
[Robustness and performance](docs/GUIDE.md#robustness-and-performance).

## How it works

```mermaid
flowchart LR
    AI["Claude or any<br/>MCP client"] -- "JSON-RPC over stdio" --> MCP["MCP server<br/>src/mcp"]
    MCP --> CMD["Commands<br/>validation, undo/redo"]
    CMD --> SCENE["Scene<br/>src/core"]
    CMD --> OPS["Geometry<br/>src/ops<br/>Manifold, modifiers, BVH"]
    SCENE --> RT["Path tracer<br/>src/render"]
    SCENE --> IO["glTF, OBJ, STL,<br/>scene files<br/>src/io"]
    SCENE -- "changes over a local pipe" --> VIEW["Viewer window<br/>OpenGL 3.3"]
    RT -- "images" --> AI
```

The engine is plain C++20 with a handful of libraries: GLM, GLFW, nlohmann/json, Manifold, MikkTSpace,
meshoptimizer, Draco, volk (Vulkan, loaded at run time) and stb.
[Source layout](docs/GUIDE.md#source-layout) describes the source tree.

## Documentation

| | |
|---|---|
| [User guide](docs/GUIDE.md) | Install, every tool family with examples, rendering, the viewer, the command line, building |
| [Tool reference](docs/TOOLS.md) | Every MCP tool and argument, generated from what the AI sees |
| [Examples](examples/) | Scripts of tool calls: a still life, a forest, a street, a walk cycle, a race, a 3D print on a turntable and more |
| [Benchmarks](bench/README.md) | Shapeword against Blender and Cycles, and how to run the comparison |
| [Roadmap](docs/ROADMAP.md) | The phases so far |

## Recent releases

- **1.37**: one setting that lights a room or a product (`look`: interior, evening or product), with rooms composed
  like a photograph and lamps that shine in the evening; a second look at the picture before the final one; clean pictures
  from few samples; `create_body`, any animal, person, creature or robot from the joints of a stick figure; `try_values`,
  nine versions of a scene in one picture to choose by eye; parts, repeats and formulas in `apply_scene`; furniture in
  three styles and bookcases filled with books; trees, bushes and houseplants with real leaves; and from a 3D print file
  to product pictures (`present_model`), with printed finishes and the colors of your slicer.
- **1.36.2**: Claude Code reads all of Shapeword's instructions; it used to cut off the end. Solid wood whose grain
  follows each part, smooth plaster, bushes with leaves and grass with blades; the watch window goes closer to what is
  being built; and installing takes one line.
- **1.36.1**: the watch window goes to what is being built, and turns when a wall or a roof hides it. Move the view
  yourself and it stays; F follows again.
- **1.36**: a render queue. Ask for a 4K picture or an animation "tonight", and it is made while nobody uses the
  computer, pauses when you are back, and goes on when you leave
- **1.35.1**: the scene check warns when an object hangs in the air because a part attached to it reaches out below it,
  such as a vase held up by its own flower stems.
- **1.35**: click things in the window to show the AI what you mean, open doors and drawers with a click, and take
  models apart with E; smooth bodies through cross-sections (`create_loft`) and terrain worn by water
  (`create_terrain`); long renders and simulations can be stopped and say how far they are; Open Image Denoise where you
  have it; MP4 on Linux and macOS with ffmpeg
- **1.34.1**: the viewer draws only when something changes, so the graphics card rests while the window stands
  still; dragging pans, the right button orbits, and scrolling zooms toward the cursor.
- **1.34**: 3MF files both ways, with parts, colors and units, as slicers and Claude's 3D Builds use them;
  `check_print`, which looks over a part before it is printed: holes, thin walls, overhangs, size and filament
- **1.33**: node materials the AI writes as JSON graphs, the same in renders and the viewer, baked
  for glTF, with every preset open to change as a graph; rendering on the graphics card through
  Vulkan (any card, built-in graphics too), matching the processor's picture; sculpting described
  in words: raise, carve, crease, fold and wrinkle a surface that grows finer where it is shaped; whole scenes
  described in one call (`apply_scene`), where things say what they stand on and follow it when it changes; a
  third of the input tokens 1.32 took for six test scenes; a WebAssembly module; downloads for Linux and macOS
- **1.32**: PLY import (scans and point-cloud tools, with vertex colors); FBX lights, cameras and
  animated shape keys; OBJ read as forgivingly as Blender, faces with holes; 140 of Blender's 164
  importer test files right; imported characters that move as one
- **1.31**: animations made for other skeletons (Mixamo, Unity, KayKit) retargeted onto a character;
  cloth and dropped objects pushed and carried by animated ones, so a cape rides on a walking
  character; Draco- and meshopt-compressed glTF; a second set of texture coordinates; subdivision on
  Blender's limit surface and rounded 3D text; a viewer closer to EEVEE
- **1.30**: UV unwrapping four to five times faster on large meshes (a multifrontal solver on all
  cores, pieces laid flat side by side)

The [roadmap](docs/ROADMAP.md) lists every phase.

## Build from source

You need Visual Studio 2022 or newer with the *Desktop development with C++* workload, CMake 3.25+,
Ninja and Git. The other dependencies are fetched on the first configure.

```powershell
./build.ps1 -Test              # debug build and tests
./build.ps1 release -Run       # release build, then start the viewer
./build.ps1 release -Package   # the installable zip
```

On Linux (GCC or Clang) and macOS (Apple Clang), with CMake 3.25+, Ninja and Git (Linux also needs
the X11 and Wayland development headers GLFW builds against; see `.github/workflows/build.yml`):

```sh
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release
cpack --config build/linux-release/CPackConfig.cmake -B build/linux-release/package   # the .tar.gz
```

For browsers and Node there is a WebAssembly module, without the viewer: see [wasm/README.md](wasm/README.md).

Use the `macos-release` preset on a Mac. There, and on Linux, MP4 video needs the ffmpeg program (frames
and GIFs do not), and each `shapeword --watch` opens its own window.

[Build](docs/GUIDE.md#build) has the details.

## License

Shapeword is released under the [MIT license](LICENSE). The executable includes code from GLM,
nlohmann/json, Manifold, Clipper2, GLFW, MikkTSpace and stb, under their own licenses. See
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
