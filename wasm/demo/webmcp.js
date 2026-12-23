// Offers Shapeword to AI agents in the browser through WebMCP, an experimental browser API:
// https://developer.chrome.com/docs/ai/webmcp
//
// Shapeword has over 60 commands, too many to register one by one without slowing an agent down, so
// it gets a few tools: find commands, read about one, and run a list of them.

const CONVENTIONS =
    "Units are meters, Z is up and the ground is z = 0. Rotations are XYZ Euler angles in degrees. Primitives are " +
    "centered on their location (a default cube spans -1..1), so to rest one on the ground set z to half its height. " +
    "Objects are referred to by their unique names. Colors are sRGB hex strings such as \"#ff8800\".";

// `api`: { commands, run(name, args), render(options) }, where run and render also update the page.
// Returns the number of tools registered: 0 where the browser has no WebMCP.
export async function offerTools(api) {
    const context = document.modelContext ?? navigator.modelContext;
    if (!context?.registerTool) return 0;
    const byName = new Map(api.commands.map((c) => [c.name, c]));
    const firstSentence = (text) => text.match(/^.*?\.(?=\s|$)/s)?.[0] ?? text;

    const tools = [
        {
            name: "find_commands",
            description: "List Shapeword's 3D modeling commands with a line about each. 'text' keeps those that mention it, e.g. \"bevel\".",
            inputSchema: { type: "object", properties: { text: { type: "string" } }, additionalProperties: false },
            annotations: { readOnlyHint: true },
            execute: async ({ text } = {}) => {
                const wanted = String(text ?? "").toLowerCase();
                return api.commands
                    .filter((c) => `${c.name} ${c.description}`.toLowerCase().includes(wanted))
                    .map((c) => ({ name: c.name, about: firstSentence(c.description) }));
            },
        },
        {
            name: "describe_command",
            description: "The full description and argument schema of one Shapeword command. Read it before the first use of a command.",
            inputSchema: { type: "object", properties: { name: { type: "string" } }, required: ["name"], additionalProperties: false },
            annotations: { readOnlyHint: true },
            execute: async ({ name } = {}) => {
                const c = byName.get(name);
                return c ? { name, description: c.description, arguments: c.inputSchema } : { error: `there is no command '${name}'; see find_commands` };
            },
        },
        {
            name: "run_commands",
            description: `Build or change the 3D scene on this page: runs Shapeword commands in order and stops at the first that fails. ${CONVENTIONS}`,
            inputSchema: {
                type: "object",
                properties: {
                    steps: {
                        type: "array", minItems: 1, maxItems: 100,
                        items: {
                            type: "object",
                            properties: { command: { type: "string" }, arguments: { type: "object" } },
                            required: ["command"], additionalProperties: false,
                        },
                    },
                },
                required: ["steps"], additionalProperties: false,
            },
            execute: async ({ steps } = {}, { signal } = {}) => {
                // The browser does not check arguments against the schema.
                if (!Array.isArray(steps) || !steps.length || steps.length > 100) return { error: "'steps' must be a list of 1 to 100 commands" };
                const results = [];
                for (const step of steps) {
                    if (signal?.aborted) return { results, error: "stopped" };
                    if (step?.command === "render_image") return { results, error: "use the render_scene tool to render" };
                    const { ok, data } = await api.run(String(step?.command), step?.arguments ?? {});
                    results.push({ command: step?.command, ok, ...data });
                    if (!ok) break;
                }
                return { results };
            },
        },
        {
            name: "render_scene",
            description:
                "Path trace the scene and show the picture on the page, where a screenshot can see it. 'camera' names a camera in " +
                "the scene; without it the page's current view is used. Returns facts about the picture, not the picture itself.",
            inputSchema: {
                type: "object",
                properties: {
                    camera: { type: "string" },
                    width: { type: "integer", minimum: 64, maximum: 1280 },
                    samples: { type: "integer", minimum: 1, maximum: 256 },
                },
                additionalProperties: false,
            },
            execute: async ({ camera, width = 640, samples = 32 } = {}) => (await api.render({ camera, width, samples })).data,
        },
    ];
    for (const tool of tools) await context.registerTool(tool);
    return tools.length;
}
