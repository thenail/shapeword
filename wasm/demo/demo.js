import { createShapewordWorker } from "./shapeword/shapeword.js";
import { SceneView } from "./view.js";
import { offerTools } from "./webmcp.js";

const $ = (id) => document.getElementById(id);
// Each is built step by step from scenes/; the page starts with the first.
const EXAMPLES = {
    robot: { title: "Tin robot" }, noodlebar: { title: "Noodle bar" }, seascape: { title: "Rocky islands" },
    lander: { title: "Moon lander" }, watch: { title: "Watch movement" }, camera: { title: "Camera" },
    synth: { title: "Synthesizer" },
    orrery: { title: "Orrery" },
    glass: { title: "Glass sculpture" },
    monk: { title: "Robot monk", note: "inspired by Carlos Sosa's Retired Unit" },
    stove: { title: "Tiled stove" },
    car: { title: "Electric car", note: "without its outer body" },
};
const VIEW_CAMERA = "Page view";
const PRINT_CAMERA = "Picture camera";  // present_model's

let sw;
let commands = [];
let busy = 0;
let print = null;  // the file name of the 3D print on show, or null
let printTurn = null;  // how the user turned it from how the file has it, or null
const view = new SceneView($("view"));
view.ignoredCameras.add(VIEW_CAMERA).add(VIEW_CAMERA.replaceAll(" ", "_"));  // three.js changes the spaces

function element(tag, text, className) {
    const e = document.createElement(tag);
    if (text !== undefined) e.textContent = text;
    if (className) e.className = className;
    return e;
}

function status(text) {
    $("status").textContent = text ?? "";
    $("status").hidden = !text;
}

function setBusy(on) {
    busy += on ? 1 : -1;
    for (const button of document.querySelectorAll("#examples button, #render-now, #open-print, #print select, #print button, aside button")) button.disabled = busy > 0;
}

// Runs what a button does, one at a time, with its errors in the status line.
async function task(action) {
    if (busy) return;
    setBusy(true);
    try {
        status(await action());
    } catch (error) {
        status(error.message);
    } finally {
        setBusy(false);
    }
}

function log(name, args, result, milliseconds) {
    const item = element("li", undefined, result.ok ? "" : "failed");
    const details = element("details");
    const summary = element("summary");
    summary.append(element("span", name), element("span", result.ok ? `${Math.round(milliseconds)} ms` : "failed"));
    details.append(summary, element("pre", `${JSON.stringify(args, null, 1)}\n\n${JSON.stringify(result.data, null, 1)}`));
    item.append(details);
    $("log").prepend(item);
    while ($("log").children.length > 200) $("log").lastChild.remove();
}

// Every command goes through here: it is logged, and the view follows the scene.
async function run(name, args = {}) {
    const start = performance.now();
    const result = await sw.execute(name, args);
    log(name, args, result, performance.now() - start);
    if (result.ok && !commands.find((c) => c.name === name)?.readOnly) refresh();
    return result;
}

async function must(name, args) {
    const result = await run(name, args);
    if (!result.ok) throw new Error(`${name}: ${result.data.error}`);
    return result;
}

// Shows the scene as it is now. Calls made while one is under way are answered by a single later one,
// so a long build is not held up by its preview.
let refreshing = null;
let stale = false;
function refresh() {
    stale = true;
    refreshing ??= (async () => {
        try {
            while (stale) {
                stale = false;
                const aspect_ratio = Math.min(10, Math.max(0.1, view.aspect));  // so its cameras fit the page
                const { ok } = await sw.execute("export_gltf", { path: "view.glb", overwrite: true, aspect_ratio });
                await view.show(ok ? await sw.readFile("view.glb") : null);
                await listCameras();  // a change meanwhile goes around again
            }
        } catch (error) {
            status(`the scene could not be shown: ${error.message}`);
        } finally {
            refreshing = null;
        }
    })();
    return refreshing;
}

async function listCameras() {
    const { data } = await sw.execute("get_scene");
    const chosen = $("render-camera").value;
    const names = (data.objects ?? []).filter((o) => o.type === "camera" && o.name !== VIEW_CAMERA).map((o) => o.name);
    const option = (value, text) => Object.assign(element("option", text), { value });
    $("render-camera").replaceChildren(option("", "This view"), ...names.map((n) => option(n, n)));
    if (names.includes(chosen)) $("render-camera").value = chosen;
}

// The example named in the address (demo.shapeword.app/#lander), so a link can open one.
function linkedExample() {
    const id = location.hash.slice(1);
    return Object.hasOwn(EXAMPLES, id) ? id : null;
}

