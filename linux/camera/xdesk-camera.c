/*
 * xdesk-camera: the phone's cameras as PipeWire cameras for the Ubuntu session (xdesk-session starts it after
 * PipeWire). Two Video/Source nodes, media.role Camera ("Phone back camera", "Phone front camera"), which the camera
 * portal shows to Chrome and Firefox and pw-v4l2 to V4L2 programs.
 *
 * The phone side is XDesk's LinuxCamera. It connects to /tmp/xdesk-camera.sock; while a consumer streams a node this
 * sends "start <cam> <width> <height> <format>" (format NV12, I420 or YUY2, as negotiated), when none does any more
 * "stop <cam>". XDesk answers with a memfd ("buf <cam> <bytes>", the descriptor attached) and one line per frame:
 * - "p <cam> <offset> <width> <height> <format>": the frame is ready at offset exactly as PipeWire's buffer wants it
 *   (rotated, fitted and converted on the phone's GPU; planes back to back, luma stride = width). Only copied here,
 *   and only when width, height and format are the ones negotiated now (else dropped: a frame from before a change).
 * - "f <cam> <offset> <width> <height> <rotation> <y-stride> <u-offset> <v-offset> <uv-stride> <uv-pixel-stride>":
 *   the camera's YUV 4:2:0 planes as Android gives them (any size, strides, interleaving: XDesk's fallback when its
 *   GPU path cannot, and all an XDesk older than the format word sends). Rotated, fitted (black bars when the aspect
 *   differs) and converted here, in the one copy into PipeWire's buffer.
 * An older XDesk reads only the three numbers of "start" and sends "f"; an older xdesk-camera names no format, and
 * XDesk then never sends it "p" (which it would ignore anyway). No frame data goes through the socket.
 *
 * Model: PipeWire's examples/video-src.c. Build: cc -O2 xdesk-camera.c $(pkg-config --cflags --libs libpipewire-0.3)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <pipewire/pipewire.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>

#define SOCK "/tmp/xdesk-camera.sock"

/* What Chrome and Firefox (libwebrtc) and pw-v4l2 take without conversion of their own; the first is the default */
static const struct { uint32_t w, h; } sizes[] = { { 1280, 720 }, { 640, 480 } };
static const uint32_t formats[] = { SPA_VIDEO_FORMAT_NV12, SPA_VIDEO_FORMAT_I420, SPA_VIDEO_FORMAT_YUY2 };

struct frame { long off, w, h, rot, ys, uo, vo, uvs, uvp; };

struct cam {
    const char *name, *desc, *prio;
    struct pw_stream *stream;
    struct spa_hook listener;
    struct spa_video_info_raw fmt;
    int have_fmt, streaming;
    uint8_t *shm;
    size_t shm_size;
    int pending;  /* 1: an "f" frame to convert, 2: a "p" frame to copy from poff */
    long poff;
    uint64_t seq;
    struct frame f;
    /* source offsets per output row (A) and column (B), luma and chroma; -1: black. Rebuilt when the geometry changes */
    struct frame key;
    uint32_t kw, kh, kfmt;
    int32_t *ay, *by, *ac, *bc;
    int ycontig;
};

static struct pw_main_loop *loop;
static int client = -1;
static char line[512];
static size_t line_len;
static int pending_fd = -1;
static struct spa_source *client_src;
static struct cam cams[2] = {
    { .name = "xdesk-camera-back", .desc = "Phone back camera", .prio = "1000" },
    { .name = "xdesk-camera-front", .desc = "Phone front camera", .prio = "1100" },  /* faces the user: the default */
};

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    /* A few bytes now and then: the socket buffer never fills. XDesk gone: the read side sees it */
    if (client >= 0 && n > 0) send(client, buf, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT);
}

static const char *fmt_name(uint32_t fmt)
{
    return fmt == SPA_VIDEO_FORMAT_NV12 ? "NV12" : fmt == SPA_VIDEO_FORMAT_I420 ? "I420"
        : fmt == SPA_VIDEO_FORMAT_YUY2 ? "YUY2" : "?";
}

