#!/usr/bin/env python3
"""15-patch-rbp.sh — neutralise no-hardware subsystems in the SYSROOT copy of rbp.

The emulator has no WiFi / sub-MCU / etc. Some of rbp's background timers and threads
touch UI singletons that aren't built yet under emulation and crash on a NULL deref.
We stub those functions to "return immediately" (ARM: BX LR / Thumb: BX LR) in the
sysroot copy only; the decrypted original firmware is never touched.

This is reversible (rbp.orig backup) and data-driven: add mangled names to STUB.
Run (host or container): python3 scripts/15-patch-rbp.sh [path-to-rbp]
"""
import sys, struct, shutil, os

# Mangled symbol names to stub out (make them a bare return).
STUB = [
    "_ZN7network18WirelessLanMonitor13timerCallbackEv",   # WiFi monitor timer -> NULL UI deref
]

ARM_RET   = bytes([0x1e, 0xff, 0x2f, 0xe1])  # bx lr   (0xe12fff1e LE)
THUMB_RET = bytes([0x70, 0x47])              # bx lr   (0x4770)

def load_segments(d):
    le = '<'
    e_phoff   = struct.unpack_from(le+'I', d, 0x1c)[0]
    e_phentsz = struct.unpack_from(le+'H', d, 0x2a)[0]
    e_phnum   = struct.unpack_from(le+'H', d, 0x2c)[0]
    segs = []
    for i in range(e_phnum):
        o = e_phoff + i*e_phentsz
        p_type   = struct.unpack_from(le+'I', d, o)[0]
        p_offset = struct.unpack_from(le+'I', d, o+4)[0]
        p_vaddr  = struct.unpack_from(le+'I', d, o+8)[0]
        p_filesz = struct.unpack_from(le+'I', d, o+16)[0]
        if p_type == 1:  # PT_LOAD
            segs.append((p_vaddr, p_offset, p_filesz))
    return segs

def vaddr_to_off(segs, v):
    for p_vaddr, p_offset, p_filesz in segs:
        if p_vaddr <= v < p_vaddr + p_filesz:
            return p_offset + (v - p_vaddr)
    return None

def symbols(d):
    le='<'
    e_shoff=struct.unpack_from(le+'I',d,0x20)[0]; e_shentsize=struct.unpack_from(le+'H',d,0x2e)[0]
    e_shnum=struct.unpack_from(le+'H',d,0x30)[0]; e_shstrndx=struct.unpack_from(le+'H',d,0x32)[0]
    def shdr(i):
        o=e_shoff+i*e_shentsize
        name,typ=struct.unpack_from(le+'II',d,o); off=struct.unpack_from(le+'I',d,o+0x10)[0]
        size=struct.unpack_from(le+'I',d,o+0x14)[0]; link=struct.unpack_from(le+'I',d,o+0x18)[0]
        ent=struct.unpack_from(le+'I',d,o+0x24)[0]; return name,typ,off,size,link,ent
    _,_,sso,ssz,_,_=shdr(e_shstrndx); shstr=d[sso:sso+ssz]
    sname=lambda n: shstr[n:shstr.find(b'\0',n)].decode('latin1')
    symtab=None
    for i in range(e_shnum):
        nm,typ,off,size,link,ent=shdr(i)
        if sname(nm)=='.symtab': symtab=(off,size,link,ent)
    if not symtab: return {}
    off,size,link,ent=symtab
    _,_,loff,lsize,_,_=shdr(link); strd=d[loff:loff+lsize]
    symn=lambda n: strd[n:strd.find(b'\0',n)].decode('latin1')
    out={}
    for i in range(size//ent):
        so=off+i*ent
        st_name=struct.unpack_from(le+'I',d,so)[0]; st_value=struct.unpack_from(le+'I',d,so+4)[0]
        st_info=d[so+12]
        if (st_info&0xf)==2 and st_value:
            out[symn(st_name)] = st_value
    return out

def main():
    rbp = sys.argv[1] if len(sys.argv)>1 else os.path.join(
        os.path.dirname(__file__), '..', 'build', 'sysroot', 'root', 'pdj', 'rbp')
    orig = rbp + '.orig'
    if not os.path.exists(orig):
        shutil.copy2(rbp, orig)
        print(f"[patch] backed up pristine rbp -> {orig}")
    # always start from pristine so the stub list is authoritative
    shutil.copy2(orig, rbp)
    d = bytearray(open(rbp,'rb').read())
    segs = load_segments(d)
    syms = symbols(d)
    for name in STUB:
        v = syms.get(name)
        if v is None:
            print(f"[patch] MISSING symbol: {name}"); continue
        thumb = v & 1
        va = v & ~1
        foff = vaddr_to_off(segs, va)
        if foff is None:
            print(f"[patch] no file offset for {name} @ 0x{va:x}"); continue
        ret = THUMB_RET if thumb else ARM_RET
        d[foff:foff+len(ret)] = ret
        print(f"[patch] stubbed {name} @ 0x{va:08x} (file 0x{foff:x}) {'thumb' if thumb else 'arm'} -> bx lr")
    open(rbp,'wb').write(d)
    print(f"[patch] wrote {rbp} ({len(STUB)} stub(s))")

if __name__ == '__main__':
    main()
