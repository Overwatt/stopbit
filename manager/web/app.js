"use strict";
/* Stopbit Manager: the page. Every call to the app's API is a signed POST, as the gateways take
   them (manager/tests/client.py is the reference client); the crypto is in crypto.js. The page
   renders what the API returns; every change is shown before and after and waits for Apply.
   Sections: helpers, signing, sign-in, tabs, jobs and reviews, then one section per tab. */

/* ---- helpers ---- */
const $ = id => document.getElementById(id);
const sleep = ms => new Promise(r => setTimeout(r, ms));
/* Let a message paint before PBKDF2 holds the page for a moment (no frames come while the tab is hidden). */
const paint = () => new Promise(r => { requestAnimationFrame(() => setTimeout(r, 0)); setTimeout(r, 100); });

/* h("tag", {class, onclick, value, checked, ...attributes}, children...). Children are always
   text or elements, never HTML: unit names, labels and messages come from the network. */
const PROPS = new Set(["value", "checked", "disabled", "hidden"]);
function h(tag, props, ...kids) {
  const e = document.createElement(tag), later = [];
  for (const [k, v] of Object.entries(props || {})) {
    if (v == null) continue;
    if (k === "class") e.className = v;
    else if (k.startsWith("on") && typeof v === "function") e[k] = v;
    else if (PROPS.has(k)) later.push([k, v]);
    else if (v !== false) e.setAttribute(k, v === true ? "" : String(v));
  }
  for (const c of kids.flat(Infinity)) if (c != null && c !== false) e.append(c instanceof Node ? c : String(c));
  for (const [k, v] of later) e[k] = v;          /* after the children: a select needs its options first */
  return e;
}
function say(el, text, kind) {
  el.textContent = text || "";
  el.classList.toggle("ok", kind === "ok");
  el.classList.toggle("bad", kind === "bad");
}
const plural = (n, word) => n + " " + word + (n === 1 ? "" : "s");
function size(n) {
  if (typeof n !== "number") return "—";
  if (n < 1024) return n + " B";
  if (n < 1048576) return (n / 1024).toFixed(n < 10240 ? 1 : 0) + " kB";
  if (n < 1073741824) return (n / 1048576).toFixed(1) + " MB";
  return (n / 1073741824).toFixed(1) + " GB";
}
function duration(ms) {
  if (typeof ms !== "number" || ms < 0) return "—";
  const s = Math.floor(ms / 1000), d = Math.floor(s / 86400), hr = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
  return d ? d + " d " + hr + " h" : hr ? hr + " h " + m + " min" : m ? m + " min" : s + " s";
}
/* Backup file names are 2026-12-01T033000.txt */
const backupWhen = name => name ? name.slice(0, 10) + " " + name.slice(11, 13) + ":" + name.slice(13, 15) : "never";
const shown = v => v == null ? "(none)" : v === "" ? "(blank)" : v;
const range16 = () => Array.from({length: 16}, (_, i) => i + 1);
function table(heads, rows, cls) {
  return h("div", {class: "scroll"}, h("table", {class: cls},
    h("thead", {}, h("tr", {}, heads.map(x => h("th", {}, x)))), h("tbody", {}, rows)));
}
/* Options from strings or [value, label, disabled]; a current value not in the list is kept, marked. */
function options(list, value) {
  const out = list.map(o => Array.isArray(o) ? o : [o, o]);
  if (value && !out.some(o => o[0] === value)) out.unshift([value, value + " (other)"]);
  return out.map(([v, l, dis]) => h("option", {value: v, disabled: !!dis}, l));
}
const button = (text, onclick, cls) => h("button", {type: "button", class: cls, onclick}, text);
/* replaceChildren, but arrays flattened and null/false left out, as h() does. */
function fill(el, ...kids) { el.replaceChildren(...kids.flat(Infinity).filter(c => c != null && c !== false)); return el; }
/* Put els in box unless it already holds exactly them, in this order: re-inserting an element
   takes the focus from a form inside it (the Devices tab redraws every 10 s). */
function keepChildren(box, els) {
  const now = box.children;
  if (now.length !== els.length || els.some((e, i) => now[i] !== e)) box.replaceChildren(...els);
}
/* Forget the kept sections of units no longer listed. */
function dropGone(secs) { for (const host of Object.keys(secs)) if (!units.some(u => u.host === host)) delete secs[host]; }

/* ---- signing ---- */
const KEY_NAME = "stopbit-manager-key", MSG_NAME = "stopbit-manager-msg";
let key = null;            /* the app key (32 bytes, from the app password) while signed in */
let signedIn = false;

function keep(k) {
  try { if (k) sessionStorage.setItem(KEY_NAME, hex(k)); else sessionStorage.removeItem(KEY_NAME); }
  catch (e) { /* storage blocked: the sign-in lasts as long as the page */ }
}
function kept() {
  try { const s = sessionStorage.getItem(KEY_NAME); return s && /^[0-9a-f]{64}$/.test(s) ? unhex(s) : null; }
  catch (e) { return null; }
}
async function getNonce() {
  const r = await fetch("/nonce", {cache: "no-store"});
  if (!r.ok) throw new Error("the app gave no nonce (" + r.status + ")");
  return (await r.text()).trim();
}
/* A signed POST: X-Auth = HMAC(app key, nonce "\nPOST " path "\n" sha256 of the body, in hex).
   The body is `raw` (bytes) or `obj` as JSON. `nonce` is passed when the body itself uses it. */
async function api(path, obj, raw, nonce) {
  const k = key;
  if (!k) throw new Error("sign in");
  const n = nonce || await getNonce();
  const body = raw || utf(JSON.stringify(obj || {}));
  const bodySha = hex(sha(body));
  const r = await fetch(path, {method: "POST", body, cache: "no-store", headers: {
    "Content-Type": raw ? "application/octet-stream" : "application/json",
    "X-Auth": hex(hmac(k, utf(n + "\nPOST " + path + "\n" + bodySha))), "X-Body-SHA256": bodySha, "X-Nonce": n}});
  let j = null;
  try { j = await r.json(); } catch (e) { /* not JSON */ }
  if (r.ok) return j;
  const err = new Error((j && j.error) || String(r.status));
  err.status = r.status;
  if (r.status === 401 && signedIn && key === k)
    signOut("The app did not accept this sign-in (its password may have changed). Sign in again.", "bad");
  throw err;
}
/* data XOR HMAC(k, label + nonce): how a new key travels (the gateways' scheme). */
function xorPad(k, label, nonce, data) {
  const pad = hmac(k, utf(label + nonce));
  return data.map((b, i) => b ^ pad[i]);
}

/* ---- sign-in ---- */
async function appState() {
  const r = await fetch("/api/app", {cache: "no-store"});
  if (!r.ok) throw new Error("the app answered " + r.status);
  return r.json();
}
async function showSignin(message, kind) {
  $("tabs").hidden = $("signout").hidden = true;
  for (const s of document.querySelectorAll("section.tab")) s.hidden = true;
  $("signin").hidden = false;
  say($("signin-msg"), message, kind);
  let st;
  try { st = await appState(); }
  catch (e) {
    $("firstpw").hidden = $("pwform").hidden = true;
    return say($("signin-msg"), "The app does not answer (" + e.message + "). Reload the page to try again.", "bad");
  }
  $("firstpw").hidden = st.password_set;
  $("pwform").hidden = !st.password_set;
  (st.password_set ? $("pwform") : $("firstpw")).elements[0].focus();
}
/* Signing out reloads the page, so nothing read while signed in stays in it. */
function signOut(message, kind) {
  key = null; signedIn = false; keep(null);
  try { sessionStorage.setItem(MSG_NAME, JSON.stringify([message || "", kind || ""])); } catch (e) { /* no message then */ }
  location.reload();
}
function enter(k) {
  key = k; signedIn = true; keep(k);
  for (const f of [$("firstpw"), $("pwform")]) { f.reset(); say(f.querySelector(".msg"), ""); }
  say($("signin-msg"), "");
  $("signin").hidden = true;
  $("tabs").hidden = $("signout").hidden = false;
  /* The CMM366A tab shows only with a CMM366A: read the units now, whichever tab opens. */
  getUnits().catch(() => { /* the tab's own read reports errors */ });
  showTab(location.hash.slice(1));
}
$("firstpw").addEventListener("submit", async ev => {
  ev.preventDefault();
  const f = ev.target, m = f.querySelector(".msg"), btn = f.querySelector("button"), a = f.elements.a.value;
  if (a.length < 8) return say(m, "At least 8 characters.", "bad");
  if (a !== f.elements.b.value) return say(m, "The two passwords are not the same.", "bad");
  btn.disabled = true;
  try {
    say(m, "Setting the password…"); await paint();
    const st = await appState();
    if (st.password_set) return showSignin("A password was set meanwhile. Sign in with it.", "bad");
    const k = pbkdf2(utf(a), unhex(st.salt), ROUNDS);
    const body = utf("salt=" + st.salt + "\nkey=" + hex(k));
    const r = await fetch("/api/app/password", {method: "POST", body, cache: "no-store",
      headers: {"Content-Type": "text/plain", "X-Body-SHA256": hex(sha(body))}});
    if (r.status === 403) return showSignin("A password was set meanwhile. Sign in with it.", "bad");
    if (!r.ok) {
      let j = null; try { j = await r.json(); } catch (e) { /* not JSON */ }
      return say(m, (j && j.error) || String(r.status), "bad");
    }
    enter(k);
  } catch (e) { say(m, e.message, "bad"); }
  finally { btn.disabled = false; }
});
$("pwform").addEventListener("submit", async ev => {
  ev.preventDefault();
  const f = ev.target, m = f.querySelector(".msg"), btn = f.querySelector("button");
  btn.disabled = true;
  try {
    say(m, "Checking…"); await paint();
    const st = await appState();
    if (!st.password_set) return showSignin();
    key = pbkdf2(utf(f.elements.pw.value), unhex(st.salt), ROUNDS);
    await api("/api/units");                  /* any signed call: a wrong password gets a 401 */
    enter(key);
  } catch (e) {
    key = null;
    say(m, e.status === 401 ? "That is not the app's password." : e.message, "bad");
  } finally { btn.disabled = false; }
});
$("signout").addEventListener("click", () => signOut("Signed out."));

