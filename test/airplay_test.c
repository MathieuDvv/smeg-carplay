/* AirPlay streams: encrypted sound of two streams at once, teardown, and the Siri request. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define APLOG(...) ((void)0)
static void vid_disconnect(void) {}
static void ap_rand(unsigned char *b, unsigned n) { memset(b, 0, n); }
static unsigned ap_now_ms(void) { return 1000; }
static void ap_tcp_send(int i, const unsigned char *b, unsigned n) { (void)i; (void)b; (void)n; }
static void ap_tcp_close(int i) { (void)i; }
static void ap_udp_send(int i, const unsigned char *b, unsigned n) { (void)i; (void)b; (void)n; }
static void ap_save_pairing(const char *id, const unsigned char *k) { (void)id; (void)k; }
static int ap_video_config(const unsigned char *b, unsigned n) { (void)b; (void)n; return 1; }
static int ap_video_frame(const unsigned char *b, unsigned n, unsigned ms) { (void)b; (void)n; (void)ms; return 1; }
static unsigned formats[4], packets;
static int in_call;
static void ap_audio_boundary(int call) { in_call = call; }
static void ap_audio(const unsigned char *b, unsigned n, unsigned sample, unsigned format, int voice)
{
    assert(n == 4 && sample == 0x40 && b[0] == 0x12);
    assert(voice == (format == 0x40 || format == 4 || format == 16 || format == 0x4000));
    assert(packets < sizeof formats / sizeof *formats);
    formats[packets++] = format;
}
static unsigned ap_mfi_sign(const unsigned char *d, unsigned char *s, unsigned m) { (void)d; (void)s; (void)m; return 0; }
static unsigned ap_mfi_cert(const unsigned char **c) { (void)c; return 0; }
static unsigned char event_record[700];
static unsigned event_size;
static int event_busy;
static int ap_event_send(const unsigned char *b, unsigned n)
{
    if (event_busy) return -1;
    assert(n < sizeof event_record);
    memcpy(event_record, b, n);
    event_size = n;
    return 0;
}
#include "../src/airplay.inc"

static void stream_request(const char *method, u64 id, unsigned format, int voice)
{
    bw_t w = { 0 };
    ub body[300];
    unsigned keys[] = { bw_str(&w, "type"), bw_str(&w, "streamConnectionID"), bw_str(&w, "audioFormat"),
                        bw_str(&w, "audioType"), bw_str(&w, "input"), bw_str(&w, "dataPort") };
    ub input = voice ? 0x09 : 0x08;
    unsigned values[] = { bw_int(&w, 100), bw_int(&w, id), bw_int(&w, format),
                          bw_str(&w, voice == 2 ? "telephony" : voice ? "speechRecognition" : "media"), bw_obj(&w, &input, 1), bw_int(&w, 58398) };
    unsigned stream = bw_dict(&w, keys, values, format ? 6 : id ? 2 : 1);
    unsigned arr = bw_cont(&w, 0xa0, &stream, 1), key = bw_str(&w, "streams");
    unsigned n = bw_finish(&w, bw_dict(&w, &key, &arr, 1), body);
    ap_request(method, "rtsp://phone/1", "1", body, n);
}

static void rtp(const char *id, u64 counter)
{
    ub key[32], nonce[12], pcm[] = { 0x12, 0x34, 0x56, 0x78 };
    ub pkt[12 + sizeof pcm + 16 + 8] = { 0x80 };
    pkt[7] = 0x40;
    ap_hkdf_id(key, ap.shared, "DataStream-Salt", id, "DataStream-Output-Encryption-Key");
    ap_nonce_ctr(nonce, counter);
    ap_seal(pkt + 12, key, nonce, pkt + 4, 8, pcm, sizeof pcm);
    memcpy(pkt + sizeof pkt - 8, nonce + 4, 8);
    ap_udp_rx(1, pkt, sizeof pkt);
}

static void check_request(u64 counter, unsigned expected)
{
    ub msg[700], nonce[12];
    assert(event_size > 18);
    unsigned n = event_record[0] | event_record[1] << 8;
    assert(event_size == n + 18);
    ap_nonce_ctr(nonce, counter);
    assert(!ap_open(msg, ap.ek_w, nonce, event_record, 2, event_record + 2, n + 16));
    unsigned off = 0;
    while (off + 4 < n && memcmp(msg + off, "\r\n\r\n", 4)) ++off;
    assert(off + 4 < n);
    bp_t p;
    unsigned v, params;
    char type[16];
    assert(bp_open(&p, msg + off + 4, n - off - 4));
    assert(bp_dict_get(&p, p.root, "type", &v) && bp_str(&p, v, type, sizeof type) == 11);
    assert(!strcmp(type, "requestSiri"));
    assert(bp_dict_get(&p, p.root, "params", &params));
    assert(bp_dict_get(&p, params, "siriAction", &v) && bp_int(&p, v) == expected);
}

int main(void)
{
    stream_request("SETUP", 77, 0x8000, 0);
    rtp("77", 0);
    stream_request("SETUP", 88, 0x40, 1);
    rtp("77", 1);
    rtp("88", 0);
    stream_request("TEARDOWN", 88, 0, 0);
    rtp("88", 1);
    rtp("77", 2);
    assert(packets == 4 && formats[0] == 0x8000 && formats[1] == 0x8000 && formats[2] == 0x40 && formats[3] == 0x8000);
    assert(ap.a_bad == 1);
    stream_request("TEARDOWN", 0, 0, 0);
    assert(!ap.media.type && !ap.speech.type);
    stream_request("SETUP", 77, 0x8000, 0);
    stream_request("SETUP", 88, 0x40, 1);
    stream_request("TEARDOWN", 0, 0, 0);
    assert(ap.media.type && ap.speech.type);
    ap_tcp_event(0, 2, 0, 0);
    assert(!ap.media.type && !ap.speech.type);

    assert(!ap_send_siri(1));
    ap_tcp_event(1, 0, 0, 0);
    event_busy = 1;
    assert(!ap_send_siri(1) && ap.ewc == 0 && ap.ev_cseq == 0 && !event_size);
    event_busy = 0;
    assert(ap_send_siri(1) == 1);
    check_request(0, 2);
    assert(ap_send_siri(0) == 2);
    check_request(1, 3);
    assert(ap.siri_cseq[1] == 1 && ap.siri_cseq[2] == 2);
    const unsigned char reply[] = "RTSP/1.0 200 OK\r\nCSeq: 1\r\n\r\n";
    unsigned n = sizeof reply - 1;
    unsigned char record[sizeof reply + 18] = { (unsigned char)n, 0 }, nonce[12];
    ap_nonce_ctr(nonce, 0);
    ap_seal(record + 2, ap.ek_r, nonce, record, 2, reply, n);
    ap_tcp_event(1, 1, record, n + 18);
    assert(!ap.siri_cseq[1] && ap.siri_cseq[2] == 2);
    ap_tcp_event(1, 2, NULL, 0);
    assert(!ap.siri_cseq[2]);
    puts("PASS media/speech RTP isolation, targeted teardown, and requestSiri actions and reply");
    return 0;
}