// Shows an example, with its rendered picture in front until the scene is ready.
async function showExample(id, loading = loadExample(id)) {
    for (const button of $("examples").children) button.setAttribute("aria-pressed", button.dataset.id === id);
    $("poster").src = `pictures/${id}.jpg`;
    $("poster").hidden = false;
    try {
        return await buildExample(id, await loading);
    } finally {
        $("poster").hidden = true;
    }
}

// An example's steps, and the pictures and meshes they use, all fetched at the same time.
async function loadExample(id) {
    const get = async (name) => {
        const response = await fetch(`scenes/${name}`);
        if (!response.ok) throw new Error("the example could not be loaded");
        return response;
    };
    const example = await (await get(`${id}.json`)).json();
    const files = await Promise.all((example.files ?? []).map(async (name) => [name, await (await get(name)).arrayBuffer()]));
    return { ...example, files };
}

async function buildExample(id, { steps, files, sky, view: light }) {
    const { title, note } = EXAMPLES[id];
    for (const [name, data] of files) await sw.writeFile(name, data);
    closePicture();
    showPrintForm(null);
    view.moved = false;
    await must("clear_scene");
    await view.setSky(sky ? `scenes/${sky}` : null);
    view.setLight(light ?? null);
    for (const [i, { tool, arguments: args }] of steps.entries()) {
        $("poster").hidden = true;  // from here the scene itself is worth watching
        status(`Building, ${i + 1} of ${steps.length}`);
        await must(tool, args);
    }
    await refreshing;
    return `${title}: built in ${steps.length} steps${note ? `, ${note}` : ""}`;
}

let pictureUrl = null;
function closePicture() {
    $("picture").hidden = true;
}

// `camera`: a camera's name, or nothing for the page's own view.
async function render({ camera, width, samples }) {
    const height = Math.max(16, Math.round(width / view.aspect));
    if (!camera) {
        const { data } = await sw.execute("get_scene");
        const { lens, ...place } = view.camera();
        if ((data.objects ?? []).some((o) => o.name === VIEW_CAMERA)) {
            await must("set_transform", { name: VIEW_CAMERA, ...place });
            await must("set_camera", { name: VIEW_CAMERA, lens });
        } else {
            await must("create_camera", { name: VIEW_CAMERA, lens, ...place });
        }
        await refreshing;
    }
    const start = performance.now();
    const seconds = () => ((performance.now() - start) / 1000).toFixed(0);
    const timer = setInterval(() => status(`Rendering, ${seconds()} s`), 500);
    status("Rendering");
    try {
        const result = await run("render_image", { camera: camera || VIEW_CAMERA, width, height, samples, max_seconds: 60 });
        if (result.ok) {
            URL.revokeObjectURL(pictureUrl);
            pictureUrl = URL.createObjectURL(new Blob([result.images[0].bytes], { type: result.images[0].mimeType }));
            $("picture-image").src = $("picture-save").href = pictureUrl;
            $("picture-text").textContent = `${width} × ${height}, ${seconds()} s`;
            $("picture").hidden = false;
        }
        return result;
    } finally {
        clearInterval(timer);
        status("");
    }
}

function download(bytes, name) {
    const url = URL.createObjectURL(new Blob([bytes]));
    Object.assign(document.createElement("a"), { href: url, download: name }).click();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
}

function showPrintForm(name) {
    print = name;
    $("print").hidden = !name;
    view.still = !!name;
    if (!name) return;
    for (const button of $("examples").children) button.setAttribute("aria-pressed", false);
    history.replaceState(null, "", location.pathname);  // no longer the example a link may have named
}

// Stages a file for 3D printing as a product picture; without one, the print on show in what the form says now.
async function showPrint(path) {
    view.moved = false;
    view.still = true;  // as its picture will be; its turn and exploded view are for videos
    closePicture();
    const shape = view.aspect < 0.85 ? "portrait" : view.aspect < 1.15 ? "square" : view.aspect < 1.55 ? "landscape" : "wide";
    const present = () => must("present_model", { ...(path && { path }), setting: $("print-setting").value, filament: $("print-filament").value, shape, preview: false, ...(printTurn && { rotation: printTurn }) });
    let { data } = await present();
    if (data.suggested_rotation && !printTurn) {  // it lies on the wall, or would fall over
        printTurn = data.suggested_rotation;
        path = null;
        ({ data } = await present());
    }
    await refreshing;
    return `${data.model}: ${data.size_mm.map((v) => Math.round(v)).join(" × ")} mm${data.parts.length > 1 ? `, ${data.parts.length} parts` : ""}`;
}

