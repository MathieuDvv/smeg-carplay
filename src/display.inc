/* Display: the MPC5121e's DIU scans out one of our two buffers. The user interface draws 32-bit pixels, video uses RGB565.
 * The stock application keeps running, so the scanout registers it was using are saved and given back while the parking
 * sensors are active (docs/parking.md). */
#define DIU_REG(o) (*(volatile uint32_t *)(uintptr_t)(0x80000000u + (o)))
static uint32_t descriptor[2][16] __attribute__((aligned(64)));
static uint32_t pixels[2][W * H] __attribute__((aligned(64)));
static uint32_t video_descriptor[2][16] __attribute__((aligned(64)));
static uint16_t video_pixels[2][W * H] __attribute__((aligned(64)));
static unsigned back;
static volatile unsigned vid_generation;
static unsigned vid_painting, paint_generation, ui_drawing;
static uint32_t display_last_descriptor;
static uint32_t *fb;
typedef struct {
    uint32_t planes[3], mode, background, size, irq_mask;
} DisplayState;
static DisplayState stock_display;
static int parking_display, display_frame_ready;

static DisplayState display_read(void)
{
    DisplayState state = {
        {DIU_REG(0x2100), DIU_REG(0x2104), DIU_REG(0x2108)},
        DIU_REG(0x211c), DIU_REG(0x2120), DIU_REG(0x2128), DIU_REG(0x2148)
    };
    return state;
}

static int display_live(const DisplayState *state)
{
    return state->mode == 1 && (state->planes[0] || state->planes[1] || state->planes[2]);
}

static void display_restore(const DisplayState *state)
{
    DIU_REG(0x211c) = 0;
    DIU_REG(0x2100) = state->planes[0];
    DIU_REG(0x2104) = state->planes[1];
    DIU_REG(0x2108) = state->planes[2];
    DIU_REG(0x2120) = state->background;
    DIU_REG(0x2128) = state->size;
    DIU_REG(0x2148) = state->irq_mask;
    __asm__ volatile("sync" ::: "memory");
    DIU_REG(0x211c) = state->mode;
    __asm__ volatile("eieio" ::: "memory");
}
static inline uint32_t rgb(unsigned r, unsigned g, unsigned b)
{
    return __builtin_bswap32(0xff000000u | (r & 255) << 16 | (g & 255) << 8 | (b & 255));
}
static inline uint32_t blend(uint32_t d, uint32_t s, unsigned a)
{
    unsigned na = 256 - a;
    uint32_t rb = (((s & 0x00ff00ffu) * a + (d & 0x00ff00ffu) * na) >> 8) & 0x00ff00ffu;
    uint32_t g = (((s >> 8) & 0x00ff00ffu) * a + ((d >> 8) & 0x00ff00ffu) * na) & 0xff00ff00u;
    return rb | g;
}
static void display_init(void)
{
    DIU_REG(0x211c) = 0; DIU_REG(0x2104) = 0; DIU_REG(0x2108) = 0; DIU_REG(0x2120) = 0;
    DIU_REG(0x2128) = (H << 16) | W; DIU_REG(0x2148) = 0x3f;
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t *a = descriptor[i];
        memset(a, 0, sizeof descriptor[i]);
        a[0] = __builtin_bswap32(0x06338888);
        a[1] = __builtin_bswap32((uint32_t)(uintptr_t)pixels[i]);
        a[2] = __builtin_bswap32((H << 12) | W);
        a[3] = __builtin_bswap32((H << 16) | W);
        a[7] = __builtin_bswap32(0x00ffffff);
        memcpy(video_descriptor[i], a, sizeof descriptor[i]);
        /* The descriptor is little-endian. BYTE_F selects native big-endian RGB565 pixels. */
        video_descriptor[i][0] = __builtin_bswap32(0x18310565);
        video_descriptor[i][1] = __builtin_bswap32((uint32_t)(uintptr_t)video_pixels[i]);
    }
    back = 0;
}
static int display_flip(uint32_t *buffer_descriptor)
{
    taskLock();
    if (vid_painting && paint_generation != vid_generation) {
        taskUnlock();
        return 0;
    }
    display_last_descriptor = (uint32_t)(uintptr_t)buffer_descriptor;
    int published = !parking_display;
    if (published) {
        __asm__ volatile("sync" ::: "memory");
        DIU_REG(0x2100) = display_last_descriptor;
        DIU_REG(0x211c) = 1;
        __asm__ volatile("eieio" ::: "memory");
    }
    display_frame_ready = 1;
    back ^= 1;
    taskUnlock();
    return published;
}

static int display_parking_update(unsigned rear)
{
    if (rear == 4 && !parking_display) {
        taskLock();
        display_restore(&stock_display);
        parking_display = 1;
        taskUnlock();
        return 1;
    }
    if (rear == 5 && parking_display) {
        taskLock();
        DisplayState current = display_read();
        if (display_live(&current)) stock_display = current;
        /* Flips continue to alternate the software buffers while stock has scanout. */
        DisplayState carplay = {
            {display_last_descriptor, 0, 0},
            (uint32_t)display_frame_ready, 0, (H << 16) | W, 0x3f
        };
        display_restore(&carplay);
        parking_display = 0;
        taskUnlock();
        return -1;
    }
    return 0;
}
static void fill_rect(int x0, int y0, int w, int h, uint32_t c)
{
    int xa = x0 < 0 ? 0 : x0, ya = y0 < 0 ? 0 : y0, xb = x0 + w > W ? W : x0 + w, yb = y0 + h > H ? H : y0 + h;
    for (int y = ya; y < yb; ++y) for (int x = xa; x < xb; ++x) fb[y * W + x] = c;
}
static int text_width(const Font *f, const char *s)
{
    int w = 0;
    for (; *s; ++s) w += f->glyph[((unsigned char)*s < 32 || (unsigned char)*s > 126 ? '?' : *s) - 32].width;
    return w;
}
static void text(const Font *f, int x, int y, const char *s, uint32_t c)
{
    for (unsigned i = 0; s[i]; ++i) {
        unsigned ch = (unsigned char)s[i];
        if (ch < 32 || ch > 126) ch = '?';
        const Glyph *g = &f->glyph[ch - 32];
        const uint8_t *px = f->pixels + g->offset;
        for (int gy = 0; gy < f->height; ++gy) {
            int yy = y + gy;
            if (yy < 0 || yy >= H) continue;
            for (int gx = 0; gx < g->width; ++gx) {
                unsigned a = px[gy * g->width + gx];
                int xx = x + gx;
                if (!a || xx < 0 || xx >= W) continue;
                fb[yy * W + xx] = blend(fb[yy * W + xx], c, a + (a >> 7));
            }
        }
        x += g->width;
    }
}
static void text_center(const Font *f, int y, const char *s, uint32_t c) { text(f, (W - text_width(f, s)) / 2, y, s, c); }
