/* Lockdown: the files on the key, Apple's property-list requests, and TLS through the OpenSSL that is already in the stock kernel. */
/* Copy up to `max` printable characters of s into the log, 88 per line. */
static void log_text(const char *tag, const unsigned char *s, unsigned n, unsigned max)
{
    if (n > max) n = max;
    for (unsigned off = 0; off < n; off += 88) {
        char tb[100]; unsigned k = 0;
        for (unsigned i = off; i < n && i < off + 88; ++i) tb[k++] = (s[i] >= 32 && s[i] < 127) ? (char)s[i] : ' ';
        tb[k] = 0; NOTE("%s %s", tag, tb);
    }
}

static int tag_is(const unsigned char *t, unsigned tl, const char *name)
{
    unsigned i = 0; while (name[i]) ++i;
    if (i != tl) return 0;
    for (unsigned j = 0; j < tl; ++j) if (t[j] != (unsigned char)name[j]) return 0;
    return 1;
}

/* Find <key>name</key> in an XML plist and copy the value after it: the text of a string, integer or data element,
 * or the bare tag name (true/ false/) for booleans. */
static int xml_get(const unsigned char *x, unsigned n, const char *key, char *out, unsigned osz)
{
    unsigned kl = 0; while (key[kl]) ++kl;
    for (unsigned i = 0; i + 10 + kl < n; ++i) {
        if (x[i] != '<' || x[i + 1] != 'k' || x[i + 2] != 'e' || x[i + 3] != 'y' || x[i + 4] != '>') continue;
        unsigned j = 0; while (j < kl && x[i + 5 + j] == (unsigned char)key[j]) ++j;
        if (j != kl || x[i + 5 + kl] != '<') continue;
        unsigned p = i + 5 + kl + 6;
        while (p < n && (x[p] == ' ' || x[p] == '\n' || x[p] == '\t' || x[p] == '\r')) ++p;
        if (p >= n || x[p] != '<') return 0;
        unsigned te = p + 1, k = 0;
        while (te < n && x[te] != '>') ++te;
        unsigned tl = te - (p + 1);
        int inner = tag_is(x + p + 1, tl, "string") || tag_is(x + p + 1, tl, "integer") || tag_is(x + p + 1, tl, "data");
        unsigned q = inner ? te + 1 : p + 1;
        if (inner) { while (q < n && x[q] != '<' && k + 1 < osz) out[k++] = (char)x[q++]; }
        else { while (q < te && k + 1 < osz) out[k++] = (char)x[q++]; }
        out[k] = 0; return 1;
    }
    return 0;
}

static unsigned slen_(const char *s) { unsigned n = 0; while (s[n]) ++n; return n; }
static int has_text(const char *hay, const char *needle)
{
    unsigned hl = slen_(hay), nl = slen_(needle);
    for (unsigned i = 0; i + nl <= hl; ++i) { unsigned j = 0; while (j < nl && hay[i + j] == needle[j]) ++j; if (j == nl) return 1; }
    return 0;
}

/* ---- files on the key, read before it is pulled */
static char pair_buid[48], pair_hostid[48];
static char pem_rootc[2048], pem_rootk[2048], pem_hostc[2048], pem_devc[2048];
static unsigned pem_rootc_n, pem_rootk_n, pem_hostc_n, pem_devc_n;
static int pair_flag;     /* PAIRED.TXT exists: a Pair request was accepted on an earlier run */

static unsigned read_file(const char *path, char *buf, unsigned max)
{
    int fd = open(path, 0, 0);
    if (fd < 0) return 0;
    int n = read(fd, buf, max - 1); close(fd);
    if (n <= 0) return 0;
    buf[n] = 0; return (unsigned)n;
}
static int pair_loaded;
extern void ap_set_identity(const unsigned char *seed, const char *pi, const unsigned char *info, unsigned info_n);
extern void ap_set_pairing(const char *id, const unsigned char *ltpk);
extern const unsigned char *ap_pubkey(void);
static unsigned char info_bin[4096];

