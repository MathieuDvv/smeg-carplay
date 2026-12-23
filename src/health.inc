/* One line in the log every 30 s while a phone is connected, and one whenever the whole unit stood still. Cheap enough to stay
 * in a release: it is what makes a problem on a long drive explainable afterwards. */
static int health_task(void)
{
    unsigned last = now_ms(), report = last, stalls = 0;
    unsigned shown = 0, decoded = 0, packets = 0, dropped = 0, starved = 0, cuts = 0;
    while (!quit) {
        taskDelay(hz / 10);
        unsigned now = now_ms(), late = now - last;
        last = now;
        /* This task has a high priority and nearly nothing to do. If it wakes up late, something above all of ours held the CPU. */
        if (late >= 500 && ++stalls <= 100) NOTE("health: the unit stood still for %u ms", late - 100);
        if (now - report < 30000) continue;
        unsigned seconds = (now - report) / 1000;
        report = now;
        if (ncm_link_up) {
            NOTE("health: %u.%u fps shown, %u decoded, slowest %u ms, network pause %u ms",
                 (stat_shown - shown) / seconds, (stat_shown - shown) * 10 / seconds % 10, stat_decoded - decoded, stat_decode_max, stat_net_gap);
            NOTE("health: sound %u packets, %u bad, %u lost, %u gaps, %u ms waiting, longest %u ms between writes, %u cuts, tx errors %u",
                 ap.a_pkts - packets, ap.a_bad, aud_drop - dropped, stat_player_stalls - starved, (ar_w - ar_r) / 192, stat_write_gap, stat_cuts - cuts, tx_fail);
        }
        shown = stat_shown; decoded = stat_decoded; packets = ap.a_pkts; dropped = aud_drop; starved = stat_player_stalls; cuts = stat_cuts;
        stat_decode_max = stat_net_gap = stat_write_gap = 0;
    }
    return 0;
}
