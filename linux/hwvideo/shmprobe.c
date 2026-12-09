/* Firefox's shared-memory decision points, each with its own errno: what HaveMemfd() and IsSafeToMap() see here.
 * IsSafeToMap() (ipc/glue/SharedMemoryPlatform_posix.cpp) rejects a handle whose F_GET_SEALS lacks F_SEAL_SHRINK -
 * "Shared memory PlatformHandle is not safe to map", the line in Firefox's log before each content process dies.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void)
{
    errno = 0;
    int fd = memfd_create("mozilla-ipc-test", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    printf("memfd_create(ALLOW_SEALING): fd=%d %s\n", fd, fd < 0 ? strerror(errno) : "ok");
    if (fd < 0) return 1;

    errno = 0;
    int rc = ftruncate(fd, 4096);
    printf("ftruncate(4096): %d %s\n", rc, rc ? strerror(errno) : "ok");

    errno = 0;
    rc = fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW);
    printf("F_ADD_SEALS(SHRINK|GROW): %d %s\n", rc, rc ? strerror(errno) : "ok");

    errno = 0;
    int seals = fcntl(fd, F_GET_SEALS);
    printf("F_GET_SEALS: %d %s (F_SEAL_SHRINK=%d set=%s)\n", seals, seals < 0 ? strerror(errno) : "ok",
           F_SEAL_SHRINK, (seals > 0 && (seals & F_SEAL_SHRINK)) ? "yes" : "no");

    char path[64];
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    errno = 0;
    int ro = open(path, O_RDONLY | O_CLOEXEC);
    printf("HaveMemfd's DupReadOnly: open(%s, O_RDONLY): fd=%d %s\n", path, ro, ro < 0 ? strerror(errno) : "ok");

    /* The other /proc path a browser's IPC walks: fstat of the fd a child received. */
    struct stat st;
    errno = 0;
    printf("fstat: %d %s st_size=%lld\n", fstat(fd, &st), strerror(errno), (long long) st.st_size);
    if (ro >= 0) close(ro);
    close(fd);

    /* shm_open, what Firefox falls back to when memfd is unavailable (/dev/shm is bound in the session). */
    errno = 0;
    int shm = shm_open("/xdesk-probe", O_CREAT | O_EXCL | O_RDWR, 0600);
    printf("shm_open: fd=%d %s\n", shm, shm < 0 ? strerror(errno) : "ok");
    if (shm >= 0) {
        shm_unlink("/xdesk-probe");
        errno = 0;
        printf("F_GET_SEALS on an shm fd: %d %s\n", fcntl(shm, F_GET_SEALS), strerror(errno));
        close(shm);
    }
    return 0;
}
