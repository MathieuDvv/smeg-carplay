/* Independent wire check. Only synthetic PCM and a fixed test secret are used.
 * Optional, needs Node.js: node test/mic_wire.js */
const assert = require("node:assert/strict");
const crypto = require("node:crypto");
const { execFileSync } = require("node:child_process");
const os = require("node:os");
const path = require("node:path");
const source = String.raw`
#define main siri_tests
#include "test/airplay_test.c"
#undef main
int main(void) {
    ap.enc = ap.setup_done = ap.have_pair = ap.ev_up = mic_enabled = 1;
    for (unsigned i=0; i<32; ++i) ap.shared[i] = i;
    for (unsigned call=0;call<2;++call) {
        if (!call) assert(ap_send_command(NULL,1,1,2,1));
        stream_request("SETUP",9701230399061445290ULL,call ? 0x4000 : 0x40,call ? 2 : 1);
        assert(mic_call == call && mic_samples == 480 && mic_frame_ms == (call ? 10 : 20));
        assert(mic_epoch && mic_port == 58398);
        for (unsigned i=0;i<320;i++) {
            ub p[MIC_PACKET], data[MIC_PCM];
            for (unsigned j=0;j<MIC_SAMPLES;j++) {
                unsigned sample = ((i * MIC_SAMPLES + j) * 317u) & 65535;
                data[j*2] = sample>>8; data[j*2+1] = sample;
            }
            mic_packet(p,data,i,i*MIC_SAMPLES);
            for (unsigned j=0;j<sizeof p;j++) printf("%02x",p[j]);
            puts("");
        }
        stream_request("TEARDOWN",9701230399061445290ULL,0,0);
        assert(!mic_epoch);
    }
    return 0;
}
`;
const exe = path.join(os.tmpdir(), "smeg-carplay-mic-wire.exe");
const mono = "third_party/monocypher/src";
process.chdir(path.join(__dirname, ".."));
execFileSync("gcc", ["-O2", "-I.", "-I"+mono, "-I"+mono+"/optional", "-x", "c", "-",
    mono+"/monocypher.c", mono+"/optional/monocypher-ed25519.c", "-o", exe], {input:source});
const packets = execFileSync(exe, {encoding:"utf8", maxBuffer:2*1024*1024}).trim().split(/\r?\n/);
assert.equal(packets.length,640);
const key = crypto.hkdfSync("sha512", Buffer.from(Array.from({length:32},(_,i)=>i)),
    "DataStream-Salt9701230399061445290", "DataStream-Input-Encryption-Key", 32);
for (const [index,hex] of packets.entries()) {
    const i = index % 320;
    const p = Buffer.from(hex, "hex");
    assert.equal(p.length,996);
    assert.equal(p.readUInt16BE(0),0x8064);
    assert.equal(p.readUInt16BE(2),i);
    assert.equal(p.readUInt32BE(4),i*480);
    assert.equal(p.readUInt32BE(8),0);
    assert.equal(p.readBigUInt64LE(988),BigInt(index));
    const iv = Buffer.concat([Buffer.alloc(4),p.subarray(988)]);
    const cipher = crypto.createDecipheriv("chacha20-poly1305", key, iv, {authTagLength:16});
    cipher.setAAD(p.subarray(4,12));
    cipher.setAuthTag(p.subarray(972,988));
    const pcm = Buffer.concat([cipher.update(p.subarray(12,972)),cipher.final()]);
    for (let j=0;j<480;j++)
        assert.equal(pcm.readUInt16BE(j*2),((i*480+j)*317)&65535);
}
console.log("PASS independent decrypt of 640 MainAudio packets across 24 kHz Siri and 48 kHz telephony");
