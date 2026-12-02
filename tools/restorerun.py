#!/usr/bin/env python3
"""Write saved flash images (a unit's stock firmware, as dumped over SWD) back into an N580.

usage: tools/restorerun.py DUMPDIR [--host HOST] [--build BUILD] [--real]
       tools/restorerun.py DUMPDIR --net UNIT [--build BUILD] [--real]

--net UNIT: over the network instead of SWD. The unit's own loader is asked to run the network
restore program (BUILD/restore_net.bin, via `tools/n540.py UNIT run`, signed with the update key);
each piece then goes to it as a signed POST. Until the internal step the unit's loader stays in
its internal flash, so a failure part-way leaves the unit reachable on the network.

DUMPDIR holds extflash0.bin and extflash1.bin (2 MB each), internal_bootloader.bin (128 KB) and the
SHA256SUMS taken when they were dumped; any file that no longer matches stops it before anything runs.
The restore program (BUILD/restore_ram.bin, src/installer/restore.c) runs from RAM over the ST-Link on
HOST and gets each image 256 KB at a time; it checks each piece's CRC, compares it with the flash and,
with --real, erases, writes and reads it back, feeding the watchdog throughout.

Default (dry run): compares only, writes nothing; prints how many bytes of each piece differ.
--real: writes the SPI4 chip (settings), then the QSPI-pin chip (program), then, only if all of that
  succeeded, the internal flash, which restarts the chip into what was written. A failure stops it
  before the next piece; until the internal step the unit's own loader still starts.
"""
import hashlib, os, re, shlex, struct, subprocess, sys, tempfile, zlib
from collections import namedtuple

EXT_SIZE, INT_SIZE, CHUNK = 0x200000, 0x20000, 0x40000
RC_COMPARE, RC_WRITE, RC_INTERNAL = 1, 2, 3
FILES = {0: "extflash0.bin", 1: "extflash1.bin", 2: "internal_bootloader.bin"}
SIZES = {0: EXT_SIZE, 1: EXT_SIZE, 2: INT_SIZE}
BOX, MAGIC, BUF = 0x3001FF00, 0x52545352, 0x24000000
Step = namedtuple("Step", "cmd dev addr data crc")


def check_dumps(d):
    """{dev: bytes} for the three images, each checked against SHA256SUMS and its size."""
    sums = {}
    with open(os.path.join(d, "SHA256SUMS")) as f:
        for line in f:
            m = re.fullmatch(r"([0-9a-f]{64})\s+\*?(\S+)\s*", line)
            if m:
                sums[m.group(2)] = m.group(1)
    out = {}
    for dev, name in FILES.items():
        if name not in sums:
            raise ValueError(f"{name} is not in SHA256SUMS")
        with open(os.path.join(d, name), "rb") as f:
            b = f.read()
        if len(b) != SIZES[dev]:
            raise ValueError(f"{name} is {len(b)} bytes, not {SIZES[dev]}")
        if hashlib.sha256(b).hexdigest() != sums[name]:
            raise ValueError(f"{name} does not match SHA256SUMS")
        out[dev] = b
    return out


def steps(imgs, real):
    """The settings chip, then the program chip, then the internal flash: last, and only once."""
    out = []
    for dev in (1, 0):
        for a in range(0, EXT_SIZE, CHUNK):
            data = imgs[dev][a:a + CHUNK]
            out.append(Step(RC_WRITE if real else RC_COMPARE, dev, a, data, zlib.crc32(data)))
    out.append(Step(RC_INTERNAL if real else RC_COMPARE, 2, 0, imgs[2], zlib.crc32(imgs[2])))
    return out


def net_path(s):
    """The signed path of a step for the network program (restore_parse() in the firmware)."""
    return f"/restore/{s.cmd}/{s.dev}/{s.addr:x}/{s.crc:08x}"


