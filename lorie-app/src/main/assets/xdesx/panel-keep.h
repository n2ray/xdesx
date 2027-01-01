/* Without the panel nothing opens programs, switches windows or restarts the
 * window manager, so a small parent starts it again. The parent runs nothing of
 * GTK and ends with the desktop: session.sh signals it, the panel follows. */
#include <errno.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>

/* Returns in the process that becomes the panel. */
static void keep_panel(void) {
    pid_t keeper=getpid();
    for(int quick=1;;quick++) {
        gint64 began=g_get_monotonic_time();
        pid_t child=fork();
        if(child<0)return; /* no process to spare: a panel without a keeper */
        if(!child) {
            prctl(PR_SET_PDEATHSIG,SIGTERM);
            if(getppid()!=keeper)_exit(1);
            return;
        }
        /* Only the first panel of this shell owns startup. A replacement
         * must not reopen programs or repeat a partial launch. */
        g_setenv("XDESX_SKIP_STARTUP","1",TRUE);
        int status;
        while(waitpid(child,&status,0)<0 && errno==EINTR);
        if(g_get_monotonic_time()-began>60*G_USEC_PER_SEC)quick=1;
        /* One that fails every time must not keep the desktop flashing, but a
         * desktop without any panel is no use either. */
        fprintf(stderr,"xdesx-panel ended (%s %d), restart %d\n",WIFSIGNALED(status)?"signal":"status",
            WIFSIGNALED(status)?WTERMSIG(status):WEXITSTATUS(status),quick);
        if(quick>3)sleep(60);
        else g_usleep(300000);
    }
}

/* A panel stuck in one event ends itself, as the window manager does (hang() in
 * wm/main.c, where the two alarms are explained). Only work is timed: waiting
 * for events, also in a menu or a dialog, goes through this poll. */
#ifndef HANG_SECONDS
#define HANG_SECONDS 5
#endif
static volatile sig_atomic_t hung;
static void hang(int unused) {
    (void)unused;
    if(hung++) {
        static const char text[]="xdesx-panel: stuck in one event, ending\n";
        ssize_t n=write(STDERR_FILENO,text,sizeof(text)-1);
        (void)n;
        _exit(1);
    }
    alarm(HANG_SECONDS);
}
static gint watched_poll(GPollFD *fds,guint n,gint timeout) {
    alarm(0);
    gint ready=g_poll(fds,n,timeout);
    int error=errno;
    hung=0;
    alarm(HANG_SECONDS);
    errno=error;
    return ready;
}
static void watch_hang(void) {
    sigaction(SIGALRM,&(struct sigaction){.sa_handler=hang,.sa_flags=SA_RESTART},NULL);
    alarm(HANG_SECONDS);
    g_main_context_set_poll_func(NULL,watched_poll);
}
