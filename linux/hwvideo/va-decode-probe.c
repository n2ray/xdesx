/*
 * va-decode-probe: decode a clip through the VA-API path mpv takes, with no display and no window.
 *
 * libavcodec parses the bitstream and calls the VA frontend (vaBeginPicture/vaRenderPicture/vaEndPicture/
 * vaSyncSurface); the driver behind it is the phone's termux-va bridge.  Everything a client's *timing* depends on is
 * visible from here:
 *
 *   DEC_SYNC=1   map every frame the way mpv's hwdec does.  ffmpeg's dmabuf interop calls vaSyncSurface() before it
 *                maps, so a client that syncs frame 1 before it feeds access unit 2 is exactly this.  A decoder that
 *                withholds an access unit, or that never produces a frame, must make this call FAIL - it must never
 *                wait forever: mpv's freeze on a portrait clip (round 44) was this wait with no bound.  This is also
 *                the throughput measurement: the last line is the frames per second a client that waits for every
 *                picture before it sends the next one gets, against the stream's own rate.
 *   DEC_TRANSFER=1  pull each frame back to system memory (ffmpeg's own vaDeriveImage path).
 *   DEC_EXPORT=1    export the surface the way mpv does it (vaExportSurfaceHandle, DRM_PRIME_2).
 *   DEC_CODEC=name  decode with that libavcodec decoder instead of the clip's own (av1, vp9, h264).
 *
 * Against the stub daemon (linux/hwvideo/va-stub-daemon.py) it answers the invariant on any Mesa build, headless:
 *   gcc -O1 -g -o ~/cbt/va-decode-probe va-decode-probe.c -I inc -l:libavformat.so.62 -l:libavcodec.so.62 \
 *       -l:libavutil.so.60 -lva                     # inc/: libavcodec's headers, e.g. from libavcodec-dev
 *   python3 va-stub-daemon.py $PWD/stub.sock & TERMUX_VA_SOCKET=$PWD/stub.sock DEC_SYNC=1 ./va-decode-probe clip.mp4 3
 */
#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vaapi.h>
#include <libavutil/pixdesc.h>
#include <inttypes.h>
#include <va/va.h>
#include <va/va_drmcommon.h>

static struct timespec t0;

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec - t0.tv_sec) * 1000.0 + (t.tv_nsec - t0.tv_nsec) / 1e6;
}

#define LOG(...) do { printf("%8.1f ms: ", now_ms()); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

