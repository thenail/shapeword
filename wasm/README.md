# Shapeword for JavaScript

Shapeword's modeling, animation, import/export and path tracing as a WebAssembly module, for browsers
and Node. Commands take the same arguments as the [MCP tools](../docs/TOOLS.md).

```js
import { createShapewordWorker } from "./shapeword.js";

const sw = await createShapewordWorker();
const made = await sw.execute("create_primitive", { shape: "box", name: "Box" });
if (!made.ok) console.error(made.data.error);

await sw.execute("export_gltf", { path: "box.glb" });
const glb = await sw.readFile("box.glb"); // Uint8Array
```

| Method | |
|---|---|
| `commands()` | Every command: `name`, `description`, `inputSchema` (JSON Schema), `readOnly`, `destructive` |
| `execute(name, args)` | `{ ok, data, images: [{ mimeType, bytes }] }`. A failed command gives `ok: false` and `data.error`, and leaves the scene as it was |
| `writeFile(path, data)`, `readFile(path)`, `removeFile(path)`, `listFiles(folder)` | The module's files: put models and pictures here before importing them, and read exports back |
| `addFont(bytes)` | A .ttf or .otf file for `create_text` |
| `terminate()` | Ends the worker (`createShapewordWorker` only) |

`createShapewordWorker()` runs in a Web Worker and every method returns a promise: use it in pages.
`createShapeword()` has the same methods without promises and blocks while a command runs: use it in
Node or in your own worker.

## Build

With the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html) (tested with
7.0.5), CMake 3.25+ and Ninja, and `EMSDK` set to the SDK's folder:

```
cmake --preset wasm
cmake --build --preset wasm
ctest --preset wasm
```

Serve the four files in `build/wasm/dist` from one folder, the .wasm file as `application/wasm`. No
special headers are needed.

### With threads

`cmake --preset wasm-threads` and `cmake --build --preset wasm-threads` make a core that renders on all processor
cores. Put its `shapeword-core.js` and `.wasm` in a folder `threads` beside the others and pass `{ threads: true }`:
`createShapewordWorker` uses it where the page is
[cross-origin isolated](https://developer.mozilla.org/en-US/docs/Web/API/Window/crossOriginIsolated), and the other
core elsewhere. The server has to send two headers for that, as in `demo/_headers`.

## Demo page

The page is online at https://demo.shapeword.app. The build puts it in `build/wasm/demo`, with everything it
needs, for any static host (`wrangler.jsonc` is for Cloudflare). Build `wasm-threads` first and it renders on all
cores where the host sends the headers in `_headers`. To try it locally:

```
node wasm/serve.mjs
```

and open http://127.0.0.1:8080. It builds the scenes in `demo/scenes`, runs any command, renders, and opens
and saves files, takes models apart, and stages a 3MF or STL as a product picture (`present_model`); nothing leaves the browser. three.js draws the scene from a .glb export.

The page uses Adobe's Spectrum 2 components, as shapeword.app does. `demo/spectrum.css` is generated: only the parts of
Spectrum CSS the page uses, so a Spectrum class new to the page needs it packed again.

Where the browser has [WebMCP](https://developer.chrome.com/docs/ai/webmcp), an experimental API, the
page registers four tools for AI agents in the browser: `find_commands`, `describe_command`,
`run_commands` and `render_scene` (see `demo/webmcp.js`). The tools return text, so an agent sees a
render only if it can take a screenshot of the page. Tested in Chrome 159 started with
`--enable-features=WebMCP`; on a public site it needs Chrome's origin trial.

## Differences from the desktop app

- No `capture_view`, which needs the viewer: use `render_image`.
- No rendering on the graphics card, and one thread, so rendering takes several times longer than on the
  desktop. Keep pictures small and `samples` low while working.
- No fonts until `addFont` is called, and no .mp4 video (GIF and PNG frames work).
- Files are in memory and gone when the page closes: save what matters with `readFile`.
- At most 4 GB of memory.
