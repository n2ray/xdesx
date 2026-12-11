/*
 * xdesx-camera: the phone's cameras as V4L2 capture devices for the Ubuntu session.
 *
 * The programs in the session open /dev/video0 and up and talk V4L2 to them (Chrome, Firefox, OBS, cheese,
 * ffmpeg -f v4l2), with no flag of their own. Burrow, the container runtime, makes those nodes look like devices
 * and hands every V4L2 ioctl of theirs here, over /tmp/xdesx-video.sock: this program is where V4L2 is answered -
 * which cameras the phone has, their names, formats and sizes, and the buffers a program streams into.
 *
 *   Burrow --RPC-- this --the app's socket-- xdesx (LinuxCamera.java) -- Android's cameras
 *
 * The app owns the cameras: it enumerates them (CameraManager), opens one only while a program streams it, and
 * sends frames. Its protocol, over /tmp/xdesx-camera.sock, which xdesx connects to:
 *   "cameras <n>"                the cameras the phone has now; then, for each (a reconnected app, or a camera
 *   "cam <i> <w>x<h>,... <name>" plugged in or out, sends the whole inventory again): node number, the sizes the
 *                                camera can give, and its name
 *   "start <i> <w> <h> <format>" a program streams node i: open the camera at about this size; frames of exactly
 *                                this size and format from now on
 *   "stop <i>"                   no program streams it any more: close the camera
 *   "buf <i> <bytes>"            (a memfd comes along) the ring the app writes frames into, 3 slots
 *   "p <i> <off> <w> <h> <fmt>"  the frame at <off> is ready as the guest wants it - rotated, fitted and converted
 *                                on the phone's GPU: only copied here
 *   "f <i> <off> <w> <h> <rot> <y-stride> <u-offset> <v-offset> <uv-stride> <uv-pixel-stride>"
 *                                the camera's YUV 4:2:0 planes as Android gives them (the app's fallback when its
 *                                GPU cannot): rotated, fitted and converted here, in the one copy into the buffer
 * A format is NV12 or YUY2 (V4L2's NV12 and YUYV), the two a browser takes without converting.
 *
 * A program's descriptor is a memfd, the buffer ring of its device (named xdesx-video-<session>): Burrow answers
 * open() with it, so mmap() and poll() are the kernel's own. The ring is filled here, in the order the program
 * queued its buffers, and a VIDIOC_DQBUF that finds none waits - that is where a program waits for a frame, as it
 * would with a camera. No frame is asked for while no program streams: the camera stays off, as the battery wants.
 *
 * A session lives as long as the program's descriptor does: while another open needs the room, the ones whose ring is
 * nowhere in the session's /proc are let go (reap()). A browser's enumeration opens every camera and closes it again
 * on every pass, and its own S_FMT/STREAMON must never answer for a camera another program is looking at.
 *
 * Usage: xdesx-camera [DIRECTORY]      (both sockets are made there; default /tmp)
 * Build: cc -O2 -Wall -o xdesx-camera xdesx-camera.c
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define SOCK_APP "xdesx-camera.sock"
#define SOCK_VIDEO "xdesx-video.sock"
#define RING "xdesx-video-" /* a session's ring: the memfd Burrow answers a program's open() with, named by its session */
#define UDEV_DATA "/run/udev/data" /* where libudev looks a device's properties up */
#define MAX_CAMS 16
#define MAX_SIZES 24
#define MAX_SESSIONS 32
#define MAX_BUFS 8
#define MAX_IOCTL 256 /* what Burrow's requests carry: struct v4l2_format is 208 */

/* Burrow's requests; src/video.c has the same three. */
enum { OPEN = 1, IOCTL = 2, COUNT = 3 };

struct request {
    uint32_t command, number, code, length; /* the node for OPEN, the session for IOCTL */
};

struct reply {
    int32_t result;
    uint32_t length;
};

struct size {
    uint32_t width, height;
};

/* One "f" frame: the app's planes as Android gave them */
struct frame {
    long offset, width, height, rotation, y_stride, u_offset, v_offset, uv_stride, uv_pixel;
};

struct camera {
    char name[64];
    struct size sizes[MAX_SIZES];
    int count;
    int ring;        /* the app's memfd, -1 if it has sent none */
    uint8_t *frames; /* and its mapping */
    size_t frames_size;
};

/* Free, queued (the device may fill it) or done (filled, waiting for DQBUF). */
enum { FREE, QUEUED, DONE };

struct session {
    int id, node, ring, streaming, pending, buffers, held; /* held: a program still has the ring (reap) */
    uint32_t width, height, format;
    uint32_t sequence; /* the frame count a DQBUF answers with: only grows, as a camera's does */
    size_t length; /* sizeimage: one frame */
    size_t slot;   /* one buffer of the ring: the frame, rounded up to a page, since mmap() wants offsets that are */
    uint8_t *base;
    size_t base_size;
    int state[MAX_BUFS];
    int queue[MAX_BUFS], queued_head, queued_count; /* in the order the program queued them */
    int done[MAX_BUFS], done_head, done_count;
    struct frame frame, key; /* the app's last frame, and what the conversion is keyed by */
    uint32_t key_width, key_height, key_format;
    int32_t *row_y, *column_y, *row_uv, *column_uv;
    int y_contiguous;
};

static struct camera cameras[MAX_CAMS];
static int camera_count;
static struct session sessions[MAX_SESSIONS];
static int next_id = 1;

static int app = -1; /* xdesx's connection, -1 if none */
static char line[1024];
static size_t line_length;
static int pending_fd = -1;
static int published; /* the nodes whose udev data are written */

