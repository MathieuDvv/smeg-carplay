/* Phone audio -> ring (S16 big-endian stereo for the sound driver) -> player task (player.inc). Formats (AirPlay bit numbers): 0x40/0x80 24 kHz mono/stereo, 0x100/0x200 16 kHz, 0x400/0x800 24 kHz, 0x4000/0x8000 48 kHz mono/stereo (44.1 kHz and others are skipped). */
enum { ARING = 524288 };
static unsigned aring_[ARING / 4]; static volatile unsigned ar_w, ar_r; static volatile int aud_on;
static volatile int aud_dial_n;       /* volume dial steps not yet applied */
static int aud_take_dial(void)
{
    if (!aud_dial_n) return 0;
    taskLock();
    int delta = aud_dial_n;
    aud_dial_n = 0;
    taskUnlock();
    return delta;
}
static volatile unsigned aud_drop, aud_skip;   /* packets lost to a full ring, packets of an unknown format */
static int aud_le = -1; static long long le_d[2]; static unsigned le_pk;
/* Only the player advances ar_r, after completing any partial write to the driver. */
static volatile unsigned aud_epoch, aud_cut, aud_call;
/* Six fractional delays, 16-tap Blackman-windowed sinc, cutoff 0.91
 * of Nyquist. Q14 with headroom for interpolation peaks. Use alternate
 * phases for 16 kHz. Only the network task owns the call history. */
static const short call_fir[6][16] = {
    { 0, 9, -49, 151, -343, 618, -924, 1167, 12742, 1167, -924, 618, -343, 151, -49, 9 },
    { 0, 8, -50, 171, -434, 904, -1692, 3523, 12243, -674, -135, 264, -201, 104, -37, 6 },
    { 0, 4, -35, 148, -432, 1025, -2236, 6138, 10822, -1854, 508, -67, -51, 48, -21, 3 },
    { 1, -6, -1, 72, -310, 904, -2346, 8686, 8686, -2346, 904, -310, 72, -1, -6, 1 },
    { 3, -21, 48, -51, -67, 508, -1854, 10822, 6138, -2236, 1025, -432, 148, -35, 4, 0 },
    { 6, -37, 104, -201, 264, -135, -674, 12242, 3524, -1692, 904, -434, 171, -50, 8, 0 }
};
static short call_history[16];
static unsigned call_pos;
static void ap_audio_boundary(int call)
{
    taskLock();
    memset(call_history, 0, sizeof call_history);
    call_pos = 0;
    aud_cut = ar_w;
    aud_call = call;
    ++aud_epoch;
    taskUnlock();
}
static void ap_audio(const unsigned char *b, unsigned n, unsigned sample, unsigned format, int voice)
{
    (void)sample;
    if (!aud_on) return;
    unsigned f = format, ch, up;
    switch (f) { case 4: ch = 1; up = 6; break; case 8: ch = 2; up = 6; break;
                 case 0x10: ch = 1; up = 3; break; case 0x20: ch = 2; up = 3; break;
                 case 0x8000: ch = 2; up = 1; break; case 0x4000: ch = 1; up = 1; break; case 0x800: ch = 2; up = 2; break; case 0x400: ch = 1; up = 2; break;
                 case 0x200: ch = 2; up = 3; break; case 0x100: ch = 1; up = 3; break; case 0x80: ch = 2; up = 2; break; case 0x40: ch = 1; up = 2; break; default: ch = 0; up = 1; }
    if (!ch || n % (2 * ch)) { ++aud_skip; return; }
    /* The Siri LPCM stream uses network byte order. Media keeps its measured byte order. */
    if (!voice && aud_le < 0) {                                       /* real audio is smooth: the byte order that gives the smaller sum of sample-to-sample steps (left channel) is the right one */
        unsigned st = 2 * ch; long long d0 = 0, d1 = 0; int p0 = 0, p1 = 0;
        for (unsigned o = 0; o + st < n && o < 2 * st * 128; o += st) {
            int be = (short)(b[o] << 8 | b[o + 1]), le = (short)(b[o + 1] << 8 | b[o]); if (o) { d0 += be > p0 ? be - p0 : p0 - be; d1 += le > p1 ? le - p1 : p1 - le; } p0 = be; p1 = le; }
        le_d[0] += d0; le_d[1] += d1;
        if (++le_pk < 8) return;
        if (le_d[0] + le_d[1] < 20000 && le_pk < 400) return;           /* silence so far: wait */
        aud_le = le_d[1] < le_d[0]; NOTE("audio: phone PCM is %s-endian (step sums: big %u, little %u after %u packets)", aud_le ? "little" : "big", (unsigned)le_d[0], (unsigned)le_d[1], le_pk);
    }
    unsigned frames = n / (2 * ch), need = frames * up * 4;
    if (ar_w - ar_r + need > ARING) { ++aud_drop; return; }
    unsigned w = ar_w;
    int little = !voice && aud_le;
    if (voice && aud_call && ch == 1 && (up == 6 || up == 3)) {
        for (unsigned i = 0; i < frames; ++i) {
            call_pos = (call_pos + 15) & 15;
            call_history[call_pos] = (short)(b[2*i] << 8 | b[2*i+1]);
            for (unsigned p = 0; p < 6; p += up == 6 ? 1 : 2) {
                int sum = 8192;
                for (unsigned k = 0; k < 16; ++k)
                    sum += call_fir[p][k] * call_history[(call_pos + k) & 15];
                int v = sum >> 14;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                aring_[(w >> 2) & (ARING / 4 - 1)] = ((unsigned)v & 65535u) * 65537u;
                w += 4;
            }
        }
    } else if (ch == 2 && up == 1) {
        const unsigned *src = (const unsigned *)b;
        if (little) for (unsigned i = 0; i < n / 4; ++i) { unsigned x = src[i]; aring_[(w >> 2) & (ARING / 4 - 1)] = ((x & 0x00ff00ffu) << 8) | ((x >> 8) & 0x00ff00ffu); w += 4; }
        else for (unsigned i = 0; i < n / 4; ++i) { aring_[(w >> 2) & (ARING / 4 - 1)] = src[i]; w += 4; }
    } else {
        for (unsigned i = 0; i < frames; ++i) {
            unsigned o = i * 2 * ch; unsigned l = little ? (b[o + 1] << 8 | b[o]) : (b[o] << 8 | b[o + 1]), r = l;
            if (ch == 2) r = little ? (b[o + 3] << 8 | b[o + 2]) : (b[o + 2] << 8 | b[o + 3]);
            for (unsigned u = 0; u < up; ++u) { aring_[(w >> 2) & (ARING / 4 - 1)] = (l & 0xffffu) << 16 | (r & 0xffffu); w += 4; }
        }
    }
    ar_w = w;
}
