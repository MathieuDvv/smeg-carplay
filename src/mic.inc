/* The microphone for Siri and calls (docs/microphone.md).
 * Capture on the separate R8 microphone input. No playback clock or DSP
 * changes. The driver owns the entire DMA ring from read until close. */
extern int cpnet_mic_send(unsigned short, const unsigned char *, unsigned);

enum { MIC_BLOCK = 1024, MIC_BLOCKS = 8, MIC_QUEUE = 8, MIC_LIMIT_MS = 30000 };
typedef struct {
    unsigned epoch, seq, at;
    unsigned char pcm[MIC_PCM];
} MicFrame;
static MicFrame mic_frames[MIC_QUEUE];
static volatile unsigned mic_w, mic_r, mic_done;
static volatile int mic_busy;
static unsigned mic_send_noted;
static unsigned mic_next_seq, mic_next_at;       /* where the next capture of the same call continues, and when the last packet was made */

/* A call lasts as long as the phone keeps sending its sound. The differences are signed on purpose: the network task can
 * store a newer time between our two reads, and an unsigned difference would then look like a call that ended long ago. */
static int mic_expired(void)
{
    unsigned now = now_ms();
    return mic_call ? (int)(now - mic_rx_ms) >= 5000 : (int)(now - mic_start_ms) >= MIC_LIMIT_MS;
}
/* Network task only. Do not retain latency or samples across speech requests. */
static void mic_pump(void)
{
    unsigned epoch = mic_epoch;
    if (!epoch) return;
    if (quit || !ap.enc || !ap.ev_up || !ap.speech.type || mic_done == epoch ||
        (!mic_call && mic_expired()) || mic_errors >= (mic_call ? 250u : 8u)) {
        mic_stop();
        return;
    }
    while (mic_r != mic_w) {
        MicFrame *f = &mic_frames[mic_r % MIC_QUEUE];
        int send = f->epoch == epoch && now_ms() - f->at <= 60;
        unsigned char pkt[MIC_PACKET];
        if (!send && f->epoch == epoch) ++mic_stale;
        if (send && mic_call) echo_suppress(f->pcm);
        if (send) mic_packet(pkt, f->pcm, f->seq, f->seq * mic_samples);
        crypto_wipe(f->pcm, sizeof f->pcm);
        ++mic_r;
        if (send) {
            int rc = cpnet_mic_send((unsigned short)mic_port, pkt, 36 + 2 * mic_samples);
            unsigned now = now_ms();
            if (rc) {
                if (!mic_errors++ && !mic_send_noted++) NOTE("mic: UDP send failed rc=%d", rc);
            } else {
                if (!mic_sent) mic_first_ms = now - mic_start_ms;
                else if (now - mic_last_ms > mic_max_gap) mic_max_gap = now - mic_last_ms;
                mic_last_ms = now;
                ++mic_sent;
                mic_errors = 0;               /* only failures in a row count */
            }
            break;
        }
    }
}

/* Infer the incoming S16 word clock from completions. Average adjacent
 * slots for stereo and box-filter downsampling. Do not program the clock. */
