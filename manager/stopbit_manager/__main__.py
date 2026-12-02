import os
import sys

from . import __version__, server
from .auth import AuthError
from .config import Config
from .store import StoreError


def main():
    try:
        cfg = Config.from_env(os.environ)
    except ValueError as e:
        sys.exit(f"stopbit_manager: {e}")
    try:
        ctx = server.build_context(cfg)
    except (AuthError, StoreError) as e:
        sys.exit(f"stopbit_manager: {e}")
    except OSError as e:                  # e.g. a bind mount the app's user cannot write
        sys.exit(f"stopbit_manager: cannot use the data directory {cfg.data}: {e.strerror or e}")
    srv = server.make_server(cfg, ctx)
    print(f"Stopbit Manager {__version__} listening on {cfg.host}:{srv.server_address[1]}, data in {cfg.data}", flush=True)
    ctx.units.start_poller()
    ctx.units.start_scanner(cfg.scan)
    if cfg.backup_at:
        ctx.backups.start_scheduler(cfg.backup_at)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


main()
