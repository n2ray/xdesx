/*
 * va-obu-client: the AV1 client Chrome is - whole OBUs, one picture per frame header.
 *
 * Chrome's VA-API AV1 decoder (media/gpu/av1_decoder.cc) submits one VA picture per frame header of the
 * stream, hidden reference pictures included; its slice buffer is the *whole packet*, its slice parameters
 * name each tile by an offset inside it, and the reference map it ships is indexed by reference *type*
 * (LAST, LAST2, ... ALTREF) with an identity ref_frame_idx[], not by the decoder's eight DPB slots.
 * libavcodec's AV-API path - Firefox, mpv - is the other shape: a tile group's payload alone, no OBU
 * header and no frame header.  Both kinds of client must decode, and only this one exercises the bridge's
 * OBU passthrough (tva_av1_copy_frame); round 68 is what happens when a change is only measured on the
 * other, so this client belongs to the acceptance tools.
 *
 *   av1-obu-plan.py CLIP.ivf DIR     # the descriptors, parsed from the real stream
 *   OBU_SYNC=1 va-obu-client DIR     # ...and wait for each shown picture before the next one, which is
 *                                    # what a renderer that composites does
 *
 * DIR/plan.txt, per picture: show type order primary refresh tile_cols_log2 tile_rows_log2
 * packet_offset packet_length tile_count obu_offset obu_length displayed ref[7] tile(offset length)...
 * DIR/blob.bin: the clip's packets back to back.
 *
 * Env: OBU_SYNC=1 waits for each shown surface before the next picture (the measurement fps.sh makes),
 *      OBU_EXPORT=1 exports it the way a renderer importing it does, OBU_VERBOSE=1 logs every picture,
 *      OBU_STAMP=1 reads back what va-stub-shown.py stamped into each answered frame, so the
 *      run can say that every displayed picture reached its own surface (round 75),
 *      OBU_DEVICE=/dev/dri/renderD128.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>

#define MAX_TILES 256u
#define SURFACES  16u              /* Chrome's pool is its pipeline plus seven references */
#define STAMP_MAGIC 0x58444553u    /* what va-stub-shown.py writes after the unit index */

static struct timespec t0;

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec - t0.tv_sec) * 1000.0 + (t.tv_nsec - t0.tv_nsec) / 1e6;
}

#define LOG(...) do { printf("%8.1f ms: ", now_ms()); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

struct picture {
    unsigned show, type, order, primary, refresh;
    unsigned tile_cols_log2, tile_rows_log2;
    unsigned packet_offset, packet_length, tiles;
    unsigned obu_offset, obu_length;
    unsigned shown;             /* the stream displays this picture */
    unsigned refs[7];
    unsigned tile_offset[MAX_TILES], tile_size[MAX_TILES];
};

struct plan {
    unsigned width, height, count;
    struct picture *pictures;
    uint8_t *blob;
    size_t blob_size;
};

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "va-obu-client: %s: %s\n", path, strerror(errno));
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    const long len = ftell(f);
    if (len < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = malloc((size_t)len + 1);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        free(buf);
        return NULL;
    }
    buf[len] = 0;
    fclose(f);
    *size = (size_t)len;
    return buf;
}

/* One PIC line: 13 numbers, then ref[7], then a tile count's worth of (offset,
 * length) pairs.  The line is already NUL-terminated by the caller's split. */
