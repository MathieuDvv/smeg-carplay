#!/usr/bin/env python3
"""Prepare the CPAIR folder of the USB key. Needs the openssl program.

    python tools/setup_key.py new                 make this accessory's own identity (once)
    python tools/setup_key.py pair DEVKEY.XML     make the pairing certificates for your phone

The result is my-key/CPAIR: copy it to the root of the key. It holds private keys that are valid for your phone.
NEVER publish it, never send it to anyone, never commit it (git ignores my-key/).
"""
import base64, datetime, os, plistlib, re, subprocess, sys, tempfile, uuid
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "my-key" / "CPAIR"

# ---- what the accessory tells the phone ----
mac = "02:00:50:45:55:01"          # a made-up, locally administered address; the module uses the same one
W, H = 800, 480
def finger(x, y):
    """One finger of the touch screen report: identifier, tip switch, 16-bit X and Y."""
    return bytes([0x05,0x0d,0x09,0x22,0xa1,0x02, 0x09,0x38,0x75,0x08,0x95,0x01,0x81,0x02, 0x15,0x00,0x25,0x01,0x09,0x33,0x75,0x01,0x95,0x01,0x81,0x02, 0x95,0x07,0x81,0x03,
                  0x05,0x01,0x26,x&255,x>>8, 0x09,0x30,0x75,0x10,0x95,0x01,0x81,0x02, 0x26,y&255,y>>8, 0x09,0x31,0x81,0x02,0xc0])

touch = bytes([0x05,0x0d,0x09,0x04,0xa1,0x01]) + finger(W,H) + finger(W,H) + bytes([0xc0])
knob = bytes([0x05,0x01,0x09,0x08,0xa1,0x01, 0x05,0x09,0x09,0x01,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x01,0x81,0x02, 0x05,0x0c,0x0a,0x23,0x02,0x0a,0x24,0x02,0x95,0x02,0x81,0x02,
              0x95,0x05,0x81,0x01, 0x05,0x01,0x09,0x01,0xa1,0x00, 0x09,0x30,0x09,0x31,0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x02,0x81,0x02,0xc0, 0x09,0x38,0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x01,0x81,0x06,0xc0])
media = bytes([0x05,0x0c,0x09,0x01,0xa1,0x01, 0x15,0x00,0x25,0x07,0x05,0x0c, 0x0a,0x00,0x00,0x0a,0xb0,0x00,0x0a,0xb1,0x00,0x0a,0xcd,0x00, 0x0a,0xb5,0x00,0x0a,0xb6,0x00,0x0a,0x9e,0x02,0x0a,0xcf,0x00, 0x75,0x08,0x95,0x01,0x81,0x00,0xc0])
tele = bytes([0x05,0x0b,0x09,0x07,0xa1,0x01, 0x15,0x00,0x25,0x11,0x05,0x0b, 0x09,0x00,0x09,0x20,0x09,0x21,0x09,0x26,0x09,0x2f, 0x09,0xb0,0x09,0xb1,0x09,0xb2,0x09,0xb3,0x09,0xb4,0x09,0xb5,
              0x09,0xb6,0x09,0xb7,0x09,0xb8,0x09,0xb9,0x09,0xba,0x09,0xbb, 0x05,0x07,0x09,0x2a, 0x75,0x08,0x95,0x01,0x81,0x00,0xc0])
DISP = 'b7e6c5a0-1111-4000-8000-000000000001'


def hid(uid, name, desc):
    return {'hidProductID': 1, 'hidVendorID': 2, 'hidCountryCode': 0, 'uuid': '%x' % uid, 'name': name, 'displayUUID': DISP, 'hidDescriptor': desc}


area = {'widthPixels': W, 'heightPixels': H, 'originXPixels': 0, 'originYPixels': 0, 'safeArea': {'widthPixels': W, 'heightPixels': H, 'originXPixels': 0, 'originYPixels': 0, 'drawUIOutsideSafeArea': True}}
# AirPlay audio format bits: 48 kHz stereo, 48 kHz mono, Opus, AAC
pcm48, pcmm48, opus, aac48 = 0x3fc | 0xc000, 0x154 | 0x4000, 0x70000000, 0x800000


