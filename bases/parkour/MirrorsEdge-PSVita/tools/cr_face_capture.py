import lldb,pathlib,struct,json,subprocess
p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
def __lldb_init_module(debugger,internal_dict):
 process=debugger.GetSelectedTarget().GetProcess();err=lldb.SBError()
 def read(a,n):
  data=process.ReadMemory(0x300000000+a,n,err)
  if not err.Success():raise RuntimeError(str(err))
  return data
 pawn=read(0x448e0000,0x800);meshptr=struct.unpack_from('>I',pawn,0x3f4)[0];mesh=read(meshptr,0x800)
 boneptr,count=struct.unpack_from('>II',mesh,572)
 assert 1<count<500
 (p/'face-atoms.bin').write_bytes(read(boneptr,count*32));(p/'face-mesh.bin').write_bytes(mesh);(p/'face-pawn.bin').write_bytes(pawn)
 camera=read(0x427a9a00,0x600) if False else b''
 # Recover the camera address from the existing read-only camera hook records.
 with (p/'original.bin').open('rb') as f:
  n=f.seek(0,2)//12320
  for i in range(n-1,max(-1,n-12),-1):
   f.seek(i*12320);h=struct.unpack('<IIII',f.read(16))
   if h[1]==3: camera=read(h[2],0x600);break
 (p/'face-camera.bin').write_bytes(camera)
 meta=dict(mesh=hex(meshptr),bones=count,pawn_location=struct.unpack_from('>fff',pawn,100),pawn_rotation=struct.unpack_from('>iii',pawn,112),camera_location=struct.unpack_from('>fff',camera,0x36c),camera_rotation=struct.unpack_from('>iii',camera,0x378),fov=struct.unpack_from('>f',camera,0x384)[0])
 (p/'face-sample.json').write_text(json.dumps(meta,indent=2))
 subprocess.run(['screencapture','-x','-o','-l60007',str(p/'original-face-sampled.png')],check=True)
