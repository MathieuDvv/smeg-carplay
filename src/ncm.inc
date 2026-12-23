/* The network link to the phone: CDC-NCM over the stock USB host stack, brought up the way Linux does it, then Bonjour and the
 * main network loop (docs/network.md). */

extern int usbdInterfaceSet(void *, void *, unsigned, unsigned);
extern int usbdDescriptorGet(void *, void *, int, int, int, int, int, void *, void *);

static struct {
    void *node; unsigned cfg, ctl_if, data_if, in_ep, out_ep, in_mps, out_mps, mac_idx, seg;
    unsigned ntb_in, ntb_out, out_align, out_div, out_rem;
    unsigned char mac_phone[6], mac_us[6];
    void *pin, *pout;
} nc;
static unsigned char ncm_cfg[1024]; static unsigned ncm_cfg_len;
enum { NCM_RX_SLOTS = 2, NCM_RX_BYTES = 16384 };
/* The stock driver wedged with several pending reads. Alternate buffers with one IRP in flight. */
static struct {
    unsigned char irp[0x60] __attribute__((aligned(8)));
    unsigned char data[NCM_RX_BYTES + 64] __attribute__((aligned(8)));
    volatile int done;
} ncm_rx[NCM_RX_SLOTS];
static unsigned char ncm_irp_out[0x60] __attribute__((aligned(8)));
static unsigned char ncm_tx[2048] __attribute__((aligned(8)));
static volatile int ncm_out_done; extern void cpnet_video_flush(void); int ap_video_held_now(void);
/* Linux parity: ipheth on the Apple Ethernet interface and the cdc_ncm status endpoint run from the moment the configuration is set */
static unsigned eth_if = 0xff, eth_in_ep, eth_in_mps, nc_caps; static void *eth_pin;
static unsigned char irp_nt[0x60] __attribute__((aligned(8))), irp_eth[0x60] __attribute__((aligned(8)));
static unsigned char nt_buf[32] __attribute__((aligned(8))), eth_buf[2048] __attribute__((aligned(8)));
static volatile int nt_done, eth_done, nt_pend, eth_pend; static int ncm_prepared = -1;
static unsigned nc_int_ep, nc_int_mps, nc_int_iv; static void *nc_pint;   /* the control interface's notification endpoint */
static volatile unsigned ncm_frames, ncm_ntbs, ncm_bytes, ncm_bad;
static volatile int ncm_running;
static volatile unsigned stat_net_gap;        /* longest pause of the network loop, for the health line */

static void mcpy(void *d, const void *s, unsigned n) { unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; }
static unsigned le16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static unsigned le32(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24; }
static void put_le16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put_le32(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }

static void ncm_cb(void *irp)
{
    for (unsigned k = 0; k < NCM_RX_SLOTS; ++k) {
        if (irp == (void *)ncm_rx[k].irp) {
            ncm_rx[k].done = 1;
            return;
        }
    }
    if (irp == (void *)irp_nt) nt_done = 1;
    else if (irp == (void *)irp_eth) eth_done = 1;
    else ncm_out_done = 1;
}
static int ncm_irp(void *pipe, unsigned char *irp, unsigned pid, unsigned char *buf, unsigned len, volatile int *done, unsigned timeout_ms)
{
    memset(irp, 0, 0x60);
    W32(irp, 0x20, irp); W16(irp, 0x24, 0x58); W32(irp, 0x30, ncm_cb); W32(irp, 0x38, timeout_ms);
    W32(irp, 0x40, len); W16(irp, 0x44, 1); W16(irp, 0x48, pid); W32(irp, 0x4c, buf); W32(irp, 0x50, len);
    *done = 0;
    return usbdTransfer(usb_client, pipe, irp);
}

static int ncm_rx_post(unsigned slot)
{
    return ncm_irp(nc.pin, ncm_rx[slot].irp, 0x69, ncm_rx[slot].data,
                   NCM_RX_BYTES, &ncm_rx[slot].done, 200);
}

/* Class request to the control interface. */
static int ncm_ctl(int in, unsigned req, unsigned value, unsigned char *buf, unsigned len)
{
    unsigned short n = 0;
    int r = usbdVendorSpecific(usb_client, nc.node, in ? 0xA1 : 0x21, (int)req, (int)value, (int)nc.ctl_if, (int)len, buf, &n);
    return r;
}