/* What this device tells the app: which camera a program just started or stopped. The service's own log says it too -
 * it is where a session's terminal can read it, since the app's log is the phone's. */
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    /* A few bytes now and then: the socket buffer never fills. xdesx gone: its read side sees it */
    if (app >= 0 && n > 0) send(app, buf, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n > 0) {
        fputs(buf, stderr);
        fflush(stderr);
    }
}

static const char *format_name(uint32_t format)
{
    return format == V4L2_PIX_FMT_NV12 ? "NV12" : "YUY2";
}

static uint32_t format_of(const char *name)
{
    return !strcmp(name, "YUY2") ? V4L2_PIX_FMT_YUYV : V4L2_PIX_FMT_NV12;
}

static size_t frame_size(uint32_t width, uint32_t height, uint32_t format)
{
    return format == V4L2_PIX_FMT_YUYV ? (size_t)width * height * 2 : (size_t)width * height * 3 / 2;
}

/* A format as this device hands it over: the size and the format it carries, and the line and frame lengths that
 * follow from them. */
static void fill_pix(struct v4l2_format *f, unsigned width, unsigned height, uint32_t format)
{
    f->fmt.pix.width = width;
    f->fmt.pix.height = height;
    f->fmt.pix.pixelformat = format;
    f->fmt.pix.field = V4L2_FIELD_NONE;
    f->fmt.pix.bytesperline = width * (format == V4L2_PIX_FMT_YUYV ? 2 : 1);
    f->fmt.pix.sizeimage = (uint32_t)frame_size(width, height, format);
    f->fmt.pix.colorspace = V4L2_COLORSPACE_JPEG;
    f->fmt.pix.priv = 0;
}

/* One buffer of the ring: the frame, rounded up to a page, since mmap() takes page-aligned offsets */
static size_t slot_size(uint32_t width, uint32_t height, uint32_t format)
{
    return (frame_size(width, height, format) + 4095) & ~(size_t)4095;
}

static struct session *session_by_id(int id)
{
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (sessions[i].id && sessions[i].id == id) return &sessions[i];
    return NULL;
}

static struct session *streaming_on(int node)
{
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (sessions[i].id && sessions[i].node == node && sessions[i].streaming) return &sessions[i];
    return NULL;
}

/* ---- the app's planes into a buffer ---- */

struct geom {
    long width, height, rotation, upright_width, upright_height, x, y, width_fit, height_fit;
};

static struct geom geometry(const struct frame *f, uint32_t width, uint32_t height)
{
    struct geom g = {.width = f->width, .height = f->height, .rotation = f->rotation};
    g.upright_width = f->rotation % 180 ? f->height : f->width;
    g.upright_height = f->rotation % 180 ? f->width : f->height;
    /* Fit the upright picture into width x height */
    if ((long long)width * g.upright_height <= (long long)height * g.upright_width) {
        g.width_fit = width;
        g.height_fit = (long)((long long)g.upright_height * width / g.upright_width);
    } else {
        g.height_fit = height;
        g.width_fit = (long)((long long)g.upright_width * height / g.upright_height);
    }
    if (g.width_fit < 1) g.width_fit = 1;
    if (g.height_fit < 1) g.height_fit = 1;
    g.x = ((long)width - g.width_fit) / 2;
    g.y = ((long)height - g.height_fit) / 2;
    return g;
}

/* For output luma row y (vertical) or column x: the source offset that row/column contributes, or -1 outside the
 * picture. sub 2: in a chroma plane. Rotation is clockwise: at 90 the source's left column becomes the top row. */
static int32_t part(const struct geom *g, long o, int vertical, int sub, long stride, long pixel)
{
    long u, sx, sy;
    if (vertical) {
        if (o < g->y || o >= g->y + g->height_fit) return -1;
        u = (long)((long long)(o - g->y) * g->upright_height / g->height_fit); /* row in the upright picture */
        switch (g->rotation) {
        case 0: sy = u; return (int32_t)(sy / sub * stride);
        case 180: sy = g->height - 1 - u; return (int32_t)(sy / sub * stride);
        case 90: sx = u; return (int32_t)(sx / sub * pixel);
        default: sx = g->width - 1 - u; return (int32_t)(sx / sub * pixel);
        }
    }
    if (o < g->x || o >= g->x + g->width_fit) return -1;
    u = (long)((long long)(o - g->x) * g->upright_width / g->width_fit); /* column in the upright picture */
    switch (g->rotation) {
    case 0: sx = u; return (int32_t)(sx / sub * pixel);
    case 180: sx = g->width - 1 - u; return (int32_t)(sx / sub * pixel);
    case 90: sy = g->height - 1 - u; return (int32_t)(sy / sub * stride);
    default: sy = u; return (int32_t)(sy / sub * stride);
    }
}

static void plane(uint8_t *to, long to_stride, long to_pixel, long width, long height, const uint8_t *from,
                  const int32_t *rows, const int32_t *columns, int contiguous, uint8_t black)
{
    for (long y = 0; y < height; y++) {
        uint8_t *d = to + y * to_stride;
        if (rows[y] < 0) {
            for (long x = 0; x < width; x++) d[x * to_pixel] = black;
            continue;
        }
        const uint8_t *s = from + rows[y];
        if (contiguous) {
            memcpy(d, s + columns[0], (size_t)width);
            continue;
        }
        for (long x = 0; x < width; x++) d[x * to_pixel] = columns[x] < 0 ? black : s[columns[x]];
    }
}

static int same_frame(const struct frame *a, const struct frame *b)
{
    return a->width == b->width && a->height == b->height && a->rotation == b->rotation &&
           a->y_stride == b->y_stride && a->uv_stride == b->uv_stride && a->uv_pixel == b->uv_pixel;
}

