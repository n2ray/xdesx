# The system Mesa of the built-in Ubuntu — one driver, pinned, and what that costs

The built-in Ubuntu has exactly one GPU stack. This page says which, where it is recorded, why Ubuntu's own Mesa
packages are pinned (so `apt upgrade` cannot take the driver away, and cannot deliver Mesa security fixes either), and
what the plan for that trade-off is (survey 9.6: "exactly one Mesa, recorded in one place, with the pinned Ubuntu Mesa
documented as a security trade-off and a plan").

## What is installed

XDesk's build of lfdevs' Mesa tree — Turnip and Freedreno on KGSL, Zink on top — unpacked **over** Ubuntu's Mesa files
in `/usr/lib/aarch64-linux-gnu` (`libgallium-27.0.0-devel.so`, `libvulkan_freedreno.so`, `dri/kgsl_dri.so`, …).
Ubuntu's own Mesa cannot drive an Adreno inside the container (no KGSL; tested 2026-11-23), so there is nothing to
choose between: one stack, XDesk's.

- **Which version**: `MESA_ID`, `MESA_URL` and `MESA_SHA` in
  `linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu`. That file is the one place a driver version is written down.
- **What is installed right now**: `/var/lib/xdesk/gpu` — first line `mesa <MESA_ID>`, then the size and mtime of the
  three driver files. `xdesk-gpu` unpacks only when that differs from what it wants, so a start costs three `stat`s.
  The app reads the same file (`SystemHealth`, published as `gpu=` in its status line) and
  `linux/check/install-check.sh` asserts it names a driver.
- **Who keeps it true**: `xdesk-core`'s dpkg triggers on `/usr/lib/aarch64-linux-gnu/dri`,
  `libvulkan_freedreno.so` and `libGLX_mesa.so.0`. Any package that puts its own driver files back re-runs `xdesk-gpu`,
  which unpacks XDesk's again. `xdesk-update` runs it at every start as well.
- **No second gallium**: the tarball's `dri/termuxva_drv_video.so` and `dri/kgsl_drv_video.so` are deliberately not
  unpacked. Those names are xdesk-core's own VA-API facade; the VA driver itself is the APK's GPU bundle
  (`video/backend/termuxva_drv_video.so`), unpacked by `xdesx-gpu-env` at each start. Two galliums in one process is
  what the facade exists to prevent.

## The trade-off, stated

Ubuntu's six Mesa packages (`libgl1-mesa-dri`, `libglx-mesa0`, `libegl-mesa0`, `libgbm1`, `mesa-vulkan-drivers`,
`mesa-libgallium`) are pinned at `Pin-Priority: 1001` to the version installed, in `/etc/apt/preferences.d/xdesk-mesa`.
A pin, not `apt-mark hold`, because `xdesk-gpu` runs under dpkg and would deadlock against apt-mark's lock.

So:

- `apt upgrade` will not install a Mesa security update. The drivers on the phone are XDesk's build; Ubuntu's packages
  only provide the file paths and the metadata.
- A user who removes the pin and upgrades Mesa gets Ubuntu's files over XDesk's until the next trigger runs
  `xdesk-gpu` again (which is why the triggers exist). The window is one package operation.

That is a real cost and it is the price of a driver that works on an Adreno. It is written down here rather than in a
comment nobody reads at upgrade time.

## The plan

1. **Every Mesa change is a new `MESA_ID`, published from this tree.** `linux/hwvideo/build-system-gl.sh` builds the
   tarball in CI (`.github/workflows/linux-apt.yml`, `system-mesa` job) with lfdevs' source commit and this tree's zink
   patches; `check-mesa-filelist.sh` fails the job if the file list is not lfdevs'. That job's artifact is what
   `MESA_URL`/`MESA_SHA` name (`linux/hwvideo/README.md`, "The system Mesa").
2. **A Mesa security fix means a rebuild, not an unpin.** Take the patched commit on lfdevs' branch, rebuild, publish as
   `xdesk-mesa-<date>-<commit>-xdesk<N>`, and update `MESA_ID`/`MESA_URL`/`MESA_SHA` in `xdesk-gpu` together with
   `xdesk-core`'s version and the app's `NEED` (the file list and `Depends` are derived from the tarball, so a new
   libLLVM or libwayland version is caught by `check-mesa-depends.sh` before it reaches a phone).
3. **The app never reinstalls Mesa on its own.** `xdesk-update` runs `xdesk-gpu`, which acts only when `MESA_ID`
   changed or a package restored its files; a no-op run prints nothing. The app's rule is the same as for
   xdesk-core: `NEED` in the app, the version in the package, and the driver in `xdesk-gpu` — three numbers that
   `linux/check/check-need.sh` and `linux/check/install-check.sh` compare on a phone.
4. **Watch the source, not the phone.** The Ubuntu Mesa packages stay pinned until Ubuntu's Mesa either gains the KGSL
   support the container needs (then the pin comes off and the trigger-based unpacking goes with it) or the pinned
   versions stop being updated in resolute. Either is a decision for a release, not a background `apt upgrade`.

## Checking it

```sh
# on a phone, over adb: the driver, the pin, the package database
linux/check/install-check.sh

# the tarball's files are lfdevs' and nothing else's (CI, in a container)
linux/hwvideo/check-mesa-filelist.sh <tarball> linux/hwvideo/mesa-filelist.txt
linux/hwvideo/check-mesa-depends.sh <packages.txt> linux/packages/xdesk-core/DEBIAN/control

# in the desktop itself
ls /var/lib/xdesk/gpu && head -1 /var/lib/xdesk/gpu && dpkg -l libgl1-mesa-dri mesa-vulkan-drivers
```
