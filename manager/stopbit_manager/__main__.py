import os
import sys

from . import __version__, server
from .config import Config


def main():
    try:
        cfg = Config.from_env(os.environ)
    except ValueError as e:
        sys.exit(f"stopbit_manager: {e}")
    ctx = server.build_context(cfg)
    srv = server.make_server(cfg, ctx)
    print(f"Stopbit Manager {__version__} listening on 0.0.0.0:{srv.server_address[1]}, data in {cfg.data}", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


main()
