"""Summarize a short XDESX_WM_TRACE=1 capture. All times use CLOCK_MONOTONIC.

python3 tools/xdesx/summarize-live.py xdesx-session.log [android-logcat.txt]

Copy the session log before restarting the desktop. Match the Android XDesX
tag by lease and sequence, never by buffer slot or by log file wall time.
The WM start timestamp is not an input event. Unmeasured clips and absent
present fences are omitted, not converted to zeroes or estimated bandwidth.
Renderer events have no lease and use their own event time. Late presentation
records follow their originating WM submission even after the time range ends.
"""
import argparse
import json
import math
import re
import statistics
from collections import Counter, defaultdict
from pathlib import Path


FIELDS = {
    "xdesx-wm trace:": "seq lease start_ns copies prep_ns dri3_ns wait_ns ipc_ns async ok v3",
    "xdesx-wm damage:": "seq lease id clipped sampled pixels full",
    "live trace:": "seq lease apply_ns callback_ns latch_ns present_ns release_ns ok",
    "live presented:": "seq lease present_ns",
    "xdesx-wm stack:": "seq lease layers packed",
    "live renderer:": "time_ns",
}
OPS = ("changed", "geometry", "position", "buffers", "restack", "retired")


def layer_counts(rows):
    counts = [row["layers"] for row in rows]
    if not counts:
        return {"n": 0}
    return {"n": len(counts), "min": min(counts), "max": max(counts),
            "mean": round(statistics.mean(counts), 3)}


def percent(count, total):
    return round(100 * count / total, 3) if total else None


def millis(values):
    samples = sorted(t for t in values if t >= 0)
    if not samples:
        return {"n": 0}
    return {"n": len(samples),
            "median": round(statistics.median(samples) / 1e6, 4),
            "p95": round(samples[math.ceil(0.95 * len(samples)) - 1] / 1e6, 4)}


def report(lease, frames):
    wm = [f["wm"] for f in frames if "wm" in f]
    good = [f for f in frames if f.get("wm", {}).get("ok")]
    content = [f["wm"] for f in good if f["wm"]["copies"]]
    copies = sum(w["copies"] for w in content)
    damage = [d for f in good for d in f.get("damage", {}).values()]
    clips = [d for d in damage if d["clipped"]]
    sampled = [d for d in clips if d["sampled"] and d["pixels"] >= 0 and d["full"] > 0]
    stacks = [f["stack"] for f in good if "stack" in f]
    paired = []
    shown = {}
    late = conflicts = 0
    for f in good:
        w, h = f["wm"], f.get("host")
        if not h or not h["ok"] or h["apply_ns"] < w["start_ns"]:
            continue
        paired.append((w, h))
        # Never substitute callback/latch time or include an unsignalled
        # sentinel. Repeated copies of the same timestamp are harmless.
        stamps = {t for t in (h["present_ns"], *f.get("presented", ()))
                  if 0 < h["apply_ns"] <= t < 2**62}
        if len(stamps) == 1:
            shown[w["seq"]] = stamps.pop()
            late += shown[w["seq"]] != h["present_ns"]
        elif stamps:
            conflicts += 1
    detailed = [h for _, h in paired if all(k in h for k in OPS) and "layers" in h]
    return {
        "lease": lease, "frames": len(wm), "failed": len(wm) - len(good),
        "v2_frames": sum(not w["v3"] for w in wm),
        "content_frames": len(content), "geometry_only": len(good) - len(content),
        "async_frames": sum(w["async"] for w in content),
        "copies": copies, "damage_rows": len(damage), "clipped": len(clips),
        "sampled_clips": len(sampled),
        "sampled_clip_area_percent": (round(100 * sum(d["pixels"] for d in sampled) /
                                            sum(d["full"] for d in sampled), 3) if sampled else None),
        "host_matches": len(paired), "present_timestamps": len(shown),
        "present_coverage_percent": percent(len(shown), len(good)),
        "late_present_timestamps": late, "conflicting_timestamps": conflicts,
        "wm_layers": layer_counts(stacks), "host_layers": layer_counts(detailed),
        "packed_frames": sum(bool(r["packed"]) for r in stacks) if stacks else None,
        "packed_layers": sum(r["packed"] for r in stacks) if stacks else None,
        "operations": {k: sum(h[k] for h in detailed) for k in OPS} if detailed else {},
        "ms": {
            "prepare": millis(f["wm"]["prep_ns"] for f in good),
            "dri3_reply": millis(w["dri3_ns"] for w in content),
            "local_wait": millis(w["wait_ns"] for w in content if not w["async"]),
            "ipc_including_ack": millis(f["wm"]["ipc_ns"] for f in good),
            "apply_to_callback": millis(h["callback_ns"] - h["apply_ns"] for _, h in paired),
            "callback_to_release": millis(h["release_ns"] - h["callback_ns"] for _, h in paired),
            "wm_start_to_present": millis(shown[w["seq"]] - w["start_ns"]
                                          for w, _ in paired if w["seq"] in shown),
            "present_interval": millis(t - shown[i-1] for i, t in shown.items()
                                       if i-1 in shown and t > shown[i-1]),
        },
    }


def summarize(lines, start_ns=None, end_ns=None):
    traces = defaultdict(lambda: defaultdict(dict))
    renderer = Counter()
    truncated = False
    invalid = 0

    def in_range(ns):
        return (start_ns is None or ns >= start_ns) and (end_ns is None or ns < end_ns)

    for line in lines:
        tag = next((name for name in FIELDS if name in line), None)
        if tag is None:
            continue
        data = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)\b", line.split(tag, 1)[1])}
        if not all(key in data for key in FIELDS[tag].split()):
            invalid += 1
            continue
        if tag == "live renderer:":
            event = re.search(r"(?:^|\s)event=([a-zA-Z0-9._-]+)(?=\s|$)", line.split(tag, 1)[1])
            if not event or data["time_ns"] < 0:
                invalid += 1
            elif event[1] == "limit":
                if end_ns is None or data["time_ns"] < end_ns:
                    truncated = True
            elif in_range(data["time_ns"]):
                renderer[event[1]] += 1
            continue
        f = traces[data["lease"]][data["seq"]]
        if tag == "xdesx-wm damage:":
            f.setdefault("damage", {})[data["id"]] = data
        elif tag == "live presented:":
            f.setdefault("presented", set()).add(data["present_ns"])
        elif tag == "xdesx-wm stack:":
            if data["layers"] >= data["packed"] >= 0:
                f["stack"] = data
            else:
                invalid += 1
        elif tag == "live trace:":
            extra = ("layers",) + OPS
            if any(k in data for k in extra) and not all(data.get(k, -1) >= 0 for k in extra):
                invalid += 1
                for k in extra:
                    data.pop(k, None)
            f["host"] = data
        else:
            f["wm"] = data
    reports = []
    for lease, rows in traces.items():
        frames = [row for row in rows.values() if "wm" in row and in_range(row["wm"]["start_ns"])]
        if frames:
            reports.append(report(lease, frames))
    return {"leases": reports, "renderer": dict(renderer), "renderer_limit_reached": truncated,
            "incomplete_lines": invalid}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("logs", nargs="+", type=Path)
    p.add_argument("--start-ns", type=int, help="first WM start time, inclusive")
    p.add_argument("--end-ns", type=int, help="first WM start time to omit")
    args = p.parse_args()

    def lines():
        for path in args.logs:
            with path.open(encoding="utf-8", errors="replace") as stream:
                yield from stream

    print(json.dumps(summarize(lines(), args.start_ns, args.end_ns), indent=2))


if __name__ == "__main__":
    main()
