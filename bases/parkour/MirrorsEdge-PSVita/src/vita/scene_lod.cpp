#include "core/vfs.h"
#include "vita/scene_lod.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <limits>
namespace amr { namespace vita {
namespace {
uint32_t u32(const uint8_t* p){return uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
float f32(const uint8_t* p){uint32_t u=u32(p);float f;std::memcpy(&f,&u,4);return f;}
void put(std::vector<uint8_t>& b,uint32_t u){for(int k=0;k<4;++k)b.push_back(uint8_t(u>>(k*8)));}
void pf(std::vector<uint8_t>& b,float f){uint32_t u;std::memcpy(&u,&f,4);put(b,u);}
bool fail(std::string* e,const char* s){if(e)*e=s;return false;}
}
bool SceneLodOptions::set(const std::string& key,const std::string& value) {
    if(key=="lod"){if(value!="0"&&value!="1")return false;enabled=value=="1";return true;}
    if(key=="lod_index_cdram") {
        if(value!="0"&&value!="1")return false;
        index_cdram=value=="1";
        return true;
    }
    if(key=="lod_merge"||key=="lod_index16") {
        if(value!="0"&&value!="1")return false;
        (key=="lod_merge"?merge:index16)=value=="1";return true;
    }
    if(key!="lod_bias"&&key!="lod_merge_extent")return false;
    char* end=nullptr;float b=std::strtof(value.c_str(),&end);
    if(end==value.c_str()||*end||!std::isfinite(b))return false;
    if(key=="lod_merge_extent"){if(b<0||b>1000000)return false;merge_extent=b;}
    else {if(b< -8||b>8)return false;bias=b;}return true;
}
bool compact_scene_lods(const SceneLods& s, const std::vector<SceneDraw>& draws,
                        std::vector<SceneLodCluster>& clusters, std::vector<uint16_t>& words,
                        std::string* error) {
    // Compare each entire list, including winding and order. The draw owns the base.
    std::map<std::vector<uint16_t>, uint32_t> ranges;
    clusters = s.clusters;
    words.clear();
    for (auto& c : clusters) {
        if (c.draw >= draws.size()) return fail(error, "invalid LOD draw");
        const auto& d = draws[c.draw];
        for (int l = 0; l < 3; ++l) {
            if (c.count[l] % 3 || uint64_t(c.first[l])+c.count[l] > s.indices.size())
                return fail(error, "invalid LOD range");
            std::vector<uint16_t> key;
            key.reserve(c.count[l]);
            for (unsigned j = 0; j < c.count[l]; ++j) {
                uint32_t v = s.indices[c.first[l]+j] - d.first_vertex;
                if (v >= d.vertex_count || v > UINT16_MAX) return fail(error, "LOD exceeds draw window");
                key.push_back(uint16_t(v));
            }
            auto entry = ranges.emplace(std::move(key), uint32_t(words.size()));
            if (entry.second) {
                const auto& range = entry.first->first;
                words.insert(words.end(), range.begin(), range.end());
            }
            c.first[l] = entry.first->second;
        }
    }
    return true;
}

bool write_scene_lods(const std::string& path,const std::string& vsc,const SceneLods& s,std::string* error,
                      const std::vector<SceneDraw>* draws){
    std::vector<SceneLodCluster> compact;
    std::vector<uint16_t> words;
    if (!s.relative.empty()) return fail(error, "write requires absolute LODs");
    if (draws && !compact_scene_lods(s, *draws, compact, words, error)) return false;
    uint64_t bytes;Sha256Digest hash;if(!sha256_file(vsc,&bytes,&hash))return fail(error,"cannot hash source VSC");
    std::vector<uint8_t> b={'V','S','L',uint8_t(draws?'2':'1')};put(b,draws?2:1);b.insert(b.end(),hash.begin(),hash.end());
    put(b,uint32_t(s.levels.size()));put(b,uint32_t(s.groups.size()));put(b,uint32_t(s.clusters.size()));put(b,uint32_t(draws?words.size():s.indices.size()));
    for(auto& l:s.levels){put(b,uint32_t(l.size()));b.insert(b.end(),l.begin(),l.end());}
    for(auto g:s.groups)put(b,g);
    for(auto& c:draws?compact:s.clusters){put(b,c.draw);put(b,c.group);put(b,c.level);for(float f:c.bounds.lo)pf(b,f);for(float f:c.bounds.hi)pf(b,f);
        for(int k=0;k<3;++k){put(b,c.first[k]);put(b,c.count[k]);pf(b,c.error[k]);}}
    if (draws) for (auto v : words) {
        b.push_back(uint8_t(v));
        b.push_back(uint8_t(v >> 8));
    } else for(auto i:s.indices)put(b,i);
    FILE* f=std::fopen(path.c_str(),"wb");if(!f)return fail(error,"cannot write LOD sidecar");
    bool ok=std::fwrite(b.data(),1,b.size(),f)==b.size();ok=std::fclose(f)==0&&ok;return ok||fail(error,"short LOD write");
}
bool load_scene_lods(const std::string& path,const std::string& vsc,const SceneData& scene,SceneLods* out,std::string* error,
                     bool full_verify,SceneFallback fallback) try {
    constexpr size_t kReadBytes = 256 * 1024;
    std::vector<char> buffer(kReadBytes); // File closes before its backing buffer.
    struct FileClose { FILE* f=nullptr; ~FileClose(){ if(f) std::fclose(f); } } fc{amr::vfs::open_stdio(path.c_str())};
    if(!fc.f)return fail(error,"lod 1 requires a VSL sidecar");
    std::setvbuf(fc.f,buffer.data(),_IOFBF,buffer.size());
    if(std::fseek(fc.f,0,SEEK_END))return fail(error,"cannot seek sidecar");
    long n=std::ftell(fc.f);
    if(std::fseek(fc.f,0,SEEK_SET))return fail(error,"cannot rewind sidecar");
    if(n<56||n>512*1024*1024)return fail(error,"invalid sidecar size");
    const size_t file_size=size_t(n);
    uint8_t hdr[56]={};
    uint64_t bytes;Sha256Digest hash;
    if(std::fread(hdr,1,56,fc.f)!=56||((std::memcmp(hdr,"VSL1",4)||u32(hdr+4)!=1) &&
       (std::memcmp(hdr,"VSL2",4)||u32(hdr+4)!=2))||
       (full_verify && (!sha256_file(vsc,&bytes,&hash)||std::memcmp(hdr+8,hash.data(),32))))return fail(error,"sidecar version/source digest mismatch");
    // Read last and kept for the whole zone: the vertices keep the heap's holes.
    if (fallback == SceneFallback::Block) fallback = SceneFallback::Reserve;
    const bool relative = hdr[3] == '2';
    SceneLods s;s.indices=SceneArray<uint32_t>(SceneAllocator<uint32_t>(fallback));
    s.relative=SceneArray<uint16_t>(SceneAllocator<uint16_t>(fallback));
    s.file_bytes=file_size;size_t at=56;
    uint32_t nl=u32(hdr+40),ng=u32(hdr+44),nc=u32(hdr+48),ni=u32(hdr+52);
    if(nl>4096||ng>scene.indices.size()/3||nc>scene.indices.size()/3||ni>scene.indices.size()*3ull)return fail(error,"sidecar counts exceed source bounds");
    for(uint32_t i=0;i<nl;++i){
        if(at+4>file_size)return fail(error,"truncated level");
        uint8_t lbuf[4]={};if(std::fread(lbuf,1,4,fc.f)!=4)return fail(error,"truncated level");
        uint32_t len=u32(lbuf);at+=4;
        if(!len||len>1024||at+len>file_size)return fail(error,"invalid level");
        std::string level(len,'\0');if(std::fread(&level[0],1,len,fc.f)!=len)return fail(error,"invalid level");
        s.levels.push_back(std::move(level));at+=len;
    }
    if(uint64_t(at)+ng*4ull+nc*72ull+ni*(relative?2ull:4ull)!=file_size)return fail(error,"sidecar tables truncated/trailing");
    auto read_words = [&](auto& words, size_t count) {
        words.resize(count);
        for (size_t done = 0; done < count;) {
            const size_t batch = std::min(count - done, kReadBytes / sizeof(words[0]));
            if (std::fread(words.data() + done, sizeof(words[0]), batch, fc.f) != batch)
                return false;
            done += batch;
        }
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
        for (auto& word : words) {
            const auto* p = reinterpret_cast<const uint8_t*>(&word);
            if constexpr (sizeof(word) == 2) word = uint16_t(p[0] | p[1]<<8);
            else word = u32(p);
        }
#endif
        return true;
    };
    if (!read_words(s.groups, ng)) return fail(error,"truncated groups");
    for (auto draw : s.groups)
        if (draw >= scene.draws.size()) return fail(error,"group draw invalid");
    s.clusters.reserve(nc);
    std::vector<uint8_t> chunk(kReadBytes);
    std::vector<uint64_t> counts(scene.draws.size(),0);
    for(uint32_t done=0;done<nc;){
        const uint32_t batch=std::min<uint32_t>(nc-done,kReadBytes/72);
        if(std::fread(chunk.data(),1,size_t(batch)*72u,fc.f)!=size_t(batch)*72u)return fail(error,"sidecar tables truncated/trailing");
        for(uint32_t j=0;j<batch;++j){const uint8_t*p=chunk.data()+size_t(j)*72u;SceneLodCluster c;c.draw=u32(p);c.group=u32(p+4);c.level=u32(p+8);
            if(c.draw>=scene.draws.size()||c.group>=ng||c.level>=nl)return fail(error,"cluster reference invalid");
            for(int k=0;k<3;++k){c.bounds.lo[k]=f32(p+12+k*4);c.bounds.hi[k]=f32(p+24+k*4);if(!std::isfinite(c.bounds.lo[k])||!std::isfinite(c.bounds.hi[k])||c.bounds.lo[k]>c.bounds.hi[k])return fail(error,"cluster bounds invalid");}
            for(int k=0;k<3;++k){c.first[k]=u32(p+36+12*k);c.count[k]=u32(p+40+12*k);c.error[k]=f32(p+44+12*k);
                if(c.count[k]%3||uint64_t(c.first[k])+c.count[k]>ni||!std::isfinite(c.error[k])||c.error[k]<0||c.count[k]>c.count[0])return fail(error,"cluster LOD range invalid");}
            if(!c.count[0]||c.error[0]!=0||c.count[2]>c.count[1]||c.error[2]<c.error[1])return fail(error,"empty/nonexact LOD0");
            counts[c.draw]+=c.count[0];if(counts[c.draw]>scene.draws[c.draw].index_count)return fail(error,"duplicate LOD0 coverage");s.clusters.push_back(c);}
        done+=batch;
    }
    if (!(relative ? read_words(s.relative, ni) : read_words(s.indices, ni))) return fail(error,"truncated indices");
    for (auto v : s.indices)
        if (v >= scene.vertices.size()) return fail(error,"LOD index invalid");
    std::fclose(fc.f);fc.f=nullptr;
    chunk.clear();chunk.shrink_to_fit();
    for (size_t d = 0; d < scene.draws.size(); ++d)
        if (counts[d] != scene.draws[d].index_count) return fail(error,"LOD0 source coverage mismatch");
    // Qualification keeps the original absolute representation. The renderer
    // uses the compact lists directly, even when two draws share one range.
    if (relative && full_verify) {
        for (auto& c : s.clusters) {
            const auto& d = scene.draws[c.draw];
            for (unsigned l = 0; l < 3; ++l) {
                const uint32_t first = c.first[l];
                c.first[l] = uint32_t(s.indices.size());
                for (unsigned j = 0; j < c.count[l]; ++j) {
                    const auto v = s.relative[first+j];
                    if (v >= d.vertex_count) return fail(error, "LOD index outside draw");
                    s.indices.push_back(d.first_vertex+v);
                }
            }
        }
        s.relative.clear();
        s.relative.shrink_to_fit();
    }
    // Check ownership in a single pass even in live mode. A globally valid
    // vertex outside its draw could overflow a local 16-bit index window.
    for (const auto& c : s.clusters) {
        const auto d = c.draw;
        const auto& dr = scene.draws[d];
        const auto&rep=scene.draws[s.groups[c.group]];
        auto tex=[&](int lm){return lm<0?-1:scene.lightmaps[size_t(lm)].texture_index;};
        const auto* m=dr.material_index<0?nullptr:&scene.materials[size_t(dr.material_index)];
        const auto* r=rep.material_index<0?nullptr:&scene.materials[size_t(rep.material_index)];
        if ((scene.flags & kSceneDistinctMaterials) && dr.material_index != rep.material_index)
            return fail(error, "far merge changes material identity");
        if((m?m->texture_index:-1)!=(r?r->texture_index:-1)||(m?m->flags:0)!=(r?r->flags:0)||dr.binding_index!=rep.binding_index||tex(dr.lightmap_index)!=tex(rep.lightmap_index)||scene_draw_channels(dr,~0u)!=scene_draw_channels(rep,~0u))return fail(error,"unsafe far merge state");
        for(int l=0;l<3;++l)for(uint32_t j=0;j<c.count[l];++j){const auto at = c.first[l]+j;
            uint32_t vi=s.relative.empty()?s.indices[at]:dr.first_vertex+s.relative[at];
            if(vi>=scene.vertices.size()||vi<dr.first_vertex||vi>=uint64_t(dr.first_vertex)+dr.vertex_count)return fail(error,"LOD crosses vertex/chart ownership");
            if (!full_verify) continue;
            const auto&v=scene.vertices[vi];float p[]={v.x,v.y,v.z};for(int k=0;k<3;++k)if(!std::isfinite(p[k])||p[k]<c.bounds.lo[k]||p[k]>c.bounds.hi[k])return fail(error,"nonconservative cluster bounds");}
        if(scene_draw_moves(dr) || (m&&(m->flags&(kMaterialTranslucent|kMaterialAdditive|kMaterialModulate)))) {
            if(s.groups[c.group]!=d)return fail(error,"bound/blended merge changed ownership");
            auto same = [&](const auto& words, int l) {
                return std::equal(words.begin()+c.first[0], words.begin()+c.first[0]+c.count[0],
                                  words.begin()+c.first[l]);
            };
            for (int l=1; l<3; ++l)
                if (c.count[l]!=c.count[0] || !(s.relative.empty()?same(s.indices,l):same(s.relative,l)))
                    return fail(error,"blended/bound LOD changed");
        }
    }
    // Only qualification and offline tools need the per-draw triangle proof.
    if (full_verify) for (size_t d=0; d<scene.draws.size(); ++d) {
        const auto& dr=scene.draws[d];
        std::vector<std::array<uint32_t,3>> a,btris;
        a.reserve(dr.index_count/3);
        btris.reserve(dr.index_count/3);
        for(uint32_t j=0;j<dr.index_count;j+=3){std::array<uint32_t,3> t;for(int k=0;k<3;++k)t[k]=dr.first_vertex+scene.indices[dr.first_index+j+k];a.push_back(t);}
        for(const auto& c:s.clusters)if(c.draw==d){
            for(uint32_t j=0;j<c.count[0];j+=3)btris.push_back({s.indices[c.first[0]+j],s.indices[c.first[0]+j+1],s.indices[c.first[0]+j+2]});}
        std::sort(a.begin(),a.end());std::sort(btris.begin(),btris.end());if(a!=btris)return fail(error,"LOD0 triangles changed");}
    for(auto g:s.groups){const auto& d=scene.draws[g];
        const uint32_t flags=d.material_index<0?0:scene.materials[size_t(d.material_index)].flags;
        s.exact_groups.push_back(scene_draw_moves(d) || (flags&(kMaterialTranslucent|kMaterialAdditive|kMaterialModulate)));
    }
    *out=std::move(s);return true;
} catch(const std::bad_alloc&) {
    SceneStorage::describe_failure(error);
    return false;
}
namespace {
int choose_projected(const SceneLodCluster& c,const Camera& cam,float focal2,float limit2,int previous) {
    float distance2=0;
    const float p[]={cam.x,cam.y,cam.z};
    for(int k=0;k<3;++k){float d=std::max({c.bounds.lo[k]-p[k],p[k]-c.bounds.hi[k],0.f});distance2+=d*d;}
    if(distance2<cam.znear*cam.znear)return 0;
    int choice=0;
    for(int l=1;l<3;++l){float threshold2=limit2;if(previous>=0)threshold2*=l>previous?.64f:1.44f;
        if(c.error[l]*c.error[l]*focal2<=distance2*threshold2)choice=l;}
    return choice;
}
}
int scene_lod_choice(const SceneLodCluster& c,const Camera& cam,float width,float bias,int previous,float aspect){
    float focal=width/(2*std::tan(cam.fov_y*.5f)*aspect),limit=std::exp2(bias);
    return choose_projected(c,cam,focal*focal,limit*limit,previous);
}
bool scene_lod_plan(const SceneLods& s,const std::vector<SceneDraw>& source,const Camera& cam,float width,float aspect,float bias,
                    std::vector<int>* selected,std::vector<SceneDraw>* draws,std::vector<uint32_t>* indices,std::vector<float>* centers,const std::vector<float>* source_centroids,bool force_rebuild,const SceneLodOptions* options){
    float m[16];camera_view_projection(cam,aspect,m);
    float planes[6][4];for(int k=0;k<3;++k)for(int side=0;side<2;++side)for(int j=0;j<4;++j)
        planes[k*2+side][j]=m[j*4+3]+(side?-1.f:1.f)*m[j*4+k];
    auto visible=[&](const SceneBounds& b){
        for(const auto& p:planes){float d=p[3];for(int k=0;k<3;++k)d+=p[k]*(p[k]>=0?b.hi[k]:b.lo[k]);if(d<0)return false;}return true;
    };
    const float focal=width/(2*std::tan(cam.fov_y*.5f)*aspect),limit=std::exp2(bias);
    bool changed=force_rebuild;
    if(selected->size()!=s.clusters.size()){selected->assign(s.clusters.size(),-2);changed=true;}
    for(size_t i=0;i<s.clusters.size();++i){const auto&c=s.clusters[i];const auto&d=source[c.draw];int prev=(*selected)[i];
        int l=scene_draw_moves(d)?0:!visible(c.bounds)?-1:choose_projected(c,cam,focal*focal,limit*limit,prev);
        if(l!=prev){changed=true;(*selected)[i]=l;}}
    if(!changed)return false;
    auto triangle = [&](const SceneLodCluster& c, uint32_t at) {
        std::array<uint32_t,3> t;
        for (int k=0; k<3; ++k)
            t[k] = s.relative.empty() ? s.indices[at+k] : source[c.draw].first_vertex+s.relative[at+k];
        return t;
    };
    draws->clear();indices->clear();centers->clear();
    const SceneLodOptions defaults;
    const auto& opt=options?*options:defaults;
    // Stable cluster order within each material; blends/bindings keep their source group.
    std::vector<std::vector<size_t>> buckets(s.groups.size());
    for(size_t i=0;i<s.clusters.size();++i)if((*selected)[i]>=0)buckets[s.clusters[i].group].push_back(i);
    for(size_t g=0;g<s.groups.size();++g){
        SceneDraw d=source[s.groups[g]];d.index_count=0;
        SceneBounds bounds{};float center[3]={};size_t n=0;
        uint32_t low=0,high=0;
        // Blends and bound objects must retain the original centroid and ordering.
        const bool exact=g<s.exact_groups.size() && s.exact_groups[g];
        auto flush=[&](){
            if(!d.index_count)return;
            d.first_vertex=opt.index16?low:0;
            if(opt.index16)for(uint32_t j=0;j<d.index_count;++j)(*indices)[d.first_index+j]-=low;
            draws->push_back(d);
            for(int k=0;k<3;++k)centers->push_back(source_centroids?source_centroids->at(size_t(s.groups[g])*3+k):center[k]/float(n));
            d.index_count=0;n=0;for(float& v:center)v=0;
        };
        if(opt.index16 && opt.merge && !exact && opt.merge_extent==0) {
            // Cover triangle vertex intervals with the fewest 64K windows. The
            // lowest remaining vertex forces a window starting no later than it;
            // taking its full right reach cannot hurt any later window. Keep
            // cluster/triangle order inside each window (spatial cook order).
            struct Triangle { size_t cluster; uint32_t offset, low, high; };
            std::vector<Triangle> pending;
            for(size_t i:buckets[g]) {
                const auto& c=s.clusters[i];int l=(*selected)[i];
                for(uint32_t j=0;j<c.count[l];j+=3) {
                    const auto t=triangle(c,c.first[l]+j);
                    pending.push_back({i,c.first[l]+j,std::min({t[0],t[1],t[2]}),std::max({t[0],t[1],t[2]})});
                }
            }
            while(!pending.empty()) {
                uint32_t start=std::min_element(pending.begin(),pending.end(),
                    [](const Triangle& a,const Triangle& b){return a.low<b.low;})->low;
                std::vector<Triangle> remaining;
                for(const auto& t:pending) {
                    if(uint64_t(t.high)-start>65535) { remaining.push_back(t);continue; }
                    const auto& c=s.clusters[t.cluster];
                    if(!d.index_count){d.first_index=uint32_t(indices->size());low=start;high=t.high;}
                    const auto v=triangle(c,t.offset);indices->insert(indices->end(),v.begin(),v.end());d.index_count+=3;
                    for(int k=0;k<3;++k)center[k]+=(c.bounds.lo[k]+c.bounds.hi[k])*.5f;
                    ++n;
                }
                flush();pending.swap(remaining);
            }
            continue;
        }
        for(size_t i:buckets[g]){
            const auto&c=s.clusters[i];int l=(*selected)[i];
            // No-merge emits a cluster draw; splitting never changes selected geometry.
            if(!opt.merge && !exact)flush();
            if(d.index_count && !exact && opt.merge_extent>0){
                bool fits=true;for(int k=0;k<3;++k)
                    if(std::max(bounds.hi[k],c.bounds.hi[k])-std::min(bounds.lo[k],c.bounds.lo[k])>opt.merge_extent)fits=false;
                if(!fits)flush();
            }
            for(uint32_t j=0;j<c.count[l];j+=3){
                const auto t=triangle(c,c.first[l]+j);
                uint32_t a=std::min({t[0],t[1],t[2]}),b=std::max({t[0],t[1],t[2]});
                if(opt.index16 && d.index_count && uint64_t(std::max(high,b))-std::min(low,a)>65535)flush();
                if(!d.index_count){d.first_index=uint32_t(indices->size());low=a;high=b;bounds=c.bounds;}
                else {low=std::min(low,a);high=std::max(high,b);}
                indices->insert(indices->end(),t.begin(),t.end());d.index_count+=3;
                for(int k=0;k<3;++k)center[k]+=(c.bounds.lo[k]+c.bounds.hi[k])*.5f;
                ++n;
            }
            if(d.index_count){for(int k=0;k<3;++k){bounds.lo[k]=std::min(bounds.lo[k],c.bounds.lo[k]);bounds.hi[k]=std::max(bounds.hi[k],c.bounds.hi[k]);}}
        }
        flush();
    }
    return true;
}
}}
