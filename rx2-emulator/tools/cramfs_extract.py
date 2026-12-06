import sys,os,struct,zlib
img=open(sys.argv[1],'rb').read()
OUT=sys.argv[2]
BL=4096
magic,=struct.unpack_from('<I',img,0)
assert magic==0x28cd3d45,hex(magic)
def inode(off):
    w0,w1,w2=struct.unpack_from('<III',img,off)
    mode=w0&0xffff; uid=(w0>>16)&0xffff
    size=w1&0xffffff; gid=(w1>>24)&0xff
    namelen=(w2&0x3f)*4; doff=((w2>>6)&0x3ffffff)*4
    name=img[off+12:off+12+namelen].split(b'\x00',1)[0].decode('latin1')
    return mode,size,doff,name,off+12+namelen
def readfile(doff,size):
    if size==0: return b''
    nb=(size+BL-1)//BL
    ptrs=struct.unpack_from('<%dI'%nb,img,doff)
    out=b''; start=doff+nb*4
    for p in ptrs:
        out+=zlib.decompress(img[start:p]); start=p
    return out[:size]
import stat as S
cnt={'d':0,'f':0,'l':0,'o':0}
def walk(doff,size,path):
    end=doff+size; p=doff
    while p<end:
        mode,sz,d,name,nxt=inode(p)
        full=os.path.join(path,name)
        if S.S_ISDIR(mode):
            cnt['d']+=1; os.makedirs(full,exist_ok=True); walk(d,sz,full)
        elif S.S_ISREG(mode):
            cnt['f']+=1
            data=readfile(d,sz)
            open(full,'wb').write(data)
            try: os.chmod(full,mode&0o777)
            except: pass
        elif S.S_ISLNK(mode):
            cnt['l']+=1
            tgt=readfile(d,sz).decode('latin1')
            try:
                if os.path.lexists(full): os.remove(full)
                os.symlink(tgt,full)
            except Exception as e: open(full+'.symlink','w').write(tgt)
        else:
            cnt['o']+=1  # device nodes / fifos: skip content
        p=nxt
# root inode is at offset 64
mode,size,doff,name,_=inode(64)
os.makedirs(OUT,exist_ok=True)
walk(doff,size,OUT)
print("extracted: dirs=%d files=%d symlinks=%d special=%d"%(cnt['d'],cnt['f'],cnt['l'],cnt['o']))
