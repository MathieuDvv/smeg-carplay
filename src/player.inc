/* Sound out: from the ring (audio.inc) to the head unit's sound driver, and the DSP registers this needs (docs/audio.md).
 *
 * SAFETY. Every byte sent to the sound processor is listed in this file. They were each checked on the real chip. A wrong
 * value can mute the car or send a loud pop to the speakers. Do not add writes by guesswork. */
static int dsp_write(int bus, const unsigned char *bytes, unsigned n)
{
    unsigned char b[8];
    if (n > sizeof b) return -1;
    memcpy(b, bytes, n);
    I2cPkt p = I2C_PKT(0x1c, b, n, 0);
    return write(bus, &p, 28);
}
static int dsp_read16(int bus, unsigned reg, unsigned *v)      /* the data follows the three address bytes */
{
    unsigned char b[8] = { (unsigned char)(reg >> 16), (unsigned char)(reg >> 8), (unsigned char)reg };
    I2cPkt p = I2C_PKT(0x1c, b, 2, 3);
    int rc = read(bus, &p, 28);
    *v = (unsigned)b[3] << 8 | b[4];
    return rc;
}

/* The dial scales the volume the radio had when the module started: 9 steps of 3 dB, from -12 to +12 dB, and never above 0x800,
 * the highest value of the original volume curve. */
enum { VOL_STEPS = 9, VOL_START = 4 };
static unsigned volume_word(unsigned radio, unsigned step)
{
    static const unsigned short q8[VOL_STEPS] = { 64, 90, 128, 181, 256, 362, 512, 724, 1024 };
    unsigned v = (radio * q8[step]) >> 8;
    return v < 8 ? 8 : v > 0x800 ? 0x800 : v;
}

/* Copy up to one fragment out of the ring. Returns how many bytes of the ring that used.
 * The phone's clock and the sound chip's clock differ a little (measured: about 740 millionths), so on a long drive the ring
 * slowly fills up, the sound falls behind and finally packets are lost. When more than `high` is waiting, one frame in 1024 is
 * merged into its neighbour, which nobody hears, until the backlog is gone. */
enum { FRAGMENT = 32768 };
static unsigned player_copy(unsigned *out, unsigned bytes, unsigned r, unsigned available, unsigned high)
{
    unsigned start = r, shorten = bytes == FRAGMENT && available > high;
    for (unsigned i = 0; i < bytes / 4; ++i) {
        unsigned x = aring_[(r >> 2) & (ARING / 4 - 1)];
        r += 4;
        if (shorten && (i & 1023) == 1023) {
            unsigned y = aring_[(r >> 2) & (ARING / 4 - 1)];
            int left = ((short)(x >> 16) + (short)(y >> 16)) / 2, right = ((short)x + (short)y) / 2;
            x = ((unsigned)left & 0xffffu) << 16 | ((unsigned)right & 0xffffu);
            r += 4;
        }
        out[i] = x;
    }
    return r - start;
}

static volatile unsigned stat_player_stalls;
static int player_open(void)
{
    int fd = open("/sound/dsp_mp3cd", 2, 0), rc = -1;
    if (fd < 0) { NOTE("audio: cannot open the sound device, errno 0x%x", errnoGet()); return -1; }
    int format = 0x20, stereo = 1, bits = 16, rate = 48000, fragment = FRAGMENT;
    for (int t = 0; t < 6; ++t) { rc = ioctl(fd, 0x4002, 0); if (!rc) break; taskDelay(hz / 4); }
    int r1 = ioctl(fd, 0x4012, &format), r2 = ioctl(fd, 0x4004, &stereo), r3 = ioctl(fd, 0x4033, &bits);
    int r4 = ioctl(fd, 0x4003, &rate), r5 = ioctl(fd, 0x4008, &fragment);
    NOTE("audio: sound device ready, rc %d %d %d %d %d %d", rc, r1, r2, r3, r4, r5);
    return fd;
}