static void ask(int i)
{
    struct cam *c = &cams[i];
    if (c->streaming && c->have_fmt)
        say("start %d %u %u %s\n", i, c->fmt.size.width, c->fmt.size.height, fmt_name(c->fmt.format));
    else say("stop %d\n", i);
}

static void drop_shm(struct cam *c)
{
    if (c->shm) munmap(c->shm, c->shm_size);
    c->shm = NULL;
    c->shm_size = 0;
    c->pending = 0;
}

/* ---- conversion ---- */

struct geom { long w, h, rot, rw, rh, ox, oy, cw, ch; };

static struct geom geometry(const struct frame *f, uint32_t W, uint32_t H)
{
    struct geom g = { .w = f->w, .h = f->h, .rot = f->rot };
    g.rw = f->rot % 180 ? f->h : f->w;
    g.rh = f->rot % 180 ? f->w : f->h;
    /* Fit the upright picture into W x H */
    if ((long long)W * g.rh <= (long long)H * g.rw) {
        g.cw = W;
        g.ch = (long)((long long)g.rh * W / g.rw);
    } else {
        g.ch = H;
        g.cw = (long)((long long)g.rw * H / g.rh);
    }
    if (g.cw < 1) g.cw = 1;
    if (g.ch < 1) g.ch = 1;
    g.ox = ((long)W - g.cw) / 2;
    g.oy = ((long)H - g.ch) / 2;
    return g;
}

/* For output luma row y (vertical) or column x: the source offset that row/column contributes, or -1 outside the
 * picture. sub 2: in a chroma plane. Rotation is clockwise: at 90 the source's left column becomes the top row. */
static int32_t part(const struct geom *g, long o, int vertical, int sub, long stride, long pix)
{
    long u, sx, sy;
    if (vertical) {
        if (o < g->oy || o >= g->oy + g->ch) return -1;
        u = (long)((long long)(o - g->oy) * g->rh / g->ch);  /* row in the upright picture */
        switch (g->rot) {
        case 0: sy = u; return (int32_t)(sy / sub * stride);
        case 180: sy = g->h - 1 - u; return (int32_t)(sy / sub * stride);
        case 90: sx = u; return (int32_t)(sx / sub * pix);
        default: sx = g->w - 1 - u; return (int32_t)(sx / sub * pix);
        }
    }
    if (o < g->ox || o >= g->ox + g->cw) return -1;
    u = (long)((long long)(o - g->ox) * g->rw / g->cw);  /* column in the upright picture */
    switch (g->rot) {
    case 0: sx = u; return (int32_t)(sx / sub * pix);
    case 180: sx = g->w - 1 - u; return (int32_t)(sx / sub * pix);
    case 90: sy = g->h - 1 - u; return (int32_t)(sy / sub * stride);
    default: sy = u; return (int32_t)(sy / sub * stride);
    }
}

static void plane(uint8_t *dst, long dstride, long dpix, long ow, long oh, const uint8_t *src,
                  const int32_t *a, const int32_t *b, int contig, uint8_t black)
{
    for (long y = 0; y < oh; y++) {
        uint8_t *d = dst + y * dstride;
        if (a[y] < 0) {
            for (long x = 0; x < ow; x++) d[x * dpix] = black;
            continue;
        }
        const uint8_t *s = src + a[y];
        if (contig) {
            memcpy(d, s + b[0], (size_t)ow);
            continue;
        }
        for (long x = 0; x < ow; x++) d[x * dpix] = b[x] < 0 ? black : s[b[x]];
    }
}

static int same(const struct frame *a, const struct frame *b)
{
    return a->w == b->w && a->h == b->h && a->rot == b->rot && a->ys == b->ys && a->uvs == b->uvs && a->uvp == b->uvp;
}

