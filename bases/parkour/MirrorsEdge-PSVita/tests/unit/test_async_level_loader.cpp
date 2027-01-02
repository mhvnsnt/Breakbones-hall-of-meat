#include "test.h"
#include "temp_dir.h"
#include "core/async_level_loader.h"
#include "core/cache_hash.h"
#include "core/linker.h"
#include "core/scenario.h"
#include <cstdio>
#include <fstream>
#include <filesystem>
using namespace amr;
namespace {
struct Fixture {
    const amrtest::TempDir scratch{"amr-async-level-XXXXXX"};
    const std::string& dir = scratch.path;
    std::string file, pack=std::string(64,'a');
    void catalog(const std::string& row){
        Sha256 h;h.update(row.data(),row.size());std::string hex;
        for(uint8_t c:h.digest()){hex+="0123456789abcdef"[c>>4];hex+="0123456789abcdef"[c&15];}
        std::ofstream f(dir+"/async.idx");f<<"AMR-ASYNC-COLLISION-1\n"<<pack<<"\n"<<hex<<"\n"<<row;
    }
    void cook(unsigned format = 1) {
        std::vector<uint8_t> key;
        auto u32=[&](uint32_t n){for(int i=0;i<4;++i)key.push_back(uint8_t(n>>(i*8)));};
        auto text=[&](const std::string& s){u32(uint32_t(s.size()));key.insert(key.end(),s.begin(),s.end());};
        auto source=[&](){u32(1);u32(0);key.insert(key.end(),32,0);};
        text(format == 3 ? "level-collision-3" : "level-collision-1");text("Level");source();u32(1);text("Level");source();while(key.size()%8)key.push_back(0);
        Sha256 h;h.update(key.data(),key.size());std::string hex;for(uint8_t c:h.digest()){hex+="0123456789abcdef"[c>>4];hex+="0123456789abcdef"[c&15];}
        file="Level-"+hex+".alc";
        Linker lk;CollisionGeometry g;for(int i=0;i<50;++i)g.add_box({float(i*8),0,0},{2,2,2});g.finalize();std::string error;
        const std::string path = dir + "/" + file;
        if (format == 3) CHECK(g.save_level_instanced(path, lk, key, {"Level"}, &error));
        else CHECK(g.save_level_cooked(path, lk, key, {"Level"}, &error));
        std::ofstream(dir+"/config")<<'x';std::ofstream(dir+"/Level.upk")<<'x';
        std::ifstream f(dir+"/"+file,std::ios::binary|std::ios::ate);catalog("Level "+file+" "+std::to_string(f.tellg())+"\n");
    }
};
}
TEST(async_level_config_default_and_strict) {
    RunConfig c;ScenarioOptions o;std::string e;CHECK(!c.async_load);CHECK(!o.async_load);
    CHECK(parse_run_config("async_load 1\n",&c,&e));CHECK(c.async_load);
    CHECK(!parse_run_config("async_load true\n",&c,&e));CHECK(parse_run_config("async_load 2\n",&c,&e));CHECK_EQ(c.async_load,2);CHECK(!parse_run_config("async_load 3\n",&c,&e));
}
TEST(async_level_rejects_absent_stale_and_oversized_catalog) {
    Fixture f;{AsyncLevelLoader a(f.dir,f.dir,f.dir+"/config",f.pack);CHECK(!a.error().empty());}
    f.catalog("Level Level.alc 160\n");{AsyncLevelLoader a(f.dir,f.dir,"",std::string(64,'b'));CHECK(!a.error().empty());}
    f.catalog("Level Level.alc 33554433\n");{AsyncLevelLoader a(f.dir,f.dir,"",f.pack);CHECK(!a.error().empty());}
    f.catalog("../Level Level.alc 160\n");{AsyncLevelLoader a(f.dir,f.dir,"",f.pack);CHECK(!a.error().empty());}
}
TEST(async_level_private_prepare_bind_and_repeated_shutdown) {
    Fixture f;f.cook();
    for(int i=0;i<30;++i) {
        AsyncLevelLoader a(f.dir,f.dir,f.dir+"/config",f.pack);CHECK(a.error().empty());
        CHECK(a.prefetch("Level"));CHECK(!a.prefetch("Level"));
        if(i%3==0)continue; // destruction with pending read joins before free
        if(i%3==1)a.cancel("Level");
        auto r=a.take("Level");CHECK(r.error.empty());CHECK(r.geometry!=nullptr);
    CHECK(r.request_us <= r.start_us); CHECK(r.start_us <= r.finish_us);
    CHECK(r.overlap_us <= r.finish_us - r.start_us);
    CHECK(r.take_us > 0);
        if(r.geometry){Linker lk;std::string err;CHECK(r.geometry->bind_level_cooked(lk,{},&err));CHECK(r.geometry->line_trace({0,0,10},{0,0,-10}).hit);}
        CHECK(!a.take("Missing").error.empty());
    }
}
TEST(async_level_corruption_and_source_size_fail_closed) {
    Fixture f;f.cook();
    {std::fstream file(f.dir+"/"+f.file,std::ios::in|std::ios::out|std::ios::binary);file.seekp(-1,std::ios::end);file.put(char(99));}
    {AsyncLevelLoader a(f.dir,f.dir,f.dir+"/config",f.pack);auto r=a.take("Level");CHECK(!r.geometry);CHECK(!r.error.empty());}
    f.cook();std::ofstream(f.dir+"/Level.upk")<<"changed";
    {AsyncLevelLoader a(f.dir,f.dir,f.dir+"/config",f.pack);auto r=a.take("Level");CHECK(!r.geometry);CHECK(!r.error.empty());}
}

