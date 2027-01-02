#include "core/cache_hash.h"
#include "core/collision.h"
#include "core/collision_cook.h"
#include "core/linker.h"
#include "pkg_builder.h"
#include "test.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include "core/lz_block.h"
using namespace amr;
namespace {
struct File {
    std::string path;
    File() { char p[]="/tmp/amr-be-unit-XXXXXX"; int fd=mkstemp(p); if(fd>=0) close(fd); path=p; }
    ~File() { std::remove(path.c_str()); }
    std::vector<uint8_t> read() {
        auto* f=std::fopen(path.c_str(),"rb"); std::fseek(f,0,SEEK_END); long n=std::ftell(f);
        std::rewind(f); std::vector<uint8_t> b(n); std::fread(b.data(),1,b.size(),f); std::fclose(f); return b;
    }
    void write(const std::vector<uint8_t>& b) {
        auto* f=std::fopen(path.c_str(),"wb"); std::fwrite(b.data(),1,b.size(),f); std::fclose(f);
    }
};
std::vector<uint8_t> key{1,2,3,4};
void fill(CollisionGeometry& g) {
    for(int i=0;i<35;++i) g.add_box(Vec3{float(i*10),float(i%3),0},Vec3{2,2,2});
    g.add_triangle(Vec3{-0.0f,0,5},Vec3{1,0,5},Vec3{0,1,5},nullptr,nullptr,CollisionSource::Synthetic,false,true);
    g.finalize(); g.finalize();
}
uint32_t u32(const std::vector<uint8_t>& b,size_t i) {
    return uint32_t(b[i])|uint32_t(b[i+1])<<8|uint32_t(b[i+2])<<16|uint32_t(b[i+3])<<24;
}
void set32(std::vector<uint8_t>& b,size_t i,uint32_t x) { for(int j=0;j<4;++j) b[i+j]=uint8_t(x>>(j*8)); }
void rehash(std::vector<uint8_t>& b) {
    CacheHash h; h.update(b.data(),128); h.update(b.data()+136,8); h.update(b.data()+144,b.size()-144);
    uint64_t v=h.digest(); for(int i=0;i<8;++i) b[128+i]=uint8_t(v>>(i*8));
}
void put_desc_raw(std::vector<uint8_t>& v,size_t raw) {
    for(uint32_t n:{uint32_t(raw),uint32_t(raw),0u}) for(int i=0;i<4;++i) v.push_back(uint8_t(n>>(i*8)));
}
// Rewrites a saved ACC1 v3 file with every block stored raw, so a test can
// patch a single array word at a known offset. Returns the payload base.
size_t store_raw_blocks(std::vector<uint8_t>& b) {
    const uint32_t nk=u32(b,16);
    const size_t table=144+nk;
    std::vector<std::vector<uint8_t>> raws;
    size_t at=table+72;
    for(size_t i=0;i<6;++i) {
        const uint32_t raw=u32(b,table+i*12), stored=u32(b,table+i*12+4), method=u32(b,table+i*12+8);
        const size_t record[6]={12,16,4,32,20,1};
        std::vector<uint8_t> block(raw), packed(raw);
        if(method==0) {
            if(stored) std::memcpy(block.data(),b.data()+at,stored);
        }
        else {
            CHECK(lz4_block_decode(b.data()+at,stored,packed.data(),raw));
            if(method==2) {
                const size_t count=raw/record[i];
                for(size_t k=0;k<record[i];++k)
                    for(size_t j=0;j<count;++j) block[j*record[i]+k]=packed[k*count+j];
            } else {
                block=packed;
            }
        }
        at+=stored;
        raws.push_back(std::move(block));
    }
    std::vector<uint8_t> out(b.begin(),b.begin()+long(table));
    for(size_t i=0;i<6;++i) put_desc_raw(out,raws[i].size());
    for(const auto& r:raws) out.insert(out.end(),r.begin(),r.end());
    set32(out,12,uint32_t(out.size()));
    b.swap(out);
    rehash(b);
    return table+72;
}
void invalid(size_t offset,uint32_t value,bool repair_hash) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto bytes=f.read();
    set32(bytes,offset,value); if(repair_hash) rehash(bytes); f.write(bytes);
    CHECK(!b.load_cooked(f.path,lk,key,&err)); CHECK(!err.empty()); CHECK_EQ(b.triangle_count(),0u);
}
}
TEST(lz4_block_roundtrip_patterns) {
    std::vector<std::vector<uint8_t>> cases;
    cases.push_back({});
    cases.push_back({0});
    cases.push_back(std::vector<uint8_t>(1,0x5a));
    cases.push_back(std::vector<uint8_t>(70000,0));
    std::vector<uint8_t> counting(200000);
    for(size_t i=0;i<counting.size();++i) counting[i]=uint8_t(i*7+i/251);
    cases.push_back(counting);
    std::vector<uint8_t> repeated;
    for(int i=0;i<5000;++i) { repeated.push_back(1); repeated.push_back(2); repeated.push_back(3); repeated.push_back(4); }
    cases.push_back(repeated);
    std::vector<uint8_t> noisy(150000);
    uint32_t x=12345;
    for(size_t i=0;i<noisy.size();++i) { x=x*1664525u+1013904223u; noisy[i]=uint8_t(x>>24); }
    cases.push_back(noisy);
    for(const auto& in:cases) {
        std::vector<uint8_t> packed; CHECK(amr::lz4_block_encode(in.data(),in.size(),&packed));
        std::vector<uint8_t> out(in.size()+1);
        CHECK(amr::lz4_block_decode(packed.data(),packed.size(),out.data(),in.size()));
        CHECK_EQ(out.size()-1,in.size());
        CHECK(in.empty() || !std::memcmp(out.data(),in.data(),in.size()));
        // Incompressible input expands by the block overhead only; the
        // container falls back to a raw block in that case.
        CHECK(packed.size()<=in.size()+in.size()/255+16);
    }
}
TEST(lz4_block_rejects_malformed) {
    const uint8_t good[]={0x40,'a','b','c','d'};  // 4 literals, no match
    uint8_t out[8];
    CHECK(amr::lz4_block_decode(good,sizeof good,out,4));
    // Truncated literal run.
    CHECK(!amr::lz4_block_decode(good,4,out,4));
    // Offset beyond the produced output.
    const uint8_t bad_offset[]={0x40,'a','b','c','d',0x00,0x02,0x00,0x00};
    CHECK(!amr::lz4_block_decode(bad_offset,sizeof bad_offset,out,8));
    // Zero offset.
    const uint8_t zero_offset[]={0x40,'a','b','c','d',0x00,0x00,0x00};
    CHECK(!amr::lz4_block_decode(zero_offset,sizeof zero_offset,out,8));
    // The output size must match exactly.
    CHECK(!amr::lz4_block_decode(good,sizeof good,out,5));
}
TEST(collision_cook_hash_known_vectors) {
    CacheHash a; CHECK_EQ(uint32_t(a.digest()),0x02cc5d05u);
    a.update("a",1); CHECK_EQ(uint32_t(a.digest()),0x550d7456u);
    CacheHash b; b.update("abc",3); CHECK_EQ(uint32_t(b.digest()),0x32d153ffu);
}
TEST(collision_cook_hash_chunk_independence) {
    std::vector<uint8_t> bytes(100003); for(size_t i=0;i<bytes.size();++i) bytes[i]=uint8_t(i*17);
    CacheHash a,b; a.update(bytes.data(),bytes.size());
    for(size_t i=0;i<bytes.size();++i) b.update(bytes.data()+i,1);
    CHECK_EQ(a.digest(),b.digest()); File f; f.write(bytes); uint64_t size,hash;
    CHECK(cache_hash_file(f.path,&size,&hash)); CHECK_EQ(size,bytes.size()); CHECK_EQ(hash,a.digest());
}
TEST(collision_cook_every_byte_roundtrip) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); CHECK(b.load_cooked(f.path,lk,key,&err));
    CHECK(a.byte_identical(b,&err)); CHECK_EQ(a.stats().bytes,b.stats().bytes);
    auto x=a.line_trace(Vec3{0,0,10},Vec3{0,0,-10}); auto y=b.line_trace(Vec3{0,0,10},Vec3{0,0,-10});
    CHECK(x.hit && y.hit); CHECK_EQ(x.triangle,y.triangle); CHECK(!std::memcmp(&x.location,&y.location,12));
}
TEST(collision_cook_compresses_and_keeps_the_arrays_identical) {
    Linker lk; CollisionGeometry a,b; File f; std::string err;
    // A repeated box run deflates well, so the file must use a packed block and
    // still load back to the same arrays.
    for(int i=0;i<4000;++i) a.add_box(Vec3{float(i),0,0},Vec3{2,2,2});
    a.finalize();
    CHECK(a.save_cooked(f.path,lk,key,&err));
    auto bytes=f.read();
    bool packed=false;
    for(size_t i=0;i<6;++i) if(u32(bytes,144+key.size()+i*12+8)!=0) packed=true;
    CHECK(packed); CHECK(bytes.size()<a.stats().bytes*2);
    CHECK(b.load_cooked(f.path,lk,key,&err)); CHECK(a.byte_identical(b,&err));
}
TEST(collision_cook_reject_block_total) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto bytes=f.read();
    set32(bytes,12,u32(bytes,12)-1); rehash(bytes); f.write(bytes);
    CHECK(!b.load_cooked(f.path,lk,key,&err));
}
TEST(collision_cook_reject_unpacked_method) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto bytes=f.read();
    const size_t table=144+key.size();
    set32(bytes,table+8,7); rehash(bytes); f.write(bytes);
    CHECK(!b.load_cooked(f.path,lk,key,&err)); CHECK(err.find("block table")!=std::string::npos);
}
TEST(collision_cook_empty_roundtrip) {
    Linker lk; CollisionGeometry a,b; a.finalize(); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); CHECK(b.load_cooked(f.path,lk,key,&err)); CHECK(a.byte_identical(b,&err));
}
TEST(collision_cook_reject_key) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto other=key; other[0]^=1;
    CHECK(!b.load_cooked(f.path,lk,other,&err)); CHECK(err.find("key mismatch")!=std::string::npos);
}
TEST(collision_cook_reject_version) { invalid(4,99,false); }
TEST(collision_cook_reject_oversized_counts) { invalid(20,UINT32_MAX,false); }
TEST(collision_cook_reject_truncation) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto bytes=f.read(); bytes.pop_back(); f.write(bytes);
    CHECK(!b.load_cooked(f.path,lk,key,&err));
}
TEST(collision_cook_reject_payload_corruption) { invalid(148,0x12345678u,false); }
TEST(collision_cook_reject_triangle_index) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto bytes=f.read();
    const size_t base=store_raw_blocks(bytes);
    set32(bytes,base+u32(bytes,20)*12,UINT32_MAX); rehash(bytes); f.write(bytes);
    CHECK(!b.load_cooked(f.path,lk,key,&err)); CHECK(err.find("triangle index")!=std::string::npos);
}
TEST(collision_cook_reject_bvh_cycle) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string err;
    CHECK(a.save_cooked(f.path,lk,key,&err)); auto bytes=f.read();
    const size_t base=store_raw_blocks(bytes);
    const size_t nodes=base+u32(bytes,20)*12+u32(bytes,24)*16+u32(bytes,24)*4;
    set32(bytes,nodes+24,0); rehash(bytes); f.write(bytes);
    CHECK(!b.load_cooked(f.path,lk,key,&err)); CHECK(err.find("BVH child")!=std::string::npos);
}
TEST(collision_cook_relocates_exports_into_another_linker) {
    amrtest::PkgBuilder builder;
    builder.add_export(0,0,0,"Owner"); builder.add_export(0,0,0,"Component");
    Linker a,b; std::string err;
    a.add_package(Package::load("CookUnit",builder.build(),&err)); a.link();
    b.add_package(Package::load("CookUnit",builder.build(),&err)); b.link();
    auto* p=a.packages()[0].get(); auto* q=b.packages()[0].get();
    CollisionGeometry x,y;
    x.add_box(Vec3{0,0,0},Vec3{1,1,1},a.resolve(p,1),a.resolve(p,2)); x.finalize();
    File f; CHECK(x.save_cooked(f.path,a,key,&err)); CHECK(y.load_cooked(f.path,b,key,&err));
    auto hit=y.line_trace(Vec3{0,0,10},Vec3{0,0,-10}); CHECK(hit.hit);
    CHECK(hit.actor==b.resolve(q,1)); CHECK(hit.component==b.resolve(q,2)); CHECK(hit.actor!=a.resolve(p,1));
}
TEST(collision_cook_key_tracks_source_bytes_and_level_order) {
    amrtest::PkgBuilder builder; std::string err; Linker a;
    a.add_package(Package::load("CookUnit",builder.build(),&err));
    std::vector<uint8_t> x,y;
    CHECK(collision_cache_key(a,{"A","B"},"",&x,&err));
    CHECK(collision_cache_key(a,{"B","A"},"",&y,&err)); CHECK(x!=y);
    File config; config.write({1,2,3}); CHECK(collision_cache_key(a,{"A","B"},config.path,&y,&err)); CHECK(x!=y);
    auto old=y; config.write({1,2,4}); CHECK(collision_cache_key(a,{"A","B"},config.path,&y,&err)); CHECK(old!=y);
}