/* Writes the frame into dst (W x H, fmt); returns the luma stride, 0 when it cannot */
static long convert(struct cam *c, uint8_t *dst, uint32_t W, uint32_t H, uint32_t fmt)
{
    const struct frame *f = &c->f;
    int yuy2 = fmt == SPA_VIDEO_FORMAT_YUY2;
    long crows = yuy2 ? H : H / 2, ccols = W / 2;
    if (!c->ay || !same(&c->key, f) || c->kw != W || c->kh != H || c->kfmt != fmt) {
        struct geom g = geometry(f, W, H);
        free(c->ay); free(c->by); free(c->ac); free(c->bc);
        c->ay = malloc(H * sizeof(int32_t));
        c->by = malloc(W * sizeof(int32_t));
        c->ac = malloc(crows * sizeof(int32_t));
        c->bc = malloc(ccols * sizeof(int32_t));
        if (!c->ay || !c->by || !c->ac || !c->bc) {
            free(c->ay); free(c->by); free(c->ac); free(c->bc);
            c->ay = c->by = c->ac = c->bc = NULL;
            return 0;
        }
        for (long y = 0; y < H; y++) c->ay[y] = part(&g, y, 1, 1, f->ys, 1);
        for (long x = 0; x < W; x++) c->by[x] = part(&g, x, 0, 1, f->ys, 1);
        for (long y = 0; y < crows; y++) c->ac[y] = part(&g, yuy2 ? y : 2 * y, 1, 2, f->uvs, f->uvp);
        for (long x = 0; x < ccols; x++) c->bc[x] = part(&g, 2 * x, 0, 2, f->uvs, f->uvp);
        c->ycontig = !yuy2;
        for (long x = 1; x < W && c->ycontig; x++) c->ycontig = c->by[0] >= 0 && c->by[x] == c->by[0] + x;
        c->key = *f;
        c->kw = W; c->kh = H; c->kfmt = fmt;
    }
    const uint8_t *base = c->shm + f->off;
    const uint8_t *sy = base, *su = base + f->uo, *sv = base + f->vo;
    switch (fmt) {
    case SPA_VIDEO_FORMAT_NV12:
        plane(dst, W, 1, W, H, sy, c->ay, c->by, c->ycontig, 16);
        plane(dst + W * H, W, 2, ccols, crows, su, c->ac, c->bc, 0, 128);
        plane(dst + W * H + 1, W, 2, ccols, crows, sv, c->ac, c->bc, 0, 128);
        return W;
    case SPA_VIDEO_FORMAT_I420:
        plane(dst, W, 1, W, H, sy, c->ay, c->by, c->ycontig, 16);
        plane(dst + W * H, W / 2, 1, ccols, crows, su, c->ac, c->bc, 0, 128);
        plane(dst + W * H + W * H / 4, W / 2, 1, ccols, crows, sv, c->ac, c->bc, 0, 128);
        return W;
    case SPA_VIDEO_FORMAT_YUY2:
        plane(dst, W * 2, 2, W, H, sy, c->ay, c->by, 0, 16);
        plane(dst + 1, W * 2, 4, ccols, crows, su, c->ac, c->bc, 0, 128);
        plane(dst + 3, W * 2, 4, ccols, crows, sv, c->ac, c->bc, 0, 128);
        return W * 2;
    }
    return 0;
}

static size_t frame_size(uint32_t W, uint32_t H, uint32_t fmt)
{
    return fmt == SPA_VIDEO_FORMAT_YUY2 ? (size_t)W * H * 2 : (size_t)W * H * 3 / 2;
}

/* ---- PipeWire ---- */

