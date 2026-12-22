/* Touch, the SRC key (Siri) and the keys of the front panel (docs/touch-and-keys.md). */
/* touch: the input task queues events, the network task (the only one that may use lwIP) sends them as HID reports */
typedef struct { unsigned short x, y; unsigned char down, move; unsigned generation; } TouchEv;
static TouchEv touchq[32];
static volatile unsigned touch_w, touch_r;
static void touch_push(int down, int x, int y)
{
    static unsigned generation, held;
    if (generation != ap.ev_generation) {
        held = 0;
        generation = ap.ev_generation;
        touch_r = touch_w;
    }
    if (!ap.ev_up || (!down && !held)) return;
    /* Single high-priority producer. Reserve a slot for each release. */
    unsigned queued = touch_w - touch_r;
    if (down && queued >= 31) return;
    touch_recent = now_ms();
    TouchEv e = { (unsigned short)x, (unsigned short)y, (unsigned char)down,
                  (unsigned char)(down && held), generation };
    touchq[touch_w % 32] = e;
    ++touch_w;
    held = down;
}
/* Reserve room for a release whenever a Siri button press is queued. */
static volatile unsigned char siri_q[8];
static volatile unsigned siri_w, siri_r;
static unsigned siri_down, siri_generation, siri_press_at;
static unsigned wheel_active, siri_last;
static void siri_sync(void)
{
    if (siri_generation == ap.ev_generation) return;
    siri_generation = ap.ev_generation;
    siri_r = siri_w;
    wheel_active = siri_down = 0;
}
/* Both SRC sources can lose their release event. Keep ownership until
 * release, inactivity or a distinct new press. Ignore late releases from
 * the other key and reserve one queue slot for every accepted down. */
static void siri_release(void)
{
    wheel_active = siri_down = 0;
    siri_q[siri_w++ % sizeof siri_q] = 0;
}
static void siri_key(unsigned state, unsigned wheel)
{
    taskLock();
    siri_sync();
    unsigned now = now_ms();
    if (siri_down && (state == 1 || state == 6) &&
        (wheel != wheel_active || (state == 1 && now - siri_press_at >= 500)))
        siri_release();
    if (siri_down && wheel == wheel_active) {
        if (state == 2 || state == 10) siri_release();
        else if (state == 1 || state == 6 || state == 3 || state == 7) siri_last = now;
    } else if (ap.ev_up && (state == 1 || state == 6) && siri_w - siri_r <= sizeof siri_q - 2) {
        siri_last = siri_press_at = now;
        siri_down = 1;
        wheel_active = wheel;
        siri_q[siri_w++ % sizeof siri_q] = 1;
    }
    taskUnlock();
}
static void siri_src(unsigned state) { siri_key(state, 0); }
static void wheel_src(unsigned state) { siri_key(state, 1); }
static void touch_drain(void)
{
    taskLock();
    siri_sync();
    if (siri_down && now_ms() - siri_last >= (wheel_active ? 1000u : 1600u)) siri_release();
    taskUnlock();
    while (siri_r != siri_w) {
        unsigned pressed = siri_q[siri_r % sizeof siri_q];
        unsigned cseq = ap_send_siri(pressed);
        if (!cseq) break;
        ++siri_r;
        NOTE("siri: SRC %s, requestSiri cseq=%u", pressed ? "down" : "up", cseq);
    }
    while (touch_r != touch_w) {
        unsigned pos = touch_r, end = touch_w;
        TouchEv e = touchq[pos % 32];
        if (!ap.ev_up || e.generation != ap.ev_generation) { touch_r = end; break; }
        /* Preserve the original down and final up. Collapse only pending moves. */
        while (e.move && pos + 1 != end && touchq[(pos + 1) % 32].move)
            e = touchq[++pos % 32];
        if (!ap_send_command(0, 1, e.x, e.y, e.down)) break;
        touch_r = pos + 1;
        if (e.down && !e.move) {
            touch_sent_at = now_ms();
            touch_pending = 1;
        }
    }
}


/* The front panel's messages arrive through the kernel's /DevKbd: { ?, id, length, payload... }. */
static int input_task(void)
{
    uint8_t m[256];
    int fd = open("/DevKbd", 0, 0);
    NOTE("input /DevKbd fd=%d", fd);
    if (fd < 0) return -1;
    while (!quit) {
        memset(m, 0, 16);
        if (read(fd, m, 249) < 0) { taskDelay(1); continue; }      /* 0 is normal: these messages are in m although read() returns 0 */
        const unsigned id = m[1], len = m[2], status = m[3];
        if (id == 0x80 && len == 7) {
            /* Touch: 12-bit X and Y on an 800-unit square (Y upwards), then the flags; 0x80 means the finger is on the glass. */
            static int was, lx, ly;
            const unsigned char *p = m + 3;
            int x = p[0] << 4 | p[1] >> 4, y = (800 - ((p[1] & 15) << 8 | p[2])) * 480 / 800, down = (p[6] & 0x80) != 0;
            if (x > 799) x = 799;
            if (y < 0) y = 0;
            if (y > 479) y = 479;
            if (down && (!was || x != lx || y != ly)) touch_push(1, x, y);
            else if (!down && was) touch_push(0, lx, ly);
            if (down) { lx = x; ly = y; }
            was = down;
        } else if (len != 1) {
            continue;
        } else if (id == 0x60 || id == 0x68) {                     /* volume dial, one message per step */
            taskLock();
            if (status == 0x21) ++aud_dial_n;
            else if (status == 0x01) --aud_dial_n;
            taskUnlock();
        } else if (id == 0x3e) {                                   /* SRC on the steering wheel */
            wheel_src(status);
        } else if (id == 0x01) {                                   /* SRC on the dashboard: 1 press, 6 held, 2 or 10 release */
            siri_src(status);
        } else if (id == 0x00 && (status == 1 || status == 2)) {   /* MENU is the way back to the original system */
            NOTE("MENU pressed, returning to stock");
            quit = 1;
        }
    }
    close(fd);
    return 0;
}
