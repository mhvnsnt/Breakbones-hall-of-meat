// Read-only host microprofile. Timings are cached host RAM, never Vita estimates.
#include "vita/alice_file.h"
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstring>
using namespace amr; using namespace amr::vita;
using Clock=std::chrono::steady_clock;
template<class F> double timed(F fn) {
    auto t=Clock::now(); for(int i=0;i<300;++i) fn();
    return std::chrono::duration<double,std::micro>(Clock::now()-t).count()/300;
}
int main(int argc,char** argv) {
    if(argc<3) return 2;
    AliceMesh mesh; AliceAnim anim; std::string error;
    if(!load_alice_mesh(argv[1],&mesh,&error)||!load_alice_anim(argv[2],&anim,&error)) {
        std::fprintf(stderr,"%s\n",error.c_str()); return 1;
    }
    std::vector<BoneXform> pose; std::vector<Mat4> palette; std::vector<float> rot;
    std::vector<AliceDrawVertex> a(mesh.vertices.size()),b=a;
    size_t influences=0; for(auto& v:mesh.vertices) for(auto w:v.weight) influences+=w!=0;
    auto world=alice_actor_matrix({35000,2000,116800},-18944);
    float maxpos=0; int maxnormal=0;
    for(int f=0;f<900;++f) {
        alice_pose(mesh,anim,float(f)/30,true,true,&pose);
        alice_skin_palette(mesh,pose,world,&palette); alice_normal_palette(palette,&rot);
        set_skin_impl(SkinImpl::Scalar); alice_skin_vertices_range(mesh,palette,rot,a.data(),0,a.size(),f%2==0);
        set_skin_impl(SkinImpl::Neon); alice_skin_vertices_range(mesh,palette,rot,b.data(),0,b.size(),f%2==0);
        for(size_t i=0;i<a.size();++i) {
            maxpos=std::max(maxpos,std::max({std::fabs(a[i].x-b[i].x),std::fabs(a[i].y-b[i].y),std::fabs(a[i].z-b[i].z)}));
            maxnormal=std::max(maxnormal,std::max({std::abs(int(a[i].nx)-b[i].nx),std::abs(int(a[i].ny)-b[i].ny),std::abs(int(a[i].nz)-b[i].nz)}));
        }
    }
    std::printf("vertices %zu bones %zu influences %zu packed_bytes %zu frames 900 max_position %.9g max_normal_byte %d\n",
        a.size(),mesh.bones.size(),influences,mesh.skin_stream.size()*sizeof(PackedSkinVertex),double(maxpos),maxnormal);
    std::printf("pose_us %.3f palette_us %.3f normal_palette_us %.3f cached_copy_us %.3f\n",
        timed([&]{alice_pose(mesh,anim,1,true,true,&pose);}),
        timed([&]{alice_skin_palette(mesh,pose,world,&palette);}),
        timed([&]{alice_normal_palette(palette,&rot);}),
        timed([&]{std::memcpy(b.data(),a.data(),a.size()*sizeof(a[0]));}));
    for(auto impl:{SkinImpl::Scalar,SkinImpl::Neon}) for(bool normals:{false,true}) {
        set_skin_impl(impl);
        double us=timed([&]{alice_skin_vertices_range(mesh,palette,rot,b.data(),0,b.size(),normals);});
        std::printf("%s normals %d us %.3f ns_vertex %.3f ns_influence %.3f\n",impl==SkinImpl::Scalar?"scalar":"neon",normals,
            us,us*1000/a.size(),us*1000/influences);
    }
    return maxpos>0.02f || maxnormal>1;
}
