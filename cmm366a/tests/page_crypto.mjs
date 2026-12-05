// The page's crypto (web/index.html, between "crypto: begin" and "crypto: end") against values
// from tools/stopbitlib.py: the sign-in key, a signed request, and the pads.
//   node tests/page_crypto.mjs        (from cmm366a/)
import { readFileSync } from "node:fs";
import assert from "node:assert/strict";
const page = readFileSync(new URL("../web/index.html", import.meta.url), "utf8");
const parts = page.split("/* crypto: begin */");
assert.equal(parts.length, 2, "one crypto: begin marker");
const src = parts[1].split("/* crypto: end */")[0];
const c = new Function(src + ";return {sha,hmac,pbkdf2,cat,utf,hex,unhex,ROUNDS}")();
assert.equal(c.ROUNDS, 30000);
const key = c.pbkdf2(c.utf("correct horse"), c.unhex("00112233445566778899aabbccddeeff"), c.ROUNDS);
assert.equal(c.hex(key), "8f659a906bdf3c8b91b1a1b35ddd97ea6f39a6f16ce9061f427fb9dca18d7195");
const nonce = "0123456789abcdef0123456789abcdef";
const sha = c.hex(c.sha(c.utf("mqtt_host=192.0.2.7\npoll_s=10")));
assert.equal(sha, "0df647d4afef9e8c8734ee1ee2db035ff55fd5c339aa6f48f1e7778aead76712");
assert.equal(c.hex(c.hmac(key, c.utf(nonce + "\nPOST /api/config\n" + sha))),
  "4a86f4bda931e836c70572fde683ab0493c1e6e37b5358f6e468a2e7c686d8ea");
assert.equal(c.hex(c.hmac(key, c.utf("newkey\n" + nonce))),
  "2fce80aa12b32de052a32857e77f988c7371ef400acef1707ec764dd5952de17");
const pw = new Uint8Array(64); pw.set(c.utf("s3cret pass"));
const pad = c.cat(c.hmac(key, c.utf("mqttpw0\n" + nonce)), c.hmac(key, c.utf("mqttpw1\n" + nonce)));
assert.equal(c.hex(pw.map((x, i) => x ^ pad[i])),
  "433c257b238c9510d9faf4e9f5625732e7a59e698a59b956c4184da3a5841dca" +
  "34de07d6c4fbf45a09df5a16a3718f765a99ff65bc72b2733941acfe17fecc87");
console.log("page crypto: ok");