def net_run(unit, st, prog_path, root):
    """Start the network program through the unit's loader, then send every step; stop at the first
    failure. True if all went through (with --real, the last one restarts the unit)."""
    import json, time
    sys.path.insert(0, os.path.join(root, "tools"))
    import stopbitlib as sb
    keyfile = os.environ.get("N540_KEY", os.path.join(root, "secrets", "n540.key"))
    with open(keyfile) as f:
        key = bytes.fromhex(f.read().strip())
    r = subprocess.run([sys.executable, os.path.join(root, "tools", "n540.py"), unit, "run", prog_path])
    if r.returncode:
        print("FAILED: the unit's loader did not take the restore program")
        return False
    d = sb.Device(unit, key)
    for _ in range(60):
        try:
            info = d.get_json("/restore", timeout=2)
            break
        except Exception:
            time.sleep(1)
    else:
        print("FAILED: the restore program did not come up on the network")
        return False
    print(f"IDS 0x{info['id0']:06x} 0x{info['id1']:06x}")
    if info["id0"] != 0xC84015 or info["id1"] != 0xC84015:
        print("FAILED: not the expected flash chips")
        return False
    for i, s in enumerate(st, 1):
        try:
            res = json.loads(d.auth("POST", net_path(s), s.data, timeout=180))
        except Exception as e:
            print(f"FAILED: step {i}: {e}")
            return False
        print(f"STEP {i} dev {s.dev} at {s.addr:#x}: result {res['result']}, {res['diff']} bytes differed", flush=True)
        if res["result"] != 0:
            print(f"FAILED: step {i} result {res['result']}")
            return False
        if s.cmd == RC_INTERNAL:
            print("internal flash accepted: the unit writes it and restarts into it")
    return True


def script(st, prog_size, msp, pc):
    """The OpenOCD script. Pieces are loaded 64 KB at a time with the board halted, feeding the
    watchdog on PC10 between them (the SP706 resets the chip after ~1.6 s, halted or not); the
    program feeds it itself while it runs. Every step is checked before the next starts."""
    calls = "\n".join(f"    if {{![step {i} c{i:02d}.bin {s.cmd} {s.dev} 0x{s.addr:06x} {len(s.data)} 0x{s.crc:08x}]}} return"
                      for i, s in enumerate(st, 1))
    return f"""# made by tools/restorerun.py
proc wdi {{lvl}} {{ if {{$lvl}} {{ mww 0x58020818 0x00000400 }} else {{ mww 0x58020818 0x04000000 }} }}
set ::lvl 0
proc feed {{}} {{ set ::lvl [expr {{!$::lvl}}]; wdi $::lvl }}
proc load {{f addr n}} {{
    for {{set o 0}} {{$o < $n}} {{incr o 0x10000}} {{ feed; load_image $f $addr bin [expr {{$addr + $o}}] 0x10000 }}
}}
proc rd {{a}} {{
    if {{[llength [info commands read_memory]]}} {{ return [lindex [read_memory $a 32 1] 0] }}
    mem2array v 32 $a 1
    return $v(0)
}}
proc waitfor {{a want secs}} {{
    for {{set i 0}} {{$i < $secs * 10}} {{incr i}} {{ if {{[rd $a] == $want}} {{ return 1 }}; sleep 100 }}
    return 0
}}
proc step {{n f cmd dev addr len crc}} {{
    halt
    feed
    load $f 0x{BUF:08X} $len
    feed
    mww 0x{BOX + 8:08X} $cmd
    mww 0x{BOX + 12:08X} $dev
    mww 0x{BOX + 16:08X} $addr
    mww 0x{BOX + 20:08X} $len
    mww 0x{BOX + 24:08X} $crc
    mww 0x{BOX + 4:08X} $n
    resume
    if {{$cmd == {RC_INTERNAL}}} {{ sleep 3000; echo "STEP $n internal flash sent; the chip restarts from it"; return 1 }}
    if {{![waitfor 0x{BOX + 28:08X} $n 180]}} {{ echo "FAILED: step $n got no answer"; return 0 }}
    set r [rd 0x{BOX + 32:08X}]
    echo "STEP $n dev $dev at $addr: result $r, [rd 0x{BOX + 36:08X}] bytes differed"
    if {{$r != 0}} {{ echo "FAILED: step $n result $r"; return 0 }}
    return 1
}}
proc run {{}} {{
    if {{![waitfor 0x{BOX + 48:08X} 0x{MAGIC:08X} 10]}} {{ echo "FAILED: the restore program did not start"; return }}
    set i0 [rd 0x{BOX + 40:08X}]; set i1 [rd 0x{BOX + 44:08X}]
    echo "IDS [format 0x%06x $i0] [format 0x%06x $i1]"
    if {{$i0 != 0xC84015 || $i1 != 0xC84015}} {{ echo "FAILED: not the expected flash chips"; return }}
{calls}
    echo "DONE"
}}
init
reset halt
mmw 0x580244E0 4 0
mmw 0x58020800 0x100000 0x200000
feed
mmw 0x580244DC 0xE0000000 0
load restore_ram.bin 0x24060000 {prog_size}
feed
mww 0x{BOX:08X} 0x{MAGIC:08X}
mww 0x{BOX + 4:08X} 0
mww 0x{BOX + 28:08X} 0
mww 0x{BOX + 48:08X} 0
reg msp 0x{msp:08x}
reg pc 0x{pc:08x}
reg xPSR 0x01000000
resume
run
shutdown
"""


