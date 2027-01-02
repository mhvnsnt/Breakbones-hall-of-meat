#include "test.h"
#include "core/package_load_context.h"
#include "../../tools/upk_stripper.h"
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::strip;

static void compare_retail_exports(const char* from, const char* to);

TEST(upk_stripper_pc536_mixed_exports) {
    // One import and one export for each type. Four bytes of depends
    // per export, then NetIndex, None and 88 bytes of native data.
    // The stream scanner retains a 40-byte probe after NetIndex even for None.
    const std::string types[] = {"Texture2D","StaticMesh","Function","Level","Model","Polys",
        "AnimSequence","SkeletalMesh","FaceFXAsset","FaceFXAnimSet","SoundNodeWave"};
    constexpr int n = std::size(types);
    Bytes b(92);
    put(b,0,kPackageTag);
    put(b,4,536 | (43<<16));
    put(b,20,n+1);
    put(b,24,int(b.size()));
    for (int i = -1; i < n; ++i) {
        const std::string name = i < 0 ? "None" : types[i];
        auto at = b.size();
        b.resize(at+13+name.size());
        put(b,at,int(name.size()+1));
        std::memcpy(b.data()+at+4,name.data(),name.size());
    }
    put(b,36,n);
    put(b,40,int(b.size()));
    for (int i = 0; i < n; ++i) {
        b.resize(b.size()+28);
        put(b,b.size()-8,i+1);
    }
    put(b,28,n);
    put(b,32,int(b.size()));
    const auto start = b.size()+72*n;
    put(b,44,int(start));
    put(b,8,int(start+4*n));
    for (int i = 0; i < n; ++i) {
        auto at = b.size();
        b.resize(at+72);
        put(b,at,-i-1);
        put(b,at+12,i+1);
        put(b,at+32,100);
        put(b,at+36,int(start+4*n+i*100));
    }
    b.resize(start+104*n);
    const auto path = fs::temp_directory_path()/("strip-"+std::to_string(getpid())+".upk");
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<char*>(b.data()),b.size());
    std::string why;
    auto pkg = Package::load_file(path,Package::Mode::kStream,&why);
    fs::remove(path);
    CHECK(pkg);
    if (!pkg) return;
    auto p = Package::load("Compact",compact(*pkg,false),&why);
    CHECK(p);
    if (!p) return;
    CHECK_EQ(p->exports().size(),size_t(n));
    CHECK_EQ(p->exports()[0].serial_offset,int(start));
    CHECK_EQ(p->exports()[0].serial_size,44);
    CHECK_EQ(p->exports()[1].serial_size,68);
    CHECK_EQ(p->exports().back().serial_size,44);
    for (int i = 2; i < n-1; ++i) CHECK_EQ(p->exports()[i].serial_size,100);
    CHECK_EQ(compact(*pkg,true).size(),p->file_size()+32);

    // Also check every export when qualifying a real post-cook stage.
    const char* from = std::getenv("ME_STRIP_SOURCE");
    const char* to = std::getenv("ME_STRIP_STAGE");
    CHECK(bool(from) == bool(to));
    if (from && to) compare_retail_exports(from,to);
}

static void compare_retail_exports(const char* from, const char* to) {
    // UE3 preserves the first spelling of a name. Retail names must not
    // change the casing seen by unrelated fixtures later in the process.
    NameTable local_names(false);
    PackageLoadContext context(local_names,false);
    size_t files = 0;
    for (const auto& file : fs::recursive_directory_iterator(from)) {
        if (file.path().extension() != ".upk") continue;
        ++files;
        std::string why;
        auto load = [&](fs::path p) { return Package::load_stream(p,&why,context); };
        auto a = load(file.path()), b = load(fs::path(to)/file.path().lexically_relative(from));
        CHECK(a && b && b->has_body_blob());
        if (!a || !b) return;
        CHECK_EQ(a->summary().name_count,b->summary().name_count);
        CHECK_EQ(a->imports().size(),b->imports().size());
        CHECK_EQ(a->exports().size(),b->exports().size());
        Bytes x(a->summary().export_offset), y(x.size());
        CHECK(a->read_range(0,x.data(),x.size()) && b->read_range(0,y.data(),y.size()) && x == y);
        for (size_t i = 0; i < a->exports().size(); ++i) {
            const auto& u = a->exports()[i];
            const auto& v = b->exports().at(i);
            CHECK(u.name == v.name && u.class_index == v.class_index && u.outer == v.outer &&
                  u.archetype == v.archetype && u.super_index == v.super_index && u.object_flags == v.object_flags);
            bool m, n;
            CHECK(a->cooked_body(i,&x,&m) && b->cooked_body(i,&y,&n) && x == y && m == n);
            const auto type = a->class_name_of_export(i);
            const bool full = m || type == "Level" || type == "Model" || type == "Polys" ||
                type == "FaceFXAsset" || type == "FaceFXAnimSet" || type == "SkeletalMesh" || type == "AnimSequence";
            const size_t size = full ? size_t(u.serial_size) :
                std::min(size_t(u.serial_size),x.size()+(type == "StaticMesh" ? 24 : 0));
            CHECK_EQ(size,size_t(v.serial_size));
            x.resize(size); y.resize(size);
            CHECK(!size || (a->read_range(u.serial_offset,x.data(),size) &&
                            b->read_range(v.serial_offset,y.data(),size) && x == y));
        }
    }
    CHECK(files);
}
