/* AirPlay/CarPlay receiver core in plain C, single task, no allocation. Included by carplay.c (module) and by the tests on the PC.
 * Follows AllPlay (GPL-3.0) core/projection/carplay/airplay: pair-setup (SRP-6a 3072/SHA-512, PIN 3939), pair-verify (X25519 + Ed25519),
 * encrypted RTSP control, event channel, video data stream, audio RTP, NTP timing. The host (carplay.c) provides:
 *   APLOG(fmt,...)  ap_rand(buf,n)  ap_now_ms()  ap_tcp_send(i,buf,n)  ap_tcp_close(i)  ap_event_send(buf,n)  ap_udp_send(i,buf,n)
 *   ap_video_config(avcc,n)  ap_video_frame(annexb,n)   ap_audio(pcm,n,sample,format,voice)
 * and calls ap_tcp_event / ap_udp_rx / ap_tick. TCP connection index: 0 RTSP, 1 events, 2 video. UDP index: 0 timing, 1 audio data,
 * 2 audio control, 3 keep-alive. */
#include "monocypher.h"
#include "optional/monocypher-ed25519.h"

typedef unsigned char ub;
typedef unsigned int u32;
typedef unsigned long long u64;

static void ap_cpy(void *d, const void *s, unsigned n) { ub *a = d; const ub *b = s; while (n--) *a++ = *b++; }
static void ap_set(void *d, int v, unsigned n) { ub *a = d; while (n--) *a++ = (ub)v; }
static int ap_cmp(const void *x, const void *y, unsigned n) { const ub *a = x, *b = y; while (n--) { if (*a != *b) return *a < *b ? -1 : 1; ++a; ++b; } return 0; }
static unsigned ap_len(const char *s) { unsigned n = 0; while (s[n]) ++n; return n; }

/* ---------- SRP-6a, 3072-bit group, SHA-512 (variable time: fixed public PIN) ---------- */
#define NL 96
static const char ap_N_hex[] =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
    "4FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7EDEE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF05"
    "98DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB9ED529077096966D670C354E4ABC9804F1746C08CA18217C32905E462E36CE3B"
    "E39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF6955817183995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D04507A33"
    "A85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7DB3970F85A6E1E4C7ABF5AE8CDB0933D71E8C94E04A25619DCEE3D2261AD2EE6BF12FFA06D98A0864"
    "D87602733EC86A64521F2B18177B200CBBE117577A615D6C770988C0BAD946E208E24FA074E5AB3143DB5BFCE0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF";
static ub ap_Nb[384];
static u32 bnN[NL], bnR2[NL], bnN0;
static int bn_ready;

static void bn_from_be(u32 *r, const ub *b, unsigned n) { ap_set(r, 0, NL * 4); for (unsigned j = 0; j < n && j < 384; ++j) r[j / 4] |= (u32)b[n - 1 - j] << (8 * (j % 4)); }
static void bn_to_be(ub *out, const u32 *a) { for (unsigned j = 0; j < 384; ++j) out[383 - j] = (ub)(a[j / 4] >> (8 * (j % 4))); }
static int bn_ge(const u32 *a, const u32 *b) { for (int i = NL - 1; i >= 0; --i) if (a[i] != b[i]) return a[i] > b[i]; return 1; }
static void bn_sub(u32 *a, const u32 *b) { u64 br = 0; for (int i = 0; i < NL; ++i) { u64 t = (u64)a[i] - b[i] - br; a[i] = (u32)t; br = (t >> 63) & 1; } }
static u32 bn_add(u32 *a, const u32 *b) { u64 c = 0; for (int i = 0; i < NL; ++i) { u64 t = (u64)a[i] + b[i] + c; a[i] = (u32)t; c = t >> 32; } return (u32)c; }
static void bn_modred(u32 *a, u32 carry) { if (carry || bn_ge(a, bnN)) bn_sub(a, bnN); }
/* r = a*b*R^-1 mod N, R = 2^3072 (CIOS Montgomery) */
static void bn_mont(u32 *r, const u32 *a, const u32 *b)
{
    u32 t[NL + 2]; ap_set(t, 0, sizeof t);
    for (int i = 0; i < NL; ++i) {
        u64 c = 0;
        for (int j = 0; j < NL; ++j) { u64 s = (u64)t[j] + (u64)a[j] * b[i] + c; t[j] = (u32)s; c = s >> 32; }
        u64 s = (u64)t[NL] + c; t[NL] = (u32)s; t[NL + 1] = (u32)(s >> 32);
        u32 m = t[0] * bnN0;
        c = ((u64)t[0] + (u64)m * bnN[0]) >> 32;
        for (int j = 1; j < NL; ++j) { s = (u64)t[j] + (u64)m * bnN[j] + c; t[j - 1] = (u32)s; c = s >> 32; }
        s = (u64)t[NL] + c; t[NL - 1] = (u32)s; t[NL] = t[NL + 1] + (u32)(s >> 32);
    }
    for (int i = 0; i < NL; ++i) r[i] = t[i];
    bn_modred(r, t[NL]);
}
static void bn_init(void)
{
    if (bn_ready) return;
    for (int i = 0; i < 384; ++i) { unsigned h = ap_N_hex[2 * i], l = ap_N_hex[2 * i + 1];
        h = h <= '9' ? h - '0' : h - 'A' + 10; l = l <= '9' ? l - '0' : l - 'A' + 10; ap_Nb[i] = (ub)(h << 4 | l); }
    bn_from_be(bnN, ap_Nb, 384);
    u32 inv = 1; for (int i = 0; i < 5; ++i) inv *= 2 - bnN[0] * inv;       /* inverse mod 2^32 */
    bnN0 = (u32)0 - inv;
    /* R mod N = 2^3072 - N (N has its top bits set), then double 3072 times to get R^2 mod N */
    u32 x[NL]; ap_set(x, 0, sizeof x);
    for (int i = 0; i < NL; ++i) x[i] = ~bnN[i];
    { u32 one[NL]; ap_set(one, 0, sizeof one); one[0] = 1; bn_add(x, one); }        /* x = 2^3072 - N */
    for (int k = 0; k < 3072; ++k) { u32 c = 0; for (int i = 0; i < NL; ++i) { u32 n = x[i] >> 31; x[i] = x[i] << 1 | c; c = n; } bn_modred(x, c); }
    for (int i = 0; i < NL; ++i) bnR2[i] = x[i];
    bn_ready = 1;
}
static void bn_mulmod(u32 *r, const u32 *a, const u32 *b) { u32 t[NL]; bn_mont(t, a, b); bn_mont(r, t, bnR2); }
static void bn_addmod(u32 *r, const u32 *b) { u32 c = bn_add(r, b); bn_modred(r, c); }
static void bn_expmod(u32 *r, const u32 *base, const ub *e, unsigned elen)
{
    u32 bm[NL], acc[NL], one[NL]; ap_set(one, 0, sizeof one); one[0] = 1;
    bn_mont(bm, base, bnR2); bn_mont(acc, one, bnR2);
    for (unsigned i = 0; i < elen; ++i) for (int bit = 7; bit >= 0; --bit) {
        bn_mont(acc, acc, acc);
        if (e[i] >> bit & 1) bn_mont(acc, acc, bm);
    }
    bn_mont(r, acc, one);
}

static void sha512_of(ub out[64], const ub *a, unsigned an, const ub *b, unsigned bn, const ub *c, unsigned cn)
{
    crypto_sha512_ctx x; crypto_sha512_init(&x);
    if (an) crypto_sha512_update(&x, a, an);
    if (bn) crypto_sha512_update(&x, b, bn);
    if (cn) crypto_sha512_update(&x, c, cn);
    crypto_sha512_final(&x, out);
}
static unsigned minbytes(ub *out, const u32 *a)       /* big-endian without leading zeros */
{
    ub full[384]; bn_to_be(full, a); unsigned s = 0; while (s < 383 && !full[s]) ++s;
    ap_cpy(out, full + s, 384 - s); return 384 - s;
}

static struct { int have; ub salt[16], B[384], b[32]; u32 v[NL], bnum[NL]; ub K[64]; int verified; } srp;

static void srp_begin(void)
{
    bn_init(); ap_set(&srp, 0, sizeof srp);
    ap_rand(srp.salt, 16); ap_rand(srp.b, 32);
    ub gpad[384]; ap_set(gpad, 0, 384); gpad[383] = 5;
    ub kh[64]; sha512_of(kh, ap_Nb, 384, gpad, 384, 0, 0);
    ub inner[64]; sha512_of(inner, (const ub *)"Pair-Setup:3939", 15, 0, 0, 0, 0);
    ub xh[64]; sha512_of(xh, srp.salt, 16, inner, 64, 0, 0);
    u32 g[NL]; ap_set(g, 0, sizeof g); g[0] = 5;
    bn_expmod(srp.v, g, xh, 64);
    u32 gb[NL], k[NL], kv[NL]; bn_expmod(gb, g, srp.b, 32);
    bn_from_be(k, kh, 64); bn_mulmod(kv, k, srp.v); bn_addmod(kv, gb);
    bn_to_be(srp.B, kv); srp.have = 1;
}
/* returns 1 and fills K (64) and M2 (64) when the client proof M1 is right */
static int srp_verify(const ub *A, const ub *M1, ub *M2)
{
    if (!srp.have) return 0;
    u32 a[NL]; bn_from_be(a, A, 384);
    { u32 t[NL]; for (int i = 0; i < NL; ++i) t[i] = a[i]; bn_modred(t, 0); int z = 1; for (int i = 0; i < NL; ++i) if (t[i]) z = 0; if (z) return 0; }
    ub uh[64]; sha512_of(uh, A, 384, srp.B, 384, 0, 0);
    u32 vu[NL], S[NL]; bn_expmod(vu, srp.v, uh, 64); bn_mulmod(S, a, vu); bn_expmod(S, S, srp.b, 32);
    ub sb[384]; unsigned sn = minbytes(sb, S);
    sha512_of(srp.K, sb, sn, 0, 0, 0, 0);
    ub hn[64], hg[64], nb[384]; unsigned nn = minbytes(nb, bnN); ub g1 = 5;
    sha512_of(hn, nb, nn, 0, 0, 0, 0); sha512_of(hg, &g1, 1, 0, 0, 0, 0);
    ub xr[64]; for (int i = 0; i < 64; ++i) xr[i] = hn[i] ^ hg[i];
    ub hu[64]; sha512_of(hu, (const ub *)"Pair-Setup", 10, 0, 0, 0, 0);
    crypto_sha512_ctx x; crypto_sha512_init(&x);
    crypto_sha512_update(&x, xr, 64); crypto_sha512_update(&x, hu, 64); crypto_sha512_update(&x, srp.salt, 16);
    crypto_sha512_update(&x, A, 384); crypto_sha512_update(&x, srp.B, 384); crypto_sha512_update(&x, srp.K, 64);
    ub exp[64]; crypto_sha512_final(&x, exp);
    if (crypto_verify64(exp, M1)) return 0;
    crypto_sha512_init(&x); crypto_sha512_update(&x, A, 384); crypto_sha512_update(&x, M1, 64); crypto_sha512_update(&x, srp.K, 64);
    crypto_sha512_final(&x, M2); srp.verified = 1; return 1;
}