/* ---- tabs ---- */
const TABS = {units: loadUnits, ports: loadPorts, devices: loadDevices, cmm: loadCmm, backups: loadBackups, firmware: loadFirmware, app: () => {}};
let tab = null;
function showTab(name) {
  if (!Object.hasOwn(TABS, name)) name = "units";
  tab = name;
  for (const b of $("tabs").querySelectorAll("button"))
    if (b.dataset.tab === name) b.setAttribute("aria-current", "page"); else b.removeAttribute("aria-current");
  for (const s of document.querySelectorAll("section.tab")) s.hidden = s.id !== "t-" + name;
  if (location.hash !== "#" + name) history.replaceState(null, "", "#" + name);
  TABS[name]();
}
$("tabs").addEventListener("click", ev => { const b = ev.target.closest("button[data-tab]"); if (b) showTab(b.dataset.tab); });
window.addEventListener("hashchange", () => { if (signedIn) showTab(location.hash.slice(1)); });
/* Ports, Devices and CMM366A are read again every 10 s, only while shown and the browser tab is visible. */
const REFRESH_MS = 10000;
setInterval(() => {
  if (!signedIn || document.visibilityState !== "visible") return;
  if (tab === "ports" && Date.now() - P.last >= REFRESH_MS) loadPorts();
  if (tab === "devices" && Date.now() - D.last >= REFRESH_MS) loadDevices();
  if (tab === "cmm" && Date.now() - C.last >= REFRESH_MS) loadCmm();
}, 1000);

/* Shared readings: the unit list, and the last port table (names, modes, counts) for Devices and Backups. */
let units = [], portCache = null, portCacheAt = 0;
async function getUnits() { units = (await api("/api/units")).units; cmmTab(units.some(isCmm)); return units; }
async function portsInfo(maxAge) {
  if (!portCache || Date.now() - portCacheAt > maxAge) { portCache = (await api("/api/ports")).units; portCacheAt = Date.now(); }
  return portCache;
}
/* The CMM366A has no ports or devices; its two firmware slots are called A and B. */
const isCmm = u => !!u && u.board === "cmm366a";
const slotName = (u, slot) => isCmm(u) ? (slot === 0 ? "A" : slot === 1 ? "B" : "?") : slot;
/* /status `start` says how the loader chose this boot's slot and stays until the next restart, so it
   reads "trial" after a confirm too: "on trial" comes from the running slot (u.trial, status.trial). */
const START_NOTE = {fallback: "started from the fallback", last_resort: "last-resort start"};
const gateways = list => list.filter(u => !isCmm(u));
function unitPorts(host) {
  if (isCmm(units.find(x => x.host === host))) return [];
  const u = (portCache || []).find(x => x.host === host);
  if (u && u.ports) return u.ports;
  const b = (units.find(x => x.host === host) || {}).board;
  return Array.from({length: b === "n580" ? 8 : 4}, (_, i) => ({n: i + 1}));
}
const portName = p => p.n + (p.name ? " " + p.name : "");

/* ---- jobs and reviews ---- */
/* Follow a job: its steps as they happen, then "Done" or its error in the unit's own words. A busy
   or silent app (5xx, 408, no answer) is asked again each second for up to two minutes; any other
   refusal (401, 404 when the job is gone) ends the following. */
const JOB_PATIENCE_MS = 120000;
async function follow(jid, box) {
  const title = h("b", {}, "Working…"), steps = h("ol", {class: "steps"}), end = h("p", {class: "msg", role: "status"});
  box.append(h("p", {}, title), steps, end);
  for (let since = 0; ;) {
    let j;
    try { j = await api("/api/jobs/get", {id: jid}); since = 0; }
    catch (e) {
      const again = !e.status || e.status === 408 || e.status >= 500;
      if (again && !since) since = Date.now();
      if (!again || Date.now() - since > JOB_PATIENCE_MS) {
        const why = again ? "The app has not answered for two minutes, so the job may still be running. Look at the unit again later." : e.message;
        say(end, why, "bad");
        return {state: "failed", error: why};
      }
      say(end, "The app did not answer (" + e.message + "); asking again…");
      await sleep(1000); continue;
    }
    say(end, "");
    title.textContent = j.title;
    steps.replaceChildren(...j.steps.map(s => h("li", {}, s)));
    if (j.state === "done") { say(end, "Done.", "ok"); return j; }
    if (j.state === "failed") { say(end, j.error || "Failed.", "bad"); return j; }
    await sleep(1000);
  }
}
function diffTable(diff, after) {
  return table(["Setting", "Now", after || "After"], diff.map(d => h("tr", {},
    h("td", {class: "mono"}, d.key), h("td", {class: "mono old"}, shown(d.before)), h("td", {class: "mono new"}, shown(d.after)))), "diff");
}
/* The one way a change is made: the lines before and after, then Apply, then the job.
   o: preview() -> {diff, unknown?}; apply() -> job id; cancel() before Apply or after a failure;
   close() after success (default cancel); ended(job or null) after any Apply; done(job) after success;
   title, after (column title), note, applyText. */
async function review(box, o) {
  box.hidden = false;
  box.replaceChildren(h("p", {class: "hint"}, "Reading the unit's settings…"));
  const cancel = button("Cancel", () => o.cancel());
  let r;
  try { r = await o.preview(); }
  catch (e) { return fill(box, o.title ? h("h4", {}, o.title) : null, h("p", {class: "msg bad"}, e.message), h("div", {class: "acts"}, cancel)); }
  const go = h("button", {type: "button", class: "primary", disabled: !r.diff.length || !!r.refused}, o.applyText || "Apply");
  const out = h("div", {class: "job"});
  fill(box, o.title ? h("h4", {}, o.title) : null,
    r.diff.length ? diffTable(r.diff, o.after) : h("p", {}, "Nothing to change: the unit already has these settings."),
    r.unknown && r.unknown.length ? h("p", {class: "note warn"}, "Not known to the unit, so left out: " + r.unknown.join(", ")) : null,
    r.refused ? h("p", {class: "note bad"}, r.refused) : null,
    o.note || null, h("div", {class: "acts"}, go, cancel), out);
  go.onclick = async () => {
    go.disabled = cancel.disabled = true;
    let j = null;
    try { j = await follow(await o.apply(), out); }
    catch (e) { out.append(h("p", {class: "msg bad"}, e.message)); }
    const ok = !!j && j.state === "done";
    cancel.disabled = false;
    cancel.textContent = ok || !o.close ? "Close" : "Back";
    if (ok && o.close) cancel.onclick = () => o.close();
    if (o.ended) o.ended(j);
    if (ok && o.done) o.done(j);
  };
}

/* ---- Units ---- */
const unitForms = {};      /* host -> an open form under its row, kept across redraws so typing survives */
async function loadUnits() {
  try { await getUnits(); drawUnits(); }
  catch (e) { say($("u-msg"), e.message, "bad"); }
}
function keyState(u) {
  if (u.password_set === false && isCmm(u))
    return [h("span", {class: "warn"}, "no web password"), h("span", {class: "sub"}, "Set one over USB with webpass.")];
  if (u.password_set === false)
    return [h("span", {class: "warn"}, "no web password"), h("span", {class: "sub"}, "Set one on the unit's own page, or with tools/n540.py HOST passwd.")];
  if (u.key_state === "ok") return h("span", {class: "ok"}, "ok");
  if (u.key_state === "needs password") return [h("span", {class: "bad"}, "refused"), h("span", {class: "sub"}, "The unit's password changed: add it again.")];
  return h("span", {class: "warn"}, "none");
}
function drawUnits() {
  const box = $("u-list");
  if (!units.length) return box.replaceChildren(h("p", {}, "No units yet. Scan, or add one by its name or address."));
  const rows = [];
  for (const u of units) {
    const keyBtn = u.password_set === false ? null : button(u.key_state === "ok" ? "Enter password again"
      : u.key_state === "none" ? "Add password" : "Add password again", () => openKeyForm(u), "small");
    rows.push(h("tr", {},
      h("td", {}, h("b", {}, u.host), h("span", {class: "sub mono"}, u.mac || "")),
      h("td", {class: "mono"}, u.addr),
      h("td", {}, u.board ? u.board.toUpperCase() : "unknown"),
      h("td", {}, u.version || "?", h("span", {class: "sub"}, "slot " + slotName(u, u.slot) + (u.mode && u.mode !== "app" ? ", in its " + u.mode : "")
        + (u.trial === true ? ", on trial" : "") + (START_NOTE[u.start] ? ", " + START_NOTE[u.start] : ""))),
      h("td", {}, u.online ? h("span", {class: "ok"}, "online") : h("span", {class: "bad"}, "offline"),
        h("span", {class: "sub"}, !u.online ? "last seen " + (u.seen ? new Date(u.seen * 1000).toLocaleString() : "never")
          : typeof u.uptime_ms === "number" ? "up " + duration(u.uptime_ms) : "")),
      h("td", {}, keyState(u)),
      h("td", {}, u.update_key ? "yes" : "no"),
      h("td", {}, backupWhen(u.last_backup)),
      h("td", {class: "acts"}, keyBtn, button("Remove", () => openRemove(u), "small"))));
    if (u.conflict) rows.push(h("tr", {class: "more"}, h("td", {colspan: 9}, h("p", {class: "note bad"},
      u.conflict + ". Nothing is sent to it. Check the device, then remove this unit and add it again."))));
    if (unitForms[u.host]) rows.push(h("tr", {class: "more"}, h("td", {colspan: 9}, unitForms[u.host])));
  }
  box.replaceChildren(table(["Unit", "Address", "Board", "Firmware", "Online", "Key", "Update key", "Last backup", ""], rows));
}
function closeUnitForm(host) { delete unitForms[host]; drawUnits(); }
/* The unit's password stays here: the page derives the unit key (PBKDF2 with the unit's salt) and
   sends it XORed with HMAC(app key, "unitkey\n" + nonce), the same nonce signing the call. */
