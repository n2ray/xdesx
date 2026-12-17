"""Bundle the arm64 Bionic desktop from pinned Termux debs and resolve its ELF closure."""
from xfwm import theme
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
CACHE = Path(os.environ.get("XDESX_PACKAGE_CACHE", "/tmp/xdesx-pkgs"))
LOCK = HERE / "packages.lock.json"
# Only --lock reads the upstream repositories: it locks the builds it fetches there.
UPSTREAM = "https://packages-cf.termux.dev/apt/termux-"
PREFIX = b"/data/data/com.termux/files/usr"
# Every native desktop child starts in its private prefix, including GIO desktop entries.
RELOCATED = b"/proc/self/cwd".ljust(len(PREFIX), b"/")
SDK = Path(os.environ["ANDROID_NDK_HOME"]) / "toolchains/llvm/prebuilt"
BIN = next(SDK.glob("*/bin"))
CACHE.mkdir(parents=True, exist_ok=True)
update = "--lock" in sys.argv
if update and sys.argv[-1] == "--lock": sys.exit("--lock needs the base URL of the release that will hold the debs")
# Every deb comes from the project's own archive of the pinned builds, never from a Termux mirror: Termux keeps only
# the newest build of a package and its mirrors follow within hours, so a pinned version vanishes from all of them
# (glib 2.90.1 did). The archive is one base URL for every file; XDESX_PACKAGE_CACHE is only a cache in front of it.
if update:
    # The base URL of the release that will hold the builds locked in this run: its name is
    # runtime-debs-<date>-<sha256 of the sorted "name sha256" lines, first 8 hex>, which stage-runtime-debs.py prints.
    BASE, packages = sys.argv[sys.argv.index("--lock")+1], {}
else:
    lock = json.loads(LOCK.read_text())
    BASE, packages = lock["release"], lock["packages"]
owners = {}
if update:
    for repo, suite in [("main","stable"),("x11","x11")]:
        for local, remote in [("gz","main/binary-aarch64/Packages.gz"),("contents.gz","Contents-aarch64.gz")]:
            path = CACHE / (repo+"."+local)
            if not path.exists():
                subprocess.run(["curl","--retry","5","--retry-all-errors","--retry-delay","3","-fLsS",UPSTREAM+repo+"/dists/"+suite+"/"+remote,"-o",path],check=True)
        for par in gzip.open(CACHE/(repo+".gz"),"rt").read().split("\n\n"):
            fields = dict(line.split(": ",1) for line in par.splitlines() if ": " in line and not line.startswith(" "))
            if "Package" in fields:
                packages[fields["Package"]]=[UPSTREAM+repo+"/"+fields["Filename"],fields["SHA256"]]
        for line in gzip.open(CACHE/(repo+".contents.gz"),"rt"):
            path, _, owner = line.strip().rpartition(" ")
            if path.startswith(PREFIX.decode()[1:]+"/lib/"):
                owners[path.split("/usr/",1)[1]]=owner.split(",")[0]
work=Path(tempfile.mkdtemp(prefix="xdesx-runtime-"))
prefix=work/"data/data/com.termux/files/usr"
assets=ROOT/"lorie-app/src/main/assets/xdesx"
native=ROOT/"lorie-app/src/main/jniLibs/arm64-v8a"
selected=set()
def install(name):
    if name in selected: return
    leaf,checksum=packages[name]
    # --lock collects upstream URLs; a lock in the tree holds just the file name, resolved against the archive.
    url=leaf if leaf.startswith("http") else BASE+"/"+leaf
    deb=CACHE/url.rsplit("/",1)[1]
    if not deb.exists():
        part=deb.with_suffix(".part")
        subprocess.run(["curl","--retry","5","--retry-all-errors","--retry-delay","3","-fLsS",url,"-o",part],check=True)
        part.rename(deb)
    if hashlib.sha256(deb.read_bytes()).hexdigest()!=checksum: raise ValueError(name+" checksum "+url)
    archive=next(n for n in subprocess.check_output(["ar","t",deb],text=True).splitlines() if n.startswith("data.tar"))
    with tempfile.NamedTemporaryFile(suffix=archive.rstrip("/")) as f:
        subprocess.run([BIN/"llvm-ar","p",deb,archive.rstrip("/")],stdout=f,check=True); f.seek(0)
        subprocess.run(["tar","-xf",f.name,"-C",work],check=True)
    selected.add(name)

for n in (["xfwm4","xfconf","dbus","glib","libx11","libxcb","xorgproto","xkeyboard-config","gsettings-desktop-schemas","gtk3","libxau","libxdmcp"] if update else packages):
    install(n)
