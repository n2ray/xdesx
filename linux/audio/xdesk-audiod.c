/*
 * xdesk-audiod: the built-in Ubuntu's sound device (linux/audio/README.md says why and what it replaces).
 *
 * It publishes the sink "xdesk" (Audio/Sink) and the source "xdesk-mic" (Audio/Source), and it is the graph's driver:
 * a graph cycle runs when XDesk (the app) has room for the next period, not on a timer. XDesk connects to
 * /tmp/xdesk-audio.sock, gets the format in one HELLO message and then a stream of fixed periods; it grants frames
 * back as its AudioTrack takes them, which is the DAC's own pace. So the graph runs at the phone's rate, the app
 * needs no drift correction, and the latency it measures is the latency clients are told about.
 *
 * The microphone is the same socket pair in the other direction: /tmp/xdesk-mic.sock, which the app connects to only
 * while this daemon says a Linux program is recording from xdesk-mic. A connection is a recording - there is no flag
 * file and no `pactl subscribe` loop.
 *
 * Protocol (both sockets): 8-byte header, uint32 kind, uint32 param, then param bytes of payload. See README.md.
 *
 * Build: cc -std=gnu11 -O2 -Wall xdesk-audiod.c $(pkg-config --cflags --libs libpipewire-0.3) -o xdesk-audiod
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/latency-utils.h>
#include <spa/param/props.h>
#include <spa/pod/builder.h>

#define AUDIO_SOCK "/tmp/xdesk-audio.sock"
#define MIC_SOCK   "/tmp/xdesk-mic.sock"

#define RATE 48000
#define CHANNELS 2
#define PERIOD 256                     /* frames per period: 5.33 ms, one graph quantum */
#define FRAME_BYTES (CHANNELS * 2)
#define PERIOD_BYTES (PERIOD * FRAME_BYTES)
#define RING_BYTES (16 * PERIOD_BYTES) /* 85 ms of slack for a late loop: never the latency itself */
#define MIC_CHUNK (RATE / 100)         /* 10 ms of mono s16 */
#define MIC_RING_BYTES (RATE / 2)      /* 40 ms */

/* Daemon -> app */
enum { MSG_HELLO = 1, MSG_PCM = 2, MSG_MIC = 3, MSG_BYE = 4 };
/* App -> daemon */
enum { MSG_CREDIT = 1, MSG_LAT = 2, MSG_RESET = 3, MSG_ROUTE = 4 };

struct msg { uint32_t kind, param; };

/* A byte ring with one producer and one consumer, lock-free (uint64 counters, masked indexing). The size is a
 * multiple of PERIOD_BYTES, so a period never crosses the wrap. */
struct ring {
    uint8_t *data;
    uint32_t size;
    _Atomic uint64_t wr, rd;
};

static inline uint32_t ring_fill(const struct ring *r) { return (uint32_t)(r->wr - r->rd); }
static inline uint32_t ring_room(const struct ring *r) { return r->size - ring_fill(r); }
static inline uint8_t *ring_at(const struct ring *r, uint64_t pos) { return r->data + (pos % r->size); }

struct audiod {
    struct pw_main_loop *loop;
    struct pw_context *context;
    struct pw_core *core;
    struct spa_hook core_listener;
    struct pw_stream *sink, *source;
    struct spa_hook sink_listener, source_listener;
    int connected;                     /* the pipewire connection has been up once */

    int listen_fd, mic_listen_fd, wake_fd;
    struct spa_source *listen_src, *mic_listen_src, *mic_src, *wake_src, *timer_src, *kick_src;
    int app_fd, mic_fd;
    struct spa_source *app_src;
    int app_pollout;                   /* SPA_IO_OUT is only registered while a write came back EAGAIN */
    uint8_t rx[512];
    size_t rx_len;

