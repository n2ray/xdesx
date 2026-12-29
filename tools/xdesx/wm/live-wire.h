#ifndef XDESX_LIVE_WIRE_H
#define XDESX_LIVE_WIRE_H

#include "live-protocol.h"
#include <errno.h>
#include <fcntl.h>
#ifdef __linux__
#include <linux/sync_file.h>
#endif
#include <stdbool.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static inline uint64_t live_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* A readable fd alone proves nothing about its type: tod-glamor returns
 * /dev/null after glFinish. Unknown exporters keep the old local wait. */
enum LiveFence { LIVE_LOCAL_WAIT, LIVE_SYNC_FILE, LIVE_FENCE_ERROR };
static inline enum LiveFence live_fence_type(int fd) {
#ifdef __linux__
    struct sync_file_info info = {0};
    int rc;
    do rc = ioctl(fd, SYNC_IOC_FILE_INFO, &info); while (rc < 0 && errno == EINTR);
    if (rc < 0) return LIVE_LOCAL_WAIT;
    return info.status < 0 ? LIVE_FENCE_ERROR : LIVE_SYNC_FILE;
#else
    (void)fd;
    return LIVE_LOCAL_WAIT;
#endif
}

static inline bool live_write_frame(int fd, const LiveFrame *frame, bool v3, int acquire) {
    if (!v3) {
        return acquire < 0 && send(fd,frame,LIVE_V2_SIZE,MSG_NOSIGNAL)==(ssize_t)LIVE_V2_SIZE;
    }
    LiveFrame wire = *frame;
    wire.count |= LIVE_EXTENDED;
    if (acquire >= 0) wire.extra.flags |= LIVE_ACQUIRE;
    if (send(fd,&wire,sizeof(wire),MSG_NOSIGNAL) != sizeof(wire)) return false;
    if (acquire < 0) return true;
    uint8_t tag = LIVE_ACQUIRE;
    struct iovec iov = {.iov_base=&tag,.iov_len=1};
    union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int))]; } buf = {0};
    struct msghdr m = {.msg_iov=&iov,.msg_iovlen=1,.msg_control=buf.data,.msg_controllen=sizeof(buf.data)};
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    c->cmsg_level=SOL_SOCKET;
    c->cmsg_type=SCM_RIGHTS;
    c->cmsg_len=CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c),&acquire,sizeof(acquire));
    return sendmsg(fd,&m,MSG_NOSIGNAL) == 1;
}

/* Reject missing, duplicate and truncated ancillary data. Close all fds the
 * kernel did deliver, including a second int that can fit in alignment padding. */
static inline int live_read_right(int fd) {
    uint8_t tag = 0;
    struct iovec iov = {.iov_base=&tag,.iov_len=1};
    union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int))]; } buf = {0};
    struct msghdr m = {.msg_iov=&iov,.msg_iovlen=1,.msg_control=buf.data,.msg_controllen=sizeof(buf.data)};
#ifdef MSG_CMSG_CLOEXEC
    if (recvmsg(fd,&m,MSG_CMSG_CLOEXEC) != 1) return -1;
#else
    if (recvmsg(fd,&m,0) != 1) return -1;
#endif
    bool valid = tag==LIVE_ACQUIRE && !(m.msg_flags & (MSG_TRUNC|MSG_CTRUNC));
    int result = -1;
    for (struct cmsghdr *c=CMSG_FIRSTHDR(&m); c; c=CMSG_NXTHDR(&m,c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS || c->cmsg_len < CMSG_LEN(0)) {
            valid = false;
            continue;
        }
        size_t bytes = c->cmsg_len-CMSG_LEN(0);
        for (size_t i=0; i+sizeof(int)<=bytes; i+=sizeof(int)) {
            int got;
            memcpy(&got,CMSG_DATA(c)+i,sizeof(got));
            if (result < 0) result = got;
            else { close(got); valid = false; }
        }
    }
#ifndef MSG_CMSG_CLOEXEC
    if (result >= 0 && fcntl(result,F_SETFD,FD_CLOEXEC)) valid = false;
#endif
    if (valid) return result;
    if (result >= 0) close(result);
    return -1;
}

/* 1 complete frame, 0 clean EOF, -1 abort. On success the caller owns the
 * optional descriptor until every updated layer has received its own copy. */
static inline int live_read_frame(int fd, LiveFrame *f, int *acquire) {
    *acquire = -1;
    ssize_t n = recv(fd,f,LIVE_V2_SIZE,MSG_WAITALL);
    if (!n) return 0;
    if (n != (ssize_t)LIVE_V2_SIZE) return -1;
    if (!(f->count & LIVE_EXTENDED)) {
        f->extra = (LiveExtra){0};
        return 1;
    }
    f->count &= ~LIVE_EXTENDED;
    if (f->count > LIVE_MAX || recv(fd,&f->extra,sizeof(f->extra),MSG_WAITALL) != sizeof(f->extra) ||
        !f->extra.seq || (f->extra.flags & ~(LIVE_TRACE|LIVE_DIRECT|LIVE_ACQUIRE|LIVE_MOTION|LIVE_PIPE|LIVE_ADAPT|LIVE_ELASTIC))) return -1;
    if ((f->extra.flags & LIVE_ELASTIC) && !(f->extra.flags & LIVE_ADAPT)) return -1;
    if ((f->extra.flags & LIVE_ADAPT) && !(f->extra.flags & LIVE_PIPE)) return -1;
    if (f->extra.flags & LIVE_ACQUIRE) {
        int right = live_read_right(fd);
        if (right < 0) return -1;
        if (live_fence_type(right) != LIVE_SYNC_FILE) { close(right); return -1; }
        *acquire = right;
    }
    return 1;
}
#endif
