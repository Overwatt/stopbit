"""Gateway settings text as data: parsing, the port and device views, and changes. No I/O."""
import re

PORT_ONLY = re.compile(r"port\d+\.")
DEV_ONLY = re.compile(r"dev\d+\.")
# The CMM366A's network settings, in the unit's order (CFG_NET_NAMES in cmm366a/src/app/config.c).
CMM_KEYS = ("writers", "line", "rs485_baud", "rs485_format", "rs485_timeout_ms", "rs485_turn_ms", "mqtt_host",
            "mqtt_port", "mqtt_user", "mqtt_prefix", "poll", "poll_s", "poll_unit", "relay_control", "input1",
            "input2", "usb_power")
DEV_FIELDS = ("profile", "name", "label", "port", "address", "enabled", "controls", "ids", "prefix")


def parse(text):
    cfg = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        k, eq, v = line.partition("=")
        if eq:
            cfg[k.strip()] = v
    return cfg


def _group(cfg, prefix):
    groups = {}
    for k, v in cfg.items():
        m = re.fullmatch(prefix + r"(\d+)\.(\w+)", k)
        if m:
            groups.setdefault(int(m[1]), {})[m[2]] = v
    return groups


def ports(cfg):
    return [{"n": n, **g} for n, g in sorted(_group(cfg, "port").items())]


def devices(cfg):
    return [{"n": n, **{f: g.get(f, "") for f in DEV_FIELDS}}
            for n, g in sorted(_group(cfg, "dev").items()) if g.get("profile")]


def free_devices(cfg):
    g = _group(cfg, "dev")
    return [n for n in range(1, 17) if not g.get(n, {}).get("profile")]


def changes(cfg, want):
    for k in want:
        if k not in cfg:
            raise ValueError(f"unknown setting {k}")
    return [f"{k}={want[k]}" for k in cfg if k in want and cfg[k] != want[k]]


def diff(cfg, lines):
    out = []
    for line in lines:
        k, _, v = line.partition("=")
        out.append({"key": k, "before": cfg.get(k), "after": v})
    return out


def with_dev_fields(cfg):
    """A free device shows only its profile; adding one sets the other fields too."""
    out = dict(cfg)
    for n in range(1, 17):
        for f in DEV_FIELDS:
            out.setdefault(f"dev{n}.{f}", "")
    return out


def copy_port(src, src_port, dst, dst_port, with_devices, dst_name="the target unit"):
    """Lines that make dst's port dst_port like src's src_port (the unit's own address is not copied)."""
    pre, out = f"port{src_port}.", {}
    taken = {g.get("local_port") for n, g in _group(dst, "port").items() if n != dst_port}
    for k, v in src.items():
        if not k.startswith(pre):
            continue
        field = k[len(pre):]
        if field == "ip" or (field == "local_port" and v in taken):
            continue
        out[f"port{dst_port}.{field}"] = v
    if with_devices:
        mine = [d for d in _group(src, "dev").items() if d[1].get("profile") and d[1].get("port") == str(src_port)]
        free = free_devices(dst)
        if len(free) < len(mine):
            raise ValueError(f"{dst_name} has room for {len(free)} more devices, the port has {len(mine)}")
        for (_, g), slot in zip(mine, free):
            for f, v in g.items():
                out[f"dev{slot}.{f}"] = v
            out[f"dev{slot}.port"] = str(dst_port)
    return [f"{k}={v}" for k, v in out.items() if dst.get(k) != v]
