`arm64-v8a/libburrow.so` is Burrow, the container runtime of XDesk's built-in Linux (GPL-3.0), built from
https://github.com/n2ray/burrow/commit/b95a03d (supervised robust futexes with pinned task identities and verified Steam socket ownership; guest signals delivered at the trapped syscall; openat2 without a resolve; compiled with GCC and GNU ld in the AArch64 Ubuntu guest).
It is a program, not a library: the `lib*.so` name puts it in the app's native library directory, the one place
an app may run a program from.