    struct ring out;                   /* graph -> app: the sound */
    struct ring in;                    /* app -> graph: the microphone */
    _Atomic int64_t budget;            /* frames the app said it can take */
    int sink_streaming;                /* main loop only */
    _Atomic int trigger_pending;       /* cleared by the RT process callback */
    struct timespec trigger_at;        /* when the last trigger went out, to notice one that never arrived */

    /* Microphone demand: our source is only processed while something is linked to it and running, so a change in
     * the process count is exactly "a program records from xdesk-mic". */
    _Atomic unsigned long mic_cycles;
    unsigned long mic_cycles_seen;
    int source_streaming;              /* main loop only, gates the demand timer */
    int mic_on;                        /* what the source is doing now */
    int mic_reported;                  /* what this app has been told and took; -1: nothing yet */

    int64_t latency_us;                /* measured by the app, published on the node */
    int trace;
};

static void app_close(struct audiod *a);
static void pump(struct audiod *a);

static void trace(struct audiod *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void trace(struct audiod *a, const char *fmt, ...)
{
    if (!a->trace) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* A header, and the payload after it when there is one. In the daemon's direction a message without a payload
 * carries its value in param (MIC: 0 or 1) - a length must never be assumed, or the write is nine bytes from a
 * NULL pointer and fails with EFAULT while every caller believes it was sent. */
static int send_msg(int fd, uint32_t kind, uint32_t param, const void *payload)
{
    struct msg m = { kind, param };
    uint32_t len = payload ? param : 0;
    struct iovec iov[2] = { { &m, sizeof m }, { (void *)payload, len } };
    struct msghdr h = { .msg_iov = iov, .msg_iovlen = len ? 2 : 1 };
    for (;;) {
        ssize_t r = sendmsg(fd, &h, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r == (ssize_t)(sizeof m + len)) return 0;
        if (r >= 0) return -1;         /* a short write on a stream socket: the app is not behaving */
        if (errno == EINTR) continue;
        return -1;                     /* EAGAIN and a real error are the same here: the app is gone or stuck */
    }
}

/* ---- sockets -------------------------------------------------------------------------------------------- */

static int listen_socket(const char *path)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    unlink(path);
    mode_t old = umask(0);
    int r = bind(fd, (struct sockaddr *)&addr, sizeof addr);
    umask(old);
    if (r < 0 || listen(fd, 4) < 0) {
        close(fd);
        return -1;
    }
    /* The app is another user id: the FIFOs this replaces were 0666 for the same reason */
    chmod(path, 0666);
    return fd;
}

/* A connected app socket: a small send buffer, so a write that does not fit means the app is not reading and the
 * daemon stops producing instead of running ahead by a second of audio. */
static void tune_socket(int fd)
{
    int bufsize = 4 * PERIOD_BYTES;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufsize, sizeof bufsize);
}

static void mic_close(struct audiod *a)
{
    if (a->mic_src) {
        pw_loop_destroy_source(pw_main_loop_get_loop(a->loop), a->mic_src);
        a->mic_src = NULL;
    }
    if (a->mic_fd >= 0) {
        close(a->mic_fd);
        a->mic_fd = -1;
    }
    a->in.rd = a->in.wr = 0;
}

static void app_close(struct audiod *a)
{
    if (a->app_src) {
        pw_loop_destroy_source(pw_main_loop_get_loop(a->loop), a->app_src);
        a->app_src = NULL;
    }
    if (a->app_fd >= 0) {
        close(a->app_fd);
        a->app_fd = -1;
    }
    a->app_pollout = 0;
    a->rx_len = 0;
    a->trigger_pending = 0;
    atomic_store(&a->budget, 0);
    a->out.rd = a->out.wr = 0;
    a->mic_cycles_seen = atomic_load(&a->mic_cycles);
    a->mic_reported = -1;
}

/* ---- the graph ------------------------------------------------------------------------------------------ */

