/* Video: libavc (Apache-2.0, generic C: High profile, CABAC, 8x8 transform) decodes the phone's stream; the frame is converted to the screen format and shown directly (docs/video.md). */
#include <stddef.h>
#include "avcwrap.h"
#define VARENA (26u << 20)      /* libavc takes 7.5 MB at open and another 7.4 MB when the first frame is decoded (no frees) */
static unsigned char varena[VARENA] __attribute__((aligned(32)));
static unsigned varena_used;
void *malloc(unsigned n) { n = (n + 31u) & ~31u; if (varena_used + n > VARENA) return 0; void *p = varena + varena_used; varena_used += n; return p; }
void free(void *p) { (void)p; }
static void *vid_al(void *c, int align, int size)
{
    unsigned a = (unsigned)align < 32u ? 32u : (unsigned)align, s = ((unsigned)size + 31u) & ~31u, o = (varena_used + a - 1u) & ~(a - 1u);
    (void)c; if (o + s > VARENA) return 0;
    varena_used = o + s; unsigned char *p = varena + o; for (unsigned i = 0; i < s; ++i) p[i] = 0; return p;
}
static void vid_fr(void *c, void *p) { (void)c; (void)p; }
static int vdec;
static volatile int video_on;           /* the screen task leaves the display alone while this is set */
enum { VQ = 2 };
static volatile unsigned vq_r, vq_w;
static unsigned char vq_buf[VQ][262144];
static unsigned vq_len[VQ], vq_n[VQ], vq_generation[VQ];
static unsigned char vq_config[VQ];
static unsigned vq_arrival[VQ], vid_arrival, vid_last_show;
static unsigned vid_prev_ok, vid_prev_w, vid_prev_h;   /* the last picture went through the macroblock painter, and its size */
static unsigned vid_frames_n, vid_shown_n, vid_err_n, vid_nal_len, vid_profile;
static unsigned vid_w, vid_h;
static volatile unsigned touch_recent;
/* Only count frames received after a new press was sent. This bounds
 * the next visible update, not proof the phone rendered the gesture. */
static volatile unsigned touch_pending, touch_sent_at;
static void touch_frame(unsigned arrival)
{
    taskLock();
    if (touch_pending && (int)(arrival - touch_sent_at) >= 0) {
        touch_pending = 0;
    }
    taskUnlock();
}
static void vid_configure(const unsigned char *b, unsigned n)
{
    static unsigned char hdr[1024];
    vdec = 0; vid_prev_ok = 0;
    if (n < 8 || b[0] != 1) { NOTE("video: avcC not understood (%u bytes)", n); return; }
    vid_profile = b[1];
    NOTE("video: stream profile %u level %u", b[1], b[3]);
    unsigned p = 5, ns = b[p++] & 0x1fu, o = 0;
    for (unsigned i = 0; i < ns && p + 2 <= n; ++i) { unsigned l = (unsigned)b[p] << 8 | b[p + 1]; p += 2; if (p + l > n || o + 4 + l > sizeof hdr) return; hdr[o++] = 0; hdr[o++] = 0; hdr[o++] = 0; hdr[o++] = 1; for (unsigned k = 0; k < l; ++k) hdr[o++] = b[p + k]; p += l; }
    if (p >= n) return;
    unsigned np = b[p++];
    for (unsigned i = 0; i < np && p + 2 <= n; ++i) { unsigned l = (unsigned)b[p] << 8 | b[p + 1]; p += 2; if (p + l > n || o + 4 + l > sizeof hdr) return; hdr[o++] = 0; hdr[o++] = 0; hdr[o++] = 0; hdr[o++] = 1; for (unsigned k = 0; k < l; ++k) hdr[o++] = b[p + k]; p += l; }
    varena_used = 0;
    avcw_nocopy = 1;
    unsigned w = 0, h = 0; int r = avcw_open(vid_al, vid_fr, 0, hdr, o, &w, &h);
    if (r) { NOTE("video: decoder init failed, step %d, arena %u KB used", r, varena_used >> 10); return; }
    vdec = 1; vid_w = w; vid_h = h;
    NOTE("video: decoder ready, %ux%u, profile %u, arena %u of %u KB used", w, h, vid_profile, varena_used >> 10, VARENA >> 10);
}
static inline unsigned char clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (unsigned char)v; }
/* The full YUV byte range gives channel values from -277 to 534 after
   the shift. Both extremes occur in the blue channel. */
