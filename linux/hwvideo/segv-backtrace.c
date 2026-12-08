/*
 * segv-backtrace: print a stack on SIGSEGV/SIGBUS/SIGABRT without ptrace.
 *
 * Burrow refuses guest ptrace by design ("ptrace: Operation not permitted"), so gdb cannot attach to a crashing
 * program on the phone. A signal handler inside the program needs no ptrace: preload this and the crash prints the
 * frames itself, each with the module dladdr() found it in and the offset into that module, so the same crash can be
 * placed in the source with addr2line or objdump on the module file.
 *
 *   gcc -shared -fPIC -O1 -g -o segv-backtrace.so segv-backtrace.c -ldl
 *   LD_PRELOAD=$PWD/segv-backtrace.so mpv --hwdec=vaapi clip.mp4
 *
 * A marker line on entry lets the caller tell this handler's output from a program's own handler.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FRAMES 96

static void handler(int sig, siginfo_t *info, void *ucontext) {
    void *frames[FRAMES];
    char line[512];
    int n, len;

    (void) ucontext;
    len = snprintf(line, sizeof(line), "\n== segv-backtrace: signal %d (%s) at %p, fault address %p\n", sig,
                   strsignal(sig), info->si_addr, info->si_addr);
    (void) write(2, line, (size_t) len);

    n = backtrace(frames, FRAMES);
    for (int i = 0; i < n; i++) {
        Dl_info dli;
        memset(&dli, 0, sizeof(dli));
        if (dladdr(frames[i], &dli) && dli.dli_fname) {
            unsigned long off = (unsigned long) ((const char *) frames[i] - (const char *) dli.dli_fbase);
            len = snprintf(line, sizeof(line), "  #%02d %p %s+%#lx (%s) %s\n", i, frames[i],
                           dli.dli_sname ? dli.dli_sname : "?", off, dli.dli_fname,
                           frames[i] ? "" : "");
        } else {
            len = snprintf(line, sizeof(line), "  #%02d %p ?\n", i, frames[i]);
        }
        (void) write(2, line, (size_t) len);
    }
    /* backtrace_symbols_fd resolves static symbols too when the module keeps its symtab. */
    (void) write(2, "== backtrace_symbols_fd:\n", 26);
    backtrace_symbols_fd(frames, n, 2);
    _exit(128 + sig);
}

__attribute__((constructor)) static void install(void) {
    const char *on = getenv("SEGV_BACKTRACE");
    if (on && (!strcmp(on, "0") || !strcmp(on, "off")))
        return;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    (void) write(2, "== segv-backtrace installed\n", 28);
}
