/* Host-only. Delay the real first-buffer handoff while another layer moves
 * through its own lifecycle, then revoke the first layer during the wait. */
#include <assert.h>
#include <stdio.h>
#include <sys/socket.h>
#include "../../../lorie/src/main/cpp/lorie/surface-receipt.h"
#include "live-protocol.h"
typedef struct { int id; } ASurfaceControl;
#include "../../../lorie/src/main/cpp/lorie/direct-window.h"

static ASurfaceControl first, other;
static pthread_cond_t started = PTHREAD_COND_INITIALIZER;
static int progress[2];
static bool pending;

static void *transfer(void *arg) {
    pthread_mutex_lock(&lease_lock);
    DirectLease *slot = match_direct(123,800,600);
    assert(slot && slot->layer==&first);
    pending = slot->direct = true;
    pthread_cond_signal(&started);
    retire_direct_slot(slot,arg);
    pthread_mutex_unlock(&lease_lock);
    return NULL;
}

static void *detach_first(void *arg) {
    assert(!arg);
    assert(write(progress[1],"s",1)==1);
    revoke_direct(&first);
    assert(write(progress[1],"d",1)==1);
    return NULL;
}

int main(void) {
    alarm(5);
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    assert(!pipe(progress));
    publish_direct(&first,123,800,600,pair[0]);
    assert(!match_direct(123,600,800));
    publish_direct(&other,123,800,600,pair[0]);
    assert(!match_direct(123,800,600));
    revoke_direct(&other);

    Receipt *previous=new_receipt_for(1);
    assert(previous);
    pthread_t offer,detach;
    pthread_mutex_lock(&lease_lock);
    assert(!pthread_create(&offer,NULL,transfer,previous));
    while (!pending) pthread_cond_wait(&started,&lease_lock);
    assert(!match_direct(123,800,600));
    pthread_mutex_unlock(&lease_lock);

    assert(!pthread_create(&detach,NULL,detach_first,NULL));
    char phase;
    assert(read(progress[0],&phase,1)==1 && phase=='s');
    publish_direct(&other,456,640,480,pair[0]);
    pthread_mutex_lock(&lease_lock);
    assert(match_direct(456,640,480)->layer==&other);
    pthread_mutex_unlock(&lease_lock);
    revoke_direct(&other);
    struct pollfd signal={.fd=progress[0],.events=POLLIN};
    assert(poll(&signal,1,20)==0);
    handoff(previous,true);
    assert(!pthread_join(offer,NULL) && !pthread_join(detach,NULL));
    assert(read(progress[0],&phase,1)==1 && phase=='d');
    assert(!match_direct(123,800,600) && !match_direct(456,640,480));

    // Invalid previous release: terminate this session, never reuse the slot.
    publish_direct(&first,789,320,240,pair[0]);
    previous=new_receipt_for(1);
    assert(previous);
    handoff(previous,false);
    pthread_mutex_lock(&lease_lock);
    retire_direct_slot(match_direct(789,320,240),previous);
    assert(!match_direct(789,320,240));
    pthread_mutex_unlock(&lease_lock);
    assert(read(pair[1],&phase,1)==0);
    close(pair[0]); close(pair[1]);

    // A stalled first handoff cannot authorize recycling. Its late callback
    // still owns and disposes the receipt after this peer has gone away.
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    publish_direct(&first,987,320,240,pair[0]);
    previous=new_receipt_for(1);
    assert(previous);
    pthread_mutex_lock(&lease_lock);
    retire_direct_slot(match_direct(987,320,240),previous);
    assert(!match_direct(987,320,240));
    pthread_mutex_unlock(&lease_lock);
    assert(read(pair[1],&phase,1)==0);
    close(pair[0]); close(pair[1]);
    handoff(previous,true);
    close(progress[0]); close(progress[1]);
    puts("PASS direct lease: identity, concurrent handoff, same-layer detach, invalid and late release");
}
