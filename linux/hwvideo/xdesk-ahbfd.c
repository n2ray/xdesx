/* SPDX-License-Identifier: MIT */
/*
 * libxdesk-ahbfd.so: which dma-buf is which AHardwareBuffer — one table, for the driver and for a probe.
 *
 * Why a DSO and not a static in libgallium: the producer (the VA bridge) and the consumer (zink) are both in the one
 * libgallium a session runs - the system Mesa's, in both kinds of session - but the table is also what a program outside
 * Mesa uses to say "this fd is that AHardwareBuffer" (linux/hwvideo/vendor-ahb-probe.c, the probe that measured the
 * vendor driver's import), and a process can have a second libgallium loaded by a program that brings its own (a
 * vendored Mesa in a game runtime): a static map would have the producer writing into one copy and the consumer reading
 * the other, silently. One file opened by absolute path from each is one mapping, so one table:
 * /usr/lib/xdesk/hwvideo/libxdesk-ahbfd.so, installed by xdesk-core (linux/packages/xdesk-core), loaded with
 * dlopen(RTLD_LOCAL).
 *
 * The producer is the VA bridge (src/gallium/frontends/va/tva_bridge.c, patch va-bridge-ahb-rgb.patch): it allocates
 * Chrome's RGB32 surfaces as AHardwareBuffers and registers (st_dev, st_ino) -> AHB for the fd it exports.
 * The consumer is zink (src/gallium/drivers/zink/zink_resource.c, patch zink-ahb-import.patch): when the screen has no
 * dma-buf import but has VK_ANDROID_external_memory_android_hardware_buffer and the fd a client hands over is in this
 * table, it imports the AHB instead of the dma-buf.
 *
 * The struct below is duplicated in Mesa (src/util/xdesk_ahb_registry.h, in that patch) because a Mesa build cannot
 * include a file from this repository.  The two copies must stay identical: both assert sizeof == 88, and both carry
 * XDESK_AHB_DESC_VERSION, which register() rejects when it differs.  Change one, change the other.
 *
 * Lifetime: an entry holds a *borrowed* pointer.  The producer owns the AHardwareBuffer and calls xdesk_ahb_forget()
 * before AHardwareBuffer_release(); until then a consumer that imports the AHB (vkAllocateMemory with
 * VkImportAndroidHardwareBufferInfoANDROID) takes its own reference inside the driver, so it only needs the pointer to
 * be valid for the duration of that call.  A consumer therefore imports immediately after a hit and does not cache.
 *
 * Not in the ABI: errno.  Every call says what it did in its return value.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "xdesk-ahbfd.h"

#define MAX_ENTRIES 64

struct entry {
   bool used;
   unsigned long long dev;
   unsigned long long ino;
   unsigned long long size;
   void *ahb;
   struct xdesk_ahb_desc desc;
};

static struct entry entries[MAX_ENTRIES];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static bool
debug_on(void)
{
   static int on = -1;
   if (on < 0) {
      const char *e = getenv("XDESK_AHB_DEBUG");
      on = e && *e && strcmp(e, "0") != 0;
   }
   return on;
}

static bool
identify(int fd, unsigned long long *dev, unsigned long long *ino, unsigned long long *size)
{
   struct stat st;
   if (fd < 0 || fstat(fd, &st) != 0)
      return false;
   *dev = (unsigned long long)st.st_dev;
   *ino = (unsigned long long)st.st_ino;
   *size = (unsigned long long)st.st_size;
   return true;
}

int
xdesk_ahb_abi(void)
{
   return XDESK_AHB_DESC_VERSION;
}

int
xdesk_ahb_desc_size(void)
{
   return (int)sizeof(struct xdesk_ahb_desc);
}

int
xdesk_ahb_register(int fd, const struct xdesk_ahb_desc *desc, void *ahb)
{
   unsigned long long dev, ino, size;
   int slot = -1, free_slot = -1;

   if (!ahb || !desc || desc->version != XDESK_AHB_DESC_VERSION)
      return -XDESK_AHB_EINVAL;
   if (!identify(fd, &dev, &ino, &size))
      return -XDESK_AHB_EBADF;

   pthread_mutex_lock(&lock);
   for (int i = 0; i < MAX_ENTRIES; i++) {
      if (!entries[i].used) {
         if (free_slot < 0)
            free_slot = i;
         continue;
      }
      if (entries[i].dev == dev && entries[i].ino == ino) {
         slot = i;
         break;
      }
   }
   if (slot < 0) {
      /* One fd of a handle that is already registered under another fd: nothing new to say. */
      for (int i = 0; i < MAX_ENTRIES; i++)
         if (entries[i].used && entries[i].ahb == ahb)
            slot = i;
   }
   if (slot < 0)
      slot = free_slot;
   if (slot < 0) {
      pthread_mutex_unlock(&lock);
      return -XDESK_AHB_ENOSPC;
   }

   entries[slot].used = true;
   entries[slot].dev = dev;
   entries[slot].ino = ino;
   entries[slot].size = size;
   entries[slot].ahb = ahb;
   entries[slot].desc = *desc;
   pthread_mutex_unlock(&lock);

   if (debug_on())
      fprintf(stderr, "xdesk-ahb: register %p %ux%u format=%#x stride=%u offset=%u dev=%llu ino=%llu size=%llu\n",
              ahb, desc->width, desc->height, desc->format, desc->stride[0], desc->offset[0], dev, ino, size);
   return 0;
}

int
xdesk_ahb_lookup(int fd, struct xdesk_ahb_desc *desc, void **ahb)
{
   unsigned long long dev, ino, size;
   bool hit = false;

   if (ahb)
      *ahb = NULL;
   if (!identify(fd, &dev, &ino, &size))
      return -XDESK_AHB_EBADF;

   pthread_mutex_lock(&lock);
   for (int i = 0; i < MAX_ENTRIES; i++) {
      if (!entries[i].used || entries[i].dev != dev || entries[i].ino != ino)
         continue;
      if (desc)
         *desc = entries[i].desc;
      if (ahb)
         *ahb = entries[i].ahb;
      hit = true;
      break;
   }
   pthread_mutex_unlock(&lock);

   if (debug_on())
      fprintf(stderr, "xdesk-ahb: lookup fd=%d dev=%llu ino=%llu size=%llu: %s\n",
              fd, dev, ino, size, hit ? "hit" : "miss");
   return hit ? 0 : -XDESK_AHB_ENOENT;
}

void
xdesk_ahb_forget(void *ahb)
{
   if (!ahb)
      return;
   pthread_mutex_lock(&lock);
   for (int i = 0; i < MAX_ENTRIES; i++) {
      if (entries[i].used && entries[i].ahb == ahb) {
         if (debug_on())
            fprintf(stderr, "xdesk-ahb: forget %p (dev=%llu ino=%llu)\n", ahb,
                    entries[i].dev, entries[i].ino);
         memset(&entries[i], 0, sizeof(entries[i]));
      }
   }
   pthread_mutex_unlock(&lock);
}

int
xdesk_ahb_known(unsigned long long *dev, unsigned long long *ino, int max)
{
   int n = 0;
   pthread_mutex_lock(&lock);
   for (int i = 0; i < MAX_ENTRIES && n < max; i++) {
      if (!entries[i].used)
         continue;
      dev[n] = entries[i].dev;
      ino[n] = entries[i].ino;
      n++;
   }
   pthread_mutex_unlock(&lock);
   return n;
}
