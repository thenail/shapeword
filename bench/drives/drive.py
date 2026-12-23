"""Test drives: a fresh Claude builds a scene from a written brief with one version of Shapeword, then makes
one follow-up change, and every call is counted.

    python drive.py --exe <shapeword.exe> --label 1.32 --out <folder for logs> [--scenes desk,forest] [--jobs 2]

It needs Claude Code (claude) signed in, and uses its quota: a scene is a whole session. The model has only the
Shapeword tools, all listed from the start, and none of the user's settings, memory or other servers. Runs
differ from one another, so compare sums over the scenes, not single ones. The results go to
<out>/<label>.json; the logs beside it hold everything that was said and called.

    python drive.py --recount <results.json> --label 1.32 --out <folder for logs>

counts the typed heights of an earlier run again from its logs, and changes only those in the file."""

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


class Heights:
    """The heights typed for objects (not cameras or lamps, which have no surface to rest on), other than 0, in calls
    that were carried out: `free` ones, and those of `parts`, which are relative to the parent and stay right when it
    moves. A description that was rejected counts once it is applied, as corrected. One is kept over a whole session."""

    def __init__(self):
        self.parents, self.rejected = {}, {}
        self.free = self.parts = 0

    def place(self, name, args):
        if "parent" in args:
            self.parents[name] = args["parent"]
        at = args.get("location")
        if isinstance(at, list) and len(at) == 3 and isinstance(at[2], (int, float)) and abs(at[2]) > 1e-6:
            if self.parents.get(name):
                self.parts += 1
            else:
                self.free += 1

    def described(self, args):
        """apply_scene's entries, with a correction put into what it corrects."""
        given = args.get("objects") if isinstance(args.get("objects"), dict) else {}
        entries = dict(self.rejected.get(str(args.get("again")), {}))
        for name, entry in given.items():
            if name not in entries or not isinstance(entry, dict) or not isinstance(entries[name], dict):
                if entry is None and name in entries:
                    del entries[name]
                else:
                    entries[name] = entry
            else:
                entries[name] = {**entries[name], **entry}
        return entries

    def call(self, tool, args, done, kept=""):
        """One call, or step of run_tools. `kept`: what the result says of a description that was not applied."""
        if tool == "apply_scene":
            entries = self.described(args)
            number = re.search(r"number (\d+)", kept)
            if number:
                self.rejected[number.group(1)] = entries
            elif done and args.get("dry_run") is not True:
                for name, e in entries.items():
                    if e is None:
                        self.parents.pop(name, None)
                    elif isinstance(e, dict) and "light" not in e and "camera" not in e:
                        self.place(name, e)
        elif not done:
            return
        elif tool == "set_parent":
            for name in args.get("names") or [args.get("name")]:
                self.parents[name] = args.get("parent")
        elif (tool.startswith("create_") or tool in ("set_transform", "duplicate_object")) and tool not in ("create_camera", "create_light", "create_bones"):
            self.place(args.get("new_name") or args.get("name"), args)


def written_so_far(events):
    """Output tokens of the whole session up to here. The events of single messages only carry a partial figure."""
    result = next((e for e in reversed(events) if e.get("type") == "result"), {})
    return sum(int(u.get("outputTokens") or 0) for u in (result.get("modelUsage") or {}).values())


def text_of(block):
    """The texts of a tool's result."""
    content = block.get("content")
    return [content] if isinstance(content, str) else [c.get("text", "") for c in content or [] if c.get("type") == "text"]


def data_of(block):
    for text in text_of(block):
        try:
            data = json.loads(text)
        except ValueError:
            continue
        if isinstance(data, dict):
            return data
    return {}


def count_heights(events, heights):
    """The heights typed in one part of a session: (free, of parts)."""
    before = heights.free, heights.parts
    results = {}
    for e in events:
        message = e.get("message") or {}
        if e.get("type") == "user" and isinstance(message.get("content"), list):
            results.update({b.get("tool_use_id"): b for b in message["content"] if b.get("type") == "tool_result"})
    for e in events:
        if e.get("type") != "assistant":
            continue
        for block in (e.get("message") or {}).get("content") or []:
            if block.get("type") != "tool_use" or block.get("id") not in results:
                continue
            result = results[block["id"]]
            data, name = data_of(result), block["name"].split("__")[-1]
            calls = steps_of(name, block.get("input") or {})
            done = len(calls) if not result.get("is_error") else len(data.get("steps") or []) if name == "run_tools" else 0
            for i, (tool, args) in enumerate(calls):
                # Only the step that failed can have left a description.
                heights.call(tool, args, i < done, str(data.get("kept") or "") if i == done or name != "run_tools" else "")
    return heights.free - before[0], heights.parts - before[1]


