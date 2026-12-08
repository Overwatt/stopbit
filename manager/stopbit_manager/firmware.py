"""The firmware library (app images kept on this machine), installs one unit at a time, and rollback."""
import hashlib
import os
import re
from concurrent.futures import ThreadPoolExecutor

import stopbitlib as sb

from .jobs import Failed
from .server import ApiError, route
from .units import BOARDS

MAX_IMAGE = 2 * 1024 * 1024
VERSION = re.compile(r"[\w.+-]{1,24}", re.ASCII)
SHA = re.compile(r"[0-9a-f]{64}")
NOT_APP = "not a Stopbit app image (loader images are installed with tools/n540.py)"
NOT_UPDATE = "a CMM366A file must be the update file, cmm366a-update.bin"
CMM_FACTORY = "the CMM366A factory file goes over USB with tools/flash_dfu.sh"
IN_LOADER = "is in its loader: update it with tools/n540.py"


def _version(v):
    """A version that is safe to use as a file name, or ApiError 400."""
    if not isinstance(v, str) or not VERSION.fullmatch(v) or ".." in v or v.startswith("."):
        raise ApiError(400, "the version must be 1 to 24 letters, digits and . + - _")
    return v


def _board(b):
    if not isinstance(b, str) or b not in BOARDS:
        raise ApiError(400, "board must be " + ", ".join(BOARDS[:-1]) + " or " + BOARDS[-1])
    return b


def _one_cmm_image(img):
    """True when img is one CMM366A image on its own: the size its identity block gives is the whole
    file. The block (cmm366a/src/app/fw_id.h, at 0x2A0 to 0x2C4) holds magic, link_addr, version[24]
    and end, the address just past the image, so the image's size is end - link_addr."""
    if len(img) < 0x2C4:
        return False
    link_addr = int.from_bytes(img[0x2A4:0x2A8], "little")
    end = int.from_bytes(img[0x2C0:0x2C4], "little")
    return end - link_addr == len(img)


def _failed(host, e):
    """End a firmware job with the unit's name first. An unexpected error keeps its cause, so the
    job's log shows where it came from."""
    msg = str(getattr(e, "message", None) or e) or type(e).__name__
    if isinstance(e, (ApiError, Failed)):
        raise Failed(f"{host}: {msg}") from None
    raise RuntimeError(f"{host}: {msg}") from e


