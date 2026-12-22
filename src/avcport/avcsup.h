/* Declarations libavc expects from the C library (included with -include for the libavc objects only). */
#ifndef AVCSUP_H
#define AVCSUP_H
typedef __SIZE_TYPE__ size_t;
int snprintf(char *s, size_t n, const char *fmt, ...);
void qsort(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *));
size_t strnlen(const char *s, size_t n);
extern unsigned char avcw_chg[2048], avcw_chgp[2048], avcw_prevchg[2048], avcw_stale[32][2048];
extern int avcw_L, avcw_mbs, avcw_chg_ok, avcw_prev_nonref, avcw_fast_en; void avcw_track_reset(void); extern unsigned avcw_reused;
extern int avcw_nocopy; extern unsigned char *avcw_dpb[3]; extern unsigned avcw_dpbs[3], avcw_dpb_w, avcw_dpb_h;
#endif
