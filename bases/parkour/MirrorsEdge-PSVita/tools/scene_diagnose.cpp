// Offline audit of the exact deployed VSC/VTEX inputs. No conversion or console IO.
#include "vita/scene_file.h"
#include "core/texture.h"
#include <cstdio>
#include <cmath>
#include <algorithm>
using namespace amr;
int main(int argc,char** argv) {
    if(argc!=3) { std::fprintf(stderr,"usage: scene_diagnose scene.vsc texture-directory\n"); return 2; }
    vita::SceneData s; std::string err;
    if(!vita::load_scene_file(argv[1],&s,&err)) { std::fprintf(stderr,"%s\n",err.c_str()); return 1; }
    unsigned bad=0;
    for(size_t i=0;i<s.draws.size();++i) {
        const auto& d=s.draws[i];
        for(unsigned j=0;j<d.index_count;++j) if(s.indices[d.first_index+j]>=d.vertex_count) ++bad;
        const auto* m=d.material_index<0?nullptr:&s.materials[d.material_index];
        std::printf("draw %u vertices %u indices %u material %s flags %u lightmap %d binding %d\n",unsigned(i),d.vertex_count,d.index_count,m?m->name.c_str():"none",m?m->flags:0,d.lightmap_index,d.binding_index);
    }
    for(const auto& v:s.vertices) if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z)) ++bad;
    unsigned missing=0, decoded=0;
    for(size_t i=0;i<s.textures.size();++i) {
        TextureData tex; std::vector<uint8_t> rgba;
        if(!read_vita_texture(std::string(argv[2])+"/"+s.textures[i],&tex,&err)||tex.mips.empty()||!decode_texture_mip(tex.mips[0],tex.format,&rgba,&err)) {
            ++missing; std::printf("texture %s FAILED %s\n",s.textures[i].c_str(),err.c_str()); continue;
        }
        ++decoded; unsigned low=0;
        for(size_t j=3;j<rgba.size();j+=4) low+=rgba[j]<128;
        unsigned opaque=0,masked=0,blended=0;
        for(const auto& m:s.materials) if(m.texture_index==int(i)) {
            if(m.flags&(vita::kMaterialTranslucent|vita::kMaterialAdditive|vita::kMaterialModulate)) ++blended;
            else if(m.flags&vita::kMaterialMasked) ++masked; else ++opaque;
        }
        std::printf("texture %s %dx%d %s alpha-below-half %u/%u opaque/masked/blended %u/%u/%u\n",s.textures[i].c_str(),tex.mips[0].width,tex.mips[0].height,texture_format_name(tex.format),low,unsigned(rgba.size()/4),opaque,masked,blended);
    }
    std::printf("audit: %u draws %u decoded %u missing %u invalid positions/local indices\n",unsigned(s.draws.size()),decoded,missing,bad);
    return bad||missing?1:0;
}
