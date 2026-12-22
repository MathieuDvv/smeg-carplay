# Touch and keys

The front panel has its own small processor. Its messages reach the module through the kernel device `/DevKbd`. Reading there does not take them away from the original application.

| Message | Meaning |
| --- | --- |
| `80`, 7 bytes | Touch: X and Y with 12 bits each, and a flag for "finger on the glass" |
| `60`, `68` | Volume dial, one message per step |
| `01` | SRC on the dashboard |
| `3E` | SRC on the steering wheel |
| `00` | MENU |

## Touch

The panel reports on a square of 800 units with Y pointing up. The module converts that to the screen's 800×480 and sends it to the phone as a USB HID report over the event channel, as if a touch screen were plugged into the phone.

A slow moment may drop intermediate positions, but never the first contact or the release. A lost release would leave a finger pressed on the phone for ever. One place in the queue is always kept free for it.

## SRC is the Siri button

Both SRC buttons send the voice command key. Hold, speak, release, or just press once. The steering wheel sometimes forgets to report the release, so a second without news counts as one. If you press the other button in the meantime, the first one is released.

## MENU

MENU is never sent to the phone. It is the way back to the original system, handled by the most urgent task of the module.

## Reading only

The module sends **nothing** to the front panel. That processor also controls the amplifier and several resets, and an earlier experiment with a message that was not fully understood ended with a black screen and a loud pop.
