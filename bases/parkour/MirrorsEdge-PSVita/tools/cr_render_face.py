"""Build a private copy of the existing host mesh rasterizer for an observed pose.
Only the camera and input bone palette are replaced; payload remains external.
"""
import pathlib,struct,json,math,subprocess,shlex,os
root=pathlib.Path(__file__).resolve().parents[1];p=pathlib.Path('/Users/anezium/vita-j0/madness-spike/amr-data/cr-capture-20261115T180100')
meta=json.loads((p/'face-sample.json').read_text());m=struct.unpack_from('>16f',(p/'face-mesh.bin').read_bytes(),0x80)
def local(v,point=False):
 if point:v=[v[i]-m[12+i] for i in range(3)]
 return [sum(m[a*4+i]*v[i] for i in range(3))/sum(m[a*4+i]**2 for i in range(3)) for a in range(3)]
yaw=meta['camera_rotation'][1]*math.tau/65536;pitch=meta['camera_rotation'][0]*math.tau/65536
values=local(meta['camera_location'],True)+local([math.cos(pitch)*math.cos(yaw),math.cos(pitch)*math.sin(yaw),math.sin(pitch)])+local([0,0,1])+[meta['fov']]
(p/'face-local-camera.txt').write_text(' '.join(map(str,values)))
s=(root/'src/host/amr_skel.cpp').read_text();needle='    Camera cam = make_camera(pose.bounds, width, height, view);'
s=s.replace(needle,needle+'''
    if (const char* config = std::getenv("CR_FACE_CAMERA")) {
        std::ifstream file(config); float fov;
        file >> cam.eye.x >> cam.eye.y >> cam.eye.z >> cam.fwd.x >> cam.fwd.y >> cam.fwd.z
             >> cam.up.x >> cam.up.y >> cam.up.z >> fov;
        cam.fwd=vnorm(cam.fwd); cam.right=vnorm(vcross(cam.up,cam.fwd));
        cam.up=vnorm(vcross(cam.fwd,cam.right));
        cam.focal=float(width)/(2.f*std::tan(fov*3.14159265358979323846f/360.f));
        cam.near=16.f;
    }
''')
needle='    std::vector<Mat4> skin;'
s=s.replace(needle,'''
    if (const char* path=mesh.bones.size()==104 ? std::getenv("CR_FACE_ATOMS") : nullptr) {
        std::ifstream input(path,std::ios::binary);
        world.resize(mesh.bones.size());
        for (auto& bone : world) {
            uint32_t raw[8]; input.read(reinterpret_cast<char*>(raw),32);
            float f[8]; for(int i=0;i<8;++i){uint32_t v=__builtin_bswap32(raw[i]);std::memcpy(&f[i],&v,4);}
            bone.rot=Quat{f[0],f[1],f[2],f[3]};bone.pos=Vec3{f[4],f[5],f[6]};
        }
    }
'''+needle).replace('const BoneXform& pose_x = local ? world[i] : bind[i];','const BoneXform& pose_x = (std::getenv("CR_FACE_ATOMS") && mesh.bones.size()==104) || local ? world[i] : bind[i];')
source=root/'build/cr_face_renderer.cpp';source.write_text(s)
build=root/'build/host-cr';commands=subprocess.check_output(['/opt/homebrew/bin/ninja','-C',str(build),'-t','commands','amr_skel'],text=True).splitlines()
args=shlex.split(next(l for l in commands if l.endswith('/src/host/amr_skel.cpp')));args[args.index('-o')+1]=str(root/'build/cr_face_renderer.o');args[args.index('-MF')+1]=str(root/'build/cr_face_renderer.d');args[-1]=str(source)
subprocess.run(args,cwd=build,check=True)
line=next(l for l in commands if ' -o amr_skel ' in l);args=shlex.split(line.split(' && ')[1]);args[args.index('-o')+1]=str(root/'build/cr_face_renderer');args=[str(root/'build/cr_face_renderer.o') if a=='CMakeFiles/amr_skel.dir/src/host/amr_skel.cpp.o' else a for a in args]
subprocess.run(args,cwd=build,check=True)
env=os.environ.copy();env['CR_FACE_ATOMS']=str(p/'face-atoms.bin');env['CR_FACE_CAMERA']=str(p/'face-local-camera.txt')
cmd=[str(root/'build/cr_face_renderer'),'--packages',str(p.parent/'packages'),'--mesh','CH_Alice_Graphic.AliceL.SK_AliceL','--vita',str(p/'face-private-assets'),'--preview',str(p/'host-face'),'--textures',str(p.parent/'vita-textures'),'--tfc','/Users/anezium/vita-j0/madness-spike/mac-run/game/AliceGame/CookedXenon','--views','1','--width','2048','--height','1152']
subprocess.run(cmd,cwd=root,env=env,check=True)
