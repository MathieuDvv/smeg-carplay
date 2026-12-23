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
| `player_test.c` | Two hours of music with drifting clocks, starving, network pauses, the volume next to the original application, and the exact bytes sent to the sound chip |
| `session_test.c` | A phone that stays silent, refuses, is unplugged or answers: a new connection is made when it helps, and a live one is left alone |

## On the unit or in an emulator

`python tools/build.py --selftest` adds a decoder test that compares 26 pictures and their painted result with checksums. `--selftest-half` does the same for the 400×240 path. The result is in `CARPLAY.LOG`. Rebuild without the option for normal use.

The emulator used during development is a modified QEMU with the original firmware. Neither can be included here.

## What was verified for 0.1.2

| | PC | Emulator | Car |
| --- | :---: | :---: | :---: |
| Start from the key, return to the original system | | ✅ | ✅ ¹ |
| No flash writes besides the launcher's log | | ✅ | |
| Decoder and painter, both sizes | | ✅ | ✅ ¹ |
| USB, iAP2, chip, network, AirPlay with a real iPhone | | | ✅ ¹ |
| Touch, dial, Siri, music, parking display | part | | ✅ ¹ |
| Microphone recovery during a call | ✅ | | **not confirmed** |
| Music while the parking display appears | part | | ✅ |
| Volume steps up to the radio's maximum | ✅ | | up to step 22 of 30 |
| Volume next to the speed correction of the radio | ✅ | | **not confirmed** |
| No repeated sound after a call or a pause | ✅ | | **not confirmed** |
| Stronger echo suppression | ✅ | | less echo, not gone |
| Clock drift and long drives | ✅ | | **not confirmed** |
| New connection when the phone does not answer | ✅ | | **not confirmed** |
| `tools/setup_key.py` | ✅ ² | | **not confirmed** |

¹ 0.1.0 has been in the car: picture, touch, a call, and music worked, but the volume was too low, there was an echo in calls, and music stuttered at times. 0.1.1 got loud enough, but the volume jumped up and down and the sound was worse. 0.1.2: In one 6-minute session in one car: music through three parking displays without a gap or a lost packet, volume steps 12 to 22 without fighting the radio, Siri, and a call of 3.5 minutes without lost sound. The other person still heard a slight echo, less than before. The car only moved a few metres. **The rest of its fixes is not confirmed**, so treat the first run like a test: parked, starting with the volume down. The dial now reaches much louder levels than before.

² It makes the same receiver description as the one used in the car, and valid certificates.
