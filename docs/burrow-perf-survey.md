# Round 61 — what Burrow costs on real workloads, and what each optimisation would buy

Survey only: nothing in the Burrow or xdesx trees was changed. Phone work ran in
`~/cbt/r61/`, native probes in `/data/local/tmp/r61` (removed at the end), lab work in
the Lima VM `burrow` plus a lab-only Burrow built from
`/Volumes/T2/Projects/burrow-wt-integ` at `2445ab2` (the tree of beta.37, which
`dumpsys package` confirms: 0.3.8-beta.37, installed 2026-12-10 12:49).

Phone: Xiaomi 25010PN30G, SM8750 (Snapdragon 8 Elite), 8 cores, 15.5 GB, Android 16,
kernel 6.6.118-android15; guest Ubuntu 26.04. Lab: Ubuntu 24.04 VM, 6 vCPU, Apple
silicon, Chrome 159 (phone has 158).

## 0. How the numbers were made (and where they are weak)

Three arms, one static freestanding microbenchmark (`syscost.c`, raw syscalls, no libc,
CNTVCT timing; 34 operations, 20k calls each, fewer for the expensive ones, min of
5 runs), and Burrow's own per-syscall counters (`-s`, lab build) for the mixes:

1. **Phone, native** — `adb shell /data/local/tmp/r61/syscost`, i.e. the same ELF as the
   shell user, no Burrow. Fixtures under `/data/local/tmp/r61/fx`.
2. **Phone, under Burrow** — the same ELF in the guest, so every syscall goes through the
   APK's `libburrow.so` (beta.37). Two fixture locations, because they differ a lot:
   the guest rootfs (`/tmp`) and the bound home `-B /home/xdesx` (`~/cbt`), which is where
   the desktop's own files are.
3. **Lima VM** — native and under the lab Burrow, same microbenchmark, same workloads.

Marginal cost is reported with each arm's own *floor* removed: an untrapped `getpid`
costs 133 ns natively and 104 ns in the guest (the app's uid/domain is slightly cheaper
than the shell's), so every figure below is
`(burrow_op − burrow_getpid) − (native_op − native_getpid)`.

Workloads ran identically in the guest (phone) and in the VM, in both VM arms, from the
same inputs: zlib 1.3.1 + lua 5.4.7 + sqlite 3.46 amalgamation built with
`make -j8`/`cc -O2`; `apt-get install` + `remove` of bc, sl, cowsay, tree; `git status`,
`git status --porcelain`, `git log -1000` in a 11 933-file shallow mesa clone (1200
commits); `tar xf` of linux-6.12.4.tar.xz (148 MB → 1.3 GB, ~80k files); Chrome
`--headless=new --dump-dom` cold start; python3 startup ×100; `ls -lR /usr` ×3.

Weaknesses, stated up front:

- The VM's per-workload *wall* times are too noisy (±1-2 s on a 16 s build) to resolve
  Burrow effects below ~10%; they are used only for the `ls` cross-check, which does
  resolve. Everything else rests on per-syscall deltas × counts.
- The phone's mixes are the VM's mixes (there is no strace in the guest: ptrace is
  refused). Counts are per-run (the runner passes `-s` twice; the analysis halves them),
  and for `ls -lR /usr` they are scaled to the phone's smaller `/usr` (31 933 entries vs
  104 368).
- The lab runs had `openat2` available and hard links working; on the phone `openat2` is
  refused and hard links fail, so Burrow resolves `RESOLVE_NO_SYMLINKS` with its own walk
  and emulates every link. The phone columns, not the VM ones, are the truth.

## A. Cost of one syscall on the phone (ns)

`native` = adb shell, `rootfs`/`home` = in the guest under Burrow, `Δ` = marginal
(what Burrow adds per call). 20k calls, min of 5 runs.

