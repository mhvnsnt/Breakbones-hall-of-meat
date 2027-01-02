// Offline source-to-upload attribution. Uses production batching and texture decoding.
#include "vita/scene_file.h"
#include "vita/scene_batch.h"
#include "core/texture.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
using namespace amr;
int main(int argc,char** argv) {
    if(argc!=3){std::fprintf(stderr,"usage: scene_draw_audit scene.vsc textures\n");return 2;}
    vita::SceneData s,b;std::string error;
    if(!vita::load_scene_file(argv[1],&s,&error)||!vita::batch_irradiance_scene(s,&b,&error)) {
        std::fprintf(stderr,"%s\n",error.c_str());return 1;
    }
    // Group order and concatenated vertex ownership come from the real batcher.
    std::vector<unsigned> consumed(b.draws.size()), index_consumed(b.draws.size());
    std::puts("source,batch,batch_first_index,index_count,material,texture,flags,binding,chart,atlas,u_min,v_min,u_max,v_max,diffuse_mean,atlas_mean");
    std::vector<double> means(s.textures.size());
    for(size_t i=0;i<s.textures.size();++i){
        TextureData tex;std::vector<float> rgba;
        if(!read_vita_texture(std::string(argv[2])+"/"+s.textures[i],&tex,&error)||tex.mips.empty()||
           !decode_texture_mip_float(tex.mips[0],tex.format,&rgba,&error)) {
            std::fprintf(stderr,"%s: %s\n",s.textures[i].c_str(),error.c_str());return 1;
        }
        for(size_t j=0;j<rgba.size();j+=4)means[i]+=rgba[j]+rgba[j+1]+rgba[j+2];
        means[i]/=rgba.size()/4*3;
    }
    for(size_t i=0;i<s.draws.size();++i){
        const auto& d=s.draws[i];const auto& m=s.materials.at(d.material_index);
        int found=-1;
        for(size_t j=0;j<b.draws.size();++j){
            const auto& bd=b.draws[j];const auto& bm=b.materials.at(bd.material_index);
            if(bm.texture_index!=m.texture_index||bm.flags!=m.flags||bd.flags!=d.flags||bd.binding_index!=d.binding_index||
               consumed[j]+d.vertex_count>bd.vertex_count)continue;
            const int bt=bd.lightmap_index<0?-1:b.lightmaps[bd.lightmap_index].texture_index;
            const int st=d.lightmap_index<0?-1:s.lightmaps[d.lightmap_index].texture_index;
            if(bt!=st)continue;
            bool equal=true;
            for(unsigned k=0;k<d.vertex_count;++k)
                if(std::memcmp(&s.vertices[d.first_vertex+k],&b.vertices[bd.first_vertex+consumed[j]+k],16)) {equal=false;break;}
            if(equal){found=int(j);break;}
        }
        if(found<0){std::fprintf(stderr,"unmapped source %u\n",unsigned(i));return 1;}
        float lo[2]={1e30f,1e30f},hi[2]={-1e30f,-1e30f};
        const auto& bd=b.draws[found];
        for(unsigned k=0;k<d.vertex_count;++k){float uv[2];vita::irradiance_vertex_uv(b.vertices[bd.first_vertex+consumed[found]+k],uv,uv+1);
            for(int c=0;c<2;++c){lo[c]=std::min(lo[c],uv[c]);hi[c]=std::max(hi[c],uv[c]);}}
        consumed[found]+=d.vertex_count;
        const int lm=d.lightmap_index,ti=m.texture_index,lt=lm<0?-1:s.lightmaps[lm].texture_index;
        std::printf("%u,%d,%u,%u,%s,%s,%u,%d,%d,%s,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g\n",unsigned(i),found,bd.first_index+index_consumed[found],d.index_count,m.name.c_str(),ti<0?"white":s.textures[ti].c_str(),m.flags,d.binding_index,lm,lt<0?"white":s.textures[lt].c_str(),lo[0],lo[1],hi[0],hi[1],ti<0?1:means[ti],lt<0?1:means[lt]);
        index_consumed[found]+=d.index_count;
    }
    for(size_t j=0;j<b.draws.size();++j)if(consumed[j]!=b.draws[j].vertex_count)return 1;
}
