"""Find a USB serial device on macOS by the product name of the USB device that owns it.

The ioreg tree is walked properly: each serial node (IOCalloutDevice) belongs to its nearest
IOUSBHostDevice ancestor. (Matching a whole top-level block is wrong: a hub's block holds every
device behind it, so its first serial node can belong to a different device.)
"""
import re
import subprocess

_OBJ = re.compile(r"^([ |]*)\+-o (.+?)  <class (\w+)")
_PROP = re.compile(r'"(USB Product Name|IOCalloutDevice)" = "([^"]*)"')


def serial_ports():
    """Return [(product name, /dev/cu.* path)] for every USB serial device."""
    out = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-l", "-w0"],
                         capture_output=True, text=True).stdout
    stack = []                     # [(column, class, {props})]
    found = []
    for line in out.splitlines():
        m = _OBJ.match(line)
        if m:
            col = len(m.group(1))
            while stack and stack[-1][0] >= col:
                stack.pop()
            stack.append((col, m.group(3), {}))
            continue
        p = _PROP.search(line)
        if not p or not stack:
            continue
        stack[-1][2][p.group(1)] = p.group(2)
        if p.group(1) == "IOCalloutDevice":
            owner = next((s for s in reversed(stack) if s[1] == "IOUSBHostDevice"), None)
            if owner:
                found.append((owner[2].get("USB Product Name", ""), p.group(2)))
    return found


def find_port(product_prefix):
    """The serial device whose owning USB device's product name starts with product_prefix.
    None if there is none; raises if there are several, so we never guess."""
    hits = [dev for name, dev in serial_ports() if name.startswith(product_prefix)]
    if len(hits) > 1:
        raise SystemExit(f"several devices match {product_prefix!r}: {hits}")
    return hits[0] if hits else None


if __name__ == "__main__":
    for name, dev in serial_ports():
        print(f"{dev}  ({name})")
