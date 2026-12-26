"""Puts the Shapeword plugin for AI clients together from a WebAssembly build.

Usage: python packaging/plugin/make_plugin.py <build>/dist <output folder>

The folder is what the plugin directories take: manifests for Claude, Antigravity, Gemini CLI and the open Agent
Plugins format, the MCP server (server.mjs, readable JavaScript) and the engine it runs (shapeword-core.wasm). Claude's
directory refuses files of 5 MiB and more, so the module is built smaller than usual (see README.md here).
"""
import json
import re
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LIMIT = 5 * 1024 * 1024
REPOSITORY = "https://github.com/thenail/shapeword"
DESCRIPTION = "Build, light, animate and render 3D scenes by describing them. Runs on your computer; no account or API key."
KEYWORDS = ["3d", "modeling", "rendering", "animation", "gltf", "3d-printing", "mcp"]


def instructions() -> str:
    """The desktop program's instructions to the AI, without what only the desktop program has."""
    source = (ROOT / "app" / "mcp_tools.cpp").read_text(encoding="utf-8")
    text = re.search(r'kInstructions =\s*R"\((.*?)\)";', source, re.S).group(1)
    viewer = re.compile(r" The user can watch what you build, live, .*? as you work\. They can click things there: .*? what they mean\.")
    if not viewer.search(text):
        sys.exit("make_plugin.py: the sentences about the viewer in app/mcp_tools.cpp have changed; look at instructions() here")
    text = viewer.sub("", text)
    text += (
        "\n\nThis is the portable build. Pictures while you work are small and take a few seconds; render_image runs on one"
        " processor core, so start with a width of 800 and 32 samples. Animations are saved as GIF or PNG frames, not .mp4."
        " Files are read from and written to the user's working folder only: give paths relative to it, and tell the user"
        " where results are ('written')."
    )
    if len(text) > 4096:
        sys.exit(f"make_plugin.py: the instructions are {len(text)} characters, and Claude Code cuts them off after 4096")
    return text


