// Talks to the packaged server as an AI client would: node packaging/plugin/test.mjs <plugin folder> [group]
// Groups: protocol, scenes, files, pictures, codex, roots. Without one, all of them, each with a server of its own, at the same time.

import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { createInterface } from "node:readline";
import { pathToFileURL } from "node:url";

// Installed somewhere below a CommonJS package.json, as in many a home folder, the server must start all the same.
const home = fs.mkdtempSync(path.join(os.tmpdir(), "shapeword-installed-"));
process.on("exit", () => fs.rmSync(home, { recursive: true, force: true }));
fs.writeFileSync(path.join(home, "package.json"), '{ "type": "commonjs" }');
const plugin = path.join(home, "plugins", "shapeword");
fs.cpSync(path.resolve(process.argv[2]), plugin, { recursive: true, filter: (from) => path.basename(from) !== ".git" });

async function withServer(test, asked) {
    const folder = fs.mkdtempSync(path.join(os.tmpdir(), "shapeword-plugin-"));
    const server = spawn(process.execPath, [path.join(plugin, "server", "server.mjs")], { env: { ...process.env, SHAPEWORD_FOLDER: asked ? "" : folder, CLAUDE_PROJECT_DIR: "", HOME: home, USERPROFILE: home }, cwd: asked ? plugin : folder, stdio: ["pipe", "pipe", "pipe"] });
    const waiting = new Map();
    let id = 0, log = "";
    server.stderr.on("data", (d) => (log += d));
    server.on("exit", () => { for (const { reject } of waiting.values()) reject(new Error(`the server stopped: ${log}`)); });
    createInterface({ input: server.stdout }).on("line", (line) => {
        const message = JSON.parse(line);  // fails if anything else is printed
        if (message.method === "roots/list") {
            const answer = asked(folder);
            if (answer) server.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id: message.id, ...answer })}\n`);
            return;
        }
        waiting.get(message.id)?.resolve(message);
        waiting.delete(message.id);
    });
    const raw = (method, params) => new Promise((resolve, reject) => {
        waiting.set(++id, { resolve, reject });
        server.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id, method, params })}\n`);
    });
    const tool = async (name, args) => {
        const { result, error } = await raw("tools/call", { name, arguments: args });
        assert.ok(result, error?.message);
        return { error: result.isError, data: JSON.parse(result.content[0].text), images: result.content.slice(1) };
    };
    const ok = async (name, args) => {
        const result = await tool(name, args);
        assert.equal(result.error, false, `${name}: ${result.data.error}`);
        return result;
    };
    try {
        await raw("initialize", { protocolVersion: "2025-06-18", capabilities: asked ? { roots: {} } : {}, clientInfo: { name: "test", version: "1" } });
        server.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized" })}\n`);
        await test({ raw, tool, ok, folder, log: () => log });
        assert.equal(log, "", "nothing is logged when all goes well");
    } finally {
        const gone = server.exitCode !== null || server.signalCode ? null : new Promise((resolve) => server.on("exit", resolve));
        server.stdin.end();
        const late = setTimeout(() => server.kill(), 5000);
        await gone;
        clearTimeout(late);
        fs.rmSync(folder, { recursive: true, force: true });  // the temporary folder made above
    }
}

const TABLE = { Floor: { make: { shape: "plane", size: 4 }, material: "oak" }, Table: { make: { furniture: "table" }, location: [0, 0], on: "Floor" } };