static bool plan_picture(struct picture *pic, char *line)
{
    unsigned *fields[13] = {
        &pic->show, &pic->type, &pic->order, &pic->primary, &pic->refresh,
        &pic->tile_cols_log2, &pic->tile_rows_log2, &pic->packet_offset,
        &pic->packet_length, &pic->tiles, &pic->obu_offset, &pic->obu_length,
        &pic->shown,
    };
    char *save = NULL, *num = strtok_r(line, " ", &save);
    for (unsigned f = 0; f < 13; f++, num = strtok_r(NULL, " ", &save)) {
        if (!num)
            return false;
        *fields[f] = (unsigned)strtoul(num, NULL, 10);
    }
    if (pic->tiles > MAX_TILES)
        return false;
    for (unsigned i = 0; i < 7; i++, num = strtok_r(NULL, " ", &save)) {
        if (!num)
            return false;
        pic->refs[i] = (unsigned)strtoul(num, NULL, 10);
    }
    for (unsigned i = 0; i < 2u * pic->tiles; i++, num = strtok_r(NULL, " ", &save)) {
        if (!num)
            return false;
        if (i % 2)
            pic->tile_size[i / 2] = (unsigned)strtoul(num, NULL, 10);
        else
            pic->tile_offset[i / 2] = (unsigned)strtoul(num, NULL, 10);
    }
    return true;
}

/* The first bytes of a picture's surface, read the way ffmpeg's own transfer
 * does (vaGetImage into a NV12 image), with the sample layout the surface has
 * (NV12: two planes, luma first).  vaDeriveImage would be one call fewer, but a
 * session whose surfaces are not one dma-buf (the lab VM's llvmpipe) has no
 * derived image at all, and a check that only runs on the phone is a check that
 * cannot fail before the release. */
static bool
surface_bytes(VADisplay dpy, VASurfaceID surface, unsigned width,
              unsigned height, unsigned char out[8])
{
    static VAImageFormat nv12;
    static bool have_format;
    if (!have_format) {
        const int max = vaMaxNumImageFormats(dpy);
        VAImageFormat *formats = calloc((size_t)(max > 0 ? max : 1),
                                        sizeof(*formats));
        int count = max;
        if (!formats || vaQueryImageFormats(dpy, formats, &count) != VA_STATUS_SUCCESS) {
            free(formats);
            return false;
        }
        for (int i = 0; i < count; i++)
            if (formats[i].fourcc == VA_FOURCC_NV12)
                nv12 = formats[i];
        free(formats);
        have_format = nv12.fourcc == VA_FOURCC_NV12;
        if (!have_format)
            return false;
    }

    VAImage image;
    VAStatus st = vaCreateImage(dpy, &nv12, width, height, &image);
    if (st != VA_STATUS_SUCCESS) {
        if (getenv("OBU_STAMP_DEBUG"))
            LOG("stamp: vaCreateImage: %s", vaErrorStr(st));
        return false;
    }
    st = vaGetImage(dpy, surface, 0, 0, width, height, image.image_id);
    if (st != VA_STATUS_SUCCESS && getenv("OBU_STAMP_DEBUG"))
        LOG("stamp: vaGetImage: %s", vaErrorStr(st));
    void *mapped = NULL;
    if (st == VA_STATUS_SUCCESS)
        st = vaMapBuffer(dpy, image.buf, &mapped);
    if (st == VA_STATUS_SUCCESS) {
        memcpy(out, (const unsigned char *)mapped + image.offsets[0], 8);
        vaUnmapBuffer(dpy, image.buf);
    }
    vaDestroyImage(dpy, image.image_id);
    return st == VA_STATUS_SUCCESS;
}

/* The two words va-stub-shown.py stamps into the frame it answers with: the
 * unit index the daemon gave that frame, and a magic.  Reading them back from a
 * picture's surface is what turns "an output came" into "the output for this
 * picture came": a surface the decoder never answered still holds the previous
 * picture's words, and a picture whose output was recorded one unit off holds
 * its neighbour's. */
