# Microsoft Store

The Store package is an MSIX of the same release build the ZIP takes. `build.ps1 -Store` builds the
release preset, installs the ZIP's files (all but `install.ps1`) into `build\store\layout`, adds
[Package.appxmanifest](Package.appxmanifest) (as `AppxManifest.xml`, with the version filled in) and
the logos in [Images](Images), indexes the logos in a `resources.pri` and packs it all:

```powershell
.\build.ps1 -Store
```

This gives `build\store\Shapeword-store-<version>.msix`, x64 only. The version is the CMake project
`VERSION` with `.0` added (1.32.0 gives 1.32.0.0): the Store wants four parts, the last one 0. It is
unsigned: the Store signs what it publishes. `makeappx.exe` and `makepri.exe` come from the newest
Windows SDK under `%ProgramFiles(x86)%\Windows Kits\10\bin`.

The logos come from [../icon/make_icon.py](../icon/make_icon.py), which draws the icon and writes
`shapeword.ico` and every logo here (`python packaging/icon/make_icon.py`, needs Pillow).

## What differs when packaged

The package has one application, **Shapeword**. Its Start menu entry runs `shapeword-viewer.exe`,
which starts `shapeword.exe --watch` without a console. Its execution alias,
`%LOCALAPPDATA%\Microsoft\WindowsApps\shapeword.exe`, runs `shapeword.exe` (the alias names its own
`Executable`), so `shapeword` works on the command line. A second application with no Start menu
entry (`AppListEntry="none"`) would be a headless app, which the Store refuses without a waiver
("HeadlessAppBypass").

AI apps run the alias: `shapeword --mcp`. Packaged, `shapeword --setup` registers that alias path,
not the `C:\Program Files\WindowsApps\...` folder the package is installed in, which changes with
every update and which other programs are not meant to start files from
(`executable_path()` in [app/client_setup.cpp](../../app/client_setup.cpp)).

The package asks for no restricted capability but `runFullTrust`. `--setup` writes Claude Desktop's
settings (`%APPDATA%\Claude\claude_desktop_config.json`, or for the Store version of Claude
`%LOCALAPPDATA%\Packages\Claude_pzs8sxrjxfjjc\LocalCache\Roaming\Claude\claude_desktop_config.json`)
and runs `claude mcp add --scope user`, which writes `%USERPROFILE%\.claude.json`. Windows keeps some
of a packaged app's AppData writes in a private copy, but not these: since Windows 10 1903 (the
manifest's `MinVersion`) changes to existing files reach the real ones, and outside AppData nothing
is redirected. Tried on 2026-12-24 on Windows 11 (build 26300) with a package without
`unvirtualizedResources`: `--setup` changed existing files, and made new ones in existing folders,
in `%APPDATA%`, `%LOCALAPPDATA%\Packages\...`, `%TEMP%` and the home folder, all for real. Only a new
folder directly in `%APPDATA%` went to the private copy. So when Claude Desktop has never been
started (no `Claude` folder yet), `--setup` says it added Shapeword but Claude will not see it:
start Claude Desktop once first, then run `--setup`.

Version 1.32.0.0 asked for `unvirtualizedResources` to turn the redirection off, and certification
refused it (policy 10.6.3, 2026-12). Do not add it back.

Renders queued for later are kept in the package's own folder,
`%LOCALAPPDATA%\Packages\10870thenail.Shapeword_5xp0vwj4530d0\LocalCache\Local\Shapeword\renders`, by that path, so
that what Shapeword says about it is right; Windows deletes it with the package.

The Store installs the app; there is no `install.ps1`. Users run `shapeword --setup` once, in a
terminal, to add Shapeword to Claude Desktop and Claude Code (the description says so), and
`shapeword --setup --remove` before uninstalling to take it out again.

## The app in the Store

| | |
|---|---|
| Store ID | **9P6D63SP6M8M** |
| Page | https://apps.microsoft.com/detail/9P6D63SP6M8M |
| Store link | `ms-windows-store://pdp/?productid=9P6D63SP6M8M` |
| Reserved name | Shapeword |
| Identity name | `10870thenail.Shapeword` |
| Publisher | `CN=29C2969E-723A-4E87-9379-787C2F8BA50C` (thenail) |
| Package family name | `10870thenail.Shapeword_5xp0vwj4530d0` |

