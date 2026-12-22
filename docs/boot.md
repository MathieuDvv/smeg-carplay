# Starting from a key

The original firmware already contains what we need: a service launcher that looks for a folder called `FLYING` on a USB key.

## The three files

| File | Content |
| --- | --- |
| `FLYING/doctor_smeg_plus_i.inf` | What to do: load a module and run it |
| `FLYING/flying.out.inf` | Firmware version, type, size and checksum of the module |
| `FLYING/flying.out` | The module, a relocatable PowerPC ELF file |

The action is:

```
ACTION:TemporaryBootRom
LOAD_AND_EXECUTE:/bd0/FLYING/flying.out
```

Each `.inf` file starts with a CRC-16 of what follows (reflected, polynomial `0xD415`, bytes swapped). It guards against damaged files. There is no signature. `tools/build.py` makes all three files.

> [!CAUTION]
> `TemporaryBootRom` loads into RAM. The similar action `BootRom`, without `Temporary`, **renames a file in internal flash**. Never use it.

## What happens

1. The car starts normally. The original application sets up the sound chip, the buses and the front panel.
2. The key goes in. The kernel notices the folder and starts the launcher.
3. The launcher checks the checksums, links the module against the kernel and calls the first byte of its code. `build.py` therefore makes sure that the entry point is at offset 0.
4. The launcher does this **twice**. The first call leaves a sleeping task named `tCarClaim`. The second call finds it and returns.
5. The module opens the devices it needs and takes over the screen. The original application keeps running underneath.

The module may only use functions that this kernel offers. `build.py` checks every import against a list, because the unit itself would refuse the file without much explanation.

## Why not with the key already in?

If the key is in when the car starts, the launcher runs *instead of* the original application. Then nobody has initialised the sound chip or created its bus, there is no parking display, and the unit has restarted by itself in several tests. The module stays silent in that case and does not touch the sound chip.

## The way back

- **MENU** on the front panel restarts the unit.
- With the key out and nothing on the USB port, it restarts by itself after about two minutes.
- Switching everything off and on always works, as long as the key is out.

## What stays behind

Our code writes nothing to internal flash. The stock launcher does: it appends a few lines to its own log, `/SYSTEM_DATA/InterruptBoot.log`, each time it runs. In the emulator that was 12 flash pages and no erase. The key cannot prevent it. After a start with the key, a start without it gave a radio screen identical to the original, pixel for pixel.
