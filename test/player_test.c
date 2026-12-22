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
static int hz = 500, quit, pair_loaded = 1;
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
#include "../src/player.inc"

/* ---- the simulated driver, chip and phone */
enum { RATE = 192 };                          /* 48 kHz stereo S16, bytes per ms */
static unsigned level, fragments, silent, starved_ms, no_bus, dsp_n, max_backlog, max_step, big_steps, playing;
static unsigned char dsp[64][6];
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
static int sim_read(int fd, void *b, unsigned n)
{
    I2cPkt *p = b;
    assert(fd == 1 && n == 28 && p->addr == 0x38 && p->buf[0] == 0x0d && p->buf[1] == 0x10 && p->buf[2] == 0x50);
    p->buf[3] = 0x01; p->buf[4] = 0x45;       /* the radio's volume */
    return 5;
}
static int sim_write(int fd, const void *b, unsigned n)
{
    if (fd == 1) {
        const I2cPkt *p = b;
        assert(n == 28 && p->addr == 0x38 && !p->stop && p->len <= 6 && dsp_n < 64);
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
static void evening(unsigned at)
{
    static unsigned done;
    if (at > 20000 && done < 1) { done = 1; phone_on = 1; }
    if (at > 40000 && done < 2) { done = 2; aud_dial_n += 3; }
    if (at > 41000 && done < 3) { done = 3; aud_dial_n -= 20; }
    if (at > 42000 && done < 4) { done = 4; aud_dial_n += 20; }
    if (at > 60000 && done < 5) { done = 5; phone_format = 4; packet_frames = 60; ap_audio_boundary(1); max_backlog = 0; }
    if (at > 660000 && done < 6) { done = 6; assert(max_backlog <= 4 * FRAGMENT); phone_on = 0; ap_audio_boundary(0); silent = 0; }
}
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
    assert(max_step <= 8000 && big_steps <= 1);   /* one step where the music begins, none where the clocks are evened out */
    check_dsp(0, "0d006a000027");
    check_dsp(1, "0d006a000070");
    check_dsp(2, "0d102c00e500");
    check_dsp(3, "0d104f0fe000");
    check_dsp(4, "0d12fa040200");
    assert(dsp_n == 5);
    puts("PASS two hours of music with drifting clocks: nothing lost, nothing starved, exactly five writes to the sound chip");

    drift = 740e-6;
    run(700000, evening);
    assert(!aud_drop && !aud_skip && silent == 6);
    check_dsp(5, "0d1050039700");             /* 0x145 + 9 dB */
    check_dsp(6, "0d1050005100");             /* the lowest step, -12 dB */
    check_dsp(7, "0d1050051400");             /* the highest, +12 dB */
    assert(dsp_n == 8);
    assert(volume_word(0x800, 8) == 0x800 && volume_word(8, 0) == 8);
    puts("PASS volume dial, ten minutes of call sound, and silence instead of a repeated ring afterwards");
    return 0;
}
