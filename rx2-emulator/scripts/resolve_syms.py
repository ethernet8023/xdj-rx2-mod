#!/usr/bin/env python3
"""resolve_syms.py — map raw ARM addresses (from segtrace) to rbp functions.

rbp is ET_EXEC with a full .symtab, so runtime addr == link addr. For each address
we find the STT_FUNC symbol whose [value, value+size) contains it and print
name+offset. C++ names are demangled if a c++filt is on PATH.

Usage: resolve_syms.py <rbp-elf> <addr> [<addr> ...]
       echo "0x... 0x..." | resolve_syms.py <rbp-elf>
"""
import sys, struct, subprocess, shutil

def read_symtab(path):
    d = open(path, 'rb').read()
    assert d[:4] == b'\x7fELF'
    is64 = d[4] == 2
    le = d[5] == 1
    end = '<' if le else '>'
    if is64:
        e_shoff = struct.unpack_from(end+'Q', d, 0x28)[0]
        e_shentsize = struct.unpack_from(end+'H', d, 0x3a)[0]
        e_shnum = struct.unpack_from(end+'H', d, 0x3c)[0]
        e_shstrndx = struct.unpack_from(end+'H', d, 0x3e)[0]
    else:
        e_shoff = struct.unpack_from(end+'I', d, 0x20)[0]
        e_shentsize = struct.unpack_from(end+'H', d, 0x2e)[0]
        e_shnum = struct.unpack_from(end+'H', d, 0x30)[0]
        e_shstrndx = struct.unpack_from(end+'H', d, 0x32)[0]

    def shdr(i):
        off = e_shoff + i*e_shentsize
        if is64:
            name, typ = struct.unpack_from(end+'II', d, off)
            offset = struct.unpack_from(end+'Q', d, off+0x18)[0]
            size = struct.unpack_from(end+'Q', d, off+0x20)[0]
            link = struct.unpack_from(end+'I', d, off+0x28)[0]
            entsize = struct.unpack_from(end+'Q', d, off+0x38)[0]
        else:
            name, typ = struct.unpack_from(end+'II', d, off)
            offset = struct.unpack_from(end+'I', d, off+0x10)[0]
            size = struct.unpack_from(end+'I', d, off+0x14)[0]
            link = struct.unpack_from(end+'I', d, off+0x18)[0]
            entsize = struct.unpack_from(end+'I', d, off+0x24)[0]
        return name, typ, offset, size, link, entsize

    # section header string table
    _, _, shstr_off, shstr_size, _, _ = shdr(e_shstrndx)
    shstr = d[shstr_off:shstr_off+shstr_size]
    def sname(n):
        e = shstr.find(b'\0', n); return shstr[n:e].decode('latin1')

    symtab = strtab = None
    for i in range(e_shnum):
        nm, typ, off, size, link, ent = shdr(i)
        if sname(nm) == '.symtab':
            symtab = (off, size, link, ent)
        if sname(nm) == '.strtab':
            strtab = (off, size)
    if not symtab:
        return []
    off, size, link, ent = symtab
    # strtab is symtab's link section
    lnm, ltyp, loff, lsize, _, _ = shdr(link)
    strdata = d[loff:loff+lsize]
    def symname(n):
        e = strdata.find(b'\0', n); return strdata[n:e].decode('latin1')

    funcs = []
    count = size // ent
    for i in range(count):
        so = off + i*ent
        if is64:
            st_name = struct.unpack_from(end+'I', d, so)[0]
            st_info = d[so+4]
            st_value = struct.unpack_from(end+'Q', d, so+8)[0]
            st_size = struct.unpack_from(end+'Q', d, so+16)[0]
        else:
            st_name = struct.unpack_from(end+'I', d, so)[0]
            st_value = struct.unpack_from(end+'I', d, so+4)[0]
            st_size = struct.unpack_from(end+'I', d, so+8)[0]
            st_info = d[so+12]
        sttype = st_info & 0xf
        if sttype == 2 and st_value != 0:  # STT_FUNC
            funcs.append((st_value & ~1, st_size, symname(st_name)))  # clear Thumb bit
    funcs.sort()
    return funcs

def demangle(name):
    for tool in ('arm-linux-gnueabi-c++filt', 'c++filt', 'llvm-cxxfilt'):
        if shutil.which(tool):
            try:
                return subprocess.run([tool, name], capture_output=True, text=True).stdout.strip() or name
            except Exception:
                return name
    return name

def resolve(funcs, addr):
    import bisect
    vals = [f[0] for f in funcs]
    i = bisect.bisect_right(vals, addr) - 1
    if i < 0:
        return None
    v, sz, nm = funcs[i]
    if sz and addr >= v + sz:
        return f"(gap after {demangle(nm)} +0x{addr-v:x})"
    return f"{demangle(nm)} +0x{addr-v:x}"

def main():
    if len(sys.argv) < 2:
        print(__doc__); return
    elf = sys.argv[1]
    addrs = sys.argv[2:]
    if not addrs:
        addrs = sys.stdin.read().split()
    parsed = []
    for a in addrs:
        a = a.strip().rstrip(',')
        if a.lower().startswith('0x'):
            try: parsed.append(int(a, 16))
            except ValueError: pass
    funcs = read_symtab(elf)
    print(f"[{len(funcs)} FUNC symbols in {elf}]")
    for a in parsed:
        print(f"0x{a:08x}  {resolve(funcs, a)}")

if __name__ == '__main__':
    main()