[Package.appxmanifest](Package.appxmanifest) holds the identity from **Product management > Product
identity** in [Partner Center](https://partner.microsoft.com/dashboard/apps-and-games/overview). It
never changes. The manifest's `Properties/DisplayName` has to be one of the names reserved for the app.

## First submission

1. Build the package: `.\build.ps1 -Store`.
2. Start a submission:
   - **Pricing and availability**: Free. Markets: all. Visibility: public.
   - **Properties**:
     - Category: *Multimedia design* (subcategory *Illustration and graphic design*); *Developer
       tools* would also fit.
     - Privacy policy URL: `https://github.com/thenail/shapeword/blob/main/PRIVACY.md`
       ([PRIVACY.md](../../PRIVACY.md); it has to be on `main` before the submission).
     - Website: `https://shapeword.app`
     - Support contact info: `https://github.com/thenail/shapeword/issues`
     - Product declarations: none of the boxes apply, but leave *"This app has been tested to meet
       accessibility guidelines"* unticked.
     - System requirements: minimum *DirectX/graphics: OpenGL 3.3* is not one of the choices; leave
       the hardware boxes empty and put "A graphics card with OpenGL 3.3 for the viewer window" in
       *Additional system requirements*. Memory: 4 GB minimum, 8 GB recommended.
   - **Age ratings**: the questionnaire (on the website only, before the submission is committed).
     Category *Apps* (not a game); no user interaction or sharing between users, no location sharing,
     no purchases, no unrestricted web access, no violence, drugs, gambling or sexual content. That
     gives the lowest rating.
   - **Packages**: upload `Shapeword-store-<version>.msix`. Device family: Desktop only.
   - **Submission options > Restricted capabilities**, the reason:
     - `runFullTrust`: *Shapeword is a Win32 desktop program written in C++. It is an MCP server that
       AI apps on the same PC (Claude Desktop, Claude Code, VS Code) start as a console process and
       talk to over stdin/stdout, and an OpenGL window that shows the 3D scene the AI builds. The
       server and the window share the scene over a local named pipe, and the AI asks it to open and
       save scene, model, image and video files at paths it names. These need a full-trust desktop
       process.*
   - **Submission options > Notes for certification**: the text under [Listing](#listing).
   - **Store listings**: English (United States), with the text and screenshots under
     [Listing](#listing). Leave the other languages out: the app is English only.
     The text comes in as an import: **Store listings > Export listings** gives a .csv,
     `python packaging/store/make_listing_import.py <exported.csv>` fills it from
     [listings.json](listings.json) into `build\store\listing-import\Shapeword`, and **Import
     listings > Upload .csv** takes `listings.csv` from there. A folder upload with the
     screenshots failed from a script-driven browser, so the screenshots were uploaded on the
     listing page, one at a time; uploads there save at once, in upload order. Dragging a
     screenshot to reorder it drops its caption: set the order first, then the captions (by hand,
     or by exporting again and filling `DesktopScreenshotCaption1`...`6` in the new export).
3. Submit. Certification usually takes a few days.

The first submission went in on 2026-12-22, version 1.32.0.0, and failed certification over
`unvirtualizedResources` (see above). Version 1.35.1.0 passed and went live on 2026-12-24.

## Listing

**Screenshots**, 1920×1080, rendered by Shapeword itself, in this order:

1. [Screenshots/viewer.png](Screenshots/viewer.png): the Shapeword window watching an MCP session
   build `examples/pile.json`, looking through the scene's camera.
2. [Screenshots/still_life.png](Screenshots/still_life.png): `examples/still_life.json`.
3. [Screenshots/forest.png](Screenshots/forest.png): `examples/forest.json`.
4. [Screenshots/sign.png](Screenshots/sign.png): `examples/sign.json`.
5. [Screenshots/street.png](Screenshots/street.png): `examples/street.json`.
6. [Screenshots/pile.png](Screenshots/pile.png): `examples/pile.json`.

[make_screenshots.py](make_screenshots.py) renders 2-6 (`python packaging/store/make_screenshots.py
build/release/app/shapeword.exe`): the examples' own `render_image` at 1920×1080 and 256 samples.
[make_viewer_screenshot.py](make_viewer_screenshot.py) takes 1: it starts an MCP session, opens
`shapeword --watch`, sends the example's tool calls through the session one by one, presses C and
captures the window (`python packaging/store/make_viewer_screenshot.py build/release/app/shapeword.exe`;
the window shows on screen for a few seconds).

**Captions**

1. Watch the AI build: the window follows the scene as each tool call lands
2. A path-traced final render: wood, glass, chrome and a warm lamp
3. Terrain, scattered trees and rocks under a late-afternoon sky
4. Glowing 3D text on a brick wall at night
5. Houses shaped by editing faces: windows, roofs and parapets
6. Apples, dice and books dropped to fall and settle

**Short description**

> A 3D engine your AI drives: describe a scene to Claude or another MCP app, watch it being built, and get a path-traced render.

**Description**

> Shapeword is a 3D engine made for AI assistants. Describe a scene to Claude, or any app that speaks the Model Context Protocol (MCP), and the AI builds it in Shapeword while you watch: modeling, materials, lights, layout, animation and a photographic final render.
>
> The AI works through 87 tools, each describing itself to the model. It describes a whole scene in one call, and things that stand on each other follow when one of them changes. It makes shapes from primitives, extrusions, lathes, tubes and 3D text, edits faces, sculpts, cuts holes with booleans, and keeps modifiers such as bevel, array, mirror and subdivision adjustable. It paints with 36 material presets, node materials, procedural wood, bricks and marble, image textures, glass, glow and smoke. It places things on surfaces, drops them to fall and settle, scatters trees and rocks over terrain, drapes cloth, rigs and animates characters, and renders the result with a denoised path tracer, on the processor or the graphics card, to PNG, GIF or MP4 video.
>
> Shapeword checks the AI's work as it goes: it warns about objects floating above the floor, buried in each other or about to tip over, lamps inside their shades and cameras behind walls, and names the fix.
>
> Open Shapeword from the Start menu to watch the scene take shape as each step lands. Orbit, zoom and look through the camera while the AI works.
>
> Scenes export to glTF for Blender and other 3D tools. Shapeword imports glTF, FBX, OBJ, STL and PLY. Parts for 3D printing go both ways as 3MF, and are checked before they are printed.
>
> To connect it to Claude Desktop and Claude Code, start Claude once, then run "shapeword --setup" in a terminal. For other MCP apps, add a server that runs "shapeword --mcp". Without an AI, "shapeword --demo" opens a sample scene.
>
> Shapeword is open source (MIT). It needs no account and no API key, and it never sends anything anywhere: everything runs on your PC.

**What's new in this version**

> Rooms and products are lit in one setting, with lamps that shine in the evening, and your AI takes a second look before the final picture and corrects what it finds. It can make any animal, person, creature or robot from the joints of a stick figure, show nine versions of a scene in one picture to choose from, and furnish rooms with furniture in three styles. Pictures are cleaner from fewer samples, trees and bushes have real leaves, and a 3D print file (3MF or STL) becomes product pictures with printed finishes and your filament colors.

**Features**

> An AI builds 3D scenes through 87 MCP tools, with checks that name its mistakes
> Watch the scene take shape live in its own window
> Primitives, extrusions, lathes, tubes, 3D text, face editing and booleans
> 15 modifiers that stay adjustable, and undo of 200 steps
> 36 material presets, procedural patterns, image textures, glass, glow, smoke and fog
> Layout help: place on surfaces, drop and settle, scatter, align and distribute
> Animals, people, creatures and robots from the joints of a stick figure, with fur and bones
> Bones, IK, animation clips, shape keys and cloth
> Denoised path-traced renders to PNG, GIF and MP4 video
> A render queue: large pictures and animations wait until nobody uses the PC
> glTF export; glTF, FBX, OBJ, STL and PLY import
> Product pictures of a 3D print file (3MF or STL), with printed finishes and your filament colors
> One command sets up Claude Desktop and Claude Code
> No account, no API key, nothing leaves your PC

**Keywords** (7 at most): 3D, MCP, AI, Claude, 3D modeling, rendering, glTF

**Copyright and trademark info**: `Copyright (c) 2026 Kristian Nagel. MIT License.` (as in [LICENSE](../../LICENSE))

**Additional license terms**: `MIT License: https://github.com/thenail/shapeword/blob/main/LICENSE`

**Notes for certification** (under *Submission options*)

> Shapeword is an MCP server for AI apps plus a viewer window. Without an AI app you can try it from a terminal: "shapeword --demo" opens a window with a sample scene (drag to pan, drag with the right button to orbit, scroll to zoom, Esc to close), and "shapeword --version" prints the version. The Start menu entry "Shapeword" opens the window that watches AI sessions; with no AI app running, it says it is waiting for one. With Claude Desktop or Claude Code installed, "shapeword --setup" adds Shapeword to them ("--setup --dry-run" shows what it would change, "--setup --remove" takes it out again); then ask Claude, for example, "Build a small house with a garden in Shapeword and render it". Shapeword makes no network connections and needs no account. Full trust is needed for the console MCP server and the OpenGL window.

## Later versions

The version comes from `project(Shapeword VERSION ...)` in [CMakeLists.txt](../../CMakeLists.txt).
The Store refuses a package whose version is not higher than the one before. Updates go through the
Store submission API (the first submission could not: it was made on the website).

## Testing a package locally

With Developer Mode on (**Settings > System > For developers**):

```powershell
Add-AppxPackage -Register build\store\layout\AppxManifest.xml
shapeword --version                 # through the alias
shapeword --setup --dry-run         # shows %LOCALAPPDATA%\Microsoft\WindowsApps\shapeword.exe
```

A copy of `shapeword.exe` from the ZIP on `PATH` comes first; run the alias by its full path then.
To remove it: `Get-AppxPackage 10870thenail.Shapeword | Remove-AppxPackage`.

The Windows App Certification Kit runs the checks the Store runs, from an elevated prompt:

```powershell
& "${env:ProgramFiles(x86)}\Windows Kits\10\App Certification Kit\appcert.exe" test -appxpackagepath build\store\Shapeword-store-<version>.msix -reportoutputpath build\store\wack.xml
```
