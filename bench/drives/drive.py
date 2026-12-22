"""Test drives: a fresh Claude builds a scene from a written brief with one version of Shapeword, then makes
one follow-up change, and every call is counted.

    python drive.py --exe <shapeword.exe> --label 1.32 --out <folder for logs> [--scenes desk,forest] [--jobs 2]

It needs Claude Code (claude) signed in, and uses its quota: a scene is a whole session. The model has only the
Shapeword tools, all listed from the start, and none of the user's settings, memory or other servers. Runs
differ from one another, so compare sums over the scenes, not single ones. The results go to
<out>/<label>.json; the logs beside it hold everything that was said and called."""

import argparse
import base64
import json
import os
import re
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SYSTEM = ("You build 3D scenes with the Shapeword tools. Work on your own until the scene is done and looks right; "
          "do not ask questions. Check your work with capture_view through the scene's camera. Do not use render_image.")
BUILD = " Give the scene a camera that shows it well. When it is done, save it as build.shapeword."
CHANGE = " When it is done, save the scene as change.shapeword."
PLACING = re.compile(r"float|hangs|buried|stayed where|under the surface|hidden inside|none of it", re.I)


def steps_of(name, args):
    """A call and, for run_tools, the calls in it: (tool, arguments)."""
    if name != "run_tools":
        return [(name, args)]
    steps = args.get("steps") if isinstance(args.get("steps"), list) else []
    return [(s.get("tool", "?"), s.get("arguments") or {}) for s in steps if isinstance(s, dict)]


def written_z(tool, args):
    """Whether the call places an object (not a camera or lamp, which have no surface to rest on) at a height other than 0."""
    if not (tool.startswith("create_") or tool in ("set_transform", "duplicate_object")) or tool in ("create_camera", "create_light", "create_bones"):
        return False
    at = args.get("location")
    return isinstance(at, list) and len(at) == 3 and isinstance(at[2], (int, float)) and abs(at[2]) > 1e-6


def written_z_of(tool, args):
    """The heights typed in a call: one for a create or move, any number in apply_scene."""
    if tool != "apply_scene":
        return int(written_z(tool, args))
    objects = args.get("objects") if isinstance(args.get("objects"), dict) else {}
    return sum(written_z("set_transform", e) for e in objects.values() if isinstance(e, dict) and "light" not in e and "camera" not in e)


def written_so_far(events):
    """Output tokens of the whole session up to here. The events of single messages only carry a partial figure."""
    result = next((e for e in reversed(events) if e.get("type") == "result"), {})
    return sum(int(u.get("outputTokens") or 0) for u in (result.get("modelUsage") or {}).values())


def count(events):
    """What one part of a session took, from its stream of events."""
    usage, tools, texts, z, steps, errors = {}, {}, [], 0, 0, 0
    for e in events:
        message = e.get("message") or {}
        if e.get("type") == "assistant":
            usage[message.get("id")] = message.get("usage") or {}
            for block in message.get("content") or []:
                if block.get("type") != "tool_use":
                    continue
                name = block["name"].split("__")[-1]
                tools[name] = tools.get(name, 0) + 1
                for tool, args in steps_of(name, block.get("input") or {}):
                    steps += 1
                    z += written_z_of(tool, args)
        elif e.get("type") == "user" and isinstance(message.get("content"), list):
            for block in message["content"]:
                if block.get("type") != "tool_result":
                    continue
                errors += bool(block.get("is_error"))
                content = block.get("content")
                texts += [content] if isinstance(content, str) else [c.get("text", "") for c in content or [] if c.get("type") == "text"]
    warnings = 0
    for text in texts:
        try:
            data = json.loads(text)
        except ValueError:
            continue
        found = data.get("warnings") if isinstance(data, dict) else None
        warnings += sum(1 for w in found or [] if isinstance(w, str) and PLACING.search(w))
    total = lambda key: sum(int(u.get(key) or 0) for u in usage.values())
    result = next((e for e in reversed(events) if e.get("type") == "result"), {})
    return {"turns": len(usage), "tool_calls": sum(tools.values()), "steps": steps, "failed_calls": errors, "written_z": z,
            "placement_warnings": warnings,
            "input_tokens": total("input_tokens") + total("cache_read_input_tokens") + total("cache_creation_input_tokens"),
            "uncached_input_tokens": total("input_tokens") + total("cache_creation_input_tokens"),
            "output_tokens": written_so_far(events), "tools": dict(sorted(tools.items(), key=lambda t: -t[1])),
            "ended": result.get("subtype", "no result")}