static unsigned char native_info[4096];
static unsigned native_info_n;
static void load_pair_files(void)
{
    char b[128]; unsigned n = read_file(ROOT "/CPAIR/IDS.TXT", b, sizeof b);
    if (!n) { static int told; if (!told) { told = 1; NOTE("pair: no /CPAIR/IDS.TXT readable (key already pulled?); retrying while the key is in the port"); } return; }
    pair_loaded = 1;
    char *dst[2] = { pair_buid, pair_hostid };
    unsigned line = 0, k = 0;
    for (unsigned i = 0; i < n && line < 2; ++i) {
        char c = b[i];
        if (c == '\r' || c == '\n') { if (k) { dst[line][k] = 0; ++line; k = 0; } }
        else if (k < 47) dst[line][k++] = c;
    }
    if (k && line < 2) dst[line][k] = 0;
    pem_rootc_n = read_file(ROOT "/CPAIR/ROOTC.PEM", pem_rootc, sizeof pem_rootc);
    pem_rootk_n = read_file(ROOT "/CPAIR/ROOTK.PEM", pem_rootk, sizeof pem_rootk);
    pem_hostc_n = read_file(ROOT "/CPAIR/HOSTC.PEM", pem_hostc, sizeof pem_hostc);
    pem_devc_n = read_file(ROOT "/CPAIR/DEVC.PEM", pem_devc, sizeof pem_devc);
    { char fb[16]; pair_flag = read_file(ROOT "/CPAIR/PAIRED.TXT", fb, sizeof fb) ? 1 : 0; }
    NOTE("pair: ids %u/%u chars, certificates root %u key %u host %u device %u bytes, paired flag %d",
         slen_(pair_buid), slen_(pair_hostid), pem_rootc_n, pem_rootk_n, pem_hostc_n, pem_devc_n, pair_flag);
    {   /* AirPlay receiver identity: ACC.BIN = 32-byte Ed25519 seed + the accessory id string; INFO.BIN = the /info plist */
        static char acc[96]; unsigned an = read_file(ROOT "/CPAIR/ACC.BIN", acc, sizeof acc), inn = 0;
        /* Optional display profile. Preserve the native plist for rollback. */
        inn = read_file(ROOT "/CPAIR/FAST.BIN", (char *)info_bin, sizeof info_bin);
        video_fast = inn >= 40 && inn < sizeof info_bin - 1 && !memcmp(info_bin, "bplist00", 8);
        if (video_fast) {
            native_info_n = read_file(ROOT "/CPAIR/INFO.BIN", (char *)native_info, sizeof native_info);
            NOTE("video: FAST.BIN requests the 400x240 profile");
        }
        else inn = 0;
        if (!inn) { int fd = open(ROOT "/CPAIR/INFO.BIN", 0, 0); if (fd >= 0) { int r = read(fd, info_bin, sizeof info_bin); close(fd); if (r > 0) inn = (unsigned)r; } }
        if (an > 33 && inn) { acc[an] = 0; ap_set_identity((const unsigned char *)acc, acc + 32, info_bin, inn); NOTE("airplay: identity loaded, /info plist %u bytes", inn); }
        else NOTE("airplay: ACC.BIN (%u bytes) or INFO.BIN (%u bytes) missing on the key: no AirPlay identity", an, inn);
        static char ctl[96]; unsigned cn = read_file(ROOT "/CPAIR/CTRL.BIN", ctl, sizeof ctl);
        if (cn > 33 && (unsigned char)ctl[0] + 33u <= cn) { char id[48]; unsigned il = (unsigned char)ctl[0]; if (il > 40) il = 40; for (unsigned i = 0; i < il; ++i) id[i] = ctl[1 + i]; id[il] = 0;
            ap_set_pairing(id, (const unsigned char *)ctl + 1 + (unsigned char)ctl[0]); NOTE("airplay: stored pairing loaded"); }
        else NOTE("airplay: no stored pairing yet (the phone will run pair-setup)");
    }
}

