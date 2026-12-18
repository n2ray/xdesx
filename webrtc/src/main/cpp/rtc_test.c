// The sending side for xdesk/webtest/fake-phone.js: xdeskrtc ADDRESS h264|h265. Messages both ways are a type byte, a
// big-endian u32 length and that many bytes. In: A answer, V video (u32 clock, then the access unit). Out: O offer, S state.
#include "rtc.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void put(char type, const void *data, uint32_t n) {
    unsigned char head[5] = {type, n >> 24, n >> 16, n >> 8, n};
    if (write(1, head, 5) != 5 || write(1, data, n) != (ssize_t) n) exit(1);
}
static int get(void *to, size_t n) {
    for (size_t got = 0; got < n;) {
        ssize_t r = read(0, (char *) to + got, n - got);
        if (r <= 0) return 0;
        got += r;
    }
    return 1;
}
int main(int argc, char **argv) {
    static char sdp[16384];
    static unsigned char data[8 << 20];
    XRtc *r = argc == 3 ? xrtc_open(argv[1], !strcmp(argv[2], "h265")) : NULL;
    int n = r ? xrtc_offer(r, sdp, sizeof sdp) : -1;
    if (n < 0) { fprintf(stderr, "no offer\n"); return 1; }
    put('O', sdp, n);
    for (int last = 0;;) {
        struct pollfd p = {.fd = 0, .events = POLLIN};
        int ready = poll(&p, 1, 5), state = xrtc_state(r);
        if (state != last) { unsigned char s = state; put('S', &s, 1); last = state & ~XRTC_KEY; }
        if (ready <= 0) continue;
        unsigned char h[5];
        if (!get(h, 5)) break;
        uint32_t size = (uint32_t) h[1] << 24 | h[2] << 16 | h[3] << 8 | h[4];
        if (size >= sizeof data || !get(data, size)) break;
        data[size] = 0;
        if (h[0] == 'A' && !xrtc_answer(r, (char *) data)) fprintf(stderr, "answer refused\n");
        if (h[0] == 'V' && state & XRTC_OPEN)
            xrtc_send(r, data + 4, size - 4, (uint32_t) data[0] << 24 | data[1] << 16 | data[2] << 8 | data[3]);
    }
    xrtc_close(r);
    return 0;
}
