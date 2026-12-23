/* One phone session from the USB side: pair (once), start the CarPlay service through lockdown, then hand over to iAP2. */
static unsigned atou(const char *s) { unsigned v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned)(*s++ - '0'); return v; }

/* Pair (the phone shows "Trust This Computer?"), StartSession, TLS, StartService for the CarPlay service. */
static int pair_and_session(void)      /* 1: the CarPlay service was reached, but the phone did not talk to us */
{
    char val[100];
    unsigned n;
    if (!pem_rootc_n || !pem_rootk_n || !pem_hostc_n || !pem_devc_n || slen_(pair_buid) != 36 || slen_(pair_hostid) != 36) {
        NOTE("no pairing files on the key (CPAIR): pairing stage skipped"); return 0;
    }
    lk_label = 1; lk_tls = 0;
    if (!pair_flag) {
        if (!tcp_connect(62078)) { NOTE("pair: no lockdown connection"); return 0; }
        lk_call("SetValue", "Key", "UntrustedHostBUID", "Value", pair_buid);
        unsigned pl = build_pair();
        NOTE("usb lockdown Pair (%u bytes)", pl);
        int ok = 0;
        for (int t = 0; t < 180 && !ok; ++t) {
            n = lk_xfer(pbuf, pl);
            if (!n) { NOTE("Pair: no reply"); tcp_close(); return 0; }
            if (xml_get(rep + 4, n, "Error", val, sizeof val)) {
                if (has_text(val, "PairingDialogResponsePending")) {
                    if (t == 0) NOTE("Pair: TAP TRUST on the phone (and enter its passcode)");
                    taskDelay(hz); continue;
                }
                NOTE("Pair refused: %.60s", val);
                log_text("usb Pair reply:", rep + 4, n, 400);
                tcp_close(); return 0;
            }
            ok = 1;
        }
        if (!ok) { NOTE("Pair: no Trust tap within 3 minutes"); tcp_close(); return 0; }
        NOTE("Pair accepted by the phone");
        save_request(1, ROOT "/CPAIR/PAIRED.TXT", "paired\r\n", 8);
        tcp_close();
    }
    if (!tcp_connect(62078)) { NOTE("session: no lockdown connection"); return 0; }
    n = lk_call("StartSession", "HostID", pair_hostid, "SystemBUID", pair_buid);
    if (!n) { NOTE("StartSession: no reply"); tcp_close(); return 0; }
    if (xml_get(rep + 4, n, "Error", val, sizeof val)) {
        NOTE("StartSession refused: %.50s", val); log_text("usb StartSession reply:", rep + 4, n, 300); tcp_close(); return 0;
    }
    int ssl = xml_get(rep + 4, n, "EnableSessionSSL", val, sizeof val) && val[0] == 't';
    NOTE("StartSession ok, session TLS: %s", ssl ? "yes" : "no");
    if (ssl) {
        if (!tls_open()) { NOTE("TLS handshake FAILED (see log)"); tls_close(); tcp_close(); return 0; }
        lk_tls = 1;
    }
    lk_label = 0;                                          /* StartService is sent without a Label */
    n = lk_call("StartService", "Service", "com.apple.carkit.service", 0, 0);
    if (!n) { NOTE("StartService: no reply"); tls_close(); tcp_close(); return 0; }
    if (xml_get(rep + 4, n, "Error", val, sizeof val)) {
        NOTE("StartService refused: %.50s", val); log_text("usb StartService reply:", rep + 4, n, 300); tls_close(); tcp_close(); return 0;
    }
    unsigned port = xml_get(rep + 4, n, "Port", val, sizeof val) ? atou(val) : 0;
    int svc_ssl = xml_get(rep + 4, n, "EnableServiceSSL", val, sizeof val) && val[0] == 't';
    NOTE("carkit service: port %u, its TLS: %s", port, svc_ssl ? "yes" : "no");
    tls_close(); tcp_close();
    if (!port) return 0;
    if (!tcp_connect(port)) { NOTE("carkit service: no connection"); return 1; }
    NOTE("carkit service connected");
    int svc_ok = 1, answered = 0;
    if (svc_ssl && !tls_open()) { NOTE("carkit TLS handshake FAILED (see log)"); svc_ok = 0; }
    if (svc_ok) answered = iap2_run();
    tls_close(); tcp_close();
    return !answered;
}

/* Talk to the phone's USBMUX interface (class FF, subclass FE, protocol 02): version exchange, setup, TCP to the lockdown
 * port 62078 and a few lockdown requests. iAP2 runs later inside a service reached through this tunnel. */