function openKeyForm(u) {
  const pw = h("input", {type: "password", autocomplete: "off", required: true});
  const m = h("p", {class: "msg", role: "status"});
  const f = h("form", {class: "row"}, h("label", {}, "Web password of " + u.host, pw),
    h("button", {class: "primary"}, "Save key"), button("Cancel", () => closeUnitForm(u.host)), m);
  f.onsubmit = async ev => {
    ev.preventDefault();
    const btns = f.querySelectorAll("button");
    btns.forEach(b => { b.disabled = true; });
    try {
      say(m, "Asking the unit for its salt…");
      const r = await api("/api/units/salt", {host: u.host});
      say(m, "Making the key…"); await paint();
      const unitKey = pbkdf2(utf(pw.value), unhex(r.salt), ROUNDS);
      const n = await getNonce();
      say(m, "Checking the key with the unit…");
      await api("/api/units/key", {host: u.host, enc: hex(xorPad(key, "unitkey\n", n, unitKey))}, null, n);
      pw.value = "";
      delete unitForms[u.host];
      say($("u-msg"), "Key saved for " + u.host + ".", "ok");
      await loadUnits();
    } catch (e) { say(m, e.message, "bad"); }
    finally { btns.forEach(b => { b.disabled = false; }); }
  };
  unitForms[u.host] = h("div", {}, f, h("p", {class: "hint"}, "The password stays in this browser. The page makes the unit's key from it and sends the app only that key, encrypted; the app checks it with the unit before keeping it."));
  drawUnits();
  pw.focus();
}
function openRemove(u) {
  const m = h("p", {class: "msg", role: "status"});
  const yes = h("button", {type: "button", class: "danger"}, "Remove " + u.host);
  yes.onclick = async () => {
    yes.disabled = true;
    try {
      await api("/api/units/remove", {host: u.host});
      delete unitForms[u.host];
      say($("u-msg"), "Removed " + u.host + ".", "ok");
      await loadUnits();
    } catch (e) { say(m, e.message, "bad"); yes.disabled = false; }
  };
  unitForms[u.host] = h("div", {}, h("p", {}, "Remove " + u.host + " and its key from this app? The unit itself is not changed. A scan finds it again, without its key, while its address is in the scan ranges."),
    h("div", {class: "acts"}, yes, button("Cancel", () => closeUnitForm(u.host)), m));
  drawUnits();
}
$("u-scan").addEventListener("click", async ev => {
  const b = ev.currentTarget, m = $("u-msg");
  b.disabled = true; say(m, "Scanning the address ranges…");
  try {
    const r = await api("/api/units/scan");
    say(m, r.found ? "Scan done: " + plural(r.found, "gateway") + " answered." : "Scan done: no gateway answered. The ranges come from STOPBIT_SCAN in the stack; without it, add units by address.", "ok");
    await loadUnits();
  } catch (e) { say(m, e.message, "bad"); }
  finally { b.disabled = false; }
});
async function addUnit() {
  const a = $("u-addr").value.trim(), m = $("u-msg");
  if (!a) return say(m, "Type a name or an address first.", "bad");
  say(m, "Asking " + a + "…");
  try {
    const u = await api("/api/units/add", {addr: a});
    $("u-addr").value = "";
    say(m, "Added " + u.host + ".", "ok");
    await loadUnits();
  } catch (e) { say(m, e.message, "bad"); }
}
$("u-add").addEventListener("click", addUnit);
$("u-addr").addEventListener("keydown", ev => { if (ev.key === "Enter") addUnit(); });

/* ---- Ports ---- */
const MODES = [["server", "TCP server"], ["client", "TCP client"], ["udp", "UDP"], ["modbus", "Modbus gateway"]];
const QUIET = [["0", "never"], ...["1", "2", "3", "5", "10", "15", "20", "30", "60", "120", "180", "240", "360", "720", "1440"].map(m => [m, m])];
const FORMATS = [];        /* data bits/parity/stop bits; 7N1 is refused by the gateway */
for (const d of ["8", "7"]) for (const p of ["none", "even", "odd"]) for (const s of ["1", "2"])
  if (!(d === "7" && p === "none" && s === "1")) FORMATS.push([d + "/" + p + "/" + s, d + p[0].toUpperCase() + s]);
const FORMAT_KEYS = ["data_bits", "parity", "stop_bits"];
const PORT_CELLS = [
  ["name", "text", {size: 10, maxlength: 24}],
  ["enabled", "check"],
  ["mode", MODES],
  ["baud", "text", {size: 7, inputmode: "numeric"}],
  ["format"],
  ["local_port", "text", {size: 5, inputmode: "numeric"}],
  ["ip", "text", {size: 13, placeholder: "every address", spellcheck: "false"}],
  ["listen_only", "check"],
  ["quiet_min", QUIET],
  ["access", "text", {size: 14, placeholder: "anyone", spellcheck: "false"}],
];
/* units: the last answer; orig: host -> settings key -> value; pending: host -> key -> new value. */
const P = {units: null, orig: {}, pending: {}, last: 0, busy: false, token: 0, applying: false};
const cur = (host, k) => { const p = P.pending[host]; return p && k in p ? p[k] : (P.orig[host] || {})[k]; };

async function loadPorts() {
  if (P.busy || !signedIn) return;
  P.busy = true; P.last = Date.now();
  try {
    const r = await api("/api/ports");
    P.units = portCache = r.units; portCacheAt = Date.now();
    P.orig = {};
    for (const u of r.units) if (u.ports) {
      const o = P.orig[u.host] = {};
      for (const p of u.ports) for (const [f, v] of Object.entries(p)) if (f !== "n" && f !== "live") o["port" + p.n + "." + f] = v;
    }
    for (const host of Object.keys(P.pending)) prune(host);    /* changed elsewhere to the value pending here */
    drawPorts();
    say($("p-msg"), "Read at " + new Date().toLocaleTimeString() + ".");
  } catch (e) { say($("p-msg"), e.message, "bad"); }
  finally { P.busy = false; }
}
function prune(host) {
  const p = P.pending[host], o = P.orig[host];
  if (!p || !o) return;
  for (const k of Object.keys(p)) if (p[k] === o[k]) delete p[k];
  if (!Object.keys(p).length) delete P.pending[host];
}
function drawPorts() {
  const tb = $("p-body"), a = document.activeElement;
  if (a && tb.contains(a) && a.matches("input,select")) { updateLive(); countPending(); return; }    /* never redraw under an edit */
  const rows = [];
  for (const u of P.units || []) {
    if (isCmm(u)) continue;
    const can = u.key_state === "ok" && !!u.ports;
    const why = u.error ? h("span", {class: "sub bad"}, u.error)
      : u.key_state === "none" ? h("span", {class: "sub"}, "No key: add its password on the Units page to change it.")
      : u.key_state !== "ok" ? h("span", {class: "sub bad"}, "Its key was refused: add its password again on the Units page.") : null;
    rows.push(h("tr", {class: "group"}, h("th", {colspan: 12, scope: "rowgroup"}, u.host, h("span", {class: "sub"}, (u.board || "").toUpperCase()), why)));
    for (const p of u.ports || [])
      rows.push(h("tr", {}, h("td", {}, h("b", {}, p.n)), PORT_CELLS.map(c => h("td", {}, cell(u.host, p, c, can))),
        h("td", {class: "live", "data-live": u.host + "/" + p.n}, liveText(p.live))));
  }
  if (!rows.length) rows.push(h("tr", {}, h("td", {colspan: 12}, "No units yet: add them on the Units page.")));
  tb.replaceChildren(...rows);
  countPending();
}
function cell(host, p, [f, kind, attrs], can) {
  const pre = "port" + p.n + ".", keys = f === "format" ? FORMAT_KEYS.map(x => pre + x) : [pre + f];
  if (keys.some(k => cur(host, k) === undefined)) return "—";      /* a setting this firmware does not have */
  const common = {"data-host": host, "data-key": pre + f, "aria-label": "Port " + p.n + " " + f.replace("_", " "), disabled: !can};
  let e;
  if (f === "format") { const v = keys.map(k => cur(host, k)).join("/"); e = h("select", {...common, value: v}, options(FORMATS, v)); }
  else if (kind === "check") e = h("input", {...common, type: "checkbox", checked: cur(host, pre + f) === "1"});
  else if (Array.isArray(kind)) e = h("select", {...common, value: cur(host, pre + f)}, options(kind, cur(host, pre + f)));
  else e = h("input", {...common, type: "text", autocomplete: "off", value: cur(host, pre + f), ...attrs});
  if (keys.some(k => k in (P.pending[host] || {}))) e.classList.add("changed");
  return e;
}
function liveText(lv) {
  if (!lv) return ["—"];
  return [lv.state || "", h("br"), "heard " + size(lv.serial_rx) + ", sent " + size(lv.serial_tx), h("br"), plural(lv.peers || 0, "client")];
}
function updateLive() {
  for (const td of $("p-body").querySelectorAll("td[data-live]")) {
    const i = td.dataset.live.lastIndexOf("/"), host = td.dataset.live.slice(0, i), n = +td.dataset.live.slice(i + 1);
    const u = (P.units || []).find(x => x.host === host), p = u && (u.ports || []).find(x => x.n === n);
    td.replaceChildren(...liveText(p && p.live));
  }
}
function setPending(host, k, v) {
  const p = P.pending[host] || (P.pending[host] = {});
  if (v === (P.orig[host] || {})[k]) delete p[k]; else p[k] = v;
  if (!Object.keys(p).length) delete P.pending[host];
}
function portEdit(e) {
  const host = e.dataset.host, k = e.dataset.key;
  if (!host || !k || P.applying) return;
  const pre = k.slice(0, k.indexOf(".") + 1);
  let keys = [k];
  if (k.endsWith(".format")) { keys = FORMAT_KEYS.map(x => pre + x); e.value.split("/").forEach((v, i) => setPending(host, keys[i], v)); }
  else setPending(host, k, e.type === "checkbox" ? (e.checked ? "1" : "0") : e.value.trim());
  e.classList.toggle("changed", keys.some(x => x in (P.pending[host] || {})));
  closeReview();
  countPending();
}
$("p-body").addEventListener("input", ev => portEdit(ev.target));
$("p-body").addEventListener("change", ev => portEdit(ev.target));
function countPending() {
  const n = Object.values(P.pending).reduce((a, p) => a + Object.keys(p).length, 0);
  $("p-review").disabled = $("p-discard").disabled = !n || P.applying;
  $("p-review").textContent = n ? "Review " + plural(n, "change") : "Review changes";
}
function closeReview() {
  if (P.applying) return;
  P.token++;
  $("p-review-box").hidden = true;
  $("p-review-box").replaceChildren();
}
$("p-discard").addEventListener("click", () => {
  if (document.activeElement && $("p-body").contains(document.activeElement)) document.activeElement.blur();
  P.pending = {};
  closeReview();
  drawPorts();
});
$("p-review").addEventListener("click", async () => {
  const box = $("p-review-box"), token = ++P.token, snap = JSON.parse(JSON.stringify(P.pending));
  box.hidden = false;
  box.replaceChildren(h("h3", {}, "Review changes"), h("p", {class: "hint"}, "Reading the units' settings…"));
  const parts = [];
  let ok = true, lines = 0;
  for (const host of Object.keys(snap)) {
    parts.push(h("h4", {}, host));
    try {
      const r = await api("/api/ports/preview", {host, set: snap[host]});
      parts.push(r.diff.length ? diffTable(r.diff) : h("p", {}, "No change for this unit."));
      lines += r.diff.length;
    } catch (e) { ok = false; parts.push(h("p", {class: "msg bad"}, e.message)); }
  }
  if (token !== P.token) return;              /* edited meanwhile: the review is out of date */
  const out = h("div", {class: "job"});
  const go = h("button", {type: "button", class: "primary", disabled: !ok || !lines}, "Apply");
  const back = button("Back to editing", closeReview);
  box.replaceChildren(h("h3", {}, "Review changes"),
    h("p", {class: "hint"}, "Each unit gets its lines in batches. A batch the unit refuses changes nothing, and its message is shown here. Port settings take effect at once."),
    ...parts, h("div", {class: "acts"}, go, back), out);
  go.onclick = () => applyPorts(snap, go, back, out);
});
async function applyPorts(snap, go, back, out) {
  go.disabled = back.disabled = true; P.applying = true; $("p-fs").disabled = true; countPending();
  try {
    for (const host of Object.keys(snap)) {
      const box = h("div");
      out.append(h("h4", {}, host), box);
      let j;
      try { j = await follow((await api("/api/ports/apply", {host, set: snap[host]})).job, box); }
      catch (e) { box.append(h("p", {class: "msg bad"}, e.message)); break; }
      if (j.state !== "done") break;          /* stop at the first unit that refused */
      const p = P.pending[host] || {};
      for (const [k, v] of Object.entries(snap[host])) if (p[k] === v) delete p[k];
      if (!Object.keys(p).length) delete P.pending[host];
    }
  } finally {
    P.applying = false; $("p-fs").disabled = false;
    back.disabled = false; back.textContent = "Close";
    while (P.busy) await sleep(200);
    await loadPorts();                         /* read the result back */
    countPending();
  }
}

