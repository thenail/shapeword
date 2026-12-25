// Shapeword in JavaScript.
//
//   import { createShapeword, createShapewordWorker } from "./shapeword.js";
//   const sw = await createShapewordWorker();   // in a page: runs in a Web Worker
//   const box = await sw.execute("create_primitive", { shape: "box", name: "Box" });
//   await sw.execute("export_gltf", { path: "box.glb" });
//   const glb = await sw.readFile("box.glb");   // Uint8Array
//
// Commands take the same arguments as the MCP tools (docs/TOOLS.md), except capture_view, which needs
// the desktop app's viewer: use render_image. Files live in memory, in one folder per instance; put
// files to import there with writeFile.

const FOLDER = "/work";
const FONTS = "/usr/share/fonts";

// Runs in the calling thread, so long commands block it: for Node and for use inside a worker.
// `moduleOptions` goes to Emscripten, e.g. { locateFile } when the .wasm file is served elsewhere.
// `threads`: use the core in threads/ (preset "wasm-threads"), which renders on all processor cores.
export async function createShapeword(moduleOptions = {}, { threads = false } = {}) {
    const { default: createCore } = await import(threads ? "./threads/shapeword-core.js" : "./shapeword-core.js");
    const core = await createCore(moduleOptions);
    core.FS.mkdirTree(FOLDER);
    core.FS.mkdirTree(FONTS);
    core.FS.chdir(FOLDER);  // relative paths mean the same to files and to commands
    return new Shapeword(core);
}

class Shapeword {
    #core;
    #session;
    #fonts = 0;

    constructor(core) {
        this.#core = core;
        this.#session = new core.Session(FOLDER);
    }

    // [{ name, description, inputSchema, readOnly, destructive }]
    commands() {
        return JSON.parse(this.#session.commands());
    }

    // { ok, data, images: [{ mimeType, bytes }] }. A failed command gives ok false and data.error, and
    // leaves the scene as it was.
    execute(name, args = {}) {
        const { ok, data, images } = this.#session.execute(name, JSON.stringify(args ?? {}));
        return { ok, data: JSON.parse(data), images };
    }

    // Folders in `path` are created. `data`: Uint8Array, ArrayBuffer or string (as UTF-8).
    writeFile(path, data) {
        const folder = path.slice(0, path.lastIndexOf("/") + 1);
        if (folder) this.#core.FS.mkdirTree(folder);
        this.#core.FS.writeFile(path, data instanceof ArrayBuffer ? new Uint8Array(data) : data);
    }

    readFile(path) {
        return this.#files(() => this.#core.FS.readFile(path), path);
    }

    removeFile(path) {
        this.#files(() => this.#core.FS.unlink(path), path);
    }

    listFiles(path = ".") {
        return this.#files(() => this.#core.FS.readdir(path).filter((name) => name !== "." && name !== ".."), path);
    }

    // Makes a .ttf, .otf, .ttc or .otc font available to create_text; a browser has none to begin with.
    addFont(data) {
        this.writeFile(`${FONTS}/font${++this.#fonts}.ttf`, data);
        this.#core.rescanFonts();
    }

    // Emscripten's file errors carry only a number.
    #files(action, path) {
        try {
            return action();
        } catch (error) {
            if (error?.errno === 44) throw new Error(`there is no file or folder '${path}'`);
            if (error?.name === "ErrnoError") throw new Error(`cannot access '${path}' (error ${error.errno})`);
            throw error;
        }
    }
}

// The same interface in a Web Worker, where every method returns a promise; terminate() ends it.
// `threads`: as for createShapeword, where the page may use them (it is cross-origin isolated); else one core.
export async function createShapewordWorker({ threads = false } = {}) {
    const several = threads && globalThis.crossOriginIsolated;
    const worker = new Worker(new URL(`./shapeword-worker.js${several ? "?threads" : ""}`, import.meta.url), { type: "module" });
    const waiting = new Map();
    let last = 0;
    let stopped = null;
    const stop = (error) => {
        stopped = error;
        worker.terminate();
        for (const { reject } of waiting.values()) reject(error);
        waiting.clear();
    };
    worker.onmessage = ({ data: { id, value, error } }) => {
        const call = waiting.get(id);
        if (!call) return;
        waiting.delete(id);
        if (error !== undefined) call.reject(new Error(error));
        else call.resolve(value);
    };
    worker.onerror = (event) => stop(new Error(event.message || "the Shapeword worker could not start"));
    const call = (method, ...args) =>
        new Promise((resolve, reject) => {
            if (stopped) return reject(stopped);
            const id = ++last;
            waiting.set(id, { resolve, reject });
            worker.postMessage({ id, method, args });
        });
    const methods = ["commands", "execute", "writeFile", "readFile", "removeFile", "listFiles", "addFont"];
    const api = Object.fromEntries(methods.map((method) => [method, (...args) => call(method, ...args)]));
    api.terminate = () => stop(new Error("the Shapeword worker was terminated"));
    await call("commands");  // fails here if the module does not load
    return api;
}
