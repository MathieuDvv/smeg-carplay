/* SMEG CarPlay: wired CarPlay for the Peugeot/Citroen SMEG+ head unit, started from a USB key.
 *
 * This is a relocatable VxWorks module. The original start-up doctor loads it into RAM from the key (docs/boot.md), while the
 * original application keeps running next to it. Nothing is patched and this module never writes to internal flash: pull the
 * key, restart, and the car is as it was.
 *
 * The module is one compilation unit. Each .inc file is one topic and can be read alone; they are included in the order in
 * which they need each other. docs/architecture.md has the map.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include "vxworks.h"
#include "font.h"
#include "version.h"

enum { W = 800, H = 480 };
#define ROOT "/bd0"                    /* the USB key */

#include "log.inc"
#include "display.inc"
#include "usbmux.inc"
#include "lockdown.inc"
#include "iap2.inc"
#include "session.inc"

unsigned long long __umoddi3(unsigned long long a, unsigned long long b)
{
    unsigned long long r = 0; if (!b) return a;
    for (int i = 63; i >= 0; --i) { r = (r << 1) | ((a >> i) & 1); if (r >= b) r -= b; }
    return r;
}

/* What the AirPlay receiver (airplay.inc) needs from its host. */
extern int cpnet_udp_send(int idx, const unsigned char *b, unsigned n);
#define APLOG(...) NOTE(__VA_ARGS__)
static void ap_rand(unsigned char *b, unsigned n) { RAND_bytes(b, (int)n); }
static unsigned ap_now_ms(void) { return now_ms(); }
extern int cpnet_send(int i, const unsigned char *b, unsigned n);
extern int cpnet_close(int i);
extern int cpnet_event_send(const unsigned char *b, unsigned n);
static int ap_event_send(const unsigned char *b, unsigned n) { return cpnet_event_send(b, n); }
static void ap_tcp_send(int i, const unsigned char *b, unsigned n) { int r = cpnet_send(i, b, n); if (r) NOTE("airplay: tcp send on %d failed rc=%d", i, r); }
static void ap_tcp_close(int i) { cpnet_close(i); }
static void ap_udp_send(int i, const unsigned char *b, unsigned n) { cpnet_udp_send(i, b, n); }
static void ap_save_pairing(const char *id, const unsigned char *ltpk)
{
    char blob[80]; unsigned il = 0; while (id[il] && il < 40) ++il;
    blob[0] = (char)il; for (unsigned i = 0; i < il; ++i) blob[1 + i] = id[i]; for (unsigned i = 0; i < 32; ++i) blob[1 + il + i] = (char)ltpk[i];
    save_request(1, ROOT "/CPAIR/CTRL.BIN", blob, 1 + il + 32);
}

#include "video.inc"
#ifdef AVC_SELFTEST
#include "selftest.inc"
#endif
#include "audio.inc"
#include "airplay.inc"
#include "touch.inc"
int cp_video_held(void) { return ap.vhold; }
int ap_video_held_now(void) { return ap.vhold; }
void ap_video_pump(void) { if (ap.vhold) ap_video_rx(0, 0); }
#include "mic.inc"
#include "ncm.inc"
#include "usb.inc"
#include "mfi.inc"
#include "volume.inc"
#include "player.inc"
#include "parking.inc"
#include "screen.inc"
#include "health.inc"

static int claim_task(void) { for (;;) taskDelay(1000); return 0; }

static void start_task(char *name, int priority, int stack, int (*task)(void))
{
    if (taskSpawn(name, priority, 0, stack, (FUNCPTR)task, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) == -1) NOTE("cannot start %s", name);
}

/* The original launcher calls the module twice. The first call leaves a sleeping task behind as a mark for the second. */
int carplayStart(void)
{
    taskLock();
    if (taskNameToId("tCarClaim") != -1) {
        taskUnlock();
        NOTE("already running, second launch ignored");
        return 0;
    }
    start_task("tCarClaim", 250, 2048, claim_task);
    taskUnlock();
    hz = sysClkRateGet();
    if (hz <= 0) { NOTE("bad clock rate"); return -1; }
    t0 = tickGet();
    NOTE("SMEG CarPlay " VERSION);
    load_pair_files();
    parking_probe_init();
    display_init();
    fb = pixels[back];
    draw_startup(&startup_init, 0);
    display_flip(descriptor[back]);
    NOTE("started hz=%d state=%s", hz, state_name[state]);
    /* VxWorks: a lower number is more urgent. */
    start_task("tCarKeys", 80, 8192, input_task);
    start_task("tCarHealth", 90, 8192, health_task);
    start_task("tCarUsb", 100, 65536, usb_task);
    start_task("tCarChip", 110, 8192, chip_task);
    start_task("tCarMic", 95, 16384, mic_task);      /* ahead of the player: the capture ring turns over in 42 ms */
    start_task("tCarAudio", 96, 16384, audio_task);    /* sound goes ahead of the original application drawing its screens */
    start_task("tCarVolume", 97, 16384, volume_task);
    start_task("tCarUi", 120, 32768, ui_task);
    start_task("tCarVid", 125, 196608, vid_task);
    start_task("tCarFile", 140, 8192, file_task);
#ifdef AVC_SELFTEST
    start_task("tCarSelf", 140, 196608, self_task);
#endif
    return 0;
}