TEST(collision_cook_key_rejects_same_size_source_mutation) {
    amrtest::PkgBuilder one,two; one.add_export(0,0,0,"One"); two.add_export(0,0,0,"Two");
    std::string err; Linker a,b;
    a.add_package(Package::load("Source",one.build(),&err));
    b.add_package(Package::load("Source",two.build(),&err));
    CHECK_EQ(a.packages()[0]->file_size(),b.packages()[0]->file_size());
    std::vector<uint8_t> x,y;
    CHECK(collision_cache_key(a,{"Source"},"",&x,&err));
    CHECK(collision_cache_key(b,{"Source"},"",&y,&err)); CHECK(x!=y);
    CollisionGeometry original,loaded; fill(original); File f;
    CHECK(original.save_cooked(f.path,a,x,&err)); CHECK(!loaded.load_cooked(f.path,b,y,&err));
    CHECK(err.find("key mismatch")!=std::string::npos);
}

TEST(collision_cook_sha256_standard_vectors) {
    Sha256 empty; CHECK(sha256_hex(empty.digest())=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    Sha256 abc; abc.update("a",1); abc.update("bc",2);
    CHECK(sha256_hex(abc.digest())=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::vector<uint8_t> million(1000000,'a'); Sha256 long_hash;
    long_hash.update(million.data(),million.size());
    CHECK(sha256_hex(long_hash.digest())=="cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    File f; f.write(million); uint64_t size; Sha256Digest digest;
    CHECK(sha256_file(f.path,&size,&digest)); CHECK_EQ(size,million.size()); CHECK(digest==long_hash.digest());
}

namespace {
struct IdentityFixture {
    File package,cache,stamp,config;
    Linker lk;
    CollisionGeometry original;
    std::vector<uint8_t> key;
    std::vector<std::string> levels;
    std::string error;
    IdentityFixture() {
        amrtest::PkgBuilder builder; builder.add_export(0,0,0,"Owner");
        package.write(builder.build()); config.write({1,2,3,4});
        auto pkg=Package::load_file(package.path,&error);
        CHECK(bool(pkg)); if(!pkg) return;
        levels={pkg->name()};lk.add_package(std::move(pkg));
        std::vector<uint8_t> marker(64,'0');marker.push_back('\n');stamp.write(marker);
        CHECK(collision_cache_key(lk,levels,config.path,&key,&error));
        fill(original);CHECK(original.save_cooked(cache.path,lk,key,&error));
    }
    bool check(bool verify, CollisionIdentityCost* cost=nullptr) {
        std::vector<uint8_t> actual;
        bool ok=collision_cache_key(lk,levels,config.path,&actual,&error,cache.path,stamp.path,verify,cost);
        if(ok) CHECK(actual==key);
        return ok;
    }
};
}
TEST(collision_cook_default_stats_without_package_reads_and_opt_in_hash) {
    IdentityFixture f;CollisionIdentityCost cost;
    CHECK(f.check(false,&cost));CHECK_EQ(cost.package_stats,1u);CHECK_EQ(cost.package_bytes_read,0u);
    CHECK(f.check(true,&cost));CHECK_EQ(cost.package_stats,1u);
    CHECK_EQ(cost.package_bytes_read,f.package.read().size());
    auto bytes=f.package.read();bytes.back()^=1;f.package.write(bytes);
    // Same-size out-of-flow mutations are deliberately trusted by default.
    CHECK(f.check(false,&cost));CHECK_EQ(cost.package_bytes_read,0u);
    CHECK(!f.check(true,&cost));CHECK(f.error.find("SHA256 mismatch")!=std::string::npos);
}
TEST(collision_cook_default_rejects_package_size_or_absence) {
    IdentityFixture f;auto bytes=f.package.read();bytes.push_back(0);f.package.write(bytes);
    CHECK(!f.check(false));CHECK(f.error.find("size/exists")!=std::string::npos);
    std::remove(f.package.path.c_str());CHECK(!f.check(false));
}
TEST(collision_cook_default_rejects_config_hash_and_pack_id) {
    IdentityFixture f;f.config.write({1,2,3,5});CHECK(!f.check(false));
    CHECK(f.error.find("config identity")!=std::string::npos);
    f.config.write({1,2,3,4});auto stamp=f.stamp.read();stamp[0]='1';f.stamp.write(stamp);
    CHECK(!f.check(false));CHECK(f.error.find("pack-id")!=std::string::npos);
}
TEST(collision_cook_default_rejects_core_revision) {
    IdentityFixture f;auto bytes=f.cache.read();bytes[148]=bytes[148]=='0'?'1':'0';
    rehash(bytes);f.cache.write(bytes);CHECK(!f.check(false));
    CHECK(f.error.find("core revision")!=std::string::npos);
}

TEST(collision_unload_removes_only_owned_groups_and_compacts_vertices) {
    Linker lk; Object a,b,component; CollisionGeometry g;
    g.add_box({0,0,0},{2,2,2},&a); g.add_box({20,0,0},{2,2,2},&b,&component); g.finalize();
    const uint64_t before=g.stats().bytes;
    g.remove_objects({&a});
    CHECK_EQ(g.triangle_count(),12u); CHECK_EQ(g.stats().vertices,8u); CHECK(g.stats().bytes<before);
    CHECK(!g.line_trace({0,0,10},{0,0,-10}).hit);
    CHECK(g.line_trace({20,0,10},{20,0,-10}).actor==&b);
    g.remove_objects({&component}); CHECK_EQ(g.triangle_count(),0u); CHECK_EQ(g.stats().bytes,0u);
}
TEST(collision_unload_unrelated_keeps_cooked_arrays_identical) {
    Linker lk; CollisionGeometry a,b; fill(a); File f; std::string error;
    CHECK(a.save_cooked(f.path,lk,key,&error)); CHECK(b.load_cooked(f.path,lk,key,&error));
    Object unrelated; b.remove_objects({&unrelated}); CHECK(a.byte_identical(b,&error));
}
