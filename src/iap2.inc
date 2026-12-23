/* ---------------------------------------------------------------------- iAP2 on the carkit stream
 * Port of AllPlay's wired link (core/projection/carplay/iap2: link.cpp, wire.cpp, wired_link.cpp): marker + SYN as the
 * initiating host, link frames with checksums, CSM messages, then identification. No acknowledgement timers: the wired link
 * declares zero retransmissions, and every data frame from the phone is acknowledged at once. */
static unsigned g_mux_if;
static unsigned char chip_cert[1300];
static volatile unsigned chip_cert_len, chip_ready;
static unsigned chip_sign(const unsigned char *ch, unsigned chn, unsigned char *sig, unsigned max);

/* byte stream on the carkit connection: TLS if the service asked for it, plain TCP otherwise */
static int st_write(const unsigned char *b, unsigned n)
{
    for (unsigned off = 0; off < n; ) {
        unsigned c = n - off; if (c > 1200) c = 1200;
        if (tls_ssl) { int w = SSL_write(tls_ssl, b + off, (int)c); if (w != (int)c) { tls_log_err("iap2 write", w); return -1; } if (tls_flush()) return -1; }
        else if (tcp_send(0x10, b + off, c)) return -1;
        off += c;
    }
    return 0;
}
static int st_read(unsigned char *b, unsigned max, unsigned ms)
{
    if (mux_dead) return -1;
    if (tls_ssl) {
        for (int pass = 0; pass < 2; ++pass) {
            tls_feed();
            int r = SSL_read(tls_ssl, b, (int)max);
            tls_flush();
            if (r > 0) return r;
            if (SSL_get_error(tls_ssl, r) != 2) { tls_log_err("iap2 read", r); return -1; }
            if (pass == 0) tcp_pump(ms);
        }
        return (tcp_rst || tcp_eof) ? -1 : 0;
    }
    if (!alen) tcp_pump(ms);
    if (!alen) return (tcp_rst || tcp_eof) ? -1 : 0;
    unsigned n = alen < max ? alen : max;
    for (unsigned i = 0; i < n; ++i) b[i] = app[i];
    for (unsigned i = n; i < alen; ++i) app[i - n] = app[i];
    alen -= n; return (int)n;
}

#define L_NEG 1
#define L_NORMAL 2
#define L_DEAD 3
static int l_state;
static unsigned l_sent_seq, l_last_acked, l_last_rx, l_have_rx, l_syn_ok;
static unsigned l_peer_maxout, l_peer_maxlen, l_peer_retrans, l_peer_maxretr, l_peer_maxacks;
static unsigned char lrx[4096], csm[4096];
static unsigned lrx_n, csm_n, csm_drop;
typedef struct { unsigned seq, len, deadline, tries, used; unsigned char d[1040]; } Unacked;
static Unacked unacked[6];

static void l_feed(const unsigned char *b, unsigned n);
static void l_dead(const char *why) { if (l_state != L_DEAD) { l_state = L_DEAD; NOTE("iap2 link dead: %s", why); } }

static int l_frame(unsigned ctl, unsigned seq, unsigned sess, const unsigned char *pl, unsigned n)
{
    static unsigned char f[1500];
    if (n > 1450) return -1;
    unsigned len = 9 + (n ? n + 1 : 0);
    f[0] = 0xff; f[1] = 0x5a; f[2] = (unsigned char)(len >> 8); f[3] = (unsigned char)len; f[4] = (unsigned char)ctl;
    f[5] = (unsigned char)seq; f[6] = (unsigned char)l_last_rx; f[7] = (unsigned char)sess;
    unsigned sum = 0; for (unsigned i = 0; i < 8; ++i) sum += f[i];
    f[8] = (unsigned char)(0u - sum);
    if (n) { unsigned ps = 0; for (unsigned i = 0; i < n; ++i) { f[9 + i] = pl[i]; ps += pl[i]; } f[9 + n] = (unsigned char)(0u - ps); }
    return st_write(f, len);
}
static void l_send_syn(void)
{
    /* version 1, maxOutgoing 4, maxLength 0xffff, retransmission 0, ack timeout 0, maxRetransmissions 0, maxAcks 0;
     * sessions: control 10 (kind 0, version 2), external accessory 11 (2,1), file transfer 12 (1,2) */
    static const unsigned char p[19] = { 1, 4, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 10, 0, 2, 11, 2, 1, 12, 1, 2 };
    l_frame(0x80, l_sent_seq, 0, p, sizeof p);
}
static void l_ack_only(void) { l_frame(0x40, l_sent_seq, 0, 0, 0); }

