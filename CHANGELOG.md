# Changelog

## 0.1.0

First public version.

### Works

Wired CarPlay with picture, touch, music, navigation voice, Siri, calls, volume dial, parking display, and return to the original system.

### Fixed since the last test drive

- **The microphone stopped for the rest of a call** after one hiccup of the capture device. It now recovers. A race that could end a healthy call is gone too.
- **Sound drifted away from the phone** by 2.7 seconds per hour, and would have lost packets after about 45 minutes.
- **The clock jumped** after 2 hours and 23 minutes.
- **Two development aids are gone** that could disturb the original application over time: a reader that took front-panel messages away from it, and two endless loops that measured idle time. They are the main suspects for a freeze of several seconds on a long drive. That is not proven, so the log now reports such a freeze.

### Removed

All test switches on the key, probes, register dumps, benchmarks, test tones and statistics.

### Not yet tested in a car

The cleaned build as a whole, microphone recovery, drift correction, and the new `tools/setup_key.py`. See [Testing](docs/testing.md).

### Known limits

- Firmware SMEG5.4.B.R8 only.
- No sound when the car is started with the key in.
- The phone's sound sometimes pauses for a moment on long trips. The reason is not known.
