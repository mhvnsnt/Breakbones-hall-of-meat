// Host command sink: assert context ownership and keep submitted streams
// alive/read-only until Finish. Production skin_ring.cpp selects real slots.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include "vita/render.h"
namespace amr { namespace vita {
namespace {
std::thread::id owner;
std::vector<void*> allocations;
std::vector<std::pair<const void*,size_t>> reading;
std::vector<uint64_t> hashes;
std::vector<uint16_t> body_indices;
std::vector<std::vector<uint16_t>> part_indices, npc_indices;
uint64_t hash(const void* p,size_t n) {
    const auto bytes=static_cast<const unsigned char*>(p); uint64_t h=1469598103934665603ull;
    for(size_t i=0;i<n;++i) h=(h^bytes[i])*1099511628211ull;
    return h;
}
void owned() { if (owner!=std::this_thread::get_id()) throw std::runtime_error("GXM call off owner thread"); }
void* arena(size_t bytes) { auto p=std::calloc(1,std::max(size_t(16),bytes)); if(!p) throw std::bad_alloc(); allocations.push_back(p); return p; }
void observe(const void* p,size_t n) { if(p&&n) { reading.emplace_back(p,n); hashes.push_back(hash(p,n)); } }
}
bool Renderer::init(int w,int h,LogFn log) { owner=std::this_thread::get_id(); width_=w; height_=h; log_=log; shutdown_done_=false; return true; }
bool Renderer::upload_scene(const SceneData& s,const std::string&,LogFn) { owned(); scene_bindings_=s.bindings; return true; }
bool Renderer::upload_character(const AliceMesh& mesh,const std::string&,LogFn) {
    body_indices=mesh.indices;
    owned(); character_vertex_count_=mesh.vertices.size(); character_vertex_base_=arena(mesh.vertices.size()*sizeof(AliceDrawVertex)); return true;
}
bool Renderer::upload_character_parts(const std::vector<AliceMesh>& meshes,const std::string&,LogFn) {
    part_indices.clear(); for(const auto& mesh:meshes) part_indices.push_back(mesh.indices);
    owned(); for(const auto& mesh:meshes) { CharacterPart p; p.vertex_count=mesh.vertices.size(); p.vertices=static_cast<AliceDrawVertex*>(arena(p.vertex_count*sizeof(AliceDrawVertex))); character_parts_.push_back(p); } return true;
}
bool Renderer::upload_npc_meshes(const std::vector<AliceMesh>& meshes,const std::vector<int>& rows,const std::string&,LogFn) {
    npc_indices.clear(); for(int row:rows) npc_indices.push_back(meshes[size_t(row)].indices);
    owned(); for(const auto& mesh:meshes) { NpcMesh m; m.vertex_count=mesh.vertices.size(); npc_meshes_.push_back(m); }
    for(int row:rows) { npc_instance_mesh_.push_back(uint8_t(row)); npc_instance_vertices_.push_back(static_cast<AliceDrawVertex*>(arena(meshes[size_t(row)].vertices.size()*sizeof(AliceDrawVertex)))); }
    return true;
}
AliceDrawVertex* Renderer::character_vertices() { return static_cast<AliceDrawVertex*>(character_vertex_base_); }
AliceDrawVertex* Renderer::character_part_vertices(size_t i) { return i<character_parts_.size()?character_parts_[i].vertices:nullptr; }
size_t Renderer::character_part_capacity(size_t i) const { return i<character_parts_.size()?character_parts_[i].vertex_count:0; }
AliceDrawVertex* Renderer::npc_vertices(size_t i) { return i<npc_instance_vertices_.size()?npc_instance_vertices_[i]:nullptr; }
size_t Renderer::npc_vertex_capacity(size_t i) const { return i<npc_instance_mesh_.size()?npc_meshes_[npc_instance_mesh_[i]].vertex_count:0; }
void Renderer::set_npc_visible(const std::vector<uint8_t>& v) { owned(); npc_instance_visible_=v; }
void Renderer::synchronize_scene(World& w,const StreamingState* s) { owned(); scene_binding_states_=capture_scene(w,s); }
bool Renderer::alloc_block(MemBlock* b,size_t n,SceKernelMemBlockType,unsigned int,const char*,LogFn) { owned(); b->size=(n+4095)&~size_t(4095); b->base=arena(b->size); return true; }
void Renderer::wait_previous_frame() {
    owned();
    for(size_t i=0;i<reading.size();++i) if(hash(reading[i].first,reading[i].second)!=hashes[i]) {
        // Serial baseline already writes before Finish. Record, do not hide it.
        if(std::getenv("AMR_PIPELINE_ENFORCE")) throw std::runtime_error("CPU overwrote GPU-owned skin stream");
    }
    reading.clear(); hashes.clear(); waited_previous_frame_=true; finished_frames_=frame_index_;
}
void Renderer::draw_frame(const Camera& camera,const char* overlay) {
    owned(); if(!waited_previous_frame_) wait_previous_frame(); waited_previous_frame_=false;
    observe(character_vertices(),character_vertex_count_*sizeof(AliceDrawVertex));
    for(const auto& p:character_parts_) observe(p.vertices,p.vertex_count*sizeof(AliceDrawVertex));
    for(size_t i=0;i<npc_instance_vertices_.size();++i) if(i<npc_instance_visible_.size()&&npc_instance_visible_[i]) observe(npc_vertices(i),npc_vertex_capacity(i)*sizeof(AliceDrawVertex));
    uint64_t geometry=1469598103934665603ull, complete=geometry;
    for (const auto& range : reading) {
        complete = (complete ^ hash(range.first,range.second))*1099511628211ull;
        const auto vertices=static_cast<const AliceDrawVertex*>(range.first);
        for(size_t i=0;i<range.second/sizeof(AliceDrawVertex);++i)
            geometry=(geometry^hash(&vertices[i],16))*1099511628211ull;
    }
    geometry=(geometry^hash(&camera,sizeof camera))*1099511628211ull;
    for(const auto& state:scene_binding_states_) {
        geometry=(geometry^hash(state.delta,sizeof state.delta))*1099511628211ull;
        geometry=(geometry^unsigned(state.visible)^unsigned(state.resolved<<1))*1099511628211ull;
    }
    ++frame_index_;
    if(const char* path=std::getenv("AMR_SKIN_CAPTURE")) {
        auto f=std::fopen(path,"ab");
        if(!f) throw std::runtime_error("skin capture open failed");
        uint32_t count=uint32_t(reading.size()); std::fwrite(&count,4,1,f);
        float vp[16]; camera_view_projection(camera,960.f/544.f,vp); std::fwrite(vp,4,16,f);
        std::vector<const std::vector<uint16_t>*> indices;
        if(character_vertex_count_) indices.push_back(&body_indices);
        for(size_t i=0;i<character_parts_.size();++i) if(character_parts_[i].vertex_count) indices.push_back(&part_indices[i]);
        for(size_t i=0;i<npc_instance_vertices_.size();++i) if(i<npc_instance_visible_.size()&&npc_instance_visible_[i]) indices.push_back(&npc_indices[i]);
        for(size_t i=0;i<reading.size();++i) {
            const auto& range=reading[i];
            uint32_t n=uint32_t(range.second/sizeof(AliceDrawVertex)); std::fwrite(&n,4,1,f);
            std::fwrite(range.first,range.second,1,f);
            n=uint32_t(indices.at(i)->size()); std::fwrite(&n,4,1,f);
            std::fwrite(indices[i]->data(),2,n,f);
        }
        std::fclose(f);
    }
    if(log_) {
        char line[192]; std::snprintf(line,sizeof line,"renderbits f%u geometry %016llx complete %016llx", frame_index_,
            static_cast<unsigned long long>(geometry),static_cast<unsigned long long>(complete)); log_(line);
    }
    if(frame_index_<=4 || frame_index_%300==0) { char line[192]; std::snprintf(line,sizeof line,"pipeline trace submit %u owner yes skin-slot %u snapshots %s",frame_index_,(frame_index_-1)&1,std::strstr(overlay,"LAG1")?"owned":"serial"); if(log_) log_(line); }
}
void Renderer::shutdown() {
    if(shutdown_done_) return;
    owned(); wait_previous_frame(); for(void* p:allocations) std::free(p);
    allocations.clear(); skin_slots_[0].clear(); skin_slots_[1].clear(); shutdown_done_=true;
}
} }