/* Find the first NCM control interface (02/0d), its union data interface, the MAC string index, and the data interface's alt-1 bulk pipes. */
static int ncm_parse(const unsigned char *cd, unsigned len, unsigned skip)
{
    int ctl = -1; unsigned cur_if = 0, cur_alt = 0, cur_cls = 0, cur_sub = 0, slave = 0; int have_union = 0;
    nc.data_if = 0; nc.in_ep = nc.out_ep = 0; nc.seg = 1514; nc.mac_idx = 0; nc_int_ep = 0; nc_caps = 0; eth_if = 0xff; eth_in_ep = 0;
    for (unsigned p = 0; p + 2 <= len && cd[p] >= 2; p += cd[p]) {
        unsigned t = cd[p + 1];
        if (t == 4 && p + 9 <= len) { cur_if = cd[p + 2]; cur_alt = cd[p + 3]; cur_cls = cd[p + 5]; cur_sub = cd[p + 6];
            if (cur_cls == 0xff && cur_sub == 0xfd && cd[p + 7] == 1 && eth_if == 0xff) eth_if = cur_if;
            if (ctl < 0 && cur_alt == 0 && cur_cls == 2 && cur_sub == 0x0d) { if (skip) --skip; else { ctl = (int)cur_if; nc.ctl_if = cur_if; } } }
        else if (t == 0x24 && ctl >= 0 && (int)cur_if == ctl && cur_alt == 0 && p + 4 <= len) {
            if (cd[p + 2] == 0x06 && cd[p + 0] >= 5) { have_union = 1; slave = cd[p + 4]; }
            else if (cd[p + 2] == 0x1a && cd[p] >= 6) nc_caps = cd[p + 5];
            else if (cd[p + 2] == 0x0f && cd[p] >= 13) { nc.mac_idx = cd[p + 3]; nc.seg = le16(cd + p + 8); }
        }
    }
    if (ctl < 0) return -1;
    nc.data_if = have_union ? slave : (unsigned)ctl + 1;
    cur_if = 0; cur_alt = 0;
    for (unsigned p = 0; p + 2 <= len && cd[p] >= 2; p += cd[p]) {
        unsigned t = cd[p + 1];
        if (t == 4 && p + 9 <= len) { cur_if = cd[p + 2]; cur_alt = cd[p + 3]; }
        else if (t == 5 && p + 7 <= len && eth_if != 0xff && cur_if == eth_if && cur_alt == 1 && (cd[p + 3] & 3) == 2 && (cd[p + 2] & 0x80)) { eth_in_ep = cd[p + 2]; eth_in_mps = le16(cd + p + 4); }
        else if (t == 5 && p + 7 <= len && ctl >= 0 && (int)cur_if == ctl && cur_alt == 0 && (cd[p + 3] & 3) == 3 && (cd[p + 2] & 0x80)) { nc_int_ep = cd[p + 2]; nc_int_mps = le16(cd + p + 4); nc_int_iv = cd[p + 6]; }
        else if (t == 5 && p + 7 <= len && cur_if == nc.data_if && cur_alt == 1 && (cd[p + 3] & 3) == 2) {
            unsigned a = cd[p + 2], mps = le16(cd + p + 4);
            if (a & 0x80) { nc.in_ep = a; nc.in_mps = mps; } else { nc.out_ep = a; nc.out_mps = mps; }
        }
    }
    return nc.in_ep && nc.out_ep ? 0 : -2;
}


static int ncm_send_frame(const unsigned char *fr, unsigned n);
extern int cpnet_start(const unsigned char *mac, const unsigned short *ports, int nports);
extern int cpnet_input(const unsigned char *b, unsigned len);
extern int cpnet_tick(void);
extern int cpnet_send(int i, const unsigned char *b, unsigned n);
extern int cpnet_close(int i);
void cp_note(const char *m) { NOTE("lwip: %s", m); }
unsigned cp_now_ms(void) { return now_ms(); }
int cp_tx_frame(const unsigned char *f, unsigned n) { return ncm_send_frame(f, n); }
void cp_tcp_event(int port, int ev, const unsigned char *d, unsigned n)
{
    if (port < 0 || port > 3) return;
    ap_tcp_event(port, ev, d, n);
}
void cp_udp_rx(int idx, const unsigned char *d, unsigned n) { ap_udp_rx(idx, d, n); }

static unsigned hexv(unsigned c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 16; }
static int ncm_read_mac(void)
{
    unsigned char s[64]; unsigned short got = 0; int ok = 0;
    if (!nc.mac_idx) return -1;
    if (usbdDescriptorGet(usb_client, nc.node, 0, 3, (int)nc.mac_idx, 0x0409, sizeof s, s, &got) != 0 || got < 26 || s[1] != 3) return -2;
    for (int i = 0; i < 6; ++i) { unsigned h = hexv(s[2 + i * 4]), l = hexv(s[2 + i * 4 + 2]); if (h > 15 || l > 15) return -3; nc.mac_phone[i] = (unsigned char)(h << 4 | l); ++ok; }
    return ok == 6 ? 0 : -3;
}

static unsigned short icmp6_sum(const unsigned char *src, const unsigned char *dst, const unsigned char *msg, unsigned n)
{
    unsigned sum = 0;
    for (int i = 0; i < 16; i += 2) sum += (unsigned)src[i] << 8 | src[i + 1];
    for (int i = 0; i < 16; i += 2) sum += (unsigned)dst[i] << 8 | dst[i + 1];
    sum += n; sum += 58;
    for (unsigned i = 0; i + 1 < n; i += 2) sum += (unsigned)msg[i] << 8 | msg[i + 1];
    if (n & 1) sum += (unsigned)msg[n - 1] << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (unsigned short)~sum;
}

/* One Ethernet frame out as a one-datagram NTB16. */
static unsigned ncm_seq_out;
static volatile int ncm_out_inflight;
/* mode 0: the phone's own "ncmx" block (16-byte header, then a table "ncxr" whose entry offsets count from the table);
 * mode 1: standard NTB16. The first frames go out in both formats until the phone shows which one it reads. */
