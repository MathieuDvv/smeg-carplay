/* The CarPlay service of the phone: silent, refusing, unplugged or healthy (both failures were seen in a car). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "now_ms.h"
#define ROOT "/bd0"
#define NOTE(...) ((void)0)
typedef int (*FUNCPTR)();
static int taskDelay(int t) { tick += t; return 0; }
static int quit, mux_dead, tcp_rst, tcp_eof, pair_flag = 1, pair_loaded = 1, lk_label, lk_tls;
static unsigned long phone_act;
static void *tls_ssl, *usb_client, *g_pin, *g_pout;
static unsigned pem_rootc_n = 1, pem_rootk_n = 1, pem_hostc_n = 1, pem_devc_n = 1, alen, mux_seq, mux_ack, slen, sdrop, fr_proto, fr_plen;
static int rx_pending;
static const unsigned char *fr_pl;
static unsigned char app[4096], sbuf[64], rep[64], pbuf[64];
static const char pair_buid[] = "123456789012345678901234567890123456", pair_hostid[] = "123456789012345678901234567890123456";

/* The simulated phone: what it does on each connection to the CarPlay service. */
enum { SILENT, REFUSE, UNPLUG, HEALTHY };
static const int *plan;
static int plan_n, connections, answered, mode;
static unsigned up_since, connected_at[64];
static int tcp_connect(unsigned port)
{
    tcp_rst = tcp_eof = 0; alen = 0; mode = -1;
    if (port == 62078) return 1;
    mode = plan[connections < plan_n ? connections : plan_n - 1];
    assert(connections < 64);
    connected_at[connections++] = now_ms();
    return 1;
}
static int tcp_send(unsigned flags, const unsigned char *d, unsigned n)
{
    (void)flags;
    if (mode == HEALTHY && n > 9 && d[0] == 0xff && d[1] == 0x5a && d[4] == 0x80 && !answered) {
        static const unsigned char params[13] = { 1, 4, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 10, 0, 2 };
        unsigned char f[23] = { 0xff, 0x5a, 0, 23, 0xc0, 7, d[5], 0 };
        unsigned sum = 0;
        for (int i = 0; i < 8; ++i) sum += f[i];
        f[8] = (unsigned char)(0u - sum);
        sum = 0;
        for (int i = 0; i < 13; ++i) { f[9 + i] = params[i]; sum += params[i]; }
        f[22] = (unsigned char)(0u - sum);
        memcpy(app, f, sizeof f); alen = sizeof f;
        answered = 1; up_since = now_ms();
    }
    return 0;
}
static int tcp_pump(unsigned ms)
{
    tick += ms * hz / 1000;
    if (mode == REFUSE) tcp_rst = 1;
    if (mode == UNPLUG) mux_dead = 1;
    if (answered && now_ms() - up_since > 200000) tcp_eof = 1;      /* a live link stays far beyond the limit for a silent one */
    return 0;
}
static void tcp_close(void) { }
static int tls_open(void) { return 1; }
static void tls_close(void) { }
static void tls_log_err(const char *w, int r) { (void)w; (void)r; }
static int tls_flush(void) { return 0; }
static void tls_feed(void) { }
static int SSL_write(void *s, const void *b, int n) { (void)s; (void)b; return n; }
static int SSL_read(void *s, void *b, int n) { (void)s; (void)b; (void)n; return 0; }
static int SSL_get_error(void *s, int r) { (void)s; (void)r; return 2; }
static unsigned slen_(const char *s) { return (unsigned)strlen(s); }
static unsigned lk_xfer(const unsigned char *b, unsigned n) { (void)b; (void)n; return 1; }
static unsigned lk_call(const char *r, const char *a, const char *b, const char *c, const char *d) { (void)r; (void)a; (void)b; (void)c; (void)d; return 1; }
static int xml_get(const unsigned char *x, unsigned n, const char *key, char *out, unsigned max)
{
    (void)x; (void)n; (void)max;
    if (strcmp(key, "Port")) return 0;
    strcpy(out, "50000");
    return 1;
}
static int has_text(const char *a, const char *b) { return strstr(a, b) != 0; }
static void log_text(const char *t, const unsigned char *s, unsigned n, unsigned max) { (void)t; (void)s; (void)n; (void)max; }
static unsigned build_pair(void) { return 1; }
static void save_request(int slot, const char *path, const char *d, unsigned n) { (void)slot; (void)path; (void)d; (void)n; }
static const unsigned char *ap_pubkey(void) { return 0; }
static int usbdPipeCreate() { return 0; }
static int mux_send(unsigned p, unsigned w, const unsigned char *d, unsigned n, int c) { (void)p; (void)w; (void)d; (void)n; (void)c; return 0; }
static int mux_next(unsigned ms) { static const unsigned char v[4]; (void)ms; fr_proto = 0; fr_plen = 4; fr_pl = v; sbuf[11] = 2; return 1; }
#include "../src/iap2.inc"
#include "../src/session.inc"
static unsigned chip_sign(const unsigned char *a, unsigned b, unsigned char *c, unsigned d) { (void)a; (void)b; (void)c; (void)d; return 0; }

static void run(const int *what, int n)
{
    static const unsigned char interface[] = { 9, 4, 1, 0, 2, 0xff, 0xfe, 2, 0, 7, 5, 0x85, 2, 0, 2, 0, 7, 5, 4, 2, 0, 2, 0 };
    plan = what; plan_n = n; connections = answered = quit = mux_dead = 0;
    phone_session(0, 6, interface, sizeof interface);
}

int main(void)
{
    static const int healthy[] = { HEALTHY }, car143[] = { SILENT, REFUSE, HEALTHY }, never[] = { SILENT }, unplugged[] = { SILENT, UNPLUG };
    run(healthy, 1);
    assert(connections == 1 && answered && now_ms() - up_since > 200000);
    run(car143, 3);
    assert(connections == 3 && answered);
    assert(connected_at[1] - connected_at[0] < 12000 && connected_at[2] - connected_at[1] < 4000);
    printf("silent, then refused: CarPlay after %u ms\n", up_since - connected_at[0]);
    run(never, 1);
    assert(connections == 20 && !answered);
    run(unplugged, 2);
    assert(connections == 2 && !answered);
    puts("session tests passed");
    return 0;
}
