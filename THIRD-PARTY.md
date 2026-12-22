# Third-party software

SMEG CarPlay is licensed under GPL-3.0-or-later. It contains or follows this work:

| Software | Used for | Licence | Where |
| --- | --- | --- | --- |
| [AllPlay](https://github.com/UnmetDecade/AllPlay) | `iap2.inc`, `airplay.inc`, `usbmux.inc`, the receiver description in `tools/setup_key.py`: ported to C or closely followed | GPL-3.0 | commit `9086b0d52c22e3cde3ff8e80872d9fba4590fb71` |
| [libavc](https://github.com/ittiam-systems/libavc) | H.264 decoding, with changes | Apache-2.0 | `third_party/libavc` |
| [lwIP](https://savannah.nongnu.org/projects/lwip/) 2.2.1 | IPv6, TCP and UDP | BSD 3-clause | `third_party/lwip` |
| [Monocypher](https://monocypher.org) 4.0.2 | X25519, Ed25519, ChaCha20-Poly1305, SHA-512 | BSD 2-clause or CC0 | `third_party/monocypher` |

The built module also contains a bitmap of the default font of [Pillow](https://python-pillow.org), Aileron Regular by Sora Sagano (CC0). The build tool draws it.

The built module uses functions of the head unit's own kernel, OpenSSL among them, at run time. None of that is included here.

Changes to third-party code are listed in [third_party/README.md](third_party/README.md).
