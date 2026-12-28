#!/usr/bin/env python3
# LinOS Update parçaları:  parcala.py LinOS-NT-X.iso HEDEF   -> HEDEF.liste + HEDEF.parca  (biçim: base/setup/libernt/updparts.c)
import sys,struct,hashlib,zlib,os
from concurrent.futures import ProcessPoolExecutor
BS=65536
def files(f):
    root=None
    for s in range(16,40):
        f.seek(s*2048); d=f.read(2048)
        if d[0]==255: break
        if d[0]==1 and not root: root=(d[156:190],0)
        if d[0]==2 and d[88:91] in(b'%/@',b'%/C',b'%/E'): root=(d[156:190],1)
    rec,jol=root; st=[('',)+struct.unpack('<I4xI',rec[2:14])]; out=[]
    while st:
        pre,ex,sz=st.pop(); f.seek(ex*2048); d=f.read(sz); i=0
        while i<sz:
            L=d[i]
            if not L: i=(i//2048+1)*2048; continue
            r=d[i:i+L]; i+=L; n=r[33:33+r[32]]
            if n in(b'\0',b'\1'): continue
            n=n.decode('utf-16-be' if jol else 'latin1').split(';')[0]; e,z=struct.unpack('<I4xI',r[2:14])
            if r[25]&2: st.append((pre+n+'\\',e,z))
            elif z: out.append((e*2048,z,pre+n))
    return out
def work(a):
    p,segs=a; out=[]
    with open(p,'rb') as f:
        for o,z in segs:
            f.seek(o); L=[]
            while z:
                b=f.read(min(BS,z)); z-=len(b); h=hashlib.sha256(b).digest()[:16]
                if not b.strip(b'\0'): c=b''
                else:
                    c=zlib.compress(b,9)
                    if len(c)>=len(b): c=b
                L.append((h,c))
            out.append(L)
    return out
def main(iso,hedef):
    size=os.path.getsize(iso)
    with open(iso,'rb') as f: fl=files(f)
    best={}   # aynı veriyi paylaşan adlardan kurulu sistemde bulunanı seç
    for o,z,n in fl:
        k=n.lower().startswith(('windows\\','program files'))
        if o not in best or (k and not best[o][2]): best[o]=(z,n,k)
    segs=[]; pos=0
    for o in sorted(best):
        z,n,k=best[o]; assert o>=pos,(n,o,pos)
        if o>pos: segs.append((pos,o-pos,''))
        segs.append((o,z,n)); pos=o+z
    if pos<size: segs.append((pos,size-pos,''))
    jobs=[]; cur=[]; t=0
    for o,z,n in segs:
        cur.append((o,z)); t+=z
        if t>8<<20: jobs.append((iso,cur)); cur=[]; t=0
    if cur: jobs.append((iso,cur))
    # başka yerde aynı içeriğe sahip kurulu dosya varsa onun adını kullan
    H=[]; packed=0
    with open(hedef+'.parca.yeni','wb') as w, ProcessPoolExecutor(3) as ex:
        for part in ex.map(work,jobs):
            for L in part:
                H.append(L and [(h,len(c)) for h,c in L])
                for _,c in L: w.write(c); packed+=len(c)
    inst={}
    for (o,z,n),L in zip(segs,H):
        if n.lower().startswith(('windows\\','program files')): inst.setdefault((z,tuple(h for h,_ in L)),n)
    out=[]; blocks=[]
    for (o,z,n),L in zip(segs,H):
        if not n.lower().startswith(('windows\\','program files')): n=inst.get((z,tuple(h for h,_ in L)),n)
        e=n.encode('utf-16-le'); out.append(struct.pack('<QH',z,len(e)//2)+e); blocks+=[h+struct.pack('<I',c) for h,c in L]
    with open(hedef+'.liste.yeni','wb') as w:
        w.write(struct.pack('<8sIIQII',b'LNTPARCA',1,BS,size,len(segs),len(blocks))+b''.join(out)+b''.join(blocks))
    for e in('.liste','.parca'): os.replace(hedef+e+'.yeni',hedef+e)
    print(f'{len(segs)} bölüm, {len(blocks)} blok, liste {os.path.getsize(hedef+".liste")>>10} KB, parça {packed>>20} MB')
if __name__=='__main__': main(*sys.argv[1:3])
