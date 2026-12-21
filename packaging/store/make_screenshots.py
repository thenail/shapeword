"""Renders the Microsoft Store screenshots (packaging/store/Screenshots) with Shapeword itself.

Runs examples/ scripts through `shapeword --run`, with their render_image made 1920x1080 and
cleaner, and nothing else saved. The viewer screenshot (viewer.png) is taken by hand: see README.md.

    python packaging/store/make_screenshots.py build/release/app/shapeword.exe
"""
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = Path(__file__).resolve().parent / "Screenshots"
EXAMPLES = ["forest", "still_life", "sign", "street", "pile"]


def main():
    exe = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build" / "release" / "app" / "shapeword.exe").resolve()
    only = sys.argv[2:] or EXAMPLES
    OUT.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        for name in only:
            script = json.loads((ROOT / "examples" / f"{name}.json").read_text(encoding="utf-8"))
            steps = []
            for step in script["steps"]:
                if step["tool"] in ("capture_view", "export_gltf", "save_scene"):
                    continue
                if step["tool"] == "render_image":
                    step["arguments"].update(width=1920, height=1080, samples=256, max_seconds=300,
                                             path=f"{name}.png", overwrite=True)
                steps.append(step)
            script["steps"] = steps
            path = work / f"{name}.json"
            path.write_text(json.dumps(script, indent=1), encoding="utf-8")
            print("rendering", name, flush=True)
            subprocess.run([str(exe), "--run", str(path), "--out", str(work)], check=True)
            shutil.copyfile(work / f"{name}.png", OUT / f"{name}.png")
    print("wrote", OUT)


main()