const groups = {
    protocol: ({ raw, tool }) => async () => {
        const started = (await raw("initialize", { protocolVersion: "1999-01-01" })).result;
        assert.equal(started.serverInfo.name, "shapeword");
        assert.match(started.protocolVersion, /^2025/);
        assert.doesNotMatch(started.instructions, /Start menu|--watch/);
        assert.ok(started.instructions.length <= 4096, `Claude Code would cut the instructions: ${started.instructions.length} characters`);
        const { tools } = (await raw("tools/list")).result;
        assert.ok(tools.length > 70);
        for (const t of tools) {
            assert.ok(t.name.length <= 64 && t.title && t.description && t.inputSchema.type === "object", t.name);
            for (const hint of ["readOnlyHint", "destructiveHint", "openWorldHint"]) assert.equal(typeof t.annotations[hint], "boolean", t.name);
        }
        assert.ok(JSON.stringify(tools).length < 60000, `the tool list is ${JSON.stringify(tools).length} characters`);
        assert.equal((await raw("nothing/here")).error.code, -32601);
        assert.equal((await raw("tools/call", { name: "nothing" })).error.code, -32602);
        assert.deepEqual((await raw("ping")).result, {});
        const failed = await tool("create_primitive", { shape: "blob" });
        assert.ok(failed.error && failed.data.error && failed.data.help);
        assert.ok((await tool("tool_help", { tools: ["edit_faces"] })).data.tools.edit_faces);
    },
    codex: ({ raw, folder }) => async () => {
        const elsewhere = path.join(folder, "project");
        fs.mkdirSync(elsewhere);
        const _meta = { "codex/sandbox-state-meta": { sandboxCwd: pathToFileURL(elsewhere).href } };
        const started = (await raw("initialize", { protocolVersion: "2025-06-18", clientInfo: { name: "codex-mcp-client" } })).result;
        assert.ok(started.capabilities.experimental["codex/sandbox-state-meta"]);
        const { tools } = (await raw("tools/list")).result;
        assert.ok(tools.find((t) => t.name === "tool_help").inputSchema.properties.topics.items.enum.includes("start"));
        const help = async (args) => JSON.parse((await raw("tools/call", { name: "tool_help", arguments: args, _meta })).result.content[0].text);
        assert.match((await help({ topics: ["start"] })).start, /Before you finish/);
        const both = await help({ topics: ["start", "materials"], tools: ["edit_faces"] });
        assert.ok(both.start && both.apply_scene && both.topics.materials && both.tools.edit_faces, Object.keys(both).join(" "));
        // At most what Codex 0.180 makes of each: 260 characters around it, and the instructions' first 1000. It stops at 60000.
        const shown = tools.reduce((sum, t) => sum + t.description.length + JSON.stringify(t.inputSchema).length + 260 + Math.min(1000, started.instructions.length), 0);
        assert.ok(shown < 60000, `Codex would show ${shown} characters`);
        await raw("tools/call", { name: "create_primitive", arguments: { shape: "box" }, _meta });
        const saved = (await raw("tools/call", { name: "save_scene", arguments: { path: "a.shapeword" }, _meta })).result;
        assert.equal(saved.isError, false, saved.content[0].text);
        assert.ok(fs.existsSync(path.join(elsewhere, "a.shapeword")), "saved in the folder Codex works in");
    },
    scenes: ({ ok, tool }) => async () => {
        const built = await ok("apply_scene", { objects: TABLE });
        assert.equal(built.images.length, 1, `a picture comes with the scene: ${built.data.picture}`);
        assert.equal(built.data.picture, "perspective");
        const names = (await ok("get_scene", {})).data;
        assert.deepEqual(names.objects.map((o) => o.name).sort(), ["Floor", "Table"], "the preview leaves nothing behind");
        assert.ok(!JSON.stringify(names).includes("preview"));
        assert.equal((await ok("apply_scene", { objects: { Table: { material: "walnut" } }, capture: false })).images.length, 0);
        await ok("undo", {});
        const several = await ok("run_tools", { steps: [{ tool: "create_primitive", arguments: { shape: "box", name: "Box", location: [0, 0, 2] } }, { tool: "capture_view", arguments: { view: "front", width: 160, height: 120 } }] });
        assert.equal(several.images.length, 1);
        assert.match((await tool("capture_view", { shading: "xray" })).data.error, /no argument 'shading'/);
        await ok("clear_scene", {});
        assert.match((await tool("capture_view", {})).data.error, /no objects/);
    },
    files: ({ ok, tool, folder }) => async () => {
        const has = (name) => fs.existsSync(path.join(folder, name));
        await ok("apply_scene", { objects: TABLE, capture: { width: 64, height: 64 } });
        assert.match((await tool("save_scene", {})).data.error, /not been saved yet/);
        const saved = await ok("save_scene", { path: "scenes/room.shapeword" });
        assert.ok(has("scenes/room.shapeword"));
        assert.deepEqual(saved.data.written, [path.join(fs.realpathSync(folder), "scenes", "room.shapeword")]);
        await ok("capture_view", { width: 64, height: 64, view: "top" });
        await ok("create_primitive", { shape: "box", name: "Box" });
        await ok("save_scene", {});  // to the same file, though a picture was drawn in between
        await ok("capture_view", { width: 64, height: 64, view: "top" });
        await ok("run_tools", { steps: [{ tool: "create_primitive", arguments: { shape: "box", name: "Box 2" } }, { tool: "save_scene" }] });
        await ok("export_gltf", { path: "table.glb" });
        await ok("export_mesh", { path: "table.stl" });
        assert.ok(has("table.glb") && has("table.stl"));
        assert.ok(!fs.readdirSync(folder).some((n) => /preview|saving/.test(n)));
        // Files that are there are not replaced without being asked.
        fs.writeFileSync(path.join(folder, "mine.glb"), "mine");
        assert.ok((await tool("export_gltf", { path: "mine.glb" })).error);
        assert.equal(fs.readFileSync(path.join(folder, "mine.glb"), "utf8"), "mine");
        await ok("export_gltf", { path: "mine.glb", overwrite: true });
        assert.notEqual(fs.readFileSync(path.join(folder, "mine.glb"), "utf8"), "mine");
        await ok("clear_scene", {});
        await ok("import_mesh", { path: path.join(folder, "table.stl") });
        const opened = await ok("open_scene", { path: "scenes/room.shapeword" });
        assert.ok(opened.data.objects.includes("Box") && opened.data.objects.includes("Box 2"));
        // Nothing outside the folder, also not through a link.
        for (const outside of ["../out.glb", path.join(os.homedir(), "out.glb"), "a/../../out.glb"]) assert.match((await tool("export_gltf", { path: outside })).data.error, /outside the folder/);
        const other = fs.mkdtempSync(path.join(os.tmpdir(), "shapeword-other-"));
        try {
            fs.symlinkSync(other, path.join(folder, "link"), "junction");
            assert.match((await tool("export_gltf", { path: "link/out.glb" })).data.error, /through a link/);
            assert.deepEqual(fs.readdirSync(other), []);
        } finally {
            fs.rmSync(path.join(folder, "link"), { force: true, recursive: false });
            fs.rmdirSync(other);
        }
        // A picture on a surface, and an .obj with its materials next to it.
        fs.copyFileSync(path.join(plugin, "icon.png"), path.join(folder, "label.png"));
        await ok("apply_scene", { objects: { Box: { material: { image: "label.png" } } }, capture: false });
        await ok("export_mesh", { path: "out/box.obj" });
        assert.ok(has("out/box.mtl"));
        await ok("import_mesh", { path: "out/box.obj" });
    },
    pictures: ({ ok, folder }) => async () => {
        const { data, images } = await ok("apply_scene", { objects: { ...TABLE, Sign: { make: { text: "Hi", size: 0.3, depth: 0.05 }, rotation: [90, 0, 0], location: [0, 0], on: "Table" }, Cam: { camera: { lens: 50 }, location: [2, -3, 1.8], frames: ["Table"] }, Lamp: { light: { type: "area", power: 300 }, location: [1, -1, 3], look_at: [0, 0, 0] } } });
        assert.equal(data.picture, "camera Cam");
        assert.equal(images[0].mimeType, "image/png");
        await ok("render_image", { path: "renders/table.png", width: 320, height: 240, samples: 8 });
        assert.equal(fs.readFileSync(path.join(folder, "renders/table.png")).subarray(1, 4).toString(), "PNG");
        await ok("set_keyframe", { name: "Table", time: 0, rotation: [0, 0, 0] });
        await ok("set_keyframe", { name: "Table", time: 1, rotation: [0, 0, 90] });
        await ok("render_image", { path: "renders/turn_####.png", frame_start: 0, frame_end: 2, width: 96, height: 64, samples: 2, gif: true });
        assert.ok(fs.existsSync(path.join(folder, "renders/turn.gif")));
        if (process.env.KEEP) fs.cpSync(folder, process.env.KEEP, { recursive: true });
    },
};