def write_json(path: Path, value: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8", newline="\n")


def main() -> None:
    dist, out = Path(sys.argv[1]), Path(sys.argv[2])
    version = re.search(r"VERSION (\d+\.\d+\.\d+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)
    if out.exists():
        if any(out.iterdir()) and not (out / "server" / "server.mjs").exists():
            sys.exit(f"make_plugin.py: {out} holds something else")
        for item in out.iterdir():
            if item.name != ".git":
                shutil.rmtree(item) if item.is_dir() else item.unlink()
    server = out / "server"
    server.mkdir(parents=True)

    for name in ("server.mjs", "engine.mjs"):
        shutil.copyfile(HERE / name, server / name)
    # .mjs: as .js, a package.json in any folder above the installed plugin could make Node read it as CommonJS.
    shutil.copyfile(dist / "shapeword-core.js", server / "shapeword-core.mjs")
    wasm = server / "shapeword-core.wasm"
    shutil.copyfile(dist / "shapeword-core.wasm", wasm)
    font = next(p for p in (dist.parent / "_deps", ROOT / "build" / "wasm" / "_deps") if (p / "dejavu-src").exists()) / "dejavu-src"
    shutil.copyfile(font / "ttf" / "DejaVuSans.ttf", server / "DejaVuSans.ttf")
    shutil.copyfile(font / "LICENSE", server / "DejaVuSans-LICENSE.txt")
    write_json(server / "version.json", {"version": version})
    (server / "instructions.txt").write_text(instructions(), encoding="utf-8", newline="\n")

    shutil.copyfile(HERE / "PLUGIN_README.md", out / "README.md")
    (out / ".gitattributes").write_text("* -text\n", encoding="utf-8", newline="\n")
    shutil.copyfile(ROOT / "LICENSE", out / "LICENSE")
    shutil.copyfile(ROOT / "packaging" / "icon" / "preview.png", out / "icon.png")
    notices = (ROOT / "THIRD_PARTY_NOTICES.md").read_text(encoding="utf-8").split("## In the WebAssembly demo page only")[0]
    notices += "## DejaVu Sans 2.37\n\nhttps://dejavu-fonts.github.io, under the Bitstream Vera and Arev font licenses: see `server/DejaVuSans-LICENSE.txt`.\n"
    (out / "THIRD_PARTY_NOTICES.md").write_text(notices, encoding="utf-8", newline="\n")

    common = {"name": "shapeword", "version": version, "description": DESCRIPTION}
    about = {
        "author": {"name": "thenail", "url": "https://github.com/thenail"},
        "homepage": "https://shapeword.app",
        "repository": REPOSITORY,
        "license": "MIT",
        "keywords": KEYWORDS,
    }
    # Claude Code and Cowork; VS Code reads these too.
    write_json(out / ".claude-plugin" / "plugin.json", {
        **common, "displayName": "Shapeword", **about,
        "icon": "./.claude-plugin/icon.png",
        "documentationUrl": f"{REPOSITORY}/blob/main/docs/GUIDE.md",
        "supportUrl": f"{REPOSITORY}/issues",
        "privacyPolicyUrl": f"{REPOSITORY}/blob/main/PRIVACY.md",
        "network": {"hosts": []},
    })
    # The repository is a marketplace of one, so it can be installed before (or without) a directory listing.
    write_json(out / ".claude-plugin" / "marketplace.json", {
        "name": "shapeword",
        "description": "The Shapeword plugin",
        "owner": about["author"],
        "plugins": [{"name": "shapeword", "source": "./", "description": DESCRIPTION}],
    })
    shutil.copyfile(out / "icon.png", out / ".claude-plugin" / "icon.png")
    # No other variable here: the directory refuses it, and Claude Code gives the server CLAUDE_PROJECT_DIR anyway.
    write_json(out / ".mcp.json", {"mcpServers": {"shapeword": {
        "command": "node", "args": ["${CLAUDE_PLUGIN_ROOT}/server/server.mjs"],
    }}})
    # Cursor: it reads mcp.json, but does not know that file's ${PLUGIN_ROOT}.
    write_json(out / ".cursor-plugin" / "plugin.json", {
        **common, "displayName": "Shapeword", **about, "logo": "icon.png",
        "mcpServers": {"shapeword": {
            "command": "node", "args": ["${CURSOR_PLUGIN_ROOT}/server/server.mjs"], "env": {"SHAPEWORD_FOLDER": "${workspaceFolder}"},
        }},
    })
    # The open format, which ChatGPT's desktop app and Codex read.
    write_json(out / "plugin.json", {"$schema": "https://agent-plugins.org/schemas/1.0.0/plugin.schema.json", **common})
    write_json(out / "mcp.json", {"$schema": "https://agent-plugins.org/schemas/1.0.0/mcp.schema.json", "mcpServers": {"shapeword": {
        "type": "stdio", "command": "node", "args": ["${PLUGIN_ROOT}/server/server.mjs"],
    }}})
    # Antigravity: it takes this manifest before the open one, and MCP servers from mcp_config.json only.
    write_json(out / ".antigravity-plugin" / "plugin.json", {
        "$schema": "https://antigravity.google/schemas/v1/plugin.json",
        **common, "displayName": "Shapeword", **about, "logo": "icon.png",
        "suggestedPrompts": [
            "Build a breakfast table by a window: a coffee cup, a stack of pancakes and a vase of flowers in the morning sun. Build it piece by piece so I can watch it come together, then render it.",
            "Make a low-poly island with pine trees at sunset and export it as a .glb for my game.",
        ],
    })
    write_json(out / "mcp_config.json", {"mcpServers": {"shapeword": {
        "command": "node", "args": ["${PLUGIN_ROOT}/server/server.mjs"],
    }}})
    # Gemini CLI.
    write_json(out / "gemini-extension.json", {**common, "mcpServers": {"shapeword": {
        "command": "node", "args": ["${extensionPath}/server/server.mjs"], "env": {"SHAPEWORD_FOLDER": "${workspacePath}"},
    }}})

    size = wasm.stat().st_size
    print(f"{out}: Shapeword {version}, engine {size} bytes ({LIMIT - size} under the limit)")
    if size >= LIMIT:
        sys.exit("make_plugin.py: the engine is too large for Claude's directory")


if __name__ == "__main__":
    main()
