"""JSON files in the data directory, written atomically."""
import json
import os
import tempfile
import threading


class Store:
    def __init__(self, data_dir):
        self.dir = data_dir
        os.makedirs(self.dir, exist_ok=True)
        self.lock = threading.Lock()

    def path(self, *parts):
        return os.path.join(self.dir, *parts)

    def read(self, name, default=None):
        try:
            with open(self.path(name), "rb") as f:
                return json.loads(f.read().decode())
        except (FileNotFoundError, ValueError):
            return default

    def write(self, name, obj, secret=False):
        self.write_bytes(name, json.dumps(obj, indent=1, sort_keys=True).encode(), secret)

    def write_bytes(self, name, data, secret=False):
        final = self.path(name)
        os.makedirs(os.path.dirname(final), exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(final), prefix=".tmp-")
        try:
            with os.fdopen(fd, "wb") as f:
                if secret:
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
