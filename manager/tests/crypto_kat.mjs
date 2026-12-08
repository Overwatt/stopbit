// The page's crypto (manager/web/crypto.js) against the known answers tests/test_stopbitlib.py uses:
// the sign-in key, a request signature, and a key sent under the XOR pad.   node manager/tests/crypto_kat.mjs
import { createRequire } from "node:module";
import assert from "node:assert/strict";
const require = createRequire(import.meta.url);
const c = require("../web/crypto.js");
const key = c.pbkdf2(c.utf("correct horse"), c.unhex("00112233445566778899aabbccddeeff"), c.ROUNDS);
assert.equal(c.hex(key), "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195");
const sha = c.hex(c.sha(c.utf("port1.baud=9600")));
assert.equal(sha, "13314c3f52d054b7c2c2a927dc2d196bab78f6ecf8967a5e84fa5cf450b21161");
assert.equal(c.hex(c.hmac(key, c.utf("0123abcd\nPOST /api/config\n" + sha))),
  "88e085f476a2e059a6d446b41a32c71961a06572fbe7ae6b35cae97d6c92f69d");
const pad = c.hmac(key, c.utf("unitkey\n0123abcd"));
assert.equal(c.hex(Uint8Array.from({length: 32}, (_, i) => i ^ pad[i])),
  "57814ce512dd9e0d9aa8599e48e1a900144720b0376b6463b770b243e6c1148c");
// The MQTT password: cmm.pads(key, "0123abcd") XOR "s3cret-Pass" zero-padded to 64 bytes, made with
//   cd manager && python3 -c 'import sys; sys.path[:0]=["../tools","."]; from stopbit_manager import cmm; k=bytes.fromhex("8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195"); p=b"s3cret-Pass"; print(bytes(a^b for a,b in zip(p+bytes(64-len(p)),cmm.pads(k,"0123abcd"))).hex())'
assert.equal(c.hex(c.mqttEnc(key, "0123abcd", c.utf("s3cret-Pass"))),
  "9c1e98d7524c4fc8319d5c39b45aa8290065f05213a7d9925f1688145f30d0847d3f5d4ed46f1e30e7ef06315b491cb5384065fd74356aaf741aa60b0451462e");
console.log("ok");
