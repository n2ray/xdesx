#include "gpu-guard.h"
#include "typing-rate.h"
#include "xdesx-idle.h"
#include <assert.h>

int main(void) {
    const char *s="other GPU", *v="future driver";
    setenv("XDESX_GPU_STATE",".",1);
    setenv("XDESX_GPU_RESULT","V1 3\nother GPU\nfuture driver",1);
    setenv("XDESX_GPU_LIMIT","off",1);
    assert(gpuStart(s,v,32)==0 && !gpuBootPending);
    setenv("XDESX_GPU_LIMIT","all",1);
    assert(gpuState("record","stale"));
    assert(gpuStart(s,"new driver",32)==0 && access("record",F_OK)!=0);
    assert(gpuStart(s,v,32)==3 && !access("armed",F_OK));
    gpuReady();
    assert(access("armed",F_OK)!=0);
    gpuTrip(0);
    assert(gpuCaps==1 && !access("limit",F_OK));
    assert(gpuStart(s,v,32)==1);
    gpuTrip(1);
    assert(gpuCaps==0 && !gpuStart(s,v,32));
    gpuTrip(0);
    assert(gpuCaps==0);
    gpuCeiling=3; /* simulate a fresh process */
    setenv("XDESX_GPU_LIMIT","copy",1);
    assert(gpuStart(s,v,32)==1);
    gpuReady();
    setenv("XDESX_GPU_STATE","missing",1);
    assert(!gpuStart(s,v,32));
    assert(!typing_frame(1000000000));
    request_typing(1010000000,120);
    assert(!typing_frame(1011000000));
    request_typing(1150000000,60);
    assert(!typing_frame(1151000000));
    request_typing(1300000000,120);
    assert(typing_frame(1304000000)==120);
    assert(!typing_frame(1305000000));
    request_typing(1450000000,120);
    assert(!typing_frame(1510000000));
    assert(typing_timeout(0,0,-1)==-1 && typing_timeout(5000000,1,-1)==5);
    assert(typing_timeout(5000000,5000000,-1)==0 && typing_timeout(220000000,1000,35)==35);
    XdesxIdle k={0};
    xdesxExported(&k,1000000000);
    xdesxExported(&k,1900000000);
    xdesxKeyDown(&k,2100000000,true);
    assert(xdesxTakeIdle(&k,2101000000));
    assert(!xdesxTakeIdle(&k,2102000000));
    xdesxKeyDown(&k,2150000000,true);
    assert(!xdesxTakeIdle(&k,2151000000));
    puts("PASS guard transitions, stale identity, startup failure, typing deadline, sparse single-use fence");
}
