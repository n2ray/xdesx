#pragma once
#include "adaptive.h"
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>

/* X main thread only. No disk access on successful copies or key events. */
static int gpuCaps;
static int gpuCeiling=3;
static int gpuBootPending;

static int gpuState(const char *file, const char *value) {
    const char *dir = getenv("XDESX_GPU_STATE");
    char path[PATH_MAX];
    if (!dir || !*dir || snprintf(path,sizeof(path),"%s/%s",dir,file) >= (int)sizeof(path))
        return 0;
    if (!value) return unlink(path)==0;
    int fd = open(path,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
    if (fd<0) return 0;
    size_t len = strlen(value);
    int ok = write(fd,value,len)==(ssize_t)len;
    return close(fd)==0 && ok;
}

static void gpuReady(void) {
    if (gpuBootPending) {
        gpuState("armed",NULL);
        gpuBootPending=0;
    }
}

static int gpuStart(const char *renderer, const char *version, int gl) {
    const char *limit = getenv("XDESX_GPU_LIMIT");
    gpuCaps=0;
    if (!limit || (strcmp(limit,"all") && strcmp(limit,"copy"))) return 0;
    int caps=adaptive_caps(getenv("XDESX_GPU_RESULT"),renderer,version,gl);
    if (!caps) {
        gpuState("record",NULL);
        return 0;
    }
    caps &= gpuCeiling;
    if (!caps || !gpuState("armed","starting\n")) return 0;
    gpuBootPending=1;
    gpuCaps=!strcmp(limit,"copy") ? 1 : caps;
    return gpuCaps;
}

/* A fence error still permits validated copies. Never re-enable a failed
 * capability during this process, even if a later operation succeeds. */
static void gpuTrip(int copyFailure) {
    gpuCaps &= copyFailure ? 0 : 1;
    gpuCeiling &= gpuCaps;
    gpuState("record",NULL);
    gpuState("limit",gpuCaps ? "copy\n" : "off\n");
    gpuReady();
}