/* Publish how late the sound is: the app measured its own queue and the device, so this is not a guess. */
static void publish_latency(struct audiod *a)
{
    if (a->sink == NULL) return;
    uint8_t buf[256];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
    int64_t ns = (int64_t)a->latency_us * SPA_NSEC_PER_USEC;

    const struct spa_pod *params[2] = {
        spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props,
            SPA_PROP_latencyOffsetNsec, SPA_POD_Long(ns)),
        spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamProcessLatency, SPA_PARAM_ProcessLatency,
            SPA_PARAM_PROCESS_LATENCY_quantum, SPA_POD_Float(0.0f),
            SPA_PARAM_PROCESS_LATENCY_rate, SPA_POD_Int((int32_t)(a->latency_us * RATE / 1000000)),
            SPA_PARAM_PROCESS_LATENCY_ns, SPA_POD_Long(ns)),
    };
    int r1 = pw_stream_update_params(a->sink, params, 2);
    trace(a, "latency %" PRId64 " us published (%d)", a->latency_us, r1);
}

static void on_sink_process(void *userdata)
{
    struct audiod *a = userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(a->sink);
    if (b == NULL) return;
    struct spa_buffer *buf = b->buffer;
    struct spa_data *d = &buf->datas[0];
    uint32_t bytes = d->data ? (d->chunk->size & ~(uint32_t)(FRAME_BYTES - 1)) : 0;
    if (bytes == 0) {
        /* Nothing plays: silence, as a card with nothing to say. The app must still get its periods, or its
         * AudioTrack would starve and grow a buffer for a pause it is not having. */
        bytes = PERIOD_BYTES;
    }
    uint32_t nframes = bytes / FRAME_BYTES;

    a->trigger_pending = 0;
    /* The app's grants are the limit; never let the budget go negative on a cycle it did not ask for */
    int64_t left = atomic_fetch_sub(&a->budget, nframes) - nframes;
    if (left < 0) atomic_store(&a->budget, 0);

    if (a->app_fd >= 0 && ring_room(&a->out) >= bytes) {
        uint8_t *p = ring_at(&a->out, a->out.wr);
        uint32_t have = d->data ? d->chunk->size : 0;
        if (have > bytes) have = bytes;
        if (have) memcpy(p, (uint8_t *)d->data + d->chunk->offset, have);
        if (bytes > have) memset(p + have, 0, bytes - have);
        a->out.wr += bytes;
        uint64_t one = 1;
        ssize_t r = write(a->wake_fd, &one, sizeof one);
        (void)r;
    } else if (a->app_fd >= 0) {
        static int dropped;
        if ((dropped++ & 63) == 0) fprintf(stderr, "xdesk-audiod: ring full, dropped a period\n");
    }
    pw_stream_queue_buffer(a->sink, b);
}

static void on_source_process(void *userdata)
{
    struct audiod *a = userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(a->source);
    if (b == NULL) return;
    struct spa_buffer *buf = b->buffer;
    struct spa_data *d = &buf->datas[0];
    if (d->data == NULL) {
        pw_stream_queue_buffer(a->source, b);
        return;
    }
    uint32_t nframes = b->requested ? b->requested : PERIOD;
    uint32_t bytes = nframes * 2;             /* mono s16 */
    if (bytes > d->maxsize) bytes = d->maxsize & ~1u;
    atomic_fetch_add(&a->mic_cycles, 1);

    uint32_t have = ring_fill(&a->in);
    if (have > bytes) have = bytes;
    if (have) {
        /* Two copies at most: the ring wraps, a period does not have to */
        uint32_t first = a->in.size - (uint32_t)(a->in.rd % a->in.size);
        if (first > have) first = have;
        memcpy(d->data, ring_at(&a->in, a->in.rd), first);
        if (have > first) memcpy((uint8_t *)d->data + first, a->in.data, have - first);
        a->in.rd += have;
    }
    if (bytes > have) memset((uint8_t *)d->data + have, 0, bytes - have);  /* no phone, no samples: silence */

    d->chunk->offset = 0;
    d->chunk->size = bytes;
    d->chunk->stride = 2;
    pw_stream_queue_buffer(a->source, b);
}

