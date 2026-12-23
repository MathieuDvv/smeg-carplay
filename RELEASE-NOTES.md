> [!CAUTION]
> **This is a vibecoded solution (written largely with an AI assistant), tested on ONE car only. I am not responsible for any bricked head unit, or for any other damage, loss or accident. No warranty. You use it entirely at your own risk.**

# SMEG CarPlay 0.1.2

Wired CarPlay on the original screen of a Peugeot 2008 with SMEG+ and firmware **SMEG5.4.B.R8**, started from a USB key and running in RAM.

| File | For |
| --- | --- |
| `smeg-carplay-0.1.2-key.zip` | The ready-made `FLYING` folder for the key |
| `smeg-carplay-0.1.2-source.zip` | The source, the documentation, and the tool that makes your own `CPAIR` folder. You need this one too |

Start with `docs/install.md` and `docs/safety.md`.

## New since 0.1.0

- The volume dial reaches the radio's own maximum and works together with its speed correction.
- A larger sound reserve, and sound goes ahead of the parking display being drawn.
- Stronger echo suppression in calls.
- If the phone does not answer when CarPlay starts, a new connection is made automatically.

**Tested:** In one 6-minute session in one car: music through three parking displays without a gap or a lost packet, volume steps 12 to 22 without fighting the radio, Siri, and a call of 3.5 minutes without lost sound. The other person still heard a slight echo, less than before. The car only moved a few metres.

**Not confirmed in a car yet:** the top volume steps, the speed correction while driving, the automatic reconnect (it was not needed), long drives, and `setup_key.py`. The dial now gets much louder than before. Treat the first run like a test: parked, starting with the volume down. The full list is in `CHANGELOG.md`.
