/* USB device discovery: one more client of the stock host stack, on the same controller and port as the key (docs/usb-and-iap2.md). */
static void *seen[8], *present[16];
static unsigned nseen, npresent;

/* The stack calls this for every Apple interface that attaches or detaches. The bus walk below notices the same thing, so there
 * is nothing to do, but without a registration the stack does not hand us the device. */
static void attach_cb(void *node, int act, int cfg, int ifc, int cls, int sub, int proto)
{
    (void)node; (void)act; (void)cfg; (void)ifc; (void)cls; (void)sub; (void)proto;
}

static unsigned char cfg_buf[1024];

/* Read configuration descriptor ci into cfg_buf. Returns bytes read, 0 on failure. value gets bConfigurationValue. */
static unsigned read_cfg(void *node, unsigned ci, unsigned *value)
{
    unsigned char h9[9]; unsigned short got = 0;
    if (usbdDescriptorGet(usb_client, node, 0, 2, (int)ci, 0, 9, h9, &got) != 0 || got < 9) return 0;
    unsigned total = h9[2] | h9[3] << 8; *value = h9[5];
    if (total > sizeof cfg_buf) total = sizeof cfg_buf;
    got = 0;
    if (usbdDescriptorGet(usb_client, node, 0, 2, (int)ci, 0, (int)total, cfg_buf, &got) != 0) return 0;
    return got;
}

/* Inspect an Apple device: read EVERY configuration first and log each interface, then pick the one that looks like
 * CarPlay: an iAP2 interface (class FF, subclass F0) and/or CDC-NCM (02/0D), with USBMUX (FF/FE/02) as a tie-break. */
static void inspect_apple(void *node)
{
    unsigned char dd[18]; unsigned short got = 0;
    if (usbdDescriptorGet(usb_client, node, 0, 1, 0, 0, 18, dd, &got) != 0 || got < 18) return;
    unsigned ncfg_dev = dd[17];
    NOTE("usb apple device has %u configuration(s)", ncfg_dev);
    int best = -1, best_score = 0; unsigned best_value = 0;
    for (unsigned ci = 0; ci < ncfg_dev && ci < 8; ++ci) {
        unsigned value = 0, len = read_cfg(node, ci, &value);
        if (!len) { NOTE("usb cfg %u read failed", ci); continue; }
        int mux = 0, ncm = 0, iap2 = 0, eth = 0;
        for (unsigned p = 0; p + 2 <= len && cfg_buf[p] >= 2; p += cfg_buf[p]) {
            if (cfg_buf[p + 1] == 4 && p + 9 <= len) {
                unsigned n = cfg_buf[p + 2], alt = cfg_buf[p + 3], c = cfg_buf[p + 5], sc = cfg_buf[p + 6], pr = cfg_buf[p + 7];
                NOTE("usb cfg%u v%u if%u alt%u %02x/%02x/%02x eps=%u", ci, value, n, alt, c, sc, pr, cfg_buf[p + 4]);
                if (c == 0xff && sc == 0xfe && pr == 2) mux = 1;
                if (c == 2 && sc == 0x0d) ncm = 1;
                if (c == 0xff && sc == 0xf0) iap2 = 1;
                if (c == 0xff && sc == 0xfd && pr == 1) eth = 1;
            }
        }
        /* The CarPlay configuration holds USBMUX + CDC-NCM + Apple Ethernet together; an iAP2 interface would count most. */
        int score = (iap2 ? 8 : 0) + (ncm ? 2 : 0) + (mux ? 1 : 0) + (eth && ncm ? 1 : 0);
        if ((iap2 || ncm) && score > best_score) { best_score = score; best = (int)ci; best_value = value; }
    }
    if (best < 0 || state == ST_SELECTED) { if (best < 0) NOTE("usb no CarPlay-looking configuration"); return; }
    unsigned ci = (unsigned)best, value = best_value;
    NOTE("usb chosen configuration index %u value %u (score %d)", ci, value, best_score);
    /* The stock iPod drivers are shut down, so this should be accepted; report exactly what the host stack says. */
    int ok = 0;
    for (int t = 1; t <= 3 && !ok; ++t) {
        int st = usbHstSetConfiguration((unsigned)(unsigned long)node, ci) & 0xff;
        NOTE("usb usbHstSetConfiguration(index %u, value %u) try%d status=0x%02x", ci, value, t, st);
        if (st == 0) ok = 1; else taskDelay(hz);
    }
    if (ok) {
        unsigned char after = 0xee; int g2 = usbHstGetConfiguration((unsigned)(unsigned long)node, &after) & 0xff;
        NOTE("usb configuration now value=%u (status 0x%02x)", after, g2);
    }
    set_state(ok ? ST_SELECTED : ST_ERROR);
    if (ok) { unsigned v2 = 0, l2 = read_cfg(node, ci, &v2); if (l2) { ncm_start(node, v2, cfg_buf, l2); phone_session(node, v2, cfg_buf, l2); } }
}