static void on_sink_state(void *userdata, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    struct audiod *a = userdata;
    trace(a, "sink %s -> %s %s", pw_stream_state_as_string(old), pw_stream_state_as_string(state),
          error ? error : "");
    if (state == PW_STREAM_STATE_ERROR || (state == PW_STREAM_STATE_UNCONNECTED && a->connected))
        pw_main_loop_quit(a->loop);
    /* A paused sink can hold credits indefinitely. Only a running graph needs lost-trigger recovery.
     * Keep the credits across pauses and spend them immediately on resume, without waiting for a tick. */
    if (state != PW_STREAM_STATE_STREAMING && old != PW_STREAM_STATE_STREAMING) return;
    a->sink_streaming = state == PW_STREAM_STATE_STREAMING;
    struct timespec kick = { .tv_nsec = a->sink_streaming ? 10 * SPA_NSEC_PER_MSEC : 0 };
    pw_loop_update_timer(pw_main_loop_get_loop(a->loop), a->kick_src, &kick, &kick, false);
    a->trigger_pending = 0;
    pump(a);
}

static void on_source_state(void *userdata, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    struct audiod *a = userdata;
    trace(a, "source %s -> %s %s", pw_stream_state_as_string(old), pw_stream_state_as_string(state),
          error ? error : "");
    a->source_streaming = state == PW_STREAM_STATE_STREAMING;
    if (a->source_streaming) {
        /* Check after the first few graph cycles, then use the normal retry interval. */
        struct timespec first = { .tv_nsec = 20 * SPA_NSEC_PER_MSEC };
        struct timespec interval = { .tv_nsec = 250 * SPA_NSEC_PER_MSEC };
        pw_loop_update_timer(pw_main_loop_get_loop(a->loop), a->timer_src, &first, &interval, false);
    }
    /* On pause the last tick still needs to send MIC 0, even under backpressure. */
}

static const struct pw_stream_events sink_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_sink_state,
    .process = on_sink_process,
};

static const struct pw_stream_events source_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_source_state,
    .process = on_source_process,
};

static int make_sink(struct audiod *a)
{
    uint8_t buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
    const struct spa_pod *params[2];
    struct spa_audio_info_raw info = {
        .format = SPA_AUDIO_FORMAT_S16_LE, .rate = RATE, .channels = CHANNELS,
        .position = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR },
    };
    struct pw_properties *props = pw_properties_new(
        PW_KEY_NODE_NAME, "xdesk",
        PW_KEY_NODE_DESCRIPTION, "XDesk",
        PW_KEY_MEDIA_CLASS, "Audio/Sink",
        PW_KEY_NODE_LATENCY, "256/48000",
        PW_KEY_PRIORITY_SESSION, "2000",
        PW_KEY_NODE_VIRTUAL, "false",
        NULL);
    a->sink = pw_stream_new(a->core, "xdesk-audio", props);
    if (a->sink == NULL) return -1;
    pw_stream_add_listener(a->sink, &a->sink_listener, &sink_events, a);
    params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info);
    /* Two buffers of one period: what the graph hands us each cycle is exactly what goes on the socket */
    params[1] = spa_pod_builder_add_object(&b,
        SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(2, 2, 8),
        SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int(PERIOD_BYTES),
        SPA_PARAM_BUFFERS_stride, SPA_POD_Int(FRAME_BYTES));
    return pw_stream_connect(a->sink, PW_DIRECTION_INPUT, PW_ID_ANY,
                             PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS | PW_STREAM_FLAG_DRIVER,
                             params, 2);
}