def inspect(exe, folder, name):
    """What check_scene says of a saved scene, and its picture."""
    if not os.path.exists(os.path.join(folder, name + ".shapeword")):
        return {"saved": False}
    calls = [("open_scene", {"path": name + ".shapeword"}), ("check_scene", {}), ("get_scene", {"summary": True}), ("capture_view", {"view": "camera"})]
    lines = [{"jsonrpc": "2.0", "id": 1, "method": "initialize",
              "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "drive", "version": "1"}}},
             {"jsonrpc": "2.0", "method": "notifications/initialized"}]
    lines += [{"jsonrpc": "2.0", "id": i + 2, "method": "tools/call", "params": {"name": n, "arguments": a}} for i, (n, a) in enumerate(calls)]
    out = subprocess.run([exe, "--headless", "--mcp"], input="\n".join(map(json.dumps, lines)) + "\n", capture_output=True, text=True,
                         encoding="utf-8", timeout=180, cwd=folder).stdout
    results = {r["id"]: r.get("result", {}) for r in map(json.loads, out.splitlines()) if "id" in r}
    for c in results.get(5, {}).get("content", []):
        if c["type"] == "image":
            with open(os.path.join(folder, name + ".png"), "wb") as f:
                f.write(base64.b64decode(c["data"]))
    check = json.loads(results[3]["content"][0]["text"])
    return {"saved": True, "issues": [i.get("kind") for i in check.get("issues", [])], "messages": [i.get("message") for i in check.get("issues", [])]}


def drive(options, scene, brief):
    folder = os.path.join(options.out, options.label, scene)
    os.makedirs(folder, exist_ok=True)
    config = os.path.join(folder, "mcp.json")
    with open(config, "w", encoding="utf-8") as f:
        json.dump({"mcpServers": {"shapeword": {"command": options.exe, "args": ["--headless", "--mcp"]}}}, f)
    env = {k: v for k, v in os.environ.items() if not k.startswith("CLAUDE") and k != "CLAUDECODE"}
    env.update(ENABLE_TOOL_SEARCH="false", MCP_TIMEOUT="60000")
    command = ["claude", "-p", "--model", options.model, "--effort", options.effort, "--system-prompt", SYSTEM, "--tools", "",
               "--allowedTools", "mcp__shapeword", "--strict-mcp-config", "--mcp-config", config, "--setting-sources", "",
               "--no-session-persistence", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
               "--max-budget-usd", str(options.budget)]
    started = time.time()
    parts, cost, seen = {}, 0.0, {}
    with open(os.path.join(folder, "errors.txt"), "w", encoding="utf-8") as errors, open(os.path.join(folder, "session.jsonl"), "w", encoding="utf-8") as log:
        p = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors, cwd=folder, env=env, text=True, encoding="utf-8")
        stop = threading.Timer(options.minutes * 60, p.kill)
        stop.start()
        try:
            for part, text in (("build", brief["build"] + BUILD), ("change", brief["change"] + CHANGE)):
                p.stdin.write(json.dumps({"type": "user", "message": {"role": "user", "content": text}}) + "\n")
                p.stdin.flush()
                events = []
                for line in p.stdout:
                    log.write(line)
                    try:
                        events.append(json.loads(line))
                    except ValueError:
                        continue
                    if events[-1].get("type") == "system" and events[-1].get("subtype") == "init":
                        seen = {"tools": len(events[-1].get("tools", [])), "model": events[-1].get("model")}
                    if events[-1].get("type") == "result":
                        break
                parts[part] = count(events)
                cost = max([cost] + [e.get("total_cost_usd") or 0.0 for e in events if e.get("type") == "result"])
                if parts[part]["ended"] != "success":
                    break
        except OSError:  # it ended; what it said is in the log
            pass
        finally:
            try:
                p.stdin.close()
            except OSError:
                pass
            stop.cancel()
            try:
                p.wait(30)
            except subprocess.TimeoutExpired:
                p.kill()
    if "change" in parts:
        parts["change"]["output_tokens"] = max(0, parts["change"]["output_tokens"] - parts["build"]["output_tokens"])
    for part in parts:
        parts[part]["check"] = inspect(options.exe, folder, part)
    row = {"scene": scene, **seen, "minutes": round((time.time() - started) / 60, 1), "cost_usd": round(cost, 2), **parts}
    line = " | ".join(f"{k}: {v['turns']} turns, {v['tool_calls']} calls, {v['input_tokens'] / 1000:.0f}k in, {v['output_tokens'] / 1000:.1f}k out, "
                      f"{v['written_z']} z, {v['ended']}" for k, v in parts.items())
    print(f"{scene}: {row['minutes']} min, ${row['cost_usd']}, {line}", flush=True)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--label", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--scenes", default="")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--model", default="claude-opus-5-6")
    parser.add_argument("--effort", default="medium")
    parser.add_argument("--budget", type=float, default=5.0, help="most a scene may cost, in dollars at API prices")
    parser.add_argument("--minutes", type=float, default=25.0, help="most a scene may take")
    options = parser.parse_args()
    options.exe, options.out = os.path.abspath(options.exe), os.path.abspath(options.out)
    with open(os.path.join(HERE, "scenes.json"), encoding="utf-8") as f:
        scenes = json.load(f)
    names = options.scenes.split(",") if options.scenes else list(scenes)
    version = subprocess.run([options.exe, "--version"], capture_output=True, text=True).stdout.strip()
    with ThreadPoolExecutor(options.jobs) as pool:
        rows = list(pool.map(lambda n: drive(options, n, scenes[n]), names))
    path = os.path.join(options.out, options.label + ".json")
    old = json.load(open(path, encoding="utf-8"))["scenes"] if os.path.exists(path) else []
    rows = [r for r in old if r["scene"] not in names] + rows
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"version": version, "label": options.label, "model": options.model, "effort": options.effort,
                   "date": time.strftime("%Y-%m-%d"), "scenes": rows}, f, indent=1)
        f.write("\n")


if __name__ == "__main__":
    sys.exit(main())
