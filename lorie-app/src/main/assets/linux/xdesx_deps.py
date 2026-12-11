"""Dependency checks for xdesx application profiles. All installation is opt-in."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

PKG = re.compile(r"[a-z0-9][a-z0-9+.-]{0,100}")
VERSION = re.compile(r"(?:[0-9]+:)?[0-9][A-Za-z0-9.+~:-]{0,95}")
SOURCE = "/etc/apt/sources.list.d/ubuntu.sources"
APT_OPTIONS = ["-o", "Dir::Etc::sourcelist=" + SOURCE, "-o", "Dir::Etc::sourceparts=-",
               "-o", "APT::Get::AllowUnauthenticated=false", "-o", "Acquire::AllowInsecureRepositories=false",
               "-o", "Acquire::http::Timeout=15", "-o", "Acquire::https::Timeout=15", "-o", "Acquire::Retries=1"]
INSTALL = ["--no-remove", "--no-install-recommends", "install"]


def validate(table):
    if not isinstance(table, dict) or set(table) - {"ubuntu", "manual", "steam_apps", "steam_tools"}:
        raise ValueError("unsupported dependencies field")
    packages, manual = table.get("ubuntu", {}), table.get("manual", [])
    if not isinstance(packages, dict) or len(packages) > 24:
        raise ValueError("dependencies.ubuntu must be a table of up to 24 packages")
    for package, version in packages.items():
        if not PKG.fullmatch(package) or not isinstance(version, str) or not (version == "*" or VERSION.fullmatch(version)):
            raise ValueError("expected an Ubuntu package name and '*' or a minimum Debian version")
    if not isinstance(manual, list) or len(manual) > 12 or not all(
            isinstance(t, str) and 0 < len(t) <= 512 and t.isprintable() for t in manual):
        raise ValueError("dependencies.manual must be a list of short instructions")
    for field in ("steam_apps", "steam_tools"):
        values = table.get(field, [])
        if not isinstance(values, list) or len(values) > 16:
            raise ValueError("invalid " + field)
        for value in values:
            if field == "steam_apps":
                if type(value) is not int or not 1 <= value <= 0xffffffff:
                    raise ValueError("expected a Steam AppID")
            elif not isinstance(value, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9._+ -]{0,100}", value):
                raise ValueError("expected a local Steam compatibility tool directory name")
    return table


def command(args, timeout=40):
    try:
        return subprocess.run(args, text=True, errors="replace", stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout,
                              env={**os.environ, "LC_ALL": "C", "DEBIAN_FRONTEND": "noninteractive"})
    except (OSError, subprocess.TimeoutExpired) as e:
        raise ValueError(str(e)) from e


def installed(package):
    result = command(["/usr/bin/dpkg-query", "-W", "-f=${db:Status-Status} ${Version}", package])
    if result.returncode == 0 and result.stdout.startswith("installed "):
        return result.stdout.split()[1]
    return None


def version_ok(current, minimum):
    return current and (minimum == "*" or command(
        ["/usr/bin/dpkg", "--compare-versions", current, "ge", minimum]).returncode == 0)


def install_plan(missing):
    # Only use Ubuntu archive-keyring authenticated distribution sources.
    source = Path(SOURCE).read_text()
    stanzas = [s for s in re.split(r"\n\s*\n", source) if re.search(r"^Types:.*\bdeb\b", s, re.M)]
    if not stanzas or any(not re.search(r"^Signed-By:\s*/usr/share/keyrings/ubuntu-archive-keyring\.gpg\s*$", s, re.M)
                          or re.search(r"^(Trusted|Allow-Insecure|Allow-Weak):\s*yes", s, re.I | re.M) for s in stanzas):
        raise ValueError("Verify the Ubuntu archive source and signing key before installing.")
    result = command(["/usr/bin/apt-get", *APT_OPTIONS, "-s", *INSTALL, *missing])
    if result.returncode or re.search(r"^(Remv|Purg) ", result.stdout, re.M):
        raise ValueError(result.stdout.strip()[-1800:])
    changes = {}
    download = disk = 0
    for line in result.stdout.splitlines():
        if not line.startswith("Inst "):
            continue
        m = re.fullmatch(r"Inst (\S+)(?: \[([^\]]+)\])? \((\S+) (.+)\)", line)
        if not m:
            raise ValueError("Unrecognized APT transaction: " + line)
        pkg, old, new, origin = m.groups()
        if not re.search(r"\bUbuntu:", origin) or not version_ok(new, old or "*"):
            raise ValueError("Non-Ubuntu package or downgrade: " + line)
        if not version_ok(new, missing.get(pkg, "*")):
            raise ValueError("Ubuntu candidate is too old: " + pkg)
        changes[pkg] = new
        info = command(["/usr/bin/apt-cache", *APT_OPTIONS, "show", pkg + "=" + new])
        size = re.search(r"^Size: (\d+)$", info.stdout, re.M)
        usage = re.search(r"^Installed-Size: (\d+)$", info.stdout, re.M)
        if not size or not usage:
            raise ValueError("Missing package size: " + pkg)
        download += int(size[1])
        disk += int(usage[1]) * 1024
    if not changes or not missing.keys() <= changes.keys():
        raise ValueError("Package or required version unavailable. Refresh Ubuntu's package lists and recheck.")
    if disk > shutil.disk_usage("/").free:
        raise ValueError("Insufficient disk space for the proposed packages.")
    return changes, download, disk


def steam_game(app):
    home = Path(os.environ.get("XDG_DATA_HOME", str(Path.home() / ".local/share"))) / "Steam"
    roots = [home]
    libraries = home / "steamapps/libraryfolders.vdf"
    if libraries.is_file():
        for path in re.findall(r'^\s*"path"\s+"((?:\\.|[^"\\])+)"', libraries.read_text(errors="replace"), re.M):
            roots.append(Path(path.replace(r"\\", "\\")))
    for root in roots:
        manifest = root / "steamapps" / ("appmanifest_" + app + ".acf")
        if not manifest.is_file():
            continue
        m = re.search(r'^\s*"installdir"\s+"([^"/\\]+)"', manifest.read_text(errors="replace"), re.M)
        if m and m[1] not in (".", ".."):
            game = root / "steamapps/common" / m[1]
            if game.is_dir():
                return game
    return None


def desktop_installed(desktop_id, env):
    roots = [env.get("XDG_DATA_HOME") or str(Path.home() / ".local/share")]
    roots.extend((env.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share").split(":"))
    for root in filter(None, roots):
        entries = Path(root) / "applications"
        if (entries / desktop_id).is_file():
            return True
        if "-" in desktop_id and entries.is_dir():
            for path in entries.rglob("*.desktop"):
                if "-".join(path.relative_to(entries).parts) == desktop_id:
                    return True
    return False


def inspect(profile, env, verify):
    notes = []
    manual = False
    if profile.app.startswith("desktop:") and not desktop_installed(profile.app[8:], env):
        manual = True
        notes.append("Application desktop entry missing. Install the application and refresh the Ubuntu application list.")
    if profile.app.startswith("steam:"):
        game = steam_game(profile.app[6:])
        if not game:
            manual = True
            notes.append("Steam: install this game in a Steam library first.")
        elif profile.recipe and (profile.gpu == "qualcomm" or (profile.gpu == "auto" and env.get("XDESK_VENDOR_VULKAN") == "1")):
            try:
                verify(profile.recipe, {"STEAM_COMPAT_INSTALL_PATH": str(game)})
                notes.append("Game DLL checksums: OK")
            except Exception as error:
                manual = True
                notes.append("Check the installed game/DXVK files: " + str(error))
    if profile.gpu == "qualcomm" and (env.get("XDESK_VENDOR_VULKAN") != "1" or not Path("/vendor/lib64/hw/vulkan.adreno.so").is_file()):
        manual = True
        notes.append("Qualcomm Vulkan is unavailable in this session. Check the Ubuntu GPU setting.")
    if profile.gpu == "turnip" and not (Path("/dev/kgsl-3d0").exists() and
            any(Path("/usr/share/vulkan/icd.d").glob("freedreno_icd*.json"))):
        manual = True
        notes.append("Turnip requires KGSL and an installed Freedreno ICD.")
    for appid in profile.dependencies.get("steam_apps", []):
        if not steam_game(str(appid)):
            manual = True
            notes.append(f"Steam runtime AppID {appid}: install from Steam Library → Tools, then recheck.")
        else:
            notes.append(f"Steam runtime AppID {appid}: installed")
    for tool in profile.dependencies.get("steam_tools", []):
        candidates = [Path(env.get("XDG_DATA_HOME", str(Path.home() / ".local/share"))) / "Steam", Path.home() / ".steam/root"]
        present = any((root / "compatibilitytools.d" / tool / "compatibilitytool.vdf").is_file() for root in candidates)
        if not present:
            manual = True
            notes.append(f"Steam compatibility tool {tool}: install under compatibilitytools.d, restart Steam and select it for the game.")
        else:
            notes.append(f"Steam compatibility tool {tool}: present; confirm the game's Steam compatibility selection.")
    manual_steps = profile.dependencies.get("manual", [])
    notes.extend("Manual check: " + step for step in manual_steps)
    missing = {}
    for pkg, minimum in sorted(profile.dependencies.get("ubuntu", {}).items()):
        v = installed(pkg)
        if not version_ok(v, minimum):
            missing[pkg] = minimum
        notes.append(f"{pkg}: {v or 'missing'} (required: {minimum})")
    changes = {}
    token = ""
    if missing:
        try:
            changes, download, disk = install_plan(missing)
            token = hashlib.sha256(json.dumps([profile.app, missing, changes], sort_keys=True).encode()).hexdigest()
            notes.append("APT: " + ", ".join(f"{p}={v}" for p, v in changes.items()))
            notes.append(f"Package downloads up to {download:,} bytes; unpacked packages up to {disk:,} bytes.")
        except (ValueError, OSError) as error:
            manual = True
            notes.append(str(error))
    state = "PLAN " + token if token else "MANUAL" if manual or manual_steps else "READY"
    return state, notes or ["No missing declared dependencies."], changes


def execute(args, profile, env, verify):
    if args != ["check"] and not (len(args) == 2 and args[0] == "install" and re.fullmatch("[0-9a-f]{64}", args[1])):
        raise ValueError("deps check | deps install PLAN_HASH")
    state, notes, changes = inspect(profile, env, verify)
    if args == ["check"]:
        print(state, *notes, sep="\n")
        return
    if state != "PLAN " + args[1]:
        raise ValueError("Package plan changed. Recheck before installing.")
    # Keep apt's privilege boundary and its default held-package/downgrade protections.
    pins = [p + "=" + v for p, v in sorted(changes.items()) if p in profile.dependencies.get("ubuntu", {})]
    argv = ["/usr/bin/sudo", "-n", "/usr/bin/env", "DEBIAN_FRONTEND=noninteractive", "LC_ALL=C",
            "/usr/bin/apt-get", *APT_OPTIONS, "-o", "DPkg::Lock::Timeout=8", "-o", "Dpkg::Options::=--force-confold", "-y", *INSTALL, *pins]
    result = subprocess.run(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, errors="replace")
    if result.returncode:
        raise ValueError(result.stdout.strip()[-2000:] or "APT installation failed; recheck the package state.")
    print("Installed. Recheck dependencies.")
