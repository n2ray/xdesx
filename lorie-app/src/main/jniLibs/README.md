`arm64-v8a/libburrow.so` is Burrow, the container runtime of xdesx's built-in Linux (GPL-3.0), built from
`n2ray/burrow` at the commit `burrow.lock` pins. It is a program, not a library: the `lib*.so` name puts it in the
app's native library directory, the one place an app may run a program from.

**It is not in this repository.** The release workflow builds it (job `burrow-runtime`,
`.github/workflows/release.yml`) and the release job cannot start without that artifact - it is downloaded into this
directory, checked against the lock's sha256, and packed into the APK; the debug workflow builds it the same way.
`burrow.lock` is the one place the pin is written: the commit, the sha256 that build must produce, and the toolchain
it is a statement about.

## Building it by hand

The bytes are reproducible, so this is the whole of it, in a native arm64 Ubuntu 24.04 with its own clang 18 and
lld 18 (`apt install clang-18 lld-18 lld make`; the `lld` package is what puts `ld.lld` where `-fuse-ld=lld` finds
it):

```
git clone https://github.com/n2ray/burrow && cd burrow && git checkout <commit from burrow.lock>
sh /path/to/xdesx/tools/xdesx/apply-burrow.sh "$PWD"
make CC=clang-18
sha256sum burrow                                   # must equal burrow.lock's sha256
install -D -m 755 burrow <this repository>/lorie-app/src/main/jniLibs/arm64-v8a/libburrow.so
```

An APK built without the file has no container runtime for the built-in Linux; the workflows are what guarantee one,
and a local `assembleStandaloneRelease` needs it put there first.

## The source it is built from

For 1.3.4-beta.1, the build script applies the beta.9 patch below and then
`tools/xdesx/burrow-hints.patch`. The latter reuses a successful lookup for
metadata and eligible read-only opens inside walked binds. A 4 KiB table of
parent path hashes directs likely symlink paths to the full lookup. It stores
no descriptors, targets or permissions. Writes and unsupported cases retain
the normal path walk. Both patch digests and the final binary digest are
pinned in `burrow.lock`.

For 1.1.0-beta.9, apply the pinned `tools/xdesx/burrow-beta9.patch` to the clean
checkout before building. Both APK workflows and the runtime suite check the
base revision and patch digest. The patch reuses path translations within a
lookup. On systems without openat2 the extra cached read experiment requires
`BURROW_TEST_CACHED_READ=1` in the guest program's environment. Keep it off in
normal sessions. On eligible plain reads the kernel enforces O_NOFOLLOW after
the leaf check, so F_GETFL can expose this additional flag. A cache miss or
a non-regular file takes the existing path walk.

The 1.0.3-beta.3 runtime reuses the FIFO check during open to remember ordinary files by
device and inode. Hard links, inherited descriptors and cache misses still use the backing
file when needed. The shared path generation invalidates cached counts across processes.
Starting a program also avoids a redundant truncate of that shared file and reduces copying
when passing the session configuration through exec.

The 1.0.3-beta.2 pin keeps the invoked name and the resolved guest executable distinct across
`execve`, `PR_GET_AUXV` and procfs. This lets Ubuntu 26.04 run the stock uutils applets before
and after a package upgrade. Emulated hard links now report consistent inode and link counts
through directory entries, paths and descriptors. File permission probes and process credentials
also follow the guest's IDs. Existing rootfs installations keep their coreutils selection.
The graphics and video bindings and the browser launch flags are unchanged.

## Earlier runtime changes

The 1.0.2-beta.2 pin builds on the runtime in beta.1. It reduces redundant directory lookups and
final symlink checks, revalidates rapidly replaced links, checks destinations before creating emulated
hard links and reads common ELF headers together. Shared memory scans stop once a request cannot fit.
The on-disk hard-link format and the scope of the Ubuntu session are unchanged. The lock records the
exact revision and the SHA-256 of a clean native ARM64 build.