static void l_drop_acked(void)
{
    for (int i = 0; i < 6; ++i) if (unacked[i].used && ((l_last_acked - unacked[i].seq) & 255u) < 128u) unacked[i].used = 0;
}
static int l_send_ctl(const unsigned char *pl, unsigned n)
{
    if (l_state != L_NORMAL) return -1;
    for (int w = 0; w < 40 && ((l_sent_seq - l_last_acked) & 255u) >= l_peer_maxout; ++w) {   /* window full: let acks arrive */
        unsigned char rb[256]; int r = st_read(rb, sizeof rb, 50); if (r < 0) return -1;
        if (r > 0) l_feed(rb, (unsigned)r);
    }
    l_sent_seq = (l_sent_seq + 1) & 255u;
    int r = l_frame(0x40, l_sent_seq, 10, pl, n);
    if (l_peer_maxretr > 0) {
        for (int i = 0; i < 6; ++i) if (!unacked[i].used) {
            unacked[i].used = 1; unacked[i].seq = l_sent_seq; unacked[i].len = n; unacked[i].tries = 0;
            unacked[i].deadline = now_ms() + (l_peer_retrans ? l_peer_retrans : 4000);
            for (unsigned k = 0; k < n && k < sizeof unacked[i].d; ++k) unacked[i].d[k] = pl[k];
            break;
        }
    } else l_last_acked = l_sent_seq;
    return r;
}
static void l_tick(void)
{
    if (l_state != L_NORMAL) return;
    for (int i = 0; i < 6; ++i) if (unacked[i].used && (int)(now_ms() - unacked[i].deadline) >= 0) {
        if (++unacked[i].tries > l_peer_maxretr) { l_dead("a data frame was never acknowledged"); return; }
        l_frame(0x40, unacked[i].seq, 10, unacked[i].d, unacked[i].len);
        unacked[i].deadline = now_ms() + (l_peer_retrans ? l_peer_retrans : 4000);
    }
}

static void l_handle(unsigned ctl, unsigned seq, unsigned ack, const unsigned char *pl, unsigned n)
{
    if (ctl & 0x10) { l_dead("the phone sent a reset"); return; }
    if ((ctl & 0x80) && n >= 10 && pl[0] == 1 && l_state == L_NEG) {
        l_peer_maxout = pl[1]; l_peer_maxlen = (unsigned)pl[2] << 8 | pl[3]; l_peer_retrans = (unsigned)pl[4] << 8 | pl[5];
        l_peer_maxretr = pl[8]; l_peer_maxacks = pl[9]; l_syn_ok = 1; l_last_rx = seq; l_have_rx = 1;
        NOTE("iap2 phone SYN: maxOutgoing=%u maxLength=%u retrans=%ums maxRetrans=%u maxAcks=%u", l_peer_maxout, l_peer_maxlen, l_peer_retrans, l_peer_maxretr, l_peer_maxacks);
        l_ack_only();
    }
    if (ctl & 0x40) {
        if (l_state == L_NEG) {
            if (!l_syn_ok || l_peer_maxlen <= 10 || l_peer_maxout == 0) { l_dead("the phone's link parameters are unusable"); return; }
            l_state = L_NORMAL; NOTE("iap2 link is up (NORMAL)");
        }
        if (l_state == L_NORMAL) { l_last_acked = ack; l_drop_acked(); }
    }
    if (ctl == 0x40 && n > 0 && l_state == L_NORMAL) {
        unsigned d = (seq - l_last_rx) & 255u;
        if (l_have_rx && d == 0) { l_ack_only(); return; }
        if (l_have_rx && d != 1) { NOTE("iap2 out-of-order frame seq %u (last %u): dropped", seq, l_last_rx); l_ack_only(); return; }
        l_last_rx = seq; l_have_rx = 1;
        if (csm_n + n > sizeof csm) { NOTE("iap2 message buffer full"); csm_n = 0; }
        for (unsigned i = 0; i < n; ++i) csm[csm_n + i] = pl[i];
        csm_n += n;
        l_ack_only();
    }
}

