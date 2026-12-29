#!/usr/bin/env python3
"""dis.py START STOP  — objdump rbp.orig with PC-relative literals resolved (strings, floats)."""
import re, struct, subprocess, sys

RBP = "/work/build/sysroot/root/pdj/rbp.orig"
data = open(RBP, "rb").read()
# ELF32 program headers -> vaddr -> file offset
phoff, = struct.unpack_from("<I", data, 0x1c)
phentsize, phnum = struct.unpack_from("<HH", data, 0x2a)
segs = []
for i in range(phnum):
    p_type, p_off, p_vaddr, _, p_filesz, _, _, _ = struct.unpack_from("<8I", data, phoff + i * phentsize)
    if p_type == 1:
        segs.append((p_vaddr, p_off, p_filesz))

def rd(addr, n):
    for va, off, sz in segs:
        if va <= addr and addr + n <= va + sz:
            return data[off + addr - va: off + addr - va + n]
    return None

def cstr(addr):
    b = rd(addr, 120)
    if not b:
        return None
    s = b.split(b"\0", 1)[0]
    if len(s) >= 3 and all(32 <= c < 127 or c in (9, 10) for c in s):
        return s.decode().replace("\n", "\\n")
    return None

a, b = sys.argv[1], sys.argv[2]
out = subprocess.run(["arm-linux-gnueabi-objdump", "-d", "-C", "--no-show-raw-insn",
                      f"--start-address={a}", f"--stop-address={b}", RBP],
                     capture_output=True, text=True).stdout.splitlines()[6:]
for line in out:
    m = re.search(r"(ldr|vldr)\s+(\S+), \[pc, #-?\d+\]\s+@ ([0-9a-f]+)", line)
    note = ""
    if m:
        lit = int(m.group(3), 16)
        if m.group(1) == "ldr":
            w = rd(lit, 4)
            if w:
                v, = struct.unpack("<I", w)
                s = cstr(v)
                note = f'  ; ={v:#x}' + (f' "{s}"' if s else "")
        else:
            reg = m.group(2)
            if reg.startswith("d"):
                w = rd(lit, 8)
                if w: note = f"  ; ={struct.unpack('<d', w)[0]!r}"
            else:
                w = rd(lit, 4)
                if w: note = f"  ; ={struct.unpack('<f', w)[0]!r}"
    print(line + note)
