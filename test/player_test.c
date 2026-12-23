/* The real player task against a simulated sound driver: conversion quality, two hours with the measured clock difference, a
 * call, silence, the volume dial, and the exact bytes that reach the sound processor. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define NOTE(...) ((void)0)
typedef struct { unsigned addr; unsigned char *buf; unsigned u8; unsigned len; unsigned u16; unsigned zero; unsigned stop; } I2cPkt;
#define I2C_PKT(a7, b, n, sub) { (unsigned)(a7) << 1, (b), 0, (n), 0, 0, (sub) }
static int hz = 500, quit, pair_loaded = 1, parking_display;
static unsigned ms_now;                       /* the simulated clock */
static unsigned now_ms(void) { return ms_now; }
static void taskLock(void) {}
static void taskUnlock(void) {}
static int errnoGet(void) { return 0; }
static void advance(unsigned ms);
static int taskDelay(int t) { advance(2 * (t > 0 ? t : 1)); return 0; }
static int sim_open(const char *path, int flags, int mode);
static int sim_close(int fd) { (void)fd; return 0; }
static int sim_read(int fd, void *b, unsigned n);
static int sim_write(int fd, const void *b, unsigned n);
static int sim_ioctl(int fd, int request, ...) { assert(fd == 2); (void)request; return 0; }
#define open sim_open
#define close sim_close
#define read sim_read
#define write sim_write
#define ioctl sim_ioctl
#include "../src/audio.inc"
/* the volume of the original application: a step, a speed correction, and one function that writes both to the chip */
#define VOLUME_SIM
static unsigned char stock_step, stock_gain;
static unsigned applied, stock_known = 1, top_step, last_level, jumps;
static int stock_apply(void)
{
    unsigned level = stock_step * 3 + stock_gain;        /* like its own table of 0 to 100 */
    ++applied;
    if (stock_step > top_step) top_step = stock_step;
    if (level > last_level + 4) ++jumps;
    last_level = level;
    return 0;
}
#define STOCK_STEP stock_step
#define STOCK_SPEED_GAIN stock_gain
#define STOCK_APPLY stock_apply
static int volume_ready(void) { return (int)stock_known; }
#include "../src/volume.inc"
#include "../src/player.inc"

/* ---- the simulated driver, chip and phone */
enum { RATE = 192 };                          /* 48 kHz stereo S16, bytes per ms */
static unsigned level, fragments, silent, starved_ms, no_bus, dsp_n, max_backlog, max_step, big_steps, playing;
static unsigned char dsp[256][6];
static double frames_due, drift;
static unsigned began, until;
static void (*plan)(unsigned);
static unsigned phone_on, phone_format, phase, packet_frames;
static int last_sample;
static void phone_packet(void)
{
    unsigned char b[1920];
    for (unsigned i = 0; i < packet_frames; ++i) {          /* a slow triangle: a lost or repeated piece shows up as a step */
        unsigned p = phase++ % 4000;
        int v = (int)(p < 2000 ? p : 4000 - p) * 8 - 8000;
        b[2 * i] = (unsigned char)((unsigned)v >> 8); b[2 * i + 1] = (unsigned char)v;
    }
    ap_audio(b, 2 * packet_frames, 0, phone_format, 1);
}
static void advance(unsigned ms)
{
    ms_now += ms;
    if (plan) { plan(ms_now - began); if (ms_now - began > until) quit = 1; }
    if (playing) {
        unsigned use = ms * RATE;
        if (level < use) { starved_ms += (use - level) / RATE; level = 0; } else level -= use;
    }
    if (phone_on) {
        frames_due += ms * (phone_format == 4 ? 8.0 : 48.0) * (1 + drift);
        while (frames_due >= packet_frames) { frames_due -= packet_frames; phone_packet(); }
    }
    if (ar_w - ar_r > max_backlog) max_backlog = ar_w - ar_r;
}
static int sim_open(const char *path, int flags, int mode)
{
    (void)flags; (void)mode;
    if (!strcmp(path, "/i2c0")) return no_bus ? -1 : 1;
    assert(!strcmp(path, "/sound/dsp_mp3cd"));
    return 2;
}
static int sim_read(int fd, void *b, unsigned n) { (void)fd; (void)b; (void)n; abort(); }     /* the player never reads the chip */
static int sim_write(int fd, const void *b, unsigned n)
{
    if (fd == 1) {
        const I2cPkt *p = b;
        assert(n == 28 && p->addr == 0x38 && !p->stop && p->len <= 6 && dsp_n < 256);
        memset(dsp[dsp_n], 0, 6);
        memcpy(dsp[dsp_n++], p->buf, p->len);
        return (int)p->len;
    }
    assert(fd == 2 && n == FRAGMENT);
    while (level + n > 6 * FRAGMENT) advance(4);        /* the driver blocks while its ring is full */
    level += n;
    ++fragments;
    playing = 1;
    const unsigned *w = b;
    unsigned loud = 0;
    for (unsigned i = 0; i < n / 4; ++i) {
        int v = (short)w[i];
        unsigned step = (unsigned)abs(v - last_sample);
        if (step > max_step) max_step = step;
        if (step > 24) ++big_steps;
        last_sample = v;
        loud |= w[i];
    }
    if (!loud) ++silent;
    return (int)n;
}

