"""Measure the physical phone across one steady workload. CPU is percent of a single core."""
import argparse
import json
import shlex
import statistics
import subprocess
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--serial", required=True)
parser.add_argument("--seconds", type=int, default=60)
parser.add_argument("--label", required=True)
parser.add_argument("--layer", help="exact SurfaceFlinger layer name for the external X surface")
args = parser.parse_args()
if args.seconds < 10:
    parser.error("sample at least 10 seconds")

def shell(cmd):
    return subprocess.check_output(["adb", "-s", args.serial, "shell", cmd], text=True, timeout=15)

def cpu():
    result = {}
    # Toybox NAME can include a Chrome helper's entire command line. Aggregate by
    # COMM instead and keep full names only for known Android and desktop services.
    named = {"io.github.n2ray.xdesx", "com.android.chrome", "com.google.android.youtube",
             "xdesx-x11", "libtermux_va.so", "surfaceflinger"}
    for line in shell("ps -A -w -o UID,PID,TIME+,COMM,NAME").splitlines()[1:]:
        fields = line.split(maxsplit=3)
        if len(fields) != 4:
            continue
        uid, pid, value, rest = fields
        comm, _, name = rest.partition("]" if rest.startswith("[") else " ")
        name = name.strip()
        if name not in named:
            name = comm.removeprefix("[")
        parts = value.split(":")
        total = 0
        for part in parts:
            total = 60 * total + float(part)
        result[(uid, pid, name)] = total
    return result

def battery():
    prefix = "/data/data/com.termux/files/usr"
    cmd = f"run-as com.termux env PATH={prefix}/bin:/system/bin PREFIX={prefix} HOME=/data/data/com.termux/files/home timeout 4 termux-battery-status"
    return json.loads(shell(cmd))

def presents():
    if not args.layer:
        return set()
    rows = shell("dumpsys SurfaceFlinger --latency " + shlex.quote(args.layer)).splitlines()
    return {int(row.split()[1]) for row in rows if len(row.split()) == 3 and
            row.split()[1].isdigit() and 0 < int(row.split()[1]) < 2**63-1}

states = []
before = cpu()
initial = presents()
present = set()
start = time.monotonic()
deadline = start + args.seconds
battery_due = start
while True:
    if time.monotonic() >= battery_due:
        states.append(battery())
        battery_due += 10
    present.update(presents() - initial)
    remaining = deadline-time.monotonic()
    if remaining <= 0:
        break
    time.sleep(min(1.5 if args.layer else 10, remaining))
after = cpu()
duration = time.monotonic()-start
# The Android UI, X server and Ubuntu share an app UID. A second desktop can run its
# own xfwm4, Burrow and Linux applications under identical names on the same phone.
package = "io.github.n2ray.xdesx"
owners = {uid for uid, _, name in before.keys() | after.keys() if name == package}
if len(owners) > 1:
    parser.error("multiple xdesx users active during the sample")
owner = next(iter(owners), None)  # Native Android baseline runs can have no xdesx process.
references = {"surfaceflinger", "com.android.chrome", "com.google.android.youtube"}
samples = {}
app_cpu = 0
for key, value in after.items():
    uid, _, name = key
    if key not in before or (uid != owner and name not in references):
        continue
    pct = 100 * (value - before[key]) / duration
    if uid == owner:
        app_cpu += pct
    samples[name] = samples.get(name, 0) + pct
samples = {name: round(value, 2) for name, value in samples.items()}
out = dict(label=args.label, seconds=round(duration, 2), cpu_one_core_pct=samples, battery=states,
           xdesx_cpu_one_core_pct=round(app_cpu, 2) if owner else None,
           burrow_seen=any(uid == owner and "burrow" in name.lower()
                           for uid, _, name in before.keys() | after.keys()))
if all(s["plugged"]=="UNPLUGGED" and s["status"]=="DISCHARGING" for s in states):
    out["mean_battery_watts"]=round(statistics.mean(abs(s["current"])*s["voltage"]/1e9 for s in states),3)
if args.layer:
    times=sorted(present)
    intervals=sorted((b-a)/1e6 for a,b in zip(times,times[1:]))
    out["surface_presents"]=len(times)
    if intervals:
        out["present_interval_ms"]={"median":round(statistics.median(intervals),2),
                                    "p95":round(intervals[int(.95*(len(intervals)-1))],2)}
print(json.dumps(out,indent=2))
