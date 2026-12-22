# Audio

```mermaid
flowchart LR
  net["Network task"] -->|"convert to 48 kHz stereo"| ring["512 KB queue<br/>(2.7 s)"]
  ring --> player["Player task"]
  player -->|"32 KB fragments"| dev["/sound/dsp_mp3cd"]
  dev --> dsp["SAF7741"] --> amp["Speakers"]
  dial["Volume dial"] --> player
```

## The queue

The sound driver wants fragments of 32 KB, 171 ms each. The player waits for four of them before it starts, or two in a call where delay matters more. If the driver runs dry it repeats its last buffers, so the player overwrites them with silence when the phone stops.

When a call begins or ends, everything still in the queue is dropped. Otherwise the last second of music would play into the call.

Music arrives as 48 kHz stereo. Calls arrive in 8, 16, 24 or 48 kHz mono. The 8 and 16 kHz ones go through a small filter that calculates the samples in between.

## Two clocks

The phone and the sound chip each have their own idea of 48,000 samples per second. Here they differ by about 740 millionths. That is nothing in a parking lot. On a long drive the queue grows by 2.7 seconds per hour, the sound falls behind, and after about 45 minutes packets are lost.

When too much is waiting, the player now merges two neighbouring samples into one, once in 1024. That is too rare to hear and quickly brings the queue back. `test/player_test.c` plays two hours to check it.

## The sound chip

The original application has already initialised the chip, a SAF7741 on `/i2c0`. The module only selects the media input, corrects two gain values and moves one volume register. These are **all** the bytes it ever sends:

| Bytes | Effect | When |
| --- | --- | --- |
| `0D 006A 0000 27`, `0D 006A 0000 70`, `0D 102C 00E5` | Select the media input, as the original application does | Once |
| `0D 104F 0FE0`, `0D 12FA 0402` | Release a gain that is held low. The original software writes the same values itself | Once, when sound is ready |
| `0D 1050 hh hh` | Volume, never above `0800`, the top of the original curve | On a turn of the dial |

> [!CAUTION]
> Do not experiment with other registers. Other values and messages have caused a black screen and a very loud pop. A signal processor does exactly what it is told, at full power.

The module leaves the clock of the sound line alone, because the microphone shares it.
