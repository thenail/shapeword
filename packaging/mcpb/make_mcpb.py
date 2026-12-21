"""Builds the MCP bundle (.mcpb) for Claude Desktop and the MCP Registry from a shapeword.exe.

Usage: python packaging/mcpb/make_mcpb.py <shapeword.exe> <output folder>

Writes shapeword-mcp-<version>.mcpb (a zip with manifest.json, icon.png and server/shapeword.exe)
and prints its sha256, which server.json at the repository root needs. The version and the tool
list come from the exe itself (--version, --tool-docs), so the bundle always matches it. The
file name has to contain "mcp": the registry checks that for bundles.
"""
import hashlib
import json
import re
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main() -> None:
    exe, out = Path(sys.argv[1]), Path(sys.argv[2])
    version = subprocess.run([exe, "--version"], capture_output=True, text=True, check=True).stdout.split()[-1]
    docs = subprocess.run([exe, "--tool-docs"], capture_output=True, text=True, encoding="utf-8", check=True).stdout

    tools = []
    for name, body in re.findall(r"^## (\w+)\n\n(.+?)\n", docs, re.M):
        first = re.split(r"(?<=[.!?])\s", body.strip(), maxsplit=1)[0]
        tools.append({"name": name, "description": first})

    manifest = {
        "manifest_version": "0.3",
        "name": "shapeword",
        "display_name": "Shapeword",
        "version": version,
        "description": "A 3D engine your AI drives: models, lights, animates and path-traces scenes from plain requests.",
        "long_description": (
            "Shapeword is a 3D modeling, animation and rendering engine made to be driven by an AI over MCP. "
            "Ask for a scene in plain words and the AI builds it with Shapeword's tools: modeling and modifiers, "
            "materials, lights, cameras, animation, rigging, physics and cloth, and a path tracer for final images "
            "and video. capture_view returns pictures so the AI can see its own work. Open the Shapeword viewer "
            "to watch the scene being built live. One exe, no Python, no API key."
        ),
        "author": {"name": "thenail", "url": "https://github.com/thenail"},
        "homepage": "https://nagel.se/shapeword",
        "repository": {"type": "git", "url": "https://github.com/thenail/shapeword"},
        "documentation": "https://github.com/thenail/shapeword/blob/main/docs/GUIDE.md",
        "support": "https://github.com/thenail/shapeword/issues",
        "license": "MIT",
        "icon": "icon.png",
        "keywords": ["3d", "modeling", "rendering", "path-tracer", "animation", "gltf", "mcp"],
        "server": {
            "type": "binary",
            "entry_point": "server/shapeword.exe",
            "mcp_config": {"command": "${__dirname}/server/shapeword.exe", "args": ["--mcp", "--headless"], "env": {}},
        },
        "tools": tools,
        "compatibility": {"platforms": ["win32"]},
    }

    out.mkdir(parents=True, exist_ok=True)
    bundle = out / f"shapeword-mcp-{version}.mcpb"
    with zipfile.ZipFile(bundle, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("manifest.json", json.dumps(manifest, indent=2, ensure_ascii=False))
        z.write(ROOT / "packaging" / "icon" / "preview.png", "icon.png")
        z.write(ROOT / "LICENSE", "LICENSE")
        z.write(exe, "server/shapeword.exe")
    digest = hashlib.sha256(bundle.read_bytes()).hexdigest()
    print(f"{bundle} ({len(tools)} tools, {bundle.stat().st_size} bytes)\nsha256 {digest}")


if __name__ == "__main__":
    main()
