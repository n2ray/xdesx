"""Summarize a Chrome JSON trace. Pass matching steady-state blink.user_timing marks.

Captures must enable devtools.timeline, gpu, viz, cc and blink.user_timing.
Nested duration events can overlap. Use thread CPU duration for CPU claims.
"""
import argparse
import collections
import gzip
import json


def summarize(events, start, end):
    threads = {}
    marks = collections.defaultdict(list)
    for event in events:
        key = event.get("pid"), event.get("tid")
        if event.get("name") == "thread_name":
            threads[key] = event["args"]["name"]
        if "blink.user_timing" in event.get("cat", "").split(","):
            marks[event["name"]].append(event["ts"])
    if len(marks[start]) != 1 or len(marks[end]) != 1 or marks[end][0] <= marks[start][0]:
        raise ValueError("Expected one ordered pair of measurement marks")
    begin, finish = marks[start][0], marks[end][0]
    groups = collections.defaultdict(list)
    for event in events:
        if event.get("ph") != "X" or event.get("dur", 0) <= 0:
            continue
        if not (begin <= event["ts"] and event["ts"] + event["dur"] <= finish):
            continue
        key = event["pid"], event["tid"], event["name"]
        groups[key].append(event)
    rows = []
    for (pid, tid, name), spans in groups.items():
        elapsed = sorted(s["dur"] for s in spans)
        cpu = [s["tdur"] for s in spans if s.get("tdur", -1) >= 0]
        rows.append(dict(pid=pid, tid=tid, thread=threads.get((pid, tid), ""), event=name,
                         count=len(spans), wall_total_ms=sum(elapsed)/1000,
                         wall_p95_ms=elapsed[(95*len(elapsed)+99)//100-1]/1000,
                         cpu_total_ms=sum(cpu)/1000 if len(cpu)==len(spans) else None))
    return sorted(rows, key=lambda r: -r["wall_total_ms"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace")
    parser.add_argument("--start", default="xdesx-begin")
    parser.add_argument("--end", default="xdesx-end")
    args = parser.parse_args()
    reader = gzip.open if args.trace.endswith(".gz") else open
    with reader(args.trace, "rt") as stream:
        trace = json.load(stream)
    events = trace["traceEvents"] if isinstance(trace, dict) else trace
    print(json.dumps(summarize(events, args.start, args.end), indent=2))