static int ncm_send_one(const unsigned char *fr, unsigned n, int mode)
{
    if (n + 80 > sizeof ncm_tx) return -1;
    if (ncm_out_inflight && !ncm_out_done) { for (int t = 0; t < 100 && !ncm_out_done; ++t) taskDelay(1); if (!ncm_out_done) return -3; }
    unsigned total;
    if (mode == 0) {
        total = (62 + n + 3) & ~3u; memset(ncm_tx, 0, total);
        put_le32(ncm_tx, 0x786D636E); put_le16(ncm_tx + 4, 16); put_le16(ncm_tx + 6, ncm_seq_out++); put_le32(ncm_tx + 8, total); put_le32(ncm_tx + 12, 16);
        put_le32(ncm_tx + 16, 0x7278636E); put_le32(ncm_tx + 24, 46); put_le32(ncm_tx + 28, n); put_le32(ncm_tx + 32, 1);
        mcpy(ncm_tx + 62, fr, n);
    } else {
        unsigned ndp = (12 + n + 3) & ~3u; total = ndp + 16;
        memset(ncm_tx, 0, total);
        put_le32(ncm_tx, 0x484D434E); put_le16(ncm_tx + 4, 12); put_le16(ncm_tx + 6, ncm_seq_out++); put_le16(ncm_tx + 8, total); put_le16(ncm_tx + 10, ndp);
        mcpy(ncm_tx + 12, fr, n);
        put_le32(ncm_tx + ndp, 0x304D434E); put_le16(ncm_tx + ndp + 4, 16); put_le16(ncm_tx + ndp + 6, 0);
        put_le16(ncm_tx + ndp + 8, 12); put_le16(ncm_tx + ndp + 10, n);
    }
    /* never reuse the IRP or the buffer while an earlier transfer may still be pending in the USB stack (a timed-out send used to be followed by a new one on top of it) */
    if (ncm_out_inflight && !ncm_out_done) { for (int t = 0; t < 100 && !ncm_out_done; ++t) taskDelay(1); if (!ncm_out_done) return -3; }
    ncm_out_inflight = 0;
    int r = ncm_irp(nc.pout, ncm_irp_out, 0xe1, ncm_tx, total, &ncm_out_done, 2000);
    if (r) return r;
    ncm_out_inflight = 1;
    for (int t = 0; t < 1100 && !ncm_out_done; ++t) taskDelay(1);
    if (!ncm_out_done) return -2;
    /* A completion callback can also report a short transfer. */
    return *(volatile unsigned *)(ncm_irp_out + 0x54) == total ? 0 : -4;
}
static unsigned tx_n, tx_fail;
static int ncm_send_frame(const unsigned char *fr, unsigned n)
{
    static unsigned logged;
    unsigned start = now_ms();
    /* Both layouts until the picture runs: which one the phone reads depends on its version. Once streaming, a second blocking
     * transfer for every acknowledgement and gesture would cost too much. */
    int r = ncm_send_one(fr, n, 1);
    if (r == 0 && !(video_fast && video_on && ap.ev_up)) r = ncm_send_one(fr, n, 0);
    unsigned ms = now_ms() - start;
    ++tx_n; if (r) ++tx_fail;
    if ((r || ms >= 100) && logged < 40) { ++logged; NOTE("ncm tx #%u: %u bytes took %u ms, rc %d", tx_n, n, ms, r); }
    return r;
}