`c8c6706` is `9c7f7fb` - the merge of `feat/upstream-port` into `n2ray/burrow` (PR #26), tree-identical to `f484cb7`
- plus the reopen of `/proc/self/fd/N` (below). On top of upstream RickyTr99/burrow: `afc0df8` plus `0b35981` /proc
mounts, `f9ed279` + `746e8ea` netlink routes and the host name, `3835435` recv past the filter, part of `e0ba63e`;
and, merged from `feat/dri-render-node` as `ddae571`:

- the phone's GPU node presented as a DRM render node the guest can discover - `/dev/dri/renderD128` opening
  `/dev/kgsl-3d0`, one identity (`226:128`) in `stat`, `fstat`, `statx` and the directory listing of the node and all
  its aliases, the host keeping the real one, over the small sysfs tree the app prepares (render node, DRM class link,
  PCI bus, device IDs, uevent) so that libdrm's own enumeration - and a browser's - finds it;
- `kcmp(KCMP_FILE)` answered from `F_DUPFD_QUERY` for the caller's own descriptors or from the host's `kcmp`, and as
  an error rather than a guess otherwise; parent components of a guest path resolved across bindings; a link in a
  binding kept whole only where links are faked; the tests on Python 3.14.

On top of what `2fea1d0` brought: symlink-free directories memoised under walked bindings; guest ptrace attach refused;
robust futexes recovered without ptrace, with a recovery log; paths with `..` tidied after a proven directory; the guest
gets every CPU its cgroup allows; `semop` keeps its sets mapped; hard links faked without asking the kernel on a device
that refused one; without `openat2` (Android) a path's first symlink and its resolution remembered, validated by one
`lstat`; paths through a Wine prefix's `dosdevices/c:` resolved from the longest symlink-free directory; guest paths of
costly traps sampled into the statistics file; `sendto` without a destination not trapped; a chain's second-to-last
`unlink` collapses it at once; with `--robust` only shared or fixed `mmap`s, `munmap` and `mremap` trapped, `madvise`
not, `mprotect` only for `PROT_EXEC`; untrapped syscalls decided from their number alone, so the kernel's seccomp
cache skips the filter; without `--robust` the `mmap` family is not trapped; a hard link of a symlink made as a
symlink, so a hard-link copy no longer breaks relative symlinks; cheaper emulated hard links and slow path walks; no
`sigaltstack` switch per trap when the guest has none; supervised robust futexes with pinned task identities and
verified Steam socket ownership; guest signals delivered at the trapped syscall, also around the calls that wait;
`openat2` without a resolve; written file mappings made executable; bwrap's sandboxes without kernel namespaces, with
kept paths (`-k`) a loopback for `--unshare-net` and descriptors kept across `pivot_root`; hard links of the bound home
kept in its own store; interface ioctls on Unix sockets.

That tree's own suite passes (burrow-lab's `check.sh`: 331 ok, 0 fail in each of android, linux and robust), and it
builds byte for byte: `e7f30514…` from `9c7f7fb` / `f484cb7` in the 24.04 arm64 environment above, which is the
binary the phone has been running and the hash `burrow.lock` held.

## The reopen of /proc/self/fd/N (c8c6706, reverted in e9c7e5e)

Android's SELinux lets an app readlink and `O_PATH` `/proc/self/fd/N`, and open it when it names a pipe or a regular
file, but refuses a memfd - EPERM for the very process that owns it. `c8c6706` answered that refusal with a `dup()` of
N, for Firefox's memfd test (`HaveMemfd`/`DupReadOnly`). `e9c7e5e` reverted it: a dup keeps the target's access mode,
and Chromium reopens the writable memfd it is creating read-only and checks `O_RDONLY` - with the dup it held
`O_RDWR` and died at start-up. The pinned Burrow (`burrow.lock`) contains the revert, so the kernel's refusal stands:
Chrome copes with it (POSIX shm in /dev/shm), and Firefox's parent and content processes agree only with
`MOZ_SHM_NO_SEALS=1`, which is therefore part of the session (`xdesk-session`) and of `/etc/environment`
(`xdesk-core`'s postinst).
