#pragma once
#include <string.h>
// Require an exact match to the running EGL context. No vendor/version allowlist.
static int adaptive_caps(const char *record,const char *renderer,const char *version,int gles) {
    if(gles<30 || !record || !renderer || !*renderer || !version || !*version) return 0;
    int mask=!strncmp(record,"V1 3\n",5)?3:!strncmp(record,"V1 1\n",5)?1:0;
    if(!mask) return 0;
    const char *name=record+5;
    size_t n=strlen(renderer);
    return !strncmp(name,renderer,n) && name[n]=='\n' && !strcmp(name+n+1,version) ? mask:0;
}
