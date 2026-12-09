/* Where does listing /dev fail: the open of the directory, or getdents64()? */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

static void probe(const char *p)
{
    printf("== %s\n", p);
    errno = 0;
    int fd = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    printf("   open(O_DIRECTORY): fd=%d %s\n", fd, fd < 0 ? strerror(errno) : "ok");
    if (fd < 0) {
        errno = 0;
        fd = open(p, O_RDONLY | O_PATH | O_CLOEXEC);
        printf("   open(O_PATH): fd=%d %s\n", fd, fd < 0 ? strerror(errno) : "ok");
        if (fd < 0) return;
    }
    char buf[4096];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        errno = 0;
        long r = syscall(SYS_getdents64, fd, buf, sizeof buf);
        printf("   getdents64: %ld %s\n", r, r < 0 ? strerror(errno) : "");
        if (r <= 0) break;
        n += 1;
        if (i == 0) {
            for (long at = 0; at < r; at += *(unsigned short *) (buf + at + 16))
                printf("     entry %s\n", buf + at + 19);
        }
    }
    close(fd);
}

int main(void)
{
    char attr[256] = {0};
    int f = open("/proc/self/attr/current", O_RDONLY);
    if (f >= 0) { ssize_t n = read(f, attr, sizeof attr - 1); (void) n; close(f); }
    printf("SELinux label: %s\nuid=%d euid=%d\n", attr, getuid(), geteuid());
    probe("/dev");
    probe("/proc/self/root/dev");
    probe("/dev/dri");
    probe("/dev/__properties__");
    return 0;
}