static int make_source(struct audiod *a)
{
    uint8_t buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
    const struct spa_pod *params[2];
    struct spa_audio_info_raw info = {
        .format = SPA_AUDIO_FORMAT_S16_LE, .rate = RATE, .channels = 1,
        .position = { SPA_AUDIO_CHANNEL_MONO },
    };
    struct pw_properties *props = pw_properties_new(
        PW_KEY_NODE_NAME, "xdesk-mic",
        PW_KEY_NODE_DESCRIPTION, "Phone microphone",
        PW_KEY_MEDIA_CLASS, "Audio/Source",
        PW_KEY_NODE_LATENCY, "256/48000",
        PW_KEY_PRIORITY_SESSION, "2000",
        NULL);
    a->source = pw_stream_new(a->core, "xdesk-mic", props);
    if (a->source == NULL) return -1;
    pw_stream_add_listener(a->source, &a->source_listener, &source_events, a);
    params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info);
    params[1] = spa_pod_builder_add_object(&b,
        SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(2, 2, 8),
        SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int(PERIOD * 2),
        SPA_PARAM_BUFFERS_stride, SPA_POD_Int(2));
    return pw_stream_connect(a->source, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                             PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS,
                             params, 2);
}

/* ---- the app side --------------------------------------------------------------------------------------- */

static void app_io_mask(struct audiod *a, int pollout)
{
    if (a->app_src == NULL || pollout == a->app_pollout) return;
    a->app_pollout = pollout;
    pw_loop_update_io(pw_main_loop_get_loop(a->loop), a->app_src, SPA_IO_IN | (pollout ? SPA_IO_OUT : 0));
}

/* Hand the app what the ring holds, then ask the graph for the next period when the app granted room. */
static void pump(struct audiod *a)
{
    if (a->app_fd < 0) return;
    int blocked = 0;
    while (ring_fill(&a->out) >= PERIOD_BYTES) {
        int fd = a->app_fd;
        struct msg m = { MSG_PCM, PERIOD_BYTES };
        struct iovec iov[2] = { { &m, sizeof m }, { ring_at(&a->out, a->out.rd), PERIOD_BYTES } };
        struct msghdr h = { .msg_iov = iov, .msg_iovlen = 2 };
        ssize_t r = sendmsg(fd, &h, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r == (ssize_t)(sizeof m + PERIOD_BYTES)) {
            a->out.rd += PERIOD_BYTES;
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR)) {
            blocked = 1;
            break;
        }
        app_close(a);
        return;
    }
    app_io_mask(a, blocked);
    /* The microphone is state, not an event, and it goes out where the periods do: when the socket takes it.
     * LinuxMic ignores a state it already has; on_tick forgets a state the app has not acknowledged. */
    if (!blocked && a->mic_on != a->mic_reported)
        if (send_msg(a->app_fd, MSG_MIC, (uint32_t)a->mic_on, NULL) == 0) a->mic_reported = a->mic_on;
    if (!a->sink_streaming || a->trigger_pending || atomic_load(&a->budget) <= 0) return;
    if (ring_room(&a->out) < 2 * PERIOD_BYTES) return;
    if (!pw_stream_is_driving(a->sink)) {
        /* A trigger before the node is the graph's driver is lost; the state change asks again */
        a->trigger_pending = 0;
        trace(a, "not driving yet");
        return;
    }
    a->trigger_pending = 1;
    clock_gettime(CLOCK_MONOTONIC, &a->trigger_at);
    pw_stream_trigger_process(a->sink);
    trace(a, "trigger, budget %" PRId64 " frames, fill %u", atomic_load(&a->budget), ring_fill(&a->out));
}

