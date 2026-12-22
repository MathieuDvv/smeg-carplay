/* The car's own Apple authentication chip, through the stock I2C driver (docs/mfi-chip.md). */
/* The stock driver's command packet, as I2CMain builds it: { 8-bit device address, buffer, flags, length }.
 * The MFi authentication chip answers at 7-bit 0x10 or 0x11. Only those two addresses are touched. */
/* Layout from the stock driver (i2cRead/i2cWrite in the kernel) and the stock app's own packets, which are 0x1c = 28 bytes:
 * +0 8-bit address, +4 buffer, +8 unused, +12 length, +16 unused, +20 zero, +24 sub-address. In the driver (m5121I2CRead) a
 * non-zero +24 makes ONE transfer: address+W, that sub-address byte, repeated start, address+R, data. Zero means a plain read.
 * An earlier 16-byte version of this struct let the driver read that field from the stack, which made results meaningless. */
typedef struct { unsigned addr; unsigned char *buf; unsigned u8; unsigned len; unsigned u16; unsigned zero; unsigned stop; } I2cPkt;
#define I2C_PKT(a7, b, n, sub) { (unsigned)(a7) << 1, (b), 0, (n), 0, 0, (sub) }

/* Chip transfers run in a worker task. A first version showed why: the stock driver retries a NACKed address FOREVER (m5121I2CRead
 * loops back after an address NACK), so a transfer to a device that is not answering never returns and froze the task that
 * made it, and with it the screen's chip row and the iAP2 conversation. Callers wait with a time limit instead; if a transfer
 * does not finish, the bus is marked wedged and nothing else is sent to it. */
static volatile int iw_req, iw_done, iw_rc, iw_err, iw_wedged, iw_op;
static volatile unsigned iw_a7, iw_reg, iw_n, iw_ticks, iw_tmo = 28;
static unsigned char iw_buf[160];
static volatile int iw_fd = -1, iw_started;

static int i2c_worker(void)
{
    iw_fd = open("/i2c1", 2, 0);
    if (iw_fd < 0) { NOTE("chip: cannot open /i2c1 errno=0x%x", errnoGet()); iw_done = 1; iw_rc = -1; iw_err = errnoGet(); return 0; }
    int cr = ioctl(iw_fd, 0xb, (int)0xB5000000u);          /* the stock app's 43 kHz */
    NOTE("chip: /i2c1 open, clock set to 43 kHz rc=%d", cr);
    while (!quit) {
        if (iw_req) {
            unsigned long t0 = tickGet();
            I2cPkt p = I2C_PKT(iw_a7, iw_buf, iw_n, iw_reg);
            int rr = iw_op ? write(iw_fd, &p, iw_tmo) : read(iw_fd, &p, iw_tmo);   /* 3rd argument = the driver's timeout in ticks (stock passes 0x1c) */
            iw_rc = rr; iw_err = rr < 0 ? errnoGet() : 0; iw_ticks = (unsigned)(tickGet() - t0);
            iw_req = 0; iw_done = 1;
        } else taskDelay(1);
    }
    ioctl(iw_fd, 0xb, (int)0x39000000u);
    close(iw_fd);
    return 0;
}

/* One transfer through the worker: op 0 reads n bytes into buf with sub-address `sub` (0 = plain read), op 1 writes n bytes from buf
 * (plain). Returns 0 on success, -1 on a driver error, -2 if it did not finish in time. A transfer that is late is not fatal: the
 * driver keeps retrying a busy chip, so the next call first waits for the late one to end (and only then gives up for good). */