/* ---- Devices ---- */
/* data: host -> the /api/devices answer (or {error}); open: "host/n" whose readings are shown;
   secs: host -> {el, head, body, panel}, kept so an open form survives the 10 s refresh. */
const D = {data: {}, last: 0, busy: false, open: new Set(), secs: {}};
async function loadDevices() {
  if (D.busy || !signedIn) return;
  D.busy = true; D.last = Date.now();
  try {
    await getUnits();
    try { await portsInfo(60000); } catch (e) { /* port names and modes only */ }
    const gws = gateways(units);
    const got = await Promise.all(gws.map(u => u.online
      ? api("/api/devices", {host: u.host}).catch(e => ({error: e.message})) : {error: "offline"}));
    D.data = {};
    gws.forEach((u, i) => { D.data[u.host] = got[i]; });
    drawDevices();
    say($("d-msg"), "Read at " + new Date().toLocaleTimeString() + ".");
  } catch (e) { say($("d-msg"), e.message, "bad"); }
  finally { D.busy = false; }
}
function devSection(u) {
  let s = D.secs[u.host];
  if (!s) {
    s = D.secs[u.host] = {head: h("div"), body: h("div"), panel: h("div", {class: "panel", hidden: true})};
    s.el = h("section", {class: "card"}, s.head, s.body, s.panel);
  }
  return s;
}
function drawDevices() {
  dropGone(D.secs);
  const gws = gateways(units);
  if (!gws.length) return $("d-list").replaceChildren(h("p", {}, "No units yet: add them on the Units page."));
  keepChildren($("d-list"), gws.map(u => { const s = devSection(u); drawUnitDevices(u, s); return s.el; }));
}
function drawUnitDevices(u, s) {
  const r = D.data[u.host] || {}, can = u.key_state === "ok" && !r.error;
  fill(s.head, h("div", {class: "acts"}, h("h3", {class: "grow"}, u.host, h("span", {class: "sub inline"}, (u.board || "").toUpperCase())),
    h("button", {type: "button", disabled: !can, onclick: () => deviceForm(u, null)}, "Add a device"),
    h("button", {type: "button", disabled: !can, onclick: () => findForm(u)}, "Find devices")),
    !r.error && u.key_state !== "ok" ? h("p", {class: "hint"}, "Changes need its key: add its password on the Units page.") : null);
  if (r.error) return s.body.replaceChildren(h("p", {class: "msg bad"}, r.error));
  const devs = r.devices || [];
  if (!devs.length) return s.body.replaceChildren(h("p", {class: "hint"}, "No devices."));
  const rows = [];
  for (const d of devs) {
    const id = u.host + "/" + d.n, open = D.open.has(id), vals = d.values || [];
    const port = unitPorts(u.host).find(p => p.n === d.port) || {n: d.port};
    rows.push(h("tr", {},
      h("td", {}, d.n),
      h("td", {}, h("b", {}, d.label || d.name), h("span", {class: "sub"}, [d.name, d.maker, d.model].filter(Boolean).join(" · "))),
      h("td", {class: "mono"}, d.profile),
      h("td", {}, portName(port)),
      h("td", {}, d.address),
      h("td", {}, devStatus(d)),
      h("td", {}, vals.length ? button(open ? "Hide" : "Show " + vals.length, () => {
        if (open) D.open.delete(id); else D.open.add(id);
        drawUnitDevices(u, s);
      }, "small") : "none"),
      h("td", {class: "acts"}, h("button", {type: "button", class: "small", disabled: !can, onclick: () => deviceForm(u, d)}, "Edit"),
        h("button", {type: "button", class: "small", disabled: !can, onclick: () => removeDevice(u, d)}, "Remove"))));
    if (open && vals.length) rows.push(h("tr", {class: "more"}, h("td", {colspan: 8}, readings(vals))));
  }
  s.body.replaceChildren(table(["#", "Device", "Profile", "Port", "Address", "Status", "Readings", ""], rows));
}
function devStatus(d) {
  const out = [!d.enabled ? h("span", {class: "warn"}, "off") : d.online ? h("span", {class: "ok"}, "online") : h("span", {class: "bad"}, "offline"),
    h("span", {class: "sub"}, plural(d.polls || 0, "poll") + ", " + (d.misses || 0) + " missed" + (d.ago_ms >= 0 ? ", last answer " + duration(d.ago_ms) + " ago" : ""))];
  if (d.error) out.push(h("span", {class: "sub bad"}, d.error));
  if (d.why) out.push(h("span", {class: "sub"}, d.why));
  return out;
}
function readings(vals) {     /* [id, name, value, unit] */
  return h("table", {class: "vals"}, h("tbody", {}, vals.map(([id, name, value, unit]) => h("tr", {},
    h("td", {}, name || id), h("td", {class: "mono"}, value == null ? "—" : String(value) + (unit ? " " + unit : ""))))));
}
function devPanel(u, ...kids) { const s = devSection(u); s.panel.hidden = false; return fill(s.panel, kids); }
function closeDevPanel(u) { const s = devSection(u); s.panel.hidden = true; s.panel.replaceChildren(); D.last = 0; }
function devReview(u, set, box, cancel, title) {
  review(box, {title, cancel, close: () => closeDevPanel(u),
    preview: () => api("/api/devices/preview", {host: u.host, set}),
    apply: async () => (await api("/api/devices/apply", {host: u.host, set})).job,
    done: () => { D.last = 0; }});              /* read the devices again at the next tick */
}
function deviceForm(u, d) {
  const r = D.data[u.host] || {}, devs = r.devices || [], profiles = r.profiles || [];
  const n = d ? d.n : range16().find(i => !devs.some(x => x.n === i));
  if (!n) return devPanel(u, h("p", {class: "msg bad"}, "All 16 places are in use."), h("div", {class: "acts"}, button("Close", () => closeDevPanel(u))));
  const init = d ? {profile: d.profile, name: d.name, label: d.label || "", port: String(d.port), address: String(d.address),
    enabled: d.enabled ? "1" : "0", controls: d.controls ? "1" : "0", ids: d.ids || "own", prefix: d.prefix || ""}
    : {profile: profiles[0] || "", name: "", label: "", port: "1", address: "1", enabled: "1", controls: "0", ids: "own", prefix: ""};
  const ports = unitPorts(u.host).map(p => [String(p.n), portName(p) + (p.mode && p.mode !== "modbus" ? " (not a Modbus gateway)" : "")]);
  const m = h("p", {class: "msg", role: "status"}), out = h("div");
  const f = h("form", {},
    h("h4", {}, d ? "Edit device " + n + " (" + (d.label || d.name) + ")" : "Add a device (place " + n + ")"),
    h("div", {class: "row"},
      h("label", {}, "Profile", h("select", {name: "profile", value: init.profile}, options(profiles, init.profile))),
      h("label", {}, "Name", h("input", {name: "name", value: init.name, maxlength: 24, size: 14, required: true, pattern: "[a-z0-9_\\-]+", title: "a-z, 0-9, _ and -"})),
      h("label", {}, "Label in Home Assistant", h("input", {name: "label", value: init.label, maxlength: 32, size: 18})),
      h("label", {}, "Port", h("select", {name: "port", value: init.port}, options(ports, init.port))),
      h("label", {}, "Address", h("input", {name: "address", type: "number", min: 1, max: 247, value: init.address, required: true})),
      h("label", {}, "Home Assistant IDs", h("select", {name: "ids", value: init.ids}, options([["own", "The gateway's own"], ["esphome", "The ESP32's (ESPHome)"]], init.ids))),
      h("label", {}, "ESPHome prefix", h("input", {name: "prefix", value: init.prefix, maxlength: 24, size: 12}))),
    h("div", {class: "row"},
      h("label", {class: "check"}, h("input", {type: "checkbox", name: "enabled", checked: init.enabled === "1"}), "On (polled)"),
      h("label", {class: "check"}, h("input", {type: "checkbox", name: "controls", checked: init.controls === "1"}), "Let Home Assistant change its settings")),
    h("div", {class: "acts"}, h("button", {class: "primary"}, "Review"), button("Cancel", () => closeDevPanel(u)), m));
  f.onsubmit = ev => {
    ev.preventDefault();
    const e = f.elements, now = {};
    for (const k of ["profile", "name", "label", "port", "address", "ids", "prefix"]) now[k] = e[k].value.trim();
    now.enabled = e.enabled.checked ? "1" : "0";
    now.controls = e.controls.checked ? "1" : "0";
    if (!now.profile) return say(m, "Choose a profile.", "bad");
    const set = {};
    for (const [k, v] of Object.entries(now)) if (!d || v !== init[k]) set["dev" + n + "." + k] = v;
    if (!Object.keys(set).length) return say(m, "Nothing changed.", "bad");
    say(m, "");
    f.hidden = true;
    devReview(u, set, out, () => { f.hidden = false; out.replaceChildren(); },
      d ? "Device " + n + " (" + (d.label || d.name) + ")" : "Add device " + n);
  };
  devPanel(u, f, out);
}
function removeDevice(u, d) {
  const out = h("div");
  devPanel(u, out);
  devReview(u, {["dev" + d.n + ".profile"]: ""}, out, () => closeDevPanel(u),
    "Remove device " + d.n + " (" + (d.label || d.name) + "): its other lines go with it");
}
/* Find devices transmits on a port: never offered on a listen-only port, and the port is typed to confirm each time. */
function findForm(u) {
  const r = D.data[u.host] || {}, lo = r.listen_only || [], scan = r.scan || {};
  const ports = unitPorts(u.host).map(p => {
    const why = lo.includes(p.n) ? "listen-only: the app does not transmit there"
      : p.mode && (p.mode !== "modbus" || p.enabled !== "1") ? "not an enabled Modbus gateway" : "";
    return [String(p.n), portName(p) + (why ? " (" + why + ")" : ""), !!why];
  });
  const first = ports.find(p => !p[2]);
  const m = h("p", {class: "msg", role: "status"}), res = h("div");
  const f = h("form", {},
    h("h4", {}, "Find devices on " + u.host),
    h("p", {class: "hint"}, "The unit asks each address on the port for the profile's first reading, and again if it does not answer. This transmits on the port; its devices wait meanwhile."),
    h("div", {class: "row"},
      h("label", {}, "Port", h("select", {name: "port", value: first ? first[0] : ""}, options(ports))),
      h("label", {}, "Profile", h("select", {name: "profile"}, options(r.profiles || []))),
      h("label", {}, "From address", h("input", {name: "from", type: "number", min: 1, max: 247, required: true})),
      h("label", {}, "To address", h("input", {name: "to", type: "number", min: 1, max: 247, required: true})),
      h("label", {}, "Type the port number to confirm", h("input", {name: "confirm", type: "text", inputmode: "numeric", size: 4, autocomplete: "off", required: true}))),
    first ? null : h("p", {class: "note warn"}, "No port here can be searched: it takes an enabled Modbus gateway port that is not listen-only."),
    h("div", {class: "acts"}, h("button", {class: "primary", disabled: !first}, "Search"), button("Close", () => closeDevPanel(u)), m));
  const e = f.elements;
  const defaults = () => { const s = scan[e.profile.value] || [1, 16]; e.from.value = s[0]; e.to.value = s[1]; };
  e.profile.onchange = defaults;
  defaults();
  f.onsubmit = async ev => {
    ev.preventDefault();
    const port = +e.port.value, typed = e.confirm.value.trim();
    if (typed !== String(port)) return say(m, "Type " + port + ", the port's number, to confirm.", "bad");
    const go = f.querySelector("button.primary");
    go.disabled = true;
    say(m, "Starting…");
    try {
      await api("/api/devices/find", {host: u.host, port, confirm: +typed, profile: e.profile.value, from: +e.from.value, to: +e.to.value});
      e.confirm.value = "";                    /* confirmed each time */
      say(m, "");
      await watchFind(u, res);
    } catch (x) { say(m, x.message, "bad"); }
    finally { go.disabled = false; }
  };
  devPanel(u, f, res);
}
async function watchFind(u, box) {
  for (;;) {
    const r = await api("/api/devices", {host: u.host});
    D.data[u.host] = r;
    drawUnitDevices(u, devSection(u));
    const F = r.find;
    if (!F) return box.replaceChildren(h("p", {class: "hint"}, "The unit shows no search."));
    const where = "port " + F.port + ", addresses " + F.from + " to " + F.to;
    if (F.done) return F.error ? box.replaceChildren(h("p", {class: "msg bad"}, F.error)) : showFound(u, F, where, box);
    box.replaceChildren(h("p", {class: "hint"}, "Asking address " + F.at + " (" + where + ")…"));
    await sleep(1500);
    if (!box.isConnected) return;              /* the panel was closed */
  }
}
function showFound(u, F, where, box) {
  const said = (F.found.length ? plural(F.found.length, "device") + " answered" : "No device answered") + " on " + where
    + (F.known.length ? "; already added: " + F.known.join(", ") : "") + ".";
  if (!F.found.length) return box.replaceChildren(h("p", {}, said));
  const ticks = F.found.map(a => h("input", {type: "checkbox", value: a, checked: true}));
  const pre = h("input", {value: "dev", maxlength: 20, size: 10});
  const m = h("p", {class: "msg", role: "status"}), out = h("div");
  const add = button("Review adding the ticked devices", () => {
    const want = ticks.filter(t => t.checked).map(t => +t.value), p = pre.value.trim();
    if (!want.length) return say(m, "Tick at least one.", "bad");
    if (!/^[a-z0-9_-]+$/.test(p)) return say(m, "Names may have a-z, 0-9, _ and -.", "bad");
    const devs = (D.data[u.host] || {}).devices || [], free = range16().filter(i => !devs.some(x => x.n === i));
    if (free.length < want.length) return say(m, "Only " + free.length + " of 16 places are free.", "bad");
    const set = {}, cap = p.charAt(0).toUpperCase() + p.slice(1);
    want.forEach((a, i) => {
      const k = "dev" + free[i] + ".";
      Object.assign(set, {[k + "profile"]: F.profile, [k + "name"]: p + a, [k + "label"]: cap + " " + a, [k + "port"]: String(F.port),
        [k + "address"]: String(a), [k + "enabled"]: "1", [k + "controls"]: "0"});
    });
    say(m, "");
    devReview(u, set, out, () => out.replaceChildren());
  }, "primary");
  box.replaceChildren(h("p", {}, said), h("div", {class: "row"}, F.found.map((a, i) => h("label", {class: "check"}, ticks[i], "Address " + a))),
    h("div", {class: "row"}, h("label", {}, "Names start with", pre), add, m), out);
}