async function openPrint(file) {
    const path = `import/${file.name}`;
    status(`Opening ${file.name}`);
    await sw.writeFile(path, await file.arrayBuffer());
    const again = print === file.name;  // a new version of it takes its place
    const turned = printTurn;
    if (!again) {
        printTurn = null;
        await must("clear_scene");
    }
    try {
        const text = await showPrint(path);
        await view.setSky(null);
        view.setLight(null);
        showPrintForm(file.name);
        return text;
    } catch (error) {
        printTurn = turned;
        if (!again) {
            view.still = !!print;
            await run("undo");  // what was there comes back
        }
        throw error;
    } finally {
        await sw.removeFile(path);
    }
}

async function openFile(file) {
    const extension = file.name.split(".").pop().toLowerCase();
    if (extension === "3mf" || extension === "stl") return openPrint(file);
    const command = { shapeword: "open_scene", glb: "import_gltf", gltf: "import_gltf", fbx: "import_gltf",
                      obj: "import_mesh", ply: "import_mesh" }[extension];
    if (!command) throw new Error(`.${extension} files cannot be opened here`);
    const path = `import/${file.name}`;
    status(`Opening ${file.name}`);
    await sw.writeFile(path, await file.arrayBuffer());
    closePicture();
    view.moved = false;
    try {
        await must(command, { path });
        if (command === "open_scene") {
            showPrintForm(null);
            await view.setSky(null);
            view.setLight(null);
        }
    } finally {
        await sw.removeFile(path);
    }
    await refreshing;
    return `Opened ${file.name}`;
}

function showCommand() {
    const command = commands.find((c) => c.name === $("command").value);
    const { properties = {}, required = [] } = command.inputSchema;
    $("command-text").textContent = command.description;
    const start = command.name === "create_primitive"
        ? { shape: "box", name: "Box", dimensions: [1, 1, 1], bevel: 0.08, material: "walnut", location: [0, 0, 0.5] }
        : Object.fromEntries(required.map((name) => {
            const { type, enum: values } = properties[name] ?? {};
            return [name, values ? values[0] : { array: [], object: {}, number: 0, integer: 0, boolean: false }[type] ?? ""];
        }));
    const lines = Object.entries(start).map(([key, value]) => `  ${JSON.stringify(key)}: ${JSON.stringify(value)}`);
    $("arguments").value = lines.length ? `{\n${lines.join(",\n")}\n}` : "{}";
    $("command-arguments").replaceChildren(...Object.entries(properties).flatMap(([name, p]) => [
        element("dt", `${name}${required.includes(name) ? " (required)" : ""}: ${p.enum ? p.enum.join(" | ") : [p.type ?? "any"].flat().join(" | ")}`),
        element("dd", p.description ?? ""),
    ]));
}

