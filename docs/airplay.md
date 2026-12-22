# AirPlay

Behind the CarPlay start screen is an AirPlay receiver with a few extra messages. `airplay.inc` is a plain C version of the receiver in AllPlay. It allocates no memory and runs in the network task.

## Pairing

| | First time | Later |
| --- | --- | --- |
| Method | *Pair-setup*: SRP-6a with a 3072-bit group | *Pair-verify*: X25519 and Ed25519 |
| Result | Each side keeps the other's public key | Fresh keys for this session |

The SRP code is the fixed one that CarPlay uses for a wired accessory. The protection comes from the cable, the lockdown pairing and the authentication chip.

The accessory's own Ed25519 key is made by `tools/setup_key.py` and is different for everyone. The phone's public key is saved on the USB key as `CTRL.BIN`.

## Control

The control connection looks like RTSP with property lists as content. After pair-verify it is encrypted with ChaCha20-Poly1305. The phone asks for `/info`, the description of the accessory: screen size, sound formats, touch screen and buttons. Then it sets up streams.

| Type | Stream |
| ---: | --- |
| 110 | The screen, H.264 |
| 100 | Main sound: speech, calls, alerts, and the microphone in the other direction |
| 101 | Second sound: navigation voice over music |
| 102 | Music |

Every stream has its own key, derived from the session. Every video frame and every sound packet is checked before it is used, and a damaged one is counted and dropped.

## The description matters

The phone believes what `/info` says. A few lessons:

- The touch screen reports in 800×480 coordinates even when the picture is only 400×240.
- `FAST.BIN` is the same description with a smaller picture and 20 frames per second. If the phone never shows a picture with it, the module offers the full size on the next connection.
- Only uncompressed sound is really played. The phone chooses 48 kHz PCM for music.
