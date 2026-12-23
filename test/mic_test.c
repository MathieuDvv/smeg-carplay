/* The microphone: driver contract, conversion, transport, echo suppression, and recovery during a call. */
#define main siri_audio_tests
#include "airplay_test.c"
#undef main
#include <stdarg.h>
#include <stdlib.h>
static unsigned clock_ms = 1000, completions, sent, closed, reads, mode;
static unsigned char ring[8192];
static int quit, hz = 500;
#define NOTE(...) ((void)0)
static unsigned now_ms(void) { return clock_ms; }
static unsigned scripted, in_recovery, call_opens;
static void mic_pump(void);
static void next_request(void);
static int hiccup(unsigned *index);
static unsigned call_silent;
static void phone_time(void);
static void taskDelay(int t) { clock_ms += 2 * t; if (scripted) next_request(); if (in_recovery) phone_time(); }
static int errnoGet(void) { return 0; }
static int sim_open(const char *path, int flags, int ignored)
{
    assert(!strcmp(path, "/i2s3") && !flags);
    closed = 0;
    if (in_recovery) { ++call_opens; reads = 0; }
    return 7;
}
static int sim_close(int fd) { assert(fd == 7); closed++; return mode == 5 ? -1 : 0; }
static int sim_read(int fd, void *b, unsigned n)
{
    assert(fd == 7 && b == ring && n == sizeof ring && !reads++);
    for (unsigned i = 0; i < n; i += 2) { ring[i] = 0x12; ring[i+1] = 0x34; }
    return 0;
}
static int sim_ioctl(int fd, int request, ...)
{
    assert(fd == 7 && !closed);
    va_list args;
    va_start(args, request);
    int rc = 0;
    if (request == 0x3ef) assert(va_arg(args,int) == 1024);
    else if (request == 0x3f6) assert(va_arg(args,int) == 1);
    else {
        assert(request == 0x3e8 && reads == 1);
        unsigned *index = va_arg(args,unsigned *);
        if (mode == 9) return hiccup(index);
        *index = completions % 8 + 1;
        clock_ms = 1000 + (++completions * 512 / 48);
        if (mode == 1) *index = 9;
        if (mode == 2) rc = -1;
        if (mode == 3 && completions >= 6) *index = *index % 8 + 1; /* 5 -> 7 */
        if (mode == 4 && completions >= 6) *index = 5;
        if (mode == 6 || mode == 7) {
            /* Replay a real failure at the measured 96k S16 word clock.
             * Wakeups 135/136 both see 8, or 136/137 both see 1. */
            if (completions == 135 + mode - 6) *index = *index % 8 + 1;
            /* The driver saw almost silence until Siri playback began.
             * Introduce the test signal only after the offending pair. */
            if (completions <= 151) memset(ring + (*index - 1)*1024, 0, 1024);
            else {
                for (unsigned j = (*index - 1)*1024; j < *index*1024; j += 2) {
                    ring[j] = 0x12; ring[j+1] = 0x34;
                }
            }
            clock_ms = 1000 + completions*512/96;
            mic_pump();
            if (completions == 1126) quit = 1;
        } else if (mode == 8) {
            /* 3,750 stereo capture blocks at 48 kHz = 20 s. */
            clock_ms = 1000 + completions*512/96;
            if (mic_rate == 48000) {
                unsigned char *block = ring + (*index - 1)*1024;
                for (unsigned j = 0; j < 256; ++j) {
                    int v = (int)(((completions-1)*256+j)%2048)-1024;
                    block[4*j] = block[4*j+2] = (unsigned)v >> 8;
                    block[4*j+1] = block[4*j+3] = v;
                }
            }
            mic_rx_ms = clock_ms;
            mic_pump();
            if (completions == 3751) quit = 1;
        } else if (completions == 21) quit = 1;
    }
    va_end(args);
    return rc;
}
#define open sim_open
#define read sim_read
#define close sim_close
#define ioctl sim_ioctl
void *cacheDmaMalloc(unsigned);
int cacheDmaFree(void *);
#include "../src/mic.inc"

