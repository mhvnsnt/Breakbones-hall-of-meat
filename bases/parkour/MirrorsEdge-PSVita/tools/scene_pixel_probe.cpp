// Offline ray/texture attribution, not a GPU rasterizer or fidelity oracle.
// Pixel centers use the production camera basis and a horizontal FOV. Bound
// draws are reported as skipped: their live transform/visibility is unknown.
#include "vita/scene_file.h"
#include "vita/scene_batch.h"
#include "vita/lightmap_math.h"
#include "core/mesh.h"
#include "core/texture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace amr;
namespace {
using V = std::array<double,3>;
V sub(V a,V b) { return {a[0]-b[0],a[1]-b[1],a[2]-b[2]}; }
V cross(V a,V b) { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
double dot(V a,V b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
bool number(const char* s,double* n) {
    char* end=nullptr; *n=std::strtod(s,&end); return end!=s && !*end && std::isfinite(*n);
}
struct Image { int w=0,h=0; std::vector<uint8_t> rgba;std::vector<float> hdr; };
std::array<double,4> sample(const Image* im,double u,double v,bool linear) {
    if(!im) return {255,255,255,255};
    auto texel=[&](int x,int y,int k) {
        x=(x%im->w+im->w)%im->w; y=(y%im->h+im->h)%im->h;
        return im->hdr.empty()?double(im->rgba[4*(size_t(y)*im->w+x)+k]):double(im->hdr[4*(size_t(y)*im->w+x)+k])*255;
    };
    u-=std::floor(u); v-=std::floor(v);
    std::array<double,4> out{};
    if(!linear) { for(int k=0;k<4;++k)out[k]=texel(int(u*im->w),int(v*im->h),k); return out; }
    double x=u*im->w-.5,y=v*im->h-.5; int ix=int(std::floor(x)),iy=int(std::floor(y));
    double fx=x-ix,fy=y-iy;
    for(int k=0;k<4;++k)out[k]=(1-fy)*((1-fx)*texel(ix,iy,k)+fx*texel(ix+1,iy,k))+
        fy*((1-fx)*texel(ix,iy+1,k)+fx*texel(ix+1,iy+1,k));
    return out;
}
void usage() {
    std::fprintf(stderr,"usage: amr_scene_pixel_probe scene.vsc textures --camera x y z yaw-deg pitch-deg horizontal-fov --pixel x y [--pixel x y ...]\n");
}
}
int main(int argc,char** argv) {
    if(argc<13) {usage();return 2;}
    V eye{}; double yaw=0,pitch=0,hfov=0; bool have_camera=false;
    std::vector<std::array<double,2>> pixels;
    for(int i=3;i<argc;) {
        if(!std::strcmp(argv[i],"--camera") && i+6<argc && !have_camera) {
            double n[6];for(int k=0;k<6;++k)if(!number(argv[i+1+k],&n[k])){usage();return 2;}
            eye={n[0],n[1],n[2]};yaw=n[3];pitch=n[4];hfov=n[5];have_camera=true;i+=7;
        } else if(!std::strcmp(argv[i],"--pixel") && i+2<argc) {
            std::array<double,2> p;for(int k=0;k<2;++k)if(!number(argv[i+1+k],&p[k])){usage();return 2;}
            if(p[0]<0||p[0]>=960||p[1]<0||p[1]>=544){usage();return 2;}pixels.push_back(p);i+=3;
        } else {usage();return 2;}
    }
    if(!have_camera||pixels.empty()||hfov<=0||hfov>=180||std::fabs(pitch)>=90){usage();return 2;}
    vita::SceneData s;std::string err;
    if(!vita::load_scene_file(argv[1],&s,&err)){std::fprintf(stderr,"%s\n",err.c_str());return 1;}
    if(s.flags&vita::kSceneBakedIrradiance) {
        vita::SceneData uploaded;
        if(!vita::batch_irradiance_scene(s,&uploaded,&err)){std::fprintf(stderr,"%s\n",err.c_str());return 1;}
        s=std::move(uploaded);
    }
    std::vector<Image> images(s.textures.size());
    for(size_t i=0;i<images.size();++i) {
        TextureData t;
        if(!read_vita_texture(std::string(argv[2])+"/"+s.textures[i],&t,&err)||t.mips.empty()||
           !decode_texture_mip(t.mips[0],t.format,&images[i].rgba,&err)) {
            std::fprintf(stderr,"%s: %s\n",s.textures[i].c_str(),err.c_str());return 1;
        }
        if((t.format==TextureFormat::RGBA16F || t.format==TextureFormat::RGB9E5) && !decode_texture_mip_float(t.mips[0],t.format,&images[i].hdr,&err)){std::fprintf(stderr,"%s\n",err.c_str());return 1;}
        images[i].w=t.mips[0].width;images[i].h=t.mips[0].height;
    }
    auto image_at=[&](int i)->const Image* {return i<0?nullptr:&images[size_t(i)];};
    auto texture_name=[&](int i){return i<0?"white":s.textures[size_t(i)].c_str();};
    constexpr double pi=3.14159265358979323846;
    yaw*=pi/180;pitch*=pi/180;
    V fwd{std::cos(yaw)*std::cos(pitch),std::sin(yaw)*std::cos(pitch),std::sin(pitch)};
    V right{-std::sin(yaw),std::cos(yaw),0},up=cross(fwd,right);
    double focal=480/std::tan(hfov*pi/360);
    size_t bound=0;for(const auto& d:s.draws)bound+=d.binding_index>=0;
    std::printf("offline static scene attribution; viewport 960x544, near/far 16/20000; %zu bound draws skipped; no character, GPU fetch, rasterization or material-graph evaluation\n",bound);
    for(auto px:pixels) {
        V ray{};for(int k=0;k<3;++k)ray[k]=fwd[k]+right[k]*(px[0]+.5-480)/focal+up[k]*(272-px[1]-.5)/focal;
        struct Hit{double z,b,c,det;unsigned draw,triangle;};std::vector<Hit> hits;
        for(unsigned di=0;di<s.draws.size();++di) {
            const auto& d=s.draws[di];if(d.binding_index>=0)continue;
            for(unsigned tr=0;tr<d.index_count/3;++tr) {
                V p[3];for(int k=0;k<3;++k){const auto& v=s.vertices[d.first_vertex+s.indices[d.first_index+tr*3+k]];p[k]={v.x,v.y,v.z};}
                V e1=sub(p[1],p[0]),e2=sub(p[2],p[0]),q=cross(ray,e2);double det=dot(e1,q);
                if(std::fabs(det)<1e-9)continue;
                V a=sub(eye,p[0]),c=cross(a,e1);double b=dot(a,q)/det,cc=dot(ray,c)/det,z=dot(e2,c)/det;
                if(b>=0&&cc>=0&&b+cc<=1&&z>=16&&z<=20000)hits.push_back({z,b,cc,det,di,tr});
            }
        }
        std::sort(hits.begin(),hits.end(),[](const auto&a,const auto&b){return a.z<b.z;});
        std::printf("pixel %.0f %.0f geometric hits %zu (both windings retained; masked rejection annotated)\n",px[0],px[1],hits.size());
        for(size_t hi=0;hi<std::min(hits.size(),size_t(8));++hi) {
            const auto& h=hits[hi];const auto& d=s.draws[h.draw];
            const auto* m=d.material_index<0?nullptr:&s.materials[d.material_index];
            double uv[4]={},bary[3]={1-h.b-h.c,h.b,h.c};
            for(int k=0;k<3;++k){const auto& v=s.vertices[d.first_vertex+s.indices[d.first_index+h.triangle*3+k]];
                uv[0]+=bary[k]*half_to_float(v.u);uv[1]+=bary[k]*half_to_float(v.v);
                float lu=half_to_float(v.u2),lv=half_to_float(v.v2);
                if(s.flags&vita::kSceneGpuIrradianceUv)vita::irradiance_vertex_uv(v,&lu,&lv);
                uv[2]+=bary[k]*lu;uv[3]+=bary[k]*lv;}
            int ti=m?m->texture_index:-1;auto c=sample(image_at(ti),uv[0],uv[1],true);
            bool reject=m&&(m->flags&vita::kMaterialMasked)&&c[3]<127.5;
            std::printf(" draw %u triangle %u first-index %u local-indices %u,%u,%u depth %.6f determinant %+.6f material %s flags %u diffuse %s uv %.9f %.9f linear-rgba %.3f %.3f %.3f %.3f masked-reject %d lightmap %d atlas-uv %.9f %.9f",
                h.draw,h.triangle,d.first_index+h.triangle*3,s.indices[d.first_index+h.triangle*3],s.indices[d.first_index+h.triangle*3+1],s.indices[d.first_index+h.triangle*3+2],h.z,h.det,m?m->name.c_str():"none",m?m->flags:0,texture_name(ti),uv[0],uv[1],c[0],c[1],c[2],c[3],int(reject),d.lightmap_index,uv[2],uv[3]);
            if(d.lightmap_index>=0) {
                const auto& lm=s.lightmaps[d.lightmap_index];
                auto l=sample(image_at(lm.texture_index),uv[2],uv[3],true);
                auto direction=sample(image_at(lm.directional_texture_index),uv[2],uv[3],true);
                float coeff[3];for(int k=0;k<3;++k)coeff[k]=float(direction[k]/255);
                const float intensity=lm.directional_texture_index<0 ? 1 : vita::flat_directional_light(coeff,lm.directional_scale);
                std::printf(" %s bilinear-rgb %.3f %.3f %.3f scale %.9f %.9f %.9f direction %s rgb %.3f %.3f %.3f scale %.9f %.9f %.9f flat-intensity %.6f reconstructed-linear-lm %.6f %.6f %.6f",
                    texture_name(lm.texture_index),l[0],l[1],l[2],lm.color_scale[0],lm.color_scale[1],lm.color_scale[2],
                    texture_name(lm.directional_texture_index),direction[0],direction[1],direction[2],lm.directional_scale[0],lm.directional_scale[1],lm.directional_scale[2],
                    intensity,l[0]/255*lm.color_scale[0]*intensity,l[1]/255*lm.color_scale[1]*intensity,l[2]/255*lm.color_scale[2]*intensity);
            }
            std::puts("");
        }
    }
}