static unsigned mic_word_rate(unsigned observed)
{
    static const unsigned rates[] = { 8000, 16000, 24000, 32000, 44100, 48000, 88200, 96000 };
    unsigned best = 0, delta = ~0u;
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; ++i) {
        unsigned r = rates[i], d = observed > r ? observed - r : r - observed;
        if (d < delta) { best = r; delta = d; }
    }
    return delta <= best / 8 ? best : 0;
}
typedef struct {
    unsigned rate, phase, count, used, seq, peak;
    int sum;
    unsigned samples, output_rate, slot, level[2], switches, clipped, out_peak, active, drops;
    int previous[2];
    unsigned char pcm[MIC_PCM];
} MicConvert;
static void mic_convert(MicConvert *c, const unsigned char *src, unsigned epoch)
{
    /* The input carries two 48 kHz slots. Mixing both blindly can
     * halve a single live mic or cancel opposite-polarity channels.
     * Track AC level with hysteresis, then decimate the selected slot. */
    unsigned stride = c->rate == 96000 ? 4 : 2;
    if (stride == 4) {
        unsigned ac[2] = { 0, 0 };
        for (unsigned i = 0; i < MIC_BLOCK; i += 4) {
            for (unsigned k = 0; k < 2; ++k) {
                const unsigned char *p = src + i + 2 * k;
                int v = (short)((unsigned)p[0] << 8 | p[1]);
                int d = v - c->previous[k];
                ac[k] += (unsigned)(d < 0 ? -d : d);
                c->previous[k] = v;
            }
        }
        for (unsigned k = 0; k < 2; ++k)
            c->level[k] = c->level[k] - c->level[k] / 16 + ac[k] / 256;
        if (c->level[c->slot ^ 1] > 2 * c->level[c->slot] + 8) {
            c->slot ^= 1;
            ++c->switches;
        }
    }
    unsigned rate = stride == 4 ? 48000 : c->rate;
    for (unsigned i = stride == 4 ? 2 * c->slot : 0; i < MIC_BLOCK; i += stride) {
        int sample = (short)((unsigned)src[i] << 8 | src[i + 1]);
        unsigned amp = sample < 0 ? (unsigned)-sample : (unsigned)sample;
        if (amp > c->peak) c->peak = amp;
        c->sum += sample;
        ++c->count;
        unsigned samples = c->samples ? c->samples : MIC_SAMPLES;
        c->phase += c->output_rate ? c->output_rate : 24000;
        if (c->phase < rate) continue;
        int scaled = 3 * c->sum / (int)c->count;
        if (scaled > 32767) { scaled = 32767; ++c->clipped; }
        if (scaled < -32768) { scaled = -32768; ++c->clipped; }
        unsigned magnitude = (unsigned)(scaled < 0 ? -scaled : scaled);
        if (magnitude > c->out_peak) c->out_peak = magnitude;
        if (magnitude > 256) ++c->active;
        unsigned v = (unsigned)scaled;
        c->sum = 0;
        c->count = 0;
        do {
            c->phase -= rate;
            c->pcm[c->used++] = (unsigned char)(v >> 8);
            c->pcm[c->used++] = (unsigned char)v;
            if (c->used == samples * 2) {
                if (mic_w - mic_r < MIC_QUEUE && mic_epoch == epoch) {
                    MicFrame *f = &mic_frames[mic_w % MIC_QUEUE];
                    f->epoch = epoch; f->at = now_ms(); f->seq = c->seq;
                    memcpy(f->pcm, c->pcm, samples * 2);
                    __asm__ volatile("" ::: "memory");
                    ++mic_w;
                } else ++c->drops;
                ++c->seq;
                c->used = 0;
            }
        } while (c->phase >= rate);
    }
}
/* One run of the capture device. Returns 0 when the request ended, -1 after a driver problem, -2 if the device would not close. */
static int mic_capture(unsigned epoch)
{
    unsigned char *ring = cacheDmaMalloc(MIC_BLOCK * MIC_BLOCKS);
    if (!ring) { NOTE("mic: DMA allocation failed"); return -1; }
    int fd = open("/i2s3", 0, 0);
    if (fd < 0) { NOTE("mic: open failed errno=0x%x", errnoGet()); cacheDmaFree(ring); return -1; }
    /* Start immediately at the measured clock instead of discarding
     * the first 120 ms of every utterance while counting completions. */
    MicConvert c = { .rate = 96000, .samples = mic_samples, .output_rate = mic_rate, .seq = mic_next_seq };
    unsigned first_seq = c.seq, seen_at = now_ms();
    int calibrated = 0;
    unsigned blocks = 0, first = 0, last = 0, gaps = 0, lost = 0;
    unsigned duplicates = 0, repeats = 0, burst = 0;
    int rc = ioctl(fd, 0x3ef, MIC_BLOCK);
    if (!rc) rc = ioctl(fd, 0x3f6, 1);
    if (!rc && mic_epoch == epoch && !quit) {
        rc = read(fd, ring, MIC_BLOCK * MIC_BLOCKS);
        while (rc >= 0 && !quit && mic_epoch == epoch && !mic_expired()) {
            unsigned index = 0;
            rc = ioctl(fd, 0x3e8, &index);
            if (rc < 0 || !index || index > MIC_BLOCKS) {
                NOTE("mic: completion failed rc=%d index=%u", rc, index);
                rc = -1;
                break;
            }
            if (quit || mic_epoch != epoch) break;
            /* The ring holds 42 ms. After a longer pause nobody can tell how much is missing: start again at the right time. */
            if (mic_call && last && now_ms() - seen_at > 100) {
                NOTE("mic: the capture stood still for %u ms", now_ms() - seen_at);
                rc = -1;
                break;
            }
            /* Playback priming can queue two completions before
             * ioctl reads the latest index (6,8,8 or 7,1,1). Consume the
             * stale wakeup without reading that buffer twice. Bound a stuck
             * driver even if the completion ioctl returns immediately. */
            if (index == last) {
                ++duplicates;
                if (++repeats > 4) { NOTE("mic: stalled at block %u", index); rc = -1; break; }
                continue;
            }
            repeats = 0;
            if (last && index != last % MIC_BLOCKS + 1) {
                /* A late completion can skip a block.
                 * Only read the current completed block. Never revisit DMA
                 * memory in flight or treat repeated indices as new data. */
                unsigned missed = (index + MIC_BLOCKS - last - 1) % MIC_BLOCKS;
                if (gaps++ < 3) NOTE("mic: ring gap %u to %u, skipped %u", last, index, missed);
                if (missed > 3 || ++burst > 4) { rc = -1; break; }
                lost += missed;
                c.sum = 0;
                c.count = 0;
            } else burst = 0;
            last = index;
            seen_at = now_ms();
            if (!blocks++) first = seen_at;
            unsigned elapsed = now_ms() - first;
            if (!calibrated && (elapsed >= 120 || blocks >= 64)) {
                calibrated = 1;
                unsigned measured = elapsed ? (blocks + lost - 1) * (MIC_BLOCK / 2) * 1000 / elapsed : 0;
                c.rate = mic_word_rate(measured);
                NOTE("mic: measured %u S16 words/s, using %u", measured, c.rate);
                if (!c.rate) { rc = -1; break; }
            }
            mic_convert(&c, ring + (index - 1) * MIC_BLOCK, epoch);
        }
    }
    /* StopBM runs in the close callback. Never release a live DMA buffer. */
    int closed = close(fd);
    if (!closed) {
        crypto_wipe(ring, MIC_BLOCK * MIC_BLOCKS);
        cacheDmaFree(ring);
    }
    if (c.seq != first_seq) mic_next_at = seen_at;
    mic_next_seq = c.seq;
    NOTE("mic: %u blocks, peak %u, %u packets made, rc=%d close=%d", blocks, c.peak, c.seq - first_seq, rc, closed);
    NOTE("mic: slot %u changes %u, output peak %u, active samples %u, clips %u, drops %u",
         c.slot, c.switches, c.out_peak, c.active, c.clipped, c.drops);
    crypto_wipe(&c, sizeof c);
    if (gaps || duplicates) NOTE("mic: %u gaps, %u missed blocks, %u duplicate wakeups ignored", gaps, lost, duplicates);
    return closed ? -2 : rc < 0 ? -1 : 0;
}
/* Packets lost while the device was closed still count: the phone sees a short loss, not a jump back in time. */
static void mic_resume_at(void)
{
    unsigned now = now_ms();
    if (mic_next_at) { mic_next_seq += (now - mic_next_at) / mic_frame_ms; mic_next_at = now; }
}
static int mic_task(void)
{
    NOTE("mic: ready for Siri and calls");
    while (!quit) {
        unsigned epoch = mic_epoch;
        if (!epoch || epoch == mic_done) { taskDelay(hz / 50 + 1); continue; }
        mic_busy = 1;
        mic_next_seq = mic_next_at = mic_send_noted = 0;
        int rc = 0;
        for (int tries = 0; !quit && mic_epoch == epoch; ) {
            unsigned began = now_ms();
            rc = mic_capture(epoch);
            if (rc == -2 || !mic_call || quit || mic_epoch != epoch) break;
            /* A call must survive a hiccup of the device or of the whole unit. Siri does not retry: a late answer is useless. */
            if (rc == 0) {                                      /* the phone's sound stopped for 5 s: stay closed until it is back */
                NOTE("mic: call is quiet, microphone closed until it resumes");
                while (!quit && mic_epoch == epoch && mic_expired()) taskDelay(hz / 20 + 1);
                tries = 0;
            } else {
                if (now_ms() - began >= 10000) tries = 0;
                if (++tries > 5) { NOTE("mic: giving up on this call after 5 restarts"); break; }
                NOTE("mic: capture ended during a call, restart %d", tries);
                taskDelay(hz / 10 * tries);
            }
            mic_resume_at();
        }
        mic_done = epoch;
        mic_busy = 0;
        if (rc == -2) {      /* the device may still own its buffer: never touch it again before a restart */
            mic_enabled = 0;
            NOTE("mic: disabled until next boot");
            break;
        }
    }
    return 0;
}