def af(t, at, out, inp=0):
    d = {'type': t, 'audioType': at, 'audioOutputFormats': out}
    if inp: d['audioInputFormats'] = inp
    return d


def receiver_info(pi, pk):
    """The answer to the phone's first question, GET /info: who we are, the display, the sounds and the inputs."""
    return {
      'sourceVersion': '950.7.1', 'features': 0x615653AEE2, 'statusFlags': 4, 'model': 'AllPlay1,1', 'manufacturer': 'AllPlay', 'name': 'AllPlay', 'deviceID': mac,
      'bluetoothIDs': [mac], 'pi': pi, 'pk': pk, 'srcvers': '950.7.1', 'protovers': '1.1', 'rightHandDrive': False, 'keepAliveLowPower': False, 'keepAliveSendStatsAsBody': False,
      'extendedFeatures': ['vocoderInfo', 'enhancedRequestCarUI'],
      'modes': {'resources': [{'resourceID': i, 'transferType': 1, 'transferPriority': 100, 'takeConstraint': 100, 'borrowConstraint': 100, 'unborrowConstraint': 100} for i in (1, 2)],
                'appStates': [{'appStateID': 2, 'state': False}, {'appStateID': 1, 'speechMode': -1}, {'appStateID': 3, 'state': False}]},
      'audioFormats': [af(100, 'compatibility', pcm48, pcmm48), af(101, 'compatibility', pcm48), af(100, 'default', pcm48 | opus, pcmm48 | opus), af(100, 'alert', pcm48 | opus), af(100, 'media', pcm48),
                       af(100, 'telephony', pcmm48 | opus, pcmm48 | opus), af(100, 'speechRecognition', pcmm48 | opus, pcmm48 | opus), af(101, 'default', pcm48 | opus), af(102, 'media', aac48)],
      'audioLatencies': [{'type': t, 'audioType': a, 'inputLatencyMicros': 0, 'outputLatencyMicros': 0} for t, a in ((100,'default'),(100,'media'),(100,'telephony'),(100,'speechRecognition'),(100,'alert'),(101,'default'),(102,'default'))],
      'displays': [{'uuid': DISP, 'type': 110, 'maxFPS': 15, 'widthPixels': W, 'heightPixels': H, 'widthPhysical': 0, 'heightPhysical': 0, 'features': 0x0A, 'primaryInputDevice': True, 'viewAreas': [area], 'initialViewArea': 0}],
      'hidDevices': [hid(0x2a2a2a2a, 'AllPlay Touchscreen', touch), hid(0x2a2a2a2b, 'AllPlay Knob', knob), hid(0x2a2a2a2c, 'AllPlay Media', media), hid(0x2a2a2a2d, 'AllPlay Telephony', tele)],
    }