/* The camera's planes written into @to (width x height, @format); 0 when it cannot */
static int convert(struct session *s, const struct camera *c, uint8_t *to, uint32_t width, uint32_t height,
                   uint32_t format)
{
    const struct frame *f = &s->frame;
    int yuyv = format == V4L2_PIX_FMT_YUYV;
    long chroma_rows = yuyv ? height : height / 2, chroma_columns = width / 2;
    if (!s->row_y || !same_frame(&s->key, f) || s->key_width != width || s->key_height != height ||
        s->key_format != format) {
        struct geom g = geometry(f, width, height);
        free(s->row_y);
        free(s->column_y);
        free(s->row_uv);
        free(s->column_uv);
        s->row_y = malloc(height * sizeof(int32_t));
        s->column_y = malloc(width * sizeof(int32_t));
        s->row_uv = malloc(chroma_rows * sizeof(int32_t));
        s->column_uv = malloc(chroma_columns * sizeof(int32_t));
        if (!s->row_y || !s->column_y || !s->row_uv || !s->column_uv) {
            free(s->row_y);
            free(s->column_y);
            free(s->row_uv);
            free(s->column_uv);
            s->row_y = s->column_y = s->row_uv = s->column_uv = NULL;
            return 0;
        }
        for (long y = 0; y < height; y++) s->row_y[y] = part(&g, y, 1, 1, f->y_stride, 1);
        for (long x = 0; x < width; x++) s->column_y[x] = part(&g, x, 0, 1, f->y_stride, 1);
        for (long y = 0; y < chroma_rows; y++)
            s->row_uv[y] = part(&g, yuyv ? y : 2 * y, 1, 2, f->uv_stride, f->uv_pixel);
        for (long x = 0; x < chroma_columns; x++) s->column_uv[x] = part(&g, 2 * x, 0, 2, f->uv_stride, f->uv_pixel);
        s->y_contiguous = !yuyv;
        for (long x = 1; x < width && s->y_contiguous; x++)
            s->y_contiguous = s->column_y[0] >= 0 && s->column_y[x] == s->column_y[0] + x;
        s->key = *f;
        s->key_width = width;
        s->key_height = height;
        s->key_format = format;
    }
    const uint8_t *base = c->frames + f->offset;
    const uint8_t *y = base, *u = base + f->u_offset, *v = base + f->v_offset;
    if (yuyv) {
        plane(to, width * 2, 2, width, height, y, s->row_y, s->column_y, 0, 16);
        plane(to + 1, width * 2, 4, chroma_columns, chroma_rows, u, s->row_uv, s->column_uv, 0, 128);
        plane(to + 3, width * 2, 4, chroma_columns, chroma_rows, v, s->row_uv, s->column_uv, 0, 128);
        return 1;
    }
    plane(to, width, 1, width, height, y, s->row_y, s->column_y, s->y_contiguous, 16);
    plane(to + (size_t)width * height, width, 2, chroma_columns, chroma_rows, u, s->row_uv, s->column_uv, 0, 128);
    plane(to + (size_t)width * height + 1, width, 2, chroma_columns, chroma_rows, v, s->row_uv, s->column_uv, 0, 128);
    return 1;
}

/* ---- the ring ---- */

/* The session's memfd: empty at first - it is the descriptor the guest holds, and REQBUFS gives it its size. */
static int ring_make(struct session *s)
{
    if (s->base) munmap(s->base, s->base_size);
    s->base = NULL;
    s->base_size = 0;
    if (s->ring >= 0) close(s->ring);
    char name[32];
    snprintf(name, sizeof name, RING "%d", s->id);
    s->ring = memfd_create(name, MFD_CLOEXEC);
    return s->ring;
}

/* @buffers buffers of the session's format, and the states that go with them */
static int ring_size(struct session *s, int buffers)
{
    s->buffers = buffers > MAX_BUFS ? MAX_BUFS : buffers;
    s->length = frame_size(s->width, s->height, s->format);
    s->slot = slot_size(s->width, s->height, s->format);
    s->queued_head = s->queued_count = 0;
    s->done_head = s->done_count = 0;
    for (int i = 0; i < MAX_BUFS; i++) s->state[i] = FREE;
    if (s->base) munmap(s->base, s->base_size);
    s->base = NULL;
    s->base_size = 0;
    if (s->buffers <= 0) return 0;
    if (s->ring < 0 && ring_make(s) < 0) return -ENOMEM;
    size_t size = (size_t)s->buffers * s->slot;
    if (ftruncate(s->ring, (off_t)size) < 0) return -ENOMEM;
    s->base = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, s->ring, 0);
    s->base_size = size;
    if (s->base == MAP_FAILED) {
        s->base = NULL;
        s->base_size = 0;
        return -ENOMEM;
    }
    return 0;
}

static int take_queued(struct session *s)
{
    if (!s->queued_count) return -1;
    int i = s->queue[s->queued_head];
    s->queued_head = (s->queued_head + 1) % MAX_BUFS;
    s->queued_count--;
    return i;
}

static void push_done(struct session *s, int i)
{
    s->state[i] = DONE;
    s->done[(s->done_head + s->done_count) % MAX_BUFS] = i;
    s->done_count++;
}

/* The frame in @s's ring slot @i, as a DQBUF answers it: when it came, and which one it is. A program that records
 * frames builds the file's timing out of these (ffmpeg's v4l2 input reads the timestamp, and with every frame at
 * zero it takes them all for the first one and drops the rest), and every camera's device fills them: the kernel's
 * monotonic clock, said in the flag, and a count that only grows. */
static void fill_buffer(struct v4l2_buffer *b, struct session *s, int i)
{
    memset(b, 0, sizeof *b);
    b->index = (uint32_t)i;
    b->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b->bytesused = (uint32_t)s->length;
    b->memory = V4L2_MEMORY_MMAP;
    b->m.offset = (uint32_t)((size_t)i * s->slot);
    b->length = (uint32_t)s->slot;
    b->field = V4L2_FIELD_NONE;
    b->sequence = s->sequence++;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    b->timestamp.tv_sec = now.tv_sec;
    b->timestamp.tv_usec = now.tv_nsec / 1000;
    b->flags = V4L2_BUF_FLAG_MAPPED | V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
}

