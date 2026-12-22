"""Fail closed on unexpected release diagnostics. Both original XML reports stay intact."""
from pathlib import Path
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
REPORTS = ("lorie-app/build/reports/lint-results-standaloneRelease.xml",
           "receiver/build/reports/lint-results-release.xml")
APPROVED = {
    ("ScopedStorage", "lorie-app/src/main/AndroidManifest.xml",
     '<uses-permission android:name="android.permission.MANAGE_EXTERNAL_STORAGE" />'),
    ("ChromeOsAbiSupport", "lorie-app/build.gradle", "ndk.abiFilters 'arm64-v8a'"),
}


def check(root=ROOT):
    remaining = APPROVED.copy()
    rejected = 0
    for report in REPORTS:
        issues = ET.parse(root / report).getroot()
        if issues.tag != "issues":
            raise ValueError(report)
        for item in issues.findall("issue"):
            loc = item.find("location")
            file = loc.get("file", "") if loc is not None else ""
            line = int(loc.get("line", "0")) if loc is not None else 0
            path = (root / file).resolve()
            source = path.relative_to(root).as_posix() if path.is_relative_to(root) else file
            key = (item.get("id"), source, item.get("errorLine1", "").strip())
            approved = (report == REPORTS[0] and item.get("severity") == "Warning"
                        and key in remaining and line > 0 and
                        path.read_text().splitlines()[line - 1].strip() == key[2])
            print("REVIEWED" if approved else "BLOCKED", item.get("severity"), source, line,
                  item.get("id"), item.get("message"))
            if approved:
                remaining.remove(key)
            else:
                rejected += 1
    if rejected:
        raise SystemExit(f"{rejected} unexpected release diagnostics")


if __name__ == "__main__":
    check()
