/* Thin wrapper around libavc's decoder (High profile, CABAC, 8x8 transform...) for the module and for the PC test.
 * One decoder at a time; memory comes from the caller's allocator (an arena in the module). */
#include <stddef.h>
#include <string.h>
#include "ih264_typedefs.h"
#include "iv.h"
#include "ivd.h"
#include "ih264d.h"
#include "avcwrap.h"

extern IV_API_CALL_STATUS_T ih264d_api_function(iv_obj_t *, void *, void *);

static iv_obj_t *codec;
static unsigned char *outbuf;
static unsigned out_sz[3], out_wd, pic_w, pic_h;
unsigned avcw_reused;
/* Change tracking: avcw_chg[mb] = 1 when this picture's macroblock may differ from the most recent reference picture (neighbours included);
 * avcw_stale[buf][mb] = 1 when picture buffer buf may differ from that reference picture. A skipped macroblock with no motion that points at that
 * reference and whose buffer is not stale already holds the right pixels, so no prediction and no copy is needed. */
unsigned char avcw_chg[2048], avcw_chgp[2048], avcw_prevchg[2048], avcw_stale[32][2048];
int avcw_L = -1, avcw_mbs, avcw_chg_ok, avcw_prev_nonref, avcw_fast_en = 1;
void avcw_track_reset(void)
{
    memset(avcw_stale, 1, sizeof avcw_stale);
    avcw_L = -1;
    avcw_chg_ok = 0;
    avcw_prev_nonref = 0;
    memset(avcw_prevchg, 1, sizeof avcw_prevchg);
}
int avcw_nocopy; unsigned char *avcw_dpb[3]; unsigned avcw_dpbs[3], avcw_dpb_w, avcw_dpb_h;
static avcw_alloc_fn al; static avcw_free_fn fr; static void *actx;

static void *c_alloc(void *c, WORD32 align, WORD32 size) { return al(actx, align, size); }
static void c_free(void *c, void *p) { if (fr) fr(actx, p); }

static int ctl_mode(unsigned mode, unsigned disp_wd)
{
    ih264d_ctl_set_config_ip_t ip; ih264d_ctl_set_config_op_t op;
    memset(&ip, 0, sizeof ip); memset(&op, 0, sizeof op);
    ip.s_ivd_ctl_set_config_ip_t.u4_disp_wd = disp_wd;
    ip.s_ivd_ctl_set_config_ip_t.e_frm_skip_mode = IVD_SKIP_NONE;
    ip.s_ivd_ctl_set_config_ip_t.e_frm_out_mode = IVD_DECODE_FRAME_OUT;     /* decode order = display order (no B-frames): no reorder delay, a still picture shows at once */
    ip.s_ivd_ctl_set_config_ip_t.e_vid_dec_mode = (IVD_VIDEO_DECODE_MODE_T)mode;
    ip.s_ivd_ctl_set_config_ip_t.e_cmd = IVD_CMD_VIDEO_CTL;
    ip.s_ivd_ctl_set_config_ip_t.e_sub_cmd = IVD_CMD_CTL_SETPARAMS;
    ip.s_ivd_ctl_set_config_ip_t.u4_size = sizeof ip;
    op.s_ivd_ctl_set_config_op_t.u4_size = sizeof op;
    return ih264d_api_function(codec, &ip, &op) == IV_SUCCESS ? 0 : -1;
}

static int dec(const unsigned char *d, unsigned n, ih264d_video_decode_op_t *op)
{
    ih264d_video_decode_ip_t ip; avcw_dpb[0] = 0;
    memset(&ip, 0, sizeof ip); memset(op, 0, sizeof *op);
    ivd_video_decode_ip_t *i = &ip.s_ivd_video_decode_ip_t;
    i->e_cmd = IVD_CMD_VIDEO_DECODE; i->u4_ts = 0; i->pv_stream_buffer = (void *)d; i->u4_num_Bytes = n; i->u4_size = sizeof ip;
    for (int k = 0; k < 3; ++k) { i->s_out_buffer.u4_min_out_buf_size[k] = out_sz[k]; i->s_out_buffer.pu1_bufs[k] = 0; }
    if (outbuf) { i->s_out_buffer.pu1_bufs[0] = outbuf; i->s_out_buffer.pu1_bufs[1] = outbuf + out_sz[0]; i->s_out_buffer.pu1_bufs[2] = outbuf + out_sz[0] + out_sz[1]; i->s_out_buffer.u4_num_bufs = 3; }
    op->s_ivd_video_decode_op_t.u4_size = sizeof *op;
    return ih264d_api_function(codec, &ip, op) == IV_SUCCESS ? 0 : -1;
}

