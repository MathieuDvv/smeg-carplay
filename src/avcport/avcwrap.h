#ifndef AVCWRAP_H
#define AVCWRAP_H
typedef void *(*avcw_alloc_fn)(void *ctx, int align, int size);
typedef void (*avcw_free_fn)(void *ctx, void *p);
typedef struct { const unsigned char *y, *u, *v; unsigned w, h, ystrd, cstrd, err, calls, consumed, dflag, newseq, ptype, uvstep; } avcw_pic_t;
/* hdr: Annex B SPS+PPS. Returns 0 and the picture size, or a negative step number. */
int avcw_open(avcw_alloc_fn a, avcw_free_fn f, void *ctx, const unsigned char *hdr, unsigned n, unsigned *w, unsigned *h);
/* One access unit in Annex B form. Returns 1 when a picture came out (planar 4:2:0 in *pic), 0 when not, negative on error. */
int avcw_decode(const unsigned char *d, unsigned n, avcw_pic_t *pic);
extern int avcw_nocopy;
extern unsigned char avcw_chgp[2048]; extern int avcw_chg_ok, avcw_fast_en; void avcw_track_reset(void);
extern unsigned avcw_reused;                 /* macroblocks that needed neither prediction nor copy (for the self test) */
#endif