| operation | native | rootfs | home | Δ rootfs | Δ home |
|---|---:|---:|---:|---:|---:|
| getpid (untrapped, floor) | 133 | 104 | 104 | 0 | 0 |
| geteuid (trapped, trivial) | 109 | 1115 | 1116 | **1035** | 1035 |
| getuid (trapped, trivial) | 81 | 772 | 767 | 720 | 715 |
| uname (trapped, small) | 176 | 929 | 912 | 782 | 765 |
| openat, 1 component | 1131 | 4094 | 4982 | 2991 | 3880 |
| openat, 6 components, cached | 1267 | 4531 | 5898 | 3292 | 4660 |
| openat, 7 components | 1488 | 4780 | 6546 | 3321 | 5087 |
| openat through a symlink | 1436 | 11695 | 9560 | **10287** | 8152 |
| newfstatat abs | 568 | 3013 | 3376 | 2473 | 2836 |
| newfstatat abs, NOFOLLOW | 406 | 3335 | 3600 | 2958 | 3223 |
| newfstatat relative to a dirfd | 296 | 4519 | 5022 | **4253** | 4756 |
| statx abs | 537 | 2973 | 3453 | 2465 | 2945 |
| fstat(dirfd) | 102 | 922 | 920 | 849 | 846 |
| faccessat2 abs | 546 | 2686 | 2962 | 2169 | 2444 |
| readlinkat | 63 | 770 | 784 | 736 | 750 |
| chdir | 251 | 2530 | 2801 | 2308 | 2578 |
| getdents64, 3 entries | 1265 | 7482 | 7935 | **6245** | 6698 |
| getdents64, 200 entries | 29789 | 35517 | 37181 | 5757 | 7420 |
| getxattr (no such xattr) | 255 | 2936 | 3184 | 2710 | 2958 |
| listxattr | 241 | 3234 | 3410 | 3022 | 3198 |
| utimensat | 255 | 2905 | 3122 | 2679 | 2896 |
| unlinkat | 1072 | 18790 | 21282 | **17746** | 20238 |
| create+unlink | 949 | 18431 | 21021 | 17511 | 20100 |
| mkdir+rmdir | 460 | 15354 | 15855 | 14923 | 15424 |
| linkat+unlink | 561 | 67899 | 69947 | **67367** | 69415 |
| renameat ×2 | 589 | 10905 | 11515 | 10344 | 10955 |
| rt_sigprocmask | 64 | 764 | 797 | 729 | 761 |
| read 64K | 3401 | 5604 | 6016 | 2232* | 2643* |
| write 128 B to /dev/null | 84 | 88 | 97 | 33 | 42 |
| futex wake | 128 | 137 | 154 | 38 | 54 |
| mmap 64K+munmap | 1287 | 1409 | 1361 | 151 | 102 |
| fork+exec+wait (static 1 KB noop) | 118969 | 1001584 | 1104328 | **882644** | 985388 |

\* `read` is not trapped; the 2 µs is placement/CPU noise, not Burrow.

Readings:

- **The trap floor is ~0.7-1.0 µs** (id calls, uname: handler 0.33 µs + kernel SIGSYS
  delivery ~0.55 µs, split measured in the lab, §F).
- **A path call costs 2.2-3.3 µs of Burrow on top** in the rootfs, and 2.4-5.1 µs in the
  bound home: the home binding is walked as guest paths and costs 30-40 % more per call.
- **A symlink on the way costs 10 µs** — 3× a plain open. Most of `/usr/bin`, `/lib`, and
  nearly everything in a home directory is symlinks.
- **fds are expensive to talk about**: `getdents64` costs ~6 µs *per call* regardless of
  the entry count, and `newfstatat(fd, "name")` costs 4.3 µs, because Burrow has to find
  the fd's host path first. `fstat` alone is cheap (0.85 µs).
- **Metadata writers are 15-20 µs**: `unlinkat` 17.7 µs, `mkdir`+`rmdir` 14.9 µs,
  `renameat` 10.3 µs, `utimensat` 2.7 µs, xattrs 2.7-3.0 µs. `unlinkat` is the outlier
  because Android refuses hard links, so every unlink consults Burrow's link→symlink
  store (`l2s_unlinked`).