int main(int argc, char **argv)
{
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const char *path = argc > 1 ? argv[1] : "clip.mp4";
    int want = argc > 2 ? atoi(argv[2]) : 10;
    const bool transfer = getenv("DEC_TRANSFER") != NULL;
    const bool export = getenv("DEC_EXPORT") != NULL;
    const bool sync = getenv("DEC_SYNC") != NULL;
    const char *dev = getenv("DEC_DEVICE") ? getenv("DEC_DEVICE") : "/dev/dri/renderD128";

    AVFormatContext *fmt = NULL;
    int r = avformat_open_input(&fmt, path, NULL, NULL);
    if (r < 0) { LOG("avformat_open_input: %s", av_err2str(r)); return 1; }
    r = avformat_find_stream_info(fmt, NULL);
    if (r < 0) { LOG("find_stream_info: %s", av_err2str(r)); return 1; }
    int vst = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (vst < 0) { LOG("no video stream"); return 1; }
    AVStream *st = fmt->streams[vst];
    const double stream_fps = st->avg_frame_rate.num && st->avg_frame_rate.den
        ? av_q2d(st->avg_frame_rate) : 0.0;
    LOG("stream %dx%d %s %.3f fps", st->codecpar->width, st->codecpar->height,
        avcodec_get_name(st->codecpar->codec_id), stream_fps);

    AVBufferRef *hw = NULL;
    r = av_hwdevice_ctx_create(&hw, AV_HWDEVICE_TYPE_VAAPI, dev, NULL, 0);
    if (r < 0) { LOG("hwdevice_ctx_create: %s", av_err2str(r)); return 1; }
    LOG("hwdevice created on %s", dev);

    /* The stream's own codec, so the probe can exercise any decoder the bridge
     * offers (AV1 included); DEC_CODEC=name picks one explicitly.  The native
     * decoder is the one a VA client gets: a lib* wrapper (libdav1d,
     * libvpx-vp9) has no VA-API hwaccel and decodes on the CPU, and
     * avcodec_find_decoder() returns those wrappers ahead of it. */
    const char *want_codec = getenv("DEC_CODEC");
    const AVCodec *dec = want_codec ? avcodec_find_decoder_by_name(want_codec) : NULL;
    if (!dec) {
        void *it = NULL;
        const AVCodec *cand;
        while ((cand = av_codec_iterate(&it))) {
            if (cand->id == st->codecpar->codec_id &&
                av_codec_is_decoder(cand) &&
                strncmp(cand->name, "lib", 3) != 0) {
                dec = cand;
                break;
            }
        }
    }
    if (!dec) dec = avcodec_find_decoder(st->codecpar->codec_id);
    AVCodecContext *c = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(c, st->codecpar);
    c->pkt_timebase = st->time_base;
    c->thread_count = 1;
    c->hw_device_ctx = av_buffer_ref(hw);
    r = avcodec_open2(c, dec, NULL);
    if (r < 0) { LOG("avcodec_open2: %s", av_err2str(r)); return 1; }
    LOG("decoder opened (%s)", dec->name);
    const double decode_start = now_ms();

    AVPacket *pkt = av_packet_alloc();
    AVFrame *f = av_frame_alloc();
    int got = 0, sent = 0;
    bool eof = false;

    while (got < want) {
        if (!eof) {
            r = av_read_frame(fmt, pkt);
            if (r == AVERROR_EOF) {
                eof = true;
                LOG("input EOF, flushing");
                avcodec_send_packet(c, NULL);
            } else if (r < 0) {
                LOG("av_read_frame: %s", av_err2str(r));
                break;
            } else if (pkt->stream_index != vst) {
                av_packet_unref(pkt);
                continue;
            } else {
                LOG("send packet %d: %d bytes pts=%" PRId64, sent++, pkt->size, pkt->pts);
                r = avcodec_send_packet(c, pkt);
                av_packet_unref(pkt);
                if (r < 0) { LOG("send_packet: %s", av_err2str(r)); break; }
            }
        }

        r = avcodec_receive_frame(c, f);
        if (r == AVERROR(EAGAIN)) {
            if (eof) { LOG("EAGAIN after flush"); break; }
            continue;
        }
        if (r < 0) { LOG("receive_frame: %s", av_err2str(r)); break; }

        LOG("frame %d: %dx%d fmt=%s", got++, f->width, f->height,
            av_get_pix_fmt_name(f->format));

        if (sync) {
            AVVAAPIDeviceContext *hwctx = ((AVHWDeviceContext *)hw->data)->hwctx;
            VASurfaceID sid = (VASurfaceID)(uintptr_t)f->data[3];
            LOG("  vaSyncSurface surface=%u", sid);
            VAStatus vs = vaSyncSurface(hwctx->display, sid);
            LOG("  vaSyncSurface -> %d (0=OK, 38=operation failed)", vs);
        }

        if (transfer) {
            AVFrame *sw = av_frame_alloc();
            LOG("  transfer to system memory");
            r = av_hwframe_transfer_data(sw, f, 0);
            if (r < 0) LOG("  transfer failed: %s", av_err2str(r));
            else LOG("  transferred %dx%d %s", sw->width, sw->height,
                     av_get_pix_fmt_name(sw->format));
            av_frame_free(&sw);
        }

        if (export) {
            AVVAAPIDeviceContext *hwctx = ((AVHWDeviceContext *)hw->data)->hwctx;
            VASurfaceID sid = (VASurfaceID)(uintptr_t)f->data[3];
            VADRMPRIMESurfaceDescriptor desc;
            memset(&desc, 0, sizeof(desc));
            LOG("  vaExportSurfaceHandle surface=%u", sid);
            VAStatus vs = vaExportSurfaceHandle(hwctx->display, sid,
                                                VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                                VA_EXPORT_SURFACE_SEPARATE_LAYERS |
                                                VA_EXPORT_SURFACE_READ_ONLY, &desc);
            LOG("  vaExportSurfaceHandle -> %d fourcc=%08x %dx%d objects=%u layers=%u",
                vs, desc.fourcc, desc.width, desc.height, desc.num_objects, desc.num_layers);
        }
        av_frame_unref(f);
    }

    const double elapsed = now_ms() - decode_start;
    const double fps = elapsed > 0 ? got * 1000.0 / elapsed : 0.0;
    /* What the client's throughput is: a client that waits for each picture
     * before it sends the next packet (DEC_SYNC, Firefox, mpv's hwdec) decodes
     * at the stream's own rate when the bridge never withholds a picture. */
    LOG("done: %d frames in %.1f ms = %.2f fps (stream %.3f fps) %s",
        got, elapsed, fps, stream_fps,
        stream_fps <= 0 || fps >= 0.9 * stream_fps ? "PASS" : "SLOW");
    av_frame_free(&f);
    av_packet_free(&pkt);
    avcodec_free_context(&c);
    av_buffer_unref(&hw);
    avformat_close_input(&fmt);
    return got > 0 ? 0 : 2;
}