static void on_process(void *data)
{
    struct cam *c = data;
    if (!c->pending || !c->have_fmt || !c->shm) return;
    struct pw_buffer *b = pw_stream_dequeue_buffer(c->stream);
    if (!b) return;  /* the consumer holds them all: this frame is skipped */
    int kind = c->pending;
    c->pending = 0;
    struct spa_data *d = &b->buffer->datas[0];
    uint32_t W = c->fmt.size.width, H = c->fmt.size.height;
    size_t size = frame_size(W, H, c->fmt.format);
    long stride = 0;
    if (d->data && d->maxsize >= size && kind == 2) {
        memcpy(d->data, c->shm + c->poff, size);
        stride = c->fmt.format == SPA_VIDEO_FORMAT_YUY2 ? W * 2 : W;
    } else if (d->data && d->maxsize >= size) {
        stride = convert(c, d->data, W, H, c->fmt.format);
    }
    d->chunk->offset = 0;
    d->chunk->size = stride ? (uint32_t)size : 0;
    d->chunk->stride = (int32_t)stride;
    /* A timestamp: pw-v4l2 gives V4L2 programs the graph's otherwise, the same for frames close together */
    struct spa_meta_header *h = spa_buffer_find_meta_data(b->buffer, SPA_META_Header, sizeof *h);
    if (h) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        h->pts = (int64_t)ts.tv_sec * SPA_NSEC_PER_SEC + ts.tv_nsec;
        h->flags = 0;
        h->offset = 0;
        h->seq = c->seq++;
        h->dts_offset = 0;
    }
    pw_stream_queue_buffer(c->stream, b);
}

static void on_state_changed(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    struct cam *c = data;
    (void)old;
    fprintf(stderr, "%s: %s%s%s\n", c->name, pw_stream_state_as_string(state), error ? " " : "", error ? error : "");
    int streaming = state == PW_STREAM_STATE_STREAMING;
    if (streaming == c->streaming) return;
    c->streaming = streaming;
    ask((int)(c - cams));
}

static void on_param_changed(void *data, uint32_t id, const struct spa_pod *param)
{
    struct cam *c = data;
    if (id != SPA_PARAM_Format) return;
    struct spa_video_info_raw old = c->fmt;
    int had = c->have_fmt;
    c->have_fmt = 0;
    if (param && spa_format_video_raw_parse(param, &c->fmt) >= 0 && c->fmt.size.width && c->fmt.size.height)
        c->have_fmt = 1;
    if (!c->have_fmt) return;
    uint32_t W = c->fmt.size.width, H = c->fmt.size.height;
    uint8_t buf[512];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
    const struct spa_pod *params[2];
    params[1] = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
        SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
        SPA_PARAM_META_size, SPA_POD_Int(sizeof(struct spa_meta_header)));
    params[0] = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int((int32_t)frame_size(W, H, c->fmt.format)),
        SPA_PARAM_BUFFERS_stride, SPA_POD_Int((int32_t)(c->fmt.format == SPA_VIDEO_FORMAT_YUY2 ? W * 2 : W)),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)));
    pw_stream_update_params(c->stream, params, 2);
    fprintf(stderr, "%s: %ux%u %s\n", c->name, W, H, fmt_name(c->fmt.format));
    /* Another size or format while streaming: XDesk picks the camera's size again, and makes frames in this format */
    if (c->streaming && (!had || old.size.width != W || old.size.height != H || old.format != c->fmt.format))
        ask((int)(c - cams));
}

static const struct pw_stream_events stream_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_state_changed,
    .param_changed = on_param_changed,
    .process = on_process,
};

/* ---- XDesk's connection ---- */

static int parse_frame(const char *s, int *cam, struct frame *f)
{
    return sscanf(s, "f %d %ld %ld %ld %ld %ld %ld %ld %ld %ld", cam, &f->off, &f->w, &f->h, &f->rot, &f->ys,
                  &f->uo, &f->vo, &f->uvs, &f->uvp) == 10;
}

