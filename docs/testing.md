# Testing

## On a PC

```sh
python test/run.py        # needs gcc or clang
node test/mic_wire.js     # an independent check of the microphone packets
```

These compile the module's real source files against simulated hardware.

| Test | What it checks |
| --- | --- |
| `clock_test.c` | The millisecond clock keeps going after hours. It once jumped back after 2 h 23 min |
| `touch_test.c` | Every press gets its release, also with full queues and lost events |
| `airplay_test.c` | SRP and the encrypted control channel against known values |
| `mic_test.c` | Conversion, gaps in the ring, echo, and a call that survives an error, a freeze and a silence |
| `player_test.c` | Two hours of music with drifting clocks, starving, volume limits, and the exact bytes sent to the sound chip |

## On the unit or in an emulator

`python tools/build.py --selftest` adds a decoder test that compares 26 pictures and their painted result with checksums. `--selftest-half` does the same for the 400×240 path. The result is in `CARPLAY.LOG`. Rebuild without the option for normal use.

The emulator used during development is a modified QEMU with the original firmware. Neither can be included here.

## What was verified for 0.1.0

| | PC | Emulator | Car |
| --- | :---: | :---: | :---: |
| Start from the key, return to the original system | | ✅ | ✅ ¹ |
| No flash writes besides the launcher's log | | ✅ | |
| Decoder and painter, both sizes | | ✅ | ✅ ¹ |
| USB, iAP2, chip, network, AirPlay with a real iPhone | | | ✅ ¹ |
| Touch, dial, Siri, music, parking display | part | | ✅ ¹ |
| Microphone recovery during a call | ✅ | | **not yet** |
| Clock drift and long drives | ✅ | | **not yet** |
| `tools/setup_key.py` | ✅ ² | | **not yet** |

¹ With the last development build. 0.1.0 is the same code after a thorough clean-up. **The cleaned build itself has not been in a car yet**, so treat the first run like a test: parked, with the volume down.

² It makes the same receiver description as the one used in the car, and valid certificates.
