// Checks the built module in Node: node wasm/test.mjs build/wasm/dist .

import assert from "node:assert/strict";
import { existsSync, readFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";

const [dist, source] = process.argv.slice(2).map((path) => resolve(path));
const { createShapeword } = await import(pathToFileURL(join(dist, "shapeword.js")));
const sw = await createShapeword();

const run = (name, args) => {
    const result = sw.execute(name, args);
    assert.ok(result.ok, `${name}: ${result.data.error}`);
    return result;
};
const check = (name, test) => {
    const start = performance.now();
    test();
    console.log(`ok  ${name} (${Math.round(performance.now() - start)} ms)`);
};

check("commands carry their schemas", () => {
    const commands = sw.commands();
    assert.ok(commands.length > 50);
    for (const c of commands) assert.ok(c.name && c.description && c.inputSchema.type === "object", c.name);
    assert.equal(commands.find((c) => c.name === "get_scene").readOnly, true);
});

check("failures are results and leave the scene alone", () => {
    assert.match(sw.execute("no_such_command").data.error, /unknown command/);
    const bad = sw.execute("create_primitive", { shape: "dodecahedral blob" });
    assert.equal(bad.ok, false);
    assert.ok(bad.data.error);
    assert.equal(run("get_scene").data.objects.length, 0);
    assert.throws(() => sw.readFile("missing.glb"), /missing\.glb/);
});

check("modeling, booleans and undo", () => {
    run("create_primitive", { shape: "box", name: "Bøks", dimensions: [2, 2, 1] });
    run("create_primitive", { shape: "cylinder", name: "Hole", radius: 0.5, depth: 3 });
    run("boolean", { operation: "difference", target: "Bøks", tools: ["Hole"] });
    assert.deepEqual(run("get_scene").data.objects.map((o) => o.name), ["Bøks"]);
    run("undo");
    assert.equal(run("get_scene").data.objects.length, 2);
    run("redo");
});

check("glTF and scene files, out and in", () => {
    run("export_gltf", { path: "box.glb" });
    const glb = sw.readFile("box.glb");
    assert.equal(new TextDecoder().decode(glb.subarray(0, 4)), "glTF");
    run("save_scene", { path: "box.shapeword" });
    assert.ok(sw.listFiles().includes("box.shapeword"));
    run("clear_scene");
    sw.writeFile("in/again.glb", glb);
    run("import_gltf", { path: "in/again.glb" });
    assert.ok(run("get_scene").data.objects.length > 0);
    run("open_scene", { path: "box.shapeword" });
    assert.equal(run("get_scene").data.objects[0].name, "Bøks");
});

// Any font will do; machines without these skip the check.
const font = ["C:/Windows/Fonts/arial.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
              "/System/Library/Fonts/Supplemental/Arial.ttf"].find(existsSync);
check(font ? "text with an added font" : "SKIPPED text: no font found here", () => {
    assert.match(sw.execute("create_text", { text: "Hi" }).data.error, /no fonts/);
    if (!font) return;
    sw.addFont(readFileSync(font));
    run("create_text", { text: "Hi", name: "Sign" });
});

check("an example scene, path traced", () => {
    run("clear_scene");
    const { steps } = JSON.parse(readFileSync(join(source, "examples/still_life.json"), "utf8"));
    for (const { tool, arguments: args } of steps) {
        if (tool !== "capture_view" && tool !== "render_image") run(tool, args);
    }
    const { images } = run("render_image", { width: 160, height: 120, samples: 8 });
    assert.equal(images[0].mimeType, "image/png");
    assert.deepEqual([...images[0].bytes.subarray(1, 4)], [0x50, 0x4e, 0x47]);
    assert.ok(images[0].bytes.length > 5000, "the picture looks empty");
});

check("a 3D print file to a product picture, as the demo page does it", () => {
    run("clear_scene");
    run("create_primitive", { shape: "box", name: "Box", dimensions: [0.05, 0.04, 0.03], color: "#2060c0" });
    run("create_primitive", { shape: "cylinder", name: "Lid", radius: 0.01, depth: 0.01, location: [0, 0, 0.02], color: "#e08020" });
    run("export_mesh", { path: "box.3mf" });
    sw.writeFile("import/box.3mf", sw.readFile("box.3mf"));
    run("clear_scene");
    const { data } = run("present_model", { path: "import/box.3mf", setting: "desk", filament: "silk_pla", preview: false });
    assert.deepEqual(data.parts.toSorted(), ["Box", "Lid"]);
    assert.deepEqual(data.size_mm, [50, 40, 40]);
    sw.removeFile("import/box.3mf");
    run("present_model", { setting: "studio", filament: "pla", preview: false });
    run("export_gltf", { path: "print.glb", overwrite: true });
    const { images } = run("render_image", { camera: "Picture camera", width: 160, height: 120, samples: 8 });
    assert.ok(images[0].bytes.length > 5000, "the picture looks empty");
});
