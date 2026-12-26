#!/usr/bin/env python3
"""Skate 3 .abin decoder, Muse Fringe Dec 26 2026.
Own implementation from published format facts: EA ANT big-endian bank,
block chain at 0x30 (size/type/codec/FastString36 name), type2 clip,
type3 pose, type4 hierarchy; VBR codec DCT bitstreams and RAW codec
per docs/formats/VBR_NOTES.md in chasmlol/skate-3-trick-toolkit
(format facts only, no code copied). Output per clip: JSON index +
binary float32 SQT frames [scale3 quat4(xyzw) trans3] per bone index.
"""
import struct, math, json, sys, os
U32=lambda d,o:struct.unpack_from('>I',d,o)[0]
I32=lambda d,o:struct.unpack_from('>i',d,o)[0]
U16=lambda d,o:struct.unpack_from('>H',d,o)[0]
F32=lambda d,o:struct.unpack_from('>f',d,o)[0]
CHARSET="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_"
def name36(d,off):
    out=[]
    for i in range(6):
        v=U32(d,off+i*4); seed=79235168
        while v>0 and seed>0:
            idx=v//seed
            if idx==0 or idx>37: break
            out.append(CHARSET[idx-1]); v%=seed; seed//=38
    return ''.join(out)
IDCT=[[math.cos((k+0.5)*n*math.pi/8)*0.25*(0.5 if n==0 else 1) for n in range(8)] for k in range(8)]
def quant_tables():
    f32=lambda x:struct.unpack('f',struct.pack('f',x))[0]
    base=[math.log(i+2)/32768 for i in range(8)]; v=1.0; tabs=[]
    for _ in range(256):
        tabs.append([f32(b*v) for b in base]); v=f32(v+f32(0.2))
    return tabs