/* ---- CMM366A ---- */
/* One card per CMM366A: its status, and its 17 settings with the unit's own labels, choices and
   limits (cmm366a/web/index.html). units: the last /api/cmm answer; pending: host -> setting -> new
   value, in the unit's form; secs: host -> the card's parts, built once so the 10 s refresh never
   takes the focus or a typed value. The MQTT password has its own button and is never pending. */
const C = {units: [], pending: {}, secs: {}, last: 0, busy: false};
const CMM = {board: "cmm366a"};
const CMM_USE = [["off", "Not used"], ["closed", "Active when closed (connected to B-)"], ["open", "Active when open"]];
const CMM_GROUPS = [           /* [title, [[setting, label, select choices | "textarea" | input attributes, help]]] */
  ["Controller line", [
    ["line", "Port", [["rs485", "RS485 (terminals 8 to 10)"], ["rs232", "RS232 (terminals 11 to 13)"]]],
    ["rs485_baud", "Speed", ["1200", "2400", "4800", "9600", "19200", "38400", "57600", "115200"]],
    ["rs485_format", "Format", ["8N1", "8E1", "8O1", "8N2"]],
    ["rs485_timeout_ms", "Reply timeout, ms", {type: "number", min: 50, max: 5000}],
    ["rs485_turn_ms", "Turnaround, ms", {type: "number", min: 0, max: 1000}]]],
  ["Write access", [
    ["writers", "Addresses and subnets that may write, one per line", "textarea", "At most 8. With the list empty, nobody may write. Everyone may read."]]],
  ["MQTT", [
    ["mqtt_host", "Broker host name or address", {maxlength: 64}, "Empty turns MQTT and polling off."],
    ["mqtt_port", "Port", {type: "number", min: 1, max: 65535}],
    ["mqtt_user", "Username", {maxlength: 64}, "Empty for none."],
    ["mqtt_prefix", "Discovery prefix", {maxlength: 32}]]],
  ["Polling", [
    ["poll", "Read the controller", [["on", "Yes, every poll period"], ["off", "No: other clients read it through the gateway"]],
      "No: Home Assistant gets the CMM366A and a link from the gateway's traffic."],
    ["poll_s", "Poll every, s", {type: "number", min: 1, max: 3600}],
    ["poll_unit", "Controller unit", {type: "number", min: 1, max: 247}]]],
  ["Relay, inputs and USB", [
    ["relay_control", "Relay control", [["off", "Off: never driven"], ["on", "On: can be switched on its own page, in Home Assistant and over USB"]]],
    ["input1", "Input 1 (terminal 3)", CMM_USE],
    ["input2", "Input 2 (terminal 4)", CMM_USE],
    ["usb_power", "USB power", [["off", "Off"], ["on", "On"]]]]],
];
const CMM_SPEC = Object.fromEntries(CMM_GROUPS.flatMap(g => g[1]).map(f => [f[0], f]));
const WIFI_STATE = {up: "connected", joining: "joining", starting: "starting", restarting: "restarting", off: "off", unset: "no network set"};
/* writers: the unit's form is "none" or entries joined by ", "; the box has one per line. */
const writersLines = v => v && v !== "none" ? v.split(/\s*,\s*/).join("\n") : "";
const writersValue = t => t.split(/[\s,]+/).filter(Boolean).join(", ") || "none";
const cmmUnit = host => C.units.find(u => u.host === host) || {host};
const cmmCan = u => u.key_state === "ok" && !u.error;
const cmmCur = (host, k) => { const p = C.pending[host]; return p && k in p ? p[k] : (cmmUnit(host).settings || {})[k]; };