static void l_feed(const unsigned char *b, unsigned n)
{
    for (unsigned i = 0; i < n && lrx_n < sizeof lrx; ++i) lrx[lrx_n++] = b[i];
    for (;;) {
        unsigned off = 0;
        while (lrx_n - off >= 2 && !(lrx[off] == 0xff && lrx[off + 1] == 0x5a)) ++off;
        if (off) { for (unsigned i = off; i < lrx_n; ++i) lrx[i - off] = lrx[i]; lrx_n -= off; }
        if (lrx_n < 9) return;
        unsigned len = (unsigned)lrx[2] << 8 | lrx[3];
        int bad = len < 9 || len > sizeof lrx;
        if (!bad && lrx_n < len) return;
        if (!bad) {
            unsigned hs = 0; for (unsigned i = 0; i < 9; ++i) hs += lrx[i];
            if (hs & 255u) bad = 1;
            else if (len > 9) { unsigned ps = 0; for (unsigned i = 9; i < len; ++i) ps += lrx[i]; if (ps & 255u) { NOTE("iap2 payload checksum error"); for (unsigned i = len; i < lrx_n; ++i) lrx[i - len] = lrx[i]; lrx_n -= len; continue; } }
        }
        if (bad) { for (unsigned i = 1; i < lrx_n; ++i) lrx[i - 1] = lrx[i]; --lrx_n; continue; }
        unsigned pn = len > 10 ? len - 10 : 0;
        l_handle(lrx[4], lrx[5], lrx[6], lrx + 9, pn);
        if (l_state == L_DEAD) return;
        for (unsigned i = len; i < lrx_n; ++i) lrx[i - len] = lrx[i]; lrx_n -= len;
    }
}

/* CSM messages: 0x40 0x40, u16 length (header included), u16 message id, then parameters (u16 length, u16 id, payload) */
static unsigned char cb[1400];
static unsigned cn;
static void cm_begin(unsigned id) { cn = 0; cb[cn++] = 0x40; cb[cn++] = 0x40; cb[cn++] = 0; cb[cn++] = 0; cb[cn++] = (unsigned char)(id >> 8); cb[cn++] = (unsigned char)id; }
static unsigned cp_open(unsigned id) { unsigned st = cn; cb[cn++] = 0; cb[cn++] = 0; cb[cn++] = (unsigned char)(id >> 8); cb[cn++] = (unsigned char)id; return st; }
static void cp_close(unsigned st) { unsigned l = cn - st; cb[st] = (unsigned char)(l >> 8); cb[st + 1] = (unsigned char)l; }
static void cp_u8(unsigned id, unsigned v) { unsigned st = cp_open(id); cb[cn++] = (unsigned char)v; cp_close(st); }
static void cp_u16(unsigned id, unsigned v) { unsigned st = cp_open(id); cb[cn++] = (unsigned char)(v >> 8); cb[cn++] = (unsigned char)v; cp_close(st); }
static void cp_void(unsigned id) { unsigned st = cp_open(id); cp_close(st); }
static void cp_str(unsigned id, const char *s) { unsigned st = cp_open(id); while (*s) cb[cn++] = (unsigned char)*s++; cb[cn++] = 0; cp_close(st); }
static void cp_u16list(unsigned id, const unsigned short *v, unsigned n) { unsigned st = cp_open(id); for (unsigned i = 0; i < n; ++i) { cb[cn++] = (unsigned char)(v[i] >> 8); cb[cn++] = (unsigned char)v[i]; } cp_close(st); }
static int cm_send(void)
{
    cb[2] = (unsigned char)(cn >> 8); cb[3] = (unsigned char)cn;
    unsigned maxp = l_peer_maxlen > 10 ? l_peer_maxlen - 10 : 512; if (maxp > 1400) maxp = 1400;
    for (unsigned off = 0; off < cn; off += maxp) { unsigned c = cn - off; if (c > maxp) c = maxp; if (l_send_ctl(cb + off, c)) return -1; }
    return 0;
}

static void cp_bytes(unsigned id, const unsigned char *d, unsigned n) { unsigned st = cp_open(id); for (unsigned i = 0; i < n; ++i) cb[cn++] = d[i]; cp_close(st); }
/* Parameter `id` of a message body, or 0. */
static const unsigned char *find_param(const unsigned char *body, unsigned bl, unsigned id, unsigned *plen)
{
    for (unsigned p = 0; p + 4 <= bl; ) {
        unsigned l = (unsigned)body[p] << 8 | body[p + 1];
        if (l < 4 || p + l > bl) break;
        if (((unsigned)body[p + 2] << 8 | body[p + 3]) == id) { *plen = l - 4; return body + p + 4; }
        p += l;
    }
    return 0;
}