/* ---- Burrow's requests ---- */

static void respond(int fd, int32_t result, const void *data, uint32_t length, int passed)
{
    struct reply r = {result, length};
    struct iovec iov[2] = {{&r, sizeof r}, {(void *)data, length}};
    struct msghdr m = {0, 0, iov, length ? 2 : 1, NULL, 0, 0};
    char control[CMSG_SPACE(sizeof(int))];
    if (passed >= 0) {
        memset(control, 0, sizeof control);
        m.msg_control = control;
        m.msg_controllen = sizeof control;
        struct cmsghdr *h = CMSG_FIRSTHDR(&m);
        h->cmsg_level = SOL_SOCKET;
        h->cmsg_type = SCM_RIGHTS;
        h->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(h), &passed, sizeof passed);
    }
    while (sendmsg(fd, &m, MSG_NOSIGNAL) < 0 && errno == EINTR) {}
}

/* The frame in @s's ring slot @i: a DQBUF waiting for one is answered now, with it */
static void frame_ready(struct session *s, int i)
{
    if (s->pending >= 0) {
        struct v4l2_buffer b;
        fill_buffer(&b, s, i);
        respond(s->pending, 0, &b, sizeof b, -1);
        s->pending = -1;
        s->state[i] = FREE;
        return;
    }
    push_done(s, i);
}

/* A frame of camera @node, as the app sent it (@packed: ready to copy), into the oldest buffer queued */
static void frame_arrived(int node, int packed)
{
    struct camera *c = &cameras[node];
    struct session *s = streaming_on(node);
    if (!s || !c->frames) return;
    int i = take_queued(s);
    if (i < 0) return; /* every buffer is the program's: this frame is dropped, as a camera's would be */
    uint8_t *to = s->base + (size_t)i * s->slot;
    if (packed) {
        memcpy(to, c->frames + s->frame.offset, s->length);
    } else if (!convert(s, c, to, s->width, s->height, s->format)) {
        s->queue[(s->queued_head + s->queued_count) % MAX_BUFS] = i; /* not filled: still queued */
        s->queued_count++;
        return;
    }
    frame_ready(s, i);
}

