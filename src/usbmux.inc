/* USBMUX: Apple's multiplexing protocol on the bulk pipes of interface FF/FE/02, and the small TCP inside it (docs/usb-and-iap2.md). */
/* ---- bulk transfers through the stock usbd layer. IRP layout taken from a stock driver that does the same (0x58 bytes). */
static unsigned char irp_in[0x60] __attribute__((aligned(8)));
static unsigned char irp_out[0x60] __attribute__((aligned(8)));
static unsigned char rx_buf[512] __attribute__((aligned(8)));
static unsigned char tx_buf[2048] __attribute__((aligned(8)));
static volatile int irp_done_in, irp_done_out;
static void irp_cb(void *irp) { if (irp == (void *)irp_in) irp_done_in = 1; else irp_done_out = 1; }
#define W32(p, off, v) (*(volatile unsigned *)((p) + (off)) = (unsigned)(unsigned long)(v))
#define W16(p, off, v) (*(volatile unsigned short *)((p) + (off)) = (unsigned short)(v))
static int irp_start(void *pipe, unsigned char *irp, unsigned pid, unsigned char *buf, unsigned len, volatile int *done)
{
    memset(irp, 0, 0x60);
    W32(irp, 0x20, irp); W16(irp, 0x24, 0x58); W32(irp, 0x30, irp_cb); W32(irp, 0x38, 3000);
    W32(irp, 0x40, len); W16(irp, 0x44, 1); W16(irp, 0x48, pid); W32(irp, 0x4c, buf); W32(irp, 0x50, len);
    *done = 0;
    return usbdTransfer(usb_client, pipe, irp);
}

static unsigned mux_seq, mux_ack;
static int mux_dead;      /* the bulk pipes stopped working (phone unplugged): every read says so at once instead of spinning */
static void be32(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
static void be16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static unsigned r32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static unsigned r16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }

static void *g_pin, *g_pout;

/* One USBMUX frame out on the bulk-out pipe. Header (big endian): proto, total length, word8, seq, ack. */
static int mux_send(unsigned proto, unsigned word8, const unsigned char *pl, unsigned n, int consume_seq)
{
    unsigned total = 16 + n;
    if (total > sizeof(tx_buf)) return -3;
    be32(tx_buf, proto); be32(tx_buf + 4, total); be32(tx_buf + 8, word8); be16(tx_buf + 12, mux_seq); be16(tx_buf + 14, mux_ack);
    for (unsigned i = 0; i < n; ++i) tx_buf[16 + i] = pl[i];
    if (consume_seq) ++mux_seq;
    int r = irp_start(g_pout, irp_out, 0xe1, tx_buf, total, &irp_done_out);
    if (r) return r;
    for (int t = 0; t < 200 && !irp_done_out; ++t) taskDelay(1);
    return irp_done_out ? 0 : -2;
}

/* Incoming bulk data is a byte stream: frames can span several 512-byte reads. */
static unsigned char sbuf[4096];
static unsigned slen, sdrop;
static int rx_pending;
static unsigned fr_proto, fr_plen;
static const unsigned char *fr_pl;

/* 1 = a frame is ready (fr_*), 0 = nothing within ms, -1 = broken stream. The frame stays valid until the next call. */
static int mux_next(unsigned ms)
{
    static unsigned zero_reads, posted;
    if (mux_dead) { taskDelay(2); return -1; }
    if (sdrop) { for (unsigned i = 0; i + sdrop < slen; ++i) sbuf[i] = sbuf[i + sdrop]; slen -= sdrop; sdrop = 0; }
    unsigned deadline = tickGet() + (ms * (unsigned)hz / 1000);
    for (;;) {
        if (slen >= 16) {
            unsigned total = r32(sbuf + 4);
            if (total < 16 || total > 4000) {
                NOTE("usb mux bad frame length %u", total);
                slen = 0; return -1;
            }
            if (slen >= total) {
                fr_proto = r32(sbuf); fr_pl = sbuf + 16; fr_plen = total - 16; sdrop = total; mux_ack = r16(sbuf + 12);
                return 1;
            }
        }
        if (!rx_pending) {
            if (slen + 512 > sizeof(sbuf)) { NOTE("usb mux stream buffer full"); slen = 0; return -1; }
            int r = irp_start(g_pin, irp_in, 0x69, rx_buf, 512, &irp_done_in);
            if (r) { NOTE("usb mux read request rc=%d: the stream is gone", r); mux_dead = 1; return -1; }
            rx_pending = 1;
            posted = now_ms();
        }
        if (irp_done_in) {
            rx_pending = 0;
            unsigned act = *(volatile unsigned *)(irp_in + 0x54);
            if (act > 512) act = 512;
            /* A read that comes back empty after a while only timed out: the phone had nothing to say. A broken pipe
             * completes at once, again and again. Only those count. */
            if (act || now_ms() - posted >= 100) zero_reads = 0;
            else if (++zero_reads > 50) { NOTE("usb mux: 50 instant empty reads in a row, the stream is gone"); mux_dead = 1; zero_reads = 0; return -1; }
            if (!act) taskDelay(1);
            for (unsigned i = 0; i < act; ++i) sbuf[slen + i] = rx_buf[i];
            slen += act;
            continue;
        }
        if ((int)(tickGet() - deadline) >= 0) return 0;
        taskDelay(1);
    }
}