/* The tab is there only while a CMM366A is. */
function cmmTab(has) {
  $("tab-cmm").hidden = !has;
  if (!has && tab === "cmm") showTab("units");
}
async function loadCmm() {
  if (C.busy || !signedIn) return;
  C.busy = true; C.last = Date.now();
  try {
    C.units = (await api("/api/cmm")).units;
    for (const u of C.units) cmmPrune(u);
    drawCmm();
    say($("cm-msg"), "Read at " + new Date().toLocaleTimeString() + ".");
    cmmTab(C.units.length > 0);
  } catch (e) { say($("cm-msg"), e.message, "bad"); }
  finally { C.busy = false; }
}
function cmmPrune(u) {        /* changed elsewhere to the value pending here */
  const p = C.pending[u.host], o = u.settings;
  if (!p || !o) return;
  for (const k of Object.keys(p)) if (p[k] === o[k]) delete p[k];
  if (!Object.keys(p).length) delete C.pending[u.host];
}
function drawCmm() {
  for (const host of Object.keys(C.secs)) if (!C.units.some(u => u.host === host)) { delete C.secs[host]; delete C.pending[host]; }
  if (!C.units.length) return $("cm-list").replaceChildren(h("p", {}, "No CMM366A units: add one on the Units page."));
  keepChildren($("cm-list"), C.units.map(u => { const s = cmmSection(u.host); drawCmmCard(u, s); return s.el; }));
}
function cmmSection(host) {
  let s = C.secs[host];
  if (s) return s;
  s = C.secs[host] = {head: h("div"), status: h("div"), why: h("p", {class: "hint"}), fields: {}, applying: false, pwBusy: false,
    panel: h("div", {class: "panel", hidden: true})};
  s.review = h("button", {type: "button", class: "primary", disabled: true, onclick: () => cmmReview(host)}, "Review changes");
  s.discard = h("button", {type: "button", disabled: true, onclick: () => cmmDiscard(host)}, "Discard");
  const groups = CMM_GROUPS.map(([title, fields]) => h("div", {}, h("h4", {}, title),
    h("div", {class: "row"}, fields.map(f => cmmField(s, f))),
    title === "MQTT" ? cmmPassForm(host, s) : null,
    title === "Relay, inputs and USB" ? h("p", {class: "hint"}, "The relay itself is switched on the unit's own page, in Home Assistant or over USB.") : null));
  s.set = h("div", {class: "cmm-set"}, s.why, h("div", {class: "groups"}, groups), h("div", {class: "acts"}, s.review, s.discard));
  s.set.addEventListener("input", ev => cmmEdit(host, ev.target));
  s.set.addEventListener("change", ev => cmmEdit(host, ev.target));
  s.el = h("section", {class: "card"}, s.head, s.status, s.set, s.panel);
  return s;
}
function cmmField(s, [k, label, kind, help]) {
  const at = {"data-key": k, disabled: true};
  const e = kind === "textarea" ? h("textarea", {...at, rows: 4, spellcheck: "false", placeholder: "192.0.2.10\n192.0.2.0/24"})
    : Array.isArray(kind) ? h("select", at, options(kind))
    : h("input", {...at, type: "text", autocomplete: "off", spellcheck: "false", ...kind});
  s.fields[k] = e;
  return h("label", {}, label, e, help ? h("span", {class: "sub"}, help) : null);
}
function drawCmmCard(u, s) {
  const st = u.status || {}, slot = typeof st.slot === "number" ? st.slot : u.slot;
  const facts = [st.fw || u.version || "?", slot != null ? "slot " + slotName(CMM, slot) : null, st.trial ? "on trial" : null, START_NOTE[u.start],
    typeof st.up === "number" ? "up " + duration(st.up * 1000) : null, typeof st.boots === "number" ? plural(st.boots, "boot") : null];
  fill(s.head, h("div", {class: "acts"}, h("h3", {class: "grow"}, u.host, h("span", {class: "sub inline"}, "CMM366A"))),
    h("p", {class: "hint"}, [...new Set(facts.filter(Boolean))].join(" · ")));
  if (u.error) {
    fill(s.status, h("p", {class: "msg bad"}, u.error));
    /* An apply or an MQTT password change under way stays in view, until it ends and is closed. */
    s.set.hidden = !s.applying && !s.pwOut.hasChildNodes();
    cmmFields(u.host);                         /* everything off: the unit could not be read */
    return;
  }
  fill(s.status, h("div", {class: "blocks"}, cmmStatus(st)));
  s.set.hidden = false;
  cmmFields(u.host);
}
/* The unit's /api/status in small blocks (web.c status_json). The relay is text only. */
function cmmStatus(st) {
  const q = st.mqtt || {}, p = q.poll || {}, g = st.gw || {}, w = st.wifi || {}, r = st.relay || {}, cl = st.clients || [], se = st.serial || [];
  const tag = (cls, text) => h("span", {class: cls}, text);
  const block = (title, ...lines) => h("div", {}, h("h4", {}, title), lines.filter(l => l != null && l !== "").map(l => h("p", {}, l)));
  const n = (v, one, many) => (v || 0) + " " + ((v || 0) === 1 ? one : many);
  const link = p.from === "gateway" ? (p.known ? [p.online ? tag("ok", "online") : tag("bad", "offline"), ", from the gateway's traffic"] : "not heard lately")
    : !p.on ? "not polled" : p.online ? tag("ok", "online") : p.known ? tag("bad", "offline") : "not yet polled";
  return [
    block("Controller", st.alarm ? tag("bad", "Not responding: the last 3 requests had no reply.") : null, link,
      p.from === "gateway" ? "polling off" : "last good read " + (p.age == null ? "never" : duration(p.age * 1000) + " ago") + ", " + n(p.failed, "failed read", "failed reads"),
      (typeof g.line === "string" && g.line ? g.line.toUpperCase() + ": " : "") + n(g.requests, "request", "requests") + ", " + n(g.replies, "reply", "replies"),
      n(g.timeouts, "timeout", "timeouts") + ", " + n(g.exceptions, "exception", "exceptions")
        + (g.replies && typeof g.avg_ms === "number" ? ", " + g.avg_ms + " ms average" : "")),
    block("Modbus TCP clients", ...(cl.length ? cl.map(c => [h("span", {class: "mono"}, c.ip), " ", c.write ? tag("ok", "may write") : "read only"])
      : ["No clients are connected."])),
    block("WiFi", [tag(w.state === "up" ? "ok" : "warn", WIFI_STATE[w.state] || w.state || "?"), w.state === "up" && w.rssi ? ", " + w.rssi + " dBm" : ""],
      w.ip || "no address", n(w.restarts, "module restart", "module restarts")),
    q.on ? block("MQTT", [q.up ? tag("ok", "connected") : tag(q.why ? "warn" : "", q.state + (q.why ? ": " + q.why : "")),
      !q.up && q.retry ? ", next try in " + duration(q.retry * 1000) : ""],
      "broker " + q.broker + ":" + q.port + (q.user ? " as " + q.user : ""),
      (q.published || 0) + " published, " + n(q.connects, "connect", "connects"),
      q.entities ? "discovery " + q.discovery + " of " + q.entities : null)
      : block("MQTT", "off: no broker set"),
    block("Relay, inputs and USB", "Relay control " + (r.control ? "on" : "off") + ", relay " + (r.on ? "on" : "off"),
      ...(st.inputs || []).map((x, i) => "Input " + (i + 1) + ": " + (x.use === "off" ? "not used" : x.active ? "active" : "inactive") + ", " + (x.closed ? "closed" : "open")),
      "USB power " + (st.usb && st.usb.on ? "on" : "off")),
    se.some(Boolean) ? block("Serial errors", tag("bad", "WiFi module: " + (se[0] || 0)), tag("bad", "Controller line: " + (se[1] || 0))) : null,
  ];
}
/* Put the settings in the fields, except the one being typed in and any the unit did not send (a
   card that could not be read keeps what it showed); the editing controls follow the key. */
function cmmFields(host) {
  const s = C.secs[host], u = cmmUnit(host), p = C.pending[host] || {}, can = cmmCan(u), have = u.settings || {};
  if (!s) return;
  for (const [k, e] of Object.entries(s.fields)) {
    if (document.activeElement !== e && have[k] != null) {
      const v = cmmCur(host, k), kind = CMM_SPEC[k][2];
      if (Array.isArray(kind)) e.replaceChildren(...options(kind, v));
      e.value = k === "writers" ? writersLines(v) : v == null ? "" : v;
    }
    e.disabled = !can || s.applying || have[k] == null;
    e.classList.toggle("changed", k in p);
  }
  s.pwIn.disabled = s.pwBtn.disabled = !can || s.pwBusy;
  const why = u.password_set === false ? "This unit has no web password yet: set one over USB with webpass."
    : u.key_state !== "ok" ? "Add its password on Units to change settings." : "";
  s.why.hidden = !why;
  s.why.textContent = why;
  const count = Object.keys(p).length;
  s.review.disabled = !count || !can || s.applying;
  s.discard.disabled = !count || s.applying;
  s.review.textContent = count ? "Review " + plural(count, "change") : "Review changes";
}
function cmmEdit(host, e) {
  const k = e.dataset && e.dataset.key, s = C.secs[host];
  if (!k || !s || s.applying) return;          /* the MQTT password box has no key: never pending */
  const v = k === "writers" ? writersValue(e.value) : k === "mqtt_user" ? e.value : e.value.trim();
  const p = C.pending[host] || (C.pending[host] = {}), was = p[k];
  if (v === (cmmUnit(host).settings || {})[k]) delete p[k]; else p[k] = v;
  if (!Object.keys(p).length) delete C.pending[host];
  if (p[k] !== was) closeCmmPanel(s);          /* a review shown is out of date */
  cmmFields(host);
}
function closeCmmPanel(s) {
  if (s.applying) return;
  s.panel.hidden = true;
  s.panel.replaceChildren();
}
function cmmDiscard(host) {
  const s = C.secs[host];
  if (!s || s.applying) return;
  if (document.activeElement && s.set.contains(document.activeElement)) document.activeElement.blur();
  delete C.pending[host];
  closeCmmPanel(s);
  cmmFields(host);
}
/* All the pending changes in one request: the unit takes all of them or none. A review closed by an
   edit fills its own box, no longer in the card. */
function cmmReview(host) {
  const s = C.secs[host], set = {...(C.pending[host] || {})};
  if (!s || !Object.keys(set).length) return;
  const box = h("div");
  s.panel.hidden = false;
  fill(s.panel, box);
  review(box, {title: "Review changes",
    note: h("p", {class: "hint"}, "The changes go in one request: the unit takes all of them or none, and says why if it refuses one."),
    preview: () => api("/api/cmm/preview", {host, set}),
    apply: async () => { s.applying = true; cmmFields(host); return (await api("/api/cmm/apply", {host, set})).job; },
    ended: async j => {
      if (j && j.state === "done") {
        const p = C.pending[host] || {};
        for (const [k, v] of Object.entries(set)) if (p[k] === v) delete p[k];
        if (!Object.keys(p).length) delete C.pending[host];
      }
      s.applying = false;
      cmmFields(host);
      while (C.busy) await sleep(200);
      await loadCmm();                         /* read the card back: the unit's own form of what it took */
    },
    cancel: () => closeCmmPanel(s), close: () => closeCmmPanel(s)});
}
/* The MQTT password: checked here, then sent as hex(mqttEnc(app key, nonce, password)) in a call
   signed with that nonce. The box is emptied at once, whatever happens next. */
