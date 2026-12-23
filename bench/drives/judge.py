"""Which version's scenes look better: the scenes of two test drives (drive.py), rendered the same way and compared
by a Claude that is not told which is which.

    python judge.py --exe <shapeword.exe> --out <folder for logs> <label A> <label B> [--scenes desk,forest] [--render-only]

Both versions' saved scenes are rendered by the one --exe through their own cameras, so what is judged is what was
built, not the renderer. Each pair is judged twice with the pictures swapped: a judge that likes the first picture
better, whatever it shows, then cancels out, and shows up as disagreement. A judgement counts half for "same".

It uses the quota of the signed-in Claude Code: two short questions with two pictures for each scene, before and
after its change. --render-only makes the pictures and asks nothing. The pictures and judgements go to
<out>/<A>-<B>-judged/. With a handful of scenes only a clear majority means anything: the last line says how
likely the result is by chance."""

import argparse
import base64
import json
import math
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
QUESTIONS = {
    "brief": "shows what the brief asks for: everything there, nothing wrong or missing",
    "faults": "has fewer visible faults: floating, sunken or colliding things, holes, broken shapes, wrong sizes",
    "looks": "looks better as a picture: believable materials, light, shapes, detail and framing",
    "overall": "is the better answer to the brief, all in all",
}
SYSTEM = ("You compare two pictures of 3D scenes made from the same brief. Look closely at both before answering, and judge only what "
          "you can see. For each question answer 'first', 'second', or 'same' when neither is clearly ahead.")
SCHEMA = {
    "type": "object", "additionalProperties": False, "required": ["seen", *QUESTIONS],
    "properties": {"seen": {"type": "string", "description": "What you see in each and how they differ, in three sentences or fewer."},
                   **{k: {"type": "string", "enum": ["first", "second", "same"], "description": f"Which picture {v}."} for k, v in QUESTIONS.items()}},
}


def render(options, label, scene, part):
    """The picture of a saved scene, or nothing when the drive saved none."""
    folder = os.path.join(options.out, label, scene)
    if not os.path.exists(os.path.join(folder, part + ".shapeword")):
        return None
    picture = os.path.join(options.folder, f"{scene}-{part}-{label}.png")
    if os.path.exists(picture) and not options.again:
        return picture
    calls = [("open_scene", {"path": part + ".shapeword"}),
             ("render_image", {"width": 1200, "height": 800, "samples": options.samples, "max_seconds": options.seconds, "path": picture, "overwrite": True})]
    lines = [{"jsonrpc": "2.0", "id": 1, "method": "initialize",
              "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "judge", "version": "1"}}},
             {"jsonrpc": "2.0", "method": "notifications/initialized"}]
    lines += [{"jsonrpc": "2.0", "id": i + 2, "method": "tools/call", "params": {"name": n, "arguments": a}} for i, (n, a) in enumerate(calls)]
    out = subprocess.run([options.exe, "--headless", "--mcp"], input="\n".join(map(json.dumps, lines)) + "\n", capture_output=True, text=True,
                         encoding="utf-8", timeout=options.seconds + 180, cwd=folder).stdout
    for r in map(json.loads, out.splitlines()):
        if r.get("id") in (2, 3) and (r.get("error") or r.get("result", {}).get("isError")):
            raise SystemExit(f"{label}, {scene}, {part}: {json.dumps(r)[:400]}")
    return picture


def ask(options, brief, first, second):
    """One judgement: the answers, by question."""
    def image(path):
        with open(path, "rb") as f:
            return {"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": base64.b64encode(f.read()).decode()}}
    content = [{"type": "text", "text": f"The brief: {brief}\n\nThe first picture:"}, image(first),
               {"type": "text", "text": "The second picture:"}, image(second), {"type": "text", "text": "Compare them."}]
    env = {k: v for k, v in os.environ.items() if not k.startswith("CLAUDE")}
    command = ["claude", "-p", "--model", options.model, "--effort", options.effort, "--system-prompt", SYSTEM, "--tools", "", "--strict-mcp-config",
               "--setting-sources", "", "--no-session-persistence", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
               "--json-schema", json.dumps(SCHEMA), "--max-budget-usd", "1"]
    message = json.dumps({"type": "user", "message": {"role": "user", "content": content}}) + "\n"
    said = subprocess.run(command, input=message, capture_output=True, text=True, encoding="utf-8", timeout=300, cwd=options.folder, env=env)
    for line in said.stdout.splitlines():
        try:
            event = json.loads(line)
        except ValueError:
            continue
        if event.get("type") == "result" and event.get("structured_output"):
            return event["structured_output"], event.get("total_cost_usd") or 0.0
    raise RuntimeError(f"no judgement: {(said.stderr or said.stdout)[-400:]}")


