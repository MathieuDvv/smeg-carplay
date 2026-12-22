/* lwIP IPv6 link-local stack on the NCM link, plus the AirPlay-side TCP listeners. Single task only: everything here is called
 * from the NCM task (rx loop), so lwIP needs no locking. Compiled separately from carplay.c (no -Werror). */
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/ethip6.h"
#include "lwip/tcp.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/timeouts.h"
#include "lwip/nd6.h"
#include "lwip/udp.h"
#include "lwip/mld6.h"
#include <string.h>
#include "netif/ethernet.h"

extern void cp_note(const char *msg);
extern unsigned cp_now_ms(void);
extern int cp_tx_frame(const unsigned char *f, unsigned n);
extern void cp_tcp_event(int port, int ev, const unsigned char *d, unsigned n);
extern void cp_udp_rx(int idx, const unsigned char *d, unsigned n);
extern void cp_mdns_rx(const unsigned char *d, unsigned n, const unsigned char *src16);
extern void cp_poke_event(int ev, const unsigned char *d, unsigned n);   /* ev 0 open, 1 data, 2 closed */

static struct netif nic;
static struct tcp_pcb *conn[4];
static unsigned char frame[1600], scratch[4096];
static int net_error;
static struct udp_pcb *dg[4]; static ip_addr_t dg_peer[4]; static unsigned short dg_port[4];
static void udp_in(void *arg, struct udp_pcb *s, struct pbuf *p, const ip_addr_t *a, u16_t port)
{
    int i = (int)(unsigned long)arg; (void)s; ip_addr_copy(dg_peer[i], *a); dg_port[i] = port;
    unsigned n = p->tot_len; if (n > sizeof scratch) n = sizeof scratch; pbuf_copy_partial(p, scratch, (u16_t)n, 0); pbuf_free(p); cp_udp_rx(i, scratch, n);
}
int cpnet_udp_send(int i, const unsigned char *b, unsigned n)
{
    if (i < 0 || i > 3 || !dg[i] || !dg_port[i]) return -1;
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM); if (!p) return -2; pbuf_take(p, b, (u16_t)n);
    int e = udp_sendto(dg[i], p, &dg_peer[i], dg_port[i]); pbuf_free(p); return e;
}
/* Use the authenticated RTSP connection's address, never the source of
 * the last UDP datagram. The phone chooses its input port in SETUP. */
int cpnet_mic_send(unsigned short port, const unsigned char *b, unsigned n)
{
    if (!conn[0] || !dg[1] || !port || !n || n > 1400) return -1;
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (!p) return -2;
    int err = pbuf_take(p, b, (u16_t)n);
    if (!err) err = udp_sendto(dg[1], p, &conn[0]->remote_ip, port);
    pbuf_free(p);
    return err;
}
void cpnet_assert(int line) { net_error = -100; char b[40]; b[0] = 'l'; b[1] = 'w'; b[2] = 'I'; b[3] = 'P'; b[4] = ' '; b[5] = 'a'; int n = 6; unsigned v = (unsigned)line; char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) b[n++] = t[--k]; b[n] = 0; cp_note(b); }
unsigned sys_now(void) { return cp_now_ms(); }

