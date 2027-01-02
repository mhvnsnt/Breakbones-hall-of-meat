#include "vita/scene_batch.h"
#include <array>
#include <map>
#include <cmath>
#include <limits>
#include <cstring>
#include "core/mesh.h"
namespace amr { namespace vita {
bool batch_lit_scene(const SceneData& input, SceneData* output,
                     std::vector<SceneLightScale>* scales, std::string* error) {
    if (!output || output == &input) return false;
    SceneData result;
    result.flags=input.flags; result.bindings=input.bindings;
    result.materials=input.materials;result.textures=input.textures;result.lightmaps=input.lightmaps;
    for(int k=0;k<3;++k){result.bounds_min[k]=input.bounds_min[k];result.bounds_max[k]=input.bounds_max[k];}
    using Key=std::array<int64_t,7>;
    struct Group { SceneDraw draw; std::vector<const SceneDraw*> source; uint32_t vertices=0; };
    std::map<Key,size_t> keys;std::vector<Group> groups;
    for(size_t di=0;di<input.draws.size();++di) {
        const auto& d=input.draws[di];
        if (uint64_t(d.first_vertex)+d.vertex_count>input.vertices.size() ||
            uint64_t(d.first_index)+d.index_count>input.indices.size() || d.vertex_count>65535 ||
            d.material_index < -1 || d.material_index>=int64_t(input.materials.size()) ||
            d.lightmap_index < -1 || d.lightmap_index>=int64_t(input.lightmaps.size())) {
            if(error)*error="invalid scene draw for batching";return false;
        }
        const auto* m=d.material_index<0?nullptr:&input.materials[size_t(d.material_index)];
        const auto* lm=d.lightmap_index<0?nullptr:&input.lightmaps[size_t(d.lightmap_index)];
        const uint32_t flags=m?m->flags:0;
        // Blending is distance sorted per original draw; merging it would
        // change the centroid and hence alpha/modulate ordering.
        const bool blended=flags&(kMaterialTranslucent|kMaterialAdditive|kMaterialModulate);
        const int material_key = (input.flags & kSceneDistinctMaterials) ? d.material_index : m ? m->texture_index : -1;
        Key key={material_key,int64_t(flags),int64_t(d.flags),d.binding_index,
                 lm?lm->texture_index:-1,lm?lm->directional_texture_index:-1,
                 blended?int64_t(di)+1:0};
        auto found=keys.find(key);
        size_t gi=found==keys.end()?groups.size():found->second;
        if(gi==groups.size() || uint64_t(groups[gi].vertices)+d.vertex_count>65535) {
            gi=groups.size();groups.push_back({d,{},0});keys[key]=gi;
        }
        groups[gi].source.push_back(&d);groups[gi].vertices+=d.vertex_count;
    }
    std::vector<SceneLightScale> values;
    if(scales)values.reserve(input.vertices.size());
    for(auto& group:groups) {
        auto d=group.draw;d.first_vertex=uint32_t(result.vertices.size());
        d.first_index=uint32_t(result.indices.size());d.vertex_count=group.vertices;d.index_count=0;
        uint32_t base=0;
        for(const auto* src:group.source) {
            SceneLightScale scale;
            if(src->lightmap_index>=0) {
                const auto& lm=input.lightmaps[size_t(src->lightmap_index)];
                for(int k=0;k<3;++k) {
                    scale.color[k]=lm.color_scale[k];
                    if(lm.directional_texture_index>=0)scale.direction[k]=lm.directional_scale[k]/3.0f;
                }
            }
            for(int k=0;k<3;++k)if(!std::isfinite(scale.color[k])||!std::isfinite(scale.direction[k])) {
                if(error)*error="nonfinite lightmap scale";return false;
            }
            result.vertices.insert(result.vertices.end(),input.vertices.begin()+src->first_vertex,
                                    input.vertices.begin()+src->first_vertex+src->vertex_count);
            if(scales)values.insert(values.end(),src->vertex_count,scale);
            for(uint32_t j=0;j<src->index_count;++j) {
                const uint32_t index=input.indices[src->first_index+j];
                if(index>=src->vertex_count){if(error)*error="invalid local batching index";return false;}
                result.indices.push_back(uint16_t(base+index));
            }
            base+=src->vertex_count;d.index_count+=src->index_count;
        }
        result.draws.push_back(d);
    }
    *output=std::move(result);if(scales)*scales=std::move(values);return true;
}
void irradiance_vertex_uv(const SceneVertex& v,float* u,float* w) {
    const auto* bytes=reinterpret_cast<const uint8_t*>(&v);
    std::memcpy(u,bytes+16,4);std::memcpy(w,bytes+20,4);
}
bool batch_irradiance_scene(SceneData input,SceneData* output,std::string* error,bool preserve_draws) {
    auto fail=[&](const char* why){if(error)*error=why;return false;};
    if (!output) return fail("missing irradiance output");
    if(!(input.flags & kSceneBakedIrradiance) || (input.flags & kSceneGpuIrradianceUv))
        return fail("renderer requires a --bake-irradiance scene (unmapped UV2)");
    std::vector<bool> visited(input.vertices.size(),false);
    for(const auto& draw:input.draws) {
        if(uint64_t(draw.first_vertex)+draw.vertex_count>input.vertices.size())return fail("irradiance draw outside vertices");
        if (draw.material_index < -1 || draw.material_index >= int64_t(input.materials.size()))
            return fail("irradiance material index invalid");
        const bool vertex_light = draw.material_index >= 0 &&
            (input.materials[size_t(draw.material_index)].flags & kMaterialVertexLight);
        const auto* surface = draw.material_index < 0 ? nullptr : input.materials[size_t(draw.material_index)].surface.get();
        const bool water = surface && surface->water;
        if (water && (vertex_light || draw.lightmap_index >= 0)) return fail("water needs both UV pairs");
        if (vertex_light && draw.lightmap_index >= 0) return fail("mixed vertex and atlas lighting");
        const SceneLightmap* lm=nullptr;
        if(draw.lightmap_index>=0) {
            if(size_t(draw.lightmap_index)>=input.lightmaps.size())return fail("irradiance lightmap index invalid");
            lm=&input.lightmaps[size_t(draw.lightmap_index)];
            if(!(lm->flags&2) || lm->directional_texture_index>=0)return fail("scene mixes baked and coefficient lightmaps");
            for(int k=0;k<2;++k)if(!std::isfinite(lm->uv_scale[k])||!std::isfinite(lm->uv_bias[k]))return fail("nonfinite irradiance UV transform");
        }
        for(uint32_t j=0;j<draw.vertex_count;++j) {
            const size_t i=size_t(draw.first_vertex)+j;
            if(visited[i])return fail("irradiance draws share vertex ownership");visited[i]=true;
            // Water keeps its packed normal and half-precision UV1 at bytes 16..23.
            if (vertex_light || water) continue;
            const auto& source=input.vertices[i];float u=half_to_float(source.u2),v=half_to_float(source.v2);
            if(lm){u=u*lm->uv_scale[0]+lm->uv_bias[0];v=v*lm->uv_scale[1]+lm->uv_bias[1];}
            if(!std::isfinite(u)||!std::isfinite(v))return fail("nonfinite irradiance UV");
            auto* bytes=reinterpret_cast<uint8_t*>(&input.vertices[i]);
            std::memcpy(bytes+16,&u,4);std::memcpy(bytes+20,&v,4);
        }
    }
    input.flags|=kSceneGpuIrradianceUv;
    if(preserve_draws){*output=std::move(input);return true;}
    return batch_lit_scene(input,output,nullptr,error);
}

}}