def chance(wins, losses):
    """How often a fair coin would give a result at least this lopsided (two-sided sign test)."""
    n, k = wins + losses, max(wins, losses)
    return min(1.0, 2 * sum(math.comb(n, i) for i in range(k, n + 1)) / 2 ** n) if n else 1.0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("labels", nargs=2)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--scenes", default="")
    parser.add_argument("--samples", type=int, default=128)
    parser.add_argument("--seconds", type=float, default=60.0, help="most a render may take")
    parser.add_argument("--model", default="claude-opus-5-6")
    parser.add_argument("--effort", default="medium")
    parser.add_argument("--jobs", type=int, default=2, help="judgements at a time")
    parser.add_argument("--again", action="store_true", help="render pictures that are there already")
    parser.add_argument("--render-only", action="store_true")
    options = parser.parse_args()
    options.exe, options.out = os.path.abspath(options.exe), os.path.abspath(options.out)
    a, b = options.labels
    options.folder = os.path.join(options.out, f"{a}-{b}-judged")
    os.makedirs(options.folder, exist_ok=True)
    with open(os.path.join(HERE, "scenes.json"), encoding="utf-8") as f:
        briefs = json.load(f)
    pairs = []
    for scene in options.scenes.split(",") if options.scenes else list(briefs):
        for part in ("build", "change"):
            pictures = [render(options, label, scene, part) for label in (a, b)]  # one at a time: a render takes every core
            if None in pictures:
                print(f"{scene}, {part}: left out, no scene saved by {' and '.join(l for l, p in zip((a, b), pictures) if p is None)}", flush=True)
                continue
            brief = briefs[scene]["build"] + ("" if part == "build" else " Then this change was asked for: " + briefs[scene]["change"])
            pairs.append((scene, part, brief, pictures))
    print(f"{len(pairs)} pairs in {options.folder}", flush=True)
    if options.render_only or not pairs:
        return 0

    def judge(pair):
        scene, part, brief, (one, two) = pair
        straight, cost = ask(options, brief, one, two)
        swapped, more = ask(options, brief, two, one)
        names = ({"first": a, "second": b, "same": "same"}, {"first": b, "second": a, "same": "same"})
        row = {"scene": scene, "part": part, "cost_usd": round(cost + more, 3), "seen": [straight["seen"], swapped["seen"]],
               **{q: [names[0][straight[q]], names[1][swapped[q]]] for q in QUESTIONS}}
        print(f"{scene}, {part}: overall {' / '.join(row['overall'])}", flush=True)
        return row

    with ThreadPoolExecutor(options.jobs) as pool:
        rows = list(pool.map(judge, pairs))
    totals = {}
    for q in QUESTIONS:
        points = {label: sum(r[q].count(label) + r[q].count("same") / 2 for r in rows) for label in (a, b)}
        # A pair is won when its two judgements lean one way: they are about the same pictures, not two results.
        leans = [r[q].count(b) - r[q].count(a) for r in rows]
        wins, losses = sum(x > 0 for x in leans), sum(x < 0 for x in leans)
        totals[q] = {"points": points, "pairs_won": {b: wins, a: losses}, "by_chance": round(chance(wins, losses), 3),
                     "opposite": sum(set(r[q]) == {a, b} for r in rows)}
        print(f"{q:8} {b} {points[b]:g} : {points[a]:g} {a}; pairs {wins} : {losses}, by chance {totals[q]['by_chance']:.0%}; "
              f"{totals[q]['opposite']} of {len(rows)} judged the opposite way when swapped")
    with open(os.path.join(options.folder, "judged.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump({"labels": [a, b], "model": options.model, "effort": options.effort, "totals": totals, "pairs": rows}, f, indent=1)
        f.write("\n")
    print(f"${sum(r['cost_usd'] for r in rows):.2f} at API prices")
    return 0


if __name__ == "__main__":
    sys.exit(main())