def count(events, heights):
    """What one part of a session took, from its stream of events. `heights`: those of the session so far."""
    usage, tools, texts, steps, errors = {}, {}, [], 0, 0
    for e in events:
        message = e.get("message") or {}
        if e.get("type") == "assistant":
            usage[message.get("id")] = message.get("usage") or {}
            for block in message.get("content") or []:
                if block.get("type") != "tool_use":
                    continue
                name = block["name"].split("__")[-1]
                tools[name] = tools.get(name, 0) + 1
                steps += len(steps_of(name, block.get("input") or {}))
        elif e.get("type") == "user" and isinstance(message.get("content"), list):
            for block in message["content"]:
                if block.get("type") != "tool_result":
                    continue
                errors += bool(block.get("is_error"))
                texts += text_of(block)
    warnings = 0
    for text in texts:
        try:
            data = json.loads(text)
        except ValueError:
            continue
        found = data.get("warnings") if isinstance(data, dict) else None
        warnings += sum(1 for w in found or [] if isinstance(w, str) and PLACING.search(w))
    free, parts = count_heights(events, heights)
    total = lambda key: sum(int(u.get(key) or 0) for u in usage.values())
    result = next((e for e in reversed(events) if e.get("type") == "result"), {})
    return {"turns": len(usage), "tool_calls": sum(tools.values()), "steps": steps, "failed_calls": errors, "written_z": free,
            "written_z_parts": parts, "placement_warnings": warnings,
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


def recount(options):
    """The typed heights of a run counted again from its logs, in its results."""
    with open(options.recount, encoding="utf-8") as f:
        results = json.load(f)
    for row in results["scenes"]:
        heights, events, parts = Heights(), [], [p for p in ("build", "change") if p in row]
        with open(os.path.join(options.out, options.label, row["scene"], "session.jsonl"), encoding="utf-8") as log:
            for line in log:
                try:
                    events.append(json.loads(line))
                except ValueError:
                    continue
                if events[-1].get("type") == "result" and parts:
                    part, new = row[parts.pop(0)], {}
                    free, of_parts = count_heights(events, heights)
                    for key, value in part.items():
                        if key != "written_z_parts":
                            new[key] = free if key == "written_z" else value
                        if key == "written_z":
                            new["written_z_parts"] = of_parts
                    part.clear()
                    part.update(new)
                    events = []
    with open(options.recount, "w", encoding="utf-8", newline="\n") as f:
        json.dump(results, f, indent=1)
        f.write("\n")
    every = [row[p] for row in results["scenes"] for p in ("build", "change") if p in row]
    print(f"{options.label}: {sum(p['written_z'] for p in every)} free, {sum(p['written_z_parts'] for p in every)} of parts")


class NoTools(Exception):
    """The session began before Shapeword had answered: on a busy computer it can take too long to start."""


def drive(options, scene, brief):
    for _ in range(4):
        try:
            return drive_once(options, scene, brief)
        except NoTools:
            print(f"{scene}: the session got no tools, starting it again", flush=True)
            time.sleep(20)
    raise SystemExit(f"{scene}: no session got Shapeword's tools; does {options.exe} start?")


def drive_once(options, scene, brief):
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
    parts, cost, seen, heights = {}, 0.0, {}, Heights()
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
                        if not seen["tools"]:
                            p.kill()
                            raise NoTools
                    if events[-1].get("type") == "result":
                        break
                parts[part] = count(events, heights)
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
                      f"{v['written_z']} z + {v['written_z_parts']} of parts, {v['ended']}" for k, v in parts.items())
    print(f"{scene}: {row['minutes']} min, ${row['cost_usd']}, {line}", flush=True)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe")
    parser.add_argument("--recount", default="")
    parser.add_argument("--label", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--scenes", default="")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--model", default="claude-opus-5-6")
    parser.add_argument("--effort", default="medium")
    parser.add_argument("--budget", type=float, default=5.0, help="most a scene may cost, in dollars at API prices")
    parser.add_argument("--minutes", type=float, default=25.0, help="most a scene may take")
    options = parser.parse_args()
    if options.recount:
        return recount(options)
    if not options.exe:
        parser.error("--exe is needed")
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
