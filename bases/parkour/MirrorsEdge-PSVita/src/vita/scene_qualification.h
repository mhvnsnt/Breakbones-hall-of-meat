#pragma once
#include "vita/camera.h"
#include "vita/scene_file.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>
namespace amr { namespace vita {
struct ScenePose { float x,y,z,yaw,pitch,hfov; };
inline bool parse_scene_pose(const std::string& text, ScenePose& p) {
    std::istringstream in(text); std::string extra;
    if (!(in>>p.x>>p.y>>p.z>>p.yaw>>p.pitch>>p.hfov) || (in>>extra)) return false;
    return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z)&&
        std::isfinite(p.yaw)&&std::isfinite(p.pitch)&&std::isfinite(p.hfov)&&
        std::abs(p.pitch)<90 && p.hfov>=10 && p.hfov<=150;
}
struct SceneBounds { float lo[3], hi[3]; };
inline SceneBounds scene_draw_bounds(const SceneData& s,const SceneDraw& d) {
    SceneBounds b{{INFINITY,INFINITY,INFINITY},{-INFINITY,-INFINITY,-INFINITY}};
    for(unsigned j=0;j<d.vertex_count;++j) {
        const auto& v=s.vertices[d.first_vertex+j]; const float a[]={v.x,v.y,v.z};
        for(int k=0;k<3;++k){b.lo[k]=std::min(b.lo[k],a[k]);b.hi[k]=std::max(b.hi[k],a[k]);}
    } return b;
}
inline bool scene_bounds_visible(const SceneBounds& b,const float m[16]) {
    unsigned outside=63;
    for(int c=0;c<8;++c){
        float p[4]={c&1?b.hi[0]:b.lo[0],c&2?b.hi[1]:b.lo[1],c&4?b.hi[2]:b.lo[2],1},v[4]={};
        for(int k=0;k<4;++k)for(int j=0;j<4;++j)v[k]+=p[j]*m[j*4+k];
        unsigned bits=0;for(int k=0;k<3;++k){if(v[k]<-v[3])bits|=1u<<(2*k);if(v[k]>v[3])bits|=2u<<(2*k);}
        outside &= bits;
    }return outside==0;
}
}}