def main(argv):
    real = "--real" in argv
    rest = [a for a in argv if a != "--real"]
    opts, pos = {}, []
    while rest:
        a = rest.pop(0)
        if a in ("--host", "--build", "--net"):
            opts[a] = rest.pop(0)
        elif a.startswith("--"):
            sys.exit(f"unknown option {a}")
        else:
            pos.append(a)
    if len(pos) != 1:
        sys.exit(__doc__)
    host = opts.get("--host", os.environ.get("N540_SWD_HOST", "swd-host"))
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    build = os.path.join(root, opts.get("--build", "build-n580"))
    prog = os.path.join(build, "restore_ram.bin")
    try:
        imgs = check_dumps(pos[0])
    except (OSError, ValueError) as e:
        sys.exit(f"restorerun: {e}")
    if "--net" in opts:
        print("REAL RUN over the network: settings chip, program chip, then the internal flash" if real
              else "dry run over the network: compares only, writes nothing", flush=True)
        ok = net_run(opts["--net"], steps(imgs, real), os.path.join(build, "restore_net.bin"), root)
        print("DONE" if ok else "stopped")
        return 0 if ok else 1
    with open(prog, "rb") as f:
        p = f.read()
    msp, pc = struct.unpack("<II", p[:8])
    st = steps(imgs, real)
    print("REAL RUN: writes the settings chip, the program chip, then the internal flash" if real
          else "dry run: compares only, writes nothing", flush=True)
    with tempfile.TemporaryDirectory() as t:
        for i, s in enumerate(st, 1):
            with open(os.path.join(t, f"c{i:02d}.bin"), "wb") as f:
                f.write(s.data)
        with open(os.path.join(t, "restore_ram.bin"), "wb") as f:
            f.write(p)
        with open(os.path.join(t, "restore.tcl"), "w") as f:
            f.write(script(st, len(p), msp, pc))
        subprocess.run(["ssh", host, "rm -rf n540_dumps/restore && mkdir -p n540_dumps/restore"], check=True)
        subprocess.run(["scp", "-q"] + [os.path.join(t, n) for n in sorted(os.listdir(t))]
                       + [f"{host}:n540_dumps/restore/"], check=True)
    cmd = ("cd ~/n540_dumps/restore && sudo timeout 900 openocd -f interface/stlink.cfg -f target/stm32h7x.cfg "
           "-c 'adapter speed 1800' -c 'gdb_port disabled' -c 'tcl_port disabled' -c 'telnet_port disabled' "
           "-f restore.tcl; cd && rm -rf n540_dumps/restore")
    out = subprocess.run(["ssh", host, cmd], capture_output=True, text=True)
    lines = [l for l in (out.stdout + out.stderr).splitlines()
             if re.match(r"(IDS|STEP|FAILED|DONE|Error)", l)]
    print("\n".join(lines))
    ok = any(l.startswith("DONE") for l in lines) and not any(l.startswith("FAILED") for l in lines)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
