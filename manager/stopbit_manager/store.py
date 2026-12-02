"""JSON files in the data directory, written atomically."""
import json
import os
import tempfile


FORMAT = 1          # the layout of the files in the data directory; raise it when that changes


class StoreError(Exception):
    """A file exists but cannot be read; never treated as 'missing'."""


def check_format(store):
    """format.json says which layout the data directory holds. Data with none is from before it
    was recorded, which is format 1, and is marked so. A newer format is refused (an older app
    would misread the files and could write them back wrong), as is a damaged record of it."""
    p, missing = store.path("format.json"), object()
    rec = store.read("format.json", missing)            # damaged: StoreError, naming the file
    if rec is missing:                                  # (a file holding null is not missing: invalid)
        store.write("format.json", {"format": FORMAT})
        return
    n = rec.get("format") if isinstance(rec, dict) else None
    if not (type(n) is int and n >= 1):
        raise StoreError(f'{p} is not valid: it should name the data format, like {{"format": {FORMAT}}}')
    if n > FORMAT:
        raise StoreError(f"{p}: this data was written by a newer Stopbit Manager (format {n}; this one reads "
                         f"format {FORMAT}). Run that version or a later one, or restore a copy of the volume "
                         "from before the upgrade.")


class Store:
    def __init__(self, data_dir):
        self.dir = data_dir
        os.makedirs(self.dir, exist_ok=True)

    def path(self, *parts):
        for p in parts:
            if ".." in p or p.startswith("/"):
                raise ValueError(f"bad path part {p!r}")
        return os.path.join(self.dir, *parts)

    def read(self, name, default=None):
        """The parsed file; the default only when it does not exist. A damaged file raises StoreError."""
        p = self.path(name)
        try:
            with open(p, "rb") as f:
                raw = f.read()
        except FileNotFoundError:
            return default
        try:
            return json.loads(raw.decode())
        except ValueError as e:   # includes UnicodeDecodeError
            raise StoreError(f"{p} is damaged ({e})") from None

    def write(self, name, obj, secret=False):
        self.write_bytes(name, json.dumps(obj, indent=1, sort_keys=True).encode(), secret)

    def write_bytes(self, name, data, secret=False):
        # Every file is 0600 (they hold keys or backups of settings); `secret` is kept
        # for callers that want to say so explicitly.
        final = self.path(name)
        d = os.path.dirname(final)
        os.makedirs(d, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=d, prefix=".tmp-")
        try:
            with os.fdopen(fd, "wb") as f:
                os.fchmod(f.fileno(), 0o600)
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
            os.replace(tmp, final)
        except BaseException:
            try:
                os.unlink(tmp)
            except FileNotFoundError:
                pass
            raise
        dfd = os.open(d, os.O_RDONLY)
        try:
            os.fsync(dfd)
        finally:
            os.close(dfd)
