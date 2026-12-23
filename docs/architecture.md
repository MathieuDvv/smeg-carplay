# Architecture

The module is one relocatable VxWorks object, `flying.out`. It runs beside the original application: same kernel, same memory, no isolation. Everything follows from that. It has to be polite with devices it shares, and it may never block a task that the car needs.

## The unit

| | |
| --- | --- |
| Processor | PowerPC e300 (MPC5121e family), no vector instructions |
| System | VxWorks, 500 clock ticks per second |
| Screen | 800×480, driven by the processor's display unit (DIU) |
| Sound | SAF7741 signal processor, set up by the original application |
| Memory | Cached, but slow: about 160 MB/s for data that is not in the cache |

## One compilation unit

`src/carplay.c` includes one `.inc` file per topic, in the order in which they need each other. This keeps the calls between them cheap and the kernel's symbol table clean. lwIP and libavc have their own object files, behind `cpnet.c` and `avcport/avcwrap.c`.

| File | Topic |
| --- | --- |
| `carplay.c` | Entry point, start of the tasks |
| `log.inc` | Shared state, time, log, files on the key |
| `display.inc` | Screen buffers and the display unit |
| `usb.inc` | Finding the phone on the stock USB stack |
| `usbmux.inc`, `lockdown.inc`, `session.inc` | The tunnel to the phone, pairing, TLS |
| `iap2.inc`, `mfi.inc` | The accessory protocol and the authentication chip |
| `ncm.inc`, `cpnet.c` | Network over USB, lwIP glue |
| `airplay.inc` | The AirPlay receiver |
| `video.inc`, `avcport/` | Decoding and painting |
| `audio.inc`, `player.inc` | The sound queue and the sound device |
| `volume.inc` | The volume, through the original application |
| `mic.inc` | The microphone |
| `touch.inc` | Touch, SRC, MENU, volume dial |
| `parking.inc`, `screen.inc` | Parking display, start screens, the way back |
| `health.inc` | One status report every 30 seconds |

## Tasks

A lower number is more urgent. The order is the result of real problems, not of taste.

| Task | Priority | Why there |
| --- | ---: | --- |
| `tCarKeys` | 80 | MENU must always work |
| `tCarHealth` | 90 | Must notice when the others are held up. Almost never runs |
| `tCarUsb` | 100 | Attach and detach, then the iAP2 conversation |
| `tCarNcm` | 110, then 94 | The network loop feeds everything below. It moves up when sound begins to flow, after the heavy arithmetic of pairing |
| `tCarChip` | 110 | Only needed while connecting |
| `tCarMic` | 95 | Its hardware ring turns over in 42 ms |
| `tCarAudio` | 96 | Above video, and above the drawing of the original application. That takes a whole second when the parking display appears |
| `tCarVolume` | 97 | It uses the sound chip together with the original application and may not be held up in between |
| `tCarUi` | 120 | Start screens, parking, key removal |
| `tCarVid` | 125 | Takes all the time that is left |
| `tCarFile` | 140 | Log and saved files |
| `tCarClaim` | 250 | Sleeps. Its name marks the module as already running |

## Who may do what

These rules replace most locks:

- Only the **network task** calls lwIP. Touch, microphone and video hand their data over in small queues.
- Only the **player** moves the read end of the sound queue. Only the network task moves the write end.
- Only the **file task** writes files, and only on the key.
- A chip transfer runs in its own worker with a time limit, because the stock driver can wait forever.
- Nothing waits in an endless loop. A task that spins, even at the lowest priority, takes time from the original application.

## Rules the project keeps

1. Nothing of ours is written to internal flash.
2. No stock code is patched.
3. There is always a way back to the original system.
4. No message to the front panel, and no write to the sound chip, whose meaning is not known. See [Safety](safety.md).
