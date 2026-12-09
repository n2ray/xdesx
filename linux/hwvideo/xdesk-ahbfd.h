/* SPDX-License-Identifier: MIT */
/*
 * The ABI of libxdesk-ahbfd.so (xdesk-ahbfd.c): the fd -> AHardwareBuffer table the VA bridge fills and zink reads.
 *
 * This header is the authoritative copy.  Mesa carries the same struct and the same three entry points in
 * src/util/xdesk_ahb_registry.h, added by linux/chrome-zink/external-video/zink-ahb-import.patch, because a Mesa
 * build cannot include a file from this repository; both sides assert sizeof(struct xdesk_ahb_desc) == 88 and the
 * version below, and xdesk_ahb_register() refuses a descriptor whose version differs.
 *
 * How to call it (in a probe, or in anything else that has to hand an AHardwareBuffer to a GL client):
 *
 *     struct xdesk_ahb_desc desc = { .version = XDESK_AHB_DESC_VERSION, .format = 5, .width = w, ... };
 *     if (xdesk_ahb_register(ahb_fd, &desc, ahb) == 0) { ... }
 *
 * Both directions take an fd and identify it with fstat(2): a dma-buf's (st_dev, st_ino) is the same for every dup
 * of it, which is what makes this work across DRI3 / SCM_RIGHTS / a driver's own dup.
 */
#ifndef XDESK_AHBFD_H
#define XDESK_AHBFD_H

#include <stdbool.h>
#include <stdint.h>

#define XDESK_AHB_DESC_VERSION 1

/* What a call reports.  Negative values are the failure reasons, in the DSO's own numbering (not errno). */
#define XDESK_AHB_ENOENT (-2) /* lookup: no entry for that fd */
#define XDESK_AHB_EBADF  (-3) /* fstat on the fd failed */
#define XDESK_AHB_EINVAL (-4) /* register: no AHB, no descriptor, or a descriptor from another version */
#define XDESK_AHB_ENOSPC (-5) /* register: the table is full (64 fds) */

/* The buffer as the platform's allocator describes it (AHardwareBuffer_describe + AHardwareBuffer_lockPlanes). */
struct xdesk_ahb_desc {
   uint32_t version;         /* XDESK_AHB_DESC_VERSION */
   uint32_t width;
   uint32_t height;
   uint32_t format;          /* HAL_PIXEL_FORMAT_*: 1 RGBA_8888, 5 BGRA_8888, 0x23 YCbCr_420_888 */
   uint64_t usage;           /* AHARDWAREBUFFER_USAGE_* */
   uint32_t planes;
   uint32_t stride[4];       /* bytes between rows, per plane */
   uint32_t offset[4];       /* bytes from the start of the mapping, per plane */
   uint32_t pixel_stride[4]; /* bytes between neighbouring samples in a plane; 0 = packed */
   uint32_t reserved[3];
};

_Static_assert(sizeof(struct xdesk_ahb_desc) == 88, "struct xdesk_ahb_desc is the ABI: Mesa has a copy of it");

/* The version this DSO speaks; 1 today.  A caller that gets something else must not call the rest. */
int  xdesk_ahb_abi(void);
/* sizeof(struct xdesk_ahb_desc) as the DSO compiled it: the other half of the layout check. */
int  xdesk_ahb_desc_size(void);

/* Producer side: this fd's dma-buf object now *is* this AHardwareBuffer.  0 on success, negative on failure.
 * The DSO keeps a borrowed pointer: the caller owns the AHB and calls xdesk_ahb_forget() before releasing it. */
int  xdesk_ahb_register(int fd, const struct xdesk_ahb_desc *desc, void *ahb);

/* Consumer side: 0 and *ahb on a hit, XDESK_AHB_ENOENT on a miss.  Import the AHB right away; do not cache it. */
int  xdesk_ahb_lookup(int fd, struct xdesk_ahb_desc *desc, void **ahb);

/* Drop every fd registered for this AHardwareBuffer (before AHardwareBuffer_release). */
void xdesk_ahb_forget(void *ahb);

/* For the one log line a miss deserves: the (dev, ino) pairs that are registered.  Returns how many were written. */
int  xdesk_ahb_known(unsigned long long *dev, unsigned long long *ino, int max);

#endif
