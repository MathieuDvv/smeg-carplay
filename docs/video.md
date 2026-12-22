# Video

The phone sends H.264, High profile. The processor in this unit is from another age, and has no video hardware the module could use.

## Decoder

[libavc](https://github.com/ittiam-systems/libavc), the decoder known from Android, runs in its plain C version. The local changes are small and listed in [third_party/README.md](../third_party/README.md):

- **Simple motion takes a shortcut.** Colour prediction has its own path when nothing moves, or only in one direction.
- **A block that did not move is not copied again** when the buffer already holds the same content.
- **The decoder reports which blocks may have changed.** That is the most valuable change, see below.

`python tools/build.py --selftest` builds a version that decodes 26 known pictures on the unit, or in an emulator, and compares every one with a checksum.

## Painting

The first version converted 384,000 pixels per frame and spent more time writing to memory than decoding. Three ideas solved that:

1. **Paint only what changed.** The decoder's map says which 16×16 blocks are different. With two screen buffers, each buffer needs its own list of stale blocks.
2. **Half the memory.** Video uses 16-bit RGB565 instead of 32-bit pixels.
3. **A quarter of the pixels.** With the fast profile the phone sends 400×240 and every pixel is written as a 2×2 square.

## Speed

Measured in the car with the 400×240 profile:

| | |
| --- | ---: |
| Pictures shown per second | 17 to 19 in normal use |
| Decoding one picture | about 25 to 30 ms |
| Painting | about 10 ms |
| From arrival to the screen | about 80 to 100 ms |

With the full 800×480 picture it was 7 to 11 per second. You can go back to it by deleting `CPAIR/FAST.BIN`. A still screen sends no new pictures, so a low number in the log is not always a problem.

## When it cannot keep up

H.264 pictures depend on each other, so none may be skipped in the decoder. The queue is only two pictures long. When it is full, the [network loop](network.md) slows the phone down. During a touch, the module may skip *painting* one picture if a newer one is already waiting.