enum { VID_CLIP_MIN = -277, VID_CLIP_MAX = 534 };
static int vid_luma[256];
static unsigned char vid_clip[VID_CLIP_MAX - VID_CLIP_MIN + 1];
static int vid_color_ready;

static void vid_color_init(void)
{
    for (int y = 0; y < 256; ++y) vid_luma[y] = 298 * (y - 16);
    for (int v = VID_CLIP_MIN; v <= VID_CLIP_MAX; ++v)
        vid_clip[v - VID_CLIP_MIN] = clamp8(v);
    vid_color_ready = 1;
}

/* Macroblock-level painting: the decoder says which macroblocks of each picture may have changed (avcw_chgp). pacc collects that over pictures that were
 * decoded but not painted, pstale[b] says which macroblocks of RGB buffer b differ from the latest picture. Only those are converted and written. */
enum { MBW = W / 16, MBH = H / 16, MBN = MBW * MBH };
static unsigned char pacc[MBN], pstale[2][MBN];
static void vid_acc_decode(void) { if (avcw_chg_ok) { for (unsigned k = 0; k < MBN; ++k) pacc[k] |= avcw_chgp[k]; } else for (unsigned k = 0; k < MBN; ++k) pacc[k] = 1; }
static inline uint16_t vid_pixel565(int y, int r, int g, int b)
{
    const unsigned char *clip = vid_clip - VID_CLIP_MIN;
    unsigned red = clip[(y + r) >> 8], green = clip[(y + g) >> 8], blue = clip[(y + b) >> 8];
    return (uint16_t)(((red & 0xf8u) << 8) | ((green & 0xfcu) << 3) | (blue >> 3));
}
/* One aligned word holds two identical RGB565 pixels. Write each pair
 * to both scanlines directly, without reading the framebuffer back. */