function cmmPassForm(host, s) {
  s.pwIn = h("input", {type: "password", maxlength: 63, autocomplete: "new-password", disabled: true});
  s.pwBtn = h("button", {disabled: true}, "Change password");
  const out = s.pwOut = h("div");
  const f = h("form", {class: "row"}, h("label", {}, "Broker password", s.pwIn), s.pwBtn);
  f.onsubmit = ev => { ev.preventDefault(); cmmPassword(host, s, out); };
  return [f, h("p", {class: "hint"}, "1 to 63 printable characters. Changed on its own, not with the settings."), out];
}
function cmmPassword(host, s, out) {
  let pw = s.pwIn.value;
  s.pwIn.value = "";
  if (!/^[\x20-\x7e]{1,63}$/.test(pw)) { pw = null; return fill(out, h("p", {class: "msg bad"}, "The MQTT password: 1 to 63 printable characters.")); }
  const go = h("button", {type: "button", class: "primary"}, "Apply"), job = h("div", {class: "job"});
  const cancel = button("Cancel", () => {
    pw = null; out.replaceChildren();
    if (cmmUnit(host).error && !s.applying) s.set.hidden = true;     /* kept in view only for this */
  });
  fill(out, h("p", {}, "The MQTT password will be changed on " + host + "."), h("div", {class: "acts"}, go, cancel), job);
  go.onclick = async () => {
    go.disabled = cancel.disabled = true;
    s.pwBusy = true; cmmFields(host);
    try {
      const n = await getNonce(), b = utf(pw);
      pw = null;
      const enc = hex(mqttEnc(key, n, b));
      b.fill(0);
      await follow((await api("/api/cmm/mqttpass", {host, enc}, null, n)).job, job);
    } catch (e) { job.append(h("p", {class: "msg bad"}, e.message)); }
    finally {
      pw = null; s.pwBusy = false; cmmFields(host);
      cancel.disabled = false; cancel.textContent = "Close"; C.last = 0;
    }
  };
}

/* ---- Backups ---- */
const B = {secs: {}, copying: false};
async function loadBackups() {
  try {
    await getUnits();
    try { await portsInfo(60000); } catch (e) { /* port names only */ }
    const lists = await Promise.all(units.map(u => api("/api/backups", {host: u.host}).then(r => r.backups, e => ({error: e.message}))));
    dropGone(B.secs);
    if (!units.length) $("b-list").replaceChildren(h("p", {}, "No units yet: add them on the Units page."));
    else keepChildren($("b-list"), units.map((u, i) => { const s = backupSection(u); drawBackupHead(u, s); drawBackupList(u, s, lists[i]); return s.el; }));
    fillCopy();
  } catch (e) { say($("b-msg"), e.message, "bad"); }
}
function backupSection(u) {
  let s = B.secs[u.host];
  if (!s) {
    s = B.secs[u.host] = {head: h("div", {class: "acts"}), body: h("div"), panel: h("div", {class: "panel", hidden: true}), msg: h("p", {class: "msg", role: "status"})};
    s.el = h("section", {class: "card"}, s.head, s.body, s.panel);
  }
  return s;
}
function drawBackupHead(u, s) {
  const now = h("button", {type: "button", disabled: !u.online}, "Back up now");
  now.onclick = async () => {
    now.disabled = true; say(s.msg, "Reading its settings…");
    try {
      const r = await api("/api/backups/now", {host: u.host});
      say(s.msg, r.taken ? "Saved the backup of " + backupWhen(r.taken) + "." : "Unchanged since the last backup, so not stored again.", "ok");
      await refreshBackups(u);
    } catch (e) { say(s.msg, e.message, "bad"); }
    finally { now.disabled = !u.online; }
  };
  s.head.replaceChildren(h("h3", {class: "grow"}, u.host, u.online ? null : h("span", {class: "sub inline bad"}, "offline")), now, s.msg);
}
async function refreshBackups(u) {
  let list;
  try { list = (await api("/api/backups", {host: u.host})).backups; } catch (e) { list = {error: e.message}; }
  drawBackupList(u, backupSection(u), list);
}
function drawBackupList(u, s, list) {
  if (list.error) return s.body.replaceChildren(h("p", {class: "msg bad"}, list.error));
  if (!list.length) return s.body.replaceChildren(h("p", {class: "hint"}, "No backups yet."));
  s.body.replaceChildren(table(["Taken", "Size", ""], list.map(b => h("tr", {},
    h("td", {}, b.when), h("td", {}, size(b.size)),
    h("td", {class: "acts"},
      button("View", () => viewBackup(u, b), "small"),
      h("button", {type: "button", class: "small", disabled: !u.online, onclick: () => compareBackup(u, b)}, "Compare with now"),
      h("button", {type: "button", class: "small", disabled: isCmm(u) ? !cmmTargets(u).length : !u.online || u.key_state !== "ok",
        onclick: () => restoreBackup(u, b)}, "Restore"))))));
}
/* Where a CMM366A backup can go: the unit itself first, then the other CMM366A units, each only while
   online with a key. The source may be gone (a board swap): its backup still goes to another. */
const cmmTargets = u => [u, ...units.filter(x => isCmm(x) && x.host !== u.host)].filter(x => x.online && x.key_state === "ok");
function bPanel(u, ...kids) { const s = backupSection(u); s.panel.hidden = false; return fill(s.panel, kids); }
function closeBPanel(u) { const s = backupSection(u); s.panel.hidden = true; s.panel.replaceChildren(); }
async function viewBackup(u, b) {
  bPanel(u, h("p", {class: "hint"}, "Reading…"));
  try {
    const r = await api("/api/backups/get", {host: u.host, name: b.name});
    bPanel(u, h("h4", {}, "Backup of " + b.when), h("pre", {}, r.text), h("div", {class: "acts"}, button("Close", () => closeBPanel(u))));
  } catch (e) { bPanel(u, h("p", {class: "msg bad"}, e.message), h("div", {class: "acts"}, button("Close", () => closeBPanel(u)))); }
}
async function compareBackup(u, b) {
  bPanel(u, h("p", {class: "hint"}, "Reading the unit's settings…"));
  const close = h("div", {class: "acts"}, button("Close", () => closeBPanel(u)));
  try {
    const r = await api("/api/backups/diff", {host: u.host, name: b.name});
    bPanel(u, h("h4", {}, "The backup of " + b.when + " against " + u.host + " now"),
      r.diff.length ? diffTable(r.diff, "In the backup") : h("p", {}, "The same: the unit has every setting in this backup."),
      r.unknown.length ? h("p", {class: "note warn"}, "In the backup but not known to the unit now (a restore leaves them out): " + r.unknown.join(", ")) : null,
      r.refused ? h("p", {class: "note warn"}, "A restore of this backup is refused now. " + r.refused) : null,
      close);
  } catch (e) { bPanel(u, h("p", {class: "msg bad"}, e.message), close); }
}
function restoreBackup(u, b) {
  if (isCmm(u)) return restoreCmm(u, b);
  review(bPanel(u), {title: "Restore " + u.host + " from the backup of " + b.when, after: "From the backup", applyText: "Restore",
    note: h("p", {class: "hint"}, "To this unit only. Lines go in the gateway's order: other lines, then devices, then network lines. Changed network lines go on the unit's two-minute trial: the app keeps them once the unit answers, and if it cannot reach the unit they go back by themselves."),
    preview: () => api("/api/backups/diff", {host: u.host, name: b.name}),
    apply: async () => (await api("/api/backups/restore", {host: u.host, name: b.name})).job,
    cancel: () => closeBPanel(u)});
}
/* A CMM366A backup can go to this unit or to another CMM366A (cmmTargets): the "Restore to" choice
   reloads the diff. */
function restoreCmm(u, b) {
  const targets = cmmTargets(u);
  if (!targets.length) return bPanel(u, h("p", {class: "msg bad"}, "No CMM366A is online with a key to restore to."),
    h("div", {class: "acts"}, button("Close", () => closeBPanel(u))));
  const to = h("select", {}, options(targets.map(x => x.host)));
  to.value = targets[0].host;
  const box = h("div"), body = {host: u.host, name: b.name};
  const show = () => {
    const req = to.value === u.host ? body : {...body, to: to.value};
    review(box, {title: "Restore " + to.value + " from the backup of " + b.when, after: "From the backup", applyText: "Restore",
      note: h("p", {class: "hint"}, "The MQTT password is not in a backup: the unit keeps its own. The settings go in one request: the unit takes all of them or none."),
      preview: async () => { to.disabled = true; try { return await api("/api/backups/diff", req); } finally { to.disabled = false; } },
      apply: async () => { to.disabled = true; return (await api("/api/backups/restore", req)).job; },
      ended: () => { to.disabled = false; },
      cancel: () => closeBPanel(u)});
  };
  to.onchange = show;
  bPanel(u, h("div", {class: "row"}, h("label", {}, "Restore to", to)), box);
  show();
}
$("b-all").addEventListener("click", async ev => {
  const b = ev.currentTarget, m = $("b-msg");
  b.disabled = true; say(m, "Backing up every unit…");
  try {
    const r = await api("/api/backups/now", {all: true}), t = Object.entries(r.taken);
    say(m, t.length ? t.map(([host, v]) => host + ": " + (v == null ? "unchanged, not stored again" : v.startsWith("error: ") ? v.slice(7) : "saved")).join("; ") + "." : "No units.",
      t.some(([, v]) => v && v.startsWith("error: ")) ? "bad" : "ok");
    await loadBackups();
  } catch (e) { say(m, e.message, "bad"); }
  finally { b.disabled = false; }
});
/* Copy a port */
function fillCopyPorts(hostSel, portSel) {
  const was = portSel.value;
  portSel.replaceChildren(...options(unitPorts(hostSel.value).map(p => [String(p.n), portName(p)])));
  if ([...portSel.options].some(o => o.value === was)) portSel.value = was;
}
function fillCopy() {
  for (const [hs, ps] of [["c-fh", "c-fp"], ["c-th", "c-tp"]]) {
    const sel = $(hs), was = sel.value;
    sel.replaceChildren(...options(gateways(units).map(u => u.host)));
    if (units.some(u => u.host === was)) sel.value = was;
    fillCopyPorts(sel, $(ps));
  }
}
for (const id of ["c-fh", "c-fp", "c-th", "c-tp", "c-dev"]) $(id).addEventListener("change", ev => {
  if (id === "c-fh") fillCopyPorts($("c-fh"), $("c-fp"));
  if (id === "c-th") fillCopyPorts($("c-th"), $("c-tp"));
  if (!B.copying) $("c-box").replaceChildren();      /* a review shown is for the old choice */
});
$("c-go").addEventListener("click", () => {
  const a = {from_host: $("c-fh").value, from_port: +$("c-fp").value, to_host: $("c-th").value, to_port: +$("c-tp").value, devices: $("c-dev").checked};
  if (!a.from_host || !a.to_host) return $("c-box").replaceChildren(h("p", {class: "msg bad"}, "No units yet."));
  const set = on => { B.copying = on; for (const id of ["c-fh", "c-fp", "c-th", "c-tp", "c-dev", "c-go"]) $(id).disabled = on; };
  review($("c-box"), {title: "Copy " + a.from_host + " port " + a.from_port + " to " + a.to_host + " port " + a.to_port + (a.devices ? ", with its devices" : ""),
    preview: () => api("/api/copy/preview", a),
    apply: async () => { set(true); return (await api("/api/copy/apply", a)).job; },
    ended: () => set(false),
    cancel: () => $("c-box").replaceChildren()});
});

