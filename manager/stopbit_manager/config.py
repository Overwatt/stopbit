"""Settings, all from the environment (the compose stack sets them)."""
import os
import re
from dataclasses import dataclass, field

WEB_DEFAULT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "web")
# Underscores too: Docker service names have them, and browsers send them.
HOST_NAME = re.compile(r"(?=.{1,253}$)[a-z0-9_]([a-z0-9_-]{0,61}[a-z0-9_])?(\.[a-z0-9_]([a-z0-9_-]{0,61}[a-z0-9_])?)*")


def _hosts(env):
    """STOPBIT_HOSTS: the names the app answers to besides its addresses and localhost, lower
    case and without a trailing dot. Anything that is not a plain host name stops the app."""
    out = []
    for s in env.get("STOPBIT_HOSTS", "").split(","):
        name = s.strip().lower().rstrip(".")
        if not name:
            continue
        if not HOST_NAME.fullmatch(name):
            raise ValueError(f"STOPBIT_HOSTS: {s.strip()!r} is not a host name (give names only, "
                             "without http:// or a port)")
        out.append(name)
    return tuple(out)


def _int(env, name, default, lo, hi):
    raw = env.get(name)
    if raw is None or raw.strip() == "":
        return default
    try:
        v = int(raw.strip())
    except ValueError:
        raise ValueError(f"{name} must be a whole number, got {raw!r}") from None
    if not lo <= v <= hi:
        raise ValueError(f"{name} must be between {lo} and {hi}, got {v}")
    return v


@dataclass
class Config:
    scan: list = field(default_factory=list)
    backup_at: str | None = "03:30"
    keep: int = 30
    port: int = 8080
    host: str = "0.0.0.0"
    data: str = "/data"
    web: str = WEB_DEFAULT
    hosts: tuple = ()

    @classmethod
    def from_env(cls, env):
        from .units import expand        # here: units imports the server, which config must not need
        scan = [s.strip() for s in env.get("STOPBIT_SCAN", "").split(",") if s.strip()]
        try:
            expand(scan)                  # a bad range stops the app at start, not the hourly scan
        except ValueError as e:
            raise ValueError(f"STOPBIT_SCAN: {e}") from None
        at = env.get("STOPBIT_BACKUP_AT", "03:30").strip()
        if at == "":
            at = None
        elif not re.fullmatch(r"\d\d:\d\d", at):
            raise ValueError(f"STOPBIT_BACKUP_AT must look like 03:30, got {at!r}")
        else:
            h, m = int(at[:2]), int(at[3:])
            if h > 23 or m > 59:
                raise ValueError(f"STOPBIT_BACKUP_AT is not a time of day: {at!r}")
        return cls(
            scan=scan,
            backup_at=at,
            keep=_int(env, "STOPBIT_KEEP", 30, 1, 1_000_000),
            port=_int(env, "STOPBIT_PORT", 8080, 0, 65535),
            host=env.get("STOPBIT_HOST") or "0.0.0.0",
            data=env.get("STOPBIT_DATA") or "/data",
            web=env.get("STOPBIT_WEB") or WEB_DEFAULT,
            hosts=_hosts(env),
        )
