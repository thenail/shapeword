<div align="center">

# Shapeword

**A 3D engine your AI drives.**

Describe a scene to Claude, or any MCP client, and it builds it in Shapeword while you watch:
modeling, materials, lights, layout, animation and a path-traced final render.

[![build](https://github.com/thenail/shapeword/actions/workflows/build.yml/badge.svg)](https://github.com/thenail/shapeword/actions/workflows/build.yml)
[![version](https://img.shields.io/badge/version-1.32.0-blue)](docs/ROADMAP.md)
[![license: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)
![platforms: Windows, Linux, macOS](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-lightgrey)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)
[![MCP server](https://img.shields.io/badge/MCP-stdio%20server-8A2BE2)](https://modelcontextprotocol.io)

One small executable written in C++20, for Windows, Linux and macOS. No Python, no Blender and no API key.

*Releases are Windows x64 for now. Linux and macOS build and pass the full test suite in CI, but I have no
Mac or Linux machine to try them on by hand: [reports are very welcome](https://github.com/thenail/shapeword/issues).*

![An AI building a desk scene step by step, ending in the final render](docs/images/build.gif)

</div>

## Gallery

| | |
|---|---|
| ![Desk with a neon sign, lamp and potted tree](docs/images/desk.jpg) | ![Glass bottle and ceramic jar on a marble plinth](docs/images/product.jpg) |
| ![Living room at dusk lit by two lamps](docs/images/evening.jpg) | ![Village at sunset with houses, a road over hills and trees](docs/images/village.jpg) |
| ![A figure on a skeleton of 13 bones walking](docs/images/walk.gif) | ![A car lapping a track while a camera tracks it](docs/images/race.gif) |
| ![A hexagonal planter and saucer turning on a turntable, loaded from a 3MF print file](docs/images/print_turntable.gif) | **From a 3D print file to a turntable.** A planter and saucer checked with `check_print`, saved as 3MF and loaded back as a design from Claude's 3D Builds or a slicer would be, then rendered turning. Swap in your own 3MF to show off a print. |

*An AI built and rendered every image above through Shapeword's MCP tools. The walk, the race and the
print turntable are [example scripts](examples/) you can run yourself.*

## Why it suits an AI

- **It sees its work.** `capture_view` returns a picture of the scene in a fraction of a second.
  `render_image` path-traces a denoised final image, a GIF or an H.264 video.
- **It is told about its mistakes.** Every capture and render runs a scene check. The check warns
  about things that are hard to spot in a picture: flickering faces, objects floating or buried, a
  camera stuck behind something, or a roof left hanging above its house. Each warning names the
  objects and the fix.
- **It never works out heights by hand.** `place_on`, `drop_objects` and `scatter_objects` put
  things where they belong. Ready-made trees, rocks and furniture arrive finished.
- **Nothing is lost.** Modifiers stay adjustable. Undo goes back 200 steps. Several agents can work
  on one scene without overwriting each other.
- **The tools describe themselves.** Each of the 69 tools carries the description the model reads,
  and [docs/TOOLS.md](docs/TOOLS.md) is generated from those descriptions.

## Who it is for

Shapeword is for scenes, pictures and motion: product shots, rooms and landscapes, game assets,
animated characters, turntables and short films. It runs on your machine, under any MCP client, and
headless in scripts and CI, so an agent can build and render 3D as one step of a larger job.

If you want to design something to make with your hands, such as a printed part, a shelf or a toy
with gears, start with [Claude's 3D Builds](https://claude.com/resources/articles/claude-3d-builds)
in claude.ai. It is made for that: physics and stress tests, parts lists and assembly steps.
The two work together through 3MF, which both read and write: a design from 3D Builds can be staged,
lit, rendered and animated in Shapeword, and a part modeled in Shapeword, checked with
`check_print`, can be opened in 3D Builds or a slicer. Shapeword is an independent open-source
project, not part of Claude.

## Quick start

1. Download the zip from the [releases](https://github.com/thenail/shapeword/releases) and unpack it.
2. In that folder, run:

   ```powershell
   powershell -ExecutionPolicy Bypass -File install.ps1
   ```

   This needs no administrator rights. It registers Shapeword with Claude Desktop and Claude Code,
   and adds it to the Start menu.
3. Open **Shapeword** from the Start menu so you can watch. Then ask your AI:

   > *Build a cozy reading corner with an armchair, a floor lamp and a bookcase, and render it.*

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
| **Modeling** | Primitives and rounded boxes; [extrusions, lathes and tubes along 3D paths](docs/GUIDE.md#mcp-tools); 3D text in installed fonts; [face editing](docs/GUIDE.md#face-editing) (extrude, inset, grids of windows); booleans through Manifold; [grass, fur and hair](docs/GUIDE.md#grass-fur-and-hair) grown out of any surface |
| **Modifier stack** | [15 modifiers that stay adjustable](docs/GUIDE.md#modifiers): bevel, array, mirror, boolean, subdivision, bend, twist, taper, displace, solidify, conform, uv_project, weld, decimate, remesh |
| **Materials** | Metallic and roughness; [31 presets](docs/GUIDE.md#material-presets); [procedural patterns](docs/GUIDE.md#patterns) such as wood, bricks and marble; image textures with [normal, roughness, metallic, occlusion and emission maps](docs/GUIDE.md#text-images-lights-and-animation); cut-out and see-through surfaces; glass; glow; subsurface scattering; volumes such as smoke, clouds, glowing gas and liquid in glass; flat shading |
| **Light and rendering** | Point, spot and area lights; a studio, a daylight sky or an HDRI panorama; fog, also ground fog that thins with height; depth of field; [a denoised CPU path tracer](docs/GUIDE.md#final-rendering) with motion blur, rendering to PNG, GIF and H.264 `.mp4`; a viewer with lamp shadows, ambient occlusion, wireframe and x-ray |
| **Animation** | Keyframes with bounce, elastic and overshoot easings; paths that bank into turns or loop the loop; tracking; [bones with automatic skinning](docs/GUIDE.md#bones-and-posing), volume-preserving joints, posing and live IK with poles; [animation clips](docs/GUIDE.md#animation-clips) that loop, sequence and blend, also loaded from animation files onto a character, retargeted from other skeletons; [shape keys](docs/GUIDE.md#shape-keys) |
| **Layout** | [Rest objects on surfaces, drop them to fall and settle, align, distribute and scatter](docs/GUIDE.md#layout); raycast and measure; [ready-made things](docs/GUIDE.md#ready-made-things) |
| **Cloth** | [Tablecloths, blankets, curtains and flags](docs/GUIDE.md#cloth) that drape over the scene, hang from a pinned side, blow in the wind and ride on moving and walking things; silk, cotton, denim, leather and rubber; recorded as an animation if wanted |
| **Files** | glTF import (also Draco- and meshopt-compressed) and export, [FBX import](docs/GUIDE.md#fbx-files), including the hierarchy, lights, cameras, texture maps on one or two UV sets, vertex colors, transparency, rigs, clips and morph targets; [STL, 3MF, OBJ and PLY](docs/GUIDE.md#stl-3mf-obj-and-ply-3d-printing-scans) for 3D printing and scans, with [a print check](docs/GUIDE.md#checking-a-print) for thin walls, overhangs and parts in mid-air; [`.shapeword` scene files](docs/GUIDE.md#scene-files-and-parents) |
| **Watching** | [A Start-menu window shows the scene as the AI builds it](docs/GUIDE.md#watching-the-ai-build). It follows several AI sessions, and only changes go over the pipe |

## Shapeword and Blender

Shapeword is not a replacement for Blender. Blender is a full studio for people. Shapeword is a small
engine built for an AI to drive, and it covers the part of Blender that an AI building scenes needs
most. Both export glTF, so a scene can start in Shapeword and be finished in Blender.

| | Shapeword | Blender |
|---|---|---|
| **Made for** | An AI, through 69 MCP tools with built-in checks and warnings | People, through a full editor; an AI can drive it through Python |
| **Size** | One 5 MB executable | About 900 MB installed |
| **Platforms** | Windows x64 released; Linux and macOS build and pass the tests in CI | Windows, macOS, Linux |
| **License** | MIT | GPL |
| **Modeling** | Primitives, extrusions, lathes, tubes, text, booleans and face editing, all through tools | Full interactive mesh editing, curves and geometry nodes |
| **Sculpting** | No | Yes |
| **Modifiers** | 15 that stay adjustable | About 50, plus geometry nodes |
| **UV mapping** | Unwrapping into few pieces with little stretch, with seams by path, and projections (box, plane, cylinder, sphere, smart) | Interactive seams and unwrapping, plus projections |
| **Materials** | Metallic and roughness with 31 presets, 7 procedural patterns, image textures with normal, roughness, metallic, occlusion and emission maps, cut-out and see-through surfaces, glass, glow, subsurface scattering, volumes (smoke, clouds, glowing gas) | A node editor with any shader |
| **Rendering** | CPU path tracer with a denoiser, fog and volumes, plus an OpenGL preview with shadows, ambient occlusion, wireframe and x-ray | Cycles on CPU and GPU, EEVEE and Workbench |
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
| Drape a cotton tablecloth over a table | 5.2 s | 23 s |

The render rows were measured with 1.25. 1.26 and later sample better: at the same samples a render takes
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
meshoptimizer, Draco and stb.
[Source layout](docs/GUIDE.md#source-layout) describes the source tree.

## Documentation

| | |
|---|---|
| [User guide](docs/GUIDE.md) | Install, every tool family with examples, rendering, the viewer, the command line, building |
| [Tool reference](docs/TOOLS.md) | Every MCP tool and argument, generated from what the AI sees |
| [Examples](examples/) | Scripts of tool calls: a still life, a forest, a street, a walk cycle, a race, a 3D print on a turntable and more |
| [Benchmarks](bench/README.md) | Shapeword against Blender and Cycles, and how to run the comparison |
| [Roadmap](docs/ROADMAP.md) | The 62 phases so far |

## Recent releases

- **1.32**: PLY import (scans and point-cloud tools, with vertex colors); FBX lights, cameras and
  animated shape keys; OBJ read as forgivingly as Blender, faces with holes; 140 of Blender's 164
  importer test files right; imported characters that move as one
- **1.31**: animations made for other skeletons (Mixamo, Unity, KayKit) retargeted onto a character;
  cloth and dropped objects pushed and carried by animated ones, so a cape rides on a walking
  character; Draco- and meshopt-compressed glTF; a second set of texture coordinates; subdivision on
  Blender's limit surface and rounded 3D text; a viewer closer to EEVEE
- **1.30**: UV unwrapping four to five times faster on large meshes (a multifrontal solver on all
  cores, pieces laid flat side by side)
- **1.29**: animation files (a `character@Walk.fbx`, Mixamo animations, animation packs) loaded onto a
  character already in the scene, played from where it stands
- **1.28**: FBX import (binary FBX from Blender, Maya, 3ds Max, Unity and Mixamo, with materials,
  pictures, rigs, shape keys and animations); UV unwrapping into a few large pieces with little
  stretch, with seams where you choose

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

Use the `macos-release` preset on a Mac. There, and on Linux, MP4 video is not available yet (frames
and GIFs are), and each `shapeword --watch` opens its own window.

[Build](docs/GUIDE.md#build) has the details.

## License

Shapeword is released under the [MIT license](LICENSE). The executable includes code from GLM,
nlohmann/json, Manifold, Clipper2, GLFW, MikkTSpace and stb, under their own licenses. See
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