typedef uint32_t pixel_pair __attribute__((may_alias));
static inline void vid_double(pixel_pair *d, uint16_t color)
{
    d[0] = d[W / 2] = (uint32_t)color * 0x10001u;
}
static unsigned vid_mbs;               /* macroblocks converted so far */
static inline __attribute__((always_inline)) int vid_show_mb(const avcw_pic_t *pc, int full, unsigned scale)
{
    uint16_t *dst = video_pixels[back];
    const unsigned w = W / scale, h = H / scale, blocks = MBN / (scale * scale);
    if (!vid_color_ready) vid_color_init();
    for (unsigned my = 0; my < h / 16; ++my) for (unsigned mx = 0; mx < w / 16; ++mx) {
        unsigned k = my * (w / 16) + mx;
        if (!(full | pacc[k] | pstale[back][k])) continue;
        ++vid_mbs;
        for (unsigned r = 0; r < 16; r += 2) {
            unsigned y = my * 16 + r, x = mx * 16;
            const unsigned char *top = pc->y + y * pc->ystrd + x;
            const unsigned char *bottom = top + pc->ystrd;
            const unsigned char *uv = pc->u + (y >> 1) * pc->cstrd + x;
            unsigned offset = y * w + x;
            for (unsigned i = 0; i < 16; i += 2) {
                int u = (int)uv[i] - 128, v = (int)uv[i + 1] - 128;
                int rv = 409 * v + 128, gv = -100 * u - 208 * v + 128, bu = 516 * u + 128;
                if (scale == 2) {
                    pixel_pair *d = (pixel_pair *)dst + y * W + x + i;
                    vid_double(d, vid_pixel565(vid_luma[top[i]], rv, gv, bu));
                    vid_double(d + 1, vid_pixel565(vid_luma[top[i + 1]], rv, gv, bu));
                    vid_double(d + W, vid_pixel565(vid_luma[bottom[i]], rv, gv, bu));
                    vid_double(d + W + 1, vid_pixel565(vid_luma[bottom[i + 1]], rv, gv, bu));
                } else {
                    dst[offset + i] = vid_pixel565(vid_luma[top[i]], rv, gv, bu);
                    dst[offset + i + 1] = vid_pixel565(vid_luma[top[i + 1]], rv, gv, bu);
                    dst[offset + W + i] = vid_pixel565(vid_luma[bottom[i]], rv, gv, bu);
                    dst[offset + W + i + 1] = vid_pixel565(vid_luma[bottom[i + 1]], rv, gv, bu);
                }
            }
        }
    }
    for (unsigned k = 0; k < blocks; ++k) { pstale[back ^ 1][k] |= full ? 1 : pacc[k]; pstale[back][k] = 0; pacc[k] = 0; }
    vid_prev_w = w; vid_prev_h = h; vid_prev_ok = 1;
    return display_flip(video_descriptor[back]);
}
/* The two sizes we ask the phone for go through the macroblock painter. Anything else is scaled pixel by pixel: slow, but it shows. */
static int vid_show(const avcw_pic_t *pc)
{
    unsigned w = pc->w, h = pc->h, step = pc->uvstep;
    if (!w || !h) return 0;
    int full = !vid_prev_ok || vid_prev_w != w || vid_prev_h != h;
    if (step == 2 && w == W / 2 && h == H / 2) return vid_show_mb(pc, full, 2);
    if (step == 2 && w == W && h == H) return vid_show_mb(pc, full, 1);
    memset(pstale, 1, sizeof pstale);
    vid_prev_ok = 0;
    if (!vid_color_ready) vid_color_init();
    uint16_t *dst = video_pixels[back];
    for (unsigned y = 0; y < H; ++y) {
        unsigned sy = y * h / H;
        const unsigned char *Yr = pc->y + sy * pc->ystrd, *Ur = pc->u + (sy >> 1) * pc->cstrd;
        const unsigned char *Vr = step == 2 ? Ur + 1 : pc->v + (sy >> 1) * pc->cstrd;
        for (unsigned x = 0; x < W; ++x) {
            unsigned sx = x * w / W, c = (sx >> 1) * step;
            int u = (int)Ur[c] - 128, v = (int)Vr[c] - 128;
            dst[y * W + x] = vid_pixel565(vid_luma[Yr[sx]], 409 * v + 128, -100 * u - 208 * v + 128, 516 * u + 128);
        }
    }
    return display_flip(video_descriptor[back]);
}
static void vid_disconnect(void)
{
    taskLock();
    ++vid_generation;
    touch_pending = 0;
    vid_nal_len = 0;
    if (!vid_painting) video_on = 0;
    taskUnlock();
}
static int ap_video_config(const unsigned char *b, unsigned n)
{
    if (vq_w - vq_r >= VQ) return 0;
    vid_nal_len = 0;
    if (n < 8 || b[0] != 1 || n > 1024) return 1;
    unsigned slot = vq_w % VQ;
    memcpy(vq_buf[slot], b, n);
    vq_config[slot] = 1;
    vq_generation[slot] = vid_generation;
    vq_len[slot] = n;
    vid_nal_len = (b[4] & 3u) + 1;
    ++vq_w;
    return 1;
}
static void vid_consume(unsigned char *au, unsigned o, unsigned n, unsigned generation);
static int vid_task(void)
{
    for (;;) {
        if (vq_r == vq_w) { taskDelay(1); continue; }
        unsigned i = vq_r % VQ, generation = vq_generation[i];
        if (generation == vid_generation) {
            if (vq_config[i]) vid_configure(vq_buf[i], vq_len[i]);
            else if (vdec) {
                vid_arrival = vq_arrival[i];
                vid_consume(vq_buf[i], vq_len[i], vq_n[i], generation);
            }
        }
        ++vq_r;
    }
}
static int ap_video_frame(const unsigned char *b, unsigned n, unsigned arrival_ms)       /* 1 = taken (or dropped), 0 = the queue is full, try again */
{
    if (vid_nal_len && vq_w - vq_r >= VQ) return 0;
    ++vid_frames_n;
    if (!vid_nal_len) return 1;
    unsigned slot = vq_w % VQ;
    unsigned char *au = vq_buf[slot];
    unsigned p = 0, o = 0, idr = 0;                       /* length-prefixed NAL units -> Annex B */
    while (p + vid_nal_len <= n) {
        unsigned l = 0; for (unsigned i = 0; i < vid_nal_len; ++i) l = l << 8 | b[p + i];
        p += vid_nal_len; if (!l || l > n - p) return 1;
        if (o + 4 + l > sizeof vq_buf[0]) { if (++vid_err_n <= 6) NOTE("video: access unit of %u bytes is too large", n); return 1; }
        idr |= (b[p] & 31u) == 5;
        au[o++] = 0; au[o++] = 0; au[o++] = 0; au[o++] = 1; memcpy(au + o, b + p, l); o += l; p += l;
    }
    if (!o || p != n) return 1;
    vq_arrival[slot] = arrival_ms;
    vq_config[slot] = 0;
    vq_generation[slot] = vid_generation;
    vq_len[slot] = o; vq_n[slot] = n | (idr << 31); ++vq_w;
    return 1;
}
/* Counters for the health line (health.inc). */
static volatile unsigned stat_shown, stat_decoded, stat_decode_max;
static void vid_consume(unsigned char *au, unsigned o, unsigned n, unsigned generation)
{
    unsigned idr = n >> 31;
    n &= 0x7fffffffu;
    avcw_pic_t pic;
    pic.err = 0;
    unsigned t0 = now_ms();
    int r = avcw_decode(au, o, &pic);
    unsigned dt = now_ms() - t0;
    if (dt > stat_decode_max) stat_decode_max = dt;
    if (vid_frames_n <= 3) NOTE("video: frame %u (%u bytes) decoded in %u ms, rc=%d", vid_frames_n, n, dt, r);
    if (r < 0 || pic.err) vid_prev_ok = 0;
    vid_acc_decode();
    if (r <= 0 || !pic.y) {
        if (++vid_err_n <= 8) NOTE("video: decoder rc=%d error 0x%x on frame %u", r, pic.err, vid_frames_n);
        return;
    }
    ++stat_decoded;
#ifndef AVC_SELFTEST
    /* Decode every reference. When a gesture has left us a full picture
     * behind, fold its dirty map into the next paint, never twice in a row. */
    static int deferred;
    unsigned now = now_ms();
    if (video_fast && !deferred && !idr && vid_prev_ok && touch_recent &&
        now - touch_recent < 250 &&
        (now - vid_arrival >= 70 || (touch_pending && (int)(vid_arrival - touch_sent_at) < 0)) &&
        vid_last_show && now - vid_last_show < 50 && vq_w - vq_r == VQ &&
        !vq_config[(vq_r + 1) % VQ] && vq_generation[(vq_r + 1) % VQ] == generation) {
        deferred = 1;
        return;
    }
    deferred = 0;
#else
    (void)idr;
#endif
    taskLock();
    int can_paint = generation == vid_generation && !ui_drawing;
    if (can_paint) { vid_painting = 1; paint_generation = generation; video_on = 1; }
    taskUnlock();
    if (!can_paint) return;
    if (pic.w != vid_w || pic.h != vid_h) { vid_w = pic.w; vid_h = pic.h; NOTE("video: picture %ux%u", pic.w, pic.h); }
    int displayed = vid_show(&pic);
    taskLock();
    vid_painting = 0;
    if (generation != vid_generation) {
        video_on = 0;
        vid_prev_ok = 0;
        displayed = 0;
    }
    taskUnlock();
    if (!displayed) return;
    vid_last_show = now_ms();
    ++stat_shown;
    if (touch_pending) touch_frame(vid_arrival);
    if (++vid_shown_n == 1) NOTE("video: first picture shown");
}
