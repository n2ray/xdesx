// SPDX-License-Identifier: GPL-3.0-only
// Build on the host with cc -std=c11 -O2 -pthread ring-check.c -o ring-check
#include "../../../lorie/src/main/cpp/lorie/mac-ring.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <sched.h>
static MacRing ring;
enum { COUNT=2000000 };
static void *producer(void *unused) {
    (void)unused;
    uint32_t src[480];
    for (unsigned next=1; next<=COUNT;) {
        unsigned n=COUNT-next+1;
        if (n>480) n=480;
        for (unsigned i=0;i<n;++i) src[i]=next+i;
        unsigned written=mac_push(&ring,src,n);
        next+=written;
        if (!written) sched_yield();
    }
    return NULL;
}
int main(void) {
    mac_ring_init(&ring,960);
    uint32_t samples[1024]={1,2,3,4};
    assert(mac_push(&ring,samples,4)==4);
    mac_pull(&ring,samples,192);
    assert(samples[3]==4 && !samples[4] && !samples[191]);
    mac_pull(&ring,samples,192);
    assert(atomic_load(&ring.padding)==380 && atomic_load(&ring.shortages)==1);
    mac_ring_init(&ring,960);
    atomic_store(&ring.head,UINT32_MAX-31);
    atomic_store(&ring.tail,UINT32_MAX-31);
    pthread_t writer;
    assert(pthread_create(&writer,NULL,producer,NULL)==0);
    unsigned expected=1, silence=0, calls=0;
    while (expected<=COUNT) {
        unsigned n=1+(calls*53)%1024;
        mac_pull(&ring,samples,n);
        calls++;
        for (unsigned i=0;i<n;i++) {
            if (!samples[i]) { silence++; continue; }
            assert(samples[i]==expected);
            expected++;
        }
        if (!samples[n-1]) sched_yield();
    }
    assert(pthread_join(writer,NULL)==0);
    assert(atomic_load(&ring.padding)==silence && atomic_load(&ring.calls)==calls);
    puts("2,000,000 stereo frames ordered, padding and uint32 wrap OK");
}