/* The wired identification (same identity strings and message lists as AllPlay uses with a real iPhone). */
/* Second stage of the wired bring-up (AllPlay wired_link.cpp): power source update, then the five subscriptions. The head unit's USB
 * port is a plain 500 mA port, so that is what is declared. */
static volatile int ncm_early_start, ncm_start_sent;   /* function 0 needs 0x4301 before it takes frames */
static volatile int ncm_link_up;   /* set by the NCM task once the bulk pipes are open */
static volatile int ncm_stop;     /* a new phone attach asks the previous network task to end */
static volatile int ncm_go;      /* set by the iAP2 task: bring the network link up now */
/* 0x4301 CarPlayStartSession (AllPlay wired_link.cpp): group 0 = our IPv6 link-local address (no zone), param 2 = AirPlay port,
 * param 4 = accessory public key as hex, param 5 = source version. */
static void send_start_session(void)
{
    for (int t = 0; t < 50 && !ncm_link_up && !ncm_early_start; ++t) taskDelay(hz / 10);
    const unsigned char *pk = ap_pubkey(); char hex[65];
    if (!pk || !pair_loaded) { NOTE("iap2: no accessory identity loaded (ACC.BIN), not sending 0x4301"); return; }
    for (int i = 0; i < 32; ++i) { hex[2 * i] = "0123456789abcdef"[pk[i] >> 4]; hex[2 * i + 1] = "0123456789abcdef"[pk[i] & 15]; } hex[64] = 0;
    cm_begin(0x4301);
    { unsigned g = cp_open(0); cp_str(0, "fe80::50ff:fe45:5501"); cp_close(g); }
    { unsigned st = cp_open(2); cb[cn++] = 0; cb[cn++] = 0; cb[cn++] = 0x1b; cb[cn++] = 0x58; cp_close(st); }   /* u32 7000 */
    cp_str(3, "02:00:50:45:55:01");            /* deviceIdentifier = our /info deviceID; AllPlay always sends it and notes the phone does not dial without it */
    cp_str(4, hex);
    cp_str(5, "950.7.1");
    int r = cm_send();
    NOTE("iap2 sent 0x4301 CarPlayStartSession (ncm link %s), rc=%d", ncm_link_up ? "up" : "not up", r);
}

static void send_power_and_subscriptions(void)
{
    cm_begin(0xae03); cp_u16(0, 500); cp_u8(1, 1); cm_send();
    { cm_begin(0x5000); unsigned g = cp_open(0); static const unsigned short a[5] = { 1, 4, 6, 12, 26 }; for (int i = 0; i < 5; ++i) cp_void(a[i]); cp_close(g);
      g = cp_open(1); static const unsigned short b[3] = { 0, 1, 7 }; for (int i = 0; i < 3; ++i) cp_void(b[i]); cp_close(g); cm_send(); }
    { cm_begin(0x5200); cp_u16(0, 42); cp_void(1); cp_void(2); cm_send(); }
    { cm_begin(0xae00); cp_void(4); cp_void(5); cp_void(6); cm_send(); }
    { cm_begin(0x4157); cp_void(0); cp_void(4); cp_void(5); cm_send(); }
    { cm_begin(0x4154); static const unsigned char c[6] = { 0, 1, 2, 3, 4, 11 }; for (int i = 0; i < 6; ++i) cp_void(c[i]); cm_send(); }
    NOTE("iap2 sent 0xae03 power (500 mA) and the 5 subscriptions");
}