static int ncm_send_rs(void)
{
    static const unsigned char dst[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 };
    unsigned char src[16] = { 0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    unsigned char f[96]; memset(f, 0, sizeof f);
    f[0] = 0x33; f[1] = 0x33; f[2] = 0; f[3] = 0; f[4] = 0; f[5] = 2;            /* 33:33:00:00:00:02 */
    for (int i = 0; i < 6; ++i) f[6 + i] = nc.mac_us[i];
    f[12] = 0x86; f[13] = 0xdd;
    src[8] = nc.mac_us[0] ^ 2; src[9] = nc.mac_us[1]; src[10] = nc.mac_us[2]; src[11] = 0xff; src[12] = 0xfe; src[13] = nc.mac_us[3]; src[14] = nc.mac_us[4]; src[15] = nc.mac_us[5];
    unsigned char *ip = f + 14, *ic = ip + 40; unsigned icn = 16;               /* RS 8 bytes + source link-layer option 8 */
    ip[0] = 0x60; ip[4] = 0; ip[5] = (unsigned char)icn; ip[6] = 58; ip[7] = 255;
    mcpy(ip + 8, src, 16); mcpy(ip + 24, dst, 16);
    ic[0] = 133; ic[8] = 1; ic[9] = 1; for (int i = 0; i < 6; ++i) ic[10 + i] = nc.mac_us[i];
    unsigned short ck = icmp6_sum(src, dst, ic, icn); ic[2] = (unsigned char)(ck >> 8); ic[3] = (unsigned char)ck;
    int r = ncm_send_frame(f, 14 + 40 + icn);
    NOTE("ncm: sent a Router Solicitation, rc=%d", r);
    return r;
}


static void ncm_frame_in(const unsigned char *f, unsigned n)
{
    phone_act = tickGet();
    ++ncm_frames; ncm_bytes += n;
    cpnet_input(f, n);
}

/* One NTB from the phone: walk the datagram pointer table. */
/* Fallback when the NTB header is not understood: find Ethernet/IPv6 frames by their shape (dst MAC, the phone's MAC, ethertype 86dd). */
static int ncm_scan_frames(const unsigned char *b, unsigned n)
{
    int found = 0;
    for (unsigned i = 12; i + 2 + 40 <= n; ) {
        if (b[i] == 0x86 && b[i + 1] == 0xdd && (b[i + 2] >> 4) == 6) {
            unsigned plen = (unsigned)b[i + 6] << 8 | b[i + 7], len = 14 + 40 + plen; const unsigned char *f = b + i - 12;
            if (i - 12 + len > n) { ++i; continue; }
            ncm_frame_in(f, len); ++found; i += len; continue;
        }
        ++i;
    }
    return found;
}

static void ncm_parse_ntb(const unsigned char *b, unsigned n)
{
    if (n >= 62 && b[0] == 'n' && b[1] == 'c' && b[2] == 'm' && b[3] == 'x') {       /* the phone's own block: "ncmx" header, "ncxr" table */
        ++ncm_ntbs; unsigned before = ncm_frames, ndp = le32(b + 12);
        if (ndp + 16 <= n && b[ndp] == 'n' && b[ndp + 1] == 'c' && b[ndp + 2] == 'x' && b[ndp + 3] == 'r') {
            unsigned idx = ndp + le32(b + ndp + 8), len = le32(b + ndp + 12);
            if (len >= 14 && idx + len <= n) ncm_frame_in(b + idx, len);
        }
        if (ncm_frames == before) ncm_scan_frames(b, n);
        return;
    }
    if (n >= 16 && b[0] == 'n' && b[1] == 'c' && b[2] == 'm') {                      /* NTB32, signature "ncm?" */
        ++ncm_ntbs;        /* we always answer in NTB16 */
        unsigned before = ncm_frames; unsigned ndp = le32(b + 12), guard = 0;
        while (ndp && ndp + 16 <= n && guard++ < 4) {
            unsigned dl = le16(b + ndp + 4);
            for (unsigned e = ndp + 16; e + 8 <= ndp + dl && e + 8 <= n; e += 8) {
                unsigned idx = le32(b + e), len = le32(b + e + 4);
                if (!idx || !len) break;
                if (idx + len > n) { ++ncm_bad; break; }
                ncm_frame_in(b + idx, len);
            }
            ndp = le32(b + ndp + 8);
        }
        if (ncm_frames == before) ncm_scan_frames(b, n);
        return;
    }
    if (n < 12 || le32(b) != 0x484D434E) {
        ++ncm_bad;
        if (ncm_bad < 7) NOTE("ncm rx: %u bytes, not an NTB", n);
        return;
    }
    ++ncm_ntbs;
    unsigned ndp = le16(b + 10), guard = 0;
    while (ndp && ndp + 16 <= n && guard++ < 4) {
        if (le32(b + ndp) != 0x304D434E) { ++ncm_bad; return; }
        unsigned dl = le16(b + ndp + 4);
        for (unsigned e = ndp + 8; e + 4 <= ndp + dl && e + 4 <= n; e += 4) {
            unsigned idx = le16(b + e), len = le16(b + e + 2);
            if (!idx || !len) break;
            if (idx + len > n) { ++ncm_bad; break; }
            ncm_frame_in(b + idx, len);
        }
        ndp = le16(b + ndp + 6);
    }
}


/* Bonjour: announce our AirPlay service on the link and log what the phone says there */
extern int cpnet_mdns_start(void);
extern int cpnet_mdns_send(const unsigned char *b, unsigned n);
static unsigned mdns_sent, mdns_seen;
static unsigned dn_put(unsigned char *o, unsigned k, const char *name)
{
    while (*name) { unsigned l = 0; while (name[l] && name[l] != '.') ++l; o[k++] = (unsigned char)l; for (unsigned i = 0; i < l; ++i) o[k++] = (unsigned char)name[i]; name += l; if (*name == '.') ++name; }
    o[k++] = 0; return k;
}
static unsigned mdns_rr(unsigned char *o, unsigned k, const char *name, unsigned type, unsigned cls, unsigned ttl)
{
    k = dn_put(o, k, name); o[k++] = (unsigned char)(type >> 8); o[k++] = (unsigned char)type; o[k++] = (unsigned char)(cls >> 8); o[k++] = (unsigned char)cls;
    o[k++] = (unsigned char)(ttl >> 24); o[k++] = (unsigned char)(ttl >> 16); o[k++] = (unsigned char)(ttl >> 8); o[k++] = (unsigned char)ttl; return k;
}
static unsigned mdns_txt(unsigned char *o, unsigned k, const char *a, const char *b)
{
    unsigned la = 0, lb = 0; while (a[la]) ++la; while (b[lb]) ++lb; o[k++] = (unsigned char)(la + lb);
    for (unsigned i = 0; i < la; ++i) o[k++] = (unsigned char)a[i]; for (unsigned i = 0; i < lb; ++i) o[k++] = (unsigned char)b[i]; return k;
}
static void mdns_announce(void)
{
    static unsigned char o[700]; unsigned k = 12, rl; char pkh[65];
    for (int i = 0; i < 32; ++i) { pkh[2 * i] = "0123456789abcdef"[ap.acc_pk[i] >> 4]; pkh[2 * i + 1] = "0123456789abcdef"[ap.acc_pk[i] & 15]; } pkh[64] = 0;
    memset(o, 0, 12); o[2] = 0x84; o[7] = 4;
    k = mdns_rr(o, k, "_airplay._tcp.local", 12, 1, 4500); rl = k; k += 2; { unsigned s = k; k = dn_put(o, k, "AllPlay._airplay._tcp.local"); o[rl] = (unsigned char)((k - s) >> 8); o[rl + 1] = (unsigned char)(k - s); }
    k = mdns_rr(o, k, "AllPlay._airplay._tcp.local", 33, 0x8001, 120); rl = k; k += 2; { unsigned s = k; o[k++] = 0; o[k++] = 0; o[k++] = 0; o[k++] = 0; o[k++] = 0x1b; o[k++] = 0x58; k = dn_put(o, k, "AllPlay.local"); o[rl] = (unsigned char)((k - s) >> 8); o[rl + 1] = (unsigned char)(k - s); }
    k = mdns_rr(o, k, "AllPlay._airplay._tcp.local", 16, 0x8001, 4500); rl = k; k += 2;
    { unsigned s = k; k = mdns_txt(o, k, "deviceid=", "02:00:50:45:55:01"); k = mdns_txt(o, k, "features=", "0x5653AEE2,0x61"); k = mdns_txt(o, k, "flags=", "0x4"); k = mdns_txt(o, k, "model=", "AllPlay1,1");
      k = mdns_txt(o, k, "srcvers=", "950.7.1"); k = mdns_txt(o, k, "protovers=", "1.1"); k = mdns_txt(o, k, "pi=", ap.acc_pi); k = mdns_txt(o, k, "pk=", pkh);
      o[rl] = (unsigned char)((k - s) >> 8); o[rl + 1] = (unsigned char)(k - s); }
    k = mdns_rr(o, k, "AllPlay.local", 28, 0x8001, 120); o[k++] = 0; o[k++] = 16; o[k++] = 0xfe; o[k++] = 0x80; for (int i = 0; i < 6; ++i) o[k++] = 0; o[k++] = 0; o[k++] = 0; o[k++] = 0x50; o[k++] = 0xff; o[k++] = 0xfe; o[k++] = 0x45; o[k++] = 0x55; o[k++] = 0x01;
    int r = cpnet_mdns_send(o, k); ++mdns_sent; if (mdns_sent <= 3) NOTE("mdns: announced AllPlay._airplay._tcp on 7000 (%u bytes), rc=%d", k, r);
}
/* DNS name at d[p] (follows compression pointers) as dotted text; returns the position after the name field in the packet */
static unsigned dn_text(const unsigned char *d, unsigned n, unsigned p, char *out, unsigned cap)
{
    unsigned end = 0, k = 0, jumps = 0; out[0] = 0;
    while (p < n) {
        unsigned l = d[p];
        if (l == 0) { if (!end) end = p + 1; break; }
        if ((l & 0xc0) == 0xc0) { if (p + 1 >= n) break; if (!end) end = p + 2; p = (l & 0x3f) << 8 | d[p + 1]; if (++jumps > 8) break; continue; }
        if (p + 1 + l > n) break;
        for (unsigned i = 0; i < l && k + 2 < cap; ++i) out[k++] = (char)d[p + 1 + i];
        if (k + 2 < cap) out[k++] = '.'; p += 1 + l;
    }
    out[k] = 0; return end ? end : n;
}
static unsigned char poke_addr[16]; static unsigned poke_port, poke_tries, poke_last; static volatile int poke_done;
extern int cpnet_poke(const unsigned char *a16, unsigned port, const char *req, unsigned n);
void cp_poke_event(int ev, const unsigned char *d, unsigned n)
{
    if (ev == 1) NOTE("poke: connected to the phone's control port, request sent");
    else if (ev == 2) { char t[64]; unsigned k = 0; for (unsigned i = 0; i < n && k < 60 && d[i] != '\r' && d[i] != '\n'; ++i) t[k++] = (d[i] >= 32 && d[i] < 127) ? (char)d[i] : '.'; t[k] = 0; NOTE("poke: reply: %s", t); poke_done = 1; }
    else if (ev == 3) NOTE("poke: the phone closed the connection");
    else NOTE("poke: connection failed (lwIP error %u)", n);
}
static void poke_now(void)
{
    char req[300]; unsigned k = 0; char host[48];
    { unsigned g[8]; for (int i = 0; i < 8; ++i) g[i] = (unsigned)poke_addr[2 * i] << 8 | poke_addr[2 * i + 1];
      sprintf(host, "[%x:%x:%x:%x:%x:%x:%x:%x]:%u", g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], poke_port); }
    k = (unsigned)sprintf(req, "GET /ctrl-int/1/connect HTTP/1.1\r\nHost: %s\r\nUser-Agent: AirPlay/950.7.1\r\nAirPlay-Receiver-Device-ID: 020050455501\r\nConnection: close\r\n\r\n", host);
    int r = cpnet_poke(poke_addr, poke_port, req, k); ++poke_tries;
    NOTE("poke: try %u to port %u, rc=%d", poke_tries, poke_port, r);
}
void cp_mdns_rx(const unsigned char *d, unsigned n, const unsigned char *src)
{
    if (n < 12) return; unsigned fl = (unsigned)d[2] << 8 | d[3], qd = (unsigned)d[4] << 8 | d[5], an = (unsigned)d[6] << 8 | d[7], ns = (unsigned)d[8] << 8 | d[9], ar = (unsigned)d[10] << 8 | d[11];
    int want = 0; for (unsigned i = 12; i + 7 < n; ++i) if (!ap_cmp(d + i, "airplay", 7) || !ap_cmp(d + i, "AllPlay", 7)) want = 1;
    int log = mdns_seen < 4; if (log) ++mdns_seen;
    char nm[80]; unsigned p = 12;
    if (log) NOTE("mdns: %s, %u questions, %u records", (fl & 0x8000) ? "response" : "query", qd, an + ns + ar);
    for (unsigned i = 0; i < qd && p < n; ++i) { p = dn_text(d, n, p, nm, sizeof nm); p += 4; }
    for (unsigned i = 0; i < an + ns + ar && p + 10 <= n; ++i) {
        p = dn_text(d, n, p, nm, sizeof nm); if (p + 10 > n) break;
        unsigned t = (unsigned)d[p] << 8 | d[p + 1], rl = (unsigned)d[p + 8] << 8 | d[p + 9]; const unsigned char *rd = d + p + 10; p += 10 + rl; if (p > n) break;
        if (t == 33 && rl >= 6 && !poke_port) { int has = 0; for (unsigned j = 0; nm[j]; ++j) if (!ap_cmp(nm + j, "carplay-ctrl", 12)) has = 1;
            if (has) { poke_port = (unsigned)rd[4] << 8 | rd[5]; mcpy(poke_addr, src, 16); NOTE("mdns: the phone advertises _carplay-ctrl on port %u, will poke it", poke_port); } }
    }
    if (!(fl & 0x8000) && want) mdns_announce();
}