static int audio_task(void)
{
    /* The audio source select of the original application (its own three writes, in its order). */
    static const unsigned char select[3][6] = {
        { 0x0d, 0x00, 0x6a, 0x00, 0x00, 0x27 }, { 0x0d, 0x00, 0x6a, 0x00, 0x00, 0x70 }, { 0x0d, 0x10, 0x2c, 0x00, 0xe5 } };
    static const unsigned char select_n[3] = { 6, 6, 5 };
    static const unsigned char gain[2][5] = { { 0x0d, 0x10, 0x4f, 0x0f, 0xe0 }, { 0x0d, 0x12, 0xfa, 0x04, 0x02 } };
    static unsigned blk[FRAGMENT / 4];

    while (!pair_loaded && !quit) taskDelay(hz);
    taskDelay(hz * 15);                        /* let the original application finish its own sound start-up */
    if (quit) return 0;
    int bus = open("/i2c0", 2, 0);
    if (bus < 0) {
        /* Only the original application creates this bus. Without it the sound chip was never initialised: leave it alone. */
        NOTE("audio: no /i2c0 (the car was started with the key in): sound stays off");
        return 0;
    }
    for (int i = 0; i < 3; ++i)
        if (dsp_write(bus, select[i], select_n[i]) < 0) { NOTE("audio: source select %d failed, errno 0x%x: sound stays off", i, errnoGet()); close(bus); return 0; }
    int sfd = player_open();
    if (sfd < 0) { close(bus); return 0; }

    unsigned radio = 0, step = VOL_START;
    if (dsp_read16(bus, 0x0d1050, &radio) < 0) radio = 0;
    NOTE("audio: radio volume %03x", radio);

    unsigned offset = 0, used = 0, pending = 0, failures = 0, primed = 0, gain_done = 0, clear_left = 0;
    unsigned last_data = now_ms(), last_w = ar_w, epoch = aud_epoch, call = aud_call;
    ar_r = ar_w;
    aud_on = 1;
    while (!quit) {
        int turn = aud_take_dial();
        if (turn && radio >= 8 && radio <= 0x800) {
            int next = (int)step + turn;
            if (next < 0) next = 0;
            if (next > VOL_STEPS - 1) next = VOL_STEPS - 1;
            if ((unsigned)next != step) {
                step = (unsigned)next;
                unsigned v = volume_word(radio, step);
                unsigned char w[5] = { 0x0d, 0x10, 0x50, (unsigned char)(v >> 8), (unsigned char)v };
                int rc = dsp_write(bus, w, 5);
                NOTE("audio: volume step %u of 8 rc %d", step, rc);
            }
        }
        if (!pending && epoch != aud_epoch) {  /* a call starts or ends: drop what is left of the old sound */
            taskLock();
            ar_r = aud_cut;
            call = aud_call;
            epoch = aud_epoch;
            taskUnlock();
            primed = 0;
            last_data = now_ms();
            NOTE("audio: queue reset, call=%u", call);
        }
        unsigned w = ar_w, available = w - ar_r, now = now_ms();
        if (w != last_w) { last_w = w; last_data = now; }
        int stalled = now - last_data >= 250;
        /* The driver repeats its ring of six fragments when it runs dry. Overwrite it with silence, but give way to new data. */
        unsigned prime = (call ? 2u : 4u) * FRAGMENT;
        int clearing = clear_left && !available && stalled;
        if (!primed && !clearing) {
            if (available < prime && !(available && stalled)) { taskDelay(2); continue; }
            primed = 1;
        }
        if (!gain_done && available >= prime) {
            gain_done = 1;
            int r1 = dsp_write(bus, gain[0], 5), r2 = dsp_write(bus, gain[1], 5);
            NOTE("audio: playing, gain set rc %d %d", r1, r2);
        }
        if (!pending && (clearing || available >= FRAGMENT || (primed && stalled))) {
            /* The driver takes whole fragments: fill up the last one with silence. */
            unsigned bytes = available < FRAGMENT ? available : FRAGMENT;
            used = player_copy(blk, bytes, ar_r, available, prime + (call ? 1u : 2u) * FRAGMENT);
            if (bytes < FRAGMENT) memset((unsigned char *)blk + bytes, 0, FRAGMENT - bytes);
            offset = 0;
            pending = 1;
        }
        if (!pending) { taskDelay(2); continue; }
        unsigned left = FRAGMENT - offset;
        int rc = write(sfd, (unsigned char *)blk + offset, left);
        if (rc != (int)left && ++failures <= 12) NOTE("audio: sound write rc=%d of %u errno=0x%x", rc, left, rc < 0 ? errnoGet() : 0);
        if (rc > 0 && (unsigned)rc <= left) offset += (unsigned)rc;
        if (offset != FRAGMENT) { taskDelay(2); continue; }
        pending = 0;
        if (used) { ar_r += used; clear_left = 6; }
        else {
            if (clear_left) --clear_left;
            if (primed) ++stat_player_stalls;
            primed = 0;
        }
    }
    aud_on = 0;
    close(sfd);
    close(bus);
    return 0;
}
