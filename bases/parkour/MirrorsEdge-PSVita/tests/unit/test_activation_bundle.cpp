#include "test.h"
#include "temp_dir.h"
#include "pkg_builder.h"
#include "core/activation_bundle.h"
#include "core/async_package_loader.h"
#include "core/body_blob.h"
#include "core/body_blob_cook.h"
#include "core/cache_hash.h"
#include "core/scenario.h"
#include <filesystem>
#include <fstream>
#include <sstream>
using namespace amr;
using namespace amrtest;
namespace {
struct Fixture {
    const TempDir scratch{"amr-activation-bundle-XXXXXX"};
    const std::string& dir = scratch.path;
    ~Fixture(){bundle_config({});}
    void catalog(const std::string& row,const std::string& id=std::string(64,'a')) {
        std::string rows=row+'\n';Sha256 h;h.update(rows.data(),rows.size());
        std::ofstream(dir+"/bundles.idx")<<"AMR-ACTIVATION-1\n"<<id<<'\n'<<sha256_hex(h.digest())<<'\n'<<rows;
        bundle_config({true,dir,id});
    }
    std::string package(bool large=false) {
        PkgBuilder b;auto core=b.import("Core","Package",0,"Core"),cls=b.import("Core","Class",core,"Object");
        for(int i=0;i<3;++i){auto e=b.add_export(cls,0,0,"Object"+std::to_string(i));auto& body=b.body(e);body.i32(0);
            b.put_name(body,"Value");b.put_name(body,"StrProperty");int n=large&&i==1?300000:16;body.i32(n).i32(0);
            for(int j=0;j<n;++j)body.u8(uint8_t(j*29));b.put_name(body,"None");for(int j=0;j<1000;++j)body.u8(7);}
        auto bytes=b.build();std::ofstream f(dir+"/Level.upk",std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());return dir+"/Level.upk";
    }
};
}
TEST(activation_bundle_package_worker_raw_and_amb1_parity) {
    bundle_diagnostics();
    Fixture f;auto source=f.package(true);std::string error,row;bundle_config({});package_body_blob_enabled(false);
    auto p=Package::load_file(source,&error);CHECK(p!=nullptr);if(!p)return;
    std::vector<uint8_t> raw;CHECK(p->cook_activation(&raw,&error));
    CHECK(bundle_write(source,'p',"Level",raw,0,f.dir,&row,&error));
    BodyCookInfo info;CHECK(body_cook_package(source,std::string(64,'a'),"",f.dir+"/Level.amb",true,&info,&error));
    f.catalog(row);package_body_blob_enabled(true);
    AsyncPackageLoader worker(f.dir,std::string(64,'a'));auto result=worker.take("Level");
    CHECK(result.package!=nullptr);CHECK(result.error.empty());if(!result.package)return;
    CHECK(result.package->has_activation_bundle());CHECK(result.bytes>0);
    const auto notes=bundle_diagnostics();
    CHECK_EQ(notes.size(),size_t(1));
    if(!notes.empty()) CHECK(notes[0].find("load bundle p Level raw=")==0);
    CHECK(bundle_diagnostics().empty());
    for(size_t i=0;i<p->exports().size();++i){auto a=p->export_reader(i),b=result.package->export_reader(i);
        CHECK_EQ(a.loaded(),b.loaded());CHECK(std::memcmp(a.data(),b.data(),a.loaded())==0);}
    // Cooked native tails remain in the source; arbitrary lazy media reads work.
    uint8_t native[8];CHECK(result.package->read_range(result.package->exports()[0].serial_offset+400,native,8));
    result.package->release_bodies();auto a=p->export_reader(1),b=result.package->export_reader(1);
    CHECK_EQ(a.loaded(),b.loaded());CHECK(std::memcmp(a.data(),b.data(),a.loaded())==0);
}
TEST(activation_bundle_corruption_identity_and_raw_fallback) {
    Fixture f;auto source=f.package();std::string error,row;bundle_config({});auto p=Package::load_file(source,&error);
    std::vector<uint8_t> raw;CHECK(p->cook_activation(&raw,&error));CHECK(bundle_write(source,'p',"Level",raw,0,f.dir,&row,&error));f.catalog(row);
    BundleImage image;CHECK(bundle_load('p',"Level",p->file_size(),&image,&error));
    CHECK_EQ(image.size,raw.size());CHECK(std::memcmp(image.data.get(),raw.data(),raw.size())==0);
    CHECK(!bundle_load('p',"Level",p->file_size()+1,&image,&error));
    auto cfg=bundle_config();cfg.pack_id=std::string(64,'b');bundle_config(cfg);CHECK(!bundle_load('p',"Level",p->file_size(),&image,&error));f.catalog(row);
    std::istringstream fields(row);std::string kind,name,file;fields>>kind>>name>>file;
    // Header and payload corruption independently reject; package fallback stays byte-identical.
    std::ifstream in(f.dir+"/"+file,std::ios::binary);std::vector<char> bytes{std::istreambuf_iterator<char>(in),{}};
    for(size_t at:{size_t(12),bytes.size()-1}) {
        auto bad=bytes;bad[at]^=1;{std::ofstream out(f.dir+"/"+file,std::ios::binary);out.write(bad.data(),bad.size());}
        CHECK(!bundle_load('p',"Level",p->file_size(),&image,&error));
        auto fallback=Package::load_file(source,&error);CHECK(fallback!=nullptr);CHECK(!fallback->has_activation_bundle());
        auto a=p->export_reader(0),b=fallback->export_reader(0);CHECK_EQ(a.loaded(),b.loaded());CHECK(std::memcmp(a.data(),b.data(),a.loaded())==0);
    }
}
TEST(activation_bundle_zstd_roundtrip_and_budget) {
    Fixture f;auto source=f.package();std::vector<uint8_t> raw(900000);for(size_t i=0;i<raw.size();++i)raw[i]=uint8_t(i*13);
    std::string row,error;CHECK(bundle_write(source,'c',"Level",raw,1024,f.dir,&row,&error));f.catalog(row);
    BundleImage image;CHECK(bundle_load('c',"Level",std::filesystem::file_size(source),&image,&error));CHECK_EQ(image.capacity,raw.size()+1024);
    CHECK(std::memcmp(image.data.get(),raw.data(),raw.size())==0);
    CHECK(!bundle_write(source,'c',"Level",raw,32*1024*1024,f.dir,&row,&error));
}
TEST(activation_bundle_config_rejects_invalid_values) {
    RunConfig cfg;std::string why;CHECK(parse_run_config("load_bundle 1\nasync_load 1\n",&cfg,&why));CHECK(cfg.load_bundle);
    CHECK(!parse_run_config("load_bundle 2\n",&cfg,&why));
}
