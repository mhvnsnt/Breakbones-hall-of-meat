#pragma once
// Host-only seam/chart-preserving quadric LOD cook. No vertex payload changes.
#include "vita/scene_lod.h"
#include "core/mesh.h"
#include "../third_party/meshoptimizer/meshoptimizer.h"
#include <map>
#include <tuple>

namespace amr::vita {

// The single-scene tool has no external seams. A chunk also locks vertices
// shared with draws in any other level that can be present at the same time.
struct LodTotals {
    uint64_t triangles[3]{};
    float errors[3]{};
};

inline LodTotals cook_scene_lods(const SceneData& scene, const std::vector<uint32_t>& levels,
                                float cell_size, SceneLods& s,
                                const std::vector<uint8_t>& seams = {}) {
    LodTotals result;
    // Offline merge keys use final atlas page identity; UV affines stay per vertex.
    using Group=std::tuple<int,int,int,int,int,uint32_t>;
    std::map<Group,uint32_t> groups;
    auto& totals = result.triangles;
    auto& maxerror = result.errors;
    // A material/chart border may be duplicated in different source draws.
    // Lock every coincident cross-draw point so independent cooks cannot crack it.
    // A decal lies on a surface, it does not continue it: its corners lock nothing.
    std::map<std::array<float,3>,int64_t> position_owner;
    for(size_t di=0;di<scene.draws.size();++di){const auto&d=scene.draws[di];if(d.flags&kSceneDecal)continue;for(unsigned j=0;j<d.vertex_count;++j){const auto&v=scene.vertices[d.first_vertex+j];auto key=std::array<float,3>{v.x,v.y,v.z};auto f=position_owner.find(key);if(f==position_owner.end())position_owner[key]=int64_t(di);else if(f->second!=int64_t(di))f->second=-1;}}

    for(size_t di=0;di<scene.draws.size();++di){const auto&d=scene.draws[di];auto*m=d.material_index<0?nullptr:&scene.materials[d.material_index];unsigned flags=m?m->flags:0;
        bool exact=scene_draw_moves(d)||(flags&(kMaterialTranslucent|kMaterialAdditive|kMaterialModulate));
        using Cell=std::tuple<uint32_t,int,int,int>;
        std::map<Cell,std::vector<unsigned>> cells;
        for(unsigned j=0;j<d.index_count;j+=3){float p[3]={};for(int k=0;k<3;++k){auto&v=scene.vertices[d.first_vertex+scene.indices[d.first_index+j+k]];p[0]+=v.x/3;p[1]+=v.y/3;p[2]+=v.z/3;}
            // Exact blended/bound draws keep one original boundary and centroid.
            Cell key{levels[(d.first_index+j)/3],exact?0:int(std::floor(p[0]/cell_size)),exact?0:int(std::floor(p[1]/cell_size)),exact?0:int(std::floor(p[2]/cell_size))};
            auto&v=cells[key];for(int k=0;k<3;++k)v.push_back(scene.indices[d.first_index+j+k]);}
        // Lock only artificial cell boundaries, plus actual cross-draw borders.
        // Original open borders can collapse along their topology under QEM;
        // locking every foliage-card edge needlessly prevented useful LOD2s.
        std::vector<unsigned char> lock(d.vertex_count,0);
        std::map<std::array<float,3>,int> cell_owner;int cell_id=0;
        for(const auto& entry:cells){for(auto vi:entry.second){const auto&v=scene.vertices[d.first_vertex+vi];auto key=std::array<float,3>{v.x,v.y,v.z};auto f=cell_owner.find(key);if(f==cell_owner.end())cell_owner[key]=cell_id;else if(f->second!=cell_id)f->second=-1;}++cell_id;}
        for(unsigned j=0;j<d.vertex_count;++j){const auto&v=scene.vertices[d.first_vertex+j];auto key=std::array<float,3>{v.x,v.y,v.z};auto cell=cell_owner.find(key);if((!seams.empty() && seams.at(d.first_vertex+j)) || (!(d.flags&kSceneDecal) && position_owner.at(key)<0) || (cell!=cell_owner.end() && cell->second<0))lock[j]=1;}
        float extent=0;auto bounds=scene_draw_bounds(scene,d);for(int k=0;k<3;++k)extent=std::max(extent,bounds.hi[k]-bounds.lo[k]);
        std::vector<float> attributes(d.vertex_count*4);
        for(unsigned i=0;i<d.vertex_count;++i){auto&v=scene.vertices[d.first_vertex+i];attributes[i*4]=half_to_float(v.u);attributes[i*4+1]=half_to_float(v.v);attributes[i*4+2]=half_to_float(v.u2);attributes[i*4+3]=half_to_float(v.v2);}
        for(auto&entry:cells){auto&src=entry.second;SceneLodCluster c;c.draw=uint32_t(di);c.level=std::get<0>(entry.first);
            int page=d.lightmap_index<0?-1:scene.lightmaps[d.lightmap_index].texture_index;
            const int material_key = (scene.flags & kSceneDistinctMaterials) ? d.material_index : m ? m->texture_index : -1;
            Group key{material_key,int(flags),page,d.binding_index,exact?int(di)+1:0,scene_draw_channels(d,~0u)};
            auto found=groups.find(key);if(found==groups.end()){c.group=uint32_t(s.groups.size());s.groups.push_back(uint32_t(di));groups[key]=c.group;}else c.group=found->second;
            c.bounds={{INFINITY,INFINITY,INFINITY},{-INFINITY,-INFINITY,-INFINITY}};
            for(unsigned index:src){auto&v=scene.vertices[d.first_vertex+index];float a[]={v.x,v.y,v.z};for(int k=0;k<3;++k){c.bounds.lo[k]=std::min(c.bounds.lo[k],a[k]);c.bounds.hi[k]=std::max(c.bounds.hi[k],a[k]);}}
            for(int l=0;l<3;++l){std::vector<unsigned> output(src.size());size_t count=src.size();float err=0;
                if(l&&!exact&&src.size()>12){const float weights[]={1,1,1,1};
                    count=meshopt_simplifyWithAttributes(output.data(),src.data(),src.size(),&scene.vertices[d.first_vertex].x,d.vertex_count,sizeof(SceneVertex),attributes.data(),4*sizeof(float),weights,4,lock.data(),
                        size_t(src.size()*(l==1?.5:.20))/3*3,1.f,0,&err);
                }else output=src;
                if(count==0) { output=src;count=src.size();err=0; }
                if(l==2 && count>c.count[1]) { output.clear();for(uint32_t j=0;j<c.count[1];++j)output.push_back(s.indices[c.first[1]+j]-d.first_vertex);count=output.size();err=0; }
                c.first[l]=uint32_t(s.indices.size());c.count[l]=uint32_t(count);
                // meshopt normalizes positions against the WHOLE draw, not this cell.
                c.error[l]=err*extent;if(l==2)c.error[l]=std::max(c.error[l],c.error[1]);
                for(size_t i=0;i<count;++i)s.indices.push_back(d.first_vertex+output[i]);totals[l]+=count/3;maxerror[l]=std::max(maxerror[l],c.error[l]);}
            s.clusters.push_back(c);}
    }
    return result;
}

} // namespace amr::vita
