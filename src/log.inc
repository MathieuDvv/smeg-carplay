/* Shared state, time, and the log. */
static const char *const state_name[] = { "WAITING_FOR_IPHONE", "IPHONE_FOUND", "CARPLAY_REQUEST_SENT", "CARPLAY_CONFIG_SELECTED", "USB_ERROR" };
enum State { ST_WAITING = 0, ST_FOUND, ST_REQUEST, ST_SELECTED, ST_ERROR };
static int hz;                            /* clock ticks per second */
static unsigned long t0;                  /* tick at which the module started */
static volatile int quit;                 /* set once: every task ends and the unit restarts into the original system */
static volatile int state = ST_WAITING;
static volatile unsigned long phone_act;  /* last tick at which a phone session did anything */
static volatile unsigned bus_count = 1;   /* nodes currently on the USB tree */
static int video_fast;                    /* the small, fast picture profile is active (CPAIR/FAST.BIN) */
static volatile int key_absent;
static void *usb_client;                  /* our handle in the stock USB host stack */
static void *apple_node;                  /* the phone, while it is attached */

/* Milliseconds since boot. Split so that the product cannot overflow: tick * 1000 wraps after 2 h 23 min at 500 Hz. */
static unsigned now_ms(void)
{
    unsigned t = (unsigned)tickGet(), h = (unsigned)(hz > 0 ? hz : 1);
    return t / h * 1000 + t % h * 1000 / h;
}

/* Every line goes to the console, to a ring in RAM, and from there to CARPLAY.LOG on the key when it is plugged in. */
enum { LOGN = 2048, LOGW = 120 };         /* a long drive with the key out must still fit in RAM */
static char logbuf[LOGN][LOGW];
static volatile unsigned log_w, log_file_r;
static void note(const char *msg)
{
    unsigned long t = tickGet() - t0;
    int h = hz > 0 ? hz : 1;
    char line[LOGW + 16], cut[LOGW];
    { unsigned i = 0; for (; msg[i] && msg[i] != '\n' && i < LOGW - 12; ++i) cut[i] = msg[i]; cut[i] = 0; }
    sprintf(line, "%3u.%u %s", (unsigned)(t / (unsigned long)h), (unsigned)(t % (unsigned long)h * 10 / (unsigned long)h), cut);
    unsigned n = 0; while (line[n] && line[n] != '\n') ++n; line[n] = 0;
    if (!(video_fast && state == ST_SELECTED)) printf("CARPLAY %s\n", line);
    taskLock();
    { char *d = logbuf[log_w % LOGN]; unsigned i = 0; for (; line[i] && i < LOGW - 1; ++i) d[i] = line[i]; d[i] = 0; log_w = log_w + 1; }
    taskUnlock();
}
#define NOTE(...) do { char b_[400]; sprintf(b_, __VA_ARGS__); note(b_); } while (0)

/* Files to keep on the key. One task does all file access, and it never writes to internal flash. */
typedef struct { const char *path; char buf[2048]; volatile unsigned len, done; } Save;
static Save saves[3];
static void save_request(int slot, const char *path, const char *data, unsigned n)
{
    if (n > sizeof(saves[0].buf)) n = sizeof(saves[0].buf);
    for (unsigned i = 0; i < n; ++i) saves[slot].buf[i] = data[i];
    saves[slot].path = path; saves[slot].done = 0; saves[slot].len = n;   /* len last: the file task reads it first */
}
static int file_task(void)
{
    while (!quit) {
        taskDelay(hz);
        /* Leave saves in RAM while the phone occupies the key port. */
        if (key_absent && state == ST_SELECTED) continue;
        for (int sl = 0; sl < 3; ++sl) {
            Save *sv = &saves[sl];
            if (!sv->len || sv->done) continue;
            int sf = open(sv->path, 2 | 0x200 | 0x400, 0644);
            if (sf < 0) continue;                           /* key gone: try again when it is back */
            int w = write(sf, sv->buf, sv->len); close(sf);
            if (w == (int)sv->len) { sv->done = 1; NOTE("saved %s (%u bytes)", sv->path, sv->len); }
        }
        if (log_file_r == log_w) continue;
        int fd = open(ROOT "/CARPLAY.LOG", 2 | 0x200, 0644);
        if (fd < 0) continue;                               /* key gone or read-only: lines stay in the ring */
        lseek(fd, 0, 2);
        /* Coalesce diagnostic bursts instead of issuing two USB writes per
         * line. Advance the ring only after the whole batch reaches the key. */
        static char batch[4096];
        while (log_file_r != log_w && log_w - log_file_r <= LOGN) {
            unsigned next = log_file_r, used = 0, done = 0;
            while (next != log_w && used + LOGW + 1 <= sizeof batch) {
                const char *line = logbuf[next++ % LOGN];
                for (unsigned i = 0; i < LOGW - 1 && line[i]; ++i) batch[used++] = line[i];
                batch[used++] = '\r';
                batch[used++] = '\n';
            }
            while (done < used) {
                int count = write(fd, batch + done, used - done);
                if (count <= 0) break;
                done += (unsigned)count;
            }
            if (done != used) break;
            log_file_r = next;
        }
        if (log_w - log_file_r > LOGN) log_file_r = log_w - LOGN;
        close(fd);
    }
    return 0;
}

static int key_present(void)
{
    int fd = open(ROOT "/FLYING/doctor_smeg_plus_i.inf", 0, 0);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}
static void set_state(int s)
{
    if (state == s) return;
    state = s;
    NOTE("state %s", state_name[s]);
}

