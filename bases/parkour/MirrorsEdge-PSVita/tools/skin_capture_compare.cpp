// Compare full route vertex streams and an untextured, two-sided host raster.
// This isolates geometry/depth/normal changes; it does not emulate GXM shading.
#include "vita/alice_file.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <vector>
using namespace amr::vita;
constexpr int W=960,H=544;
struct Range { std::vector<AliceDrawVertex> v; std::vector<uint16_t> idx; };
struct Frame { float vp[16]; std::vector<Range> ranges; };
bool read(FILE* f,Frame& frame) {
    uint32_t n; if(std::fread(&n,4,1,f)!=1) return false;
    if(std::fread(frame.vp,4,16,f)!=16) throw 1;
    frame.ranges.resize(n);
    for(auto& r:frame.ranges) {
        if(std::fread(&n,4,1,f)!=1) throw 1; r.v.resize(n);
        if(std::fread(r.v.data(),24,n,f)!=n) throw 1;
        if(std::fread(&n,4,1,f)!=1) throw 1; r.idx.resize(n);
        if(std::fread(r.idx.data(),2,n,f)!=n) throw 1;
    }
    return true;
}
struct Point { double x,y,z,w; };
Point project(const AliceDrawVertex& v,const float* m) {
    double c[4]; for(int j=0;j<4;++j) c[j]=double(v.x)*m[j]+double(v.y)*m[4+j]+double(v.z)*m[8+j]+m[12+j];
    return {(c[0]/c[3]*.5+.5)*W,(.5-c[1]/c[3]*.5)*H,c[2]/c[3]*.5+.5,c[3]};
}
struct Image { std::vector<double> z; std::vector<uint32_t> id,rgb; Image():z(W*H,1),id(W*H,0),rgb(W*H,0){} };
double edge(const Point& a,const Point& b,double x,double y) { return (x-a.x)*(b.y-a.y)-(y-a.y)*(b.x-a.x); }
Image raster(const Frame& f) {
    Image out; uint32_t id=0;
    for(auto& r:f.ranges) {
        std::vector<Point> p; for(auto& v:r.v) p.push_back(project(v,f.vp));
        for(size_t i=0;i+2<r.idx.size();i+=3) {
            ++id; const auto ai=r.idx[i],bi=r.idx[i+1],ci=r.idx[i+2];
            if(ai>=p.size()||bi>=p.size()||ci>=p.size()) throw 1;
            const auto a=p[ai],b=p[bi],c=p[ci];
            // Near-plane crossing triangles are excluded identically in both
            // arms; this diagnostic is not a full clipper or scene renderer.
            if(a.w<=0||b.w<=0||c.w<=0||a.z<0||b.z<0||c.z<0) continue;
            double area=edge(a,b,c.x,c.y); if(std::fabs(area)<1e-12) continue;
            int x0=std::max(0,int(std::floor(std::min({a.x,b.x,c.x})))),x1=std::min(W-1,int(std::ceil(std::max({a.x,b.x,c.x}))));
            int y0=std::max(0,int(std::floor(std::min({a.y,b.y,c.y})))),y1=std::min(H-1,int(std::ceil(std::max({a.y,b.y,c.y}))));
            auto& v=r.v[ai]; uint32_t rgb=uint32_t(v.nx)<<16|uint32_t(v.ny)<<8|v.nz;
            for(int y=y0;y<=y1;++y) for(int x=x0;x<=x1;++x) {
                double u=edge(b,c,x+.5,y+.5)/area, v0=edge(c,a,x+.5,y+.5)/area, w=1-u-v0;
                if(u<0||v0<0||w<0) continue;
                double z=u*a.z+v0*b.z+w*c.z; size_t k=y*W+x;
                if(z<out.z[k]) { out.z[k]=z; out.id[k]=id; out.rgb[k]=rgb; }
            }
        }
    }
    return out;
}
void ppm(const char* path,const Image& a) {
    FILE* f=std::fopen(path,"wb"); if(!f) throw 1; std::fprintf(f,"P6\n%d %d\n255\n",W,H);
    for(auto c:a.rgb) { unsigned char p[3]={uint8_t(c>>16),uint8_t(c>>8),uint8_t(c)}; std::fwrite(p,1,3,f); } std::fclose(f);
}
int main(int argc,char** argv) {
    if(argc!=3) return 2;
    FILE* a=std::fopen(argv[1],"rb"),*b=std::fopen(argv[2],"rb"); if(!a||!b) return 2;
    Frame x,y; size_t frames=0,vertices=0,depth_winners=0,image_pixels=0; double pos=0,screen=0,depth=0; int normal=0;
    while(read(a,x)) {
        if(!read(b,y)||x.ranges.size()!=y.ranges.size()) return 1;
        for(size_t j=0;j<x.ranges.size();++j) {
            auto& r=x.ranges[j]; auto& s=y.ranges[j]; if(r.v.size()!=s.v.size()||r.idx!=s.idx) return 1;
            for(size_t i=0;i<r.v.size();++i) {
                auto u=r.v[i],v=s.v[i]; ++vertices;
                pos=std::max(pos,double(std::max({std::fabs(u.x-v.x),std::fabs(u.y-v.y),std::fabs(u.z-v.z)})));
                normal=std::max(normal,std::max({std::abs(int(u.nx)-v.nx),std::abs(int(u.ny)-v.ny),std::abs(int(u.nz)-v.nz)}));
                auto p=project(u,x.vp),q=project(v,y.vp);
                if(p.w>16 && q.w>16 && p.x>=0 && p.x<W && p.y>=0 && p.y<H)
                    screen=std::max(screen,std::max(std::fabs(p.x-q.x),std::fabs(p.y-q.y)));
            }
        }
        auto p=raster(x),q=raster(y);
        for(size_t i=0;i<p.z.size();++i) { depth_winners+=p.id[i]!=q.id[i]; image_pixels+=p.rgb[i]!=q.rgb[i]; depth=std::max(depth,std::fabs(p.z[i]-q.z[i])); }
        if(frames==217) { ppm("scalar-f218.ppm",p); ppm("neon-f218.ppm",q); }
        ++frames;
    }
    if(read(b,y)) return 1;
    std::printf("frames %zu vertices %zu max_position %.9g max_normal_byte %d max_visible_screen_pixel %.9g\n",frames,vertices,pos,normal,screen);
    std::printf("two_sided_normal_colour_raster %dx%d frames %zu depth_winner_pixel_diffs %zu RGB_pixel_diffs %zu max_depth_buffer_delta %.9g\n",W,H,frames,depth_winners,image_pixels,depth);
    return frames==900 ? 0:1;
}
