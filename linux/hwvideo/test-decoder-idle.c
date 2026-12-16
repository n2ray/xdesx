/*
 * Android device regression test. Use the same patched termux-va checkout
 * and NDK compiler as release.yml. No running desktop or installed APK needed.
 *
 * "$cc" -std=c11 -O2 -I"$src" -I"$src/common" linux/hwvideo/test-decoder-idle.c \
 *   -o /tmp/test-decoder-idle -lmediandk -llog -landroid -Wl,-z,max-page-size=16384
 * adb push /tmp/test-decoder-idle /data/local/tmp/
 * adb shell /data/local/tmp/test-decoder-idle
 */
#undef NDEBUG
#include <assert.h>
#include <stdatomic.h>
#include <media/NdkMediaCodec.h>

static atomic_uint timeouts;

static ssize_t counted_dequeue(AMediaCodec *codec, AMediaCodecBufferInfo *info,
                               int64_t timeout_us)
{
    ssize_t result = AMediaCodec_dequeueOutputBuffer(codec, info, timeout_us);
    if (result == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
        ++timeouts;
    return result;
}

/* Exercise the real session workers over a private socket pair. Use the
 * pinned project's five-IDR fixture and wire parser, with inline delivery. */
#define main daemon_main
#define AMediaCodec_dequeueOutputBuffer counted_dequeue
#include "daemon/termux-va.c"
#undef AMediaCodec_dequeueOutputBuffer
#undef main
#define main probe_main
#include "tools/tva-probe.c"
#undef main

int main(void)
{
    alarm(15);
    signal(SIGPIPE, SIG_IGN);
    android_binder_threadpool_init();
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    int fd = pair[0];
    Session *s = calloc(1, sizeof(*s));
    assert(s);
    s->fd = pair[1];
    s->vcl_in = 1;
    s->shm_fd = s->shm_listen = s->color_format = s->output_layout = -1;
    client_count = 1;
    pthread_t worker;
    assert(pthread_create(&worker, NULL, session_thread, s) == 0);

    uint32_t hello[] = { htonl(HELLO_MAGIC), htonl(2), htonl(CODEC_H264),
                         htonl(PROBE_W), htonl(PROBE_H), htonl(XFER_INLINE) };
    uint32_t reply[3];
    assert(send_all(fd, hello, sizeof(hello)) == 0);
    assert(recv_all(fd, reply, sizeof(reply)) == 0);
    assert(reply[0] == 0 && reply[1] == 0 && reply[2] == 0);

    unsigned nalus, frames;
    int rc;
    const char *why = NULL;
    assert(send_stream(fd, now_ms() + 3000, &nalus, &rc) == 0);
    /* Let output settle, then count actual dequeue timeouts, independent
     * of other Android worker threads and the device's CPU frequency. */
    usleep(700000);
    unsigned start = atomic_load(&timeouts);
    sleep(2);
    unsigned elapsed = atomic_load(&timeouts) - start;
    fprintf(stderr, "decoder idle timeouts in 2 s: %u\n", elapsed);
    assert(elapsed > 0 && elapsed <= 15);

    /* A reversible drain must still wake the paused decoder. Follow it
     * immediately with a new keyframe sequence, then a final EOS. */
    uint32_t drain = 0;
    assert(send_all(fd, &drain, sizeof(drain)) == 0);
    assert(send_stream(fd, now_ms() + 3000, &nalus, &rc) == 0);
    assert(shutdown(fd, SHUT_WR) == 0);
    assert(collect_frames(fd, now_ms() + 5000, &frames, &rc, &why) == 0);
    assert(frames == 10);
    close(fd);
    assert(pthread_join(worker, NULL) == 0);
    return 0;
}