function connectPage() {
    const onSubmit = (id, action) => $(id).addEventListener("submit", (event) => {
        event.preventDefault();
        task(action);
    });
    const onClick = (id, action) => $(id).addEventListener("click", () => task(action));

    onSubmit("render-form", async () => {
        const result = await render({ camera: $("render-camera").value || (print && !view.moved ? PRINT_CAMERA : ""), width: +$("render-width").value, samples: +$("render-samples").value });
        if (!result.ok) throw new Error(result.data.error);
    });
    onSubmit("command-form", async () => {
        const name = $("command").value;
        let args;
        try {
            args = JSON.parse($("arguments").value || "{}");
        } catch (error) {
            throw new Error(`The arguments are not valid JSON: ${error.message}`);
        }
        const result = await must(name, args);
        await refreshing;
        return result.data.message ?? `${name}: done`;
    });
    onClick("undo", async () => (await must("undo")).data.message);
    onClick("redo", async () => (await must("redo")).data.message);
    onClick("clear", async () => {
        closePicture();
        await must("clear_scene");
        showPrintForm(null);
        await view.setSky(null);
        view.setLight(null);
        return "Cleared. Undo brings it back";
    });
    onClick("save-glb", async () => {
        await must("export_gltf", { path: "shapeword.glb", overwrite: true });
        download(await sw.readFile("shapeword.glb"), "shapeword.glb");
    });
    onClick("save-scene", async () => {
        await must("save_scene", { path: "scene.shapeword", overwrite: true });
        download(await sw.readFile("scene.shapeword"), "scene.shapeword");
    });
    for (const [button, id] of [["open", "file"], ["open-print", "print-file"]]) {
        $(button).addEventListener("click", () => $(id).click());
        $(id).addEventListener("change", () => {
            const [file] = $(id).files;
            if (file) task(() => openFile(file));
            $(id).value = "";
        });
    }
    $("print").addEventListener("change", () => task(() => showPrint()));
    for (const [button, axis] of [["print-tip", 0], ["print-turn", 2]]) {
        onClick(button, () => {
            printTurn = (printTurn ?? [0, 0, 0]).map((angle, i) => (i === axis ? (angle + 90) % 360 : angle));
            return showPrint();
        });
    }
    $("frame").addEventListener("click", () => view.frame());
    $("apart").addEventListener("click", () => view.takeApart());
    view.onParting = (apart) => ($("apart").firstElementChild.textContent = apart ? "Put together" : "Take apart");
    $("tools-toggle").addEventListener("click", () => {
        $("tools").hidden = !$("tools").hidden;
        $("tools-toggle").setAttribute("aria-expanded", !$("tools").hidden);
        $("tools-toggle").firstElementChild.textContent = $("tools").hidden ? "More tools" : "Hide tools";
        if (!$("tools").hidden && matchMedia("(max-width: 800px)").matches) $("tools").scrollIntoView({ behavior: "smooth" });
    });
    $("picture-close").addEventListener("click", closePicture);
    $("command").addEventListener("change", showCommand);

    const stage = $("stage");
    stage.addEventListener("dragover", (event) => {
        event.preventDefault();
        stage.classList.add("drop");
    });
    stage.addEventListener("dragleave", () => stage.classList.remove("drop"));
    stage.addEventListener("drop", (event) => {
        event.preventDefault();
        stage.classList.remove("drop");
        const [file] = event.dataTransfer.files;
        if (file) task(() => openFile(file));
    });
}

// An agent's calls wait their turn and keep the buttons off meanwhile, as a user's do.
function forAgents(action) {
    let last = Promise.resolve();
    return (...args) => {
        const turn = last.then(async () => {
            while (busy) await new Promise((resolve) => setTimeout(resolve, 50));
            setBusy(true);
            try {
                return await action(...args);
            } finally {
                setBusy(false);
            }
        });
        last = turn.catch(() => {});
        return turn;
    };
}

async function start() {
    for (const [id, { title }] of Object.entries(EXAMPLES)) {
        const button = Object.assign(element("button"), { type: "button" });
        button.dataset.id = id;
        button.append(Object.assign(element("img"), { src: `pictures/${id}_small.jpg`, alt: "", width: 104, height: 65 }), element("span", title));
        button.addEventListener("click", () => {
            if (busy) return;
            history.replaceState(null, "", `#${id}`);
            task(() => showExample(id));
        });
        $("examples").append(button);
    }
    const first = linkedExample() ?? Object.keys(EXAMPLES)[0];
    $("poster").src = `pictures/${first}.jpg`;
    const loading = loadExample(first);  // while Shapeword itself loads
    loading.catch(() => {});  // showExample tells about it
    connectPage();
    setBusy(true);
    try {
        sw = await createShapewordWorker({ threads: true });
        const font = await fetch("fonts/DejaVuSans.ttf");
        if (font.ok) await sw.addFont(new Uint8Array(await font.arrayBuffer()));
        commands = await sw.commands();
        $("command").append(...commands.map((c) => element("option", c.name)));
        $("command").value = "create_primitive";
        showCommand();
        await listCameras();
        globalThis.shapeword = sw;  // to try things in the browser's console
    } catch (error) {
        status(`Shapeword could not start: ${error.message}`);
        return;  // the buttons stay off: there is nothing for them to act on
    }
    setBusy(false);
    addEventListener("hashchange", () => linkedExample() && task(() => showExample(linkedExample())));
    const id = linkedExample() ?? first;  // the address may have changed meanwhile
    task(() => (id === first ? showExample(id, loading) : showExample(id)));

    const none = "This browser has no WebMCP, the experimental API that lets an AI agent in the browser use a page's tools. Everything else here works without it.";
    try {
        const count = await offerTools({ commands, run: forAgents(run), render: forAgents(render) });
        $("agents").textContent = count ? `An AI agent in this browser can build here: ${count} tools are registered through WebMCP.` : none;
    } catch (error) {
        $("agents").textContent = `The WebMCP tools could not be registered: ${error.message}`;
    }
}

start();
