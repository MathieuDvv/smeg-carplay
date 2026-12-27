# Installing and pairing

[Guide en français](installation-fr.md)

## Before you start

- The firmware must be exactly **SMEG5.4.B.R8**. The module uses fixed addresses of that version, and on another one it could do anything. **Do not count on the unit to refuse it.** The `--firmware` option of `build.py` is for developers who have adapted those addresses.
- Use a small USB key, formatted as FAT32.
- Read [Safety](safety.md).

## 1. Prepare the key on a PC

If you downloaded both [v0.1.2 archives](https://github.com/MathieuDvv/smeg-carplay/releases/tag/v0.1.2), extract them separately. Use the `FLYING` folder from the key archive instead of `build/key/FLYING`. Run only the last command below from the extracted source directory. To build the module yourself, run all three.

```sh
pip install ziglang pillow
python tools/build.py
python tools/setup_key.py new
```

Copy `build/key/FLYING` and `my-key/CPAIR` to the root of the key:

```
FLYING/  doctor_smeg_plus_i.inf  flying.out  flying.out.inf
CPAIR/   ACC.BIN  FAST.BIN  IDS.TXT  INFO.BIN
```

`setup_key.py` needs the `openssl` program, version 3.4 or newer. On Windows, the one that comes with Git works if it is recent enough.

## 2. First visit: read the phone's public key

1. Park. Turn the volume down. Start the car without the key and wait for the radio.
2. Plug in the key and wait for the start screen, about 15 seconds.
3. Pull out the key. Unlock the iPhone and plug it into the same port. Wait half a minute. There is no CarPlay yet.
4. Unplug the phone, put the key back in, and wait ten seconds. The file `DEVKEY.XML` is now on the key.
5. Press MENU, and pull out the key while the unit restarts.

Back on the PC:

```sh
python tools/setup_key.py pair E:/DEVKEY.XML
```

Use your key's own path. Copy the four new `.PEM` files from `my-key/CPAIR` into `CPAIR` on the key.

## 3. Second visit: trust

1. Start the module as before and plug in the unlocked phone.
2. Tap **Trust**, enter the passcode, then allow CarPlay.
3. The CarPlay screen appears.
4. At the end, unplug the phone and put the key back in for ten seconds, so that the pairing and the log can be saved.

## Every trip

1. Start the car **without** the key and wait for the radio.
2. Plug in the key and wait for the start screen.
3. Pull it out and plug in the phone. You have about two minutes before the unit returns to the original system.

Unplug the phone and plug it in again as often as you like. MENU ends CarPlay.

## Files on the key

| File | What it is | Secret |
| --- | --- | :---: |
| `CPAIR/ACC.BIN` | Your accessory's private key | 🔒 |
| `CPAIR/ROOTK.PEM` | Private key of the pairing | 🔒 |
| `CPAIR/IDS.TXT`, other `.PEM` files | Pairing identity | 🔒 |
| `CPAIR/INFO.BIN`, `FAST.BIN` | Description of the receiver, with your public key. Delete `FAST.BIN` for the slower 800×480 picture | |
| `CPAIR/PAIRED.TXT`, `CTRL.BIN` | Written by the module after pairing | 🔒 |
| `CPAIR/CHIPCERT.BIN` | Certificate of the car's chip, saved for diagnosis | 🔒 |
| `CARPLAY.LOG` | The log | read before sharing |

To remove everything, forget the key. The car has nothing to uninstall.