static int chip_io(int op, unsigned a7, unsigned sub, unsigned char *buf, unsigned n, unsigned limit_ms)
{
    if (!iw_started) { iw_started = 1; taskSpawn("tCarI2c", 150, 0, 8192, (FUNCPTR)i2c_worker, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); }
    for (int w = 0; w < 100 && iw_fd < 0; ++w) taskDelay(hz / 100 ? hz / 100 : 1);
    if (iw_fd < 0) return -2;
    unsigned t0 = now_ms();
    while (iw_req) { if (now_ms() - t0 > limit_ms) { iw_wedged = 1; return -2; } taskDelay(1); }   /* a late transfer is still running */
    iw_wedged = 0;
    if (n > sizeof iw_buf) n = sizeof iw_buf;
    if (op) for (unsigned i = 0; i < n; ++i) iw_buf[i] = buf[i];
    iw_op = op; iw_a7 = a7; iw_reg = sub; iw_n = n; iw_done = 0; iw_req = 1;
    t0 = now_ms();
    while (!iw_done) {
        if (now_ms() - t0 > limit_ms) {
            iw_wedged = 1;
            NOTE("chip: i2c %s (addr 0x%02x sub 0x%02x len %u) not finished in %u ms: the driver is retrying a NACKed address", op ? "write" : "read", a7, sub, n, limit_ms);
            return -2;
        }
        taskDelay(1);
    }
    if (iw_rc < 0) return -1;
    if (!op) for (unsigned i = 0; i < n; ++i) buf[i] = iw_buf[i];
    return 0;
}
static int chip_xfer(unsigned a7, unsigned reg, unsigned char *out, unsigned n, unsigned limit_ms) { return chip_io(0, a7, reg, out, n, limit_ms); }

/* Register access to the Apple chip. Two ways to read are known to be possible with this driver, and which one lines up with the
 * chip's register map is decided at start-up by reading register 0 (device version 0x05, protocol major 2 at register 2):
 *   mode 1: write the register number, then a plain read;
 *   mode 2: one combined read with sub-address reg+1, whose first byte is a dummy (seen on the real chip: 00 05 01 02 00). */
static int chip_mode;
#define CHIP 0x10
static unsigned chip_errlog;
/* Stock style: buffer = { register }, one combined transfer with sub-address count 1; the data overwrites the buffer (this is how
 * the stock app calls i2cRead: fixed address 0x20, sub-address field 1). Kept as a fallback and for the register survey. */
static int chip_rd_stock(unsigned reg, unsigned char *out, unsigned n, unsigned limit_ms)
{
    unsigned char t[140]; if (n > 128 || !n) return -1;
    t[0] = (unsigned char)reg; for (unsigned i = 1; i < n; ++i) t[i] = 0;
    int rc = chip_io(0, CHIP, 1, t, n, limit_ms); if (rc) return rc;
    for (unsigned i = 0; i < n; ++i) out[i] = t[i];
    return 0;
}
static int chip_rd(unsigned reg, unsigned char *out, unsigned n, unsigned limit_ms)
{
    if (n == 2) {      /* a 2-byte read hangs this I2C controller and leaves the bus busy: read 4 and keep 2 */
        unsigned char t4[4]; int rc = chip_rd(reg, t4, 4, limit_ms);
        if (!rc) { out[0] = t4[0]; out[1] = t4[1]; }
        return rc;
    }
    if (chip_mode == 1) {
        for (int at = 0; at < (reg >= 0x30 ? 1 : 8); ++at) {
            unsigned char r = (unsigned char)reg;
            int rc1 = chip_io(1, CHIP, 0, &r, 1, limit_ms), rc2 = -9; int e1 = iw_err;
            if (rc1 == -2) return -2;
            if (rc1 == 0) { taskDelay(100); /* the stock app waits 100 ticks (0.2 s) after every chip write: the chip is busy preparing the register */
                            rc2 = chip_io(0, CHIP, 0, out, n, limit_ms); if (rc2 == 0) return 0; if (rc2 == -2) return -2; }
            if (chip_errlog < 10) { ++chip_errlog; NOTE("chip rd reg 0x%02x len %u attempt %d: write rc=%d err 0x%x, read rc=%d err 0x%x", reg, n, at, rc1, e1, rc2, iw_err); }
            taskDelay(hz / 100 ? hz / 100 : 1);
        }
        if (reg >= 0x30) return -1;
        int rc = chip_rd_stock(reg, out, n, limit_ms);
        if (chip_errlog < 14) { ++chip_errlog; NOTE("chip rd reg 0x%02x len %u via stock style: rc=%d err 0x%x first %02x", reg, n, rc, iw_err, rc ? 0 : out[0]); }
        return rc;
    }
    unsigned char t[140]; if (n > 128) return -1;
    int rc = chip_io(0, CHIP, reg + 1, t, n + 1, limit_ms); if (rc) return rc;
    for (unsigned i = 0; i < n; ++i) out[i] = t[i + 1];
    return 0;
}
/* Never look around on this bus. Combined reads do not select a register here, and one at 0x32 reset the whole head unit.
 * Only the documented registers are touched, and only by write-pointer + read. */