static void handle_msg(struct audiod *a, uint32_t kind, uint32_t param, const char *payload)
{
    if (kind == MSG_CREDIT) {
        if (param > 0 && param < RATE) atomic_fetch_add(&a->budget, param);
        pump(a);
    } else if (kind == MSG_LAT) {
        a->latency_us = param;
        publish_latency(a);
    } else if (kind == MSG_RESET) {
        /* The app has a new AudioTrack: what was queued was for the old one */
        a->out.rd = a->out.wr = 0;
        atomic_store(&a->budget, 0);
        a->trigger_pending = 0;
        trace(a, "reset");
    } else if (kind == MSG_ROUTE && a->sink) {
        char desc[192], name[160];
        snprintf(name, sizeof name, "%.*s", (int)param, payload);
        if (name[0]) {
            snprintf(desc, sizeof desc, "XDesk (%.120s)", name);
            const struct spa_dict_item items[1] = { { PW_KEY_NODE_DESCRIPTION, desc } };
            pw_stream_update_properties(a->sink, &SPA_DICT_INIT_ARRAY(items));
            trace(a, "route %s", name);
        }
    }
}

/* The app's direction is the same 8-byte framing as ours: reassemble it from whatever the socket gave. */
static void on_app_input(struct audiod *a, const uint8_t *data, size_t len)
{
    if (len > 0) {
        if (a->rx_len + len > sizeof a->rx) a->rx_len = 0;   /* nonsense from a confused app: start over */
        size_t keep = sizeof a->rx - a->rx_len;
        size_t take = len < keep ? len : keep;
        memcpy(a->rx + a->rx_len, data, take);
        a->rx_len += take;
    }
    for (;;) {
        if (a->rx_len < sizeof(struct msg)) return;
        struct msg m;
        memcpy(&m, a->rx, sizeof m);
        /* Only ROUTE carries text; in the other kinds param is the value itself (frames, microseconds, 0/1) */
        uint32_t len = m.kind == MSG_ROUTE ? m.param : 0;
        if (len > sizeof a->rx - sizeof m) {
            a->rx_len = 0;
            return;
        }
        if (a->rx_len < sizeof m + len) return;
        handle_msg(a, m.kind, m.param, (const char *)a->rx + sizeof m);
        memmove(a->rx, a->rx + sizeof m + len, a->rx_len - sizeof m - len);
        a->rx_len -= sizeof m + len;
    }
}

static void on_app_io(void *userdata, int fd, uint32_t mask)
{
    struct audiod *a = userdata;
    if (mask & SPA_IO_OUT) pump(a);
    if (!(mask & (SPA_IO_IN | SPA_IO_HUP | SPA_IO_ERR))) return;

    for (;;) {
        char buf[512];
        ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) return;
            app_close(a);
            return;
        }
        if (n == 0) {                  /* the app is gone (session end, restart): wait for the next one */
            fprintf(stderr, "xdesk-audiod: app disconnected\n");
            app_close(a);
            return;
        }
        on_app_input(a, (const uint8_t *)buf, (size_t)n);
        if (a->app_fd < 0) return;
    }
}

static void on_app_accept(void *userdata, int fd, uint32_t mask)
{
    struct audiod *a = userdata;
    (void)mask;
    for (;;) {
        int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (c < 0) {
            if (errno == EINTR) continue;
            return;
        }
        /* One app at a time: a new connection replaces the old one (a restart, an old session's app) */
        if (a->app_fd >= 0) {
            send_msg(a->app_fd, MSG_BYE, 0, NULL);
            app_close(a);
        }
        tune_socket(c);
        a->app_fd = c;
        a->rx_len = 0;
        a->app_pollout = 0;
        atomic_store(&a->budget, 0);
        a->out.rd = a->out.wr = 0;
        a->trigger_pending = 0;
        /* Nothing has been said to this connection yet: pump() says the microphone's state as soon as the socket
         * takes it, so a program that was already recording when the app connected is not missed */
        a->mic_reported = -1;
        char hello[64];
        int n = snprintf(hello, sizeof hello, "XA1 %d %d s16le %d", RATE, CHANNELS, PERIOD);
        send_msg(c, MSG_HELLO, (uint32_t)n, hello);
        a->app_src = pw_loop_add_io(pw_main_loop_get_loop(a->loop), c, SPA_IO_IN, false, on_app_io, a);
        fprintf(stderr, "xdesk-audiod: app connected\n");
        pump(a);
    }
}