class Firmware:
    def __init__(self, store, units, jobs):
        self.store, self.units, self.jobs = store, units, jobs

    def _rel(self, board, version):
        return f"firmware/{board}/{version}.bin"

    # -- the library
    def add(self, img):
        ident = sb.image_identity(img)
        if ident["kind"] == "loader" and ident["board"] == "cmm366a":
            raise ApiError(400, CMM_FACTORY)
        if ident["kind"] != "app" or ident["board"] not in BOARDS:
            raise ApiError(400, NOT_APP)
        if ident["board"] == "cmm366a":
            self._check_cmm(img)
        if len(img) > MAX_IMAGE:
            raise ApiError(400, "image is larger than 2 MiB")
        board, version = ident["board"], _version(ident["version"])
        sha = hashlib.sha256(img).hexdigest()
        try:
            names = os.listdir(self.store.path("firmware", board))
        except FileNotFoundError:
            names = []
        for n in names:                    # a version is in the library once, whatever its case
            if not n.endswith(".bin") or n[:-4].lower() != version.lower():
                continue
            with open(self.store.path("firmware", board, n), "rb") as f:
                if f.read() == img:        # the same file again: the entry already there
                    return {"board": board, "version": n[:-4], "size": len(img), "sha": sha}
            if n[:-4] == version:
                raise ApiError(409, f"version {version} is already in the library with different contents; "
                                    "delete it first")
            raise ApiError(409, f"a file named {n[:-4]} is already in the library; delete it first")
        self.store.write_bytes(self._rel(board, version), img)
        return {"board": board, "version": version, "size": len(img), "sha": sha}

    @staticmethod
    def _check_cmm(img):
        """An update file holds both slot images. A single image (its own end covers the file) is refused."""
        try:
            sb.cmm_split(img)
        except sb.GatewayError as e:
            if _one_cmm_image(img):
                raise ApiError(400, NOT_UPDATE) from None
            raise ApiError(400, str(e)) from None

    def _read(self, board, version):
        try:
            with open(self.store.path(*self._rel(_board(board), _version(version)).split("/")), "rb") as f:
                return f.read()
        except FileNotFoundError:
            raise ApiError(404, f"no {board} image {version} in the library") from None

    def library(self):
        out = {}
        for board in BOARDS:
            d = self.store.path("firmware", board)
            items = []
            try:
                names = os.listdir(d)
            except FileNotFoundError:
                names = []
            for n in names:
                if not n.endswith(".bin") or not VERSION.fullmatch(n[:-4]):
                    continue
                try:
                    st = os.stat(os.path.join(d, n))
                    with open(os.path.join(d, n), "rb") as f:
                        sha = hashlib.sha256(f.read()).hexdigest()
                except OSError:
                    continue
                items.append((st.st_mtime, {"board": board, "version": n[:-4], "size": st.st_size, "sha": sha}))
            out[board] = [i for _, i in sorted(items, key=lambda t: (t[0], t[1]["version"]), reverse=True)]
        return out

    def delete(self, board, version):
        self._read(board, version)                       # 404 if missing, 400 if the names are bad
        os.unlink(self.store.path(*self._rel(board, version).split("/")))

    # -- units
    def _kept(self, u):
        if u["key_state"] != "ok" or not u["online"]:
            return None
        try:
            lib = self.units.get_json(u["host"], "/api/library")
        except Exception:
            return None
        imgs = lib.get("images") if isinstance(lib, dict) else None
        return imgs if isinstance(imgs, list) else None

    def units_view(self):
        us = self.units.list()
        with ThreadPoolExecutor(max_workers=max(1, min(8, len(us)))) as ex:
            kept = list(ex.map(self._kept, us))
        return [{"host": u["host"], "board": u.get("board"), "version": u.get("version"), "slot": u.get("slot"),
                 "update_key": u["update_key"], "online": u["online"], "key_state": u["key_state"], "kept": k}
                for u, k in zip(us, kept)]

    # -- install
    def install(self, hosts, board, version):
        _board(board), _version(version)
        if (not isinstance(hosts, list) or not hosts or not all(isinstance(h, str) and h for h in hosts)
                or len(set(hosts)) != len(hosts)):
            raise ApiError(400, "hosts must be a list of unit names, each once")
        with self.units.reg:
            known = {h: dict(self.units.units[h]) for h in hosts if h in self.units.units}
        for h in hosts:
            if h not in known:
                raise ApiError(400, f"{h} is not a unit the manager knows")
            if known[h].get("mode", "app") != "app":
                raise ApiError(409, f"{h} {IN_LOADER}")
            b = known[h].get("board")
            if b is None:
                raise ApiError(400, f"{h}: board unknown")
            if b != board:
                raise ApiError(400, f"{h} is {'a' if b == 'cmm366a' else 'an'} {b.upper()}; "
                                    f"this file is for the {board.upper()}")
        img = self._read(board, version)
        want = sb.image_identity(img)["version"]          # what the unit will report, not the file's name
        for h in hosts:
            self.units.device(h)                          # a missing or refused key now, not in the job

        def run(job):
            for host in hosts:
                try:
                    with self.units.session(host) as d:
                        job.step(f"installing on {host}")
                        st = d.get_json("/status")
                        if st.get("mode") != "app":
                            raise ApiError(409, f"it {IN_LOADER}")
                        slot = sb.install_app(d, img)
                        job.step(f"waiting for {host} to restart")
                        sb.confirm_started(d, want, slot, st["boots"])
                except Exception as e:
                    _failed(host, e)
                finally:
                    self.units.forget(host)
                self.units.refresh(host)                  # version and slot right at once, not at the next poll
                job.step(f"{host} runs {want}, kept")
            job.done({"installed": list(hosts)})
        return self.jobs.start(f"Install {version} on {', '.join(hosts)}", run)

    def rollback(self, host, sha):
        if not isinstance(sha, str) or not SHA.fullmatch(sha):
            raise ApiError(400, "sha must be 64 hex digits")
        lib = self.units.get_json(host, "/api/library")
        imgs = lib.get("images") if isinstance(lib, dict) else None
        if not isinstance(imgs, list):
            raise ApiError(502, f"{host} sent a library the manager cannot read")
        want = next((i.get("version") for i in imgs if isinstance(i, dict) and i.get("sha") == sha), None)
        if not want:
            raise ApiError(404, f"{host} keeps no image with that checksum")

        def run(job):
            try:
                with self.units.session(host) as d:
                    job.step(f"rolling {host} back to {want}")
                    before = d.get_json("/status")["boots"]
                    out = d.auth("POST", "/rollback", f"sha={sha}".encode(), timeout=60)
                    if b"slot=" not in out:
                        raise sb.GatewayError(f"unexpected answer to rollback: {out[:60]!r}")
                    slot = int(out.split(b"slot=")[1].split()[0])
                    job.step(f"waiting for {host} to restart")
                    sb.confirm_started(d, want, slot, before)
            except Exception as e:
                _failed(host, e)
            finally:
                self.units.forget(host)
            self.units.refresh(host)
            job.step(f"{host} runs {want}, kept")
            job.done({"version": want})
        return self.jobs.start(f"Roll {host} back to {want}", run)


def _req(req, *names):
    return [req.json.get(n) for n in names]


@route("/api/firmware")
def r_firmware(ctx, req):
    return 200, {"library": ctx.firmware.library(), "units": ctx.firmware.units_view()}


@route("/api/firmware/upload")
def r_upload(ctx, req):
    return 200, ctx.firmware.add(req.body)


@route("/api/firmware/delete")
def r_delete(ctx, req):
    board, version = _req(req, "board", "version")
    ctx.firmware.delete(board, version)
    return 200, {"ok": True}


@route("/api/firmware/install")
def r_install(ctx, req):
    hosts, board, version = _req(req, "hosts", "board", "version")
    return 200, {"job": ctx.firmware.install(hosts, board, version)}


@route("/api/firmware/rollback")
def r_rollback(ctx, req):
    host, sha = _req(req, "host", "sha")
    if not isinstance(host, str) or not host:
        raise ApiError(400, "host missing")
    return 200, {"job": ctx.firmware.rollback(host, sha)}