static unsigned b64(const unsigned char *in, unsigned n, char *out)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned o = 0;
    for (unsigned i = 0; i < n; i += 3) {
        unsigned v = (unsigned)in[i] << 16 | (i + 1 < n ? (unsigned)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = t[v >> 18 & 63]; out[o++] = t[v >> 12 & 63];
        out[o++] = i + 1 < n ? t[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? t[v & 63] : '=';
    }
    out[o] = 0; return o;
}

/* ---- lockdown messages: 4-byte big-endian length + XML plist, over plain TCP or (after StartSession) over TLS */
static unsigned char xml_buf[900], rep[4096], pbuf[7600];
static int lk_tls, lk_label = 1;
static void *tls_ctx, *tls_ssl, *tls_rbio, *tls_wbio;

static void tls_log_err(const char *what, int rc)
{
    int k = 0; unsigned long e;
    while (k < 3 && (e = ERR_get_error()) != 0) { char b[90]; ERR_error_string_n(e, b, sizeof b); NOTE("tls %s rc=%d: %s", what, rc, b); ++k; }
    if (!k) NOTE("tls %s rc=%d (no OpenSSL error queued)", what, rc);
}
static int tls_flush(void)
{
    static unsigned char t[1200];
    while (BIO_ctrl_pending(tls_wbio) > 0) {
        int n = BIO_read(tls_wbio, t, sizeof t);
        if (n <= 0) break;
        if (tcp_send(0x10, t, (unsigned)n)) return -1;
    }
    return 0;
}
static void tls_feed(void) { if (alen) { BIO_write(tls_rbio, app, (int)alen); alen = 0; } }

static void tls_close(void)
{
    if (tls_ssl) SSL_free(tls_ssl);        /* also frees both memory BIOs */
    if (tls_ctx) SSL_CTX_free(tls_ctx);
    tls_ssl = tls_ctx = tls_rbio = tls_wbio = 0; lk_tls = 0;
}

/* TLS 1.0 client (the highest version this kernel's OpenSSL 0.9.8l speaks) on the open TCP connection, using the root
 * certificate and key as client identity, as AllPlay does. Memory BIOs connect OpenSSL to our mini TCP. */
static int tls_open(void)
{
    SSL_library_init(); SSL_load_error_strings();
    { unsigned seed[24]; for (int i = 0; i < 24; ++i) { seed[i] = sysTimestamp() ^ (unsigned)tickGet() << 3 ^ (unsigned)i * 2654435761u; if (i % 4 == 0) taskDelay(1); } RAND_seed(seed, sizeof seed); }
    tls_ctx = SSL_CTX_new(TLSv1_client_method());
    if (!tls_ctx) { tls_log_err("ctx", 0); return 0; }
    void *bi = BIO_new_mem_buf(pem_rootc, (int)pem_rootc_n); void *x = bi ? PEM_read_bio_X509(bi, 0, 0, 0) : 0; if (bi) BIO_free(bi);
    if (!x) { tls_log_err("root certificate", 0); return 0; }
    int r1 = SSL_CTX_use_certificate(tls_ctx, x); X509_free(x);
    bi = BIO_new_mem_buf(pem_rootk, (int)pem_rootk_n); void *k = bi ? PEM_read_bio_PrivateKey(bi, 0, 0, 0) : 0; if (bi) BIO_free(bi);
    if (!k) { tls_log_err("root key", 0); return 0; }
    int r2 = SSL_CTX_use_PrivateKey(tls_ctx, k); EVP_PKEY_free(k);
    if (r1 != 1 || r2 != 1) { tls_log_err("identity", r1 * 10 + r2); return 0; }
    SSL_CTX_set_verify(tls_ctx, 0, 0);
    tls_ssl = SSL_new(tls_ctx); tls_rbio = BIO_new(BIO_s_mem()); tls_wbio = BIO_new(BIO_s_mem());
    if (!tls_ssl || !tls_rbio || !tls_wbio) { tls_log_err("setup", 0); return 0; }
    SSL_set_bio(tls_ssl, tls_rbio, tls_wbio); SSL_set_connect_state(tls_ssl);
    for (int i = 0; i < 60; ++i) {
        int rc = SSL_do_handshake(tls_ssl);
        if (tls_flush()) return 0;
        if (rc == 1) {
            void *c = SSL_get_current_cipher(tls_ssl);
            NOTE("tls handshake OK: %s, cipher %s", SSL_get_version(tls_ssl), c ? SSL_CIPHER_get_name(c) : "?");
            return 1;
        }
        int err = SSL_get_error(tls_ssl, rc);
        if (err == 2) {                                      /* wants more bytes from the phone */
            if (!alen) tcp_pump(500);
            if (tcp_rst || tcp_eof) { NOTE("tls handshake: the phone closed the connection (rst=%d fin=%d)", tcp_rst, tcp_eof); }
            tls_feed();
            if (tcp_rst || tcp_eof) return 0;
        } else if (err != 3) { tls_log_err("handshake", rc); return 0; }
    }
    NOTE("tls handshake timed out");
    return 0;
}

static unsigned lk_wait_plain(void)
{
    unsigned need = 0;
    for (int i = 0; i < 24 && !tcp_rst && !tcp_eof; ++i) {
        if (alen >= 4) { need = r32(app) + 4; if (need >= sizeof(app)) { NOTE("usb lockdown reply too long (%u)", need); return 0; } if (alen >= need) break; }
        tcp_pump(500);
    }
    if (!need || alen < need) { NOTE("usb lockdown no complete reply (have %u need %u rst=%d eof=%d)", alen, need, tcp_rst, tcp_eof); return 0; }
    for (unsigned i = 0; i < need; ++i) rep[i] = app[i];
    rep[need] = 0; alen = 0;
    return need - 4;
}
static unsigned lk_wait_tls(void)
{
    unsigned have = 0, need = 0;
    for (int i = 0; i < 40; ++i) {
        tls_feed();
        int r = SSL_read(tls_ssl, rep + have, (int)(sizeof(rep) - 1 - have));
        tls_flush();
        if (r > 0) {
            have += (unsigned)r;
            if (have >= 4) need = r32(rep) + 4;
            if (need && need >= sizeof(rep)) { NOTE("tls lockdown reply too long (%u)", need); return 0; }
            if (need && have >= need) { rep[need] = 0; return need - 4; }
            continue;
        }
        int err = SSL_get_error(tls_ssl, r);
        if (err == 2) { tcp_pump(500); if (tcp_rst || tcp_eof) { tls_feed(); } }
        else { tls_log_err("read", r); return 0; }
        if ((tcp_rst || tcp_eof) && !alen) break;
    }
    NOTE("tls lockdown no complete reply (have %u need %u)", have, need);
    return 0;
}

/* Send a prepared message (msg[0..3] already holds the length) and wait for the reply, which lands in rep[]. */
static unsigned lk_xfer(unsigned char *msg, unsigned total)
{
    alen = 0;
    for (unsigned off = 0; off < total; ) {
        unsigned c = total - off; if (c > 1200) c = 1200;
        if (lk_tls) { int w = SSL_write(tls_ssl, msg + off, (int)c); if (w != (int)c) { tls_log_err("write", w); return 0; } if (tls_flush()) return 0; }
        else if (tcp_send(0x10, msg + off, c)) return 0;
        off += c;
    }
    return lk_tls ? lk_wait_tls() : lk_wait_plain();
}

/* A lockdown request with up to two extra string key/value pairs. The value of a key named "Value" is never logged. */
static unsigned lk_call(const char *request, const char *k1, const char *v1, const char *k2, const char *v2)
{
    unsigned n = 0;
    char *p = (char *)xml_buf + 4;
    n += (unsigned)sprintf(p + n,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n");
    if (lk_label) n += (unsigned)sprintf(p + n, "\t<key>Label</key>\n\t<string>carplay</string>\n");
    n += (unsigned)sprintf(p + n, "\t<key>Request</key>\n\t<string>%s</string>\n", request);
    if (k1) n += (unsigned)sprintf(p + n, "\t<key>%s</key>\n\t<string>%s</string>\n", k1, v1);
    if (k2) n += (unsigned)sprintf(p + n, "\t<key>%s</key>\n\t<string>%s</string>\n", k2, v2);
    n += (unsigned)sprintf(p + n, "</dict>\n</plist>\n");
    be32(xml_buf, n);
    NOTE("usb lockdown%s %s%s%s", lk_tls ? " (tls)" : "", request, k1 && !has_text(k1, "Value") ? " " : "", k1 && k1[0] == 'K' ? v1 : "");
    return lk_xfer(xml_buf, n + 4);
}

static void tcp_close(void) { tcp_send(0x11, 0, 0); tcp_pump(300); }

/* The Pair request: our three certificates as base64 of their PEM text, plus the two IDs. */
static unsigned build_pair(void)
{
    char *p = (char *)pbuf + 4; unsigned n = 0;
    n += (unsigned)sprintf(p + n,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n\t<key>Label</key>\n\t<string>carplay</string>\n\t<key>PairRecord</key>\n\t<dict>\n\t\t<key>DeviceCertificate</key>\n\t\t<data>");
    n += b64((const unsigned char *)pem_devc, pem_devc_n, p + n);
    n += (unsigned)sprintf(p + n, "</data>\n\t\t<key>HostCertificate</key>\n\t\t<data>");
    n += b64((const unsigned char *)pem_hostc, pem_hostc_n, p + n);
    n += (unsigned)sprintf(p + n, "</data>\n\t\t<key>HostID</key>\n\t\t<string>%s</string>\n\t\t<key>RootCertificate</key>\n\t\t<data>", pair_hostid);
    n += b64((const unsigned char *)pem_rootc, pem_rootc_n, p + n);
    n += (unsigned)sprintf(p + n, "</data>\n\t\t<key>SystemBUID</key>\n\t\t<string>%s</string>\n\t</dict>\n"
        "\t<key>PairingOptions</key>\n\t<dict>\n\t\t<key>ExtendedPairingErrors</key>\n\t\t<true/>\n\t</dict>\n"
        "\t<key>ProtocolVersion</key>\n\t<string>2</string>\n\t<key>Request</key>\n\t<string>Pair</string>\n</dict>\n</plist>\n", pair_buid);
    be32(pbuf, n);
    return n + 4;
}