programs=["bin/xfwm4","bin/dbus-daemon","lib/xfce4/xfconf/xfconfd",
          "libexec/gio-launch-desktop"]
system=set("libandroid.so libc.so libdl.so liblog.so libm.so libz.so libEGL.so libGLESv1_CM.so libGLESv2.so libGLESv3.so libjnigraphics.so libOpenSLES.so libvulkan.so libmediandk.so libnativewindow.so libaaudio.so".split())
roots=programs+["lib/libgtk-3.so","lib/libatk-1.0.so","lib/libXcursor.so","lib/libXi.so","lib/libXfixes.so","lib/libX11-xcb.so","lib/libxkbcommon.so","lib/libxcb-dri3.so","lib/libwnck-3.so","lib/libxfconf-0.so"]
def needs(path):
    return ["lib/"+n for n in re.findall(r'Shared library: \[(.*?)\]',subprocess.check_output([BIN/"llvm-readelf","-d",path],text=True)) if n not in system]
# --lock seeds the pinned programs only, and compiling them needs the headers of everything they link against, so
# the closure is installed before the build: each file that is not on disk yet comes from its Contents owner.
if update:
    seen,stack=set(),list(roots)
    while stack:
        item=stack.pop()
        if item in seen: continue
        seen.add(item)
        if not (prefix/item).exists(): install(owners[item])
        stack.extend(needs(prefix/item))
subprocess.run([sys.executable,HERE/"xfwm/build.py",prefix,BIN/"aarch64-linux-android30-clang",CACHE,work],check=True)
pending=list(roots)
links={}
blobs={}
while pending:
    item=pending.pop()
    if item in links: continue
    src=prefix/item
    data=src.read_bytes()
    digest=hashlib.sha256(data).digest()
    if digest in blobs:
        links[item]=blobs[digest]
        continue
    out="libxd_"+str(len(blobs))+".so"
    blobs[digest]=out
    links[item]=out
    (native/out).write_bytes(data.replace(PREFIX,RELOCATED))
    pending.extend(needs(src))
client=native/"libxdclient.so"
subprocess.run([BIN/"aarch64-linux-android30-clang","-O2","-I"+str(prefix/"include"),assets/"client.c","-L"+str(prefix/"lib"),"-Wl,--allow-shlib-undefined","-lX11","-lX11-xcb","-lXrender","-lxcb","-lxcb-dri3","-lXcursor","-lXi","-lxkbcommon","-o",client],check=True)
links["bin/xdesx-window"]=client.name
# Compile the window manager and panel against the same pinned Bionic ABI as its host.
includes = ["include", "include/gtk-3.0", "include/glib-2.0", "lib/glib-2.0/include",
            "include/cairo", "include/pango-1.0", "include/harfbuzz", "include/gdk-pixbuf-2.0",
            "include/atk-1.0", "include/xfce4",
            "include/xfce4/xfconf-0", "include/libwnck-3.0", "include/freetype2"]
wm=native/"libxdwm.so"
subprocess.run([BIN/"aarch64-linux-android30-clang","-O2","-std=c11",
    *["-I"+str(prefix/i) for i in includes],
    HERE/"wm/main.c",HERE/"wm/layers.c",HERE/"wm/probe-ahb.c",HERE/"wm/live-output.c","-L"+str(prefix/"lib"),"-Wl,--allow-shlib-undefined",
    "-lXcomposite","-lXdamage","-lXcursor","-lXfixes","-lXrender","-lXext","-lX11","-lX11-xcb",
    "-lxcb","-lxcb-dri3","-landroid","-lpangocairo-1.0","-lpango-1.0","-lcairo",
    "-lgobject-2.0","-lglib-2.0","-o",wm],check=True)
links["bin/xdesx-wm"]=wm.name
# Compile a GTK 3 module for the arm64 Ubuntu guest. Resolve its public GTK/X11
# symbols in the loading GTK process; do not link Bionic or any Android libraries.
anchor = work/"im-vte-anchor.so"
subprocess.run([BIN/"aarch64-linux-android30-clang","-O2","-fPIC","-fno-stack-protector",
    *["-I"+str(prefix/i) for i in includes],"-c",HERE/"vte-anchor.c","-o",work/"anchor.o"],check=True)
