# Audio

```mermaid
flowchart LR
  net["Network task"] -->|"convert to 48 kHz stereo"| ring["512 KB queue<br/>(2.7 s)"]
  ring --> player["Player task"]
  player -->|"32 KB fragments"| dev["/sound/dsp_mp3cd"]
  dev --> dsp["SAF7741"] --> amp["Speakers"]
  dial["Volume dial"] --> volume["Volume task"]
  volume -->|"step 0 to 30"| radio["Original application"]
  radio --> dsp
```

## The queue

The sound driver wants fragments of 32 KB, 171 ms each. The driver holds six of them, one second. The player waits for seven before it starts, 1.2 seconds, or for two in a call where delay matters more. That is the reserve when the network or the whole unit stands still for a moment; 0.9 s was measured in the car. If the driver runs dry it repeats its last buffers, so the player overwrites them with silence when the phone stops.

When a call begins or ends, everything still in the queue is dropped. Otherwise the last second of music would play into the call. What the driver already holds still plays, and speech starts right behind it. Going back to music, the driver gets silence until the reserve is full again.

Music arrives as 48 kHz stereo. Calls arrive in 8, 16, 24 or 48 kHz mono. The 8 and 16 kHz ones go through a small filter that calculates the samples in between.

## Two clocks

The phone and the sound chip each have their own idea of 48,000 samples per second. Here they differ by about 740 millionths. That is nothing in a parking lot. On a long drive the queue grows by 2.7 seconds per hour, the sound falls behind, and after about 45 minutes packets are lost.

When too much is waiting, the player cuts out 10 to 30 ms. It looks for the length where the waves before and after the cut match best, and fades one into the other over 10 ms. On a long drive this happens about every 30 seconds. Version 0.1.0 merged two samples 47 times a second instead, which can be heard as a faint ticking. `test/player_test.c` plays two hours to check it.

## The sound chip

The original application has already initialised the chip, a SAF7741 on `/i2c0`. The module only selects the media input. These are **all** the bytes it sends itself:

| Bytes | Effect | When |
| --- | --- | --- |
| `0D 006A 0000 27`, `0D 006A 0000 70`, `0D 102C 00E5` | Select the media input, as the original application does | Once |

## Volume

The original application keeps running, and it stays in charge of the volume. It writes three registers, and the level is `(1000 - 104F) x 1050`:

| Step | `104F` | `1050` | `12FA` |
| --- | --- | --- | --- |
| 2 | `0FFF` | `0264` | `0000` |
| 12, where CarPlay starts at least | `0FE0` | `0199` | `0402` |
| 20 | `0F4A` | `0199` | `05D6` |
| 30, the radio's maximum | `0800` | `0199` | `07FF` |

It writes them again whenever the speed of the car changes, because its volume follows the speed. Two writers cannot share these registers:

- Up to 0.1.0 the module wrote its own values once. The next change of speed put the radio's lower volume back.
- 0.1.1 put its own values back every two seconds. The volume jumped up and down.

Now there is one writer. `src/volume.inc` changes the step the application works with, one byte in its memory, and calls the application's own function. That adds the speed correction and writes the registers. The addresses are only used when the code found there is exactly the one of SMEG5.4.B.R8. With any other firmware the volume is left alone.

Calls have their own step, 4 above the music, because voices arrive about 8 dB quieter. Turning the dial in a call changes only that one.

When the application chooses another step itself, for example in reverse, the module waits until it has finished and the parking display is gone. Then it returns to its own step. On leaving, the radio gets its own step back.

> [!CAUTION]
> Do not experiment with other registers. Other values and messages have caused a black screen and a very loud pop. A signal processor does exactly what it is told, at full power.

The module leaves the clock of the sound line alone, because the microphone shares it.