TEST(async_level_rejects_catalog_payload_edit) {
    Fixture f;f.cook();
    {std::fstream file(f.dir+"/async.idx",std::ios::in|std::ios::out|std::ios::binary);
     file.seekp(-2,std::ios::end);file.put('1');}
    AsyncLevelLoader a(f.dir,f.dir,f.dir+"/config",f.pack);CHECK(!a.error().empty());
}

TEST(async_level_alc3_prefetch_cancel_corruption_and_format_mismatch) {
    Fixture f;
    f.cook(3);
    {
        AsyncLevelLoader loader(f.dir, f.dir, f.dir + "/config", f.pack, 3);
        CHECK(loader.error().empty());
        CHECK(loader.prefetch("Level"));
        loader.cancel("Level");
        auto result = loader.take("Level");
        CHECK(result.error.empty());
        CHECK(result.geometry && result.geometry->is_instanced());
        if (result.geometry) {
            Linker linker;
            std::string error;
            CHECK(result.geometry->bind_level_cooked(linker, result.sources, &error));
            CHECK(result.geometry->line_trace({0,0,10}, {0,0,-10}).hit);
        }
    }
    {
        AsyncLevelLoader loader(f.dir, f.dir, f.dir + "/config", f.pack, 1);
        auto result = loader.take("Level");
        CHECK(!result.geometry);
        CHECK(result.error == "async collision header/size");
    }
    {
        std::fstream file(f.dir + "/" + f.file, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(-1, std::ios::end);
        file.put(char(99));
    }
    AsyncLevelLoader loader(f.dir, f.dir, f.dir + "/config", f.pack, 3);
    auto result = loader.take("Level");
    CHECK(!result.geometry);
    CHECK(result.error == "ALC3: payload hash");
}

TEST(async_level_sequential_read_rejects_trailing_or_missing_payload) {
    Fixture f;
    f.cook(3);
    const auto path = f.dir + "/" + f.file;
    const auto bytes = std::filesystem::file_size(path);
    auto take = [&] {
        AsyncLevelLoader loader(f.dir, f.dir, f.dir + "/config", f.pack, 3);
        return loader.take("Level");
    };
    {
        auto result = take();
        CHECK(result.geometry);
        CHECK_EQ(result.cost.image_bytes, bytes);
        CHECK(result.cost.image_reads >= 4); // header, key, payload, EOF
        CHECK(result.cost.image_reads <= 4 + bytes / (64 * 1024));
    }
    std::ofstream(path, std::ios::binary | std::ios::app).put('x');
    {
        auto result = take();
        CHECK(!result.geometry);
        CHECK(result.error == "async collision payload size");
    }
    std::filesystem::resize_file(path, bytes - 1);
    {
        auto result = take();
        CHECK(!result.geometry);
        CHECK(result.error == "async collision payload truncated");
    }
}