static void send_identification(void)
{
    static const unsigned short sent[] = { 0xaa01, 0xaa03, 0x5000, 0x5002, 0x5200, 0x5203, 0xae00, 0xae02, 0x4157, 0x4159, 0x4154, 0x4156, 0xae03, 0x4301 };
    static const unsigned short recv[] = { 0xaa00, 0xaa02, 0xaa04, 0xaa05, 0xea00, 0xea01, 0x5001, 0x5201, 0x5202, 0xae01, 0x4158, 0x4155, 0x4300 };
    cm_begin(0x1d01);
    cp_str(0, "AllPlay"); cp_str(1, "AllPlay1,1"); cp_str(2, "AllPlay"); cp_str(3, "000000000000"); cp_str(4, "1.0"); cp_str(5, "1.0");
    cp_u16list(6, sent, sizeof sent / sizeof sent[0]); cp_u16list(7, recv, sizeof recv / sizeof recv[0]);
    cp_u8(8, 2); cp_u16(9, 20);
    { unsigned g = cp_open(10); cp_u8(0, 1); cp_str(1, "com.allplay.receiver"); cp_u8(2, 0); cp_close(g); }
    cp_str(12, "en");
    { unsigned st = cp_open(13); cb[cn++] = 'e'; cb[cn++] = 'n'; cb[cn++] = 0; cp_close(st); }
    { unsigned g = cp_open(16); cp_u16(0, 0); cp_str(1, "USBHostTransport"); cp_void(2); cp_u8(3, g_mux_if); cp_void(4); cp_close(g); }
    { unsigned g = cp_open(30); cp_u16(0, 42); cp_str(1, "RouteGuidance"); cp_u16(2, 64); cp_u16(4, 64); cp_u16(6, 8); cp_close(g); }
    int r = cm_send();
    NOTE("iap2 sent IdentificationInformation 0x1d01 (%u bytes, USB interface %u) rc=%d", cn, g_mux_if, r);
}

/* Next complete CSM message from the control session; body points into csm[] until the next call. */
static int csm_next(unsigned *id, const unsigned char **body, unsigned *blen)
{
    if (csm_drop) { for (unsigned i = csm_drop; i < csm_n; ++i) csm[i - csm_drop] = csm[i]; csm_n -= csm_drop; csm_drop = 0; }
    unsigned off = 0;
    while (csm_n - off >= 2 && !(csm[off] == 0x40 && csm[off + 1] == 0x40)) ++off;
    if (off) { for (unsigned i = off; i < csm_n; ++i) csm[i - off] = csm[i]; csm_n -= off; }
    if (csm_n < 6) return 0;
    unsigned len = (unsigned)csm[2] << 8 | csm[3];
    if (len < 6) { for (unsigned i = 1; i < csm_n; ++i) csm[i - 1] = csm[i]; --csm_n; return csm_next(id, body, blen); }
    if (csm_n < len) return 0;
    *id = (unsigned)csm[4] << 8 | csm[5]; *body = csm + 6; *blen = len - 6; csm_drop = len;
    return 1;
}

/* Run the iAP2 conversation on the open carkit stream for as long as the phone keeps it open: link negotiation, identification,
 * MFi authentication with the car's own chip, subscriptions, and the request to start CarPlay on the network link. */
