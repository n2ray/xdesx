#include <stdint.h>

struct android_buffer { uint64_t id; uint32_t pix; int w, h; };

/* The stream has acknowledged keep. A resize may already have detached it from the
 * window; leave the independently held resize background and the shown flag alone. */
static void trim_android_buffers(Display *d,struct android_buffer *buffers,int *count,int *shown,uint64_t keep) {
    int saved=0;
    while(saved<*count && buffers[saved].id!=keep) saved++;
    if(!keep || saved==*count || (*shown>=0 && *shown!=saved)) return;
    for(int i=0;i<*count;i++) if(i!=saved) XFreePixmap(d,buffers[i].pix);
    buffers[0]=buffers[saved];
    *count=1;
    if(*shown>=0) *shown=0;
    XFlush(d);
}
