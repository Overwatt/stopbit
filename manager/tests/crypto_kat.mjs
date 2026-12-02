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
console.log("ok");