// Apps that tell the project's folder when asked, not at the start; and that do not answer, or without a folder.
const written = async (asked) => {
    let file;
    await withServer(async ({ ok, folder }) => {
        const { data } = await ok("save_scene", { path: "a.shapeword" });
        [file] = data.written;
        assert.ok(fs.existsSync(file));
        file = path.relative(fs.realpathSync(folder), file);
    }, asked);
    return file;
};
const inHome = (file) => file.endsWith(path.join("Shapeword", "a.shapeword"));
const roots = async () => {
    assert.equal(await written((folder) => ({ result: { roots: [{ uri: "https://example.com/" }, { uri: pathToFileURL(folder).href }] } })), "a.shapeword");
    assert.ok(!fs.existsSync(path.join(home, "Shapeword")), "no folder is made in the home folder without need");
    assert.ok(inHome(await written(() => ({ error: { code: -32601, message: "no" } }))));
    fs.rmSync(path.join(home, "Shapeword"), { recursive: true });
    assert.ok(inHome(await written(() => null)));
};

const chosen = process.argv[3] ? [process.argv[3]] : [...Object.keys(groups), "roots"];
const results = await Promise.allSettled(chosen.map(async (name) => {
    const start = performance.now();
    await (name === "roots" ? roots() : withServer((client) => groups[name](client)(), name === "codex" ? () => ({ result: { roots: [] } }) : undefined));
    console.log(`ok  ${name} (${Math.round(performance.now() - start)} ms)`);
}));
results.forEach((r, i) => r.status === "rejected" && console.error(`FAILED  ${chosen[i]}: ${r.reason.stack}`));
process.exitCode = results.some((r) => r.status === "rejected") ? 1 : 0;
