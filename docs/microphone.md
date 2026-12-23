# Microphone

The hands-free microphone arrives on `/i2s3`. The module opens it **only** when the paired phone asks for it, for Siri or for a call, and closes it afterwards. No sample is stored or written to the log, and buffers are wiped after use.

## From the ring to the phone

The driver fills a ring of eight blocks of 1 KB in 42 ms. The player's priority would be too low for that, so the microphone task runs just above it.

Each block holds two channels at 48 kHz. One can be silent or inverted, so the task follows the louder one instead of mixing them. The result is converted to what the phone asked for:

| Use | Rate | Packet |
| --- | --- | --- |
| Siri | 24 kHz | 20 ms |
| Call | 8 or 16 kHz | 20 ms |
| Call | 48 kHz | 10 ms |

Each packet is encrypted and sent as RTP by the network task. One that is older than 60 ms is thrown away.

## Echo

The microphone hears the speakers, so without help the other person hears themselves again. In a call, the module compares the loudness of both over time:

1. **Delay.** Every 200 ms it looks for the delay at which the microphone follows the phone's sound best. Speech looks alike at many delays, so the results vote and the one that keeps coming back wins. Less than 300 ms is impossible, because the player holds back 341 ms.
2. **Suppression.** While only the other side speaks, the microphone is turned down by 30 dB, and for another 100 ms because the cabin rings on. It opens when you speak over it.
3. **The first seconds**, before the delay is known, use a simpler rule: quieter while the other side was just speaking.

It lowers the volume, it does not subtract the echo. In a simulated cabin with speech-like sound it takes away 25 dB, where 0.1.0 took 13 dB. The real cabin is harder.

## When it ends

- The phone closes the stream, or the connection is lost.
- Siri stops after 30 seconds.
- A call closes the microphone when the phone has sent no sound for 5 seconds, and opens it again when the sound returns.

## Surviving a hiccup

On a long drive the whole unit once stood still for a moment during a call. The capture ring overflowed, the module gave up, and the other person heard nothing for the rest of the call. Version 0.1.0 changes that:

- After a driver problem or a pause in a call, the microphone is closed properly and opened again, with a growing delay and at most five times in a row.
- Packet numbers continue by *time*. For the phone it looks like a short loss, not like a jump into the past.
- If the driver refuses to close, its buffer may still be in use by the hardware. The module then leaves the microphone alone until the next restart.

`test/mic_test.c` simulates a call with a driver error, a two second freeze and seven seconds of silence. This has **not** been confirmed in the car yet.
