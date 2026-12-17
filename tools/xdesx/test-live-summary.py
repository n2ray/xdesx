"""Cross-lease, partial trace and missing-fence regression checks."""
import runpy
from pathlib import Path

summarize = runpy.run_path(str(Path(__file__).with_name("summarize-live.py")))["summarize"]


def wm(seq, start, lease=9, copies=1, ok=1):
    return (f"xdesx-wm trace: seq={seq} start_ns={start} copies={copies} prep_ns=104000 "
            f"dri3_ns=200000 wait_ns=0 ipc_ns=3000000 async={int(copies > 0)} "
            f"ok={ok} v3=1 lease={lease}")


def host(seq, apply, present):
    return (f"06-13 12:31 I XDesX : live trace: seq={seq} apply_ns={apply} "
            f"callback_ns={apply+3000000} latch_ns={apply+900000} present_ns={present} "
            f"release_ns={apply+3200000} ok=1 lease=9")


rows = [
    "Ignored session line", wm(1, 1000000), wm(2, 17000000, copies=0),
    wm(3, 34000000), wm(4, 51000000), wm(5, 68000000, ok=0),
    wm(1, 82000000, lease=31),
    "xdesx-wm damage: seq=1 id=2 clipped=1 sampled=1 pixels=40 full=800 lease=9",
    "xdesx-wm damage: seq=3 id=2 clipped=1 sampled=0 pixels=-1 full=800 lease=9",
    "xdesx-wm damage: seq=4 id=2 clipped=0 sampled=0 pixels=800 full=800 lease=9",
    "xdesx-wm trace: seq=6", host(1, 2000000, 4000000), host(2, 18000000, 20000000),
    host(3, 35000000, 0), host(4, 52000000, 54000000), host(9, 99000000, 101000000)]
result = summarize(rows)
assert result["incomplete_lines"] == 1
a, b = result["leases"]
assert (a["frames"], a["failed"], a["geometry_only"], a["copies"]) == (5, 1, 1, 3)
assert (a["host_matches"], a["async_frames"], a["present_timestamps"]) == (4, 3, 3)
assert (a["clipped"], a["sampled_clips"], a["sampled_clip_area_percent"]) == (2, 1, 5)
assert a["ms"]["wm_start_to_present"] == {"n": 3, "median": 3, "p95": 3}
assert a["ms"]["present_interval"] == {"n": 1, "median": 16, "p95": 16}
assert a["ms"]["local_wait"] == {"n": 0}
assert b["host_matches"] == 0 and b["sampled_clip_area_percent"] is None
assert summarize(rows, 17000000, 34000000)["leases"][0]["frames"] == 1
assert summarize([])["leases"] == []
print("PASS live timing summary: lease isolation, clip samples, missing timestamps, intervals, time range")