/* Answers @cmd for @s; @*reply is the payload to send back. -EINVAL for a command this device has not. */
static int32_t answer(struct session *s, uint32_t cmd, uint8_t *p, uint32_t length, uint32_t *reply)
{
    struct camera *c = &cameras[s->node];
    *reply = 0;
    switch (cmd) {
    case VIDIOC_QUERYCAP: {
        if (length != sizeof(struct v4l2_capability)) return -EINVAL;
        struct v4l2_capability *cap = (void *)p;
        memset(cap, 0, sizeof *cap);
        snprintf((char *)cap->driver, sizeof cap->driver, "xdesx");
        snprintf((char *)cap->card, sizeof cap->card, "%s", c->name);
        snprintf((char *)cap->bus_info, sizeof cap->bus_info, "xdesx:%d", s->node);
        cap->version = 6 << 16; /* 6.0.0: what libv4l's and v4l2-ctl's checks read */
        cap->capabilities = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING | V4L2_CAP_DEVICE_CAPS;
        cap->device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
        *reply = length;
        return 0;
    }
    case VIDIOC_ENUM_FMT: {
        if (length != sizeof(struct v4l2_fmtdesc)) return -EINVAL;
        struct v4l2_fmtdesc *d = (void *)p;
        if (d->type != V4L2_BUF_TYPE_VIDEO_CAPTURE || d->index > 1) return -EINVAL;
        d->flags = 0;
        d->pixelformat = d->index ? V4L2_PIX_FMT_YUYV : V4L2_PIX_FMT_NV12;
        snprintf((char *)d->description, sizeof d->description, "%s", format_name(d->pixelformat));
        *reply = length;
        return 0;
    }
    case VIDIOC_G_FMT: {
        if (length != sizeof(struct v4l2_format)) return -EINVAL;
        struct v4l2_format *f = (void *)p;
        if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) return -EINVAL;
        fill_pix(f, s->width, s->height, s->format);
        *reply = length;
        return 0;
    }
    case VIDIOC_S_FMT:
    case VIDIOC_TRY_FMT: {
        /* The app fits whatever a program asks for into the size it names, so any size this device can carry is one
         * it has; what ENUM_FRAMESIZES lists is the camera's own. A format it does not carry is refused, not
         * substituted: a program that asks what the device can do (Firefox builds its whole list of sizes out of
         * TRY_FMT, and reads a substituted format as one the camera has) would then ask to stream a format that
         * never comes. And the answer is the request as it would be applied - the session's own format is G_FMT's,
         * so asking about 640x480 here says 640x480, not whatever a stream is set to now. */
        if (length != sizeof(struct v4l2_format)) return -EINVAL;
        struct v4l2_format *f = (void *)p;
        if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) return -EINVAL;
        uint32_t format = f->fmt.pix.pixelformat;
        if (format != V4L2_PIX_FMT_NV12 && format != V4L2_PIX_FMT_YUYV) return -EINVAL;
        unsigned width = f->fmt.pix.width, height = f->fmt.pix.height;
        if (width < 2) width = 2;
        if (height < 2) height = 2;
        if (width > 8192) width = 8192;
        if (height > 8192) height = 8192;
        fill_pix(f, width & ~1u, height & ~1u, format);
        if (cmd == VIDIOC_S_FMT) {
            s->width = f->fmt.pix.width;
            s->height = f->fmt.pix.height;
            s->format = format;
            if (!s->streaming && s->buffers) ring_size(s, s->buffers);
        }
        *reply = length;
        return 0;
    }
    case VIDIOC_ENUM_FRAMESIZES: {
        if (length != sizeof(struct v4l2_frmsizeenum)) return -EINVAL;
        struct v4l2_frmsizeenum *e = (void *)p;
        if (e->pixel_format != V4L2_PIX_FMT_NV12 && e->pixel_format != V4L2_PIX_FMT_YUYV) return -EINVAL;
        if (c->count == 0 || (int)e->index >= c->count) return -EINVAL;
        e->type = V4L2_FRMSIZE_TYPE_DISCRETE;
        e->discrete.width = c->sizes[e->index].width;
        e->discrete.height = c->sizes[e->index].height;
        memset(e->reserved, 0, sizeof e->reserved);
        *reply = length;
        return 0;
    }
    case VIDIOC_ENUM_FRAMEINTERVALS: {
        if (length != sizeof(struct v4l2_frmivalenum)) return -EINVAL;
        struct v4l2_frmivalenum *e = (void *)p;
        if (e->pixel_format != V4L2_PIX_FMT_NV12 && e->pixel_format != V4L2_PIX_FMT_YUYV) return -EINVAL;
        if (e->index != 0) return -EINVAL;
        e->type = V4L2_FRMIVAL_TYPE_DISCRETE;
        e->discrete.numerator = 1;
        e->discrete.denominator = 30;
        memset(e->reserved, 0, sizeof e->reserved);
        *reply = length;
        return 0;
    }
    case VIDIOC_ENUMINPUT: {
        if (length != sizeof(struct v4l2_input)) return -EINVAL;
        struct v4l2_input *in = (void *)p;
        if (in->index != 0) return -EINVAL; /* one input, as a camera has: the camera itself */
        memset(in, 0, sizeof *in);
        in->index = 0;
        snprintf((char *)in->name, sizeof in->name, "Camera");
        in->type = V4L2_INPUT_TYPE_CAMERA;
        in->status = 0;
        *reply = length;
        return 0;
    }
    case VIDIOC_G_INPUT: {
        if (length != sizeof(int)) return -EINVAL;
        *(int *)p = 0;
        *reply = length;
        return 0;
    }
    case VIDIOC_S_INPUT: {
        if (length != sizeof(int)) return -EINVAL;
        return *(int *)p == 0 ? 0 : -EINVAL;
    }
    case VIDIOC_G_PARM:
    case VIDIOC_S_PARM: {
        if (length != sizeof(struct v4l2_streamparm)) return -EINVAL;
        struct v4l2_streamparm *a = (void *)p;
        if (a->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) return -EINVAL;
        a->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
        a->parm.capture.timeperframe.numerator = 1;
        a->parm.capture.timeperframe.denominator = 30;
        a->parm.capture.readbuffers = 2;
        *reply = length;
        return 0;
    }
    case VIDIOC_REQBUFS: {
        if (length != sizeof(struct v4l2_requestbuffers)) return -EINVAL;
        struct v4l2_requestbuffers *r = (void *)p;
        if (r->type != V4L2_BUF_TYPE_VIDEO_CAPTURE) return -EINVAL;
        if (r->memory != V4L2_MEMORY_MMAP) return -EINVAL; /* the descriptor is a file of the ring, not user memory */
        if (s->streaming) return -EBUSY;
        if (ring_size(s, (int)r->count) < 0) return -ENOMEM;
        r->count = (uint32_t)s->buffers;
        r->capabilities = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
        *reply = length;
        return 0;
    }
    case VIDIOC_QUERYBUF: {
        if (length != sizeof(struct v4l2_buffer)) return -EINVAL;
        struct v4l2_buffer *b = (void *)p;
        if (b->type != V4L2_BUF_TYPE_VIDEO_CAPTURE || b->memory != V4L2_MEMORY_MMAP || b->index >= MAX_BUFS ||
            !s->base)
            return -EINVAL;
        fill_buffer(b, s, (int)b->index);
        *reply = length;
        return 0;
    }
    case VIDIOC_QBUF: {
        if (length != sizeof(struct v4l2_buffer)) return -EINVAL;
        struct v4l2_buffer *b = (void *)p;
        if (b->type != V4L2_BUF_TYPE_VIDEO_CAPTURE || b->memory != V4L2_MEMORY_MMAP || b->index >= MAX_BUFS)
            return -EINVAL;
        int index = (int)b->index;
        if (s->state[index] != FREE) return -EBUSY;
        s->state[index] = QUEUED;
        s->queue[(s->queued_head + s->queued_count) % MAX_BUFS] = index;
        s->queued_count++;
        *reply = length;
        return 0;
    }
    case VIDIOC_STREAMON: {
        if (length != sizeof(int) && length != sizeof(enum v4l2_buf_type)) return -EINVAL;
        if (*(uint32_t *)p != V4L2_BUF_TYPE_VIDEO_CAPTURE || !s->base) return -EINVAL;
        if (s->streaming) return 0;
        if (streaming_on(s->node)) return -EBUSY; /* one program streams a camera at a time, as with a camera */
        s->streaming = 1;
        say("start %d %u %u %s\n", s->node, s->width, s->height, format_name(s->format));
        return 0;
    }
    case VIDIOC_STREAMOFF: {
        if (length != sizeof(int) && length != sizeof(enum v4l2_buf_type)) return -EINVAL;
        if (*(uint32_t *)p != V4L2_BUF_TYPE_VIDEO_CAPTURE) return -EINVAL;
        if (!s->streaming) return 0;
        s->streaming = 0;
        say("stop %d\n", s->node);
        s->queued_head = s->queued_count = 0;
        s->done_head = s->done_count = 0;
        for (int i = 0; i < MAX_BUFS; i++) s->state[i] = FREE;
        /* A DQBUF waiting for a frame of a stream that is no more: -EINVAL, as a camera answers it (the program
         * may have stopped its capture loop from another thread) */
        if (s->pending >= 0) {
            respond(s->pending, -EINVAL, NULL, 0, -1);
            s->pending = -1;
        }
        return 0;
    }
    }
    /* QUERYCTRL and the rest: this device has no control, no crop, no standard. */
    return -EINVAL;
}