void *cacheDmaMalloc(unsigned size) { assert(size == sizeof ring); return ring; }
int cacheDmaFree(void *b)
{
    assert(closed == 1 && b == ring);
    for (unsigned i = 0; i < sizeof ring; i++) assert(!ring[i]);
    return 0;
}
/* A call of 60 s in which the capture device breaks after 20 s, for 2 s the whole unit stands still, and after 40 s the
 * phone's sound stops for 7 s. The real task has to come back each time, with packet numbers that match the clock. */
static unsigned call_began, call_last_seq, call_sent;
static int call_first;
static int hiccup(unsigned *index)
{
    static unsigned broken, frozen, silent;
    if (call_first) { broken = frozen = silent = call_first = 0; }
    unsigned at = clock_ms - call_began;
    *index = completions % 8 + 1;
    ++completions;
    clock_ms += completions % 3 ? 5 : 6;
    if (at > 20000 && !broken) { broken = 1; return -1; }
    if (at > 30000 && !frozen) { frozen = 1; clock_ms += 2000; *index = (*index + 5) % 8 + 1; }
    if (at > 40000 && !silent) { silent = 1; call_silent = clock_ms + 7000; }
    if ((int)(clock_ms - call_silent) >= 0) mic_rx_ms = clock_ms;
    reads = 1;
    mic_pump();
    if (at > 60000) quit = 1;
    return 0;
}
static void phone_time(void) { if ((int)(clock_ms - call_silent) >= 0) mic_rx_ms = clock_ms; }
static void hiccup_sent(const unsigned char *b)
{
    unsigned seq = (unsigned)bp_be(b + 2, 2), expected = (clock_ms - call_began) / mic_frame_ms;
    assert(!call_sent || seq > call_last_seq);
    assert(seq <= expected + 3 && seq + 12 >= expected);
    call_last_seq = seq;
    ++call_sent;
}
int cpnet_mic_send(unsigned short port, const unsigned char *b, unsigned n)
{
    if (mode == 9) { hiccup_sent(b); return 0; }
    assert(port == 58398 && n == 36 + mic_samples * 2 && b[0] == 0x80 && b[1] == 100);
    unsigned char key[32], nonce[12] = {0}, out[MIC_PCM];
    ap_hkdf_id(key,ap.shared,"DataStream-Salt","88","DataStream-Input-Encryption-Key");
    memcpy(nonce+4,b+n-8,8);
    assert(!ap_open(out,key,nonce,b+4,8,b+12,n-20));
    if (mode == 6 || mode == 7 || mode == 8) assert(bp_be(b+2,2) == sent);
    for (unsigned i = 0; i < n-36; i+=2) {
        if ((mode == 6 || mode == 7) && sent < 40) assert(!out[i] && !out[i+1]);
        else if (mode == 8 && mic_rate == 48000) {
            assert(n == 996);
            int v = (int)((sent*480 + i/2)%2048)-1024;
            assert((short)(out[i]<<8 | out[i+1]) == 3*v);
        } else assert(out[i] == 0x36 && out[i+1] == 0x9c);
    }
    assert(bp_be(b+4,4) == bp_be(b+2,2) * mic_samples);
    ++sent;
    return 0;
}
static void signal16(ub *buf, unsigned n, int level)
{
    for (unsigned j = 0; j < n; ++j) {
        int v = j & 1 ? level : -level;
        buf[2*j] = (ub)((unsigned)v>>8);
        buf[2*j+1] = (ub)v;
    }
}
static void check_echo(unsigned delay)
{
    unsigned v[200], seed = 134, n = mic_samples;
    ub pcm[MIC_PCM], ref[MIC_PCM];
    memset(&echo_state,0,sizeof echo_state);
    echo_state.gain = 256;
    for (unsigned i = 0; i < 200; ++i) {
        seed = 1664525u * seed + 1013904223u;
        v[i] = 512 + (seed >> 24)*12;
        signal16(ref,n,v[i]);
        echo_reference(ref,2*n);
        unsigned local = i < delay ? 0 : v[i-delay]/2;
        if (i >= 160) local = 12000; /* strong double talk */
        signal16(pcm,n,local);
        echo_suppress(pcm);
        int last = (short)(pcm[2*n-2] << 8 | pcm[2*n-1]);
        if (i > delay + 48 + 20 && i < 160) assert(last <= (int)local/7);
        if (i >= 160) assert(last == (int)local);
    }
    assert(echo_state.matches && echo_state.delay == 2*delay);
    printf("PASS echo %u ms at %u Hz, strong double talk preserved\n", delay*mic_frame_ms,mic_rate);
}
/* Phone downlink is 7.5 ms, mic frames are 10 or 20 ms. Add a quieter
 * reflection 30 ms later and independent local speech for the last second. */