static bool
surface_stamp(VADisplay dpy, VASurfaceID surface, unsigned width,
              unsigned height, unsigned *unit)
{
    unsigned char b[8];
    if (!surface_bytes(dpy, surface, width, height, b))
        return false;
    const uint32_t index = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 |
                           (uint32_t)b[2] << 8 | b[3];
    const uint32_t magic = (uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 |
                           (uint32_t)b[6] << 8 | b[7];
    if (getenv("OBU_STAMP_DEBUG"))
        LOG("stamp: %02x %02x %02x %02x %02x %02x %02x %02x", b[0], b[1],
            b[2], b[3], b[4], b[5], b[6], b[7]);
    if (magic != STAMP_MAGIC)
        return false;
    *unit = index;
    return true;
}

static bool plan_read(const char *dir, struct plan *p)
{
    char path[4096];
    size_t text_size;
    snprintf(path, sizeof(path), "%s/plan.txt", dir);
    char *text = (char *)read_file(path, &text_size);
    if (!text)
        return false;
    memset(p, 0, sizeof(*p));

    char *save = NULL;
    unsigned index = 0;
    for (char *tok = strtok_r(text, "\n", &save); tok; tok = strtok_r(NULL, "\n", &save)) {
        if (tok[0] == '#')
            continue;
        if (!strncmp(tok, "size ", 5)) {
            sscanf(tok, "size %u %u", &p->width, &p->height);
            continue;
        }
        if (!strncmp(tok, "pictures ", 9)) {
            sscanf(tok, "pictures %u", &p->count);
            p->pictures = calloc(p->count ? p->count : 1, sizeof(*p->pictures));
            continue;
        }
        if (strncmp(tok, "PIC ", 4) || !p->pictures || index >= p->count)
            continue;
        if (!plan_picture(&p->pictures[index], tok + 4)) {
            fprintf(stderr, "va-obu-client: %s: picture %u is truncated\n", path, index);
            free(text);
            return false;
        }
        index++;
    }
    free(text);

    snprintf(path, sizeof(path), "%s/blob.bin", dir);
    p->blob = read_file(path, &p->blob_size);
    if (!p->blob)
        return false;
    return p->count && index == p->count && p->width && p->height;
}

int main(int argc, char **argv)
{
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const char *dir = argc > 1 ? argv[1] : ".";
    const bool sync = getenv("OBU_SYNC") != NULL;
    const bool export_surface = getenv("OBU_EXPORT") != NULL;
    const bool stamp = getenv("OBU_STAMP") != NULL;
    const bool verbose = getenv("OBU_VERBOSE") != NULL;
    const char *dev = getenv("OBU_DEVICE") ? getenv("OBU_DEVICE") : "/dev/dri/renderD128";

    struct plan plan;
    if (!plan_read(dir, &plan)) {
        fprintf(stderr, "va-obu-client: no usable plan/blob in %s (run av1-obu-plan.py)\n", dir);
        return 1;
    }
    LOG("plan: %u pictures %ux%u, blob %.1f kB", plan.count, plan.width,
        plan.height, plan.blob_size / 1024.0);

    int drm_fd = open(dev, O_RDWR);
    if (drm_fd < 0) {
        LOG("open(%s): %s", dev, strerror(errno));
        return 1;
    }
    VADisplay dpy = vaGetDisplayDRM(drm_fd);
    int major = 0, minor = 0;
    VAStatus st = dpy ? vaInitialize(dpy, &major, &minor) : VA_STATUS_ERROR_INVALID_DISPLAY;
    if (st != VA_STATUS_SUCCESS) {
        LOG("vaInitialize: %s", vaErrorStr(st));
        return 1;
    }
    LOG("VA-API %d.%d on %s: %s", major, minor, dev, vaQueryVendorString(dpy));

    const int max_profiles = vaMaxNumProfiles(dpy);
    VAProfile *profiles = calloc((size_t)max_profiles, sizeof(*profiles));
    int profile_count = max_profiles;
    vaQueryConfigProfiles(dpy, profiles, &profile_count);
    bool have_av1 = false;
    for (int i = 0; i < profile_count; i++)
        if (profiles[i] == VAProfileAV1Profile0)
            have_av1 = true;
    free(profiles);
    if (!have_av1) {
        LOG("FAIL no VAProfileAV1Profile0: %s", vaQueryVendorString(dpy));
        return 1;
    }

    VAConfigAttrib attr = {.type = VAConfigAttribRTFormat, .value = VA_RT_FORMAT_YUV420};
    VAConfigID config;
    st = vaCreateConfig(dpy, VAProfileAV1Profile0, VAEntrypointVLD, &attr, 1, &config);
    if (st != VA_STATUS_SUCCESS) {
        LOG("vaCreateConfig: %s", vaErrorStr(st));
        return 1;
    }
    VAContextID context;
    st = vaCreateContext(dpy, config, (int)plan.width, (int)plan.height,
                         VA_PROGRESSIVE, NULL, 0, &context);
    if (st != VA_STATUS_SUCCESS) {
        LOG("vaCreateContext: %s", vaErrorStr(st));
        return 1;
    }
    VASurfaceID surfaces[SURFACES];
    st = vaCreateSurfaces(dpy, VA_RT_FORMAT_YUV420, plan.width, plan.height,
                          surfaces, SURFACES, NULL, 0);
    if (st != VA_STATUS_SUCCESS) {
        LOG("vaCreateSurfaces(%u): %s", (unsigned)SURFACES, vaErrorStr(st));
        return 1;
    }
    LOG("context %ux%u, %u surfaces", plan.width, plan.height, (unsigned)SURFACES);

    /* The decoder's eight DPB slots, and the seven reference types resolved from
     * them by this picture's ref_frame_idx - which is how libgav1's state is,
     * and what Chrome ships in ref_frame_map[]. */
    VASurfaceID slots[8], types[7];
    for (unsigned i = 0; i < 8; i++)
        slots[i] = VA_INVALID_SURFACE;

    unsigned next_surface = 0, submitted = 0, failures = 0;
    unsigned displayed = 0, outputs = 0, missing = 0, misplaced = 0;
    unsigned exported = 0, export_failed = 0;
    double worst_gap = 0.0, last_picture_ms = now_ms();

    for (unsigned i = 0; i < plan.count; i++) {
        struct picture *p = &plan.pictures[i];
        VASurfaceID surface = surfaces[next_surface];
        next_surface = (next_surface + 1) % SURFACES;

        const bool intra = p->type == 0;
        for (unsigned t = 0; t < 7; t++)
            types[t] = slots[p->refs[t] & 7];

        VADecPictureParameterBufferAV1 pic;
        memset(&pic, 0, sizeof(pic));
        pic.profile = 0;
        pic.order_hint_bits_minus_1 = 7;
        pic.bit_depth_idx = 0;
        pic.matrix_coefficients = 1;
        pic.seq_info_fields.fields.enable_order_hint = 1;
        pic.seq_info_fields.fields.enable_intra_edge_filter = 1;
        pic.seq_info_fields.fields.enable_interintra_compound = 1;
        pic.seq_info_fields.fields.enable_masked_compound = 1;
        pic.seq_info_fields.fields.enable_dual_filter = 1;
        pic.seq_info_fields.fields.enable_jnt_comp = 1;
        pic.seq_info_fields.fields.enable_cdef = 1;
        pic.seq_info_fields.fields.subsampling_x = 1;
        pic.seq_info_fields.fields.subsampling_y = 1;
        pic.current_frame = surface;
        pic.frame_width_minus1 = (uint16_t)(plan.width - 1);
        pic.frame_height_minus1 = (uint16_t)(plan.height - 1);
        for (unsigned s = 0; s < 8; s++)
            pic.ref_frame_map[s] = s < 7 ? types[s] : VA_INVALID_SURFACE;
        if (!intra)
            for (unsigned t = 0; t < 7; t++)
                pic.ref_frame_idx[t] = (uint8_t)t;      /* identity, as Chrome sends it */
        pic.primary_ref_frame = (uint8_t)p->primary;
        pic.order_hint = (uint8_t)p->order;
        pic.tile_cols = (uint8_t)(1u << p->tile_cols_log2);
        pic.tile_rows = (uint8_t)(1u << p->tile_rows_log2);
        pic.pic_info_fields.bits.frame_type = p->type;
        pic.pic_info_fields.bits.show_frame = p->show;
        pic.pic_info_fields.bits.showable_frame = p->show;
        pic.pic_info_fields.bits.uniform_tile_spacing_flag = 1;
        /* A transform the rebuild can express: translation with no motion, which
         * is what a picture that codes no global motion means.  These fields are
         * read only by the rebuild - this client's OBUs are forwarded as they
         * are - and the bridge refuses a picture it could not write. */
        for (unsigned t = 0; t < 7; t++) {
            pic.wm[t].wmtype = 1;                       /* TRANSLATION */
            pic.wm[t].invalid = 1;
        }

        VABufferID params_id, data_id;
        if ((st = vaCreateBuffer(dpy, context, VAPictureParameterBufferType,
                                 sizeof(pic), 1, &pic, &params_id)) != VA_STATUS_SUCCESS) {
            LOG("picture %u vaCreateBuffer(params): %s", i, vaErrorStr(st));
            failures++;
            break;
        }
        st = vaCreateBuffer(dpy, context, VASliceDataBufferType, p->packet_length, 1,
                            plan.blob + p->packet_offset, &data_id);
        if (st != VA_STATUS_SUCCESS) {
            LOG("picture %u vaCreateBuffer(data): %s", i, vaErrorStr(st));
            return 1;
        }
        VABufferID slices[MAX_TILES];
        for (unsigned t = 0; t < p->tiles; t++) {
            VASliceParameterBufferAV1 slice;
            memset(&slice, 0, sizeof(slice));
            slice.slice_data_flag = VA_SLICE_DATA_FLAG_ALL;
            slice.slice_data_offset = p->tile_offset[t];
            slice.slice_data_size = p->tile_size[t];
            slice.tile_row = (uint16_t)(t / pic.tile_cols);
            slice.tile_column = (uint16_t)(t % pic.tile_cols);
            if ((st = vaCreateBuffer(dpy, context, VASliceParameterBufferType,
                                     sizeof(slice), 1, &slice, &slices[t])) != VA_STATUS_SUCCESS) {
                LOG("picture %u vaCreateBuffer(slice %u): %s", i, t, vaErrorStr(st));
                return 1;
            }
        }

        st = vaBeginPicture(dpy, context, surface);
        if (st == VA_STATUS_SUCCESS)
            st = vaRenderPicture(dpy, context, &params_id, 1);
        for (unsigned t = 0; st == VA_STATUS_SUCCESS && t < p->tiles; t++)
            st = vaRenderPicture(dpy, context, &slices[t], 1);
        if (st == VA_STATUS_SUCCESS)
            st = vaRenderPicture(dpy, context, &data_id, 1);
        if (st == VA_STATUS_SUCCESS)
            st = vaEndPicture(dpy, context);
        for (unsigned t = 0; t < p->tiles; t++)
            vaDestroyBuffer(dpy, slices[t]);
        vaDestroyBuffer(dpy, params_id);
        vaDestroyBuffer(dpy, data_id);
        if (st != VA_STATUS_SUCCESS) {
            LOG("picture %u (%s) failed at vaEndPicture: %s", i,
                p->show ? "shown" : "hidden", vaErrorStr(st));
            failures++;
            break;
        }

        /* libgav1's own state: refresh_frame_flags is 0xff for a shown key frame
         * (the bitstream does not code it) and the slots it names otherwise. */
        unsigned mask = p->refresh;
        if (intra && p->show)
            mask = 0xff;
        for (unsigned s = 0; s < 8; s++)
            if (mask & (1u << s))
                slots[s] = surface;

        submitted++;
        const double now = now_ms();
        const double gap = now - last_picture_ms;
        if (submitted > 1 && gap > worst_gap)
            worst_gap = gap;
        last_picture_ms = now;

        /* A client that waits for the pictures it displays waits for this one
         * too, whether the stream shows it by decoding it or later; that is
         * what the frame rate below is measured under. */
        if (sync && (p->show || p->shown)) {
            st = vaSyncSurface(dpy, surface);
            if (st != VA_STATUS_SUCCESS) {
                LOG("picture %u vaSyncSurface: %s", i, vaErrorStr(st));
                failures++;
                break;
            }
            if (export_surface) {
                VADRMPRIMESurfaceDescriptor desc;
                st = vaExportSurfaceHandle(dpy, surface,
                                           VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                           VA_EXPORT_SURFACE_READ_ONLY |
                                           VA_EXPORT_SURFACE_SEPARATE_LAYERS,
                                           &desc);
                if (st != VA_STATUS_SUCCESS) {
                    /* A session whose surfaces are not dma-bufs (llvmpipe in the
                     * lab VM) cannot export any of them; that is the session,
                     * not the decoder, and it is said once below. */
                    export_failed++;
                    st = VA_STATUS_SUCCESS;
                } else {
                    exported++;
                }
            }
        }

        /* A picture the stream displays - by decoding it here, or later through
         * a show_existing_frame the encoder sends instead of a picture - has to
         * reach its own surface.  A hidden alt-ref reaches it only if the driver
         * asked the decoder for it, which is the whole of round 75.  The daemon
         * that answered stamps each frame with the unit index it answered, so
         * the check is "this surface holds this picture", not "something
         * arrived". */
        if (p->shown) {
            displayed++;
            if (sync) {
                unsigned answered = 0;
                if (stamp && !surface_stamp(dpy, surface, plan.width,
                                            plan.height, &answered)) {
                    if (missing++ < 3)
                        LOG("picture %u (unit %u, %s) has no output: its surface "
                            "never received the picture", i, submitted,
                            p->show ? "shown" : "hidden, displayed later");
                } else if (stamp) {
                    if (answered != submitted) {
                        if (misplaced++ < 3)
                            LOG("picture %u got unit %u's output, not unit %u's",
                                i, answered, submitted);
                    } else {
                        outputs++;
                    }
                }
            }
        }
        if (verbose || p->show)
            LOG("picture %u unit=%u %s type=%u order=%u refresh=%02x tiles=%u (%.1f ms)",
                i, submitted, p->show ? "shown " : "hidden", p->type, p->order,
                p->refresh, p->tiles, gap);
    }

    const double elapsed = now_ms();
    if (export_surface) {
        if (!exported) {
            LOG("NOTE export: this session exported none of its %u surfaces "
                "(no dma-buf export); the sync was what ran", export_failed);
        } else if (export_failed) {
            LOG("FAIL export: %u of %u surfaces did not export", export_failed,
                exported + export_failed);
            failures++;
        } else {
            LOG("export: %u surfaces exported as a renderer imports them",
                exported);
        }
    }
    LOG("done: %u of %u pictures in %.1f ms = %.2f fps%s",
        submitted, plan.count, elapsed,
        elapsed > 0 ? submitted * 1000.0 / elapsed : 0.0,
        failures ? " FAIL" : " PASS");
    LOG("worst gap between pictures: %.1f ms", worst_gap);
    /* The frames the stream shows, and how many of them reached their own
     * surface: every displayed picture must produce exactly one output, which
     * is what a stream that shows a third of its pictures through
     * show_existing_frame breaks when a hidden picture is forwarded untouched. */
    if (stamp && sync) {
        const bool ok = !failures && displayed && outputs == displayed;
        LOG("outputs: %u of %u displayed pictures (%u of %u submitted) %s",
            outputs, displayed, submitted, plan.count, ok ? "PASS" : "FAIL");
        if (missing)
            LOG("  %u displayed picture(s) produced no output at all", missing);
        if (misplaced)
            LOG("  %u displayed picture(s) received another unit's output",
                misplaced);
        if (ok)
            failures = 0;
        else if (!failures)
            failures = 1;
    } else {
        LOG("outputs: not measured (%s)", stamp ? "OBU_SYNC is off"
                                                : "no OBU_STAMP");
    }

    vaDestroySurfaces(dpy, surfaces, SURFACES);
    vaDestroyContext(dpy, context);
    vaDestroyConfig(dpy, config);
    vaTerminate(dpy);
    free(plan.pictures);
    free(plan.blob);
    return failures ? 1 : 0;
}