static int read_all(int fd, void *data, size_t length)
{
    for (size_t got = 0; got < length;) {
        ssize_t n = read(fd, (char *)data + got, length - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

/* A program is done with the camera: it goes off, the DQBUF it was waiting for ends, and the session is free. The ring
 * is the descriptor the program held (Burrow answers open() with it), so closing it here is the last reference. */
static void forget(struct session *s)
{
    if (s->streaming) say("stop %d\n", s->node);
    if (s->pending >= 0) respond(s->pending, -ENODEV, NULL, 0, -1);
    if (s->base) munmap(s->base, s->base_size);
    if (s->ring >= 0) close(s->ring);
    free(s->row_y);
    free(s->column_y);
    free(s->row_uv);
    free(s->column_uv);
    memset(s, 0, sizeof *s);
    s->id = 0;
    s->pending = -1;
    s->ring = -1;
}

/* Whether the descriptor @path names (a link in /proc/<pid>/fd) is @s's own ring: the same file. Another session's
 * service names its rings the same way - one camera service per session, and a probe can start a second one - and a
 * name alone does not say whose. A descriptor whose own identity cannot be read counts as held: a session is never
 * taken away on a guess. */
static int our_ring(const char *path, const struct session *s)
{
    struct stat other, ours;
    if (s->ring < 0 || fstat(s->ring, &ours) < 0) return 0;
    if (stat(path, &other) < 0) return 1;
    return other.st_dev == ours.st_dev && other.st_ino == ours.st_ino;
}

/* The sessions no program holds any more. A session's ring is a descriptor of the program that opened it, so once that
 * program has closed it the ring is nowhere in the session's /proc - and a browser that enumerates the cameras opens
 * each node and closes it again, over and over. A session has only MAX_SESSIONS of them, and the one a program is still
 * using must never be handed to the next open: its S_FMT and STREAMON would answer for another camera. Nothing is
 * taken away when /proc cannot be read: then nothing is known. */
static void reap(void)
{
    for (int i = 0; i < MAX_SESSIONS; i++) sessions[i].held = 0;
    DIR *proc = opendir("/proc");
    if (!proc) return;
    int readable = 0, self = (int)getpid();
    struct dirent *entry;
    while ((entry = readdir(proc))) {
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9' || atoi(entry->d_name) == self) continue;
        char dir[32], path[64], target[256];
        snprintf(dir, sizeof dir, "/proc/%.16s/fd", entry->d_name);
        DIR *fds = opendir(dir);
        if (!fds) continue;
        readable = 1;
        struct dirent *fd;
        while ((fd = readdir(fds))) {
            snprintf(path, sizeof path, "%s/%.16s", dir, fd->d_name);
            ssize_t n = readlink(path, target, sizeof target - 1);
            if (n <= 0) continue;
            target[n] = 0;
            const char *name = strstr(target, "/memfd:" RING); /* the ring's own name, this service's */
            struct session *s = name ? session_by_id(atoi(name + strlen("/memfd:" RING))) : NULL;
            if (s && our_ring(path, s)) s->held = 1;
        }
        closedir(fds);
    }
    closedir(proc);
    if (!readable) return;
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (sessions[i].id && !sessions[i].held) forget(&sessions[i]);
}

static struct session *free_session(void)
{
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (!sessions[i].id) return &sessions[i];
    return NULL;
}

static struct session *session_open(int node)
{
    struct session *s = free_session();
    if (!s) {
        reap(); /* the ones the programs are done with */
        s = free_session();
    }
    if (!s) return NULL;
    s->id = next_id++;
    if (next_id > 999999) next_id = 1;
    s->node = node;
    s->pending = -1;
    /* No ring yet. Not 0, which is a descriptor like any other: ring_make() closes the session's old ring, and with 0
     * it closed the service's own stdin, then every later memfd came back as 0 as well - so each session's ring was
     * the same descriptor, and the one a program had mapped was the one another session truncated. */
    s->ring = -1;
    s->width = cameras[node].count ? cameras[node].sizes[0].width : 1280;
    s->height = cameras[node].count ? cameras[node].sizes[0].height : 720;
    s->format = V4L2_PIX_FMT_NV12;
    s->length = frame_size(s->width, s->height, s->format);
    s->slot = slot_size(s->width, s->height, s->format);
    for (int i = 0; i < MAX_BUFS; i++) s->state[i] = FREE;
    if (ring_make(s) < 0) {
        s->id = 0;
        return NULL;
    }
    return s;
}

/* One request from Burrow on @fd: answered; a DQBUF with nothing to dequeue waits here until a frame comes. */
static void serve(int fd)
{
    struct request q;
    uint8_t data[MAX_IOCTL];
    struct timeval timeout = {5, 0};
    /* A client that connects and says nothing must not stall a service every camera in the session goes through. The
     * answer is written after the request is read, so this only bounds the read. */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    if (read_all(fd, &q, sizeof q) < 0 || q.length > MAX_IOCTL || (q.length && read_all(fd, data, q.length) < 0)) {
        close(fd);
        return;
    }
    if (q.command == COUNT) {
        respond(fd, camera_count, NULL, 0, -1);
        close(fd);
        return;
    }
    if (q.command == OPEN) {
        if ((int)q.number >= camera_count) {
            respond(fd, -ENOENT, NULL, 0, -1);
            close(fd);
            return;
        }
        struct session *s = session_open((int)q.number);
        if (!s) {
            respond(fd, -ENOSPC, NULL, 0, -1);
            close(fd);
            return;
        }
        respond(fd, 0, NULL, 0, s->ring);
        close(fd);
        return;
    }
    struct session *s = q.command == IOCTL ? session_by_id((int)q.number) : NULL;
    if (!s) {
        respond(fd, -ENOTTY, NULL, 0, -1); /* no camera, and no V4L2 device at all */
        close(fd);
        return;
    }
    if (q.code == VIDIOC_DQBUF) {
        struct v4l2_buffer *b = (void *)data;
        if (q.length != sizeof *b || b->type != V4L2_BUF_TYPE_VIDEO_CAPTURE || b->memory != V4L2_MEMORY_MMAP) {
            respond(fd, -EINVAL, NULL, 0, -1);
            close(fd);
            return;
        }
        if (!s->streaming) {
            respond(fd, -EINVAL, NULL, 0, -1);
            close(fd);
            return;
        }
        if (!s->done_count) {
            if (s->pending >= 0) { /* one program, one DQBUF at a time: the earlier one is still waiting */
                respond(fd, -EBUSY, NULL, 0, -1);
                close(fd);
                return;
            }
            s->pending = fd; /* answered when the frame comes */
            return;
        }
        int i = s->done[s->done_head];
        s->done_head = (s->done_head + 1) % MAX_BUFS;
        s->done_count--;
        s->state[i] = FREE;
        fill_buffer(b, s, i);
        respond(fd, 0, b, q.length, -1);
        close(fd);
        return;
    }
    uint32_t reply = 0;
    int32_t result = answer(s, q.code, data, q.length, &reply);
    respond(fd, result, data, result ? 0 : reply, -1);
    close(fd);
}

/* ---- xdesx's connection ---- */

/* Where libudev looks a device's properties up: the tools that enumerate by udev (GStreamer's device provider,
 * PipeWire's v4l2 monitor) find the nodes, as they would any camera's. Written here, as no udev runs. */
static void publish(void)
{
    char path[64];
    if (camera_count > published) {
        mkdir("/run/udev", 0755);
        mkdir(UDEV_DATA, 0755);
    }
    for (int i = 0; i < camera_count; i++) {
        snprintf(path, sizeof path, UDEV_DATA "/c81:%d", i);
        FILE *f = fopen(path, "w");
        if (!f) continue;
        fprintf(f, "E:ID_V4L_CAPABILITIES=:capture:\nE:ID_V4L_PRODUCT=%s\n", cameras[i].name);
        fclose(f);
    }
    for (int i = camera_count; i < published; i++) {
        snprintf(path, sizeof path, UDEV_DATA "/c81:%d", i);
        unlink(path);
    }
    published = camera_count;
}

static void stop_everything(int node, int error)
{
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (!sessions[i].id || (node >= 0 && sessions[i].node != node)) continue;
        sessions[i].streaming = 0;
        if (sessions[i].pending >= 0) respond(sessions[i].pending, error, NULL, 0, -1);
        sessions[i].pending = -1;
    }
}

static void inventory(int count)
{
    if (count > MAX_CAMS) count = MAX_CAMS;
    for (int i = count; i < camera_count; i++) stop_everything(i, -ENODEV);
    camera_count = count < 0 ? 0 : count;
    publish();
}

/* "cam <i> <w>x<h>,... <name>" */
static void camera_line(const char *s)
{
    int i, used = 0;
    if (sscanf(s, "cam %d %n", &i, &used) != 1 || i < 0 || i >= MAX_CAMS) return;
    struct camera *c = &cameras[i];
    const char *p = s + used;
    memset(c, 0, sizeof *c);
    for (; *p && *p != ' '; p++) {
        unsigned width, height;
        if (sscanf(p, "%ux%u", &width, &height) != 2) break;
        if (c->count < MAX_SIZES && width >= 2 && height >= 2) {
            c->sizes[c->count].width = width;
            c->sizes[c->count].height = height;
            c->count++;
        }
        while (*p && *p != ',' && *p != ' ') p++;
        if (*p != ',') break;
    }
    while (*p == ' ') p++;
    snprintf(c->name, sizeof c->name, "%s", p);
}

static void frames_mapped(struct camera *c, long bytes, int fd)
{
    if (c->frames) munmap(c->frames, c->frames_size);
    if (c->ring >= 0) close(c->ring);
    c->frames = NULL;
    c->frames_size = 0;
    c->ring = -1;
    if (bytes <= 0 || fd < 0) {
        if (fd >= 0) close(fd);
        return;
    }
    void *p = mmap(NULL, (size_t)bytes, PROT_READ, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "mmap: %s\n", strerror(errno));
        close(fd);
        return;
    }
    c->frames = p;
    c->frames_size = (size_t)bytes;
    c->ring = fd;
}

static int frame_fits(const struct camera *c, const struct frame *f)
{
    if (f->width < 2 || f->height < 2 || f->width > 8192 || f->height > 8192 || f->rotation % 90 || f->rotation < 0 ||
        f->rotation > 270)
        return 0;
    if (f->offset < 0 || f->u_offset < 0 || f->v_offset < 0 || f->y_stride < f->width || f->uv_pixel < 1 ||
        f->uv_pixel > 2 || f->uv_stride < (f->width / 2) * f->uv_pixel)
        return 0;
    long long y_end = f->offset + (long long)(f->height - 1) * f->y_stride + f->width;
    long long c_end = (long long)(f->height / 2 - 1) * f->uv_stride + (long long)(f->width / 2 - 1) * f->uv_pixel + 1;
    return y_end <= (long long)c->frames_size && f->offset + f->u_offset + c_end <= (long long)c->frames_size &&
           f->offset + f->v_offset + c_end <= (long long)c->frames_size;
}

static void frame_line(const char *s);

static void handle(const char *s)
{
    int i;
    unsigned width = 0, height = 0;
    long offset = 0, bytes = 0;
    char format[8];
    if (!strncmp(s, "cameras ", 8)) return inventory(atoi(s + 8));
    if (!strncmp(s, "cam ", 4)) return camera_line(s);
    if (s[0] == 'f') return frame_line(s);
    if (sscanf(s, "buf %d %ld", &i, &bytes) == 2) {
        if (i >= 0 && i < MAX_CAMS) frames_mapped(&cameras[i], bytes, pending_fd);
        pending_fd = -1;
        return;
    }
    if (pending_fd >= 0) { /* one "buf" line per descriptor: an unclaimed one goes */
        close(pending_fd);
        pending_fd = -1;
    }
    if (sscanf(s, "p %d %ld %u %u %7s", &i, &offset, &width, &height, format) == 5) {
        if (i < 0 || i >= camera_count) return;
        struct session *s2 = streaming_on(i);
        if (!s2 || width != s2->width || height != s2->height || format_of(format) != s2->format) return;
        if (offset < 0 || (size_t)offset + s2->length > cameras[i].frames_size) return;
        s2->frame.offset = offset;
        frame_arrived(i, 1);
    }
}

/* "f <i> <off> <w> <h> <rot> <y-stride> <u-offset> <v-offset> <uv-stride> <uv-pixel-stride>" */
static void frame_line(const char *s)
{
    struct frame f;
    int i;
    if (sscanf(s, "f %d %ld %ld %ld %ld %ld %ld %ld %ld %ld", &i, &f.offset, &f.width, &f.height, &f.rotation,
               &f.y_stride, &f.u_offset, &f.v_offset, &f.uv_stride, &f.uv_pixel) != 10)
        return;
    if (i < 0 || i >= camera_count) return;
    struct session *s2 = streaming_on(i);
    if (!s2) return;
    s2->frame = f;
    if (!frame_fits(&cameras[i], &s2->frame)) return;
    frame_arrived(i, 0);
}

/* ---- the two sockets ---- */

static int listening(const char *path)
{
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    unlink(path);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 8) < 0) {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        exit(1);
    }
    return fd;
}

