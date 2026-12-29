#include "adaptive.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    const char *s="unlisted GPU",*v="future driver";
    const char *ok="V1 3\nunlisted GPU\nfuture driver";
    assert(adaptive_caps(ok,s,v,30)==3);
    assert(adaptive_caps("V1 1\nunlisted GPU\nfuture driver",s,v,32)==1);
    assert(!adaptive_caps(ok,s,v,20));
    assert(!adaptive_caps(ok,"other",v,31));
    assert(!adaptive_caps(ok,s,"updated driver",31));
    assert(!adaptive_caps(ok,NULL,v,31));
    assert(!adaptive_caps(ok,s,NULL,31));
    const char *records[]={NULL,"","V","V1 3","V1 3\n","V1 3\nu","V1 3\nunlisted GPU","V1 3\nunlisted GPU\nfuture driver(extra)","V1 2\nunlisted GPU\nfuture driver","V1 7\nunlisted GPU\nfuture driver","V2 3\nunlisted GPU\nfuture driver"};
    for(unsigned i=0;i<sizeof(records)/sizeof(*records);i++) assert(!adaptive_caps(records[i],s,v,32));
    puts("18 capability policy cases passed");
}