/* ---------- helpers: HKDF, AEAD records, TLV8 ---------- */
static void ap_hkdf(ub *out, unsigned on, const ub *ikm, unsigned in, const char *salt, const char *info)
{
    crypto_sha512_hkdf(out, on, ikm, in, (const ub *)salt, ap_len(salt), (const ub *)info, ap_len(info));
}
static void ap_hkdf_id(ub *out, const ub *ikm, const char *salt, const char *id, const char *info)
{
    char s[64]; unsigned n = ap_len(salt); ap_cpy(s, salt, n); unsigned m = ap_len(id); ap_cpy(s + n, id, m); s[n + m] = 0;
    ap_hkdf(out, 32, ikm, 32, s, info);
}
static void ap_nonce_label(ub n[12], const char *l) { ap_set(n, 0, 12); for (int i = 0; i < 8 && l[i]; ++i) n[4 + i] = (ub)l[i]; }
static void ap_nonce_ctr(ub n[12], u64 c) { ap_set(n, 0, 12); for (int i = 0; i < 8; ++i) n[4 + i] = (ub)(c >> (8 * i)); }
/* sealed = ciphertext || 16-byte tag */
static void ap_seal(ub *out, const ub key[32], const ub nonce[12], const ub *aad, unsigned an, const ub *pt, unsigned n)
{
    crypto_aead_ctx c; crypto_aead_init_ietf(&c, key, nonce);
    crypto_aead_write(&c, out, out + n, aad, an, pt, n); crypto_wipe(&c, sizeof c);
}
static int ap_open(ub *out, const ub key[32], const ub nonce[12], const ub *aad, unsigned an, const ub *ct, unsigned n /* with tag */)
{
    if (n < 16) return -1;
    crypto_aead_ctx c; crypto_aead_init_ietf(&c, key, nonce);
    int r = crypto_aead_read(&c, out, ct + n - 16, aad, an, ct, n - 16); crypto_wipe(&c, sizeof c); return r;
}

enum { T_METHOD = 0, T_IDENT = 1, T_SALT = 2, T_PUBKEY = 3, T_PROOF = 4, T_ENC = 5, T_STATE = 6, T_ERROR = 7, T_SIG = 10 };
/* TLV8 value lookup: joins adjacent fragments of the same type into out; returns total length or -1 if the type is absent */
static int tlv_get(const ub *b, unsigned n, unsigned type, ub *out, unsigned cap)
{
    int total = -1; unsigned p = 0;
    while (p + 2 <= n) {
        unsigned t = b[p], l = b[p + 1]; if (p + 2 + l > n) break;
        if (t == type) { if (total < 0) total = 0; if ((unsigned)total + l <= cap) ap_cpy(out + total, b + p + 2, l); total += (int)l; }
        p += 2 + l;
    }
    return total;
}
static unsigned tlv_put(ub *o, unsigned at, unsigned type, const ub *v, unsigned n)
{
    do { unsigned c = n > 255 ? 255 : n; o[at++] = (ub)type; o[at++] = (ub)c; ap_cpy(o + at, v, c); at += c; v += c; n -= c; } while (n);
    return at;
}

/* ---------- minimal binary plist: read (bplist00) and write ---------- */
typedef struct { const ub *d; unsigned n, ntab, osz, rsz, root, otab; } bp_t;
static unsigned bp_be(const ub *p, unsigned s) { unsigned v = 0; while (s--) v = v << 8 | *p++; return v; }
static int bp_open(bp_t *b, const ub *d, unsigned n)
{
    if (n < 40 || ap_cmp(d, "bplist00", 8)) return 0;
    const ub *t = d + n - 32; b->d = d; b->n = n; b->osz = t[6]; b->rsz = t[7]; b->ntab = bp_be(t + 12, 4); b->root = bp_be(t + 20, 4); b->otab = bp_be(t + 28, 4);
    return b->osz && b->osz <= 4 && b->rsz && b->rsz <= 4 && b->otab < n && b->otab + b->ntab * b->osz <= n;
}
static unsigned bp_off(const bp_t *b, unsigned i) { return i < b->ntab ? bp_be(b->d + b->otab + i * b->osz, b->osz) : b->n; }
static unsigned bp_hdr(const bp_t *b, unsigned o, unsigned *kind, unsigned *cnt)       /* returns the offset of the payload */
{
    if (o >= b->n) { *kind = 0xff; *cnt = 0; return o; }
    unsigned m = b->d[o]; *kind = m >> 4; unsigned c = m & 15; o++;
    if (*kind != 0 && *kind != 1 ? c == 15 : 0) { unsigned k = b->d[o] & 15; unsigned sz = 1u << k; *cnt = bp_be(b->d + o + 1, sz); o += 1 + sz; } else *cnt = c;
    return o;
}
static u64 bp_int(const bp_t *b, unsigned obj)
{
    unsigned o = bp_off(b, obj); if (o >= b->n) return 0; unsigned m = b->d[o];
    if ((m >> 4) == 0) return m == 9;                          /* true */
    if ((m >> 4) != 1) return 0; unsigned sz = 1u << (m & 15); u64 v = 0; for (unsigned i = 0; i < sz && i < 8; ++i) v = v << 8 | b->d[o + 1 + i]; return v;
}
static unsigned bp_count(const bp_t *b, unsigned obj) { unsigned k, c; bp_hdr(b, bp_off(b, obj), &k, &c); return c; }
static int bp_dict_get(const bp_t *b, unsigned dict, const char *key, unsigned *out)
{
    unsigned k, c, o = bp_hdr(b, bp_off(b, dict), &k, &c); if (k != 0xd) return 0;
    for (unsigned i = 0; i < c; ++i) {
        unsigned ko = bp_off(b, bp_be(b->d + o + i * b->rsz, b->rsz)), kk, kc; unsigned ks = bp_hdr(b, ko, &kk, &kc);
        if ((kk == 5 || kk == 6) && kc == ap_len(key) && !ap_cmp(b->d + ks, key, kc)) { *out = bp_be(b->d + o + (c + i) * b->rsz, b->rsz); return 1; }
    }
    return 0;
}
static int bp_arr_get(const bp_t *b, unsigned arr, unsigned i, unsigned *out)
{
    unsigned k, c, o = bp_hdr(b, bp_off(b, arr), &k, &c); if (k != 0xa || i >= c) return 0;
    *out = bp_be(b->d + o + i * b->rsz, b->rsz); return 1;
}
static int bp_str(const bp_t *b, unsigned obj, char *out, unsigned cap)
{
    unsigned k, c, o = bp_hdr(b, bp_off(b, obj), &k, &c); if (k != 5 && k != 6 && k != 4) return -1;
    if (k == 6) { unsigned n = 0; for (unsigned i = 0; i < c && n + 1 < cap; ++i) out[n++] = (char)b->d[o + 2 * i + 1]; out[n] = 0; return (int)n; }
    unsigned n = c < cap - 1 ? c : cap - 1; ap_cpy(out, b->d + o, n); out[n] = 0; return (int)n;
}

/* Writer: objects are appended, containers refer to earlier objects by index (1-byte refs, fewer than 256 objects). */
typedef struct { ub buf[1024]; unsigned n, off[64], cnt; } bw_t;
static unsigned bw_obj(bw_t *w, const ub *d, unsigned n) { w->off[w->cnt] = w->n; ap_cpy(w->buf + w->n, d, n); w->n += n; return w->cnt++; }
static unsigned bw_int(bw_t *w, u64 v) { ub b[9]; unsigned n; if (v < 256) { b[0] = 0x10; b[1] = (ub)v; n = 2; } else if (v < 65536) { b[0] = 0x11; b[1] = (ub)(v >> 8); b[2] = (ub)v; n = 3; } else if (!(v >> 32)) { b[0] = 0x12; b[1] = (ub)(v >> 24); b[2] = (ub)(v >> 16); b[3] = (ub)(v >> 8); b[4] = (ub)v; n = 5; } else { b[0] = 0x13; for (int i = 0; i < 8; ++i) b[1 + i] = (ub)(v >> (56 - 8 * i)); n = 9; } return bw_obj(w, b, n); }
static unsigned bw_str(bw_t *w, const char *s) { ub b[48]; unsigned n = ap_len(s), k = 0; if (n < 15) b[k++] = (ub)(0x50 | n); else { b[k++] = 0x5f; b[k++] = 0x10; b[k++] = (ub)n; } ap_cpy(b + k, s, n); return bw_obj(w, b, k + n); }
static unsigned bw_data(bw_t *w, const ub *d, unsigned n) { ub b[40]; b[0] = (ub)(0x40 | n); ap_cpy(b + 1, d, n); return bw_obj(w, b, n + 1); }
static unsigned bw_cont(bw_t *w, ub marker, const unsigned *items, unsigned n) { ub b[40]; b[0] = (ub)(marker | n); for (unsigned i = 0; i < n; ++i) b[1 + i] = (ub)items[i]; return bw_obj(w, b, n + 1); }
static unsigned bw_dict(bw_t *w, const unsigned *k, const unsigned *v, unsigned n) { ub b[40]; b[0] = (ub)(0xd0 | n); for (unsigned i = 0; i < n; ++i) { b[1 + i] = (ub)k[i]; b[1 + n + i] = (ub)v[i]; } return bw_obj(w, b, 1 + 2 * n); }
static unsigned bw_finish(bw_t *w, unsigned root, ub *out)
{
    unsigned n = 0; ap_cpy(out, "bplist00", 8); n = 8; ap_cpy(out + n, w->buf, w->n); unsigned base = n; n += w->n;
    unsigned otab = n; for (unsigned i = 0; i < w->cnt; ++i) { out[n++] = (ub)((w->off[i] + base) >> 8); out[n++] = (ub)(w->off[i] + base); }
    ap_set(out + n, 0, 32); out[n + 6] = 2; out[n + 7] = 1; out[n + 15] = (ub)w->cnt; out[n + 23] = (ub)root; out[n + 30] = (ub)(otab >> 8); out[n + 31] = (ub)otab; return n + 32;
}

