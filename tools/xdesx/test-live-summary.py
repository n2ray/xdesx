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
assert a["wm_layers"] == a["host_layers"] == {"n": 0}
assert a["packed_layers"] is None and a["operations"] == {}
assert a["present_coverage_percent"] == 75
assert b["present_coverage_percent"] == 0


def presented(seq, ns, lease=9):
    return f"live presented: seq={seq} lease={lease} present_ns={ns}"


def stack(seq, layers, packed):
    return f"xdesx-wm stack: seq={seq} lease=9 layers={layers} packed={packed}"


geometry = " layers=6 changed=3 geometry=2 position=1 buffers=0 restack=1 retired=0"
buffers = " layers=4 changed=2 geometry=0 position=0 buffers=1 restack=0 retired=1"
lines = [
    presented(2, 20000000), presented(2, 20000000), presented(2, 21000000, lease=77),
    stack(2, 4, 2), stack(1, 6, 0), stack(1, 6, 0),
    host(1, 2000000, 4000000) + geometry, host(2, 18000000, 0) + buffers,
    wm(1, 1000000, copies=0), wm(2, 17000000), wm(3, 34000000),
    host(3, 35000000, 0), presented(3, 38000000),
    "live renderer: event=root time_ns=999999",
    "live renderer: event=shape time_ns=1000000",
    "live renderer: event=position time_ns=1000001",
    "live renderer: event=position time_ns=17000000",
    "live renderer: event=duplicate time_ns=18000000",
    "live renderer: event=hide time_ns=19000000",
]
for stream in (lines, reversed(lines)):
    result = summarize(stream, 1000000, 19000000)
    assert result["renderer"] == {"shape": 1, "position": 2, "duplicate": 1}
    assert result["incomplete_lines"] == 0
    a, = result["leases"]
    assert a["wm_layers"] == a["host_layers"] == {"n": 2, "min": 4, "max": 6, "mean": 5}
    assert a["operations"] == dict(changed=5, geometry=2, position=1, buffers=1, restack=1, retired=1)
    assert (a["packed_frames"], a["packed_layers"]) == (1, 2)
    assert (a["present_timestamps"], a["late_present_timestamps"], a["present_coverage_percent"]) == (2, 1, 100)
    assert a["ms"]["present_interval"] == {"n": 1, "median": 16, "p95": 16}
assert summarize(lines)["leases"][0]["late_present_timestamps"] == 2

bad = [wm(1, 1), host(1, 2, 0) + " layers=1 changed=0",
       presented(1, 0), presented(1, -1), presented(1, 1), presented(1, 2**63 - 1),
       wm(2, 10), host(2, 12, 14), presented(2, 15),
       wm(3, 20, ok=0), host(3, 22, 23), stack(3, 5, 1), presented(3, 23),
       wm(4, 30), presented(4, 35), stack(4, 1, 2),
       "live renderer: time_ns=20", "live renderer: event=position time_ns=-2"]
result = summarize(bad)
assert result["incomplete_lines"] == 4 and result["renderer"] == {}
a, = result["leases"]
assert (a["host_matches"], a["present_timestamps"], a["conflicting_timestamps"]) == (2, 0, 1)
assert a["ms"]["wm_start_to_present"] == {"n": 0}
assert not a["operations"] and a["packed_frames"] is None
assert summarize([wm(1, 1, ok=0)])["leases"][0]["present_coverage_percent"] is None
assert summarize(["live renderer: event=position time_ns=1"])["renderer"] == {"position": 1}
limited = ["live renderer: event=limit time_ns=25"]
assert not summarize(limited, end_ns=25)["renderer_limit_reached"]
assert summarize(limited, start_ns=26)["renderer_limit_reached"]
print("PASS live timing summary: lease isolation, clips, late fences, coverage, layer changes, renderer events")