/* ---- the microphone ------------------------------------------------------------------------------------- */

static void on_mic_io(void *userdata, int fd, uint32_t mask)
{
    struct audiod *a = userdata;
    if (mask & (SPA_IO_HUP | SPA_IO_ERR)) {
        mic_close(a);
        return;
    }
    for (;;) {
        uint8_t buf[1024];
        uint32_t room = ring_room(&a->in);
        size_t want = sizeof buf < room ? sizeof buf : room;
        if (want == 0) return;         /* the graph is not taking it: back off, the socket keeps the rest */
        ssize_t n = recv(fd, buf, want, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) return;
            mic_close(a);
            return;
        }
        if (n == 0) {
            mic_close(a);
            return;
        }
        uint8_t *p = ring_at(&a->in, a->in.wr);
        uint32_t first = a->in.size - (uint32_t)(a->in.wr % a->in.size);
        if (first > (uint32_t)n) first = (uint32_t)n;
        memcpy(p, buf, first);
        if ((uint32_t)n > first) memcpy(a->in.data, buf + first, (size_t)n - first);
        a->in.wr += (uint64_t)n;
    }
}

static void on_mic_accept(void *userdata, int fd, uint32_t mask)
{
    struct audiod *a = userdata;
    (void)mask;
    for (;;) {
        int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (c < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (a->mic_fd >= 0) mic_close(a);
        int bufsize = 2 * MIC_CHUNK;
        setsockopt(c, SOL_SOCKET, SO_SNDBUF, &bufsize, sizeof bufsize);  /* the app's side of the same rule */
        a->mic_fd = c;
        a->mic_src = pw_loop_add_io(pw_main_loop_get_loop(a->loop), c, SPA_IO_IN, false, on_mic_io, a);
        fprintf(stderr, "xdesk-audiod: microphone connected\n");
    }
}

/* Streaming alone is not a request for the phone's microphone. Require a real process cycle too. */
static void on_tick(void *userdata, uint64_t expirations)
{
    struct audiod *a = userdata;
    (void)expirations;
    unsigned long cycles = atomic_load(&a->mic_cycles);
    int wanted = a->source_streaming && cycles != a->mic_cycles_seen;
    a->mic_cycles_seen = cycles;
    if (wanted != a->mic_on) {
        a->mic_on = wanted;
        fprintf(stderr, "xdesk-audiod: microphone %s\n", wanted ? "on" : "off");
        if (!wanted) mic_close(a);
    }
    /* The app's connection is the acknowledgement (a connection is a recording). While it is wanted and none came,
     * what the app was told is forgotten, so pump() asks again as soon as the socket takes a word: one request lost
     * to a full socket costs a quarter of a second, not the recording. */
    if (a->mic_on && a->mic_fd < 0) a->mic_reported = -1;
    pump(a);
    if (!a->source_streaming && (a->app_fd < 0 || a->mic_reported == 0)) {
        struct timespec off = {0};
        pw_loop_update_timer(pw_main_loop_get_loop(a->loop), a->timer_src, &off, &off, false);
    }
}

/* ---- events --------------------------------------------------------------------------------------------- */

static void on_wake(void *userdata, int fd, uint32_t mask)
{
    struct audiod *a = userdata;
    (void)mask;
    uint64_t v;
    while (read(fd, &v, sizeof v) == sizeof v) { }
    pump(a);
}

/* While streaming, 100 times a second: hand over what the graph made, and notice a trigger that never became a
 * cycle (the node was reconfigured, the app connected before the graph was running). Without it one lost trigger
 * would stop the sound for good. */
static void on_kick(void *userdata, uint64_t expirations)
{
    struct audiod *a = userdata;
    (void)expirations;
    if (a->trigger_pending) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long ms = (now.tv_sec - a->trigger_at.tv_sec) * 1000 + (now.tv_nsec - a->trigger_at.tv_nsec) / 1000000;
        if (ms > 100) a->trigger_pending = 0;
    }
    pump(a);
}