def fast_profile(info):
    """The same receiver with a 400x240 picture at 20 fps. The module doubles it to 800x480: far less work for the decoder."""
    info = plistlib.loads(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
    display, = info["displays"]
    view, = display["viewAreas"]
    for rect in (display, view, view["safeArea"]):
        assert (rect["widthPixels"], rect["heightPixels"]) == (W, H)
        rect.update(widthPixels=W // 2, heightPixels=H // 2)
    display["maxFPS"] = 20               # touch reports stay in 800x480 coordinates
    return info


# ---- openssl ----
def openssl(*args, data=None):
    try:
        run = subprocess.run(["openssl", *map(str, args)], input=data, capture_output=True)
    except FileNotFoundError:
        sys.exit("the openssl program was not found")
    if run.returncode:
        raise RuntimeError("openssl %s failed:\n%s" % (args[0], run.stderr.decode(errors="replace")))
    return run.stdout


def ed25519_public(seed):
    der = bytes.fromhex("302e020100300506032b657004220420") + seed
    return openssl("pkey", "-inform", "DER", "-pubout", "-outform", "DER", data=der)[-32:]


def write_new(name, data):
    OUT.mkdir(parents=True, exist_ok=True)
    with (OUT / name).open("xb") as file:
        file.write(data)


def new():
    if (OUT / "ACC.BIN").exists() or (OUT / "IDS.TXT").exists():
        sys.exit("%s already holds an identity. A new one would make every paired phone unknown, so nothing was changed." % OUT)
    seed, pi = os.urandom(32), str(uuid.uuid4())
    info = receiver_info(pi, ed25519_public(seed))
    for name, content in (("INFO.BIN", info), ("FAST.BIN", fast_profile(info))):
        data = plistlib.dumps(content, fmt=plistlib.FMT_BINARY, sort_keys=False)
        assert len(data) < 4095, "too large for the module"
        write_new(name, data)
    write_new("ACC.BIN", seed + pi.encode())
    write_new("IDS.TXT", ("%s\r\n%s\r\n" % (uuid.uuid4(), uuid.uuid4())).upper().encode())
    print("made", OUT)


def phone_public_key(path, spki):
    """The phone's RSA key from the reply the module saved on the key as DEVKEY.XML, converted to the usual PEM form."""
    found = re.search(r"<key>Value</key>\s*<data>(.*?)</data>", Path(path).read_text(errors="replace"), re.S)
    if not found:
        sys.exit("%s holds no key. Plug the unlocked phone in once more to have it written again." % path)
    raw = base64.b64decode(re.sub(r"\s+", "", found.group(1)))
    form = [] if raw.lstrip().startswith(b"-----BEGIN") else ["-inform", "DER"]
    try:
        spki.write_bytes(openssl("rsa", "-RSAPublicKey_in", *form, "-pubin", "-pubout", data=raw))
    except RuntimeError:
        spki.write_bytes(openssl("pkey", *form, "-pubin", "-pubout", data=raw))


def pair(devkey):
    if not (OUT / "IDS.TXT").exists():
        sys.exit("run 'new' first")
    if (OUT / "DEVC.PEM").exists():
        sys.exit("%s already holds certificates. Move them away first if you really want new ones." % OUT)
    start = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=1)      # a phone's clock may be a little behind
    stamp = lambda when: when.strftime("%Y%m%d%H%M%SZ")
    common = ["-set_serial", "0", "-not_before", stamp(start), "-not_after", stamp(start + datetime.timedelta(days=3650)), "-sha256"]
    leaf = "basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\n"
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        path = lambda name: temp / name
        phone_public_key(devkey, path("phone.pem"))
        path("leaf.cnf").write_text(leaf)
        path("phone.cnf").write_text(leaf + "subjectKeyIdentifier=hash\n")
        for name in ("rootk.pem", "hostk.pem"):
            openssl("genrsa", "-traditional", "-out", path(name), "2048")
        openssl("req", "-x509", "-new", "-key", path("rootk.pem"), "-subj", "/", *common,
                "-addext", "basicConstraints=critical,CA:TRUE", "-out", path("rootc.pem"))
        openssl("req", "-new", "-key", path("hostk.pem"), "-subj", "/", "-out", path("host.csr"))
        issuer = ["-CA", path("rootc.pem"), "-CAkey", path("rootk.pem")]
        openssl("x509", "-req", "-in", path("host.csr"), *issuer, *common, "-extfile", path("leaf.cnf"), "-out", path("hostc.pem"))
        openssl("x509", "-new", "-force_pubkey", path("phone.pem"), "-subj", "/", *issuer, *common,
                "-extfile", path("phone.cnf"), "-out", path("devc.pem"))
        openssl("verify", "-CAfile", path("rootc.pem"), "-partial_chain", path("devc.pem"))
        for name in ("ROOTC.PEM", "ROOTK.PEM", "HOSTC.PEM", "DEVC.PEM"):
            write_new(name, path(name.lower()).read_bytes().replace(b"\r\n", b"\n"))
    print("made the certificates in", OUT)


if __name__ == "__main__":
    if sys.argv[1:] == ["new"]:
        new()
    elif len(sys.argv) == 3 and sys.argv[1] == "pair":
        pair(sys.argv[2])
    else:
        sys.exit(__doc__)
