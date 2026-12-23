/* Sound out: from the ring (audio.inc) to the head unit's sound driver, and the source select of the sound chip (docs/audio.md).
 * The volume is in volume.inc.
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

/* Copy up to one fragment out of the ring. Returns how many bytes of the ring that used.
 * The phone's clock and the sound chip's clock differ a little (measured: about 740 millionths), so on a long drive the ring
 * slowly fills up, the sound falls behind and finally packets are lost. When the driver is full and more than `high` is waiting, 10 to 30 ms are cut out:
 * the piece is chosen so that the waves on both sides match, and the two ends are faded into each other over 10 ms. */
enum { FRAGMENT = 32768, FADE = 480, CUT_MIN = 480, CUT_MAX = 1440 };
static volatile unsigned stat_cuts;
static unsigned ring_at(unsigned r, unsigned frame) { return aring_[((r >> 2) + frame) & (ARING / 4 - 1)]; }
static int ring_mono(unsigned r, unsigned frame) { unsigned x = ring_at(r, frame); return ((short)(x >> 16) + (short)x) >> 4; }
static unsigned best_cut(unsigned r)
{
    unsigned best = CUT_MIN, lowest = ~0u;
    for (unsigned cut = CUT_MIN; cut <= CUT_MAX; cut += 4) {
        unsigned diff = 0;
        for (unsigned i = 0; i < FADE; i += 8) {
            int d = ring_mono(r, i) - ring_mono(r, cut + i);
            diff += (unsigned)(d < 0 ? -d : d);
        }
        if (diff < lowest) { lowest = diff; best = cut; }
    }
    return best;
}
static unsigned player_copy(unsigned *out, unsigned bytes, unsigned r, unsigned available, unsigned high)
{
    unsigned start = r, i = 0;
    if (bytes == FRAGMENT && available > high) {
        unsigned cut = best_cut(r);
        for (; i < FADE; ++i) {
            unsigned x = ring_at(r, i), y = ring_at(r, cut + i);
            int k = (int)i, left = ((short)(x >> 16) * (FADE - k) + (short)(y >> 16) * k) / FADE;
            int right = ((short)x * (FADE - k) + (short)y * k) / FADE;
            out[i] = ((unsigned)left & 0xffffu) << 16 | ((unsigned)right & 0xffffu);
        }
        r += (cut + FADE) * 4;
        ++stat_cuts;
    }
    for (; i < bytes / 4; ++i, r += 4) out[i] = ring_at(r, 0);
    return r - start;
}

static volatile unsigned stat_player_stalls, stat_write_gap;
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
    close(bus);                                /* the volume is a task of its own (volume.inc): the bus can be slow */
    int sfd = player_open();
    if (sfd < 0) return 0;

    unsigned offset = 0, used = 0, pending = 0, failures = 0, primed = 0, full = 0, clear_left = 0, wrote_at = 0, dry_at = 3 * now_ms(), gaps = 0;
    /* dry_at: when the driver will have played everything, in thirds of a millisecond. A fragment is exactly 512 of them. */
    unsigned last_data = now_ms(), last_w = ar_w, epoch = aud_epoch, call = aud_call;
    vol_call = (int)call;
    ar_r = ar_w;
    aud_on = 1;
    while (!quit) {
        if (!pending && epoch != aud_epoch) {  /* a call starts or ends: drop what is left of the old sound */
            taskLock();
            ar_r = aud_cut;
            call = aud_call;
            vol_call = (int)call;
            epoch = aud_epoch;
            taskUnlock();
            primed = 0;
            last_data = now_ms();
            NOTE("audio: queue reset, call=%u", call);
        }
        unsigned w = ar_w, available = w - ar_r, now = now_ms();
        if (w != last_w) { last_w = w; last_data = now; }
        /* Nothing new: the driver still plays what it has. Only when that is nearly used up, silence has to follow. A pause of
         * the network that is shorter than the reserve is not heard. */
        int low = (int)(dry_at - 3 * now) < 3 * 100;
        int stalled = now - last_data >= 250 && low;
        unsigned prime = (call ? 2u : 7u) * FRAGMENT;
        /* The driver repeats its ring of six fragments when it runs dry: after a pause, but also while the reserve is filled
         * again after a call. Overwrite the ring with silence until there is enough to start. */
        int clearing = !primed && clear_left && low && available < prime && !(available && stalled);
        if (!primed && !clearing) {
            if (available < prime && !(available && stalled)) { taskDelay(2); continue; }
            if (call && !low) {
                /* Up to a second of music is still playing. Speech behind it would be that late for the whole call. */
                if (available > prime) ar_r = w - prime;
                taskDelay(2);
                continue;
            }
            primed = 1;
        }
        if (available >= prime) vol_sounding = 1;      /* do not raise the volume before there is something to play */
        if (!pending && (clearing || available >= FRAGMENT || (primed && stalled))) {
            /* The driver takes whole fragments: fill up the last one with silence. */
            unsigned bytes = clearing ? 0 : available < FRAGMENT ? available : FRAGMENT;
            used = player_copy(blk, bytes, ar_r, available, full ? 3 * FRAGMENT : ARING);
            if (bytes < FRAGMENT) memset((unsigned char *)blk + bytes, 0, FRAGMENT - bytes);
            offset = 0;
            pending = 1;
        }
        if (!pending) { taskDelay(2); continue; }
        unsigned left = FRAGMENT - offset, asked = now_ms();
        int rc = write(sfd, (unsigned char *)blk + offset, left);
        if (rc != (int)left && ++failures <= 12) NOTE("audio: sound write rc=%d of %u errno=0x%x", rc, left, rc < 0 ? errnoGet() : 0);
        if (rc > 0 && (unsigned)rc <= left) offset += (unsigned)rc;
        if (offset != FRAGMENT) { taskDelay(2); continue; }
        pending = 0;
        /* A fragment lasts 171 ms and the driver holds six. Much more than that between two writes would be heard. */
        now = now_ms();
        if (used && wrote_at && now - wrote_at > stat_write_gap) stat_write_gap = now - wrote_at;
        int over = (int)(3 * now - dry_at);
        if (used && wrote_at && over > 60 && ++gaps <= 40) NOTE("audio: sound came %d ms too late, %u ms after the last", over / 3, now - wrote_at);
        wrote_at = used ? now : 0;
        dry_at = (over < 0 ? dry_at : 3 * now) + 512;
        /* It holds six. If it made us wait it is full now, which also corrects the small difference between the two clocks. */
        full = now - asked >= 10;
        if (full || (int)(dry_at - 3 * now) > 6 * 512) dry_at = 3 * now + 6 * 512;
        if (used) { ar_r += used; clear_left = 6; }
        else {
            if (clear_left) --clear_left;
            if (primed) ++stat_player_stalls;
            primed = 0;
        }
    }
    aud_on = 0;
    close(sfd);
    return 0;
}