/* ---- the scenes */
static void check_dsp(unsigned i, const char *hex)
{
    char got[13];
    for (unsigned k = 0; k < 6; ++k) sprintf(got + 2 * k, "%02x", dsp[i][k]);
    if (strcmp(got, hex)) { printf("sound chip write %u is %s, expected %s\n", i, got, hex); abort(); }
}
static void tone(unsigned rate, unsigned fmt)
{
    /* 2 kHz sampled at 8 kHz makes an audible 6 kHz image if samples are just repeated. */
    unsigned char b[240];
    unsigned n = rate * 75 / 10000;
    ar_w = ar_r = 0;
    ap_audio_boundary(1);
    for (unsigned pkt = 0; pkt < 20; ++pkt) {
        for (unsigned i = 0; i < n; ++i) {
            int v = (int)(12000 * sin(2 * M_PI * 2000 * i / rate));
            b[2 * i] = (unsigned char)((unsigned)v >> 8); b[2 * i + 1] = (unsigned char)v;
        }
        ap_audio(b, 2 * n, 0, fmt, 1);
    }
    assert(ar_w == 7200 * 4);
    double c = 0, s = 0, ic = 0, is = 0;
    for (unsigned i = 2400; i < 7200; ++i) {
        double x = (short)aring_[i], t = 2 * M_PI * i / 48000;
        c += x * cos(2000 * t); s += x * sin(2000 * t);
        ic += x * cos((rate - 2000) * t); is += x * sin((rate - 2000) * t);
    }
    double amp = hypot(c, s) / 2400, image = hypot(ic, is) / 2400;
    assert(amp > 9500 && amp < 11000 && image < amp / 100);
    printf("PASS %u Hz call sound: image %.0f dB below the tone\n", rate, -20 * log10(image / amp));
}
/* One run of the task. `plan` is called with the time since the start and may switch things; the run ends after `ms`. */
static void run(unsigned ms, void (*scene)(unsigned))
{
    plan = scene;
    began = ms_now;
    until = ms;
    quit = 0;
    aud_dial_n = 0;
    parking_display = 0;
    vol_sounding = vol_call = 0;
    stat_cuts = 0;
    level = playing = 0;
    big_steps = max_step = max_backlog = starved_ms = silent = fragments = dsp_n = 0;
    aud_drop = aud_skip = 0;
    phone_on = 0;
    frames_due = 0;
    audio_task();
    plan = 0;
}
static void nothing(unsigned at) { (void)at; }
static void drive(unsigned at) { if (at > 20000) phone_on = 1; if (at == 60000) starved_ms = 0; }
/* The network stands still for 902 ms, as it did in the car, then for two seconds. */
static void pauses(unsigned at)
{
    static unsigned done, held;
    if (at > 20000 && done < 1) { done = 1; phone_on = 1; }
    if (at > 40000 && done < 2) { done = 2; phone_on = 0; held = at; big_steps = 0; starved_ms = 0; }
    if (done == 2 && at >= held + 902) { done = 3; phone_on = 1; frames_due = 902 * 48.0; }    /* all of it arrives late */
    if (at > 50000 && done < 4) { done = 4; assert(!big_steps && !starved_ms && !stat_player_stalls); phone_on = 0; held = at; }
    if (done == 4 && at >= held + 2000) { done = 5; assert(!starved_ms && stat_player_stalls == 1); phone_on = 1; }
}
static unsigned late_call;
static void evening(unsigned at)
{
    static unsigned done;
    if (at > 20000 && done < 1) { done = 1; phone_on = 1; }
    if (at > 60000 && done < 2) { done = 2; assert(vol_sounding && !vol_call); phone_format = 4; packet_frames = 60; ap_audio_boundary(1); max_backlog = 0; }
    if (at > 70000 && at < 71000) assert(vol_call);
    if (at > 80000 && at < 660000 && level / RATE + (ar_w - ar_r) / RATE > late_call) late_call = level / RATE + (ar_w - ar_r) / RATE;
    if (at > 660000 && done < 3) { done = 3; assert(max_backlog <= 4 * FRAGMENT); phone_on = 0; ap_audio_boundary(0); silent = 0; }
}
/* Music, a call, and music again at once: the driver may never run dry in between, it would repeat what it played last. */
static void between(unsigned at)
{
    static unsigned done;
    if (at > 20000 && done < 1) { done = 1; phone_on = 1; }
    if (at > 30000 && done < 2) { done = 2; starved_ms = 0; phone_format = 4; packet_frames = 60; frames_due = 0; ap_audio_boundary(1); }
    if (at > 35000 && done < 3) { done = 3; printf("speech right after music: %u ms late\n", (level + ar_w - ar_r) / RATE); assert((level + ar_w - ar_r) / RATE < 600 && !starved_ms); }
    if (at > 40000 && done < 4) { done = 4; phone_format = 0x4000; packet_frames = 384; frames_due = 0; ap_audio_boundary(0); }
    if (at > 50000) assert(!starved_ms);
}
/* What the original application did in the car, against our volume task: a speed change every two seconds, and reverse. */
static void volume_drive(unsigned at)
{
    static unsigned done, speed;
    if (at < 1000) { assert(stock_step == 10 && !applied); return; }        /* nothing before there is sound */
    if (done < 1) { done = 1; vol_sounding = 1; }
    if (at / 2000 != speed) {
        speed = at / 2000;
        unsigned mine = applied;
        stock_gain = (unsigned char)(speed % 5);
        stock_apply();
        if (at > 12000 && at < 20000) assert(mine == speed - 1 + 10);       /* our 10 steps, and else only the application itself */
    }
    if (at > 3000 && done < 2) { done = 2; assert(stock_step == 12); aud_dial_n += 8; }
    if (at > 5000 && at < 20000) assert(stock_step == 20);
    if (at > 20000 && done < 3) { done = 3; parking_display = 1; }
    if (done == 3 && at > 21000 && at < 25000) { unsigned char s = (unsigned char)(at < 21500 ? 9 : 5); if (stock_step != s) { stock_step = s; stock_apply(); } }
    if (at > 24000 && at < 25000) assert(stock_step == 5);                  /* reverse: the radio's own lower volume is left alone */
    if (at > 25000 && done < 4) { done = 4; parking_display = 0; stock_step = 7; }
    if (at > 25100 && done < 5) { done = 5; assert(stock_step == 7); stock_step = 10; stock_apply(); jumps = 0; }
    if (at > 25200 && at < 25300) assert(stock_step == 10);                 /* it may finish first */
    if (at > 26500 && at < 30000) assert(stock_step == 20 && !jumps);
    if (at > 30000 && done < 6) { done = 6; vol_call = 1; }
    if (at > 31000 && done < 7) { done = 7; assert(stock_step == 16); aud_dial_n -= 40; }
    if (at > 33000 && done < 8) { done = 8; assert(stock_step == 0); vol_call = 0; }
    if (at > 35000 && done < 9) { done = 9; assert(stock_step == 20); aud_dial_n += 60; }
    if (at > 37000) assert(stock_step == 30 && !jumps);
}
static void volume_other(unsigned at) { vol_sounding = 1; if (at > 1000) aud_dial_n += 1; }
int main(void)
{
    aud_on = 1;
    tone(8000, 4);
    tone(16000, 16);

    no_bus = 1;
    run(20000, nothing);
    assert(!dsp_n && !fragments);
    no_bus = 0;
    puts("PASS nothing is sent to the sound chip when the original application did not start it");

    /* The phone's clock is 740 millionths fast. Without the correction the ring overflows after about 45 minutes. */
    ap_audio_boundary(0);
    phone_format = 0x4000; packet_frames = 384; drift = 740e-6;
    run(2 * 3600 * 1000, drive);
    printf("two hours of music: at most %u ms waiting, %u packets lost, largest step %u\n", max_backlog / RATE, aud_drop, max_step);
    assert(!aud_drop && !aud_skip && !starved_ms);
    assert(max_backlog <= 7 * FRAGMENT + 16384);
    printf("%u cuts, %u steps\n", stat_cuts, big_steps);
    assert(max_step <= 8000 && big_steps <= 1);   /* one step where the music begins, none where the clocks are evened out */
    assert(stat_cuts > 50 && stat_cuts < 800);
    check_dsp(0, "0d006a000027");
    check_dsp(1, "0d006a000070");
    check_dsp(2, "0d102c00e500");
    assert(dsp_n == 3);
    puts("PASS two hours of music with drifting clocks: nothing lost, nothing starved, only the expected writes to the sound chip");

    drift = 740e-6;
    run(700000, evening);
    assert(!aud_drop && !aud_skip && silent == 6);
    printf("speech in a call after music: at most %u ms late\n", late_call);
    assert(late_call < 1000);
    puts("PASS ten minutes of call sound, and silence instead of a repeated ring afterwards");
    phone_format = 0x4000; packet_frames = 384; stat_player_stalls = 0;
    run(60000, pauses);
    puts("PASS a network pause of 902 ms is not heard, one of 2 s becomes silence and not a repeated ring");

    run(60000, between);
    puts("PASS music, call, music: no repeated ring in between, and no old music in front of the call");
    plan = volume_drive; began = ms_now; until = 40000; quit = 0; vol_sounding = vol_call = 0; phone_on = playing = 0;
    stock_step = 10; applied = 0; last_level = 30;
    volume_task();
    assert(stock_step == 10 && top_step == 30);
    stock_known = 0; applied = 0;
    plan = volume_other; began = ms_now; until = 5000; quit = 0; vol_sounding = 0;
    volume_task();
    assert(!applied && stock_step == 10);
    puts("PASS volume: up to the radio's limit, no fight with the speed correction, reverse left alone, own step in calls, given back at the end, unknown firmware untouched");
    return 0;
}
