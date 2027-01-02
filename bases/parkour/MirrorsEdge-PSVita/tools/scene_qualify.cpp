// Counts exactly the static source draws used by scene qualification mode.
#include "vita/scene_qualification.h"
#include "vita/scene_batch.h"
#include <cstdio>
#include "core/texture.h"
#include <set>
#include <string>
#include <vector>
using namespace amr::vita;
int main(int argc,char**argv) {
    if(argc!=8 && argc!=9 && argc!=10)return 2;
    SceneData scene;std::string why;
    if(!load_scene_file(argv[1],&scene,&why)){std::fprintf(stderr,"%s\n",why.c_str());return 1;}
    SceneData mapped;if(!batch_irradiance_scene(scene,&mapped,&why,argc!=10))return 1;
    if(argc>=9) {
        std::set<std::string> names;size_t bytes=0;
        for(const auto& name:scene.textures)if(names.insert(name).second){
            amr::VitaTextureChain chain;
            if(!amr::scan_vita_texture_chain(std::string(argv[8])+"/"+name,&chain,&why)){std::fprintf(stderr,"%s\n",why.c_str());return 1;}
            bytes+=amr::vita_texture_scene_arena_bytes(chain,true);
        }
        std::printf("texture upload %llu B geometry %llu B\n",static_cast<unsigned long long>(bytes),static_cast<unsigned long long>(scene.vertices.size()*24+scene.indices.size()*2));
    }
    std::string text;for(int i=2;i<8;++i){text+=argv[i];text+=' ';}
    ScenePose p;if(!parse_scene_pose(text,p))return 2;
    Camera camera;camera.x=p.x;camera.y=p.y;camera.z=p.z;camera.yaw=p.yaw*3.14159265358979323846f/180;camera.pitch=p.pitch*3.14159265358979323846f/180;
    camera.fov_y=camera_vertical_fov(p.hfov,960.f/544.f);float m[16];camera_view_projection(camera,960.f/544.f,m);
    std::vector<std::pair<float,size_t>> ranked;
    size_t all=0;
    for(size_t i=0;i<mapped.draws.size();++i){const auto&d=mapped.draws[i];all+=d.index_count/3;auto b=scene_draw_bounds(mapped,d);if(!scene_bounds_visible(b,m))continue;
        float q[3]={p.x,p.y,p.z},dist=0;for(int k=0;k<3;++k){float delta=(b.lo[k]+b.hi[k])*.5f-q[k];dist+=delta*delta;}ranked.emplace_back(dist,i);}
    std::sort(ranked.begin(),ranked.end());
    std::printf("all %u draws %u triangles\n",unsigned(mapped.draws.size()),unsigned(all));
    for(int percent:{100,50}){size_t n=(ranked.size()*percent+99)/100,tris=0;for(size_t i=0;i<n;++i)tris+=mapped.draws[ranked[i].second].index_count/3;
        std::printf("nearest %d%% %u draws %u batches %u triangles\n",percent,unsigned(n),unsigned(n),unsigned(tris));}
}