static err_t emit(struct netif *n, struct pbuf *p) { (void)n; if (p->tot_len > sizeof frame) return ERR_BUF; pbuf_copy_partial(p, frame, p->tot_len, 0); return cp_tx_frame(frame, p->tot_len) ? ERR_IF : ERR_OK; }
static err_t nicinit(struct netif *n)
{
    n->name[0] = 'n'; n->name[1] = 'c'; n->hwaddr_len = 6; n->mtu = 1500;
    n->flags = NETIF_FLAG_ETHERNET | NETIF_FLAG_BROADCAST | NETIF_FLAG_MLD6;
    n->output_ip6 = ethip6_output; n->linkoutput = emit; return ERR_OK;
}
extern int cp_video_held(void);
static unsigned vcredit;   /* bytes of the video connection received but not yet acknowledged to the phone: while the decoder queue is full the window stays closed */
static void lost(void *arg, err_t e) { int i = (int)(unsigned long)arg; (void)e; conn[i] = 0; if (i == 2) vcredit = 0; cp_tcp_event(i, 2, 0, 0); }
static err_t incoming(void *arg, struct tcp_pcb *s, struct pbuf *p, err_t e)
{
    int i = (int)(unsigned long)arg; (void)e;
    if (!p) { if (i == 2) vcredit = 0; conn[i] = 0; tcp_arg(s, 0); tcp_err(s, 0); tcp_close(s); cp_tcp_event(i, 2, 0, 0); return ERR_OK; }
    unsigned n = p->tot_len, off = 0;
    while (off < n && conn[i] == s) { unsigned c = n - off > sizeof scratch ? (unsigned)sizeof scratch : n - off; pbuf_copy_partial(p, scratch, c, (u16_t)off); cp_tcp_event(i, 1, scratch, c); off += c; }
    if (conn[i] != s) { pbuf_free(p); return ERR_OK; }
    if (i == 2 && cp_video_held()) vcredit += n; else { tcp_recved(s, (u16_t)(n + (i == 2 ? vcredit : 0))); if (i == 2) vcredit = 0; }
    pbuf_free(p);
    s->flags |= TF_ACK_NOW; tcp_output(s);          /* without this the phone sent one segment per 0.5 s while lwIP held back its ACKs (delayed ACK timer); video frames took seconds */
    return ERR_OK;
}
static err_t accepted(void *arg, struct tcp_pcb *s, err_t e)
{
    int i = (int)(unsigned long)arg; if (!s || e) return ERR_VAL;
    if (conn[i]) { tcp_abort(conn[i]); }
    if (i == 2) vcredit = 0;
    conn[i] = s; tcp_arg(s, arg); tcp_nagle_disable(s); tcp_recv(s, incoming); tcp_err(s, lost);
    cp_tcp_event(i, 0, 0, 0); return ERR_OK;
}
static int net_once;
int cpnet_start(const unsigned char mac[6], const unsigned short *ports, int nports)
{
    if (net_once) {                         /* the phone came back: keep the stack (lwIP cannot be re-initialised), just bring the link up again */
        for (int i = 0; i < 4; ++i) if (conn[i]) { tcp_abort(conn[i]); conn[i] = 0; }
        netif_set_link_up(&nic); netif_set_up(&nic); return 0;
    }
    net_once = 1;
    lwip_init();
    if (!netif_add_noaddr(&nic, 0, nicinit, ethernet_input)) return -1;
    for (int i = 0; i < 6; ++i) nic.hwaddr[i] = mac[i];
    netif_set_default(&nic);
    ip6_addr_t a; IP6_ADDR(&a, PP_HTONL(0xfe800000), 0, PP_HTONL(((unsigned)(mac[0] ^ 2) << 24 | (unsigned)mac[1] << 16 | (unsigned)mac[2] << 8 | 0xff)), PP_HTONL(0xfe000000 | (unsigned)mac[3] << 16 | (unsigned)mac[4] << 8 | mac[5]));
    netif_ip6_addr_set(&nic, 0, &a); netif_ip6_addr_set_state(&nic, 0, IP6_ADDR_PREFERRED);
    netif_set_link_up(&nic); netif_set_up(&nic);
    for (int i = 0; i < nports && i < 4; ++i) {
        struct tcp_pcb *s = tcp_new_ip_type(IPADDR_TYPE_V6);
        if (!s || tcp_bind(s, IP6_ADDR_ANY, ports[i])) return -3;
        s = tcp_listen(s); if (!s) return -4;
        tcp_arg(s, (void *)(unsigned long)i); tcp_accept(s, accepted);
    }
    for (int i = 0; i < 4; ++i) {
        dg[i] = udp_new_ip_type(IPADDR_TYPE_V6);
        if (!dg[i] || udp_bind(dg[i], IP6_ADDR_ANY, (u16_t)(7010 + i))) return -5;
        udp_recv(dg[i], udp_in, (void *)(unsigned long)i);
    }
    return 0;
}
int cpnet_input(const unsigned char *b, unsigned len)
{
    if (len < 14 || len > 1514) return -10;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_RAM); if (!p) return -11;
    pbuf_take(p, b, (u16_t)len);
    if (nic.input(p, &nic) != ERR_OK) { pbuf_free(p); return -12; }
    return net_error;
}
int cpnet_tick(void) { sys_check_timeouts(); return net_error; }
int cpnet_send(int i, const unsigned char *b, unsigned n)
{
    if (i < 0 || i > 3 || !conn[i]) return -14;
    int e = tcp_write(conn[i], b, (u16_t)n, TCP_WRITE_FLAG_COPY); return e ? e : tcp_output(conn[i]);
}
/* A queued authenticated record owns its nonce even if link output must retry. */
int cpnet_event_send(const unsigned char *b, unsigned n)
{
    struct tcp_pcb *s = conn[1];
    if (!s) return -14;
    int e = tcp_write(s, b, (u16_t)n, TCP_WRITE_FLAG_COPY);
    if (!e) tcp_output(s);
    return e;
}
void cpnet_video_flush(void)
{
    struct tcp_pcb *video = conn[2];
    if (!vcredit || !video || cp_video_held()) return;
    tcp_recved(video, (u16_t)vcredit);
    vcredit = 0;
    video->flags |= TF_ACK_NOW;
    tcp_output(video);
}
int cpnet_close(int i) { if (i == 2) vcredit = 0; if (i < 0 || i > 3 || !conn[i]) return -1; struct tcp_pcb *s = conn[i]; conn[i] = 0; tcp_arg(s, 0); tcp_err(s, 0); tcp_close(s); return 0; }