int avcw_open(avcw_alloc_fn a, avcw_free_fn f, void *ctx, const unsigned char *hdr, unsigned n, unsigned *w, unsigned *h)
{
    al = a; fr = f; actx = ctx; codec = 0; outbuf = 0; avcw_track_reset();
    ih264d_create_ip_t cip; ih264d_create_op_t cop;
    memset(&cip, 0, sizeof cip); memset(&cop, 0, sizeof cop);
    cip.s_ivd_create_ip_t.e_cmd = IVD_CMD_CREATE;
    cip.s_ivd_create_ip_t.u4_share_disp_buf = 0;
    cip.s_ivd_create_ip_t.e_output_format = IV_YUV_420P;
    cip.s_ivd_create_ip_t.pf_aligned_alloc = c_alloc; cip.s_ivd_create_ip_t.pf_aligned_free = c_free;
    cip.s_ivd_create_ip_t.pv_mem_ctxt = 0;
    cip.s_ivd_create_ip_t.u4_size = sizeof cip; cop.s_ivd_create_op_t.u4_size = sizeof cop;
    cip.u4_enable_frame_info = 0; cip.u4_keep_threads_active = 0; cip.u4_disable_ref_retention = 0;
    if (ih264d_api_function(0, &cip, &cop) != IV_SUCCESS) return -1;
    codec = (iv_obj_t *)cop.s_ivd_create_op_t.pv_handle;
    codec->pv_fxns = (void *)ih264d_api_function; codec->u4_size = sizeof(iv_obj_t);
    if (ctl_mode(IVD_DECODE_HEADER, 0)) return -2;
    /* the SPS/PPS; the header pass may need a second call when it stops after the SPS */
    ih264d_video_decode_op_t op; unsigned off = 0, guard = 0; pic_w = pic_h = 0;
    while (off < n && guard++ < 16) {       /* header mode stops after each parameter set: feed them all (SPS, then PPS) */
        int r = dec(hdr + off, n - off, &op); unsigned c = op.s_ivd_video_decode_op_t.u4_num_bytes_consumed;
        if (!pic_w && !r) { pic_w = op.s_ivd_video_decode_op_t.u4_pic_wd; pic_h = op.s_ivd_video_decode_op_t.u4_pic_ht; }
        if (!c) break; off += c;
    }
    if (!pic_w || !pic_h) return -4;
    ivd_ctl_getbufinfo_ip_t bip; ivd_ctl_getbufinfo_op_t bop;
    memset(&bip, 0, sizeof bip); memset(&bop, 0, sizeof bop);
    bip.e_cmd = IVD_CMD_VIDEO_CTL; bip.e_sub_cmd = IVD_CMD_CTL_GETBUFINFO; bip.u4_size = sizeof bip; bop.u4_size = sizeof bop;
    if (ih264d_api_function(codec, &bip, &bop) != IV_SUCCESS) return -5;
    out_sz[0] = bop.u4_min_out_buf_size[0]; out_sz[1] = bop.u4_min_out_buf_size[1]; out_sz[2] = bop.u4_min_out_buf_size[2];
    outbuf = al(actx, 32, (int)(out_sz[0] + out_sz[1] + out_sz[2]));
    if (!outbuf) return -6;
    out_wd = pic_w;
    if (ctl_mode(IVD_DECODE_FRAME, out_wd)) return -7;
    *w = pic_w; *h = pic_h;
    return 0;
}

int avcw_decode(const unsigned char *d, unsigned n, avcw_pic_t *pic)
{
    unsigned off = 0; int guard = 0; avcw_chg_ok = 0;
    pic->w = pic->h = 0; pic->uvstep = 1; pic->y = pic->u = pic->v = 0; pic->calls = pic->consumed = pic->dflag = pic->newseq = pic->ptype = pic->err = 0;
    while (off < n && guard++ < 64) {
        ih264d_video_decode_op_t op;
        int r = dec(d + off, n - off, &op);
        ivd_video_decode_op_t *o = &op.s_ivd_video_decode_op_t;
        unsigned c = o->u4_num_bytes_consumed; ++pic->calls; pic->consumed += c; pic->dflag |= o->u4_frame_decoded_flag << 1 | 0; pic->newseq |= o->u4_new_seq; pic->ptype = (unsigned)o->e_pic_type; if (o->u4_error_code) pic->err = o->u4_error_code;
        if ((r || o->u4_error_code) &&
            ((o->u4_error_code & 0xff) != 0x91 || o->u4_frame_decoded_flag)) {
            avcw_track_reset();
        }
        if (o->u4_output_present) {
            if (avcw_nocopy) {
                if (!avcw_dpb[0]) { avcw_track_reset(); return -1; }
                pic->y = avcw_dpb[0]; pic->u = avcw_dpb[1]; pic->v = avcw_dpb[2];
                pic->w = avcw_dpb_w; pic->h = avcw_dpb_h;
                pic->ystrd = avcw_dpbs[0]; pic->cstrd = avcw_dpbs[1]; pic->uvstep = 2;
            } else {
                pic->y = outbuf; pic->u = outbuf + out_sz[0]; pic->v = outbuf + out_sz[0] + out_sz[1];
                pic->w = pic_w; pic->h = pic_h; pic->ystrd = out_wd; pic->cstrd = out_wd / 2;
            }
            return 1; /* Borrowed pixels are valid until the next decode call. */
        }
        if (r && !c) { pic->err = o->u4_error_code ? o->u4_error_code : 1; return -1; }
        off += c ? c : n;
    }
    return 0;
}
