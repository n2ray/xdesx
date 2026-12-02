`arm64-v8a/libburrow.so` is Burrow, the container runtime of XDesk's built-in Linux (GPL-3.0), built from
https://github.com/n2ray/burrow/commit/eecd493 (supervised robust futexes with pinned task identities and verified Steam socket ownership; guest signals delivered at the trapped syscall, also around the calls that wait; openat2 without a resolve; written file mappings made executable; bwrap's sandboxes without kernel namespaces, with kept paths (-k) a loopback for --unshare-net and descriptors kept across pivot_root; interface ioctls on Unix sockets; compiled with GCC and GNU ld in the AArch64 Ubuntu guest).
It is a program, not a library: the `lib*.so` name puts it in the app's native library directory, the one place
an app may run a program from.
