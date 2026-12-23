/* Volume. The original application keeps running, and it writes the volume registers of the sound chip again whenever the speed
 * of the car changes (its speed-dependent volume), and in reverse. Writing our own values next to it makes the volume jump. So
 * there is only one writer, the original one: we change the step it works with, and call its own function, which adds the speed
 * correction and writes its own values. See docs/audio.md.
 *
 * SAFETY. The addresses belong to firmware SMEG5.4.B.R8. volume_ready() compares the code there first. If it is any other
 * firmware, nothing is called or changed, and the volume stays what the radio had. */
enum { VOL_MAX = 30, VOL_START = 12, VOL_CALL_EXTRA = 4, VOL_SETTLE_MS = 300 };
#ifndef VOLUME_SIM
#define STOCK_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#define STOCK_STEP (*(volatile unsigned char *)(uintptr_t)0x033d62f4u)          /* the radio's step, 0 to 30 */
#define STOCK_SPEED_GAIN (*(const volatile unsigned char *)(uintptr_t)0x033d62f3u)
#define STOCK_APPLY ((int (*)(void))(uintptr_t)0x01332c58u)                     /* step and speed -> 0D104F, 0D1050, 0D12FA */
static int volume_ready(void)
{
    static const uint32_t code[][2] = {
        { 0x01332c58u, 0x9421ffc0u }, { 0x01332c5cu, 0x7c0802a6u }, { 0x01332c60u, 0x3d20033du }, { 0x01332c80u, 0x880962f2u },
        { 0x01332cd4u, 0x889b62f4u }, { 0x01332d20u, 0x6063104fu }, { 0x01332d68u, 0x60631050u }, { 0x01332ddcu, 0x606312fau },
        { 0x01337c90u, 0x2b840028u }, { 0x01337c9cu, 0x880406a1u }, { 0x0133e808u, 0x2f840001u }, { 0x0133e80cu, 0x9421ffb0u } };
    if ((uintptr_t)sysMemTop() < 0x033d8000u) return 0;
    for (unsigned i = 0; i < sizeof code / sizeof code[0]; ++i) if (STOCK_WORD(code[i][0]) != code[i][1]) return 0;
    /* its volume curve, its chip and its bus object: they exist once its own sound start-up is done */
    return STOCK_WORD(0x033d7a68u) && STOCK_WORD(0x033d7a6cu) && STOCK_WORD(0x033d7d94u) && STOCK_STEP <= VOL_MAX;
}
#endif

static volatile int vol_sounding, vol_call;      /* set by the player: something is audible, and it is a call */
static int volume_clamp(int v) { return v < 0 ? 0 : v > VOL_MAX ? VOL_MAX : v; }
static int volume_task(void)
{
    while (!vol_sounding && !quit) taskDelay(hz / 20);
    if (quit) return 0;
    if (!volume_ready()) { NOTE("volume: unknown firmware or no sound start-up: left alone"); return 0; }
    /* Music and calls keep their own step. Voices arrive about 8 dB quieter than music, so calls start 4 steps higher. */
    int radio = STOCK_STEP, ours = radio, seen = radio, step[2], told = -1;
    step[0] = radio > VOL_START ? radio : VOL_START;
    step[1] = volume_clamp(step[0] + VOL_CALL_EXTRA);
    unsigned changed = now_ms() - VOL_SETTLE_MS, notes = 0;
    NOTE("volume: the radio is at step %d of 30, starting at %d, speed correction %u", radio, step[0], STOCK_SPEED_GAIN);
    while (!quit) {
        int turn = aud_take_dial(), *want = &step[vol_call ? 1 : 0], now_at = STOCK_STEP;
        if (turn) *want = volume_clamp(*want + turn);
        if (now_at != seen) {
            /* The original application chose another step (reverse, a beep). It often moves in several steps: let it finish. */
            seen = now_at;
            changed = now_ms();
            if (now_at <= VOL_MAX) radio = now_at;
            if (++notes <= 60) NOTE("volume: the radio chose step %d", now_at);
        }
        if (now_at <= VOL_MAX && now_at != *want && !parking_display && now_ms() - changed >= VOL_SETTLE_MS) {
            ours = now_at + (*want > now_at ? 1 : -1);      /* one step at a time, so there is no jump */
            STOCK_STEP = (unsigned char)ours;
            seen = ours;
            if (STOCK_APPLY() < 0 && ++notes <= 60) NOTE("volume: the sound chip did not answer");
        } else if (now_at == *want && told != now_at) {
            told = now_at;
            NOTE("volume: step %d of 30%s, speed correction %u", now_at, vol_call ? " (call)" : "", STOCK_SPEED_GAIN);
        }
        taskDelay(hz / 50);
    }
    /* The radio must not come back at CarPlay's volume. */
    if (STOCK_STEP != radio) {
        STOCK_STEP = (unsigned char)radio;
        int rc = STOCK_APPLY();
        NOTE("volume: the radio is back at step %d, rc %d", radio, rc);
    }
    return 0;
}
