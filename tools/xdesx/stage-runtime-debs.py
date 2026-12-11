"""Stage a runtime-debs release from the lock that package-runtime.py --lock just wrote.

The release name carries the sha256 of what it holds - the sorted "name sha256" lines of the lock, first 8 hex - so
the name of a release says exactly which debs are in it. This writes PROVENANCE.txt (each deb's upstream URL, as the
--lock run saw it in the Termux indexes it cached), SHA256SUMS, and the debs themselves.
"""
import gzip
import hashlib
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LOCK = Path(__file__).resolve().parent / "packages.lock.json"
CACHE = Path(os.environ.get("XDESX_PACKAGE_CACHE", "/tmp/xdesx-pkgs"))
DATE = sys.argv[1]
OUT = Path(sys.argv[2]) if len(sys.argv) > 2 else Path("/tmp/xdesx-runtime-debs")
lock = json.loads(LOCK.read_text())
packages = lock["packages"]
digest = hashlib.sha256("".join(f"{n} {packages[n][1]}\n" for n in sorted(packages)).encode()).hexdigest()[:8]
stage = OUT / f"runtime-debs-{DATE}-{digest}"
# Where each deb came from: the indexes --lock downloaded, so the record is what the run checked against.
upstream = {}
for repo in ("main", "x11"):
    for par in gzip.open(CACHE / (repo + ".gz"), "rt").read().split("\n\n"):
        fields = dict(l.split(": ", 1) for l in par.splitlines() if ": " in l and not l.startswith(" "))
        if "Package" in fields:
            upstream[(fields["Package"], fields["Version"])] = "https://packages-cf.termux.dev/apt/termux-" + repo + "/" + fields["Filename"]
stage.mkdir(parents=True, exist_ok=True)
sums, prov = [], []
for name in sorted(packages):
    deb, sha = packages[name]
    data = (CACHE / deb).read_bytes()
    if hashlib.sha256(data).hexdigest() != sha:
        sys.exit(f"{deb}: the cache does not match the lock")
    (stage / deb).write_bytes(data)
    sums.append(f"{sha}  {deb}\n")
    prov.append(f"{deb}\t{sha}\t{upstream[(name, deb.rsplit('_', 2)[1])]}")
(stage / "SHA256SUMS").write_text("".join(sums))
(stage / "PROVENANCE.txt").write_text(
    f"The {len(packages)} debs that n2ray/xdesx releases as {stage.name}, each the build whose sha256\n"
    f"tools/xdesx/packages.lock.json pins; the URL is that version's entry in the Termux index on {DATE}.\n\n"
    + "\n".join(prov) + "\n")
print(stage.name, len(packages), "debs")