static int chip_wr(unsigned reg, const unsigned char *d, unsigned n, unsigned limit_ms)
{
    unsigned char t[140]; if (n > 128) return -1;
    t[0] = (unsigned char)reg; for (unsigned i = 0; i < n; ++i) t[i + 1] = d[i];
    int rc = chip_io(1, CHIP, 0, t, n + 1, limit_ms);
    if (rc == 0) taskDelay(100);                            /* stock: 100 ticks after every chip write */
    return rc;
}
static int chip_calibrate(void)
{
    for (int m = 1; m <= 2; ++m) {
        unsigned char b[6] = { 0xee, 0xee, 0xee, 0xee, 0xee, 0xee };
        chip_mode = m;
        int rc = chip_rd(0, b, 6, 1500);
        if (rc == 0 && b[0] == 0x05 && b[2] == 0x02) { NOTE("chip: register map lines up in mode %d (version %02x, firmware %02x, protocol %u.%u)", m, b[0], b[1], b[2], b[3]); return 0; }
    }
    chip_mode = 0; NOTE("chip: no read mode matched the register map"); return -1;
}

/* The chip's certificate, read once at start-up and kept for the 0xaa00 request. */
static void chip_load_cert(void)
{
    unsigned char l[4] = { 0, 0, 0, 0 };
    if (chip_rd(0x30, l, 4, 3500)) { NOTE("cert: length unreadable"); return; }
    unsigned len = (unsigned)l[0] << 8 | l[1];
    NOTE("cert: certificate length register 0x30 = %u bytes", len);
    if (len == 0) {   /* the length register holds nothing: take the length from the DER header of the first page, if there is one */
        unsigned char pg0[132];
        if (!chip_rd(0x31, pg0, 128, 3500) && pg0[0] == 0x30 && pg0[1] == 0x82) { len = ((unsigned)pg0[2] << 8 | pg0[3]) + 4; NOTE("cert: length from the DER header of page 1: %u bytes", len); }
    }
    if (len < 64 || len > sizeof chip_cert) { NOTE("cert: length not plausible, stopping"); return; }
    for (unsigned off = 0, page = 0; off < len; off += 128, ++page) {
        unsigned c = len - off < 128 ? len - off : 128;
        unsigned char pg[132]; unsigned cc = c < 4 ? 4 : c;   /* never ask for 2 or 3 bytes: see the length test */
        if (chip_rd(0x31 + page, pg, cc, 3500)) { NOTE("cert: page %u (reg 0x%02x) unreadable", page, 0x31 + page); return; }
        for (unsigned k = 0; k < c; ++k) chip_cert[off + k] = pg[k];
    }
    NOTE("cert: read all %u bytes", len);
    save_request(2, ROOT "/CPAIR/CHIPCERT.BIN", (const char *)chip_cert, len);
    chip_cert_len = len; chip_ready = 1;
}

/* Have the chip sign a 20-byte challenge (its protocol: challenge length register 0x20, challenge 0x21, start by writing 1 to
 * 0x10, wait for the result bits, read the signature length at 0x11 and the signature at 0x12). Returns the signature length or 0. */
