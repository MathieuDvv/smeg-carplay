/* Parking sensors: hand the display back to the original application while they are active (docs/parking.md). */
/* The R8 stock app consumes DONNEES_AAS through /DevNet. Observe its
   decoded message object in RAM so the stock reader keeps its queue. */
static uintptr_t parking_ram_top;

static void parking_probe_init(void)
{
    if (taskNameToId("BMNET_READ") == -1) return;
    extern void *sysMemTop(void);
    uintptr_t top = (uintptr_t)sysMemTop();
    if (top < 0x033c4f14u || *(const volatile uint32_t *)0x02e649b0u != 0x012aac54u) {
        NOTE("parking: stock AAS layout check failed");
        return;
    }
    stock_display = display_read();
    if (!display_live(&stock_display)) {
        NOTE("parking: stock DIU scanout unavailable");
        return;
    }
    parking_ram_top = top;
    NOTE("parking: stock DIU descriptors %08x %08x %08x, mode %x",
         stock_display.planes[0], stock_display.planes[1], stock_display.planes[2], stock_display.mode);
}

static void parking_probe(void)
{
    /* Stock GetParkHelpStatus uses the singleton at 0x033c4f10.
       The selected eight-byte payload lives within the same object. */
    uintptr_t obj = *(const volatile uint32_t *)0x033c4f10u;
    if (obj < 0x01000000u || obj > parking_ram_top - 0x32cu || (obj & 3u)) return;
    if (*(const volatile uint32_t *)obj != 0x02e64978u) return;
    uintptr_t payload = *(const volatile uint32_t *)(obj + 0x328u);
    if (payload < obj + 0x18u || payload > obj + 0x324u) return;
    const volatile unsigned char *p = (const volatile unsigned char *)payload;
    unsigned rear = p[0] >> 5;
    int switched = display_parking_update(rear);
    if (switched) NOTE("parking: rear=%u display handed to %s", rear, switched > 0 ? "stock" : "CarPlay");
}
