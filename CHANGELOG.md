# Changelog

## 0.1.2

### Fixed

- **The volume jumped up and down.** The original application changes the volume with the speed of the car, and 0.1.1 fought against it. Now only the original application writes the volume, and CarPlay tells it which step to use. The speed correction of the radio works in CarPlay too.
- **Repeated sound after a short standstill.** The player now keeps 1.2 seconds in reserve instead of 0.7, and no longer puts in silence while there is enough left to play. The volume has its own task, so the slow connection to the sound chip cannot hold up the music.
- **A second without music whenever the parking display appeared.** The original application drew it ahead of our network and sound. Sound, network and microphone now go first.
- **CarPlay did not start and stayed that way.** A phone sometimes accepts the connection and then says nothing, or closes it at once. We waited up to two minutes or gave up. Now a new connection is made after 8 seconds, up to 20 times. Why the phone does this is not known.
- **The end of a call was repeated when music came back.** While the reserve filled up again, the sound driver ran dry and played its last buffers in a loop. It now gets silence.
- **Less delay at the start of a call.** Speech no longer waits behind music that is still playing.

Every late sound write is now in the log with its time.

### Tested in a car

In one 6-minute session in one car: music through three parking displays without a gap or a lost packet, volume steps 12 to 22 without fighting the radio, Siri, and a call of 3.5 minutes without lost sound. The other person still heard a slight echo, less than before. The car only moved a few metres.

Not confirmed yet: the top volume steps, the speed correction while driving, the automatic reconnect (it was not needed), long drives, and `setup_key.py`.

## 0.1.1

### Fixed

- **The volume dial could not get loud.** It ended 22 dB below the radio's own maximum, in every version so far. It now uses the radio's own 31 steps, up to the top one.
- **Volume changed by itself.** The original application sets its own volume around parking beeps. CarPlay's volume is now put back afterwards. The radio gets its own volume back on leaving.
- **Calls were quieter than music.** They have their own volume now, and start 4 steps higher.
- **Echo in calls** is suppressed more strongly, and a wrong delay is no longer believed.
- **Possible ticking in music.** The clock correction of 0.1.0 worked 47 times a second while it was active. It is now one matched cut about every 30 seconds. Whether this was the stutter heard in the car is not proven, so the log also reports late sound writes.

### Not yet tested in a car

Everything above.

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
