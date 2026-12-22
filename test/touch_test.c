/* Touch queue, SRC key and front panel messages against a busy and reconnecting phone. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#define NOTE(...) ((void)0)
static struct { unsigned ev_up, ev_generation; } ap;
static unsigned touch_pending, touch_sent_at, touch_recent;
static unsigned clock_ms, busy, n, events[128], actions[32], num;
static int quit, hz = 500, aud_dial_n, any_position, last_x, last_y;
static const unsigned char (*script)[12];
static unsigned script_n;
static unsigned now_ms(void) { return clock_ms; }
static void taskLock(void) {}
static void taskUnlock(void) {}
static int taskDelay(int t) { clock_ms += 2 * t; return 0; }
static int panel_open(const char *name, int a, int b) { (void)a; (void)b; return strcmp(name, "/DevKbd") ? -1 : 3; }
static int panel_close(int fd) { (void)fd; return 0; }
static int panel_read(int fd, void *to, unsigned size) { (void)fd; (void)size; assert(script_n); --script_n; memcpy(to, *script++, 12); return 0; }
#define open panel_open
#define close panel_close
#define read panel_read
static unsigned ap_send_siri(unsigned pressed) {
    if (busy) return 0;
    actions[num++] = pressed;
    return num;
}
static unsigned ap_send_command(const char *type, int t, int x, int y, int down) {
    assert(t && !type && (any_position || x == y) && n < 128);
    if (busy) return 0;
    last_x = x; last_y = y;
    events[n++] = x * 2 + down;
    return n;
}
#include "../src/touch.inc"

/* The front panel's own messages, through the real input task. */
static void panel(void) {
    static const unsigned char messages[][12] = {
        { 0, 0x60, 1, 0x21 }, { 0, 0x60, 1, 0x21 }, { 0, 0x68, 1, 0x01 }, { 0, 0x60, 1, 0x05 },
        { 0, 0x80, 7, 0x19, 0x02, 0x58, 0, 0, 0, 0x80 }, { 0, 0x80, 7, 0x19, 0x02, 0x58, 0, 0, 0, 0 },
        { 0, 0x00, 1, 6 }, { 0, 0x00, 1, 1 } };
    script = messages;
    script_n = sizeof messages / sizeof *messages;
    any_position = 1;
    n = 0;
    input_task();
    touch_drain();
    assert(aud_dial_n == 1 && quit && n == 2 && last_x == 400 && last_y == 120);
    puts("PASS front panel: dial steps, touch coordinates, MENU leaves");
}
int main(void) {
    touch_push(1, 1, 1);
    assert(!touch_w);
    ap.ev_generation = ap.ev_up = 1;
    busy = 1;
    touch_push(1, 10, 10);
    for (unsigned i = 11; i <= 20; ++i) touch_push(1, i, i);
    touch_push(0, 20, 20);
    touch_push(1, 8, 8);
    touch_push(0, 8, 8);
    touch_drain();
    assert(!touch_r && !n);
    busy = 0;
    clock_ms = 24;
    touch_drain();
    assert(n == 5);
    assert(events[0] == 21 && events[1] == 41 && events[2] == 40);
    assert(events[3] == 17 && events[4] == 16);
    for (unsigned i = 0; i < 80; ++i) touch_push(1, i, i);
    touch_push(0, 79, 79);
    assert(touch_w - touch_r == 32);
    touch_drain();
    assert(n == 8 && events[7] == 158 && touch_w == touch_r);
    touch_push(1, 40, 40);
    ++ap.ev_generation;
    touch_drain();
    assert(n == 8);
    touch_push(0, 40, 40);
    touch_push(1, 9, 9);
    touch_push(0, 9, 9);
    touch_drain();
    assert(n == 10 && events[8] == 19 && events[9] == 18);
    siri_src(6); siri_src(6); siri_src(6); siri_src(10);
    touch_drain();
    assert(num == 2 && actions[0] && !actions[1]);
    wheel_src(1); touch_drain();
    clock_ms += 700; wheel_src(6); touch_drain();
    clock_ms += 400; wheel_src(6); touch_drain();
    assert(num == 3 && actions[2]);
    clock_ms += 1000; touch_drain();
    assert(num == 4 && !actions[3]);
    wheel_src(6); wheel_src(10); touch_drain();
    assert(num == 6 && actions[4] && !actions[5]);
    siri_src(1); clock_ms += 700; siri_src(6); touch_drain();
    clock_ms += 1400; touch_drain();
    assert(num == 7 && actions[6]);
    clock_ms += 200; touch_drain();
    assert(num == 8 && !actions[7]);
    wheel_src(1); wheel_src(6); wheel_src(3); wheel_src(7); wheel_src(10);
    touch_drain();
    assert(num == 10 && actions[8] && !actions[9]);
    siri_src(1); wheel_src(1); siri_src(2); touch_drain();
    assert(num == 13 && actions[10] && !actions[11] && actions[12]);
    wheel_src(2); touch_drain();
    assert(num == 14 && !actions[13]);
    panel();
    puts("PASS front SRC timeout, wheel takeover and delayed front release");
    puts("PASS wheel SRC hold, missing release, explicit release");
    puts("PASS busy send retry, ordered taps, move coalescing, full queue release, reconnect and SRC 6/10");
    return 0;
}