- **`linkat` costs 67 µs** on the phone (561 ns natively): hard links are emulated as
  symlink chains.
- **Each process start costs ~0.9 ms** on the phone. `fork+wait` is nearly native
  (123 µs vs 93 µs: measured separately with `forknoop`, 300 × clone+wait4), so the
  0.9 ms is the emulated `execve`: Burrow re-executes itself for every guest exec. In the
  lab the same path costs 32 µs, so it is Android-specific (the loader is executed from
  the app's library directory) — unverified beyond that, flagged in §H.

## B. Per workload: mix, handler time, wall time, overhead

`traps` = syscalls Burrow trapped, per run. `handler ns` = mean handler time per trap
(lab Burrow's own counter, includes the real syscalls it makes). `overhead` = Σ count ×
Δ(phone), i.e. what the workload would lose on the phone if every trap cost what the
microbenchmark says. `phone wall` = measured in the guest, warm (second run).

| workload | where | traps | handler ns/trap | phone wall | overhead | share |
|---|---:|---:|---:|---:|---:|---:|
| build (zlib+lua+sqlite) | home | 130 114 | 10 877 | 17 376 | ~420 | 2 % |
| git status/log (mesa) | home | 59 730 | 3 977 | 204 | ~210 | n/a¹ |
| tar xf linux-6.12.4 | home | 417 325 | 9 855 | 7 009 | ~2 890 | 41 % |
| chrome cold dump-dom | rootfs | 19 636 | 84 352 | 645 | ~35 | 5 % |
| python3 ×100 | rootfs | 31 438 | 3 595 | 1 590 | ~65 | 4 % |
| ls -lR /usr ×3 | rootfs | 334 891² | 1 749 | 1 512 | ~930 | 61 % |
| apt install+remove 4 pkgs | rootfs | 70 006 | 8 626 | 3 435 | ~230 | 7 % |

¹ the phone's git ran with a warm index (204 ms) while the VM's counts come from a cold
run (1.3-1.6 s); the model's 210 ms is an upper bound, not a share.
² scaled to the phone's `/usr` (31 933 entries; the VM's has 104 368).

The same workloads in the VM, native vs under the lab Burrow, 3 alternating rounds, min
(the only place where both arms are on one machine; the VM is too noisy for the small
ones):

| workload | VM native | VM burrow | difference |
|---|---:|---:|---:|
| build | 16 672 | 16 674 | ±0 |
| git | 1 317 | 1 404 | +7 % |
| tar xf | 15 769 | 15 835 | ±0 |
| chrome | 363 | 382 | +5 % |
| python ×100 | 780 | 860 | +10 % |
| ls -lR /usr ×3 | 904 | 3 555 | +293 % |

`ls` is the one workload run on both arms on one machine that is dominated by Burrow's
work, and it is also the one that confirms the model: +2 651 ms measured against
+2 238 ms predicted from the VM's own per-syscall deltas (−16 %).

Which syscalls the mix is made of (counts per run; the share of all traps):

| workload | mix |
|---|---|
| build | readlinkat 74 612 (57 %), openat 23 000 (18 %), fstat 11 988 (9 %), newfstatat 6 936 (5 %), rt_sigaction 6 276 (5 %), faccessat 2 027 (2 %) |
| git | newfstatat 38 640 (65 %), openat 15 445 (26 %), getdents64 3 122 (5 %), fstat 1 831 (3 %) |
| tar | openat 92 840 (22 %), unlinkat 92 478 (22 %), utimensat 92 437 (22 %), fchown 86 618 (21 %), openat2 11 588 (3 %), getdents64 11 516 (3 %) |
| chrome | sendto 5 275 (27 %), openat 3 374 (17 %), fstat 2 932 (15 %), newfstatat 2 294 (12 %), rt_sigprocmask 1 034 (5 %), rt_sigaction 996 (5 %) |
| python | newfstatat 11 440 (36 %), rt_sigaction 6 665 (21 %), fstat 5 986 (19 %), openat 4 431 (14 %), getdents64 1 600 (5 %) |
| ls | statx 344 130 (31 %), lgetxattr 313 467 (29 %), listxattr 274 857 (25 %), getdents64 61 392 (6 %), readlinkat 38 610 (4 %), openat 30 923 (3 %) |
| apt | newfstatat 23 536 (34 %), openat 20 866 (30 %), fstat 11 163 (16 %), rt_sigaction 5 415 (8 %), readlinkat 2 763 (4 %) |

(These are the VM's counts, so `ls` here is its own 1.09 M-trap `/usr`; the phone's scaled
334 k are in the table above. `openat2` appears in `tar` because the lab has it; on the
phone those opens arrive as `openat` with Burrow's own walk.)

What each mix costs on the phone (the same counts × the phone's Δ):

| workload | |
|---|---|
| build | execve 201, openat 107, readlinkat 56, newfstatat 20, unlinkat 11, fstat 10 |
| git | newfstatat 110, openat 72, getdents64 23 |
| tar | unlinkat 1 872, openat 433, utimensat 268, fchown 90, getdents64 85, openat2 54, mkdirat 44 |
| chrome | openat 11, newfstatat 6, sendto 6, getdents64 3, fstat 3 |
| python | newfstatat 28, openat 15, getdents64 9, rt_sigaction 5, fstat 5 |
| ls | lgetxattr 260, statx 260, listxattr 254, getdents64 108, openat 31 |
| apt | openat 69, newfstatat 58, execve 57, unlinkat 16, fstat 10 |

By group:

| workload | groups (ms) |
|---|---|
| build | path 203, exec 201, fd 11, signals 6 |
| git | path 205, fd 1.5 |
| tar | path 2 773, fd 101, exec 6 |
| chrome | path 24, other 6, fd 2.5, signals 1.6, socket 0.8 |
| python | path 53, signals 6, fd 5 |
| ls | xattr 514, path 408, fd 8 |
| apt | path 153, exec 57, fd 10, signals 5 |

**The shape matters more than the total.** Two workloads are path-metadata bound
(`ls`: xattr+stat per entry; `git`: stat per tracked file), one is process-start bound
(`build`: 204 execs, `apt`: 65), one is *write*-metadata bound (`tar`: 92k unlinks,
92k utimensats, 87k chowns), and two barely touch Burrow (`chrome`, `python`): their
syscalls are I/O, futex and mmap, which Burrow does not trap. Burrow's cost on a browser
cold start is ~35 ms of 645 ms; on a python start ~0.6 ms of 16 ms.

## C. Where the handler's own time goes (measured, not modelled)

Burrow counts three internal steps separately: a **probe** (a `stat` of a path component
to validate its directory cache), a **walk** (its own symlink-aware resolution), and a
**direct open** (the `openat2` fast path). Per run, in the lab:

| workload | traps | probes | slow walks | direct opens | handler ms | probe+walk | share of handler |
|---|---:|---:|---:|---:|---:|---:|---:|
| build | 130 114 | 82 472 | 5 304 | 22 697 | 1 531 | 177 | 12 % |
| git | 59 730 | 38 769 | 70 | 15 432 | 551 | 98 | 18 % |
| tar | 417 325 | 152 295 | 132 | 104 361 | 4 411 | 315 | 7 % |
| chrome | 19 636 | 3 210 | 2 451 | 2 493 | 1 680 | 21 | 1 % |
| python | 31 438 | 11 763 | 1 134 | 4 428 | 138 | 42 | 30 % |
| ls | 334 891 | 940 503 | 69 | 30 917 | 2 354 | 898 | 38 % |
| apt | 70 006 | 21 302 | 14 334 | 18 653 | 639 | 54 | 8 % |

A probe costs 0.95 µs (measured: 897 ms / 940 503 probes for `ls`). `ls` takes 0.86
probes per trap (0.3-0.65 for the others): every `ls -l` entry is a stat, two xattr calls
and a getdents batch, and each of those re-validates directory components. That is the
single largest avoidable block of work in the whole survey.

`tar` is interesting: 4.4 s of handler time per run in the VM, yet the VM's wall time is
the *same* as native (16.0 s vs 15.8 s, 3 alternating rounds). `xz -d` runs as a second
process and the extraction is I/O bound, so Burrow's work hides under the decompressor.
Its handler time is real; its *wall-clock* cost is not, until it exceeds the overlap.

## D. What each of the three optimisations would buy

Estimates in ms of phone time per run. "1 allow" = traps that could be dropped by a
seccomp rule; "2 cache" = the probe+walk share above applied to the phone overhead;
"3 no signal" = 0.55 µs (lab-measured kernel part of a trap) × traps.

| workload | overhead | 1 allow-rules (ceiling) | 2 path cache | 3 no signal |
|---|---:|---:|---:|---:|
| build | 420 | ~6 (1 %) | ~50 (12 %) | 72 (17 %) |
| git | 210 | ~0 | ~38 (18 %) | 33 (16 %) |
| tar | 2 890 | ~96 (3 %) | ~200 (7 %) | 230 (8 %) |
| chrome | 35 | ~2 | ~0 | 11 (31 %) |
| python | 65 | ~6 | ~19 (30 %) | 17 (26 %) |
| ls | 930 | ~0 | ~350 (38 %) | 184 (20 %) |
| apt | 230 | ~6 | ~18 | 38 (17 %) |

### (1) Fewer traps via seccomp allow-rules — the weakest lever: ~0-3 %

The filter already allow-lists everything a scalar argument can prove: `ioctl` by
request number and V4L2 type, `ppoll/pselect6/epoll_pwait*` only with a mask,
`clone` only with namespace flags, `mmap` only shared/fixed (`--robust`), `recvfrom` only
with an address, `mprotect` only `PROT_EXEC`, `openat2`/`mount`-family by nr. seccomp
cannot dereference a pointer, so a rule cannot ask "is this path inside the rootfs?",
"is this socket AF_UNIX?", or "is this fd a binding?" — which is exactly what decides
whether a syscall needs emulating.

What is left are syscalls that carry neither a path nor emulated state, and they are
small: id calls (which *must* trap for fake_id0), `uname` (0.78 µs × a handful of calls),
`rt_sigprocmask`/`rt_sigaction` (must trap: a guest mask that blocks SIGSYS kills it),
`fchown`/`fchmod` (id faking). Their total — the *ceiling* in the table — is ~6 ms per
workload, and 96 ms for `tar` (86 k `fchown` calls). None of it is realizable without
giving up fake ids and SIGSYS masking on Android. The only genuine allow-rule win is the
`AT_EMPTY_PATH` variants of `openat/openat2/newfstatat/faccessat2/utimensat` (the handler
already fast-paths them internally, so the trap is pure loss) — these appear to be rare
in all seven workloads (not visible in the counters as a class).

**Recommendation: drop (1) as a performance item.** It buys 1-3 % and each rule is a
semantic promise about a syscall's arguments that future code can break silently.

### (2) A path-resolution cache — 7-38 % of the overhead, biggest on metadata walks

Burrow already caches directories (`dir_cache`, keyed by dev/ino) and symlink chains
(`link_cache`). What it does not cache is a *whole* guest path → host path answer, so
every call still walks the guest string and re-probes its components (0.95 µs per probe,
0.3-0.86 probes per trapped call).

A whole-path cache would remove the probe+walk block: ~350 ms of `ls`'s 930 ms,
~200 ms of `tar`'s 2 890 ms, ~50 ms of `build`'s 420 ms, ~38 ms of `git`'s 210 ms. In
share terms that is 30-38 % of the overhead for the metadata-bound workloads and 7-12 %
for the rest — but on the workloads where users actually feel Burrow (`ls`, `git`,
`find`, `apt`'s dpkg unpack) it is the largest single item.

*Risks:* staleness. A cached answer is wrong if any component was renamed, replaced or
re-pointed by a symlink. The existing `dir_cache` guards itself with dev/ino; a
whole-path cache must at least key on (dev, ino, generation) of the parent and drop
entries on any `renameat`/`unlinkat`/`symlinkat` through Burrow — which covers Burrow's
own mutators but not another process's. Getting this wrong turns "a program that
re-reads its config" into "a program that reads a deleted file", and it is the classic
way to make a sandbox subtly wrong. A conservative middle ground (cache only paths with
no symlink component, validated by parent ino+mtime) buys most of `ls`/`git` at much
lower risk.

### (3) Syscall-instruction rewriting (no signal) — 8-31 % of the overhead, cheap to reason about

A trap is ~0.9-1.0 µs, of which the kernel's SIGSYS delivery and return is ~0.55 µs
(measured in the lab: trivial `geteuid` = 895 ns end-to-end, 329 ns in the handler) and
the rest is handler entry. Rewriting the trapping instruction into a call through
Burrow's existing gadget removes the signal, not the handler: **0.55 µs × traps** —
230 ms for `tar`, 184 ms for `ls`, 72 ms for `build`, 33 ms for `git`, 38 ms for `apt`.
As a share of the overhead it is the best ratio on `chrome`/`python` (30 %), where each
trap is cheap to begin with; in absolute terms it is a steady 8-20 %.

*Risks:* the guest's text must be writable (W^X on Android, and `mprotect(PROT_EXEC)`
is itself trapped) or the rewrite must happen at exec time over mapped segments before
they are made executable (Burrow's loader already maps the guest ELF, so this is the
natural place). It is per-architecture (aarch64 `svc` sites are easy to find, x86-64
under `-x` is a different problem), it must not touch instructions a JIT has generated,
and self-modifying code (Go's, JITs) would lose the trap if a rewritten page is
overwritten — the page has to be re-armed on write.

## E. What is bigger than all three, and is not on the list

1. **Process start: ~0.9 ms per exec on the phone.** `build` pays 201 ms of 420 ms; a
   Makefile with 1000 recipes pays ~1 s. In the lab the same emulation costs 32 µs, so
   the cost is Android's, not the algorithm's — most likely the re-exec of
   `libburrow.so` from the app's library directory on every guest exec. Worth one
   instrumented experiment before optimising blindly: if it is the loader's own exec,
   the fix is to *not* re-exec (map the guest ELF in the forked child instead), which is
   also what would make `python3 -c pass` and `make` feel native. Sanity check: a shell
   loop of 300 spawns costs 525 ms in the guest and 801 ms natively on Android, so in
   absolute terms Burrow's 1 ms is not worse than Android's own process start — but it is
   ~8× the cost of the same syscalls on plain Linux.
2. **Hard-link emulation: `unlinkat` 17.7 µs, `linkat` 67 µs.** `tar` pays 1 872 ms in
   `unlinkat` alone (65 % of its overhead). On the host, hard links work; on Android they
   do not, so every unlink consults the link store. Caching "this inode is not a link
   target" per directory, or keeping the chain index in a side table keyed by (dev, ino),
   would cut most of it.
3. **xattrs on directory walks: `ls -lR` pays 514 ms** in `lgetxattr`/`listxattr`
   (2.7-3.0 µs each; 590 k such calls per run in the VM — 3 passes over 104 k entries —
   plus 344 k `statx`). They need the path translated, so this is the path cache again —
   but it is worth knowing that a plain `ls -l` is 61 % Burrow overhead on the phone.
4. **The bound home costs 30-40 % more per path call than the rootfs** (openat 4 660 vs
   3 292 ns). Since the desktop's own files live there, this is where the user's
   `git`/editor/build actually are.

## F. Validation, and how much to trust the table

- **Same-machine check** (`ls`, the workload where Burrow dominates): the VM's measured
  Burrow−native difference is 2 651 ms; the model (VM's own per-syscall deltas × counts)
  predicts 2 238 ms, −16 %. That is a good agreement for a model built from independent
  microbenchmarks.
- **Same-machine check** on `tar`, `build`, `python`, `chrome`, `git`: build and tar show
  ±0 (their Burrow work hides under gcc's own CPU work and under `xz`'s decompression);
  git, chrome and python show +5-10 %, at the VM's noise limit. These neither confirm nor
  refute, and are not used to calibrate anything.
- **Cross-CPU transfer**: phone deltas are 1.6-2.2× the VM's for path calls
  (openat 3.29 vs 1.74 µs), consistent with the phone's smaller cores being slower at
  the same code. Trap counts are CPU-independent.
- **The 0.55 µs kernel/signal split** is measured, not assumed (lab stats vs
  microbenchmark on the same syscalls).
- **The 0.9 ms exec cost** is measured twice: microbenchmark (`spawn` marginal) and a
  300-iteration shell loop in the guest; the *cause* is not established.

## G. What I would do, in order

1. **Instrument the exec path once** (§E.1). It is the largest per-event cost, it is
   Android-specific, and 0.9 ms per process is worth a lot in builds and in `make`-driven
   desktop startup. If it is the loader's re-exec, the fix is structural and independent
   of everything else here.
2. **Whole-path cache with conservative validation** (§D.2): 30-38 % of the overhead on
   `ls`/`git`/`find`/dpkg-unpack, the workloads where the desktop feels Burrow. Validate
   by parent (dev, ino) and drop on Burrow-visible mutations; do not cache paths that
   crossed a symlink in the first place.
3. **Instruction rewriting for the trap itself** (§D.3): a flat 0.55 µs per trap, 8-20 %
   of overhead everywhere, and it composes with (2). Do it at exec time in the loader
   where the segments are still writable.
4. **The link store** (§E.2): ~1.9 s on a kernel tarball extraction, i.e. the difference
   between `tar xf` feeling native and feeling wrapped.
5. **Not** the seccomp allow-rules: 1-3 %, and each rule is a semantic promise.

## H. Open questions for the owner

- Is the 0.9 ms exec cost acceptable? It is the one number here that looks like a bug
  rather than a design cost (32 µs in the lab, 900 µs on the phone).
- For the path cache: is a stale answer on a renamed directory acceptable if Burrow
  drops the entry on its own mutators? (proot has no cache at all; bwrap relies on
  bind mounts instead.)
- Should the hard-link emulation exist on a phone at all, or should Burrow refuse
  `linkat` with `EPERM` and let the caller fall back, as Android itself does? (Today it
  makes links silently work, at 67 µs each.)
- `openat2` being unavailable on Android costs the kernel's one-call resolution for every
  open, so the phone's path costs are above the lab's for a reason a lab measurement
  without `android-sim` cannot show; repeating the lab arms with `android-sim` would close
  that gap (the per-workload counters were taken without it).

## Cleanup

- `/data/local/tmp/r61/` (syscost, noop, forknoop, fixtures, native logs): **removed**.
- Guest: `make` and `git` were installed for the workloads and **removed** afterwards;
  `~/.xdesx-test-pkgs` restored to the entries that were there before this round.
  bc/sl/cowsay/tree were installed and purged by the apt workload itself (verified absent).
- Guest `~/cbt/r61/`: bulky inputs (`assets/`, `work/`, fixture dirs) removed, scripts and
  logs kept.
- Nothing installed or changed in Burrow or xdesx; the lab Burrow binary and the VM's
  `/srv/vmroot` bind mount are lab-only (`/tmp/r61`, VM-local).

Raw data: `/Volumes/T2/Projects/r61/` (microbenchmark sources, per-run outputs in
`results/`, the two runner scripts, `analysis.py` that rebuilds every table above).