static int ncm_raw(unsigned rt, unsigned req, unsigned value, unsigned index, unsigned char *buf, unsigned len, unsigned *got)
{
    unsigned short k = 0; int r = usbdVendorSpecific(usb_client, nc.node, (int)rt, (int)req, (int)value, (int)index, (int)len, buf, &k); if (got) *got = k; return r;
}
static void nt_poll(void)
{
    if (!nc_pint) return;
    if (nt_pend && nt_done) {
        nt_pend = 0;
    }
    if (!nt_pend) { int r = ncm_irp(nc_pint, irp_nt, 0x69, nt_buf, 16, &nt_done, 60000); if (!r) nt_pend = 1; }
}
static int eth_confirmed; static unsigned eth_cp_last, eth_cp_n; static int eth_cp_val = -1;
static void eth_poll(void)
{
    if (!eth_pin) return;
    if (eth_confirmed && now_ms() - eth_cp_last >= 1000) {     /* ipheth_carrier_check_work: IN vendor 0x45, index = interface, every second; carrier when buf[0]==4 (or buf[1]==4 with 2+ bytes) */
        eth_cp_last = now_ms(); unsigned char b[0x40]; unsigned got = 0; memset(b, 0, sizeof b);
        int r = ncm_raw(0xC0, 0x45, 0, eth_if, b, 0x40, &got);
        int v = r ? -1 : ((got == 1 && b[0] == 4) || (got >= 2 && b[1] == 4)) ? 1 : 0;
        if (v != eth_cp_val || ++eth_cp_n == 1) { eth_cp_val = v; NOTE("ipheth: carrier check rc=%d len %u bytes %02x %02x -> carrier %d", r, got, b[0], b[1], v); }
    }
    if (eth_pend && eth_done) {
        eth_pend = 0; unsigned act = *(volatile unsigned *)(irp_eth + 0x54); if (act > 64) act = 64;
        if (act) eth_confirmed = 1;                              /* ipheth: the first non-empty receive confirms the pairing, carrier polling starts */
    }
    if (!eth_pend) { int r = ncm_irp(eth_pin, irp_eth, 0x69, eth_buf, 2048, &eth_done, 60000); if (!r) eth_pend = 1; }
}
/* What the kernel does the moment the CarPlay configuration is set, in its order (ipheth.c on the Apple Ethernet interface, then cdc_ncm bind on the NCM function). */
static void ipheth_open(void)
{
    if (eth_if == 0xff) { NOTE("ipheth: no Apple Ethernet interface (ff/fd/01) in this configuration"); return; }
    unsigned char b[0x40]; unsigned got = 0; memset(b, 0, sizeof b);
    int r = ncm_raw(0xC0, 0x00, 0, eth_if, b, 0x40, &got);
    NOTE("ipheth: GET_MACADDR (if%u) rc=%d len %u", eth_if, r, got);
    int e = ncm_raw(0x41, 0x04, 0, eth_if, b, 0, 0);
    NOTE("ipheth: ENABLE_NCM rc=%d", e);
    int a = usbdInterfaceSet(usb_client, nc.node, eth_if, 1);
    NOTE("ipheth: interface %u alternate 1 rc=%d", eth_if, a);
    if (eth_in_ep) { int p = usbdPipeCreate(usb_client, nc.node, eth_in_ep, nc.cfg, eth_if, 4, 1, eth_in_mps, 0, 0, &eth_pin); NOTE("ipheth: bulk in 0x%02x rc=%d", eth_in_ep, p); if (p) eth_pin = 0; }
}
static int ncm_prepare(unsigned inst)
{
    int pr = ncm_parse(ncm_cfg, ncm_cfg_len, inst);
    if (pr) { NOTE("ncm: no NCM function number %u in the configuration (%d)", inst, pr); return 1; }
    NOTE("ncm: control if%u data if%u in 0x%02x(%u) out 0x%02x(%u) mac string %u segment %u caps 0x%02x", nc.ctl_if, nc.data_if, nc.in_ep, nc.in_mps, nc.out_ep, nc.out_mps, nc.mac_idx, nc.seg, nc_caps);
    if (inst == 0) ipheth_open();
    static const unsigned char us[6] = { 0x02, 0x00, 0x50, 0x45, 0x55, 0x01 };    /* locally administered */
    for (int i = 0; i < 6; ++i) nc.mac_us[i] = us[i];
    /* cdc_ncm_bind_common: data alt 1 (result ignored), data alt 0, then cdc_ncm_init with the data interface in alt 0 */
    { int a1 = usbdInterfaceSet(usb_client, nc.node, nc.data_if, 1); int a0 = usbdInterfaceSet(usb_client, nc.node, nc.data_if, 0); NOTE("ncm: data interface %u alt 1 rc=%d, alt 0 rc=%d", nc.data_if, a1, a0); }
    unsigned char par[32]; memset(par, 0, sizeof par);
    int g = ncm_ctl(1, 0x80, 0, par, 28);
    if (g == 0) {
        nc.ntb_in = le32(par + 4); nc.ntb_out = le32(par + 16); nc.out_div = le16(par + 20); nc.out_rem = le16(par + 22); nc.out_align = le16(par + 24);
        NOTE("ncm: NTB parameters formats 0x%x in max %u out max %u out div %u rem %u align %u max datagrams %u", le16(par + 2), nc.ntb_in, nc.ntb_out, nc.out_div, nc.out_rem, nc.out_align, le16(par + 26));
    } else NOTE("ncm: GET_NTB_PARAMETERS failed rc=%d", g);
    if (g == 0 && (par[3] & 0) == 0 && (nc_caps & 0x10)) { int s = ncm_ctl(0, 0x8a, 0, par, 0); NOTE("ncm: SET_CRC_MODE(not appended) rc=%d", s); }
    if (g == 0 && (le16(par + 2) & 2)) { unsigned char z[2] = { 0, 0 }; int s = ncm_ctl(0, 0x84, 0, z, 0); NOTE("ncm: SET_NTB_FORMAT(NTB16) rc=%d", s); }
    taskDelay(hz / 50 ? hz / 50 : 1);                         /* the kernel sleeps 10-20 ms here */
    int ir = usbdInterfaceSet(usb_client, nc.node, nc.data_if, 1);
    NOTE("ncm: data interface %u alternate 1 rc=%d", nc.data_if, ir);
    if (ir) { return 1; }
    int mr = ncm_read_mac();
    if (mr) NOTE("ncm: MAC string unreadable (%d)", mr);
    if (g == 0) {                                              /* cdc_ncm_setup */
        unsigned want = nc.ntb_in < 16384 ? nc.ntb_in : 16384;
        if (want != nc.ntb_in) { unsigned char v[4]; put_le32(v, want); int s = ncm_ctl(0, 0x86, 0, v, 4); NOTE("ncm: SET_NTB_INPUT_SIZE %u rc=%d", want, s); }
        if (nc_caps & 0x08) {
            unsigned char d[2] = { 0, 0 }; int s = ncm_ctl(1, 0x87, 0, d, 2); unsigned cur = le16(d);
            NOTE("ncm: GET_MAX_DATAGRAM_SIZE rc=%d value %u", s, cur);
            if (!s && cur != 1514) { put_le16(d, 1514); int t = ncm_ctl(0, 0x88, 0, d, 2); NOTE("ncm: SET_MAX_DATAGRAM_SIZE 1514 rc=%d", t); }
        }
    }
    int r1 = usbdPipeCreate(usb_client, nc.node, nc.in_ep, nc.cfg, nc.data_if, 4, 1, nc.in_mps, 0, 0, &nc.pin);
    int r2 = usbdPipeCreate(usb_client, nc.node, nc.out_ep, nc.cfg, nc.data_if, 4, 2, nc.out_mps, 0, 0, &nc.pout);
    NOTE("ncm: bulk pipes in rc=%d out rc=%d", r1, r2);
    if (r1 || r2) { return 1; }
    if (nc_int_ep) {                                           /* usbnet: the status URB runs from here on */
        int pr2 = usbdPipeCreate(usb_client, nc.node, nc_int_ep, nc.cfg, nc.ctl_if, 3, 1, nc_int_mps, 0, nc_int_iv, &nc_pint);
        NOTE("ncm: notification pipe ep 0x%02x mps %u interval %u rc=%d", nc_int_ep, nc_int_mps, nc_int_iv, pr2);
        if (pr2) nc_pint = 0; else { nt_pend = 0; nt_poll(); }
    }
    ncm_prepared = (int)inst;
    return 0;
}
static int ncm_try(unsigned inst)
{
    if (ncm_prepared != (int)inst) { int pr = ncm_prepare(inst); if (pr) return pr; }
    ncm_prepared = -1;
    { int tr = ncm_send_rs(); NOTE("ncm: test frame on function %u rc=%d", inst, tr);
      if (tr && inst == 0) { if (nc_pint) { usbdPipeDestroy(usb_client, nc_pint); nc_pint = 0; nt_pend = 0; } usbdPipeDestroy(usb_client, nc.pin); usbdPipeDestroy(usb_client, nc.pout); usbdInterfaceSet(usb_client, nc.node, nc.data_if, 0); return 2; } }
    ncm_link_up = 1;
    { static const unsigned short ports[3] = { 7000, 7001, 7002 }; int sr = cpnet_start(nc.mac_us, ports, 3); NOTE("ncm: lwIP up, tcp 7000/7001/7002 and udp 7010-7013, rc=%d", sr); }
    { int mr = cpnet_mdns_start(); NOTE("mdns: listening on ff02::fb:5353, rc=%d", mr); mdns_announce(); }
    unsigned zero = 0, rxhead = 0, turn = now_ms();
    int rx_rc = ncm_rx_post(rxhead), urgent = 0;
    if (!rx_rc) NOTE("ncm: one bulk read in flight, alternating buffers");
    while (!rx_rc && !quit && !mux_dead) {
        unsigned next_tick = now_ms();
        unsigned posted = now_ms();
        while (!ncm_rx[rxhead].done && !quit && !mux_dead) {
            if (touch_r != touch_w || siri_r != siri_w) touch_drain();
            if (mic_epoch) mic_pump();
            if (ap_video_held_now()) { ap_video_pump(); cpnet_video_flush(); }
            unsigned now = now_ms();
            if (now - turn > stat_net_gap) stat_net_gap = now - turn;
            turn = now;
            if ((int)(now - next_tick) >= 0) { cpnet_tick(); next_tick = now + 20; }
            if (!ncm_rx[rxhead].done && !quit && !mux_dead) taskDelay(1);
        }
        if (quit || mux_dead) break;
        unsigned act = *(volatile unsigned *)(ncm_rx[rxhead].irp + 0x54);
        if (act > NCM_RX_BYTES) act = NCM_RX_BYTES;
        /* A quiet phone lets each read time out after 200 ms, which is normal however long it lasts.
         * Empty reads that come back at once mean the pipe is dead. */
        if (act || now_ms() - posted >= 100) zero = 0;
        else if (++zero > 900) { NOTE("ncm: the pipe only returns empty reads, stopping"); break; }
        unsigned next = rxhead ^ 1u;
        /* The just-completed buffer stays owned by the parser while the other can receive. */
        rx_rc = ncm_rx_post(next);
        if (touch_r != touch_w || siri_r != siri_w) touch_drain();
        if (act) ncm_parse_ntb(ncm_rx[rxhead].data, act);
        /* The original application draws its parking display ahead of priority 110, for a whole second. The network stood still
         * and that second of sound was lost. Only now: the arithmetic of pairing is over, it would hold up everything else. */
        if (!urgent && ap.a_pkts) { urgent = 1; int pr = taskPrioritySet(0, 94); NOTE("ncm: sound is flowing, network priority 94, rc=%d", pr); }
        if (rx_rc || quit || mux_dead) break;
        rxhead = next;
        touch_drain(); if (mic_epoch) mic_pump(); nt_poll(); eth_poll();
        { static unsigned lm; if (mdns_sent < 12 && now_ms() - lm >= 2500) { lm = now_ms(); mdns_announce(); } }
        if (poke_port && !poke_done && poke_tries < 7 && now_ms() - poke_last >= 1500) { poke_last = now_ms(); poke_now(); }
        ap_video_pump(); cpnet_video_flush();
        { int te = cpnet_tick(); if (te) { NOTE("ncm: lwIP error %d", te); } }
    }
    if (rx_rc) NOTE("ncm: bulk read request rc=%d, stopping", rx_rc);
    NOTE("ncm: finished, %u NTBs, %u frames, %u bytes, %u bad", ncm_ntbs, ncm_frames, ncm_bytes, ncm_bad);
    mic_stop();
    ap_call = 0; ap_audio_boundary(0);
    ncm_link_up = 0; vid_disconnect();   /* or the last picture would stay on the screen */
    /* A phone may reject the smaller screen. Retry native on replug
     * within this boot if we never managed to present a picture. */
    if (video_fast && !vid_shown_n && native_info_n && ap.info == info_bin) {
        ap.info = native_info;
        ap.info_n = native_info_n;
        NOTE("video: no picture, next connection will request native resolution");
    }
    return 0;
}