/* The frame lies inside the memory XDesk gave: the planes are read without further checks */
static int frame_fits(const struct cam *c, const struct frame *f)
{
    if (f->w < 2 || f->h < 2 || f->w > 8192 || f->h > 8192 || f->rot % 90 || f->rot < 0 || f->rot > 270) return 0;
    if (f->off < 0 || f->uo < 0 || f->vo < 0 || f->ys < f->w || f->uvp < 1 || f->uvp > 2 || f->uvs < (f->w / 2) * f->uvp)
        return 0;
    long long y_end = f->off + (long long)(f->h - 1) * f->ys + f->w;
    long long c_end = (long long)(f->h / 2 - 1) * f->uvs + (long long)(f->w / 2 - 1) * f->uvp + 1;
    return y_end <= (long long)c->shm_size && f->off + f->uo + c_end <= (long long)c->shm_size
        && f->off + f->vo + c_end <= (long long)c->shm_size;
}

/* A "p" frame has the negotiated size and format and lies inside the memory XDesk gave */
static int packed_fits(const struct cam *c, long off, long w, long h, const char *fmt)
{
    return c->shm && c->have_fmt && w == (long)c->fmt.size.width && h == (long)c->fmt.size.height
        && !strcmp(fmt, fmt_name(c->fmt.format)) && off >= 0
        && (size_t)off <= c->shm_size
        && frame_size(c->fmt.size.width, c->fmt.size.height, c->fmt.format) <= c->shm_size - (size_t)off;
}

static void handle(const char *s)
{
    int i;
    long size, off, w, h;
    char fmt[8];
    struct frame f;
    if (parse_frame(s, &i, &f)) {
        if (i < 0 || i > 1 || !cams[i].shm || !frame_fits(&cams[i], &f)) return;
        cams[i].f = f;
        cams[i].pending = 1;
        pw_stream_trigger_process(cams[i].stream);
    } else if (sscanf(s, "p %d %ld %ld %ld %7s", &i, &off, &w, &h, fmt) == 5) {
        if (i < 0 || i > 1 || !packed_fits(&cams[i], off, w, h, fmt)) return;
        cams[i].poff = off;
        cams[i].pending = 2;
        pw_stream_trigger_process(cams[i].stream);
    } else if (sscanf(s, "buf %d %ld", &i, &size) == 2 && i >= 0 && i <= 1 && size > 0 && pending_fd >= 0) {
        drop_shm(&cams[i]);
        void *p = mmap(NULL, (size_t)size, PROT_READ, MAP_SHARED, pending_fd, 0);
        if (p != MAP_FAILED) {
            cams[i].shm = p;
            cams[i].shm_size = (size_t)size;
        } else {
            fprintf(stderr, "mmap: %s\n", strerror(errno));
        }
    }
    if (s[0] == 'b' && pending_fd >= 0) {
        close(pending_fd);
        pending_fd = -1;
    }
}

static void disconnect(void)
{
    pw_loop_destroy_source(pw_main_loop_get_loop(loop), client_src);
    client_src = NULL;
    close(client);
    client = -1;
    line_len = 0;
    if (pending_fd >= 0) close(pending_fd);
    pending_fd = -1;
    for (int i = 0; i < 2; i++) drop_shm(&cams[i]);
    fprintf(stderr, "XDesk disconnected\n");
}

static void on_client(void *data, int fd, uint32_t mask)
{
    (void)data;
    char buf[4096];
    char ctl[CMSG_SPACE(sizeof(int) * 4)];
    struct iovec iov = { buf, sizeof buf };
    struct msghdr m = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof ctl };
    ssize_t n = (mask & SPA_IO_IN) ? recvmsg(fd, &m, MSG_CMSG_CLOEXEC | MSG_DONTWAIT) : 0;
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) {
        disconnect();
        return;
    }
    for (struct cmsghdr *h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h)) {
        if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS) continue;
        int k = (int)((h->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        for (int j = 0; j < k; j++) {
            int got;
            memcpy(&got, CMSG_DATA(h) + j * sizeof(int), sizeof got);
            if (pending_fd >= 0) close(pending_fd);  /* one "buf" line per descriptor; an unclaimed one goes */
            pending_fd = got;
        }
    }
    for (ssize_t j = 0; j < n; j++) {
        if (buf[j] != '\n') {
            if (line_len < sizeof line - 1) line[line_len++] = buf[j];
            continue;
        }
        line[line_len] = 0;
        line_len = 0;
        handle(line);
    }
}