QT=quant_tables()
def aligned(blk): return (blk+0x37)&~0xF
def read_parts(d,base,table_off,cap):
    first=U32(d,base+table_off)&0xFFFFFF
    if first>table_off: cap=min(cap,(first-table_off)//4)
    parts=[]
    for i in range(cap):
        e=U32(d,base+table_off+i*4); off=e&0xFFFFFF
        if off==0: break
        p=base+off
        if p+16>len(d): break
        mh=U32(d,p)
        if mh&0xFFFFF000==0: break
        parts.append(dict(abs=p,mhdr=mh,csize=U32(d,p+4),hdr_rel=U32(d,p+8),data_rel=U32(d,p+12),idx=i))
    return parts
def parse_bank(d):
    hier=None; clips=[]; poses=[]; ptr=0x30
    while ptr+0x30<=len(d):
        size=U32(d,ptr)
        if size==0 or size>len(d)-ptr: break
        typ,codec=U32(d,ptr+4),U32(d,ptr+8); name=name36(d,ptr+0x10)
        ad=aligned(ptr)
        if typ==4:
            nb=U16(d,ad); nparts=U32(d,ad+4)
            parents=[I32(d,ad+8+i*4) for i in range(nb)]
            rec=ad+32+8*nb; sp=[]
            for i in range(nparts):
                r=rec+i*36; sp.append(dict(total=U32(d,r),sqt=I32(d,r+4),bone_id=U16(d,r+10)))
            hier=dict(num_bones=nb,has_traj=U16(d,ad+2)!=0,num_parts=nparts,parents=parents,parts=sp)
        elif typ==2:
            fps,ff=F32(d,ad+0x20),F32(d,ad+0x24)
            if 1<=fps<=240 and 1<=ff<=10000:
                parts=read_parts(d,ad,0x38,64)
                if parts: clips.append(dict(name=name,codec=codec,fps=fps,frames=max(1,round(ff)),parts=parts,offset=ptr,size=size))
        elif typ==3:
            total=U32(d,ad); cap=total if 1<=total<=64 else 64
            parts=read_parts(d,ad,4,cap)
            if parts: poses.append(dict(name=name,codec=codec,frames=1,parts=parts,offset=ptr,size=size))
        ptr+=size
    return hier,clips,poses
def vbr_info(d,part):
    hdr=part['abs']+part['hdr_rel']; dat=part['abs']+part['data_rel']
    cmap,nframes=U16(d,hdr),U16(d,hdr+2)
    dmin,dmax=F32(d,hdr+4),F32(d,hdr+8); nch,pal=d[hdr+12],d[hdr+13]
    pal_off=hdr+16; fbs_off=pal_off+4*pal; nblk=(nframes+7)//8
    fbs=[U16(d,fbs_off+i*2) for i in range(nblk)]
    ci=(fbs_off+2*nblk+0xF)&~0xF
    chans=[]
    for i in range(nch):
        o=ci+i*16
        chans.append(dict(ent=U16(d,o),const=U16(d,o+2),min=F32(d,o+4),max=F32(d,o+8),size=d[o+12]))
    starts=[];ends=[];last=0
    for i,c in enumerate(chans):
        if i>=4: starts.append(last);ends.append(last);continue
        s=0 if i==0 else last; last=s+c['ent']*c['size']; starts.append(s);ends.append(last)
    p=dat; consts=[]
    for c in chans:
        for _ in range(c['size']*c['const']):
            idx=d[p];p+=1; consts.append(F32(d,pal_off+idx*4)*(c['max']-c['min'])+c['min'])
    flags=[];cur=0
    for _ in range(cmap):
        n=d[p];p+=1
        if n: flags.extend([cur]*n)
        cur^=1
    if cmap==0 and nch: flags.extend([0]*nch)
    nbits=p-dat
    return dict(nframes=nframes,dmin=dmin,dmax=dmax,nch=nch,chans=chans,fbs=fbs,starts=starts,ends=ends,
                foff=last,consts=consts,flags=flags,nbits=nbits,memhdr=nbits+((last*4)&0x7FFFFFFC),dat=dat)
def vbr_block(d,p_comp,ctrl_off,count):
    sel=d[p_comp+1]|d[p_comp+2]<<8|d[p_comp+3]<<16|d[p_comp+4]<<24
    sel_cnt=32; sel_ref=p_comp+5
    mag_ptr=p_comp+1+((d[p_comp]+7)>>3); mag=0; mag_cnt=0
    out=[0.0]*(count*8)
    for bone in range(count):
        ctrl=U32(d,ctrl_off+bone*4)
        for k in range(8):
            nb=(ctrl>>(k*4))&0xF
            if nb==0: continue
            s=sel&1; sel>>=1; sel_cnt-=1
            if s:
                while mag_cnt<=56:
                    mag|=d[mag_ptr]<<mag_cnt; mag_ptr+=1; mag_cnt+=8
                sign=mag&1; mag>>=1; mag_cnt-=1
                m=mag&((1<<nb)-1); mag>>=nb; mag_cnt-=nb
                out[bone*8+k]=float(m) if sign else -float(m)
        if sel_cnt<=8:
            chunk=d[sel_ref]|d[sel_ref+1]<<8|d[sel_ref+2]<<16; sel_ref+=3
            sel=(sel|(chunk<<sel_cnt))&0xFFFFFFFF; sel_cnt+=24
    return out
def vbr_frame(d,part,info,frame,cache):
    blk=frame>>3; fib=frame&7
    norm=[0.0]*max(1,(info['foff']+3)&~3)
    if info['foff']>0 and info['fbs']:
        if blk not in cache:
            stream=info['dat']+info['memhdr']+sum(info['fbs'][:blk])
            cache[blk]=(stream,vbr_block(d,stream+info['nch'],info['dat']+info['nbits'],info['foff']))
        stream,scratch=cache[blk]
        scale=max(abs(info['dmin']),abs(info['dmax']))
        row=IDCT[fib]
        for ch,c in enumerate(info['chans']):
            s,e=info['starts'][ch],info['ends'][ch]
            if s==e: continue
            init=QT[d[stream+ch]]
            coef=[(init[i]*scale*scale+scale/32768)*row[i] for i in range(8)]
            rng=c['max']-c['min']
            for eidx in range(s,e):
                acc=sum(scratch[eidx*8+k]*coef[k] for k in range(8))
                norm[eidx]=(acc+0.5)*rng+c['min']
    nbones=max([c['ent']+c['const'] for c in info['chans']]+[0])
    out=[[1,1,1,0,0,0,1,0,0,0] for _ in range(nbones)]
    ac=cc=fc=0
    for ch,c in enumerate(info['chans']):
        total=c['ent']+c['const']; size=c['size']
        for j in range(total):
            is_c=info['flags'][fc] if fc<len(info['flags']) else (1 if j>=c['ent'] else 0); fc+=1
            if is_c: vals=info['consts'][cc:cc+size]; cc+=size
            else: vals=norm[ac:ac+size]; ac+=size
            vals=list(vals)+[0.0]*(size-len(vals))
            if j<nbones:
                if ch==0: out[j][0:3]=vals[:3]
                elif ch==1: out[j][3:7]=vals[:4]
                elif ch==2: out[j][7:10]=vals[:3]
    return out
def raw_frame(d,part,frame):
    base=part['abs']+part['hdr_rel']
    masks=[U32(d,base+i*4) for i in range(6)]
    fsize=U16(d,base+24); ct,cq=d[base+27]!=0,d[base+28]!=0
    ch_count=((part['mhdr']>>6)&0x3F)+1
    p=part['abs']+part['data_rel']+frame*fsize; out=[]
    has=lambda ch,kind: bool(masks[kind+(ch>>5)]&(1<<(ch&31)))
    for ch in range(ch_count):
        sqt=[1,1,1,0,0,0,1,0,0,0]
        if has(ch,0): sqt[0:3]=[F32(d,p),F32(d,p+4),F32(d,p+8)]; p+=12
        if has(ch,2):
            if cq:
                q=U32(d,p); p+=4
                aa=((q>>21)&0x7FF)/2047*2*math.pi-math.pi; sca=((q>>11)&0x3FF)/1023
                ab=(q&0x7FF)/2047*2*math.pi-math.pi
                v=[math.sin(ab)*sca,math.cos(ab)*sca,math.sin(aa),math.cos(aa)]
                n=math.sqrt(sum(x*x for x in v)) or 1; sqt[3:7]=[x/n for x in v]
            else: sqt[3:7]=[F32(d,p+i*4) for i in range(4)]; p+=16
        if has(ch,4):
            if ct:
                tx,ty,tz=struct.unpack_from('>hhh',d,p); rr=U16(d,p+6); p+=8
                inv=rr/32768; sqt[7:10]=[tx*inv,ty*inv,tz*inv]
            else: sqt[7:10]=[F32(d,p),F32(d,p+4),F32(d,p+8)]; p+=12
        out.append(sqt)
    return out
def decode_bank(path,outdir):
    d=open(path,'rb').read(); hier,clips,poses=parse_bank(d)
    os.makedirs(outdir,exist_ok=True)
    index=dict(source=os.path.basename(path),bytes=len(d),hierarchy=hier,clips=[],poses=[])
    stats=dict(clips=0,poses=0,frames=0,bone_frames=0,nonfinite=0,quat_bad=0,errors=[])
    for kind,items in [('clips',clips),('poses',poses)]:
        for item in items:
            frames=item['frames']; is_vbr=(item['codec']&0xFFFFFF)==0x00524256
            decoders={}
            for part in item['parts']:
                if part['csize']>0 and is_vbr:
                    try: decoders[part['abs']]=(vbr_info(d,part),{})
                    except Exception as e: stats['errors'].append(f"{item['name']} part info {e}")
            blob=bytearray(); maxbone=-1; rows=[]
            for f in range(frames):
                placed={}
                for part in item['parts']:
                    if part['csize']==0: continue
                    try:
                        if is_vbr:
                            info,cache=decoders[part['abs']]; sqts=vbr_frame(d,part,info,f,cache)
                        else: sqts=raw_frame(d,part,f)
                    except Exception as e:
                        stats['errors'].append(f"{item['name']} f{f} {e}"); sqts=[]
                    base=hier['parts'][part['idx']]['sqt'] if hier and part['idx']<len(hier['parts']) else 0
                    for j,s in enumerate(sqts): placed[base+j]=s
                rows.append(placed); maxbone=max([maxbone]+list(placed))
            nb=maxbone+1
            for placed in rows:
                for b in range(nb):
                    s=placed.get(b,[1,1,1,0,0,0,1,0,0,0])
                    stats['nonfinite']+=sum(0 if math.isfinite(x) else 1 for x in s)
                    qn=math.sqrt(sum(x*x for x in s[3:7]))
                    if abs(qn-1)>0.05: stats['quat_bad']+=1
                    blob+=struct.pack('<10f',*s)
            fn=f"{kind[:-1]}_{len(index[kind]):04d}_{item['name'] or 'UNNAMED'}.sqtbin"
            open(os.path.join(outdir,fn),'wb').write(blob)
            index[kind].append(dict(name=item['name'],codec='VBR' if is_vbr else 'RAW',fps=item.get('fps'),
                frames=frames,bones=nb,parts=len(item['parts']),file=fn,bytes=len(blob)))
            stats[kind]+=1; stats['frames']+=frames; stats['bone_frames']+=frames*nb
    json.dump(index,open(os.path.join(outdir,'index.json'),'w'),indent=1)
    return stats,index
if __name__=='__main__':
    for path,out in zip(sys.argv[1::2],sys.argv[2::2]):
        st,idx=decode_bank(path,out)
        print(path,st,'hier',idx['hierarchy']['num_bones'] if idx['hierarchy'] else None,
              idx['hierarchy']['num_parts'] if idx['hierarchy'] else None)
