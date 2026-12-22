/* Build with "python tools/build.py --selftest": checks the decoder and the painter on the real (big-endian) CPU or in an emulator. */
/* In-emulator check of the decoder on the real big-endian CPU: decode a short High-profile stream and compare every picture's CRC with the host decoder's. */
#ifdef AVC_HALF
#include "half.h"
#else
#include "avcself.h"
#endif
static unsigned self_crc32(unsigned c, const unsigned char *p, unsigned n) { while (n--) { c ^= *p++; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1))); } return c; }
static int self_task(void)
{
    taskDelay(hz * 20);
    unsigned n = sizeof self_h264, st[64], cnt = 0;
    for (unsigned i = 0; i + 3 < n && cnt < 60; ++i) if (self_h264[i] == 0 && self_h264[i+1] == 0 && self_h264[i+2] == 1) { st[cnt++] = i; i += 2; }
    st[cnt] = n; unsigned first = 0; while (first < cnt && (self_h264[st[first] + 3] & 31) != 1 && (self_h264[st[first] + 3] & 31) != 5) ++first;
    varena_used = 0; unsigned w = 0, h = 0; unsigned t0 = now_ms();
    avcw_nocopy = 1; video_on = 1;
    int r = avcw_open(vid_al, vid_fr, 0, self_h264 + st[0], st[first] - st[0], &w, &h);
    NOTE("selftest: open rc=%d %ux%u arena %u KB in %u ms", r, w, h, varena_used >> 10, now_ms() - t0); if (r) return 0;
    unsigned au = st[0], pic_i = 0, ok = 0, bad = 0;
    for (unsigned i = first; i < cnt; ++i) {
        unsigned t = self_h264[st[i] + 3] & 31; if (t != 1 && t != 5) continue;
        avcw_pic_t p; unsigned t1 = now_ms(); int rr = avcw_decode(self_h264 + au, st[i + 1] - au, &p); unsigned dt = now_ms() - t1; au = st[i + 1];
        if (rr > 0) {
            unsigned c = ~0u; for (unsigned y = 0; y < p.h; ++y) c = self_crc32(c, p.y + y * p.ystrd, p.w);
            if (p.uvstep == 2) {
                static unsigned char tu[400], tv[400];
                for (unsigned y = 0; y < p.h / 2; ++y) { for (unsigned x = 0; x < p.w / 2; ++x) tu[x] = p.u[y * p.cstrd + 2 * x]; c = self_crc32(c, tu, p.w / 2); }
                for (unsigned y = 0; y < p.h / 2; ++y) { for (unsigned x = 0; x < p.w / 2; ++x) tv[x] = p.u[y * p.cstrd + 2 * x + 1]; c = self_crc32(c, tv, p.w / 2); }
            } else {
            for (unsigned y = 0; y < p.h / 2; ++y) c = self_crc32(c, p.u + y * p.cstrd, p.w / 2);
            for (unsigned y = 0; y < p.h / 2; ++y) c = self_crc32(c, p.v + y * p.cstrd, p.w / 2); }
            unsigned scale = p.w == W / 2 ? 2 : 1;
            video_fast = scale == 2;
            if (p.uvstep == 2 && p.w * scale == W && p.h * scale == H) {     /* macroblock painter against a plain full conversion of the same picture */
                static uint16_t refrow[W]; unsigned bad_rows = 0, mb0 = vid_mbs, diff_first = 0;
                unsigned bi_ = back; vid_acc_decode(); vid_show(&p);
                const uint16_t *shown = video_pixels[bi_];
                for (unsigned y = 0; y < H; ++y) {
                    const unsigned char *Yr = p.y + (y / scale) * p.ystrd, *UV = p.u + ((y / scale) >> 1) * p.cstrd; int diff = 0;
                    for (unsigned x = 0; x < p.w; x += 2) {
                        int u = (int)UV[x] - 128, v = (int)UV[x + 1] - 128; int rv = 409 * v + 128, gv = -100 * u - 208 * v + 128, bu = 516 * u + 128;
                        refrow[x] = vid_pixel565(vid_luma[Yr[x]], rv, gv, bu); refrow[x + 1] = vid_pixel565(vid_luma[Yr[x + 1]], rv, gv, bu);
                    }
                    for (unsigned x = 0; x < W; ++x) {
                        if (refrow[x / scale] != shown[y * W + x]) {
                            diff = 1;
                            if (!diff_first++) NOTE("selftest: first diff pic %u row %u x %u", pic_i, y, x);
                            break;
                        }
                    }
                    bad_rows += diff;
                }
                NOTE("selftest: painter pic %u: %u rows differ, %u of %u MBs painted, chg_ok %d", pic_i, bad_rows, vid_mbs - mb0, MBN / (scale * scale), avcw_chg_ok);
                NOTE("selftest: track pic %u: fast %u", pic_i, avcw_reused);
            }
            c = ~c; if (pic_i < sizeof self_crc / 4 && c == self_crc[pic_i]) ++ok; else ++bad;
            NOTE("selftest: picture %u crc %08x (want %08x) %u ms", pic_i, c, pic_i < sizeof self_crc / 4 ? self_crc[pic_i] : 0, dt); ++pic_i;
        } else NOTE("selftest: decode rc=%d err 0x%x", rr, p.err);
    }
    NOTE("selftest: %u pictures match, %u differ", ok, bad);
    {   /* the same stream through the real path: avcC -> ap_video_config, length-prefixed access units -> ap_video_frame -> video task -> screen */
        static unsigned char avcc[256], lp[65536]; unsigned a = 0, sps = 0, pps = 0;
        for (unsigned i = 0; i < cnt; ++i) { unsigned t = self_h264[st[i] + 3] & 31; if (t == 7 && !sps) sps = i + 1; if (t == 8 && !pps) pps = i + 1; }
        if (!sps || !pps) { NOTE("selftest: no SPS/PPS"); return 0; }
        unsigned sl = st[sps] - st[sps - 1] - 3, pl = st[pps] - st[pps - 1] - 3;
        avcc[a++] = 1; avcc[a++] = self_h264[st[sps - 1] + 4]; avcc[a++] = self_h264[st[sps - 1] + 5]; avcc[a++] = self_h264[st[sps - 1] + 6]; avcc[a++] = 0xff; avcc[a++] = 0xe1;
        avcc[a++] = (unsigned char)(sl >> 8); avcc[a++] = (unsigned char)sl; for (unsigned k = 0; k < sl; ++k) avcc[a++] = self_h264[st[sps - 1] + 3 + k];
        avcc[a++] = 1; avcc[a++] = (unsigned char)(pl >> 8); avcc[a++] = (unsigned char)pl; for (unsigned k = 0; k < pl; ++k) avcc[a++] = self_h264[st[pps - 1] + 3 + k];
        while (!ap_video_config(avcc, a)) taskDelay(1);
        unsigned fed = 0;
        for (unsigned i = first; i < cnt; ++i) {
            unsigned t = self_h264[st[i] + 3] & 31; if (t != 1 && t != 5) continue;
            unsigned l = st[i + 1] - st[i] - 3, o2 = 0;
            lp[o2++] = (unsigned char)(l >> 24); lp[o2++] = (unsigned char)(l >> 16); lp[o2++] = (unsigned char)(l >> 8); lp[o2++] = (unsigned char)l;
            for (unsigned k = 0; k < l; ++k) lp[o2++] = self_h264[st[i] + 3 + k];
            unsigned arrival = now_ms();
            while (!ap_video_frame(lp, o2, arrival)) taskDelay(1); ++fed;
        }
        taskDelay(hz * 5);
        NOTE("selftest: real path fed %u frames, %u shown, %u errors, queue r=%u w=%u", fed, vid_shown_n, vid_err_n, vq_r, vq_w);
    }
    return 0;
}