static int ncm_task(void)
{
    ncm_running = 1;
    /* The kernel brings the NCM function up as soon as the configuration is set, long before iAP2. Do the same, then idle-poll the status
     * endpoint and the Apple Ethernet interface (as usbnet and ipheth do). Only frames and 0x4301 wait for ncm_go. */
    taskDelay(hz / 2);
    int er = ncm_prepare(0);
    if (er) NOTE("ncm: early bring-up of function 0 failed (%d)", er);
    while (!ncm_go && !quit && !ncm_stop) {
        nt_poll(); eth_poll();
        taskDelay(hz / 20);
    }
    if (quit || ncm_stop) { NOTE("ncm: task ended (%s)", quit ? "quit" : "the phone attached again"); ncm_running = 0; return 0; }
    NOTE("ncm: starting the network link now");
    int r = ncm_try(0);
    if (r == 2) {
        /* The phone keeps function 0's data path NAKed until it has our 0x4301 (reference notes). Send 0x4301 first, then retry function 0. */
        ncm_early_start = 1; NOTE("ncm: function 0 refused frames, sending 0x4301 first and retrying it");
        for (int t = 0; t < 100 && !ncm_start_sent && !quit; ++t) taskDelay(hz / 10);
        taskDelay(hz);
        r = ncm_try(0);
        if (r == 2) r = ncm_try(1);
    }
    ncm_running = 0;
    return 0;
}

static void ncm_start(void *node, unsigned cfg_value, const unsigned char *cd, unsigned len)
{
    if (ncm_running) { ncm_stop = 1; for (int t = 0; t < 60 && ncm_running; ++t) taskDelay(hz / 20); if (ncm_running) return; }
    ncm_stop = 0;
    if (len > sizeof ncm_cfg) len = sizeof ncm_cfg;
    mcpy(ncm_cfg, cd, len); ncm_cfg_len = len;
    memset(&nc, 0, sizeof nc); nc.node = node; nc.cfg = cfg_value;
    ncm_frames = ncm_ntbs = ncm_bytes = ncm_bad = 0;
    taskSpawn("tCarNcm", 110, 0, 196608, (FUNCPTR)ncm_task, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}