/* ---------- the receiver ---------- */
#define AP_RB 24000
#define AP_PB 16000
#define AP_VB 400000
typedef struct {
    ub key[32];
    u64 conn_id;
    unsigned type, format;
} ApAudioStream;
static struct {
    int have_id, have_pair, enc, enc_pending, setup_done;
    ub acc_sk[64], acc_pk[32]; char acc_pi[48];
    ub ctl_ltpk[32]; char ctl_id[48];
    ub eph_pk[32], eph_sk[32], cli_pk[32], shared[32], encK[32], rk[32], wk[32];
    u64 rc, wc;
    ub rbuf[AP_RB]; unsigned rn;
    ub pbuf[AP_PB]; unsigned pn;
    ub out[8192];
    const ub *info; unsigned info_n;
    /* event channel */
    volatile unsigned ev_generation;
    ub ek_r[32], ek_w[32]; u64 erc, ewc; ub erb[4096]; unsigned ern; ub epb[4096]; unsigned epn; volatile int ev_up; unsigned ev_cseq;
    unsigned siri_cseq[8];
    /* video */
    ub vkey[32]; u64 vctr; int v_have; ub *vb; unsigned vn, v_arr_ms; int vhold; unsigned v_frames;
    /* audio */
    ApAudioStream media, speech; unsigned a_pkts, a_bad;
} ap;
static ub ap_video_buf[AP_VB];

static void ap_u64dec(char *o, u64 v)    /* no 64-bit division on this kernel build: long division by 10, bit by bit */
{
    unsigned hi = (unsigned)(v >> 32), lo = (unsigned)v; char t[24]; int k = 0;
    do { unsigned rem = 0, nh = 0, nl = 0;
        for (int b = 63; b >= 0; --b) { rem = rem * 2 + (b >= 32 ? (hi >> (b - 32)) & 1 : (lo >> b) & 1); unsigned q = rem >= 10; if (q) rem -= 10; if (b >= 32) nh |= q << (b - 32); else nl |= q << b; }
        t[k++] = (char)('0' + rem); hi = nh; lo = nl; } while (hi || lo);
    int n = 0; while (k) o[n++] = t[--k]; o[n] = 0;
}

void ap_set_identity(const ub seed[32], const char *pi, const ub *info, unsigned info_n)
{
    ub s[32]; ap_cpy(s, seed, 32); crypto_ed25519_key_pair(ap.acc_sk, ap.acc_pk, s);
    unsigned n = ap_len(pi); if (n > 40) n = 40; ap_cpy(ap.acc_pi, pi, n); ap.acc_pi[n] = 0; ap.have_id = 1; ap.info = info; ap.info_n = info_n;
}
void ap_set_pairing(const char *id, const ub ltpk[32]) { unsigned n = ap_len(id); if (n > 40) n = 40; ap_cpy(ap.ctl_id, id, n); ap.ctl_id[n] = 0; ap_cpy(ap.ctl_ltpk, ltpk, 32); ap.have_pair = 1; }
const ub *ap_pubkey(void) { return ap.acc_pk; }