/* Mini TCP over USBMUX (as AllPlay's usbmux.cpp does it): 20-byte header, checksum 0, window 512, no retransmission. */
static unsigned tcp_lp = 1, lp_next = 1;
static unsigned tcp_seq, tcp_ack, tcp_dst;
static int tcp_up, tcp_rst, tcp_eof;
static unsigned char seg_buf[1500], app[4096];
static unsigned alen;

static int tcp_send(unsigned flags, const unsigned char *d, unsigned n)
{
    for (unsigned i = 0; i < 20; ++i) seg_buf[i] = 0;
    be16(seg_buf, tcp_lp); be16(seg_buf + 2, tcp_dst); be32(seg_buf + 4, tcp_seq); be32(seg_buf + 8, tcp_ack);
    seg_buf[12] = 0x50; seg_buf[13] = (unsigned char)flags; be16(seg_buf + 14, 512);
    for (unsigned i = 0; i < n; ++i) seg_buf[20 + i] = d[i];
    int r = mux_send(6, 0xfeedface, seg_buf, 20 + n, 1);
    if (!r) tcp_seq += n;
    return r;
}

static void tcp_dispatch(void)
{
    const unsigned char *t = fr_pl;
    if (fr_plen < 20) return;
    unsigned hl = (unsigned)(t[12] >> 4) * 4;
    if (hl < 20 || hl > fr_plen || r16(t + 2) != tcp_lp) return;
    unsigned fl = t[13], seq = r32(t + 4), n = fr_plen - hl;
    if (fl & 4) { tcp_rst = 1; return; }
    if ((fl & 0x12) == 0x12) { tcp_seq = 1; tcp_ack = seq + 1; tcp_up = 1; tcp_send(0x10, 0, 0); return; }
    if (n) {
        if (alen + n > sizeof(app)) { NOTE("usb tcp: application buffer full"); n = sizeof(app) - alen; }
        for (unsigned i = 0; i < n; ++i) app[alen + i] = t[hl + i];
        alen += n; tcp_ack += n; tcp_send(0x10, 0, 0);
    }
    if (fl & 1) { tcp_ack += 1; tcp_eof = 1; tcp_send(0x10, 0, 0); }
}

static int tcp_pump(unsigned ms)
{
    int r = mux_next(ms);
    if (r <= 0) return r;
    if (fr_proto == 6) tcp_dispatch();
    else if (fr_proto == 1) {
        char tb[100]; unsigned k = 0;
        for (unsigned i = 1; i < fr_plen && k < 90; ++i) tb[k++] = (fr_pl[i] >= 32 && fr_pl[i] < 127) ? (char)fr_pl[i] : '.';
        tb[k] = 0; NOTE("usb mux control message from the phone: %s", tb);
    }
    return 1;
}

static int tcp_connect(unsigned port)
{
    tcp_dst = port; tcp_lp = lp_next++; tcp_up = tcp_rst = tcp_eof = 0; tcp_seq = tcp_ack = 0; alen = 0;
    if (tcp_send(0x02, 0, 0)) return 0;
    tcp_seq = 1;
    for (int i = 0; i < 12 && !tcp_up && !tcp_rst; ++i) tcp_pump(500);
    return tcp_up && !tcp_rst;
}
