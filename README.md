[**Français**](docs/fr.md) · [Experimental release 0.1.2](https://github.com/MathieuDvv/smeg-carplay/releases/tag/v0.1.2) · [Discuss in English or French](https://github.com/MathieuDvv/smeg-carplay/discussions)

> [!CAUTION]
> **This is a vibecoded solution (written largely with an AI assistant), tested on ONE car only. I am not responsible for any bricked head unit, or for any other damage, loss or accident. No warranty. You use it entirely at your own risk.**

<p align="center"><img src="docs/images/banner.svg" alt="SMEG CarPlay" width="100%"></p>

<p align="center">
  <img alt="version 0.1.2" src="https://img.shields.io/badge/version-0.1.2-39d0b0">
  <img alt="licence GPL-3.0-or-later" src="https://img.shields.io/badge/licence-GPL--3.0--or--later-4f9dff">
  <img alt="firmware SMEG5.4.B.R8" src="https://img.shields.io/badge/firmware-SMEG5.4.B.R8-ffd479">
  <img alt="status experimental" src="https://img.shields.io/badge/status-experimental-ff7a7a">
</p>

**SMEG CarPlay** puts wired CarPlay on the original screen of a car that never had it: a Peugeot 2008 with a SMEG+ head unit.
You start the car, plug in a USB key, swap the key for your iPhone, and the car's own touch screen, speakers, microphone, volume dial and SRC button work with the phone.

There is no box to add and no wire to cut. The whole receiver, from the USB link to the H.264 decoder, is one C module of about 1 MB that runs in the head unit's RAM. Restart without the key, and the original system is back.

> [!WARNING]
> **This is an experiment on a real car, not a product.** It was developed on **one** car with **one** firmware version. It runs
> unofficial code in a device that also shows your parking sensors, and it writes to the sound processor. It can crash the unit,
> make a loud noise, or leave the screen black until the next restart. Try it parked, with the volume low, and read
> [Safety](docs/safety.md) first. Never operate it while driving. You use it at your own risk.

## What works

| | Status | Notes |
| --- | --- | --- |
| Picture | ✅ | 400×240 from the phone, doubled to the 800×480 screen. Up to 19 frames per second, fewer when a lot moves |
| Touch | ✅ | |
| Music and navigation voice | ✅ | 48 kHz stereo through the car's speakers |
| Volume dial | 🟡 | New in 0.1.2: the radio's own steps and speed correction, up to its own maximum. Tested in the car up to step 22 of 30 |
| Siri | ✅ | SRC on the dashboard or the steering wheel, or the button on the screen |
| Phone calls | 🟡 | Work. The other person can still hear a slight echo of themselves, less than in 0.1.0 |
| Parking sensors | ✅ | The original display takes the screen back while you reverse |
| Back to the original system | ✅ | Press MENU, or pull the key and restart |
| Key already in when the car starts | ❌ | No sound, and the unit sometimes restarts by itself. Always plug the key in *after* the radio is on |
| Wireless CarPlay, other firmware, other cars | ❌ | |

What was tested where is listed honestly in [Testing](docs/testing.md).

## How it works

```mermaid
flowchart LR
  key["USB key<br/>FLYING folder"] -->|the unit's own launcher| ram["Module in RAM"]
  phone["iPhone"] <-->|USB| link["USBMUX · TLS · iAP2"]
  chip["The car's own<br/>Apple chip"] --> link
  link --> net["USB network<br/>IPv6 · Bonjour"]
  net --> airplay["AirPlay receiver"]
  airplay --> video["H.264 decoder"] --> screen["Screen"]
  airplay --> audio["Sound queue"] --> speakers["Speakers"]
  touch["Touch · SRC"] --> airplay
  mic["Microphone"] --> airplay
  ram -.-> link
```

Each principle has its own short document:

| | |
| --- | --- |
| 🗺️ [Architecture](docs/architecture.md) | The map: files, tasks, who may do what |
| 🔑 [Starting from a key](docs/boot.md) | How the unit loads us into RAM, and how it goes back |
| 🔌 [USB and iAP2](docs/usb-and-iap2.md) | Getting the phone to talk to a car |
| 🔐 [The authentication chip](docs/mfi-chip.md) | The genuine Apple chip that was in the car all along |
| 🌐 [Network](docs/network.md) | Ethernet over USB, IPv6 and Bonjour |
| 📡 [AirPlay](docs/airplay.md) | Pairing, encryption and the streams |
| 🎞️ [Video](docs/video.md) | H.264 on an old PowerPC without vector instructions |
| 🔊 [Audio](docs/audio.md) | Clocks that drift, and a sound chip to respect |
| 🎙️ [Microphone](docs/microphone.md) | Siri, calls, and surviving a hiccup |
| 👆 [Touch and keys](docs/touch-and-keys.md) | Input from the front panel to the phone |
| 🅿️ [Parking sensors](docs/parking.md) | Giving the screen back at the right moment |

## Quick start

You need the exact firmware **SMEG5.4.B.R8**, a small FAT32 USB key, a data-capable phone cable, and a PC with Python 3 and OpenSSL 3.4 or newer.

**Using the prerelease?** Read [Safety](docs/safety.md) first. Download both the `-key.zip` and `-source.zip` files from [v0.1.2](https://github.com/MathieuDvv/smeg-carplay/releases/tag/v0.1.2). The key archive supplies `FLYING`. In the extracted source directory, run only the last command below to create your own pairing folder. Follow [Installing and pairing](docs/install.md) for the two visits to the car.

**Building from source?** Run all three commands.

```sh
pip install ziglang pillow
python tools/build.py            # makes build/key/FLYING
python tools/setup_key.py new    # makes my-key/CPAIR, your own identity
```

Copy `FLYING` and `CPAIR` to the root of the key and follow [Installing and pairing](docs/install.md). Pairing a new phone takes two visits to the car. After that, every trip is:

1. Start the car **without** the key and wait for the radio.
2. Plug in the key. After about 15 seconds the CarPlay start screen appears.
3. Pull the key out and plug in the phone, in the same USB port.

> [!CAUTION]
> `CPAIR` holds private keys that your phone trusts. Never publish it and never share a key or a zip that contains it.

## Good to know

- 📓 The module writes what happens to `CARPLAY.LOG` on the key. It contains no sound and no pictures, but it does describe your phone. See [Troubleshooting](docs/troubleshooting.md).
- 🧪 `python test/run.py` runs the module's own source files on a PC against a simulated sound chip, microphone and phone.
- 🤝 A report from another car or firmware is very welcome. Read [Contributing](CONTRIBUTING.md) first, above all the part about bytes nobody has decoded.

## Credits and licence

GPL-3.0-or-later, see [LICENSE](LICENSE). The iAP2 and AirPlay parts follow [AllPlay](https://github.com/UnmetDecade/AllPlay) (GPL-3.0), without which this project would not exist. Video uses libavc, networking uses lwIP, and cryptography uses Monocypher. Details are in [THIRD-PARTY.md](THIRD-PARTY.md).

This project is not affiliated with, or endorsed by, Apple, Peugeot, Citroën or Stellantis. CarPlay, iPhone and Siri are trademarks of Apple Inc. No firmware, key or artwork of any manufacturer is included.
