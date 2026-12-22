/* Startup screens, and the way back to the original system. */
typedef struct {
    unsigned x, y, width, height;
    const unsigned char *pixels;
} StartupArt;
#include "startup_screens.h"
static const StartupArt *startup_buffer_art[2];

static void draw_startup(const StartupArt *art, unsigned phase)
{
    if (startup_buffer_art[back] != art) {
        fill_rect(0, 0, W, H, rgb(0, 0, 0));
        for (unsigned y = 0; y < art->height; ++y) {
            uint32_t *dst = fb + (art->y + y) * W + art->x;
            const unsigned char *src = art->pixels + y * art->width;
            for (unsigned x = 0; x < art->width; ++x) dst[x] = rgb(src[x], src[x], src[x]);
        }
        startup_buffer_art[back] = art;
    }
    const char *step = state == ST_ERROR ? "Connection error. Press MENU, then try again." :
        !pair_loaded ? "Reading USB key" :
        state == ST_WAITING ? (art == &startup_plug ? "Waiting for iPhone" : "Starting CarPlay") :
        state != ST_SELECTED ? "Connecting to iPhone" :
        !ncm_go ? "Checking iPhone connection" :
        !ap.ev_up ? "Opening CarPlay session" : "Waiting for first picture";
    fill_rect(0, H - 45, W, 34, rgb(0, 0, 0));
    text_center(&font_small, H - 40, step, rgb(200, 200, 200));
    enum { LEFT = 64, RIGHT = W - 64, LENGTH = 112 };
    int x = LEFT - LENGTH + (int)(phase % 40) * (RIGHT - LEFT + LENGTH) / 39;
    fill_rect(LEFT, H - 7, RIGHT - LEFT, 3, rgb(36, 36, 36));
    int lo = x < LEFT ? LEFT : x, hi = x + LENGTH > RIGHT ? RIGHT : x + LENGTH;
    if (hi > lo) fill_rect(lo, H - 7, hi - lo, 3, rgb(244, 244, 244));
}

static int ui_task(void)
{
    unsigned last_phase = ~0u;
    int last_state = -1;
    int key_was = 1;
    unsigned long next_poll = 0, next_parking_poll = 0, removed_at = 0, empty_since = 0;
    while (!quit) {
        unsigned long now = tickGet() - t0;
        unsigned phase = (unsigned)(now * 20 / (unsigned long)hz);
        if (parking_ram_top && now >= next_parking_poll) {
            next_parking_poll = now + (unsigned long)hz / 10 + 1;
            parking_probe();
        }
        int screen_state = state;
        taskLock();
        ui_drawing = !video_on && (screen_state != last_state || phase != last_phase);
        if (ui_drawing) vid_prev_ok = 0;
        taskUnlock();
        if (ui_drawing) {
            fb = pixels[back];
            const StartupArt *art = screen_state == ST_WAITING && phase >= 12 ? &startup_plug : &startup_init;
            draw_startup(art, phase);
            display_flip(descriptor[back]);
            last_phase = phase; last_state = screen_state;
            ui_drawing = 0;
        }
        if (now >= next_poll) {
            next_poll = now + (unsigned long)hz / 2;
            int k = (!key_was && video_on && pair_loaded) ? 0 : key_present();
            if (key_was && !k) { removed_at = now; NOTE("key removed. Nothing on the USB bus for 120 s returns to stock, a phone keeps this mode"); }
            key_absent = !k;
            key_was = k;
            if (k && !pair_loaded) load_pair_files();      /* the key came back after the module started */
            /* Way back with no key press: key pulled and the bus empty for 120 s. A phone on the port keeps the mode alive. */
            if (!k && removed_at) {
                if (bus_count == 0 && tickGet() - phone_act > (unsigned long)hz * 30) { if (!empty_since) empty_since = now; }
                else empty_since = 0;
                if (empty_since && now - empty_since >= (unsigned long)hz * 120) { NOTE("key out and bus empty for 120 s, returning to stock"); quit = 1; }
            }
        }
        taskDelay(hz / 20 ? hz / 20 : 1);
    }
    for (int i = 0; mic_busy && i < hz * 2; ++i) taskDelay(1);
    NOTE("rebooting through the kernel reboot(0)");
    taskDelay(hz / 2);
    reboot(0);
    return 0;
}