static void on_core_error(void *userdata, uint32_t id, int seq, int res, const char *message)
{
    struct audiod *a = userdata;
    (void)id;
    (void)seq;
    fprintf(stderr, "xdesk-audiod: core error %d: %s\n", res, message ? message : "");
    pw_main_loop_quit(a->loop);
}

static void on_core_done(void *userdata, uint32_t id, int seq)
{
    struct audiod *a = userdata;
    (void)id;
    (void)seq;
    if (a->connected) return;
    a->connected = 1;                  /* the first round trip: the graph is there */
    publish_latency(a);
}

static const struct pw_core_events core_events = {
    PW_VERSION_CORE_EVENTS,
    .error = on_core_error,
    .done = on_core_done,
};

int main(int argc, char *argv[])
{
    struct audiod a;
    memset(&a, 0, sizeof a);
    a.app_fd = a.mic_fd = a.wake_fd = -1;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-v")) a.trace = 1;

    a.out.size = RING_BYTES;
    a.out.data = calloc(1, RING_BYTES);
    a.in.size = MIC_RING_BYTES;
    a.in.data = calloc(1, MIC_RING_BYTES);
    if (!a.out.data || !a.in.data) return 1;

    signal(SIGPIPE, SIG_IGN);
    pw_init(&argc, &argv);

    a.loop = pw_main_loop_new(NULL);
    if (a.loop == NULL) return 1;
    a.context = pw_context_new(pw_main_loop_get_loop(a.loop), NULL, 0);
    if (a.context == NULL) return 1;
    a.core = pw_context_connect(a.context, NULL, 0);
    if (a.core == NULL) return 1;
    pw_core_add_listener(a.core, &a.core_listener, &core_events, &a);

    struct pw_loop *l = pw_main_loop_get_loop(a.loop);
    a.kick_src = pw_loop_add_timer(l, on_kick, &a);
    a.timer_src = pw_loop_add_timer(l, on_tick, &a);
    if (!a.kick_src || !a.timer_src || make_sink(&a) < 0 || make_source(&a) < 0) {
        fprintf(stderr, "xdesk-audiod: cannot create the streams\n");
        return 1;
    }

    a.listen_fd = listen_socket(AUDIO_SOCK);
    a.mic_listen_fd = listen_socket(MIC_SOCK);
    if (a.listen_fd < 0 || a.mic_listen_fd < 0) {
        fprintf(stderr, "xdesk-audiod: cannot listen on " AUDIO_SOCK ": %s\n", strerror(errno));
        return 1;
    }
    a.listen_src = pw_loop_add_io(l, a.listen_fd, SPA_IO_IN, false, on_app_accept, &a);
    a.mic_listen_src = pw_loop_add_io(l, a.mic_listen_fd, SPA_IO_IN, false, on_mic_accept, &a);

    a.wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    a.wake_src = pw_loop_add_io(l, a.wake_fd, SPA_IO_IN, false, on_wake, &a);

    fprintf(stderr, "xdesk-audiod: %d Hz, %d channels, period %d frames; %s and %s\n",
            RATE, CHANNELS, PERIOD, AUDIO_SOCK, MIC_SOCK);
    pw_main_loop_run(a.loop);

    app_close(&a);
    mic_close(&a);
    close(a.listen_fd);
    close(a.mic_listen_fd);
    close(a.wake_fd);
    unlink(AUDIO_SOCK);
    unlink(MIC_SOCK);
    pw_context_destroy(a.context);
    pw_main_loop_destroy(a.loop);
    pw_deinit();
    return 0;
}
