# Troubleshooting

The module writes `CARPLAY.LOG` to the root of the key. While the phone uses the port, the lines wait in memory. Unplug the phone, put the key back in, and wait ten seconds **before** switching off or pressing MENU.

Each line starts with the seconds since the start of the module.

| What you see | Likely reason | What to do |
| --- | --- | --- |
| The radio stays, nothing happens | Damaged files, or wrong firmware | Check the version. Copy `FLYING` again and eject the key properly |
| Start screen, but the phone does nothing | Charge-only cable, phone locked | Another cable, unlock the phone, plug it in again |
| "Connection error" | The phone refused the USB configuration | Press MENU and start again |
| `no pairing files on the key` | `CPAIR` is incomplete | Follow [Installing](install.md) |
| `StartSession refused` | The phone has forgotten the pairing | Delete `PAIRED.TXT` from `CPAIR`, then tap Trust again |
| `chip NOT FOUND` or `BUS WEDGED` | The bus of the authentication chip is stuck | Switch the car fully off for a few minutes. A restart is not enough |
| `no /i2c0` and no sound | The car was started with the key in | Start without the key |
| Slow picture | `FAST.BIN` is missing | The log says `video: FAST.BIN requests the 400x240 profile` when it is used |

## A problem on a long drive

Look for lines that start with `health:`. There are two every 30 seconds, for example:

```
health: 17.4 fps shown, 523 decoded, slowest 76 ms, network pause 24 ms
health: sound 3750 packets, 0 bad, 0 lost, 0 gaps, 812 ms waiting, tx errors 0
```

- **`the unit stood still for N ms`** means that something more urgent than the whole module held the processor.
- A high **network pause** without that line points to a problem inside the module.
- **waiting** should stay under about 1.3 seconds, for hours.
- Lines with `mic:` show when the microphone was opened, closed and restarted.

## Before you share a log

It contains no sound, pictures, names or messages. It does contain your phone's model and iOS version and network addresses. Read it first, and never send the `CPAIR` folder.
