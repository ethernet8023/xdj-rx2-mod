import sys
p=sys.argv[1]; b=bytearray(open(p,'rb').read())
sig=bytes.fromhex('04000000'+'10000000'+'01000000')+b'GNU\x00'
i=b.find(sig)
if i<0: sys.exit("ABI-tag note not found")
d=i+len(sig); old=bytes(b[d:d+16])
b[d:d+16]=(0).to_bytes(4,'little')+(2).to_bytes(4,'little')+(6).to_bytes(4,'little')+(16).to_bytes(4,'little')
open(p,'wb').write(b)
print("patched ABI note: %s -> Linux 2.6.16" % old.hex())
