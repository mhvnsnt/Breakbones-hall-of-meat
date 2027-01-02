#include "host/irradiance_bake.h"
#include "core/mesh.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <map>
#include <numeric>
#include <set>
namespace amr {
namespace {
struct FloatImage {int w=0,h=0;std::vector<float> pixels;};
std::array<float,4> sample(const FloatImage& im,float x,float y) {
    int ix=int(std::floor(x)),iy=int(std::floor(y));float fx=x-ix,fy=y-iy;
    auto at=[&](int u,int v,int k){u=(u%im.w+im.w)%im.w;v=(v%im.h+im.h)%im.h;return im.pixels[(size_t(v)*im.w+u)*4+k];};
    std::array<float,4> c{};
    for(int k=0;k<4;++k)c[k]=(1-fy)*((1-fx)*at(ix,iy,k)+fx*at(ix+1,iy,k))+
        fy*((1-fx)*at(ix,iy+1,k)+fx*at(ix+1,iy+1,k));
    return c;
}
int power2(int x){int n=1;while(n<x)n*=2;return n;}
}
bool bake_irradiance(const std::vector<IrradianceChart>& charts,const std::string& dir,
                     const std::string& name,int factor,IrradianceBake* out,std::string* error,int divisor,bool mip_safe) {
    auto fail=[&](const std::string& why){if(error)*error=why;return false;};
    if(!out || (divisor!=1 && divisor!=2 && divisor!=4) || (factor!=1 && factor!=2 && factor!=4))return fail("bake factor must be 1, 2 or 4");
    const int gutter = mip_safe ? 8 : 1;
    IrradianceBake result;result.placements.resize(charts.size());
    std::map<std::string,FloatImage> images;
    auto load=[&](const std::string& name)->bool {
        if(name.empty() || images.count(name))return true;
        TextureData texture;std::string why;
        if(!read_vita_texture(dir+"/"+name+".vtex",&texture,&why)||texture.mips.empty())return fail(why);
        if(texture.srgb)return fail("lightmap coefficients must be linear");
        FloatImage im;im.w=texture.mips[0].width;im.h=texture.mips[0].height;
        if(!decode_texture_mip_float(texture.mips[0],texture.format,&im.pixels,&why))return fail(why);
        result.source_bytes+=texture.mips[0].data.size();images.emplace(name,std::move(im));return true;
    };
    struct Rect {int left,top,cols,rows,w,h,page=-1,x=0,y=0;float factor=1;};
    std::vector<Rect> rects(charts.size());
    std::map<std::pair<std::string,size_t>,size_t> owner;
    std::set<std::pair<std::string,size_t>> shared,conflicted;
    for(size_t i=0;i<charts.size();++i) {
        const auto& c=charts[i];
        if(c.color_texture.empty())return fail("chart has no colour texture");
        if(!load(c.color_texture)||!load(c.direction_texture))return false;
        const auto& im=images.at(c.color_texture);
        if(!c.direction_texture.empty()) {const auto& d=images.at(c.direction_texture);if(d.w!=im.w||d.h!=im.h)return fail("coefficient atlas dimensions differ");}
        for(int k=0;k<3;++k)if(!std::isfinite(c.color_scale[k])||!std::isfinite(c.direction_scale[k]))return fail("nonfinite bake scale");
        for(int k=0;k<2;++k)if(!std::isfinite(c.min_uv[k])||!std::isfinite(c.max_uv[k])||c.min_uv[k]>c.max_uv[k])return fail("empty or nonfinite chart bounds");
        Rect r;
        r.left=int(std::floor(double(c.min_uv[0])*im.w-.5));
        r.top=int(std::floor(double(c.min_uv[1])*im.h-.5));
        const int right=int(std::floor(double(c.max_uv[0])*im.w-.5))+1;
        const int bottom=int(std::floor(double(c.max_uv[1])*im.h-.5))+1;
        r.cols=right-r.left+1;r.rows=bottom-r.top+1;
        if(r.cols<1||r.rows<1||r.cols>4096||r.rows>4096)return fail("unbounded lightmap chart footprint");
        r.factor=float(factor)/divisor;
        r.w=int(std::ceil((r.cols-1)*r.factor))+1+2*gutter;
        r.h=int(std::ceil((r.rows-1)*r.factor))+1+2*gutter;
        if(mip_safe){r.w=(r.w+7)&~7;r.h=(r.h+7)&~7;}
        rects[i]=r;
        for(int y=r.top;y<=bottom;++y)for(int x=r.left;x<=right;++x) {
            const int xx=(x%im.w+im.w)%im.w,yy=(y%im.h+im.h)%im.h;
            auto key=std::make_pair(c.color_texture,size_t(yy)*im.w+xx);
            auto inserted=owner.emplace(key,i);
            if(!inserted.second && inserted.first->second!=i) {
                shared.insert(key);const auto& other=charts[inserted.first->second];
                if(std::memcmp(c.color_scale,other.color_scale,12)||std::memcmp(c.direction_scale,other.direction_scale,12))conflicted.insert(key);
            }
        }
    }
    result.shared_source_texels=shared.size();result.different_scale_shared_texels=conflicted.size();
    for(const auto& r:rects) {
        int bucket=0;for(int f=int(r.factor);f>1;f/=2)++bucket;++result.factor_charts[size_t(bucket)];
    }
    int width=std::max(256,1024*factor/divisor);
    for(const auto& r:rects) width=std::max(width,power2(std::max(r.w,r.h)));
    size_t area=0;int maxw=0,maxh=0;for(const auto& r:rects){area+=size_t(r.w)*r.h;maxw=std::max(maxw,r.w);maxh=std::max(maxh,r.h);}
    std::printf("irradiance census: factor %d charts %u padded area %llu texels RGB9E5 lower bound %llu B largest %dx%d atlas width %d\n",factor,unsigned(rects.size()),static_cast<unsigned long long>(area),static_cast<unsigned long long>(area*4),maxw,maxh,width);
    if(width>4096)return fail("chart exceeds GXM 4096 atlas limit");
    struct Page {int x=0,y=0,row=0,used=0;};std::vector<Page> pages;
    std::vector<size_t> order(charts.size());std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){return rects[a].h>rects[b].h;});
    for(size_t i:order) {
        auto& r=rects[i];if(r.w>width||r.h>width)return fail("chart exceeds bake atlas limit");
        for(size_t j=0;;++j) {
            if(j==pages.size())pages.emplace_back();auto& p=pages[j];
            int x=p.x,y=p.y,row=p.row;
            if(x+r.w>width){x=0;y+=row;row=0;}
            if(y+r.h>width)continue;
            r.page=int(j);r.x=x;r.y=y;p.x=x+r.w;p.y=y;p.row=std::max(row,r.h);p.used=std::max(p.used,y+r.h);break;
        }
    }
    for(size_t i=0;i<pages.size();++i) {
        TextureData tex;tex.name=name+"_Irradiance_"+std::to_string(i);tex.format=TextureFormat::RGB9E5;
        tex.width=width;tex.height=power2(std::max(8,pages[i].used));tex.srgb=false;
        TextureMip mip;mip.width=tex.width;mip.height=tex.height;mip.data.resize(size_t(mip.width)*mip.height*4,0);
        tex.mips.push_back(std::move(mip));result.output_bytes+=tex.mips[0].data.size();result.pages.push_back(std::move(tex));
    }
    for(size_t i=0;i<charts.size();++i) {
        const auto& c=charts[i];const auto& r=rects[i];const auto& color=images.at(c.color_texture);
        auto& tex=result.pages[size_t(r.page)];auto& mip=tex.mips[0];
        auto& map=result.placements[i];map.page=r.page;
        map.scale[0]=float(r.factor*color.w)/mip.width;map.scale[1]=float(r.factor*color.h)/mip.height;
        map.bias[0]=(r.x+gutter+.5f-r.factor*(r.left+.5f))/mip.width;
        map.bias[1]=(r.y+gutter+.5f-r.factor*(r.top+.5f))/mip.height;
        for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x) {
            // One private duplicated gutter. Never bleed another chart's scale.
            const float sx=r.left+std::clamp(float(x-gutter)/r.factor,0.0f,float(r.cols-1));
            const float sy=r.top+std::clamp(float(y-gutter)/r.factor,0.0f,float(r.rows-1));
            const auto a=sample(color,sx,sy);
            float intensity=1;
            if(!c.direction_texture.empty()) {
                const auto d=sample(images.at(c.direction_texture),sx,sy);intensity=0;
                for(int k=0;k<3;++k)intensity+=d[k]*(c.direction_scale[k]/3.0f);
            }
            float rgb[3];
            for(int k=0;k<3;++k) {
                rgb[k]=a[k]*c.color_scale[k]*intensity;
                if(!std::isfinite(rgb[k]) || rgb[k]<0 || rgb[k]>65408)
                    return fail("irradiance outside RGB9E5 range");
                result.peak=std::max(result.peak,rgb[k]);
            }
            const uint32_t packed=encode_rgb9e5(rgb[0],rgb[1],rgb[2]);
            const size_t at=(size_t(r.y+y)*mip.width+r.x+x)*4;
            for(int k=0;k<4;++k)mip.data[at+k]=uint8_t(packed>>(k*8));
        }
    }
    // Only levels 0..2: aligned 8-texel gutters retain two full texels at
    // the coarsest stored level. Never let a whole-atlas tail merge charts.
    if(mip_safe) for(auto& tex:result.pages) for(int level=1;level<=2;++level) {
        const auto& src=tex.mips.back();TextureMip dst;
        dst.width=src.width/2;dst.height=src.height/2;
        dst.data.resize(size_t(dst.width)*dst.height*4);
        for(int y=0;y<dst.height;++y)for(int x=0;x<dst.width;++x){
            float rgb[3]={};
            for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
                const size_t at=(size_t(2*y+dy)*src.width+2*x+dx)*4;
                uint32_t word=0;for(int k=0;k<4;++k)word|=uint32_t(src.data[at+k])<<(8*k);
                float v[3];decode_rgb9e5(word,v);for(int k=0;k<3;++k)rgb[k]+=v[k]*.25f;
            }
            const uint32_t word=encode_rgb9e5(rgb[0],rgb[1],rgb[2]);
            const size_t at=(size_t(y)*dst.width+x)*4;
            for(int k=0;k<4;++k)dst.data[at+k]=uint8_t(word>>(8*k));
        }
        result.output_bytes+=dst.data.size();tex.mips.push_back(std::move(dst));
    }
    *out=std::move(result);return true;
}
}