static int iap2_run(void)      /* 1: the phone answered. 0: it did not, a new connection may help */
{
    l_state = L_NEG; l_sent_seq = 99; l_last_acked = 99; l_last_rx = 0; l_have_rx = 0; l_syn_ok = 0; lrx_n = csm_n = csm_drop = 0;
    for (int i = 0; i < 6; ++i) unacked[i].used = 0;
    static const unsigned char marker[6] = { 0xff, 0x55, 0x02, 0x00, 0xee, 0x10 };
    if (st_write(marker, 6)) { NOTE("iap2: cannot write to the carkit stream"); return 0; }
    l_send_syn();
    unsigned next_syn = now_ms() + 500, deadline = now_ms() + 8000, n_msgs = 0;
    int ident_sent = 0, ident_ok = 0, was_normal = 0, stop = 0, stage2 = 0, stage3 = 0, want_start = 0; unsigned t4300 = 0, allowed_t = 0;
    const unsigned go_delay_ms = 10000;      /* fallback if the phone never reports that CarPlay is allowed */
    unsigned char rb[1024];
    NOTE("iap2: marker and SYN sent");
    while (!stop && l_state != L_DEAD && (was_normal || (int)(now_ms() - deadline) < 0)) {      /* a phone answers within milliseconds, or not at all on this connection (car 143: silent for 46 s) */
        phone_act = tickGet();
        int n = st_read(rb, sizeof rb, 100);
        if (n < 0) { NOTE("iap2: the carkit stream closed"); break; }
        if (n > 0) l_feed(rb, (unsigned)n);
        if (l_state == L_NEG && (int)(now_ms() - next_syn) >= 0) { l_send_syn(); next_syn = now_ms() + 500; }
        l_tick();
        if (l_state == L_NORMAL && !was_normal) { was_normal = 1; NOTE("iap2: link up, waiting for the phone's StartIdentification"); }
        unsigned id; const unsigned char *body; unsigned bl;
        while (csm_next(&id, &body, &bl)) {
            ++n_msgs;
            { static unsigned n5001; if (id != 0x5001 || ++n5001 <= 3) NOTE("iap2 message 0x%04x (%u bytes)", id, bl); }
            if (id == 0x1d00) { send_identification(); ident_sent = 1; NOTE("iap2: sent identification (0x1d01)"); }
            else if (id == 0x1d02) { ident_ok = 1; NOTE("iap2: identification ACCEPTED (0x1d02)"); }
            else if (id == 0x1d03) {
                char ids[80]; unsigned k = 0;
                for (unsigned p = 0; p + 4 <= bl && k < 70; p += (unsigned)body[p] << 8 | body[p + 1] ? ((unsigned)body[p] << 8 | body[p + 1]) : 4) k += (unsigned)sprintf(ids + k, " %u", (unsigned)body[p + 2] << 8 | body[p + 3]);
                ids[k] = 0; NOTE("iap2: identification REJECTED, parameters:%s", ids); stop = 1;
            } else if (id == 0xaa00) {
                NOTE("iap2: phone asks for the MFi certificate (0xaa00)");
                for (int w = 0; w < 100 && !chip_ready && !quit; ++w) taskDelay(hz / 10);   /* the start-up read may still be retrying */
                if (!chip_ready) { NOTE("iap2: no certificate from the chip, cannot answer"); stop = 1; }
                else {
                    cm_begin(0xaa01); cp_bytes(0, chip_cert, chip_cert_len);
                    int r = cm_send(); NOTE("iap2 sent certificate 0xaa01 (%u bytes) rc=%d", chip_cert_len, r);
                }
            } else if (id == 0xaa02) {
                unsigned chl = 0; const unsigned char *ch = find_param(body, bl, 0, &chl);
                unsigned char sig[130]; unsigned sl = ch ? chip_sign(ch, chl, sig, sizeof sig) : 0;
                if (sl) {
                    cm_begin(0xaa03); cp_bytes(0, sig, sl);
                    int r = cm_send(); NOTE("iap2 sent signature 0xaa03 (%u bytes) rc=%d", sl, r);
                } else {
                    NOTE("iap2: cannot sign a %u-byte challenge (chip signs 20)", chl); stop = 1;
                }
            } else if (id == 0xaa05) { NOTE("iap2: authentication passed"); if (!stage2) { stage2 = 1; send_power_and_subscriptions(); }
            } else if (id == 0x4300) { if (!t4300) { t4300 = now_ms(); } if (stage3 < 4) want_start = 1;
            } else if (id == 0xaa04) { NOTE("iap2: authentication FAILED (0xaa04)"); stop = 1;
            } else if (id == 0x5001) { /* now-playing progress, every 0.4 s: not logged */ } else {
                if (id == 0x4158 && bl >= 5 && body[2] == 0 && body[3] == 0 && body[4] == 1 && !allowed_t) { allowed_t = now_ms(); NOTE("iap2: the phone reports CarPlay allowed (0x4158 value 1)"); } }
        }
        unsigned tnow = now_ms(), tref = (int)(allowed_t - t4300) > 0 ? allowed_t : t4300;
        int early = allowed_t && t4300 && (int)(tnow - tref - (pair_flag ? 100 : 1500)) >= 0; /* Let the phone settle after both the request and its Allow confirmation. */
        if (want_start && t4300 && ((int)(tnow - t4300 - go_delay_ms) >= 0 || early)) {
            if (!ncm_go) { ncm_go = 1; NOTE("iap2: %s, bringing the network link up", early ? "Allow seen" : "time is up"); }
            if (ncm_link_up || ncm_early_start) { want_start = 0; ++stage3; send_start_session(); ncm_start_sent = 1; }
        }
    }
    NOTE("iap2 finished: link %s, %u messages, identification sent %d accepted %d", l_state == L_NORMAL ? "up" : (l_state == L_DEAD ? "dead" : "never came up"), n_msgs, ident_sent, ident_ok);
    if (l_state == L_NEG) NOTE("iap2: the phone never answered our SYN");
    return was_normal;
}
