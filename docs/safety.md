# Safety

## For everyone

- **Set it up parked.** Do not install, pair, or look for a fault while driving. Follow the law of your country on screens in cars.
- **Turn the volume down before every start**, until you know how your car behaves.
- **Check the parking display** before relying on it. See [Parking sensors](parking.md).
- **It can stop at any time.** The unit may freeze or restart. Do not depend on it for navigation you cannot do without.
- **You are alone with your warranty.** The module leaves no code in the car, but the original launcher logs that it was used.
- A black or frozen screen: pull the key, switch the car fully off, wait a few minutes, start again.

## What the module does to the car

| | |
| --- | --- |
| Internal flash | No writes by the module. The original launcher adds lines to its own log |
| Original software | Its code is not patched. One byte of its memory, the volume step, is changed while CarPlay runs. Some of its iPod drivers are shut down until the next restart |
| Front-panel processor | Only listened to |
| Sound chip | Three fixed writes. The volume is set by the original application's own function. See [Audio](audio.md) |
| Authentication chip | Its documented registers |
| Vehicle network | Not accessed. The parking state is read from the original application's memory |

## For developers

**Never send bytes you have not decoded.** Two messages on this hardware look harmless and are not:

- To the front panel, channel 1, id 4, `00 00 04`: it looks like a keep-alive and resets a processor. The result was a black screen and a loud pop from the speakers.
- To the front panel, id `0x11`: it changes who owns the display and the sound path. It was never sent, and must not be.

Before a new write to a chip, find the place where the original software does the same, with the same value, in the same situation. Try it in an emulator if possible, then parked, with the volume down.

Never read registers of the authentication chip outside its documentation, and never use the `BootRom` action in a `.inf` file.