static unsigned chip_sign_once(const unsigned char *ch, unsigned chn, unsigned char *sig, unsigned max)
{
    unsigned char b2[2] = { 0, (unsigned char)chn }, st = 0, start = 1;
    if (chip_wr(0x20, b2, 2, 3000)) { NOTE("sign: challenge length write failed"); return 0; }
    if (chip_wr(0x21, ch, chn, 3000)) { NOTE("sign: challenge write failed"); return 0; }
    if (chip_wr(0x10, &start, 1, 3000)) { NOTE("sign: start write failed"); return 0; }
    for (int i = 0; i < 60; ++i) {
        taskDelay(hz / 20 ? hz / 20 : 1);
        if (chip_rd(0x10, &st, 1, 3000)) continue;
        if (st == 0xff) { st = 0; continue; }                 /* an idle bus reads as 0xff: not a status, ask again */
        if (st & 0x80) { NOTE("sign: chip reports an error, status 0x%02x", st); return 0; }
        if (((st >> 4) & 7) == 1) break;
        st = 0;
    }
    NOTE("sign: status 0x%02x", st);
    if (((st >> 4) & 7) != 1) { NOTE("sign: the chip never reported a signature"); return 0; }
    unsigned char lb[2] = { 0, 0 };
    if (chip_rd(0x11, lb, 2, 3000)) { NOTE("sign: signature length unreadable"); return 0; }
    unsigned sl = (unsigned)lb[0] << 8 | lb[1];
    NOTE("sign: signature length %u", sl);
    if (sl < 16 || sl > max || sl > 128) return 0;
    if (chip_rd(0x12, sig, sl, 3000)) { NOTE("sign: signature unreadable"); return 0; }
    return sl;
}

static unsigned chip_sign(const unsigned char *ch, unsigned chn, unsigned char *sig, unsigned max)
{
    if (!chip_ready || chn != 20) return 0;
    for (int a = 1; a <= 3; ++a) {                            /* one transient error must not cost the whole phone session */
        unsigned r = chip_sign_once(ch, chn, sig, max);
        if (r) return r;
        NOTE("sign: attempt %d failed%s", a, a < 3 ? ", trying again" : "");
        taskDelay(hz / 4 ? hz / 4 : 1);
    }
    return 0;
}

/* Look at the chip: `tries` reads of register 1 at 7-bit 0x10 (the stock app's 8-bit 0x20), 25 ms apart. Counts how many
 * completed and how many gave a byte other than 0xff. Only 0x10 is touched: nothing else on this bus is addressed. */
static int chip_look(unsigned tries, const char *tag)
{
    unsigned done = 0, real = 0, errs = 0; int last = 0; unsigned char lastv = 0xff;
    for (unsigned t = 1; t <= tries && !quit; ++t) {
        unsigned char v = 0xff;
        unsigned long t0 = tickGet();
        int rc = chip_xfer(0x10, 0x01, &v, 1, 1500);
        unsigned ms = (unsigned)((tickGet() - t0) * 1000 / (unsigned long)hz);
        if (rc == 0) { ++done; lastv = v; if (v != 0xff) ++real; } else { ++errs; last = rc; }
        if (t <= 3) NOTE("chip(%s) try%u rc=%d v=%02x (%u ms, driver ticks %u, err 0x%x)", tag, t, rc, v, ms, iw_ticks, iw_err);
        if (rc == -2) break;                                  /* wedged or no bus: stop at once */
        taskDelay(hz / 40 ? hz / 40 : 1);
    }
    NOTE("chip(%s) 0x10: %u transfers completed, %u returned a real byte, %u failed (last rc %d), last value %02x%s", tag, done, real, errs, last, lastv, iw_wedged ? ", BUS WEDGED" : "");
    return real ? 0 : (iw_wedged ? -3 : -2);
}

static int chip_task(void)
{
    /* /i2c0 is the board's shared bus (video decoder, tuner...): not probed. The stock app's chip is on /i2c1 at 8-bit 0x20. */
    /* The stock application has already released the chip's reset line (a warm start), so it can be used at once.
     * The first look opens the bus and sets the clock. */
    chip_look(3, "open");
    taskDelay(100);
    int rc = chip_look(60, "boot");
    if (rc == 0) {
        NOTE("chip ANSWERED with real data");
        if (chip_calibrate() == 0) { chip_load_cert(); for (int k = 1; k <= 6 && !chip_ready && !quit; ++k) { taskDelay(hz); NOTE("cert: retry %d", k); chip_load_cert(); } }
    } else if (rc == -3) {
        NOTE("chip NOT FOUND: the driver keeps retrying an address nobody answers");
    } else {
        NOTE("chip NOT FOUND: transfers complete but read 0xff (still in reset?)");
    }
    return 0;
}

static unsigned ap_mfi_sign(const unsigned char *d20, unsigned char *sig, unsigned max) { return chip_sign(d20, 20, sig, max); }
static unsigned ap_mfi_cert(const unsigned char **c) { *c = chip_cert; return chip_cert_len; }