static void on_new_node(void *node)
{
    unsigned char dd[18]; unsigned short got = 0;
    memset(dd, 0, sizeof dd);
    int r = usbdDescriptorGet(usb_client, node, 0, 1, 0, 0, 18, dd, &got);
    if (r != 0 || got < 18) { NOTE("usb: device descriptor unreadable rc=%d got=%u", r, got); return; }
    unsigned vid = dd[8] | dd[9] << 8, pid = dd[10] | dd[11] << 8;
    NOTE("usb: device %04x:%04x class %02x", vid, pid, dd[4]);
    if (vid != 0x05ac || pid == 0x024f || pid == 0x1006) return;     /* Apple, but not a keyboard or its hub */
    apple_node = node;
    set_state(ST_FOUND);
    for (int t = 1; t <= 3; ++t) {
        /* The vendor request that asks an iPhone for its CarPlay configuration. It re-enumerates the first time. */
        unsigned char b[4] = { 0, 0, 0, 0 }; unsigned short n = 0;
        int rr = usbdVendorSpecific(usb_client, node, 0xC0, 0x52, 0, 4, 1, b, &n);
        NOTE("usb: CarPlay request C0 52 0000 0004 try %d rc=%d", t, rr);
        if (rr == 0) { set_state(ST_REQUEST); break; }
        taskDelay(hz / 5);                 /* a stall is not a failure: the phone may re-enumerate anyway */
    }
    inspect_apple(node);
}

static void walk_hub(void *hub, int depth, unsigned *count)
{
    unsigned short ports = 0;
    if (usbdHubPortCountGet(usb_client, hub, &ports) != 0 || ports > 16) return;
    for (int p = 0; p < (int)ports; ++p) {
        unsigned short type = 0; void *id = 0;
        if (usbdNodeIdGet(usb_client, hub, p, &type, &id) != 0 || type == 0 || !id) continue;
        ++*count;
        if (npresent < 16) present[npresent++] = id;
        int known = 0;
        for (unsigned i = 0; i < nseen; ++i) if (seen[i] == id) known = 1;
        if (!known) {
            if (nseen < 8) seen[nseen++] = id;
            if (type == 2) on_new_node(id);
        }
        if (type == 1 && depth < 3) walk_hub(id, depth + 1, count);
    }
}

static int usb_task(void)
{
    /* The stock iPod drivers claim every Apple device and keep pipes open on it, which makes the host stack refuse
     * to change that device's configuration. Shut them down the way the kernel itself provides, before any phone is
     * plugged in. RAM state only: the next boot starts them again. */
    int ra = usbIsochIpodDrvUnInit(), rb = usbIpodDrvUnInit();
    NOTE("usb: stock iPod drivers shut down, isoch rc=%d hid rc=%d", ra, rb);
    int r = usbdClientRegister("carplay", &usb_client);
    NOTE("usb: usbdClientRegister rc=%d", r);
    if (r != 0) { set_state(ST_ERROR); return -1; }
    /* The registration the stock iPod driver makes for Apple devices: vendor 0x05ac, any subclass and protocol, flag 1. */
    r = usbdDynamicAttachRegister(usb_client, 0x05ac, 0xffff, 0xffff, 1, (void *)attach_cb);
    if (r) NOTE("usb: attach registration rc=%d", r);
    unsigned short buses = 0;
    usbdBusCountGet(usb_client, &buses);
    unsigned last = ~0u;
    while (!quit) {
        unsigned count = 0;
        npresent = 0;
        for (int b = 0; b < (int)buses && b < 4; ++b) {
            void *root = 0;
            if (usbdRootNodeIdGet(usb_client, b, &root) == 0 && root) walk_hub(root, 0, &count);
        }
        for (unsigned i = 0; i < nseen; ) {
            int here = 0;
            for (unsigned j = 0; j < npresent; ++j) if (present[j] == seen[i]) here = 1;
            if (!here && seen[i] == apple_node) {
                apple_node = 0;
                /* The first vendor request intentionally re-enumerates the phone. */
                if (state != ST_REQUEST) set_state(ST_WAITING);
            }
            if (!here) seen[i] = seen[--nseen];
            else ++i;
        }
        bus_count = count;
        if (count != last) { NOTE("usb tree: %u device/hub node(s) attached", count); last = count; }
        taskDelay(state == ST_SELECTED ? hz / 2 : hz / 10);
    }
    return 0;
}
