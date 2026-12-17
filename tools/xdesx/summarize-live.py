"""Summarize a short XDESX_WM_TRACE=1 capture. All times use CLOCK_MONOTONIC.

python3 tools/xdesx/summarize-live.py xdesx-session.log [android-logcat.txt]

Copy the session log before restarting the desktop. Match the Android XDesX
tag by lease and sequence, never by buffer slot or by log file wall time.
The WM start timestamp is not an input event. Unmeasured clips and absent
present fences are omitted, not converted to zeroes or estimated bandwidth.
"""
import argparse
import json
import math
import re
import statistics
from collections import defaultdict
from pathlib import Path


FIELDS = {
    "xdesx-wm trace:": "seq lease start_ns copies prep_ns dri3_ns wait_ns ipc_ns async ok v3",
    "xdesx-wm damage:": "seq lease id clipped sampled pixels full",
    "live trace:": "seq lease apply_ns callback_ns latch_ns present_ns release_ns ok",
}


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
    paired = [(f["wm"], f["host"]) for f in good
              if f.get("host", {}).get("ok") and f["host"]["apply_ns"] >= f["wm"]["start_ns"]]
    shown = {w["seq"]: h["present_ns"] for w, h in paired if h["present_ns"] >= h["apply_ns"] > 0}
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
    invalid = 0
    for line in lines:
        tag = next((name for name in FIELDS if name in line), None)
        if tag is None:
            continue
        data = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)\b", line.split(tag, 1)[1])}
        if not all(key in data for key in FIELDS[tag].split()):
            invalid += 1
            continue
        f = traces[data["lease"]][data["seq"]]
        if tag == "xdesx-wm damage:":
            f.setdefault("damage", {})[data["id"]] = data
        else:
            f["host" if tag == "live trace:" else "wm"] = data
    reports = []
    for lease, rows in traces.items():
        frames = [row for row in rows.values() if "wm" in row
                  and (start_ns is None or row["wm"]["start_ns"] >= start_ns)
                  and (end_ns is None or row["wm"]["start_ns"] < end_ns)]
        if frames:
            reports.append(report(lease, frames))
    return {"leases": reports, "incomplete_lines": invalid}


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