static void on_accept(void *data, int fd, uint32_t mask)
{
    (void)data; (void)mask;
    int c = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
    if (c < 0) return;
    if (client >= 0) disconnect();  /* a new XDesk process replaces the old one */
    client = c;
    client_src = pw_loop_add_io(pw_main_loop_get_loop(loop), c, SPA_IO_IN | SPA_IO_HUP | SPA_IO_ERR, false,
                                on_client, NULL);
    fprintf(stderr, "XDesk connected\n");
    for (int i = 0; i < 2; i++) ask(i);
}

static void on_core_error(void *data, uint32_t id, int seq, int res, const char *message)
{
    (void)data; (void)seq;
    fprintf(stderr, "pipewire: %s\n", message);
    if (id == PW_ID_CORE && res == -EPIPE) pw_main_loop_quit(loop);  /* PipeWire went away: so do we */
}

static const struct pw_core_events core_events = { PW_VERSION_CORE_EVENTS, .error = on_core_error };

static void on_signal(void *data, int sig)
{
    (void)data; (void)sig;
    pw_main_loop_quit(loop);
}

int main(int argc, char **argv)
{
    pw_init(&argc, &argv);
    loop = pw_main_loop_new(NULL);
    struct pw_loop *l = pw_main_loop_get_loop(loop);
    pw_loop_add_signal(l, SIGINT, on_signal, NULL);
    pw_loop_add_signal(l, SIGTERM, on_signal, NULL);
    struct pw_context *ctx = pw_context_new(l, NULL, 0);
    struct pw_core *core = ctx ? pw_context_connect(ctx, NULL, 0) : NULL;
    if (!core) {
        fprintf(stderr, "no PipeWire: %s\n", strerror(errno));
        return 1;
    }
    struct spa_hook core_listener;
    pw_core_add_listener(core, &core_listener, &core_events, NULL);

    const char *path = argc > 1 ? argv[1] : SOCK;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    unlink(path);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) < 0 || listen(s, 2) < 0) {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return 1;
    }
    pw_loop_add_io(l, s, SPA_IO_IN, false, on_accept, NULL);

    uint8_t buf[4096];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
    const struct spa_pod *params[SPA_N_ELEMENTS(sizes) * SPA_N_ELEMENTS(formats)];
    uint32_t n = 0;
    /* Fixed values, one per combination: what libwebrtc's camera enumeration and pw-v4l2 read best */
    for (size_t i = 0; i < SPA_N_ELEMENTS(sizes); i++)
        for (size_t j = 0; j < SPA_N_ELEMENTS(formats); j++)
            params[n++] = spa_pod_builder_add_object(&b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format, SPA_POD_Id(formats[j]),
                SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&SPA_RECTANGLE(sizes[i].w, sizes[i].h)),
                SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&SPA_FRACTION(30, 1)));

    for (int i = 0; i < 2; i++) {
        struct cam *c = &cams[i];
        c->stream = pw_stream_new(core, c->desc, pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Camera",
            PW_KEY_MEDIA_CLASS, "Video/Source", PW_KEY_NODE_NAME, c->name, PW_KEY_NODE_DESCRIPTION, c->desc,
            PW_KEY_PRIORITY_SESSION, c->prio, NULL));
        pw_stream_add_listener(c->stream, &c->listener, &stream_events, c);
        if (pw_stream_connect(c->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                              PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_MAP_BUFFERS, params, n) < 0) {
            fprintf(stderr, "%s: cannot connect\n", c->name);
            return 1;
        }
    }
    struct stat mine = { 0 }, now;
    stat(path, &mine);
    pw_main_loop_run(loop);
    /* Only our own socket: a newer publisher may have taken the path while this one was still going away */
    if (stat(path, &now) == 0 && now.st_ino == mine.st_ino && now.st_dev == mine.st_dev) unlink(path);
    return 0;
}