/* xdesx connected: nothing but lines, one frame descriptor per "buf" line in the same message */
static void read_app(void)
{
    char buf[4096];
    char control[CMSG_SPACE(sizeof(int) * 4)];
    struct iovec iov = {buf, sizeof buf};
    struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof control};
    ssize_t n = recvmsg(app, &m, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) {
        close(app);
        app = -1;
        line_length = 0;
        if (pending_fd >= 0) close(pending_fd);
        pending_fd = -1;
        stop_everything(-1, -ENODEV);
        for (int i = 0; i < MAX_CAMS; i++) frames_mapped(&cameras[i], 0, -1);
        return;
    }
    for (struct cmsghdr *h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h)) {
        if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS) continue;
        int k = (int)((h->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        for (int j = 0; j < k; j++) {
            int got;
            memcpy(&got, CMSG_DATA(h) + j * sizeof(int), sizeof got);
            if (pending_fd >= 0) close(pending_fd); /* one "buf" line per descriptor; an unclaimed one goes */
            pending_fd = got;
        }
    }
    for (ssize_t j = 0; j < n; j++) {
        if (buf[j] != '\n') {
            if (line_length < sizeof line - 1) line[line_length++] = buf[j];
            continue;
        }
        line[line_length] = 0;
        line_length = 0;
        handle(line);
    }
}