static void check_call_cadence(void)
{
    ub pcm[MIC_PCM], ref[MIC_PCM];
    unsigned n = mic_samples, size = 3*mic_rate/400, seed = 42, amp[480], offset = 0;
    unsigned k20 = 20/mic_frame_ms;      /* same times for 10 ms frames */
    unsigned long long before = 0, after = 0;
    memset(&echo_state,0,sizeof echo_state);
    echo_state.gain = 256;
    for (unsigned i = 0; i < 240*k20; ++i) {
        seed = 1664525u*seed + 1013904223u;
        amp[i] = 180 + (seed >> 24)*12;
    }
    for (unsigned i = 0; i < 240*k20; ++i) {
        while (offset + size <= (i+1)*n) {
            for (unsigned j = 0; j < size; ++j) {
                int v = amp[(offset+j)/n];
                if ((offset+j)&4) v = -v;
                ref[2*j] = (unsigned)v >> 8; ref[2*j+1] = v;
            }
            echo_reference(ref,2*size);
            offset += size;
        }
        for (unsigned j = 0; j < n; ++j) {
            int k = (int)(i*n+j) - (int)(n*173*k20/10);
            int v = k < 0 ? 0 : (int)amp[k/n]/4;
            if (k >= (int)(3*n/2)) v += amp[(k-3*n/2)/n]/16;
            if (i >= 190*k20) v += 3500;
            if (j&4) v = -v;
            if (i >= 100*k20 && i < 190*k20) before += v*v;
            pcm[2*j] = (unsigned)v >> 8; pcm[2*j+1] = v;
        }
        echo_suppress(pcm);
        for (unsigned j = 0; j < n; ++j) {
            int v = (short)(pcm[2*j]<<8 | pcm[2*j+1]);
            if (i >= 100*k20 && i < 190*k20) after += v*v;
            if (i > 190*k20) assert(abs(v) >= 3500);
        }
    }
    printf("Call cadence %u Hz: fitted %u ms, residual energy %u%%\n",mic_rate,echo_state.delay*(mic_frame_ms/2),(unsigned)(100*after/before));
    assert(after*8 < before);
}
static void next_request(void)
{
    assert(scripted == 1 && mic_done == mic_epoch && mic_enabled);
    mic_pump();
    assert(!mic_epoch);
    stream_request("TEARDOWN",88,0,0);
    assert(ap_send_siri(1));
    stream_request("SETUP",88,0x40,1);
    assert(mic_epoch && mic_epoch != mic_done);
    scripted = 2;
    reads = completions = 0;
    mode = 3;
}
static void duplicate_wakeups(void)
{
    for (unsigned i = 0; i < 6; ++i) {
        mode = 6 + (i & 1);
        clock_ms = 1000;
        sent = reads = completions = quit = mic_next_seq = 0;
        if (i == 4) assert(ap_send_command(NULL,1,100,100,1));
        else assert(ap_send_siri(1));
        stream_request("SETUP",88,0x40,1);
        assert(mic_epoch && !mic_call && mic_samples == 480 && mic_rate == 24000 && mic_frame_ms == 20);
        assert(!mic_capture(mic_epoch) && closed == 1 && completions == 1126);
        quit = 0;
        while (mic_w != mic_r && mic_epoch) mic_pump();
        /* 1125 completions minus the duplicate, 128 samples each. */
        assert(sent == 1124*128/480 && mic_sent == sent && !mic_stale && !mic_errors);
        stream_request("TEARDOWN",88,0,0);
        assert(!mic_epoch);
    }
    puts("PASS six repeated Siri sessions with 6->8->8 and 7->1->1 during playback startup");
}
static void check_rearm(void)
{
    clock_ms = 1000;
    mode = 4;
    scripted = 1;
    reads = completions = quit = 0;
    assert(ap_send_siri(1));
    stream_request("SETUP",88,0x40,1);
    assert(mic_epoch);
    mic_task();
    assert(quit && scripted == 2 && mic_enabled && !mic_busy && completions == 21);
    stream_request("TEARDOWN",88,0,0);
    scripted = quit = reads = completions = 0;
    mode = 5;
    assert(ap_send_siri(1));
    stream_request("SETUP",88,0x40,1);
    mic_task();
    assert(!mic_enabled && !mic_busy);
    stream_request("TEARDOWN",88,0,0);
    puts("PASS mic task rearms after clean close, resumes past 5 -> 7, fails closed on DMA close error");
}
static void call_recovery(void)
{
    mode = 9;
    quit = sent = completions = reads = scripted = 0;
    mic_enabled = 1;
    clock_ms = call_began = 100000;
    call_silent = 0;
    call_first = in_recovery = 1;
    stream_request("SETUP",88,16,2);
    assert(mic_epoch && mic_call && mic_frame_ms == 20);
    mic_rx_ms = clock_ms;                                 /* ap_now_ms() is a constant in this test */
    unsigned long long nonce = mic_nonce;
    mic_task();
    assert(quit && call_opens == 4 && mic_enabled && !mic_busy);
    assert(mic_nonce - nonce == call_sent);              /* never one nonce twice */
    assert(call_sent > (60000 - 2000 - 7000 - 1500) / 20 && call_sent < 60000 / 20);
    stream_request("TEARDOWN",88,0,0);
    in_recovery = 0;
    printf("PASS call survives a driver error, a 2 s freeze and 7 s of silence (%u packets, %u captures)\n", call_sent, call_opens);
}
int main(void)
{
    siri_audio_tests();
    ap_tcp_event(1,0,0,0);
    mic_enabled = 1;
    stream_request("SETUP",88,0x40,1);
    assert(!mic_epoch);
    ap.enc = ap.setup_done = ap.have_pair = 1;
    stream_request("SETUP",88,0x40,1);
    assert(!mic_epoch);
    assert(ap_send_siri(1));
    stream_request("SETUP",88,0x40,1);
    assert(mic_epoch && mic_port == 58398);
    assert(!mic_capture(mic_epoch) && reads == 1 && closed == 1);
    quit = 0;
    while (mic_w != mic_r && mic_epoch) mic_pump();
    assert(sent && sent == mic_sent);
    for (mode = 1; mode <= 4; ++mode) {
        reads = completions = 0;
        assert(mic_capture(mic_epoch) == (mode == 3 ? 0 : -1) && closed == 1);
        quit = 0;
        if (mode == 3) {
            unsigned before = sent;
            while (mic_w != mic_r && mic_epoch) mic_pump();
            assert(sent > before && completions == 21);
        }
    }
    stream_request("TEARDOWN",88,0,0);
    assert(!mic_epoch && !mic_port);
    for (unsigned i=0; i<32; ++i) assert(!mic_key[i]);
    assert(ap_send_siri(1));
    stream_request("SETUP",88,0x40,1);
    clock_ms = mic_start_ms + MIC_LIMIT_MS;
    mic_pump();
    assert(!mic_epoch);
    assert(ap_send_command(NULL,1,100,100,1));
    stream_request("SETUP",88,0x40,1);
    assert(mic_epoch && mic_port == 58398);
    MicConvert c = { .rate = 96000 };
    unsigned char input[MIC_BLOCK] = {0};
    for (unsigned i=0; i<MIC_BLOCK; i+=4) {
        input[i+2] = (i & 16) ? 0x10 : 0xf0;
    }
    mic_convert(&c,input,mic_epoch);
    assert(c.slot == 1 && c.used == 256 && c.out_peak == 12288);
    for (unsigned i=0; i<MIC_BLOCK; i+=4)
        input[i] = (unsigned char)(-input[i+2]);
    mic_convert(&c,input,mic_epoch);
    assert(c.active == 256 && !c.clipped);
    memset(input,0x7f,sizeof input);
    mic_convert(&c,input,mic_epoch);
    assert(c.clipped && c.out_peak == 32767);
    ap_tcp_event(1,2,0,0);
    assert(!mic_epoch);
    ap_tcp_event(1,0,0,0);
    /* Reject stereo and wrong-role input even with a valid control session. */
    stream_request("SETUP",88,0x8000,2);
    assert(!mic_epoch);
    stream_request("TEARDOWN",88,0,0);
    assert(ap_send_siri(1));
    stream_request("SETUP",88,0x4000,1);
    assert(!mic_epoch);
    stream_request("TEARDOWN",88,0,0);
    unsigned fmts[] = {4,16,0x4000};
    for (unsigned j = 0; j < 3; ++j) {
        unsigned fmt = fmts[j];
        mode = 8; quit = sent = completions = reads = mic_next_seq = 0;
        clock_ms = 1000;
        stream_request("SETUP",88,fmt,2);
        assert(in_call && mic_call && mic_epoch && mic_samples == (fmt == 4 ? 160 : fmt == 16 ? 320 : 480));
        assert(mic_rate == (fmt == 4 ? 8000 : fmt == 16 ? 16000 : 48000));
        assert(mic_frame_ms == (fmt == 0x4000 ? 10 : 20));
        packets = 0;
        stream_request("SETUP",77,0x8000,0);
        rtp("77",1);
        assert(!packets);
        mic_rx_ms = 0;
        rtp("88",2);
        assert(mic_rx_ms == 1000 && packets == 1 && formats[0] == fmt);
        assert(!mic_capture(mic_epoch));
        quit = 0;
        while (mic_w != mic_r && mic_epoch) mic_pump();
        assert(sent && sent == mic_sent);
        assert(sent == (fmt == 0x4000 ? 2000 : 1000) && !mic_stale && !mic_errors);
        check_echo(340/mic_frame_ms);
        check_echo(1060/mic_frame_ms);
        check_call_cadence();
        clock_ms = mic_start_ms + 31000;
        mic_rx_ms = clock_ms;
        mic_pump();
        assert(mic_epoch);
        clock_ms += 5000;
        mic_pump();
        assert(mic_epoch && mic_expired());     /* a quiet call only pauses the microphone */
        mic_rx_ms = clock_ms + 2;               /* a packet that arrives between our two reads of the clock */
        assert(!mic_expired());
        stream_request("TEARDOWN",88,0,0);
        assert(!in_call && !echo_state.frames && !echo_state.pos);
    }
    puts("PASS 8/16/48 kHz call capture, encrypted RTP, activity watchdog and queue boundaries");
    duplicate_wakeups();
    check_rearm();
    call_recovery();
    assert(!mic_word_rate(1) && mic_word_rate(95700) == 96000);
    puts("PASS mic gating, DMA ring, timeout, invalid index, close before free, encrypted RTP and teardown");
    return 0;
}