/* ---- Firmware ---- */
const FW = {data: null};
async function loadFirmware() {
  try { FW.data = await api("/api/firmware"); cmmTab(FW.data.units.some(isCmm)); drawFirmware(); }
  catch (e) { say($("f-msg"), e.message, "bad"); }
}
function drawFirmware() {
  const {library, units: us} = FW.data;
  $("f-lib").replaceChildren(...["n540", "n580", "cmm366a"].filter(board => board !== "cmm366a" || (library.cmm366a || []).length || us.some(isCmm)).map(board => {
    const files = library[board] || [];
    return h("div", {}, h("h3", {}, board.toUpperCase() + " files"), files.length ? table(["Version", "Size", "SHA-256", ""], files.map(f => h("tr", {},
      h("td", {}, h("b", {}, f.version)), h("td", {}, size(f.size)), h("td", {class: "mono", title: f.sha}, f.sha.slice(0, 16) + "…"),
      h("td", {class: "acts"}, button("Install…", () => installPick(f), "small"), button("Delete", () => deleteFile(f), "small"))))) : h("p", {class: "hint"}, "None."));
  }));
  $("f-units").replaceChildren(us.length ? table(["Unit", "Board", "Runs", "Kept firmware"], us.map(u => h("tr", {},
    h("td", {}, h("b", {}, u.host), !u.online ? h("span", {class: "sub bad"}, "offline") : u.key_state !== "ok" ? h("span", {class: "sub"}, "no key: add its password on the Units page") : null),
    h("td", {}, (u.board || "unknown").toUpperCase()),
    h("td", {}, runs(u), h("span", {class: "sub"}, u.update_key ? "has an update key" : "")),
    h("td", {}, keptImages(u))))) : h("p", {}, "No units yet."));
}
/* The unit list is refreshed every 30 s; the kept images are read now. Right after an install
   the running image is the fresher of the two. */
function running(u) { const r = (u.kept || []).find(i => i.running); return (r ? r.version : u.version) || "?"; }
function runs(u) {
  const v = running(u);
  return [v, h("span", {class: "sub"}, v === u.version ? "slot " + slotName(u, u.slot) : "slot: at the next check")];
}
function keptImages(u) {
  if (!u.kept) return h("span", {class: "hint"}, u.online && u.key_state === "ok" ? "could not be read" : "—");
  if (!u.kept.length) return "none";
  return h("table", {class: "vals"}, h("tbody", {}, u.kept.map(i => h("tr", {},
    h("td", {}, i.version, isCmm(u) && typeof i.slot === "number" ? h("span", {class: "sub"}, "slot " + slotName(u, i.slot)) : null), h("td", {class: "hint"}, size(i.size)),
    h("td", {}, i.running ? h("span", {class: "ok"}, "running") : cmmNoRollback(u, i) ? h("span", {class: "hint"}, cmmNoRollback(u, i))
      : button("Roll back to this", () => rollback(u, i), "small"))))));
}
/* A CMM366A starts again only an image that was kept and not dropped since (it refuses the others). */
const cmmNoRollback = (u, i) => !isCmm(u) ? null : i.dropped ? "dropped by a rollback" : !i.kept ? "never kept" : null;
function fwPanel(...kids) { const p = $("f-panel"); p.hidden = false; fill(p, kids); p.scrollIntoView({block: "nearest"}); return p; }
function closeFw() { $("f-panel").hidden = true; $("f-panel").replaceChildren(); }
$("f-up").addEventListener("click", async ev => {
  const b = ev.currentTarget, m = $("f-msg"), file = $("f-file").files[0];
  if (!file) return say(m, "Choose a file first: a gateway's build/app.bin or a release's app.bin, or a CMM366A's cmm366a-update.bin.", "bad");
  if (file.size > 4 * 1024 * 1024) return say(m, "That file is larger than any app image.", "bad");
  b.disabled = true; say(m, "Sending " + file.name + "…");
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const r = await api("/api/firmware/upload", null, bytes);
    say(m, "Added " + r.board.toUpperCase() + " " + r.version + " (" + size(r.size) + ").", "ok");
    $("f-file").value = "";
    await loadFirmware();
  } catch (e) { say(m, e.message, "bad"); }
  finally { b.disabled = false; }
});
function installPick(f) {
  const BRD = f.board.toUpperCase(), us = FW.data.units.filter(u => u.board === f.board), m = h("p", {class: "msg", role: "status"});
  const boxes = us.map(u => {
    const why = !u.online ? "offline" : u.key_state !== "ok" ? "no key: add its password on the Units page" : "";
    return {u, why, cb: h("input", {type: "checkbox", value: u.host, disabled: !!why})};
  });
  const next = h("button", {type: "button", class: "primary", disabled: !boxes.some(x => !x.why)}, "Next");
  next.onclick = () => {
    const chosen = boxes.filter(x => x.cb.checked).map(x => x.u);
    if (!chosen.length) return say(m, "Choose at least one unit.", "bad");
    installConfirm(f, chosen);
  };
  fwPanel(h("h3", {}, "Install " + f.version + " (" + BRD + ")"),
    us.length ? h("div", {class: "checks"}, boxes.map(x => h("label", {class: "check"}, x.cb,
      x.u.host + ": runs " + running(x.u) + (isCmm(x.u) && x.u.slot != null ? " in slot " + slotName(x.u, x.u.slot) : "") + (x.why ? " (" + x.why + ")" : "")))) : h("p", {}, "No " + BRD + " units."),
    us.length < FW.data.units.length ? h("p", {class: "hint"}, "Only " + BRD + " units are offered: this file is for the " + BRD + ".") : null,
    h("div", {class: "acts"}, next, button("Cancel", closeFw), m));
}
function installConfirm(f, chosen) {
  const go = h("button", {type: "button", class: "primary"}, "Install"), back = button("Back", () => installPick(f)), out = h("div", {class: "job"});
  fwPanel(h("h3", {}, "Install " + f.version + " (" + f.board.toUpperCase() + ")"),
    table(["Unit", "Runs now", "After"], chosen.map(u => h("tr", {}, h("td", {}, u.host), h("td", {}, running(u)), h("td", {}, f.version)))),
    chosen.filter(u => u.update_key).map(u => h("p", {class: "note warn"},
      "Installing on " + u.host + ": this file must come from a build with your own update key, or tools/n540.py update stops working for that unit.")),
    h("p", {class: "hint"}, "One unit at a time, stopping at the first failure. Each unit restarts into the new firmware; the app checks its version and slot, then keeps it."),
    chosen.some(isCmm) ? h("p", {class: "hint"}, "The unit restarts into the new image and the Manager keeps it once it answers. Installs are refused while the relay is on.") : null,
    h("div", {class: "acts"}, go, back), out);
  go.onclick = async () => {
    go.disabled = back.disabled = true;
    try { await follow((await api("/api/firmware/install", {hosts: chosen.map(u => u.host), board: f.board, version: f.version})).job, out); }
    catch (e) { out.append(h("p", {class: "msg bad"}, e.message)); }
    back.disabled = false; back.textContent = "Close"; back.onclick = closeFw;
    loadFirmware();
  };
}
function rollback(u, i) {
  const go = h("button", {type: "button", class: "primary"}, "Roll back"), cancel = button("Cancel", closeFw), out = h("div", {class: "job"});
  fwPanel(h("h3", {}, "Roll " + u.host + " back to " + i.version),
    h("p", {}, u.host + " runs " + running(u) + ". It restarts into " + i.version + ", the copy it keeps; the app checks that it started, then keeps it."),
    h("div", {class: "acts"}, go, cancel), out);
  go.onclick = async () => {
    go.disabled = cancel.disabled = true;
    try { await follow((await api("/api/firmware/rollback", {host: u.host, sha: i.sha})).job, out); }
    catch (e) { out.append(h("p", {class: "msg bad"}, e.message)); }
    cancel.disabled = false; cancel.textContent = "Close";
    loadFirmware();
  };
}
function deleteFile(f) {
  const yes = h("button", {type: "button", class: "danger"}, "Delete"), m = h("p", {class: "msg", role: "status"});
  yes.onclick = async () => {
    yes.disabled = true;
    try {
      await api("/api/firmware/delete", {board: f.board, version: f.version});
      closeFw(); say($("f-msg"), "Deleted " + f.board.toUpperCase() + " " + f.version + ".", "ok");
      await loadFirmware();
    } catch (e) { say(m, e.message, "bad"); yes.disabled = false; }
  };
  fwPanel(h("p", {}, "Delete " + f.board.toUpperCase() + " " + f.version + " from this app's library? The units keep what they run and what they keep."),
    h("div", {class: "acts"}, yes, button("Cancel", closeFw), m));
}

/* ---- App: change the app's password ---- */
/* The new key travels as newkey XOR HMAC(old key, "newkey\n" + nonce), the same nonce signing the call. */
$("chpw").addEventListener("submit", async ev => {
  ev.preventDefault();
  const f = ev.target, m = f.querySelector(".msg"), btn = f.querySelector("button"), a = f.elements.a.value;
  if (a.length < 8) return say(m, "At least 8 characters.", "bad");
  if (a !== f.elements.b.value) return say(m, "The two passwords are not the same.", "bad");
  btn.disabled = true;
  try {
    say(m, "Changing…"); await paint();
    const salt = crypto.getRandomValues(new Uint8Array(16)), nk = pbkdf2(utf(a), salt, ROUNDS), n = await getNonce();
    await api("/api/app/password", null, utf("salt=" + hex(salt) + "\nkey=" + hex(xorPad(key, "newkey\n", n, nk))), n);
    key = nk; keep(nk);
    f.reset();
    say(m, "Changed. Other browsers signed in with the old password must sign in again.", "ok");
  } catch (e) { say(m, e.message, "bad"); }
  finally { btn.disabled = false; }
});

/* ---- start ---- */
{
  let msg = ["", ""];
  try { const s = sessionStorage.getItem(MSG_NAME); sessionStorage.removeItem(MSG_NAME); if (s) msg = JSON.parse(s); } catch (e) { /* none */ }
  const k = kept();
  if (k) enter(k); else showSignin(msg[0], msg[1]);
}
