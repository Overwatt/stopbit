#!/usr/bin/env python3
"""Check that the code copied to RAM (.ramfunc: the flash writer, and the interrupt handlers
that run while flash is written) neither calls nor loads anything in flash. Any such access
would wait for the erase, and the module's bytes would be lost meanwhile.

usage: tools/check_ramfunc.py OBJDUMP ELF"""
import re, subprocess, sys

FLASH = range(0x08000000, 0x08080000)
BRANCH = re.compile(r"\s(b[a-z.]*|cbn?z)\s+(?:r\d+,\s*)?([0-9a-f]+)\s+<([^>+]*)")
HANDLERS = ("SysTick_Handler", "USART2_IRQHandler", "USART3_IRQHandler", "USART6_IRQHandler")
WORD = re.compile(r"\.word\s+0x([0-9a-f]+)")


def problems(listing, lo, hi):
    """The lines of an objdump listing of [lo, hi) that branch out of it or load a flash address."""
    bad = []
    for line in listing.splitlines():
        if not re.match(r"\s*[0-9a-f]+:\s", line):
            continue
        b = BRANCH.search(line)
        if b:
            # The linker's long-branch veneers sit inside the range: a branch to one leaves it.
            if not lo <= int(b.group(2), 16) < hi or b.group(3).endswith("_veneer"):
                bad.append(line.strip())
            continue
        w = WORD.search(line)
        if w and int(w.group(1), 16) in FLASH:
            bad.append(line.strip())
    return bad


def handler_problems(syms, lo, hi):
    """The interrupt handlers (priority 0 and 1) that are missing or not in [lo, hi)."""
    return [f"{n}: {'missing' if n not in syms else f'{syms[n]:#x} is outside RAM code'}"
            for n in HANDLERS if n not in syms or not lo <= syms[n] < hi]


def check(listing, syms, lo, hi):
    bad = problems(listing, lo, hi) + handler_problems(syms, lo, hi)
    if ".word" not in listing:      # SysTick_Handler has a literal pool: no .word means the format changed
        bad.append("no .word line in the listing: objdump's output isn't what this check reads")
    return bad


def symbols(objdump, elf):
    out = subprocess.run([objdump, "-t", elf], capture_output=True, text=True, check=True).stdout
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 2 and re.fullmatch(r"[0-9a-f]{8}", p[0]):
            syms[p[-1]] = int(p[0], 16)
    return syms


def main(argv):
    if len(argv) != 3:
        sys.exit(__doc__)
    objdump, elf = argv[1], argv[2]
    s = symbols(objdump, elf)
    lo, hi = s["__ramfunc_start"], s["__ramfunc_end"]
    if hi <= lo:
        sys.exit("check_ramfunc: no code in RAM")
    listing = subprocess.run([objdump, "-d", "-j", ".data", f"--start-address={lo:#x}",
                              f"--stop-address={hi:#x}", elf], capture_output=True, text=True, check=True).stdout
    bad = check(listing, s, lo, hi)
    if bad:
        print("check_ramfunc: RAM code that reaches into flash:", *bad, sep="\n  ")
        sys.exit(1)
    print(f"check_ramfunc: {hi - lo} bytes of code in RAM, none reaching into flash")


if __name__ == "__main__":
    main(sys.argv)