/* control channel send: plain until pair-verify finished, then ChaCha records */
static void ap_ctrl_send(int conn, const ub *d, unsigned n)
{
    if (!ap.enc) { ap_tcp_send(conn, d, n); return; }
    static ub rec[16400 + 18];
    for (unsigned off = 0; off < n || (!n && !off); ) {
        unsigned c = n - off > 16384 ? 16384 : n - off; ub hdr[2] = { (ub)c, (ub)(c >> 8) }, nn[12];
        ap_cpy(rec, hdr, 2); ap_nonce_ctr(nn, ap.wc++); ap_seal(rec + 2, ap.wk, nn, hdr, 2, d + off, c);
        ap_tcp_send(conn, rec, c + 18); off += c; if (!n) break;
    }
}
static void ap_respond(int conn, const char *cseq, unsigned code, const char *ctype, const ub *body, unsigned bn)
{
    char h[256]; unsigned k = 0;
    const char *st = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 404 ? "Not Found" : "Error";
    #define PUTS(x) do { const char *q_ = (x); while (*q_) h[k++] = *q_++; } while (0)
    PUTS("RTSP/1.0 "); { char t[8]; ap_u64dec(t, code); PUTS(t); } PUTS(" "); PUTS(st); PUTS("\r\n");
    if (cseq[0]) { PUTS("CSeq: "); PUTS(cseq); PUTS("\r\n"); }
    PUTS("Server: AirTunes/320.17\r\n");
    if (ctype) { PUTS("Content-Type: "); PUTS(ctype); PUTS("\r\n"); }
    PUTS("Content-Length: "); { char t[16]; ap_u64dec(t, bn); PUTS(t); } PUTS("\r\n\r\n");
    ap_cpy(ap.out, h, k); if (bn) ap_cpy(ap.out + k, body, bn);
    ap_ctrl_send(conn, ap.out, k + bn);
}
static void ap_pair_err(int conn, const char *cseq, int state)
{
    ub t[16]; unsigned n = 0; ub st = (ub)state, er = 2; n = tlv_put(t, n, T_STATE, &st, 1); n = tlv_put(t, n, T_ERROR, &er, 1);
    ap_respond(conn, cseq, 200, "application/pairing+tlv8", t, n);
}
static ub ap_t1[1024], ap_t2[1024];
/* ---------- /auth-setup: MFi-SAP with the car's own Apple chip (SHA-1 digest branch of the hardware coprocessor), SHA-1 and AES-128-CTR ---------- */
static void ap_sha1(const ub *d, unsigned n, ub out[20])
{
    u32 h[5] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u }; ub blk[128]; unsigned tot = n + 9; unsigned nb = (tot + 63) / 64;
    for (unsigned i = 0; i < nb * 64; ++i) blk[i] = i < n ? d[i] : 0;
    blk[n] = 0x80; u64 bits = (u64)n * 8; for (int i = 0; i < 8; ++i) blk[nb * 64 - 1 - (unsigned)i] = (ub)(bits >> (8 * i));
    for (unsigned b = 0; b < nb; ++b) {
        u32 w[80]; for (int i = 0; i < 16; ++i) w[i] = (u32)blk[b * 64 + 4 * i] << 24 | (u32)blk[b * 64 + 4 * i + 1] << 16 | (u32)blk[b * 64 + 4 * i + 2] << 8 | blk[b * 64 + 4 * i + 3];
        for (int i = 16; i < 80; ++i) { u32 x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]; w[i] = x << 1 | x >> 31; }
        u32 a = h[0], bb = h[1], c = h[2], dd = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            u32 f, k; if (i < 20) { f = (bb & c) | (~bb & dd); k = 0x5a827999u; } else if (i < 40) { f = bb ^ c ^ dd; k = 0x6ed9eba1u; } else if (i < 60) { f = (bb & c) | (bb & dd) | (c & dd); k = 0x8f1bbcdcu; } else { f = bb ^ c ^ dd; k = 0xca62c1d6u; }
            u32 t = (a << 5 | a >> 27) + f + e + k + w[i]; e = dd; dd = c; c = bb << 30 | bb >> 2; bb = a; a = t;
        }
        h[0] += a; h[1] += bb; h[2] += c; h[3] += dd; h[4] += e;
    }
    for (int i = 0; i < 5; ++i) { out[4 * i] = (ub)(h[i] >> 24); out[4 * i + 1] = (ub)(h[i] >> 16); out[4 * i + 2] = (ub)(h[i] >> 8); out[4 * i + 3] = (ub)h[i]; }
}
static ub ap_sbox[256]; static int ap_sbox_ok;
static ub ap_rotl8(ub x, int s) { return (ub)((x << s) | (x >> (8 - s))); }
static void ap_sbox_init(void)
{
    ub p = 1, q = 1;
    do { p = (ub)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0)); q ^= (ub)(q << 1); q ^= (ub)(q << 2); q ^= (ub)(q << 4); if (q & 0x80) q ^= 0x09;
         ap_sbox[p] = (ub)(q ^ ap_rotl8(q, 1) ^ ap_rotl8(q, 2) ^ ap_rotl8(q, 3) ^ ap_rotl8(q, 4) ^ 0x63); } while (p != 1);
    ap_sbox[0] = 0x63; ap_sbox_ok = 1;
}
static void ap_aes_key(const ub k[16], ub rk[176])
{
    if (!ap_sbox_ok) ap_sbox_init();
    ap_cpy(rk, k, 16); ub rc = 1;
    for (unsigned i = 16; i < 176; i += 4) {
        ub t[4]; ap_cpy(t, rk + i - 4, 4);
        if (i % 16 == 0) { ub x = t[0]; t[0] = (ub)(ap_sbox[t[1]] ^ rc); t[1] = ap_sbox[t[2]]; t[2] = ap_sbox[t[3]]; t[3] = ap_sbox[x]; rc = (ub)((rc << 1) ^ ((rc & 0x80) ? 0x1b : 0)); }
        for (int j = 0; j < 4; ++j) rk[i + (unsigned)j] = (ub)(rk[i - 16 + (unsigned)j] ^ t[j]);
    }
}
static ub ap_xt(ub x) { return (ub)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static void ap_aes_enc(const ub rk[176], const ub in[16], ub out[16])
{
    ub s[16]; for (int i = 0; i < 16; ++i) s[i] = (ub)(in[i] ^ rk[i]);
    for (int r = 1; r <= 10; ++r) {
        ub t[16]; for (int i = 0; i < 16; ++i) t[i] = ap_sbox[s[i]];
        ub u[16]; for (int c = 0; c < 4; ++c) for (int rw = 0; rw < 4; ++rw) u[c * 4 + rw] = t[((c + rw) & 3) * 4 + rw];       /* ShiftRows */
        if (r < 10) for (int c = 0; c < 4; ++c) { ub *a = u + c * 4, a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
            a[0] = (ub)(ap_xt(a0) ^ ap_xt(a1) ^ a1 ^ a2 ^ a3); a[1] = (ub)(a0 ^ ap_xt(a1) ^ ap_xt(a2) ^ a2 ^ a3); a[2] = (ub)(a0 ^ a1 ^ ap_xt(a2) ^ ap_xt(a3) ^ a3); a[3] = (ub)(ap_xt(a0) ^ a0 ^ a1 ^ a2 ^ ap_xt(a3)); }
        for (int i = 0; i < 16; ++i) s[i] = (ub)(u[i] ^ rk[r * 16 + i]);
    }
    ap_cpy(out, s, 16);
}
static void ap_aes_ctr(const ub key[16], const ub iv[16], ub *d, unsigned n)
{
    ub rk[176], ctr[16], ks[16]; ap_aes_key(key, rk); ap_cpy(ctr, iv, 16);
    for (unsigned off = 0; off < n; off += 16) {
        ap_aes_enc(rk, ctr, ks); for (unsigned i = 0; i < 16 && off + i < n; ++i) d[off + i] ^= ks[i];
        for (int i = 15; i >= 0; --i) if (++ctr[i]) break;
    }
}
/* host hooks: sign the 20-byte digest with the chip (returns the signature length or 0) and give the chip's certificate */
static unsigned ap_mfi_sign(const ub *d20, ub *sig, unsigned max);
static unsigned ap_mfi_cert(const ub **cert);
static void ap_auth_setup(int conn, const char *cseq, const ub *b, unsigned n)
{
    if (n != 33 || b[0] != 1) { APLOG("/auth-setup: unexpected body (%u bytes)", n); ap_respond(conn, cseq, 400, 0, 0, 0); return; }
    ub esk[32], epk[32], sh[32], buf[48], h[20], key[16], iv[16], dg[20];
    ap_rand(esk, 32); crypto_x25519_public_key(epk, esk); crypto_x25519(sh, esk, b + 1);
    ap_cpy(buf, "AES-KEY", 7); ap_cpy(buf + 7, sh, 32); ap_sha1(buf, 39, h); ap_cpy(key, h, 16);
    ap_cpy(buf, "AES-IV", 6); ap_cpy(buf + 6, sh, 32); ap_sha1(buf, 38, h); ap_cpy(iv, h, 16);
    ub dbuf[64]; ap_cpy(dbuf, epk, 32); ap_cpy(dbuf + 32, b + 1, 32); ap_sha1(dbuf, 64, dg);
    ub sig[132]; unsigned sl = ap_mfi_sign(dg, sig, sizeof sig); const ub *cert = 0; unsigned cl = ap_mfi_cert(&cert);
    if (!sl || !cl) { APLOG("/auth-setup: the chip did not sign (sig %u cert %u)", sl, cl); ap_respond(conn, cseq, 400, 0, 0, 0); return; }
    ap_aes_ctr(key, iv, sig, sl);
    static ub out[32 + 4 + 1300 + 4 + 132]; unsigned k = 0;
    ap_cpy(out, epk, 32); k = 32; out[k++] = (ub)(cl >> 24); out[k++] = (ub)(cl >> 16); out[k++] = (ub)(cl >> 8); out[k++] = (ub)cl; ap_cpy(out + k, cert, cl); k += cl;
    out[k++] = (ub)(sl >> 24); out[k++] = (ub)(sl >> 16); out[k++] = (ub)(sl >> 8); out[k++] = (ub)sl; ap_cpy(out + k, sig, sl); k += sl;
    APLOG("/auth-setup: answered with the chip's certificate (%u) and signature (%u)", cl, sl);
    ap_respond(conn, cseq, 200, "application/octet-stream", out, k);
}


static void ap_pair_setup(int conn, const char *cseq, const ub *b, unsigned n)
{
    ub st = 0; tlv_get(b, n, T_STATE, &st, 1);
    ub *o = ap_t1; unsigned k = 0;
    if (st == 1) {
        srp_begin(); ub s = 2; k = tlv_put(o, k, T_STATE, &s, 1); k = tlv_put(o, k, T_PUBKEY, srp.B, 384); k = tlv_put(o, k, T_SALT, srp.salt, 16);
        APLOG("pair-setup M1: sent our SRP public value"); ap_respond(conn, cseq, 200, "application/pairing+tlv8", o, k); return;
    }
    if (st == 3) {
        static ub A[400], M1[80]; ub M2[64];
        if (tlv_get(b, n, T_PUBKEY, A, 400) != 384 || tlv_get(b, n, T_PROOF, M1, 80) != 64 || !srp_verify(A, M1, M2)) { APLOG("pair-setup M3: proof WRONG"); ap_pair_err(conn, cseq, 4); return; }
        ub s = 4; k = tlv_put(o, k, T_STATE, &s, 1); k = tlv_put(o, k, T_PROOF, M2, 64);
        APLOG("pair-setup M3: SRP proof accepted"); ap_respond(conn, cseq, 200, "application/pairing+tlv8", o, k); return;
    }
    if (st == 5 && srp.verified && ap.have_id) {
        static ub enc[400], dec[400]; int en = tlv_get(b, n, T_ENC, enc, 400); ub ek[32], nn[12];
        ap_hkdf(ek, 32, srp.K, 64, "Pair-Setup-Encrypt-Salt", "Pair-Setup-Encrypt-Info");
        ap_nonce_label(nn, "PS-Msg05");
        if (en < 17 || en > 400 || ap_open(dec, ek, nn, 0, 0, enc, (unsigned)en)) { APLOG("pair-setup M5: cannot decrypt"); ap_pair_err(conn, cseq, 6); return; }
        unsigned dn = (unsigned)en - 16; static ub cid[64], ltpk[40], sig[72];
        int cl = tlv_get(dec, dn, T_IDENT, cid, 60), pl = tlv_get(dec, dn, T_PUBKEY, ltpk, 40), sl = tlv_get(dec, dn, T_SIG, sig, 72);
        if (cl < 1 || cl > 40 || pl != 32 || sl != 64) { APLOG("pair-setup M5: bad sub-TLV"); ap_pair_err(conn, cseq, 6); return; }
        static ub sd[200]; ap_hkdf(sd, 32, srp.K, 64, "Pair-Setup-Controller-Sign-Salt", "Pair-Setup-Controller-Sign-Info");
        ap_cpy(sd + 32, cid, (unsigned)cl); ap_cpy(sd + 32 + cl, ltpk, 32);
        if (crypto_ed25519_check(sig, ltpk, sd, 32 + (unsigned)cl + 32)) { APLOG("pair-setup M5: controller signature WRONG"); ap_pair_err(conn, cseq, 6); return; }
        { char id[48]; ap_cpy(id, cid, (unsigned)cl); id[cl] = 0; ap_set_pairing(id, ltpk); ap_save_pairing(id, ltpk); APLOG("pair-setup M5: controller paired"); }
        ub ak[32]; ap_hkdf(ak, 32, srp.K, 64, "Pair-Setup-Accessory-Sign-Salt", "Pair-Setup-Accessory-Sign-Info");
        static ub ad[120]; unsigned pn_ = ap_len(ap.acc_pi); ap_cpy(ad, ak, 32); ap_cpy(ad + 32, ap.acc_pi, pn_); ap_cpy(ad + 32 + pn_, ap.acc_pk, 32);
        ub asig[64]; crypto_ed25519_sign(asig, ap.acc_sk, ad, 32 + pn_ + 32);
        ub sub[200]; unsigned sk = 0; sk = tlv_put(sub, sk, T_IDENT, (const ub *)ap.acc_pi, pn_); sk = tlv_put(sub, sk, T_PUBKEY, ap.acc_pk, 32); sk = tlv_put(sub, sk, T_SIG, asig, 64);
        ap_nonce_label(nn, "PS-Msg06"); static ub sealed[260]; ap_seal(sealed, ek, nn, 0, 0, sub, sk);
        ub s = 6; k = tlv_put(o, k, T_STATE, &s, 1); k = tlv_put(o, k, T_ENC, sealed, sk + 16);
        ap_respond(conn, cseq, 200, "application/pairing+tlv8", o, k); return;
    }
    APLOG("pair-setup: unexpected state %u", (unsigned)st); ap_pair_err(conn, cseq, st);
}

static void ap_pair_verify(int conn, const char *cseq, const ub *b, unsigned n)
{
    ub st = 0; tlv_get(b, n, T_STATE, &st, 1); ub *o = ap_t1; unsigned k = 0; ub nn[12];
    if (st == 1) {
        if (tlv_get(b, n, T_PUBKEY, ap.cli_pk, 32) != 32 || !ap.have_id) { ap_pair_err(conn, cseq, 2); return; }
        ap_rand(ap.eph_sk, 32); crypto_x25519_public_key(ap.eph_pk, ap.eph_sk); crypto_x25519(ap.shared, ap.eph_sk, ap.cli_pk);
        ap_hkdf(ap.encK, 32, ap.shared, 32, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info");
        unsigned pn_ = ap_len(ap.acc_pi); static ub sd[120]; ap_cpy(sd, ap.eph_pk, 32); ap_cpy(sd + 32, ap.acc_pi, pn_); ap_cpy(sd + 32 + pn_, ap.cli_pk, 32);
        ub sig[64]; crypto_ed25519_sign(sig, ap.acc_sk, sd, 64 + pn_);
        ub sub[140]; unsigned sk = 0; sk = tlv_put(sub, sk, T_IDENT, (const ub *)ap.acc_pi, pn_); sk = tlv_put(sub, sk, T_SIG, sig, 64);
        ap_nonce_label(nn, "PV-Msg02"); static ub sealed[160]; ap_seal(sealed, ap.encK, nn, 0, 0, sub, sk);
        ub s = 2; k = tlv_put(o, k, T_STATE, &s, 1); k = tlv_put(o, k, T_PUBKEY, ap.eph_pk, 32); k = tlv_put(o, k, T_ENC, sealed, sk + 16);
        APLOG("pair-verify M1: answered (we %s a stored pairing)", ap.have_pair ? "have" : "have NO"); ap_respond(conn, cseq, 200, "application/pairing+tlv8", o, k); return;
    }
    if (st == 3) {
        static ub enc[200], dec[200], cid[64], sig[72]; int en = tlv_get(b, n, T_ENC, enc, 200);
        if (en < 17 || en > 200 || !ap.have_pair) { APLOG("pair-verify M3: %s", ap.have_pair ? "bad message" : "NO stored pairing (phone should pair-setup first)"); ap_pair_err(conn, cseq, 4); return; }
        ap_nonce_label(nn, "PV-Msg03");
        if (ap_open(dec, ap.encK, nn, 0, 0, enc, (unsigned)en)) { APLOG("pair-verify M3: cannot decrypt"); ap_pair_err(conn, cseq, 4); return; }
        unsigned dn = (unsigned)en - 16; int cl = tlv_get(dec, dn, T_IDENT, cid, 60), sl = tlv_get(dec, dn, T_SIG, sig, 72);
        if (cl < 1 || sl != 64 || (unsigned)cl != ap_len(ap.ctl_id) || ap_cmp(cid, ap.ctl_id, (unsigned)cl)) { APLOG("pair-verify M3: unknown controller"); ap_pair_err(conn, cseq, 4); return; }
        static ub sd[200]; ap_cpy(sd, ap.cli_pk, 32); ap_cpy(sd + 32, cid, (unsigned)cl); ap_cpy(sd + 32 + cl, ap.eph_pk, 32);
        if (crypto_ed25519_check(sig, ap.ctl_ltpk, sd, 64 + (unsigned)cl)) { APLOG("pair-verify M3: signature WRONG"); ap_pair_err(conn, cseq, 4); return; }
        ap_hkdf(ap.rk, 32, ap.shared, 32, "Control-Salt", "Control-Write-Encryption-Key");
        ap_hkdf(ap.wk, 32, ap.shared, 32, "Control-Salt", "Control-Read-Encryption-Key");
        ap.rc = ap.wc = 0; ub s = 4; k = tlv_put(o, k, T_STATE, &s, 1);
        APLOG("pair-verify M3: phone verified, control channel will be encrypted"); ap_respond(conn, cseq, 200, "application/pairing+tlv8", o, k); ap.enc_pending = 1; return;
    }
    ap_pair_err(conn, cseq, st);
}

/* Only the network task owns session keys and packet counters. */
enum { MIC_SAMPLES = 480, MIC_PCM = MIC_SAMPLES * 2, MIC_PACKET = 12 + MIC_PCM + 16 + 8 };
static volatile unsigned mic_epoch, mic_samples = MIC_SAMPLES, mic_rx_ms;
static volatile unsigned mic_rate = 24000, mic_call;
static unsigned mic_frame_ms = 20;
static int ap_call;
static unsigned mic_serial, mic_port, mic_start_ms, mic_sent, mic_errors;
static ub mic_key[32];
static u64 mic_nonce;
static volatile int mic_enabled = 1;    /* cleared only if the capture device cannot be closed */
static unsigned mic_requested, mic_request_ms;
static unsigned mic_first_ms, mic_last_ms, mic_max_gap, mic_stale;

/* Call-only echo suppression. The network task compares short-term
 * levels, not raw samples. Track speaker delay through USB/OSS buffering
 * and back off attenuation when the local voice exceeds predicted echo. */
typedef struct {
    unsigned ref[512], pos, sum, count;
    unsigned near_level[48], end[48], frames, delay, slope, gain, reduced, matches, rejected;
    unsigned short votes[321];
} CallEcho;
static CallEcho echo_state;
static void echo_reference(const ub *pcm, unsigned bytes)
{
    CallEcho *e = &echo_state;
    unsigned step = mic_samples / 2; /* 5 or 10 ms, two levels per uplink packet */
    for (unsigned i = 0; i + 1 < bytes; i += 2) {
        int x = (short)(pcm[i] << 8 | pcm[i+1]);
        e->sum += x < 0 ? -x : x;
        if (++e->count == step) {
            unsigned level = e->sum / (step * 16);
            e->ref[e->pos++ & 511] = level > 255 ? 255 : level;
            e->sum = e->count = 0;
        }
    }
}
static unsigned echo_level(const CallEcho *e, unsigned end)
{
    return (e->ref[(end-1)&511] + e->ref[(end-2)&511]) / 2;
}
static unsigned echo_root(unsigned x)
{
    unsigned v = 0;
    for (unsigned bit = 2048; bit; bit >>= 1)
        if ((v + bit) * (v + bit) <= x) v += bit;
    return v;
}
static void echo_fit(CallEcho *e)
{
    /* At most 48 pairs of 8-bit levels, all sums fit signed 32 bits. */
    unsigned n = e->frames < 48 ? e->frames : 48;
    int sy = 0, yy = 0;
    for (unsigned i = 0; i < n; ++i) {
        int y = e->near_level[i];
        sy += y; yy += y*y;
    }
    yy -= sy*sy/(int)n;
    if (yy < (int)n*4) return;
    unsigned best = 0, lag = 0, slope = 0;
    /* The player waits for 341 ms of sound before it starts, so a
     * shorter echo is a chance match (car: 190 ms). Search 300 to 1600 ms. Even at 48 kHz, the reference ring holds
     * the largest lag (320 bins) plus all 48 observation pairs. */
    unsigned bins = 20 / mic_frame_ms;
    for (unsigned d = 30*bins; d <= 160*bins; ++d) {
        /* Do not fit a local speech onset against the zero-filled
         * pre-call history. Require a complete reference window. */
        if (e->end[(e->frames - n) % 48] < d + 2) break;
        int sx = 0, xx = 0, xy = 0;
        for (unsigned i = 0; i < n; ++i) {
            int x = echo_level(e, e->end[i] - d);
            sx += x; xx += x*x; xy += x*(int)e->near_level[i];
        }
        xx -= sx*sx/(int)n;
        xy -= sx*sy/(int)n;
        if (xx < (int)n*25 || xy <= 0) continue;
        unsigned score = (unsigned)xy*256 / (echo_root(xx)*echo_root(yy));
        if (score > best) { best = score; lag = d; slope = (unsigned)xy*256 / xx; }
    }
    if (best < 180 || !slope || slope > 512) return;
    /* Speech looks alike at many delays. The real one keeps coming back: let the fits vote and forget slowly. */
    unsigned top = 0;
    for (unsigned d = 0; d <= 320; ++d) e->votes[d] -= (e->votes[d] + 15) / 16;
    for (int k = -1; k <= 1; ++k)
        if ((int)lag + k <= 320) e->votes[(int)lag + k] += (unsigned short)((best - 150) * (k ? 1 : 2));
    for (unsigned d = 0; d <= 320; ++d) if (e->votes[d] > e->votes[top]) top = d;
    ++e->matches;
    unsigned apart = lag > top ? lag - top : top - lag;
    if (apart > 2) { ++e->rejected; return; }
    e->slope = e->delay && e->slope ? (3*e->slope + slope) / 4 : slope;
    e->delay = top;
}
static void echo_suppress(ub *pcm)
{
    CallEcho *e = &echo_state;
    unsigned n = mic_samples, sum = 0;
    for (unsigned i = 0; i < 2*n; i += 2) {
        int v = (short)(pcm[i] << 8 | pcm[i+1]);
        sum += v < 0 ? -v : v;
    }
    unsigned level = sum / (16*n), slot = e->frames++ % 48;
    e->near_level[slot] = level > 255 ? 255 : level;
    e->end[slot] = e->pos;
    if (e->frames >= 30 && !(e->frames % (200 / mic_frame_ms))) echo_fit(e);
    unsigned target = 256;
    unsigned bins = 20 / mic_frame_ms;
    if (e->delay) {
        unsigned end = e->pos - e->delay, ref = 0;
        /* 20 ms early to 100 ms late: the cabin rings on after the voice stops. The late part counts for half. */
        for (int j = -10*(int)bins; j <= 2; ++j) {
            unsigned r = echo_level(e, end + j);
            if (j < -2) r /= 2;
            if (r > ref) ref = r;
        }
        unsigned predicted = ref * e->slope / 256;
        if (ref >= 4 && level < 2*predicted + 4) {
            unsigned low = predicted + predicted/4 + 3;
            target = level <= low ? 8 : 8 + 248*(level-low)/(predicted+1);
            if (target > 256) target = 256;
            ++e->reduced;
        }
    } else if (e->pos > 160*bins) {
        /* Delay not known yet (the first seconds): half duplex. Quieter while the other side has just been speaking,
         * unless the voice here is clearly as loud as the sound sent to the speakers. */
        unsigned ref = 0;
        for (unsigned j = 30*bins; j <= 70*bins; j += 2) { unsigned r = echo_level(e, e->pos - j); if (r > ref) ref = r; }
        if (ref >= 6 && level < ref) { target = 48; ++e->reduced; }
    }
    if (target == 256 && e->gain == 256) return;
    int gain = e->gain, delta = (int)target - gain;
    for (unsigned i = 0; i < n; ++i) {
        int v = (short)(pcm[2*i] << 8 | pcm[2*i+1]);
        v = (v * (gain + delta*(int)(i+1)/(int)n)) >> 8;
        pcm[2*i] = (ub)((unsigned)v >> 8); pcm[2*i+1] = (ub)v;
    }
    e->gain = target;
}
static void mic_stop(void)
{
    if (!mic_epoch) return;
    mic_epoch = 0;
    if (mic_call) {
        APLOG("mic: echo delay %u ms, loudness %u%%, matches %u (%u elsewhere), reduced %u of %u frames",
              echo_state.delay*(mic_frame_ms / 2), echo_state.slope*100/256, echo_state.matches, echo_state.rejected, echo_state.reduced, echo_state.frames);
        crypto_wipe(&echo_state, sizeof echo_state);
    }
    mic_port = 0;
    crypto_wipe(mic_key, sizeof mic_key);
    APLOG("mic: first send %u ms, max gap %u ms, stale %u", mic_first_ms, mic_max_gap, mic_stale);
    APLOG("mic: stopped, %u packets sent, %u errors", mic_sent, mic_errors);
}
static void mic_setup(const char *id, u64 port, unsigned format, int call)
{
    mic_stop();
    if (!call && (!mic_requested || ap_now_ms() - mic_request_ms > 5000)) {
        APLOG("mic: no recent SRC or touchscreen action");
        return;
    }
    if (!mic_enabled || !ap.enc || !ap.have_pair || !ap.ev_up || !ap.setup_done ||
        !ap.speech.conn_id || !port || port > 65535 || (call ? format != 4 && format != 0x10 && format != 0x4000 : format != 0x40)) {
        APLOG("mic: input unavailable or unsupported, format 0x%x", format);
        return;
    }
    unsigned trigger = mic_requested;
    mic_requested = 0;
    ap_hkdf_id(mic_key, ap.shared, "DataStream-Salt", id, "DataStream-Input-Encryption-Key");
    mic_port = (unsigned)port;
    mic_sent = mic_errors = 0;
    mic_first_ms = mic_last_ms = mic_max_gap = mic_stale = 0;
    /* Telephony can negotiate 48 kHz mono. Use 10 ms to
     * fit the existing 996-byte packet and cpnet's 1400-byte limit.
     * Sample count alone cannot distinguish this stream from Siri. */
    mic_call = call;
    mic_rate = format == 4 ? 8000 : format == 0x10 ? 16000 : format == 0x4000 ? 48000 : 24000;
    mic_frame_ms = mic_rate == 48000 ? 10 : 20;
    mic_samples = mic_rate * mic_frame_ms / 1000;
    echo_state.gain = 256;
    mic_rx_ms = mic_start_ms = ap_now_ms();
    if (!++mic_serial) ++mic_serial;
    mic_epoch = mic_serial;
    if (call) APLOG("mic: telephony port %u, RTP PT100 mono %uk %ums", mic_port, mic_rate / 1000, mic_frame_ms);
    else APLOG("mic: %s speech port %u, RTP PT100 mono 24k 20ms", trigger == 1 ? "SRC" : "touch", mic_port);
}
static void mic_packet(ub *pkt, const ub *pcm, unsigned seq, unsigned sample)
{
    ub nonce[12];
    ap_nonce_ctr(nonce, mic_nonce++);
    pkt[0] = 0x80; pkt[1] = 100;  /* negotiated MainAudio stream type, marker clear */
    pkt[2] = (ub)(seq >> 8); pkt[3] = (ub)seq;
    for (unsigned i = 0; i < 4; ++i) pkt[4 + i] = (ub)(sample >> (24 - 8 * i));
    ap_set(pkt + 8, 0, 4);
    ap_seal(pkt + 12, mic_key, nonce, pkt + 4, 8, pcm, 2 * mic_samples);
    ap_cpy(pkt + 28 + 2 * mic_samples, nonce + 4, 8);
}

static void ap_setup(int conn, const char *cseq, const ub *b, unsigned n)
{
    bp_t p; unsigned root, tmp; static ub body[1100]; bw_t w; ap_set(&w, 0, sizeof w);
    if (!bp_open(&p, b, n)) { APLOG("SETUP: body is not a binary plist (%u bytes)", n); ap_respond(conn, cseq, 400, 0, 0, 0); return; }
    root = p.root;
    unsigned streams;
    int has_streams = bp_dict_get(&p, root, "streams", &streams);
    if (!has_streams) {
        unsigned kT = bw_str(&w, "timingPort"), vT = bw_int(&w, 7010), kE = bw_str(&w, "eventPort"), vE = bw_int(&w, 7001), kF = bw_str(&w, "enabledFeatures");
        unsigned f1 = bw_str(&w, "iAPChannel"), f2 = bw_str(&w, "viewAreas"); unsigned fa[2] = { f1, f2 }; unsigned vF = bw_cont(&w, 0xa0, fa, 2);
        unsigned ks[4] = { kT, kE, kF, 0 }, vs[4] = { vT, vE, vF, 0 }, nk = 3;
        if (bp_dict_get(&p, root, "keepAliveLowPower", &tmp) && bp_int(&p, tmp)) { ks[3] = bw_str(&w, "keepAlivePort"); vs[3] = bw_int(&w, 7013); nk = 4; }
        unsigned d = bw_dict(&w, ks, vs, nk); unsigned bn = bw_finish(&w, d, body);
        ap.setup_done = 1; APLOG("SETUP 1: event 7001, timing 7010"); ap_respond(conn, cseq, 200, "application/x-apple-binary-plist", body, bn); return;
    }
    unsigned outs[6], no = 0;
    for (unsigned i = 0; i < bp_count(&p, streams) && i < 6; ++i) {
        unsigned s; if (!bp_arr_get(&p, streams, i, &s)) continue;
        u64 type = 0, scid = 0, afmt = 0; if (bp_dict_get(&p, s, "type", &tmp)) type = bp_int(&p, tmp);
        if (bp_dict_get(&p, s, "streamConnectionID", &tmp)) scid = bp_int(&p, tmp); if (bp_dict_get(&p, s, "audioFormat", &tmp)) afmt = bp_int(&p, tmp);
        char sc[24]; ap_u64dec(sc, scid); APLOG("SETUP stream type=%u audioFormat=0x%x", (unsigned)type, (unsigned)afmt);
        if (type == 110 || type == 111) {
            ap_hkdf_id(ap.vkey, ap.shared, "DataStream-Salt", sc, "DataStream-Output-Encryption-Key"); ap.vctr = 0; ap.v_have = 1;
            unsigned k1 = bw_str(&w, "type"), v1 = bw_int(&w, type), k2 = bw_str(&w, "dataPort"), v2 = bw_int(&w, 7002); unsigned ks[2] = { k1, k2 }, vs[2] = { v1, v2 }; outs[no++] = bw_dict(&w, ks, vs, 2);
        } else if (type == 100 || type == 101 || type == 102) {
            char audio_type[24] = { 0 };
            int input = bp_dict_get(&p, s, "input", &tmp) && bp_int(&p, tmp);
            if (bp_dict_get(&p, s, "audioType", &tmp)) bp_str(&p, tmp, audio_type, sizeof audio_type);
            int call = !ap_cmp(audio_type, "telephony", sizeof "telephony");
            int voice = call || input || !ap_cmp(audio_type, "speechRecognition", sizeof "speechRecognition");
            ApAudioStream *audio = voice ? &ap.speech : &ap.media;
            ap_hkdf_id(audio->key, ap.shared, "DataStream-Salt", sc, "DataStream-Output-Encryption-Key");
            audio->conn_id = scid;
            audio->type = (unsigned)type;
            audio->format = (unsigned)afmt;
            if (voice) {
                if (call || ap_call) ap_audio_boundary(call);
                ap_call = call;
                if (input && type == 100 && (call || !ap_cmp(audio_type, "speechRecognition", sizeof "speechRecognition")) &&
                    bp_dict_get(&p, s, "dataPort", &tmp))
                    mic_setup(sc, bp_int(&p, tmp), audio->format, call);
                else mic_stop();
            }
            unsigned k1 = bw_str(&w, "type"), v1 = bw_int(&w, type), k2 = bw_str(&w, "dataPort"), v2 = bw_int(&w, 7011), k3 = bw_str(&w, "controlPort"), v3 = bw_int(&w, 7012), k4 = bw_str(&w, "streamConnectionID"), v4 = bw_int(&w, scid);
            unsigned ks[4] = { k1, k2, k3, k4 }, vs[4] = { v1, v2, v3, v4 }; outs[no++] = bw_dict(&w, ks, vs, 4);
        }
    }
    unsigned arr = bw_cont(&w, 0xa0, outs, no), kS = bw_str(&w, "streams"); unsigned d = bw_dict(&w, &kS, &arr, 1); unsigned bn = bw_finish(&w, d, body);
    APLOG("SETUP 2: replying with %u streams, %u bytes", no, bn);
    ap_respond(conn, cseq, 200, "application/x-apple-binary-plist", body, bn);
}

static void ap_audio_teardown(const ub *body, unsigned n)
{
    mic_stop();  /* fail closed even for ambiguous teardown */
    if (!n) { ap.media.type = ap.speech.type = ap_call = 0; ap_audio_boundary(0); return; }
    bp_t p;
    unsigned streams;
    if (!bp_open(&p, body, n) || !bp_dict_get(&p, p.root, "streams", &streams)) return;
    unsigned count = bp_count(&p, streams);
    for (unsigned i = 0; i < count && i < 6; ++i) {
        unsigned stream, v;
        if (!bp_arr_get(&p, streams, i, &stream) || !bp_dict_get(&p, stream, "type", &v)) continue;
        unsigned type = (unsigned)bp_int(&p, v);
        if (!type) continue;
        int media = ap.media.type == type, speech = ap.speech.type == type;
        if (bp_dict_get(&p, stream, "streamConnectionID", &v)) {
            u64 id = bp_int(&p, v);
            media = media && ap.media.conn_id == id;
            speech = speech && ap.speech.conn_id == id;
        } else if (media && speech) {
            APLOG("audio: ambiguous TEARDOWN type=%u without streamConnectionID", type);
            continue;
        }
        if (media) ap.media.type = 0;
        if (speech) {
            ap.speech.type = 0;
            if (ap_call) { ap_call = 0; ap_audio_boundary(0); }
        }
        if (media || speech) APLOG("audio: TEARDOWN media=%d speech=%d", media, speech);
    }
}

static void ap_request(const char *method, const char *uri, const char *cseq, const ub *body, unsigned bn)
{
    unsigned ul = ap_len(uri); int info = ul >= 5 && !ap_cmp(uri + ul - 5, "/info", 5);
    if (!ap_cmp(method, "OPTIONS", 8)) { ap_respond(0, cseq, 200, 0, 0, 0); return; }
    if (!ap_cmp(method, "GET", 4) && info) {
        if (!ap.info) { APLOG("/info: no INFO.BIN on the key"); ap_respond(0, cseq, 404, 0, 0, 0); return; }
        ap_respond(0, cseq, 200, "application/x-apple-binary-plist", ap.info, ap.info_n); return; }
    if (!ap_cmp(method, "POST", 5)) {
        if (ul >= 11 && !ap_cmp(uri + ul - 11, "/auth-setup", 11)) { ap_auth_setup(0, cseq, body, bn); return; }
        if (ul >= 11 && !ap_cmp(uri + ul - 11, "/pair-setup", 11)) { ap_pair_setup(0, cseq, body, bn); return; }
        if (ul >= 12 && !ap_cmp(uri + ul - 12, "/pair-verify", 12)) { ap_pair_verify(0, cseq, body, bn); return; }
    }
    if (!ap_cmp(method, "SETUP", 6)) { ap_setup(0, cseq, body, bn); return; }
    if (!ap_cmp(method, "TEARDOWN", 9)) ap_audio_teardown(body, bn);
    ap_respond(0, cseq, 200, 0, 0, 0);
}

/* parse as many complete requests as are in pbuf */
static void ap_parse_requests(void)
{
    for (;;) {
        unsigned e = 0; int found = 0;
        for (; e + 4 <= ap.pn; ++e) if (ap.pbuf[e] == '\r' && ap.pbuf[e + 1] == '\n' && ap.pbuf[e + 2] == '\r' && ap.pbuf[e + 3] == '\n') { found = 1; break; }
        if (!found) { if (ap.pn >= AP_PB - 100) { APLOG("RTSP: request too large, dropped"); ap.pn = 0; } return; }
        char method[16], uri[160], cseq[16]; unsigned i = 0, m = 0, u = 0; cseq[0] = 0;
        while (i < e && ap.pbuf[i] != ' ' && m < 15) method[m++] = (char)ap.pbuf[i++]; method[m] = 0; while (i < e && ap.pbuf[i] == ' ') ++i;
        while (i < e && ap.pbuf[i] != ' ' && u < 159) uri[u++] = (char)ap.pbuf[i++]; uri[u] = 0;
        unsigned clen = 0;
        for (unsigned p = 0; p < e; ++p) if (ap.pbuf[p] == '\n') {
            unsigned q = p + 1;
            if (q + 7 < e && !ap_cmp(ap.pbuf + q, "CSeq:", 5)) { q += 5; while (ap.pbuf[q] == ' ') ++q; unsigned c = 0; while (q < e && ap.pbuf[q] >= '0' && ap.pbuf[q] <= '9' && c < 15) cseq[c++] = (char)ap.pbuf[q++]; cseq[c] = 0; }
            if (q + 16 < e && !ap_cmp(ap.pbuf + q, "Content-Length:", 15)) { q += 15; while (ap.pbuf[q] == ' ') ++q; while (q < e && ap.pbuf[q] >= '0' && ap.pbuf[q] <= '9') clen = clen * 10 + (ap.pbuf[q++] - '0'); }
        }
        unsigned start = e + 4; if (start + clen > AP_PB) { APLOG("RTSP: body of %u bytes too large", clen); ap.pn = 0; return; }
        if (ap.pn < start + clen) return;
        static ub bodycopy[AP_PB]; ap_cpy(bodycopy, ap.pbuf + start, clen);
        unsigned used = start + clen; for (unsigned x = 0; x < ap.pn - used; ++x) ap.pbuf[x] = ap.pbuf[used + x]; ap.pn -= used;
        ap_request(method, uri, cseq, bodycopy, clen);
        if (ap.enc_pending) { ap.enc = 1; ap.enc_pending = 0; ap.pn = 0; return; }
    }
}
static void ap_rtsp_rx(const ub *d, unsigned n)
{
    if (!ap.enc) {
        if (ap.pn + n > AP_PB) { ap.pn = 0; return; } ap_cpy(ap.pbuf + ap.pn, d, n); ap.pn += n; ap_parse_requests(); return;
    }
    if (ap.rn + n > AP_RB) { APLOG("RTSP: encrypted backlog overflow"); ap.rn = 0; return; }
    ap_cpy(ap.rbuf + ap.rn, d, n); ap.rn += n;
    for (;;) {
        if (ap.rn < 2) return; unsigned cl = ap.rbuf[0] | (unsigned)ap.rbuf[1] << 8, fl = 2 + cl + 16; if (ap.rn < fl) return;
        ub nn[12]; ap_nonce_ctr(nn, ap.rc++);
        if (ap.pn + cl > AP_PB || ap_open(ap.pbuf + ap.pn, ap.rk, nn, ap.rbuf, 2, ap.rbuf + 2, cl + 16)) { APLOG("RTSP: a control record failed authentication"); ap.rn = 0; mic_stop(); ap_tcp_close(0); return; }
        ap.pn += cl; for (unsigned x = 0; x < ap.rn - fl; ++x) ap.rbuf[x] = ap.rbuf[fl + x]; ap.rn -= fl;
        ap_parse_requests();
    }
}

/* ---------- event channel (conn 1): ChaCha records carrying RTSP-style messages ---------- */
static int ap_ev_send(const ub *d, unsigned n)
{
    static ub rec[4200];
    if (!ap.ev_up || n > 4000) return 0;
    ub hdr[2] = { (ub)n, (ub)(n >> 8) }, nn[12];
    ap_cpy(rec, hdr, 2);
    ap_nonce_ctr(nn, ap.ewc);
    ap_seal(rec + 2, ap.ek_w, nn, hdr, 2, d, n);
    if (ap_event_send(rec, n + 18)) return 0;
    ++ap.ewc;
    return 1;
}
static unsigned ap_event_command(const ub *body, unsigned bn)
{
    static ub msg[700];
    char h[160], digits[16];
    unsigned k = 0, cseq = ap.ev_cseq + 1;
    const char *a = "POST /command RTSP/1.0\r\nContent-Type: application/x-apple-binary-plist\r\nContent-Length: ";
    while (*a) h[k++] = *a++;
    ap_u64dec(digits, bn);
    for (a = digits; *a; ++a) h[k++] = *a;
    a = "\r\nCSeq: ";
    while (*a) h[k++] = *a++;
    ap_u64dec(digits, cseq);
    for (a = digits; *a; ++a) h[k++] = *a;
    h[k++] = '\r'; h[k++] = '\n'; h[k++] = '\r'; h[k++] = '\n';
    ap_cpy(msg, h, k);
    ap_cpy(msg + k, body, bn);
    if (!ap_ev_send(msg, k + bn)) return 0;
    ap.ev_cseq = cseq;
    return cseq;
}
unsigned ap_send_command(const char *type, int touch, unsigned x, unsigned y, int down)
{
    bw_t w; ap_set(&w, 0, sizeof w); static ub body[400]; unsigned bn;
    if (!touch) { unsigned k = bw_str(&w, "type"), v = bw_str(&w, type); bn = bw_finish(&w, bw_dict(&w, &k, &v, 1), body); }
    else {
        ub rep[12]; ap_set(rep, 0, 12); rep[0] = 0; rep[1] = (ub)(down ? 1 : 0); rep[2] = (ub)x; rep[3] = (ub)(x >> 8); rep[4] = (ub)y; rep[5] = (ub)(y >> 8); rep[6] = 1;
        unsigned k1 = bw_str(&w, "type"), v1 = bw_str(&w, "hidSendReport"), k2 = bw_str(&w, "uuid"), v2 = bw_str(&w, "2a2a2a2a"), k3 = bw_str(&w, "hidReport"), v3 = bw_data(&w, rep, 12);
        unsigned ks[3] = { k1, k2, k3 }, vs[3] = { v1, v2, v3 }; bn = bw_finish(&w, bw_dict(&w, ks, vs, 3), body);
    }
    unsigned cseq = ap_event_command(body, bn);
    /* A long press on the CarPlay UI can also initiate speech. A touch
     * only authorizes a subsequent encrypted speechRecognition SETUP. */
    if (cseq && touch && !mic_epoch) {
        mic_requested = 2;
        mic_request_ms = ap_now_ms();
    }
    return cseq;
}
static unsigned ap_send_siri(int pressed)
{
    bw_t w = { 0 };
    static ub body[400];
    unsigned action = bw_str(&w, "siriAction"), value = bw_int(&w, pressed ? 2 : 3);
    unsigned keys[2] = { bw_str(&w, "type"), bw_str(&w, "params") };
    unsigned vals[2] = { bw_str(&w, "requestSiri"), bw_dict(&w, &action, &value, 1) };
    unsigned n = bw_finish(&w, bw_dict(&w, keys, vals, 2), body);
    unsigned cseq = ap_event_command(body, n);
    if (cseq && pressed) { mic_requested = 1; mic_request_ms = ap_now_ms(); }
    if (cseq) ap.siri_cseq[cseq % 8] = cseq;
    return cseq;
}
static void ap_ev_rx(const ub *d, unsigned n)
{
    if (ap.ern + n > sizeof ap.erb) { ap.ern = 0; return; } ap_cpy(ap.erb + ap.ern, d, n); ap.ern += n;
    for (;;) {
        if (ap.ern < 2) return; unsigned cl = ap.erb[0] | (unsigned)ap.erb[1] << 8, fl = 2 + cl + 16; if (fl > sizeof ap.erb) { ap.ern = 0; return; } if (ap.ern < fl) return;
        ub nn[12]; ap_nonce_ctr(nn, ap.erc++);
        if (ap.epn + cl > sizeof ap.epb || ap_open(ap.epb + ap.epn, ap.ek_r, nn, ap.erb, 2, ap.erb + 2, cl + 16)) { APLOG("event channel: a record failed authentication"); ap.ern = 0; return; }
        ap.epn += cl; for (unsigned x = 0; x < ap.ern - fl; ++x) ap.erb[x] = ap.erb[fl + x]; ap.ern -= fl;
        for (;;) {   /* one message: header ends at CRLFCRLF */
            unsigned e = 0; int f = 0; for (; e + 4 <= ap.epn; ++e) if (ap.epb[e] == '\r' && ap.epb[e + 1] == '\n' && ap.epb[e + 2] == '\r' && ap.epb[e + 3] == '\n') { f = 1; break; }
            if (!f) break; unsigned clen = 0; char cs[16]; cs[0] = 0;
            for (unsigned p = 0; p < e; ++p) if (ap.epb[p] == '\n') { unsigned q = p + 1;
                if (q + 5 <= e && !ap_cmp(ap.epb + q, "CSeq:", 5)) { q += 5; while (ap.epb[q] == ' ') ++q; unsigned c = 0; while (q < e && ap.epb[q] >= '0' && ap.epb[q] <= '9' && c < 15) cs[c++] = (char)ap.epb[q++]; cs[c] = 0; }
                if (q + 16 < e && !ap_cmp(ap.epb + q, "Content-Length:", 15)) { q += 15; while (ap.epb[q] == ' ') ++q; while (q < e && ap.epb[q] >= '0' && ap.epb[q] <= '9') clen = clen * 10 + (ap.epb[q++] - '0'); } }
            if (ap.epn < e + 4 + clen) break;
            if (ap.epb[0] != 'R') {      /* a request (RTSP/ is a reply): acknowledge it */
                APLOG("event channel: %.28s", (const char *)ap.epb);
                char a[100]; unsigned k = 0; const char *s0 = "RTSP/1.0 200 OK\r\nCSeq: "; while (*s0) a[k++] = *s0++; for (char *q = cs; *q; ++q) a[k++] = *q; s0 = "\r\nContent-Length: 0\r\n\r\n"; while (*s0) a[k++] = *s0++;
                ap_ev_send((const ub *)a, k);
            } else if (cs[0]) {
                unsigned cseq = 0;
                for (const char *q = cs; *q; ++q) cseq = cseq * 10 + (unsigned)(*q - '0');
                if (cseq && ap.siri_cseq[cseq % 8] == cseq) {
                    ap.siri_cseq[cseq % 8] = 0;
                    APLOG("siri: requestSiri reply cseq=%u %.12s", cseq, (const char *)ap.epb);
                }
            }
            unsigned used = e + 4 + clen; for (unsigned x = 0; x < ap.epn - used; ++x) ap.epb[x] = ap.epb[used + x]; ap.epn -= used;
        }
    }
}

/* ---------- video data stream (conn 2): 128-byte header + payload ---------- */
static void ap_video_rx(const ub *d, unsigned n)
{
    for (;;) {
        if (ap.vn + n > AP_VB) { APLOG("video: backlog overflow, dropping the stream"); ap.vn = 0; ap_tcp_close(2); return; }
        ap_cpy(ap_video_buf + ap.vn, d, n); ap.vn += n; n = 0;
        if (ap.vn < 128) return;
        unsigned bl = ap_video_buf[0] | (unsigned)ap_video_buf[1] << 8 | (unsigned)ap_video_buf[2] << 16 | (unsigned)ap_video_buf[3] << 24, op = ap_video_buf[4];
        if (bl > AP_VB - 128) { APLOG("video: frame of %u bytes is too large", bl); ap.vn = 0; ap_tcp_close(2); return; }
        if (ap.vn < 128 + bl) return;
        ub *pl = ap_video_buf + 128;
        if (op == 1) {
            if (!ap_video_config(pl, bl)) { ap.vhold = 1; return; }
            ap.vhold = 0;
            if (bl > 4 && pl[0] == 1) APLOG("video: avcC profile %u (66 base, 77 main, 100 high) compat 0x%02x level %u", pl[1], pl[2], pl[3]);
        } else if (op == 0) {
            ub nn[12]; ap_nonce_ctr(nn, ap.vctr); unsigned pn_ = bl >= 16 ? bl - 16 : 0;
            if (ap.vhold || (bl >= 16 && !ap_open(pl, ap.vkey, nn, ap_video_buf, 128, pl, bl))) {
              if (!ap.vhold) { ++ap.vctr; ++ap.v_frames; ap.v_arr_ms = ap_now_ms(); }
              if (!ap_video_frame(pl, pn_, ap.v_arr_ms)) { ap.vhold = 1; return; }   /* the decoder queue is full: keep the frame, hold back the TCP window, never block the network task (audio rides on it) */
              ap.vhold = 0;
            } else { APLOG("video: frame failed authentication"); ap.vn = 0; ap_tcp_close(2); return; }
        }
        unsigned used = 128 + bl; for (unsigned x = 0; x < ap.vn - used; ++x) ap_video_buf[x] = ap_video_buf[used + x]; ap.vn -= used;
    }
}

/* ---------- UDP: NTP timing, audio RTP ---------- */
void ap_udp_rx(int idx, const ub *d, unsigned n)
{
    if (idx == 0 && n >= 48) {                                 /* NTP request: answer with our uptime as the clock */
        ub r[48]; ap_set(r, 0, 48); r[0] = 0x1c; ap_cpy(r + 24, d + 40, 8); unsigned ms = ap_now_ms(); unsigned sec = 3900000000u + ms / 1000, frac = (ms % 1000) * 4294967u;
        for (int i = 0; i < 4; ++i) { r[32 + i] = r[40 + i] = (ub)(sec >> (24 - 8 * i)); r[36 + i] = r[44 + i] = (ub)(frac >> (24 - 8 * i)); }
        ap_udp_send(0, r, 48);
    } else if (idx == 1 && (ap.media.type || ap.speech.type) && n >= 12 + 16 + 8) {
        ub nn[12]; ap_set(nn, 0, 12); ap_cpy(nn + 4, d + n - 8, 8); static ub pcm[1500] __attribute__((aligned(4))); unsigned cl = n - 12 - 8;
        if (cl - 16 > sizeof pcm) { ++ap.a_bad; return; }
        /* Both negotiated streams use our audio port. Authenticate against their own keys. */
        const ApAudioStream *audio = &ap.media;
        if (!audio->type || ap_open(pcm, audio->key, nn, d + 4, 8, d + 12, cl)) {
            audio = &ap.speech;
            if (!audio->type || ap_open(pcm, audio->key, nn, d + 4, 8, d + 12, cl)) { ++ap.a_bad; return; }
        }
        unsigned sample = (unsigned)d[4] << 24 | (unsigned)d[5] << 16 | (unsigned)d[6] << 8 | d[7];
        ++ap.a_pkts;
        if (ap_call) {
            if (audio != &ap.speech) return; /* never mix late media into a call */
            mic_rx_ms = ap_now_ms();
            if (mic_epoch && mic_call) echo_reference(pcm, cl - 16);
        }
        ap_audio(pcm, cl - 16, sample, audio->format, audio == &ap.speech);
    }
}

void ap_tcp_event(int idx, int ev, const ub *d, unsigned n)
{
    if (ev != 1 && (idx == 0 || idx == 1)) { mic_requested = 0; mic_stop(); if (ap_call) { ap_call = 0; ap.speech.type = 0; ap_audio_boundary(0); } }
    if (idx == 0) {
        if (ev != 1) ap.media.type = ap.speech.type = 0;
        if (ev == 0) { ap.enc = ap.enc_pending = 0; ap.rn = ap.pn = 0; ap.rc = ap.wc = 0; ap.setup_done = 0; APLOG("RTSP: the phone connected on 7000"); }
        else if (ev == 1) ap_rtsp_rx(d, n); else APLOG("RTSP: connection closed");
    } else if (idx == 1) {
        if (ev != 1) { ++ap.ev_generation; ap_set(ap.siri_cseq, 0, sizeof ap.siri_cseq); }
        if (ev == 0) { ap_hkdf(ap.ek_r, 32, ap.shared, 32, "Events-Salt", "Events-Read-Encryption-Key"); ap_hkdf(ap.ek_w, 32, ap.shared, 32, "Events-Salt", "Events-Write-Encryption-Key");
            ap.erc = ap.ewc = 0; ap.ern = ap.epn = 0; ap.ev_up = 1; APLOG("event channel: the phone connected on 7001"); }
        else if (ev == 1) ap_ev_rx(d, n); else { ap.ev_up = 0; APLOG("event channel: closed"); }
    } else if (idx == 2) {
        if (ev == 0) { vid_disconnect(); ap.vn = 0; ap.vhold = 0; APLOG("video: the phone connected on 7002"); }
        else if (ev == 1) ap_video_rx(d, n); else { vid_disconnect(); ap.vn = 0; ap.vhold = 0; APLOG("video: closed after %u frames", ap.v_frames); }
    }
}