/* mDNS (Bonjour) on ff02::fb:5353: the phone announces itself there, and may look for our AirPlay service */
static struct udp_pcb *mdns_pcb; static ip_addr_t mdns_grp;
static void mdns_in(void *arg, struct udp_pcb *s, struct pbuf *p, const ip_addr_t *a, u16_t port)
{
    (void)arg; (void)s; (void)port; unsigned char src[16]; memcpy(src, ip_2_ip6(a)->addr, 16);
    unsigned n = p->tot_len; if (n > sizeof scratch) n = sizeof scratch; pbuf_copy_partial(p, scratch, (u16_t)n, 0); pbuf_free(p); cp_mdns_rx(scratch, n, src);
}
int cpnet_mdns_start(void)
{
    if (mdns_pcb) return 0;
    IP_ADDR6(&mdns_grp, PP_HTONL(0xff020000UL), 0, 0, PP_HTONL(0xfbUL));
    mdns_pcb = udp_new_ip_type(IPADDR_TYPE_V6); if (!mdns_pcb) return -1;
    ip_set_option(mdns_pcb, SOF_REUSEADDR);
    if (udp_bind(mdns_pcb, IP6_ADDR_ANY, 5353)) return -2;
    udp_recv(mdns_pcb, mdns_in, 0);
    return (int)mld6_joingroup_netif(&nic, ip_2_ip6(&mdns_grp));
}
int cpnet_mdns_send(const unsigned char *b, unsigned n)
{
    if (!mdns_pcb) return -1;
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM); if (!p) return -2; pbuf_take(p, b, (u16_t)n);
    int e = udp_sendto_if(mdns_pcb, p, &mdns_grp, 5353, &nic); pbuf_free(p); return e;
}

/* The poke: a plain HTTP GET to the phone's _carplay-ctrl service (AllPlay: GET /ctrl-int/1/connect, 7 tries 1.5 s apart) */
static struct tcp_pcb *poke_pcb; static char poke_req[320]; static unsigned poke_len;
static err_t poke_connected(void *arg, struct tcp_pcb *t, err_t e)
{
    (void)arg; if (e != ERR_OK) return e;
    tcp_write(t, poke_req, (u16_t)poke_len, TCP_WRITE_FLAG_COPY); tcp_output(t); cp_poke_event(1, 0, 0); return ERR_OK;
}
static err_t poke_recv(void *arg, struct tcp_pcb *t, struct pbuf *p, err_t e)
{
    (void)arg; (void)e;
    if (!p) { cp_poke_event(3, 0, 0); tcp_close(t); poke_pcb = 0; return ERR_OK; }
    unsigned n = p->tot_len; if (n > 200) n = 200; pbuf_copy_partial(p, scratch, (u16_t)n, 0); cp_poke_event(2, scratch, n);
    tcp_recved(t, p->tot_len); pbuf_free(p); return ERR_OK;
}
static void poke_err(void *arg, err_t e) { (void)arg; poke_pcb = 0; cp_poke_event(-1, 0, (unsigned)(-e)); }
int cpnet_poke(const unsigned char *a16, unsigned port, const char *req, unsigned n)
{
    if (poke_pcb) { tcp_abort(poke_pcb); poke_pcb = 0; }
    if (n > sizeof poke_req) return -1; memcpy(poke_req, req, n); poke_len = n;
    ip_addr_t a; IP_ADDR6(&a, 0, 0, 0, 0); memcpy(ip_2_ip6(&a)->addr, a16, 16); IP_SET_TYPE_VAL(a, IPADDR_TYPE_V6);
    ip6_addr_assign_zone(ip_2_ip6(&a), IP6_UNICAST, &nic);
    poke_pcb = tcp_new_ip_type(IPADDR_TYPE_V6); if (!poke_pcb) return -2;
    tcp_recv(poke_pcb, poke_recv); tcp_err(poke_pcb, poke_err);
    err_t e = tcp_connect(poke_pcb, &a, (u16_t)port, poke_connected); if (e != ERR_OK) { tcp_abort(poke_pcb); poke_pcb = 0; return (int)e; }
    return 0;
}
