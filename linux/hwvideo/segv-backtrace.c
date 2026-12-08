/*
 * segv-backtrace: print a stack on SIGSEGV/SIGBUS/SIGILL/SIGABRT without ptrace.
 *
 * Burrow refuses guest ptrace by design ("ptrace: Operation not permitted"), so gdb cannot attach to a crashing
 * program on the phone. A signal handler inside the program needs no ptrace: preload this and the crash prints the
 * frames itself, each with the module dladdr() found it in and the offset into that module, so the same crash can be
 * placed in the source with addr2line or objdump on the module file.
 *
 *   gcc -shared -fPIC -O1 -g -o segv-backtrace.so segv-backtrace.c -ldl
 *   LD_PRELOAD=$PWD/segv-backtrace.so mpv --hwdec=vaapi clip.mp4
 *
 * A program that installs its own fatal-signal handler after the preload would take the crash back (Chrome's GPU
 * process does, through crashpad), and then nothing is printed. So sigaction() is interposed too: for the four fatal
 * signals this handler stays installed and the program's request is refused (it loses its crash dump, keeps its
 * stack). Everything else goes to the real sigaction().
 *
 * Two stacks are printed, because one is not enough: the faulting thread's registers, then a frame-pointer walk
 * (x29 chains, which needs no unwind tables and survives a corrupted stack), then glibc's backtrace(), which is
 * better when the frame pointers are missing (a fault outside a normal call, a call through a NULL pointer: pc and
 * lr are then the only truth).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>
#include <sys/syscall.h>

#define FRAMES 96
#define MAX_FP_FRAMES 48

static volatile int in_handler;

static int fatal_signal(int sig) {
    return sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGABRT;
}

static void say(const char *text) { (void) !write(2, text, strlen(text)); }

static void say_frame(int i, const void *pc) {
    char line[512];
    Dl_info dli;
    int len;

    memset(&dli, 0, sizeof(dli));
    if (pc && dladdr(pc, &dli) && dli.dli_fname) {
        unsigned long off = (unsigned long) ((const char *) pc - (const char *) dli.dli_fbase);
        len = snprintf(line, sizeof(line), "  #%02d %p %s+%#lx (%s)\n", i, pc,
                       dli.dli_sname ? dli.dli_sname : "?", off, dli.dli_fname);
    } else {
        len = snprintf(line, sizeof(line), "  #%02d %p ?\n", i, pc);
    }
    (void) !write(2, line, (size_t) len);
}

static void handler(int sig, siginfo_t *info, void *ucontext) {
    char line[512];
    int len;

    if (in_handler) {
        say("== segv-backtrace: fault inside the handler, stopping here\n");
        _exit(128 + sig);
    }
    in_handler = 1;

    ucontext_t *uc = (ucontext_t *) ucontext;
    unsigned long pc = 0, sp = 0, fp = 0, lr = 0;
    if (uc) {
        pc = uc->uc_mcontext.pc;
        sp = uc->uc_mcontext.sp;
        fp = uc->uc_mcontext.regs[29];
        lr = uc->uc_mcontext.regs[30];
    }

    char comm[32] = "?";
    char path[64];
    long tid = (long) syscall(SYS_gettid);
    snprintf(path, sizeof(path), "/proc/self/task/%ld/comm", tid);
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = '\0';
        fclose(f);
    }

    len = snprintf(line, sizeof(line),
                   "\n== segv-backtrace: signal %d (%s) at %p, fault address %p, tid %ld (%s), pc %#lx lr %#lx sp %#lx fp %#lx\n",
                   sig, strsignal(sig), (void *) pc, info->si_addr, tid, comm, pc, lr, sp, fp);
    (void) !write(2, line, (size_t) len);

    /* 1. The registers: the only truth when the call itself faulted (pc 0 or lr into a module). */
    say_frame(0, (void *) lr);
    say_frame(1, (void *) pc);

    /* 2. The frame-pointer chain: aarch64 keeps {prev fp, return address} at x29, so it walks without unwind tables. */
    say("== frame pointer walk (lr of each frame):\n");
    unsigned long *frame = (unsigned long *) fp;
    int i;
    for (i = 2; i < MAX_FP_FRAMES; i++) {
        if (!frame || (unsigned long) frame < sp || (unsigned long) frame % 8) break;
        void *ret = (void *) frame[1];
        if (!ret) break;
        say_frame(i, ret);
        unsigned long next = frame[0];
        if (next <= (unsigned long) frame) break;
        frame = (unsigned long *) next;
    }

    /* 3. glibc's unwinder: better when the frame pointers are absent. */
    say("== backtrace():\n");
    void *frames[FRAMES];
    int n = backtrace(frames, FRAMES);
    for (i = 0; i < n; i++) say_frame(i, frames[i]);
    (void) !write(2, "== backtrace_symbols_fd:\n", 27);
    backtrace_symbols_fd(frames, n, 2);
    _exit(128 + sig);
}

typedef int (*sigaction_fn)(int, const struct sigaction *, struct sigaction *);

static sigaction_fn real_sigaction;

int sigaction(int sig, const struct sigaction *act, struct sigaction *old) {
    if (!real_sigaction) {
        real_sigaction = (sigaction_fn) dlsym(RTLD_NEXT, "sigaction");
        if (!real_sigaction) _exit(127);
    }
    /* The program's own request for a fatal signal: it would hide the crash. Say so once, keep ours. */
    if (act && fatal_signal(sig)) {
        static int said[NSIG];
        char line[128];
        int len;
        if (!said[sig]) {
            said[sig] = 1;
            len = snprintf(line, sizeof(line),
                           "== segv-backtrace: refused the program's signal %d handler\n", sig);
            (void) !write(2, line, (size_t) len);
        }
        return real_sigaction(sig, NULL, old);
    }
    return real_sigaction(sig, act, old);
}

__attribute__((constructor)) static void install(void) {
    const char *on = getenv("SEGV_BACKTRACE");
    if (on && (!strcmp(on, "0") || !strcmp(on, "off")))
        return;

    /* A stack overflow (or a crash inside glibc's resolver) needs a stack of its own. */
    static char altstack[65536];
    stack_t ss = {.ss_sp = altstack, .ss_size = sizeof altstack, .ss_flags = 0};
    sigaltstack(&ss, NULL);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    if (!real_sigaction) real_sigaction = (sigaction_fn) dlsym(RTLD_NEXT, "sigaction");
    if (real_sigaction) {
        real_sigaction(SIGSEGV, &sa, NULL);
        real_sigaction(SIGBUS, &sa, NULL);
        real_sigaction(SIGILL, &sa, NULL);
        real_sigaction(SIGABRT, &sa, NULL);
    }
    (void) !write(2, "== segv-backtrace installed\n", 28);
}