subprocess.run([BIN/"ld.lld","-shared","-z","noexecstack","-o",anchor,work/"anchor.o"],check=True)
panel=native/"libxdpanel.so"
subprocess.run([BIN/"aarch64-linux-android30-clang","-O2","-fPIE","-pie",
    *["-I"+str(prefix/i) for i in includes],"-I"+str(HERE/"xfwm"),assets/"panel.c","-L"+str(prefix/"lib"),
    "-Wl,--allow-shlib-undefined","-latk-1.0","-lpango-1.0","-lxfconf-0","-lwnck-3","-lgtk-3",
    "-lgdk-3","-lgdk_pixbuf-2.0","-lgio-2.0","-lgobject-2.0","-lglib-2.0","-lX11","-lcairo","-lXcursor","-lXi","-lXfixes","-lm","-o",panel],check=True)
links["bin/xdesx-panel"]=panel.name
# Changes to the dependency graph can leave old numbered runtime libraries
# behind in an incremental Android build. Only remove our own obsolete outputs.
for stale in native.glob("libxd_*.so"):
    if re.fullmatch(r"libxd_[0-9]+\.so",stale.name) and stale.name not in links.values():
        stale.unlink()
schemas=prefix/"share/glib-2.0/schemas"
subprocess.run(["glib-compile-schemas",schemas],check=True)
with zipfile.ZipFile(assets/"runtime.zip","w",zipfile.ZIP_DEFLATED) as z:
    for pattern in ["share/X11/xkb/**/*","share/xkeyboard-config*/**/*","share/xfwm4/defaults","share/themes/Default/xfwm4/*",
                    "share/glib-2.0/schemas/gschemas.compiled",
                    "etc/xdg/xfce4/xfconf/xfce-perchannel-xml/xfwm4.xml","etc/xdg/xfce4/xfconf/xfce-perchannel-xml/xfce4-keyboard-shortcuts.xml","share/licenses/**/*","share/doc/*/copyright"]:
        for p in prefix.glob(pattern):
            if p.is_file(): z.writestr(str(p.relative_to(prefix)),p.read_bytes().replace(PREFIX,RELOCATED))
    xorg = sorted(p.name for p in (ROOT/"lorie/src/main/cpp").iterdir() if (p/".git").exists())
    credits = [
        "XDesk · xdesx · Termux:X11 · Termux Packages · X.Org / glamor · Xfce",
        "termux_on_dex — PietroCav501 · libinput · scrcpy — Genymobile",
        "Android Open Source Project · AndroidX / Jetpack · Kotlin · AndroidSVG · Shizuku · libadb-android · LSPosed HiddenApiBypass",
        # The Mac screen-sharing session runs on Rootshell's MIT control records and sends its pointer and key
        # messages in Rootshell's two formats: name the parts, not just the project, and say where the text is.
        "Rootshell VNC — Rootshell LLC / Kit Knox (MIT): the encrypted control records of the Mac session, and its\n"
        "pointer and key messages. That licence's text is share/licenses/rootshell-vnc-MIT.txt, next to every other\n"
        "bundled third-party licence text",
        "Sill — Noah Saffer · Sall — n2ray",
        "Burrow · Ubuntu / Debian · Mesa (Freedreno, Turnip, Zink) · lfdevs · termux-va · PulseAudio · OpenSSH · XTerm · Mousepad",
        "Fonts: the phone's own (Noto Sans CJK, the vendor's UI font)",
        "Android / JVM\n" + os.environ.get("XDESX_ANDROID_LIBRARIES","AndroidX · Kotlin · kotlinx.coroutines"),
        "X.Org / X11\n" + " · ".join(xorg),
        "Termux / Bionic\n" + " · ".join(sorted(selected)),
    ]
    z.writestr("share/xdesx/credits.txt", "\n\n".join(credits)+"\n")
    z.write(ROOT/"LICENSES/rootshell-vnc-MIT.txt","share/licenses/rootshell-vnc-MIT.txt")
    z.write(anchor,"guest/im-vte-anchor.so")
    theme.write(z)
    z.write(ROOT/"tools/xdesx/art/settings.png","share/xdesx/settings.png")
    z.write(HERE/"art/settings-white.png","share/xdesx/settings-white.png")
    z.write(HERE/"art/power.png","share/xdesx/power.png")
    z.write(HERE/"art/fonts/LICENSE.txt","share/licenses/source-han-sans/LICENSE.txt")
    z.writestr("links.json",json.dumps(links))
if update:
    LOCK.write_text(json.dumps({"release":BASE, "packages":{n:[packages[n][0].rsplit("/",1)[1],packages[n][1]]
                                                          for n in sorted(selected)}},indent=2)+"\n")
shutil.rmtree(work)
print(len(links),"ELF files from",len(selected),"packages")