static volatile sig_atomic_t done;

static void on_signal(int sig)
{
    (void)sig;
    done = 1;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "/tmp";
    char app_path[256], video_path[256];
    snprintf(app_path, sizeof app_path, "%s/%s", dir, SOCK_APP);
    snprintf(video_path, sizeof video_path, "%s/%s", dir, SOCK_VIDEO);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    int cameras_in = listening(app_path), videos = listening(video_path);
    struct stat mine = {0}, now;
    stat(app_path, &mine);
    while (!done) {
        struct pollfd p[3] = {{cameras_in, POLLIN, 0}, {videos, POLLIN, 0}, {app, POLLIN, 0}};
        int n = poll(p, app >= 0 ? 3 : 2, 5000);
        if (n == 0) {
            /* The app clears the guest's /tmp before a session starts, and with it this socket: a service of a
             * session that is over finds its own name gone (or taken by the new session's service) and ends. */
            if (stat(app_path, &now) < 0 || now.st_ino != mine.st_ino || now.st_dev != mine.st_dev) break;
            continue;
        }
        if (n < 0 && errno != EINTR) break;
        if (p[1].revents) {
            int fd = accept4(videos, NULL, NULL, SOCK_CLOEXEC);
            if (fd >= 0) serve(fd);
        }
        if (p[0].revents) {
            int fd = accept4(cameras_in, NULL, NULL, SOCK_CLOEXEC);
            if (fd < 0) continue;
            if (app >= 0) { /* a new xdesx replaces the one that was here */
                close(app);
                stop_everything(-1, -ENODEV);
            }
            app = fd;
            line_length = 0;
        }
        if (app >= 0 && p[2].revents) read_app();
    }
    /* Only our own sockets: a newer service may have taken the paths while this one was going away */
    if (stat(app_path, &now) == 0 && now.st_ino == mine.st_ino && now.st_dev == mine.st_dev) unlink(app_path);
    unlink(video_path);
    return 0;
}