static void phone_session(void *node, unsigned cfg_value, const unsigned char *cd, unsigned len)
{
    int ifn = -1, in_ep = -1, out_ep = -1, in_mps = 0, out_mps = 0, cand = -1, cin = 0, cout = 0, cim = 0, com = 0;
    unsigned cls = 0, sub = 0, pro = 0;
    for (unsigned p = 0; p + 2 <= len && cd[p] >= 2; p += cd[p]) {
        if (cd[p + 1] == 4 && p + 9 <= len) {
            ifn = cd[p + 2]; cls = cd[p + 5]; sub = cd[p + 6]; pro = cd[p + 7];
            in_ep = out_ep = -1; in_mps = out_mps = 0;
        } else if (cd[p + 1] == 5 && p + 7 <= len && ifn >= 0) {
            unsigned a = cd[p + 2], at = cd[p + 3] & 3, mps = cd[p + 4] | cd[p + 5] << 8;
            if (at == 2) { if (a & 0x80) { in_ep = (int)a; in_mps = (int)mps; } else { out_ep = (int)a; out_mps = (int)mps; } }
            if (cls == 0xff && sub == 0xfe && pro == 2 && in_ep >= 0 && out_ep >= 0 && cand < 0) { cand = ifn; cin = in_ep; cout = out_ep; cim = in_mps; com = out_mps; }
        }
    }
    g_mux_if = cand >= 0 ? (unsigned)cand : 0;
    if (cand < 0) { NOTE("usb no USBMUX interface found"); return; }
    NOTE("usbmux if%d in=0x%02x(%d) out=0x%02x(%d)", cand, cin, cim, cout, com);
    taskDelay(pair_flag ? hz / 10 : hz);   /* shorter settle on a previously paired phone */
    void *pin = 0, *pout = 0;
    int r1 = usbdPipeCreate(usb_client, node, (unsigned)cin, cfg_value, (unsigned)cand, 4, 1, (unsigned)cim, 0, 0, &pin);
    int r2 = usbdPipeCreate(usb_client, node, (unsigned)cout, cfg_value, (unsigned)cand, 4, 2, (unsigned)com, 0, 0, &pout);
    NOTE("usb mux pipes in rc=%d out rc=%d", r1, r2);
    if (r1 != 0 || r2 != 0) { return; }
    g_pin = pin; g_pout = pout; mux_seq = mux_ack = 0; slen = sdrop = 0; rx_pending = 0; mux_dead = 0;
    static const unsigned char zeros[4] = { 0, 0, 0, 0 };
    int sv = mux_send(0, 2, zeros, 4, 0);            /* version message: does not consume a sequence number */
    int fv = sv ? 0 : mux_next(3500);
    int got_ver = fv == 1 && fr_proto == 0 && fr_plen == 4 && fr_pl[3] == 0 && sbuf[11] == 2;
    NOTE("usb mux version sent rc=%d reply %s", sv, got_ver ? "OK (v2)" : "not recognised");
    if (!got_ver) return;
    static const unsigned char setup = 0x07;
    mux_seq = 0;                                      /* AllPlay: the host sequence restarts from 0 after the version exchange */
    mux_dead = 0;
    int ss = mux_send(2, 0xfeedface, &setup, 1, 1);
    NOTE("usb mux setup sent rc=%d", ss);
    taskDelay(pair_flag ? hz / 20 : hz / 5);
    int up = tcp_connect(62078);
    NOTE("usb tcp to lockdown 62078: %s", up ? "connected" : "no connection");
    if (!up) return;
    char val[80];
    unsigned n = lk_call("QueryType", 0, 0, 0, 0);
    if (n) {
        if (xml_get(rep + 4, n, "Type", val, sizeof(val))) NOTE("lockdown Type=%.60s", val);
        else if (xml_get(rep + 4, n, "Error", val, sizeof(val))) NOTE("lockdown Error=%.60s", val);
        static const char *const keys[] = { "ProductVersion", "ProductType" };
        for (int i = 0; i < 2; ++i) {
            n = lk_call("GetValue", "Key", keys[i], 0, 0);
            if (!n) break;
            if (xml_get(rep + 4, n, "Value", val, sizeof(val))) NOTE("lockdown %s=%.40s", keys[i], val);
            else if (xml_get(rep + 4, n, "Error", val, sizeof(val))) NOTE("lockdown %s: Error=%.40s", keys[i], val);
        }
    }
    /* Tell the phone our BUID, fetch its public key (kept on the key as DEVKEY.XML for tools/setup_key.py). */
    if (slen_(pair_buid) == 36) {
        n = lk_call("SetValue", "Key", "UntrustedHostBUID", "Value", pair_buid);
        if (n && xml_get(rep + 4, n, "Error", val, sizeof(val))) NOTE("SetValue BUID: Error=%.40s", val);
        else if (n) NOTE("SetValue BUID accepted");
        n = lk_call("GetValue", "Key", "DevicePublicKey", 0, 0);
        if (n) {
            save_request(0, ROOT "/DEVKEY.XML", (const char *)rep, n + 4);
            if (xml_get(rep + 4, n, "Error", val, sizeof(val))) NOTE("lockdown DevicePublicKey: Error=%.40s", val);
            else NOTE("lockdown DevicePublicKey received (%u bytes)", n);
        }
    } else NOTE("no pair ids on the key (CPAIR/IDS.TXT): pairing stage skipped");
    tcp_close();
    /* Pairing and TLS. */
    for (int t = 1; pair_and_session() && !mux_dead && !quit && t < 20; ++t) {
        NOTE("carkit service: no conversation, trying again (%d)", t);
        for (int i = 0; i < 20 && !quit; ++i) taskDelay(hz / 10);
    }
}
