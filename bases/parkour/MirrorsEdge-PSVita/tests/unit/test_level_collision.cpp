#include <set>
#include "core/collision_solids.h"
#include "core/pose_blocks.h"

#include "core/collision_cook.h"
#include "core/activation_bundle.h"
#include "test.h"
#include "pkg_builder.h"
#include "temp_dir.h"
#include "core/level_collision.h"
#include "core/linker.h"
#include "core/cache_hash.h"
#include "core/scenario.h"
#include "collision_revision.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
using namespace amr;
namespace {
struct File {
 std::string path;
 File(){char p[]="/tmp/amr-do-unit-XXXXXX";int fd=mkstemp(p);if(fd>=0)close(fd);path=p;}
 ~File(){std::remove(path.c_str());}
 std::vector<uint8_t> read(){auto* f=std::fopen(path.c_str(),"rb");std::fseek(f,0,SEEK_END);std::vector<uint8_t>b(size_t(std::ftell(f)));std::rewind(f);std::fread(b.data(),1,b.size(),f);std::fclose(f);return b;}
 void write(const std::vector<uint8_t>& b){auto* f=std::fopen(path.c_str(),"wb");std::fwrite(b.data(),1,b.size(),f);std::fclose(f);}
};
std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
void geometry(CollisionGeometry& g){for(int i=0;i<30;++i)g.add_box({float(i*10),0,0},{2,3,4});g.finalize();}
void rehash(std::vector<uint8_t>& b){size_t n0=b.size();if(b[3]=='3'&&b[4]>=7){uint32_t nk,front;std::memcpy(&nk,b.data()+12,4);std::memcpy(&front,b.data()+160+nk,4);n0=front;}
 CacheHash h;h.update(b.data(),128);h.update(b.data()+136,n0-136);uint64_t n=h.digest();std::memcpy(b.data()+128,&n,8);}
}
// Header-inline collision math instantiated in this test target must round
// like amr_core: one rounding per multiply and add, no fused multiply-add.
TEST(collision_point_transform_rounds_without_contraction_outside_core) {
    uint32_t state = 0x9e3779b9u;
    auto next = [&] {
        state = state * 1664525u + 1013904223u;
        return float(int32_t(state >> 8) - (1 << 23)) / 4096.0f;
    };
    int mismatches = 0;
    for (int i = 0; i < 4096; ++i) {
        float m[16];
        for (float& v : m) v = next() / 1024.0f;
        const Vec3 scale{next() / 2048.0f, next() / 2048.0f, next() / 2048.0f};
        const Vec3 point{next(), next(), next()};
        const Vec3 got = transform_collision_point<4>(m, scale, point);
        float want[3];
        for (int axis = 0; axis < 3; ++axis) {
            volatile float x = point.x * scale.x, y = point.y * scale.y, z = point.z * scale.z;
            volatile float a = x * m[axis], b = y * m[4 + axis], c = z * m[8 + axis];
            volatile float ab = a + b;
            volatile float abc = ab + c;
            want[axis] = abc + m[12 + axis];
        }
        if (std::memcmp(&got.x, &want[0], 4) || std::memcmp(&got.y, &want[1], 4) ||
            std::memcmp(&got.z, &want[2], 4))
            ++mismatches;
    }
    CHECK_EQ(mismatches, 0);
}

TEST(level_collision_one_block_roundtrip) {
 Linker lk;CollisionGeometry a,b;geometry(a);File f;std::string err;
 CHECK(a.save_level_cooked(f.path,lk,key,{},&err));CHECK(b.load_level_cooked(f.path,lk,key,{},&err));
 CHECK(b.resident_block()!=nullptr);CHECK(a.same_triangles(b,&err));
 for(int x=-5;x<310;++x){auto h=a.line_trace({float(x),0,20},{float(x),0,-20});auto j=b.line_trace({float(x),0,20},{float(x),0,-20});CHECK_EQ(h.hit,j.hit);CHECK_EQ(h.triangle,j.triangle);CHECK(!std::memcmp(&h.time,&j.time,4));CHECK(!std::memcmp(&h.normal,&j.normal,12));CollisionHit p,q;CHECK_EQ(a.point_check({float(x),0,0},{2,2,2},&p),b.point_check({float(x),0,0},{2,2,2},&q));CHECK_EQ(p.triangle,q.triangle);}
}
TEST(level_collision_rejects_corruption_and_stale_identity) {
 Linker lk;CollisionGeometry a,b;geometry(a);File f;std::string err;
 CHECK(a.save_level_cooked(f.path,lk,key,{},&err));auto original=f.read();
 auto stale=key;stale[0]^=1;CHECK(!b.load_level_cooked(f.path,lk,stale,{},&err));CHECK(!b.resident_block());
 for(size_t offset:{size_t(4),size_t(8),size_t(160),original.size()-1}){auto bytes=original;bytes[offset]^=0x80;f.write(bytes);CHECK(!b.load_level_cooked(f.path,lk,key,{},&err));CHECK(!b.resident_block());CHECK_EQ(b.triangle_count(),0u);}
 // A repaired hash cannot hide an out-of-range vertex reference.
 auto bytes=original;uint32_t nv;std::memcpy(&nv,bytes.data()+16,4);size_t tri=160+key.size()+size_t(nv)*12;uint32_t bad=UINT32_MAX;std::memcpy(bytes.data()+tri,&bad,4);rehash(bytes);f.write(bytes);
 CHECK(!b.load_level_cooked(f.path,lk,key,{},&err));CHECK(err=="ALC1: triangle/order index");
}
TEST(level_collision_empty_cache) {
 Linker lk;CollisionGeometry a,b;a.finalize();File f;std::string err;
 CHECK(a.save_level_cooked(f.path,lk,key,{},&err));CHECK(b.load_level_cooked(f.path,lk,key,{},&err));CHECK(a.same_triangles(b,&err));
 CHECK(!b.line_trace({0,0,1},{0,0,-1}).hit);CHECK(!b.point_check({},{1,1,1}));CHECK(!b.contains({},10));
}
TEST(level_collision_config_and_scripted_stream) {
 RunConfig cfg;std::string err;
 CHECK(parse_run_config("level_collision 1\nstream_request 60:Chapter1_W1_VoT_06b\n",&cfg,&err));CHECK(cfg.level_collision);CHECK(cfg.stream_request=="60:Chapter1_W1_VoT_06b");
 CHECK(parse_run_config("level_collision 2\n",&cfg,&err));CHECK_EQ(cfg.level_collision,2u);
 CHECK(!cfg.collision_hash_pipeline);
 CHECK(!ScenarioOptions{}.collision_hash_pipeline);
 CHECK(parse_run_config("level_collision 2\ncollision_hash_pipeline 1\n",&cfg,&err));CHECK(cfg.collision_hash_pipeline);
 CHECK(parse_run_config("collision_hash_pipeline 0\n",&cfg,&err));CHECK(!cfg.collision_hash_pipeline);
 CHECK(!parse_run_config("collision_hash_pipeline 2\n",&cfg,&err));
 for(const char* bad:{"level_collision 3\n","stream_request -1:X\n","stream_request 1x:X\n","stream_request 1:\n","stream_request X\n"})CHECK(!parse_run_config(bad,&cfg,&err));
}
TEST(level_collision_adopt_drop_keeps_resident_bytes) {
 Linker lk;File f;std::string err;CollisionGeometry original;geometry(original);
 CHECK(original.save_level_cooked(f.path,lk,key,{},&err));
 LevelCollisionWorld world;
 auto first=std::make_unique<CollisionGeometry>();CHECK(first->load_level_cooked(f.path,lk,key,{},&err));
 const void* block=first->resident_block();CHECK(world.adopt("first",std::move(first)));
 for(int i=0;i<20;++i) {
  auto next=std::make_unique<CollisionGeometry>();CHECK(next->load_level_cooked(f.path,lk,key,{},&err));
  CHECK(world.adopt("second",std::move(next)));CHECK_EQ(world.size(),2u);
  CHECK(world.level("first")->resident_block()==block);CHECK(original.same_triangles(*world.level("first"),&err));
  world.drop("second");CHECK_EQ(world.size(),1u);CHECK(world.level("first")->resident_block()==block);
  CHECK(original.same_triangles(*world.level("first"),&err));
 }
 SweepHit hit;CHECK(world.sweep_cylinder({0,0,20},{0,0,-20},1,1,&hit));CHECK(hit.hit);
 world.drop("first");CHECK_EQ(world.stats().bytes,0u);CHECK(!world.trace({0,0,20},{0,0,-20}).hit);
}
TEST(level_collision_tie_order_is_explicit_and_opt_in) {
 // Coincident opposite-winding surfaces expose why default gameplay cannot
 // silently change to per-level traversal while the parity gate remains open.
 LevelCollisionWorld world;auto a=std::make_unique<CollisionGeometry>();auto b=std::make_unique<CollisionGeometry>();
 a->add_triangle({-5,-5,0},{5,-5,0},{0,5,0});a->finalize();
 b->add_triangle({0,5,0},{5,-5,0},{-5,-5,0});b->finalize();
 CHECK(world.adopt("a",std::move(a)));CHECK(world.adopt("b",std::move(b)));
 CHECK(world.trace({0,0,5},{0,0,-5}).normal.z>0);
 world.drop("a");CHECK(world.trace({0,0,5},{0,0,-5}).normal.z<0);
 RunConfig defaults;ScenarioOptions options;CHECK(!defaults.level_collision);CHECK(!options.level_collision);
}
TEST(level_collision_sliced_identity_matches_live_inputs) {
    amrtest::PkgBuilder pkg;
    const auto core = pkg.import("Core", "Package", 0, "Core");
    const auto cls = pkg.import("Core", "Class", core, "Object");
    for (int i = 0; i < 151; ++i) pkg.add_export(cls, 0, 0, "Mesh" + std::to_string(i));
    File source;
    source.write(pkg.build());
    std::string why;
    Linker lk;
    lk.add_package(Package::load_file(source.path, &why));
    CHECK(lk.link());
    const auto& level = lk.packages().front()->name();
    Class component;
    component.name = names().make("StaticMeshComponent");
    for (auto* object : lk.package_exports(0)) object->cls = &component;
    LevelCollisionIdentity reference, sliced;
    LevelCollisionSourceHashes hashes;
    CHECK(level_collision_identity(lk, level, "", &reference, &why, &hashes, 3));
    LevelCollisionWalk walk;
    int steps = 0;
    while (walk.phase != LevelCollisionWalk::Done && ++steps < 50)
        CHECK(level_collision_identity(lk, level, "", &sliced, &why, &hashes, 3, false, nullptr, &walk, 1));
    CHECK(steps >= 5 && steps < 50);
    CHECK(sliced.key == reference.key && sliced.sources == reference.sources);
    CHECK(sliced.digest == reference.digest);
    CHECK_EQ(sliced.cost.graph_objects, reference.cost.graph_objects);
}

TEST(me_stream_collision_named_image_keeps_every_placed_input) {
    amrtest::PkgBuilder pkg;
    const auto core = pkg.import("Core", "Package", 0, "Core");
    const auto cls = pkg.import("Core", "Class", core, "Object");
    for (int i = 0; i < 193; ++i) pkg.add_export(cls, 0, 0, "Part" + std::to_string(i));
    File source;
    source.write(pkg.build());
    std::string why;
    Linker lk;
    lk.add_package(Package::load_file(source.path, &why));
    CHECK(lk.link());
    const auto& level = lk.packages().front()->name();
    Class component, other;
    component.name = names().make("StaticMeshComponent");
    other.name = names().make("Object");
    for (auto* object : lk.package_exports(0))
        object->cls = object->export_index % 3 ? &component : &other;
    LevelCollisionIdentity reference, named;
    LevelCollisionSourceHashes hashes;
    CHECK(level_collision_identity(lk, level, "", &reference, &why, &hashes, 3));
    CHECK(!reference.digest.empty() && reference.key.size() > 8192);
    LevelCollisionWalk walk;
    walk.key_only = true;
    int steps = 0;
    while (walk.phase != LevelCollisionWalk::Done && ++steps < 32) {
        const auto first = walk.phase == LevelCollisionWalk::Inputs ? walk.cursor : 0;
        CHECK(level_collision_identity(lk, level, "", &named, &why, &hashes, 3, false, nullptr, &walk, 1));
        if (walk.phase == LevelCollisionWalk::Inputs || walk.phase == LevelCollisionWalk::Done)
            CHECK(walk.cursor > first && walk.cursor - first <= 16);
    }
    CHECK(walk.phase == LevelCollisionWalk::Done && steps > 4);
    CHECK(named.digest.empty());
    CHECK(named.key == reference.key && named.sources == reference.sources);
    std::vector<uint8_t> placed;
    collision_cache_inputs(lk, {level}, &placed, true);
    CHECK(placed.size() < named.key.size());
    CHECK(std::search(named.key.begin(), named.key.end(), placed.begin(), placed.end()) != named.key.end());
}

TEST(level_collision_cold_source_respects_the_frame_deadline) {
    amrtest::PkgBuilder pkg;
    const auto core = pkg.import("Core", "Package", 0, "Core");
    const auto cls = pkg.import("Core", "Class", core, "Object");
    pkg.add_export(cls, 0, 0, "Mesh");
    File source;
    auto bytes = pkg.build();
    bytes.resize(256 * 1024 + 13, 42);
    source.write(bytes);
    Linker lk;
    std::string why;
    lk.add_package(Package::load_file(source.path, &why));
    CHECK(lk.link());
    const auto& level = lk.packages().front()->name();
    LevelCollisionIdentity reference;
    CHECK(level_collision_identity(lk, level, "", &reference, &why, nullptr, 3));
    for (int mode : {0, 1, 2}) {
        LevelCollisionSourceHashes hashes;
        LevelCollisionWalk walk;
        LevelCollisionIdentity sliced;
        unsigned visits = 0;
        while (walk.phase != LevelCollisionWalk::Done && ++visits < 64) {
            const auto before = sliced.cost.package_bytes;
            CHECK(level_collision_identity(lk, level, "", &sliced, &why, &hashes, 3, true, nullptr, &walk, 1));
            CHECK(sliced.cost.package_bytes - before <= 16384);
            if (!mode || !sliced.cost.package_bytes || sliced.cost.package_bytes >= bytes.size()) continue;
            if (mode == 2) {
                bytes.push_back(1);
                source.write(bytes);
            }
            // A restore drains an unfinished read and still checks its original version.
            CHECK_EQ(level_collision_identity(lk, level, "", &sliced, &why, &hashes, 3, true, nullptr, &walk), mode == 1);
            if (mode == 2) {
                CHECK(sliced.digest.empty());
                return;
            }
        }
        CHECK(visits < 64);
        CHECK_EQ(sliced.cost.package_files, 1u);
        CHECK_EQ(sliced.cost.package_bytes, bytes.size());
        CHECK(sliced.key == reference.key && sliced.digest == reference.digest);
    }
    CHECK(false);  // the change during a read was never exercised
}

TEST(level_collision_identity_ignores_unrelated_residency_and_slot_ids) {
 amrtest::PkgBuilder one,two;
 auto raw_object=[](amrtest::PkgBuilder& b){int core=b.import("Core","Package",0,"Core");return b.import("Core","Class",core,"Object");};
 int cls_one=raw_object(one),cls_two=raw_object(two);
 one.add_export(cls_one,0,0,"MeshA");one.add_export(cls_one,0,0,"MeshB");two.add_export(cls_two,0,0,"Other");
 File first,second,config;first.write(one.build());second.write(two.build());config.write({1,2,3});
 Linker a,b;std::string err;
 a.add_package(Package::load_file(first.path,&err));a.add_package(Package::load_file(second.path,&err));CHECK(a.link());
 b.add_package(Package::load_file(second.path,&err));b.add_package(Package::load_file(first.path,&err));CHECK(b.link());
 auto* ap=a.packages()[0].get();auto* bp=b.packages()[1].get();
 Class component;component.name=names().make("StaticMeshComponent");
 for(int i=1;i<=2;++i){a.resolve(ap,i)->cls=&component;b.resolve(bp,i)->cls=&component;}
 LevelCollisionIdentity x,y;CHECK(level_collision_identity(a,ap->name(),config.path,&x,&err));
 CHECK(level_collision_identity(b,bp->name(),config.path,&y,&err));CHECK(x.key==y.key);CHECK(x.digest==y.digest);
 // Recycled slots must not leak into the placed-input reference snapshot.
 b.resolve(bp,1)->id+=1234;b.resolve(bp,2)->id+=4321;
 CHECK(level_collision_identity(b,bp->name(),config.path,&y,&err));CHECK(x.key==y.key);
 Linker alone;alone.add_package(Package::load_file(first.path,&err));CHECK(alone.link());
 auto* only=alone.packages()[0].get();for(int i=1;i<=2;++i)alone.resolve(only,i)->cls=&component;
 CHECK(level_collision_identity(alone,only->name(),config.path,&y,&err));CHECK(x.key==y.key);
 config.write({1,2,4});CHECK(level_collision_identity(b,bp->name(),config.path,&y,&err));CHECK(x.key!=y.key);
 // Same-size changed source content cannot use the old key.
 config.write({1,2,3});
 auto bytes=first.read();bytes.back()^=1;first.write(bytes);
 CHECK(level_collision_identity(a,ap->name(),config.path,&y,&err));CHECK(x.digest!=y.digest);
}
// Every level that arrives asks which of the other packages are levels too. Their tables never change.
TEST(level_collision_identity_reads_a_package_once_to_know_a_level) {
    const auto build = [](bool level, int objects) {
        amrtest::PkgBuilder pkg;
        const auto core = pkg.import("Core", "Package", 0, "Core");
        const auto cls = pkg.import("Core", "Class", core, "Object");
        pkg.add_export(0, 0, 0, "Script");  // a class of its own
        for (int i = 0; i < objects; ++i) pkg.add_export(cls, 0, 0, "Object" + std::to_string(i));
        if (level) {
            const auto engine = pkg.import("Core", "Package", 0, "Engine");
            pkg.add_export(pkg.import("Core", "Class", engine, "World"), 0, 0, "TheWorld");
        }
        return pkg.build();
    };
    File target, code, sibling;
    target.write(build(true, 3));
    code.write(build(false, 200));
    sibling.write(build(true, 40));
    std::string why;
    const auto load = [&](Linker& lk) {
        for (const auto* file : {&target, &code, &sibling}) lk.add_package(Package::load_file(file->path, &why));
        CHECK(lk.link());
        for (const auto& package : lk.packages()) {
            auto& summary = const_cast<PackageSummary&>(package->summary());
            summary.version = 536;
            summary.licensee = 43;
        }
    };
    Linker lk;
    load(lk);
    const auto name = [&](size_t i) { return lk.packages()[i]->name(); };
    CHECK(lk.package_has_fields(1) && lk.package_has_fields(2));
    LevelCollisionSourceHashes hashes;
    LevelCollisionIdentity first, again, other;
    CHECK(level_collision_identity(lk, name(0), "", &first, &why, &hashes, 3));
    std::vector<std::string> want{name(0), name(1)};
    std::sort(want.begin(), want.end());
    CHECK(first.sources == want);
    // The code package names no class World: 2 imports. The level: 4 imports, and its world is export 42.
    CHECK_EQ(first.cost.source_rows, 2u + 4u + 42u);
    CHECK(level_collision_identity(lk, name(0), "", &again, &why, &hashes, 3));
    CHECK_EQ(again.cost.source_rows, 0u);
    CHECK(again.key == first.key && again.digest == first.digest);
    // For another level only the package that nobody asked about is read.
    CHECK(level_collision_identity(lk, name(2), "", &other, &why, &hashes, 3));
    CHECK_EQ(other.cost.source_rows, 4u + 5u);

    // With no time left it stops after each package that it had to read, and comes to the same answer.
    Linker slow;
    load(slow);
    LevelCollisionIdentity stepped;
    LevelCollisionWalk walk;
    int steps = 0, reads = 0;
    while (walk.phase != LevelCollisionWalk::Done && ++steps < 50) {
        const auto rows = stepped.cost.source_rows;
        CHECK(level_collision_identity(slow, name(0), "", &stepped, &why, &hashes, 3, false, nullptr, &walk, 1));
        reads += stepped.cost.source_rows != rows;
    }
    CHECK_EQ(reads, 2);
    CHECK_EQ(stepped.cost.source_rows, first.cost.source_rows);
    CHECK(stepped.sources == first.sources && stepped.key == first.key);
}
TEST(level_collision_graph_reuses_class_bindings_but_not_live_references) {
    amrtest::PkgBuilder builder;
    const auto core = builder.import("Core", "Package", 0, "Core");
    const auto cls = builder.import("Core", "Class", core, "Object");
    for (int i = 0; i < 32; ++i) builder.add_export(cls, 0, 0, "Component" + std::to_string(i));
    File level_file, dep_file, cooked_file;
    level_file.write(builder.build());

    Linker linker;
    std::string error;
    linker.add_package(Package::load_file(level_file.path, &error));
    // The dependency should not be included as code. Use an ordinary export
    // with an imported class and assign a reflected collision property below.
    amrtest::PkgBuilder data;
    const auto dep_core = data.import("Core", "Package", 0, "Core");
    const auto dep_cls = data.import("Core", "Class", dep_core, "Object");
    data.add_export(dep_cls, 0, 0, "BodySetup");
    dep_file.write(data.build());
    linker.add_package(Package::load_file(dep_file.path, &error));
    CHECK(linker.link());
    auto* level = linker.packages()[0].get();
    auto* source = linker.packages()[1].get();
    Class reflected;
    Property reference;
    reference.name = names().make("BodySetup");
    reference.pk = PropKind::Object;
    reference.offset = 0;
    reflected.own_props.push_back(&reference);
    std::vector<Class*> original_classes;
    for (size_t i = 1; i <= 32; ++i) {
        auto* o = linker.resolve(level, i);
        original_classes.push_back(o->cls);
        o->cls = &reflected;
        o->props = static_cast<uint8_t*>(std::calloc(1, sizeof(Object*)));
    }
    LevelCollisionIdentity first, second;
    LevelCollisionSourceHashes hashes;
    CHECK(level_collision_identity(linker, level->name(), {}, &first, &error, &hashes, 3));
    CHECK_EQ(first.cost.graph_objects, 32u);
    CHECK_EQ(first.cost.graph_classes, 1u);
    CHECK_EQ(first.sources.size(), 1u);
    CollisionGeometry cook, loaded;
    geometry(cook);
    CHECK(cook.save_level_instanced(cooked_file.path, linker, first.key, first.sources, &error));

    auto* dep = linker.resolve(source, 1);
    std::memcpy(linker.resolve(level, 1)->props, &dep, sizeof dep);
    CHECK(level_collision_identity(linker, level->name(), {}, &second, &error, &hashes, 3));
    CHECK_EQ(second.cost.graph_objects, 33u);
    CHECK_EQ(second.cost.graph_classes, 1u);
    CHECK_EQ(second.cost.package_hits, 1u);
    CHECK_EQ(second.cost.package_files, 1u);
    CHECK_EQ(second.sources.size(), 2u);
    CHECK(!loaded.load_level_cooked(cooked_file.path, linker, second.key, second.sources, &error, 3));
    CHECK(!loaded.resident_block());
    for (size_t i = 1; i <= 32; ++i) {
        auto* o = linker.resolve(level, i);
        std::free(o->props);
        o->props = nullptr;
        o->cls = original_classes[i - 1];
    }
}
TEST(level_collision_identity_rejects_duplicate_package_names) {
    amrtest::PkgBuilder pkg;
    pkg.add_export(0, 0, 0, "Level");
    File source;
    source.write(pkg.build());
    Linker linker;
    std::string error;
    linker.add_package(Package::load_file(source.path, &error));
    linker.add_package(Package::load_file(source.path, &error));
    CHECK(linker.link());
    LevelCollisionIdentity identity;
    CHECK(!level_collision_identity(linker, linker.packages()[0]->name(), {},
                                      &identity, &error, nullptr, 3));
    CHECK(error.find("ambiguous collision level: ") == 0);
    CHECK(identity.key.empty());
}
TEST(alc3_source_pipeline_handles_short_reads_errors_and_exact_eof) {
    std::vector<uint8_t> data(1024 * 1024 + 57);
    uint32_t state = 0x54f7d139;
    for (auto& b : data) {
        state = state * 1664525u + 1013904223u;
        b = uint8_t(state >> 24);
    }
    Sha256 sha;
    sha.update(data.data(), data.size());
    const auto expected = sha.digest();
    CollisionSourceRead stream;
    size_t at = 0;
    auto short_read = [&](uint8_t* dst, size_t max) -> int64_t {
        const auto n = std::min(std::min(max, size_t(32719)), data.size()-at);
        std::memcpy(dst, data.data()+at, n);
        at += n;
        return int64_t(n);
    };
    for (bool pipeline : {false,true}) {
        at = 0;
        CHECK(stream.run(short_read, data.size(), pipeline));
        CHECK_EQ(stream.pipelined, pipeline);
        CHECK_EQ(stream.bytes, data.size());
        CHECK(stream.digest == expected);
        at = 0;
        CHECK(!stream.run(short_read, data.size()+1, pipeline));
        CHECK(stream.digest == Sha256Digest{});
        at = 0;
        CHECK(!stream.run(short_read, data.size()-1, pipeline));
        CHECK(stream.digest == Sha256Digest{});
        at = 0;
        CHECK(!stream.run([&](uint8_t* dst, size_t n) -> int64_t {
            return at ? -1 : short_read(dst, n);
        }, data.size(), pipeline));
        CHECK(stream.digest == Sha256Digest{});
    }
    // A small request after failure must not inherit state, nor start a worker.
    at = data.size();
    CHECK(stream.run(short_read, 0, true));
    CHECK(!stream.pipelined);
    CHECK(stream.digest == Sha256{}.digest());
}
TEST(alc3_trial_accepts_one_whole_index_only) {
    File index;
    const std::string alias = ME_TRIAL_REVISION;
    const std::string current = AMR_COLLISION_REVISION;
    const std::string other = alias == std::string(64, 'b') ? std::string(64, 'c') : std::string(64, 'b');
    auto record = [](const std::string& rev) {
        const std::string row(128, 'a');
        const std::string input = "ME-ALC-SAMPLES-1:" + rev + row;
        Sha256 sha;
        sha.update(input.data(), input.size());
        return row + sha256_hex(sha.digest()) + "\n";
    };
    auto valid = [&](const std::string& text) {
        std::ofstream(index.path, std::ios::binary) << text;
        LevelCollisionSourceHashes hashes;
        return hashes.open_samples(index.path);
    };
    CHECK(valid(record(current)));
    CHECK(!valid(record(other)));
    CHECK(!sealed_stream_core_revision(other));
    if (!alias.empty() && alias != current) {
        CHECK(sealed_stream_core_revision(alias));
        CHECK(!sealed_stream_retention_revision(alias));
        CHECK(valid(record(alias)));
        CHECK(valid("@" + alias + "\n" + record(alias)));
        CHECK(!valid("@" + current + "\n" + record(alias)));
        CHECK(!valid("@" + alias + "\n" + record(current)));
        CHECK(!valid(record(alias) + record(current)));
        CHECK(!valid(record(current) + record(alias)));
    }
}

TEST(alc3_tiny_source_duplicate_and_conflicting_samples) {
    File source, index;
    amrtest::PkgBuilder pkg;
    pkg.add_export(0, 0, 0, "Level");
    const auto data = pkg.build();
    CHECK(!data.empty() && data.size() < 4096);
    source.write(data);
    Sha256 sha;
    sha.update(data.data(), data.size());
    const auto digest = sha.digest();
    CHECK(LevelCollisionSourceHashes::append_sample(index.path, source.path, digest));
    CHECK(LevelCollisionSourceHashes::append_sample(index.path, source.path, digest));
    LevelCollisionSourceHashes hashes;
    CHECK(hashes.open_samples(index.path));
    LevelCollisionIdentity::Cost cost{};
    Sha256Digest actual{};
    uint64_t size = 0;
    CHECK(hashes.hash(source.path, &size, &actual, cost, false));
    CHECK(actual == digest);
    CHECK_EQ(size, data.size());
    CHECK_EQ(cost.sample_hits, 1u);
    CHECK_EQ(cost.sample_bytes, data.size());
    CHECK_EQ(cost.package_bytes, 0u);

    auto other = digest;
    other[0] ^= 1;
    CHECK(LevelCollisionSourceHashes::append_sample(index.path, source.path, other));
    LevelCollisionSourceHashes invalid;
    CHECK(!invalid.open_samples(index.path));
    cost = {};
    CHECK(invalid.hash(source.path, &size, &actual, cost, false));
    CHECK(actual == digest);
    CHECK_EQ(cost.package_bytes, data.size());
    CHECK_EQ(cost.sample_bytes, 0u);
}

TEST(alc3_me_sampled_sources_preserve_cook_keys_and_reject_stale_images) {
    File source, image;
    amrtest::TempDir dir("me-samples-XXXXXX");
    const auto index = dir.path + "/alc3.sources";
    const std::string pack(64, 'b');
    amrtest::PkgBuilder pkg;
    pkg.add_export(0, 0, 0, "Level");
    auto data = pkg.build();
    data.resize(65536, 0x55);
    source.write(data);
    Linker lk;
    std::string why;
    lk.add_package(Package::load_file(source.path, &why));
    CHECK(lk.link());
    if (lk.packages().empty()) return;
    const auto level = lk.packages().front()->name();
    LevelCollisionIdentity original, fast;
    CHECK(level_collision_identity(lk, level, {}, &original, &why, nullptr, 3));
    Sha256 sha;
    sha.update(data.data(), data.size());
    CHECK(LevelCollisionSourceHashes::append_sample(index, source.path, sha.digest()));
    auto identify = [&] {
        LevelCollisionSourceHashes hashes;
        hashes.open_me_sources(dir.path, pack);
        return level_collision_identity(lk, level, {}, &fast, &why, &hashes, 3);
    };
    CHECK(identify());
    CHECK(fast.key == original.key);
    CHECK_EQ(fast.cost.package_bytes, 0u);
    CHECK_EQ(fast.cost.sample_bytes, 3u * 4096);
    CollisionGeometry cooked, loaded;
    geometry(cooked);
    CHECK(cooked.save_level_instanced(image.path, lk, original.key, original.sources, &why));
    auto load = [&] { return loaded.load_level_cooked(image.path, lk, fast.key, fast.sources, &why, 3); };
    CHECK(load());
    // PkgBuilder places the package GUID at byte 69 after the tables.
    for (size_t offset : {size_t(0), size_t(69), data.size() / 2, data.size() - 1}) {
        auto changed = data;
        changed[offset] ^= 1;
        source.write(changed);
        CHECK(identify());
        CHECK(fast.key != original.key);
        CHECK(!load());
        CHECK(!loaded.resident_block());
    }
    source.write({1, 2, 3});
    CHECK(!identify());
    source.write(data);
    CHECK(identify());
    auto bytes = image.read();
    for (size_t offset : {size_t(4), size_t(128), bytes.size() - 1}) {
        auto corrupt = bytes;
        corrupt[offset] ^= 1;
        image.write(corrupt);
        CHECK(!load());
        CHECK(!loaded.resident_block());
    }
    std::ofstream(dir.path + "/alc3.strict").close();
    data[8192] ^= 1; // outside all three samples
    source.write(data);
    CHECK(identify());
    CHECK_EQ(fast.cost.package_bytes, data.size());
    CHECK(fast.key != original.key);
    std::ofstream(index, std::ios::app) << "truncated";
    LevelCollisionSourceHashes invalid;
    CHECK(!invalid.open_samples(index));
}

TEST(alc3_source_pipeline_keeps_key_and_warm_receipt_exact) {
    File source, receipt;
    amrtest::PkgBuilder pkg;
    pkg.add_export(0,0,0,"Level");
    auto payload = pkg.build();
    payload.resize(1024 * 1024 + 1, 0x2d);
    source.write(payload);
    const std::string seed="AMR-ALC-SOURCE-SEED-1\n", pack(64,'a');
    receipt.write({seed.begin(),seed.end()});
    Linker linker;
    std::string error;
    auto package = Package::load_file(source.path,&error);
    CHECK(package);
    if (!package) return;
    linker.add_package(std::move(package));
    CHECK(linker.link());
    const auto& level=linker.packages()[0]->name();
    LevelCollisionSourceHashes cold, warm, serial;
    LevelCollisionIdentity first, second, third;
    CHECK(cold.open_receipt(receipt.path,pack));
    CHECK(level_collision_identity(linker,level,{},&first,&error,&cold,3,true));
    CHECK_EQ(first.cost.pipeline_bytes,payload.size());
    CHECK_EQ(first.cost.package_bytes,payload.size());
    cold.save_receipt();
    CHECK(warm.open_receipt(receipt.path,pack));
    CHECK(level_collision_identity(linker,level,{},&second,&error,&warm,3,true));
    CHECK_EQ(second.cost.pipeline_bytes,0u);
    CHECK_EQ(second.cost.package_bytes,0u);
    CHECK_EQ(second.cost.receipt_hits,1u);
    CHECK(second.key == first.key);
    // The default stays synchronous even for ALC3.
    CHECK(level_collision_identity(linker,level,{},&third,&error,&serial,3));
    CHECK_EQ(third.cost.pipeline_bytes,0u);
    CHECK_EQ(third.cost.package_bytes,payload.size());
    CHECK(third.key == first.key);
    payload.back() ^= 1;
    source.write(payload);
    CHECK(level_collision_identity(linker,level,{},&second,&error,&warm,3,true));
    CHECK_EQ(second.cost.pipeline_bytes,payload.size());
    CHECK_EQ(second.cost.receipt_hits,0u);
    CHECK(second.key != first.key);
}
TEST(alc3_source_receipt_reuses_exact_key_without_reopening_packages) {
    File source, config, receipt, image;
    amrtest::PkgBuilder pkg;
    const int core=pkg.import("Core","Package",0,"Core");
    const int object=pkg.import("Core","Class",core,"Object");
    pkg.add_export(object,0,0,"Actor");
    source.write(pkg.build());
    config.write({1,2,3});
    const std::string seed="AMR-ALC-SOURCE-SEED-1\n", pack(64,'a');
    receipt.write({seed.begin(),seed.end()});
    Linker linker;
    std::string error;
    linker.add_package(Package::load_file(source.path,&error));
    CHECK(linker.link());
    const auto& level=linker.packages()[0]->name();
    LevelCollisionSourceHashes cold;
    CHECK(cold.open_receipt(receipt.path,pack));
    LevelCollisionIdentity original, next;
    CHECK(level_collision_identity(linker,level,config.path,&original,&error,&cold,3));
    CHECK_EQ(original.cost.package_files,1u);
    CHECK_EQ(original.cost.package_bytes,source.read().size());
    CHECK_EQ(original.cost.config_files,1u);
    CHECK(level_collision_identity(linker,level,config.path,&next,&error,&cold,3));
    CHECK(next.key==original.key);
    CHECK_EQ(next.cost.package_files+next.cost.config_files,0u);
    CHECK_EQ(next.cost.package_hits,1u);
    cold.save_receipt();
    {
        LevelCollisionSourceHashes warm;
        CHECK(warm.open_receipt(receipt.path,pack));
        CHECK(level_collision_identity(linker,level,config.path,&next,&error,&warm,3));
        CHECK_EQ(next.cost.package_files+next.cost.config_files,0u);
        CHECK_EQ(next.cost.package_bytes+next.cost.config_bytes,0u);
        CHECK_EQ(next.cost.receipt_hits,2u);
        CHECK(next.key==original.key);
        CollisionGeometry cooked, loaded;
        geometry(cooked);
        CHECK(cooked.save_level_instanced(image.path,linker,original.key,original.sources,&error));
        CHECK(loaded.load_level_cooked(image.path,linker,next.key,next.sources,&error,3));
        CHECK(cooked.same_triangles(loaded,&error));
        set_cooked_collision_flags(true);
        CHECK(level_collision_identity(linker,level,config.path,&next,&error,&warm,3));
        set_cooked_collision_flags(false);
        CHECK(!loaded.load_level_cooked(image.path,linker,next.key,next.sources,&error,3));
        CHECK(!loaded.resident_block());
        // Even a same-length edit with its old mtime restored must invalidate
        // a local POSIX receipt (ctime is the status-change timestamp).
        struct stat st{};
        CHECK_EQ(stat(source.path.c_str(),&st),0);
        const timespec dates[2]={
#ifdef __APPLE__
            st.st_atimespec,st.st_mtimespec
#else
            st.st_atim,st.st_mtim
#endif
        };
        auto bytes=source.read();
        bytes.back()^=1;
        source.write(bytes);
        CHECK_EQ(utimensat(AT_FDCWD,source.path.c_str(),dates,0),0);
        CHECK(level_collision_identity(linker,level,config.path,&next,&error,&warm,3));
        CHECK_EQ(next.cost.package_files,1u);
        CHECK(next.key!=original.key);
        CHECK(!loaded.load_level_cooked(image.path,linker,next.key,next.sources,&error,3));
    }
    const auto saved=receipt.read();
    constexpr char gate_revision[] = "52c38dc9a4994dc023b9d2dc1e40d25c4ebd5c9ccfdc54dd934cdf342ef0cf8c";
    if (sealed_stream_core_revision(gate_revision)) {
        auto legacy = saved;
        const auto start = std::strlen("AMR-ALC-SOURCE-RECEIPT-1\n");
        std::memcpy(legacy.data() + start, gate_revision, 64);
        receipt.write(legacy);
        LevelCollisionSourceHashes compatible;
        CHECK(compatible.open_receipt(receipt.path, pack));
        CHECK(!compatible.open_receipt(receipt.path, std::string(64, 'b')));
        legacy.back() ^= 1;
        receipt.write(legacy);
        CHECK(!compatible.open_receipt(receipt.path, pack));
    }
    receipt.write(saved);
    LevelCollisionSourceHashes invalid;
    CHECK(!invalid.open_receipt(receipt.path,std::string(64,'b')));
    auto corrupt=saved;
    corrupt.back()^=1;
    receipt.write(corrupt);
    CHECK(!invalid.open_receipt(receipt.path,pack));
    corrupt=saved;
    corrupt[std::string("AMR-ALC-SOURCE-RECEIPT-1\n").size()]^=1;
    receipt.write(corrupt);
    CHECK(!invalid.open_receipt(receipt.path,pack));
}
TEST(alc3_async_catalog_cannot_adopt_an_image_for_the_wrong_policy) {
    const amrtest::TempDir dir{"amr-alc-async-XXXXXX"};
    File config;
    config.write({1,2,3});
    const std::string source=dir.path+"/Level.upk", pack(64,'a');
    amrtest::PkgBuilder pkg;
    pkg.add_export(0,0,0,"Actor");
    const auto bytes=pkg.build();
    {
        std::ofstream out(source,std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    }
    Linker linker;
    std::string error;
    auto package=Package::load_file(source,&error);
    CHECK(package);
    if (!package) return;
    linker.add_package(std::move(package));
    CHECK(linker.link());
    LevelCollisionIdentity stale;
    set_cooked_collision_flags(true);
    const bool identified=level_collision_identity(linker,"Level",config.path,&stale,&error,nullptr,3);
    set_cooked_collision_flags(false);
    CHECK(identified);
    if (!identified) return;
    const auto name="Level-"+stale.digest+".alc";
    CollisionGeometry cooked;
    geometry(cooked);
    CHECK(cooked.save_level_instanced(dir.path+"/"+name,linker,stale.key,stale.sources,&error));
    const auto n=std::ifstream(dir.path+"/"+name,std::ios::binary|std::ios::ate).tellg();
    const auto row="Level "+name+" "+std::to_string(n)+"\n";
    Sha256 sha;
    sha.update(row.data(),row.size());
    std::ofstream(dir.path+"/async.idx")<<"AMR-ASYNC-COLLISION-1\n"<<pack<<'\n'<<sha256_hex(sha.digest())<<'\n'<<row;
    LevelCollisionWorld world;
    world.cache_dir=dir.path;
    world.coalesced=config.path;
    world.format=3;
    world.async_loader=std::make_unique<AsyncLevelLoader>(dir.path,dir.path,config.path,pack,3);
    CHECK(world.async_loader->error().empty());
    CHECK(world.async_loader->prefetch("Level"));
    CHECK(!world.add(linker,"Level",&error));
    CHECK(error=="async collision source/config/placed-input identity: Level");
    CHECK_EQ(world.size(),0u);
    CHECK_EQ(world.fallbacks(),0u);
}
TEST(level_collision_group_relocation_uses_source_names) {
 amrtest::PkgBuilder builder;builder.add_export(0,0,0,"Owner");builder.add_export(0,0,0,"Component");
 Linker a,b;std::string err;
 a.add_package(Package::load("Level",builder.build(),&err));CHECK(a.link());
 amrtest::PkgBuilder extra;extra.add_export(0,0,0,"Other");
 b.add_package(Package::load("Extra",extra.build(),&err));b.add_package(Package::load("Level",builder.build(),&err));CHECK(b.link());
 CollisionGeometry original,loaded;auto* p=a.packages()[0].get();auto* q=b.packages()[1].get();
 original.add_box({0,0,0},{1,1,1},a.resolve(p,1),a.resolve(p,2));original.finalize();
 File f;CHECK(original.save_level_cooked(f.path,a,key,{"Level"},&err));CHECK(loaded.load_level_cooked(f.path,b,key,{"Level"},&err));
 auto hit=loaded.line_trace({0,0,5},{0,0,-5});CHECK(hit.hit);CHECK(hit.actor==b.resolve(q,1));CHECK(hit.component==b.resolve(q,2));CHECK(hit.actor!=a.resolve(p,1));
}

TEST(level_collision_source_policy_separates_cache_identity) {
 Linker lk; std::vector<uint8_t> legacy, cooked, again;
 set_cooked_collision_flags(false); collision_cache_inputs(lk,{},&legacy,true);
 set_cooked_collision_flags(true); collision_cache_inputs(lk,{},&cooked,true);
 set_cooked_collision_flags(false); collision_cache_inputs(lk,{},&again,true);
 CHECK(legacy==again); CHECK(legacy!=cooked);
}

TEST(alc3_shared_mesh_roundtrip_rank_flags_and_original_ids) {
    Linker linker;
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core");
    const int object = pkg.import("Core", "Class", core, "Object");
    pkg.add_export(object, 0, 0, "Actor");
    pkg.add_export(object, 0, 0, "Component");
    File source, cache;
    source.write(pkg.build());
    std::string error;
    linker.add_package(Package::load_file(source.path, &error));
    CHECK(linker.link());
    const auto* package = linker.packages()[0].get();
    auto* actor = linker.resolve(package, 1);
    auto* component = linker.resolve(package, 2);
    Class actor_class, component_class;
    Property actor_enable, component_enable;
    actor_enable.name = names().make("bCollideActors");
    component_enable.name = names().make("CollideActors");
    for (auto* property : {&actor_enable, &component_enable}) {
        property->pk = PropKind::Bool;
        property->bool_mask = 4;
        property->elem_size = 4;
    }
    actor_class.own_props = {&actor_enable};
    component_class.own_props = {&component_enable};
    uint32_t actor_flags = 4, component_flags = 4;
    actor->cls = &actor_class;
    component->cls = &component_class;
    actor->props = reinterpret_cast<uint8_t*>(&actor_flags);
    component->props = reinterpret_cast<uint8_t*>(&component_flags);

    alc3::Cook cook;
    cook.meshes.push_back({
        {{{-6, -6, 0}, {6, -6, 0}, {0, 6, 0}}, CollisionSource::StaticMesh},
        {{{0, 6, 0}, {6, -6, 0}, {-6, -6, 0}}, CollisionSource::Convex}});
    CollisionGeometry flat, packed;
    flat.add_triangle({-20,-20,-4}, {20,-20,-4}, {0,20,-4});
    for (unsigned index = 0; index < 2; ++index) {
        const alc3::Placement placement{uint32_t(flat.triangle_count()), 2, 0,
            {.75f, .5f, 0.f, -.5f, .75f, 0.f, 0.f, 0.f, 1.f, float(index)*20.f, 0.f, 0.f},
            {-2.f, .25f, 4.f}};
        cook.placements.push_back(placement);
        for (const auto& tri : cook.meshes[0]) {
            Vec3 points[3];
            for (int c = 0; c < 3; ++c)
                points[c] = transform_collision_point<3>(placement.matrix, placement.scale, tri.p[c]);
            flat.add_triangle(points[0], points[1], points[2], actor, component, tri.source,
                              true, tri.source == CollisionSource::Convex);
        }
    }
    flat.finalize();

    const std::vector<std::string> sources{package->name()};
    CHECK(flat.save_level_instanced(cache.path, linker, key, sources, &error, &cook));
    PrivateCollision candidate;
    size_t budget = 32;
    CHECK(!candidate.prepare(cache.path, budget));
    CHECK_EQ(budget, 32u);
    budget = 1024*1024;
    CHECK(candidate.prepare(cache.path, budget));
    CHECK(budget < 1024*1024);
    LevelCollisionIdentity live;
    live.sources = sources;
    live.key = key;
    live.key[0] ^= 1;
    CHECK(!candidate.bind(linker, live));
    CHECK(!candidate.bound && !candidate.geometry);
    live.key = key;
    CHECK(candidate.prepare(cache.path, budget));
    auto worker = candidate.bind(linker, live);
    CHECK(worker && candidate.bound);
    CHECK(worker && flat.same_triangles(*worker, &error));
    CollisionGeometry sliced;
    CollisionGeometry::BindCursor cursor;
    CHECK(sliced.prepare_level_cooked(cache.path, key, &error, nullptr, {}, 0, 0, 3));
    CHECK(sliced.bind_level_cooked(linker, sources, &error, &cursor, 1));
    CHECK(cursor.group && !cursor.done);
    CHECK(sliced.bind_level_cooked(linker, sources, &error, &cursor));
    CHECK(cursor.done && flat.same_triangles(sliced, &error));
    CHECK(!packed.load_level_cooked(cache.path, linker, key, sources, &error));
    CHECK(packed.load_level_cooked(cache.path, linker, key, sources, &error, 3));
    CHECK(packed.is_instanced());
    CHECK_EQ(packed.stats().vertices, 6u);  // world residual + one shared mesh
    CHECK(flat.same_triangles(packed, &error));
    uint64_t stored, computed;
    bool contained;
    CHECK(packed.instanced_corner_hash(stored, computed, contained, &error));
    CHECK_EQ(stored, computed);
    CHECK(contained);
    auto compare = [](const CollisionHit& a, const CollisionHit& b) {
        CHECK_EQ(a.hit, b.hit);
        CHECK_EQ(a.triangle, b.triangle);
        CHECK(a.source == b.source);
        CHECK(a.actor == b.actor && a.component == b.component);
        CHECK(!std::memcmp(&a.time, &b.time, sizeof(float)));
        CHECK(!std::memcmp(&a.location, &b.location, sizeof(Vec3)));
        CHECK(!std::memcmp(&a.normal, &b.normal, sizeof(Vec3)));
    };
    for (float x : {0.f, 20.f}) {
        for (const Vec3 extent : {Vec3{}, Vec3{.1f, .1f, .1f}}) {
            compare(flat.line_trace({x,0,5}, {x,0,-6}, extent),
                    packed.line_trace({x,0,5}, {x,0,-6}, extent));
            CollisionHit a, b;
            CHECK(flat.point_check({x,0,0}, extent, &a));
            CHECK(packed.point_check({x,0,0}, extent, &b));
            CHECK(packed.point_check({x,0,0}, extent));
            compare(a,b);
        }
    }
    component_flags = 0;
    CHECK(packed.line_trace({0,0,5}, {0,0,-6}).component == nullptr);
    CHECK(!packed.point_check({0,0,0}, {}));
    CHECK(packed.line_trace({0,0,5}, {0,0,-6}, {}, component).component == component);
    component_flags = 4;
    actor_flags = 0;
    CHECK(packed.line_trace({0,0,5}, {0,0,-6}).component == nullptr);
    CHECK(packed.line_trace({0,0,5}, {0,0,-6}, {}, component).actor == actor);
    actor->props = nullptr;
    component->props = nullptr;
    actor->cls = nullptr;
    component->cls = nullptr;
}

TEST(alc3_window_overflow_preserves_other_meshes) {
    using Clip = alc3::WindowClip;
    Clip clip;
    clip.span = {128,128,224};
    clip.slots.resize(3);
    const Vec3 positions[] = {{-1,0,0},{1,0,0},{0,1,0}};
    const alc3::Triangle tri{{0,1,2},0,0,0,0,0};
    alc3::Instance in{};
    in.mesh_flags = alc3::kIdentity;
    alc3::Mesh mesh{};
    alc3::View view{};
    view.meshes = &mesh;
    alc3::Part part;
    part.vertices = positions;
    part.triangles = &tri;
    view.parts = &part;
    std::vector<alc3::Node> nodes;
    auto tree = [&](auto&& self, unsigned count) -> void {
        const auto i = nodes.size();
        nodes.push_back({{{-1,0,0},{1,1,0}},1u << alc3::kCountShift});
        if (count > 1) {
            self(self,count/2);
            nodes[i].link = uint32_t(nodes.size());
            self(self,count-count/2);
        }
    };
    auto build = [&](int slot, unsigned count) {
        nodes.clear();
        tree(tree,count);
        part.nodes = nodes.data();
        clip.build(clip.slots[slot],view,in);
    };
    build(1,64);
    CHECK(clip.slots[0].state == Clip::State::Pending);
    CHECK(clip.slots[1].state == Clip::State::Clipped);
    CHECK_EQ(clip.leaves.size(),64u);
    build(0,65);
    CHECK(clip.slots[0].state == Clip::State::Traverse);
    CHECK_EQ(clip.leaves.size(),64u);
    build(2,1);
    CHECK_EQ(clip.slots[2].first,64);
    CHECK_EQ(clip.slots[1].count,64);
    CHECK_EQ(clip.leaves.size(),65u);
}

TEST(alc3_window_keeps_a_needle_with_a_rounded_plane) {
    // The full ray kernel accepted this triangle at t = 0.4. The edges
    // are nearly parallel, so cancellation perturbs the plane normal.
    const Vec3 a{0x1.945a4ep+12f,-0x1.038972p+14f,-0x1.00b3bcp+11f};
    const Vec3 b{0x1.794f4ap+11f,-0x1.366dd2p+14f, 0x1.b11bep+8f};
    const Vec3 c{0x1.a9e67ep+11f,-0x1.30b25cp+14f, 0x1.32074cp+7f};
    const Vec3 center{0x1.ffe486p+11f,-0x1.27f46p+14f,-0x1.0e72b8p+8f};
    CHECK(alc3::WindowClip::touches(center,{128,128,224},a,b,c));
}

TEST(alc3_clipped_window_keeps_boundaries_slivers_and_mirrored_ties) {
    constexpr Vec3 span{128,128,224};
    auto touches = [&](Vec3 a, Vec3 b, Vec3 c) { return alc3::WindowClip::touches({}, span, a,b,c); };
    CHECK(touches({128,1,1},{128,3,1},{128,2,2}));
    CHECK(touches({0,0,0},{.0001f,0,0},{0,100,0}));
    CHECK(!touches({140,0,0},{140,10,0},{140,0,10}));
    CHECK(!touches({110,170,0},{170,110,0},{170,110,20}));
    CHECK(touches({129,0,0},{100129,0,0},{129,1,0}));

    Linker linker;
    LevelCollisionWorld world;
    CollisionGeometry flat;
    alc3::Cook cook;
    auto& mesh = cook.meshes.emplace_back();
    for (float x : {400.f, 0.f, 0.f, 500.f, 600.f, 700.f, 800.f, 900.f})
        mesh.push_back({{{x-3,-.001f,0}, {x+3,-.001f,0}, {x,.001f,0}}, CollisionSource::StaticMesh});
    const alc3::Placement p{0, uint32_t(mesh.size()), 0, {1,0,0, 0,1,0, 0,0,1, 0,0,0}, {-1,1,1}};
    cook.placements.push_back(p);
    for (const auto& t : mesh) {
        Vec3 v[3];
        for (int i = 0; i < 3; ++i) v[i] = transform_collision_point<3>(p.matrix,p.scale,t.p[i]);
        flat.add_triangle(v[0],v[1],v[2],nullptr,nullptr,t.source);
    }
    flat.finalize();
    File file;
    std::string error;
    CHECK(flat.save_level_instanced(file.path,linker,key,{},&error,&cook));
    auto packed = std::make_unique<CollisionGeometry>();
    CHECK(packed->load_level_cooked(file.path,linker,key,{},&error,3));
    CHECK(world.adopt("mirrored",std::move(packed)));
    for (float x : {0.f,-400.f,0.f}) {
        const Vec3 a{x,0,10}, b{x,0,-10};
        const auto full = world.level("mirrored")->line_trace(a,b,{});
        const auto local = world.trace(a,b,{});
        CHECK(full.hit && local.hit);
        CHECK_EQ(full.triangle,local.triangle);
        CHECK_EQ(full.mesh_triangle,local.mesh_triangle);
        CHECK_EQ(full.time,local.time);
    }
}

TEST(alc3_obstacle_hint_retests_filters_and_dies_with_the_level) {
    Linker linker;
    LevelCollisionWorld world;
    auto add = [&](float x) {
        CollisionGeometry flat;
        flat.add_triangle({x-5,-5,0}, {x+5,-5,0}, {x,5,0});
        flat.finalize();
        File file;
        std::string error;
        CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(file.path, linker, key, {}, &error, 3));
        CHECK(world.adopt("wall",std::move(level)));
    };
    bool enabled = true;
    CollisionActorFilter gate = [&](const Object*) { return enabled; };
    LineTraceQuery query;
    query.filter = &gate;
    auto blocked = [&](float x) {
        return world.ray_blocked({x,0,500},{x,0,-500},&query,nullptr,RayPurpose::Sight);
    };
    add(0);
    CHECK(blocked(0));
    CHECK(blocked(0));
    CHECK(!blocked(200));
    enabled = false;
    CHECK(!blocked(0));
    enabled = true;
    CHECK(blocked(0));
    world.drop("wall");
    CHECK(!blocked(0));
    add(200);
    CHECK(!blocked(0));
    CHECK(blocked(200));
}

// PC FKConvexElem::LineCheck (0x00dd2000) and UModel::LineCheck (0x00f0c3b0): a ray that starts
// inside a volume or in solid BSP touches at time 0. The way out is not a contact.
TEST(level_collision_ray_that_starts_in_a_volume_or_in_solid_bsp_touches_at_once) {
    Linker linker;
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core");
    const int object = pkg.import("Core", "Class", core, "Object");
    for (const char* name : {"Volume", "BrushComponent", "Level", "PairComponent"}) pkg.add_export(object, 0, 0, name);
    File source, cache;
    source.write(pkg.build());
    std::string error;
    linker.add_package(Package::load_file(source.path, &error));
    CHECK(linker.link());
    const auto* package = linker.packages()[0].get();
    auto* volume = linker.resolve(package, 1);
    auto* brush = linker.resolve(package, 2);
    auto* level = linker.resolve(package, 3);
    auto* pair = linker.resolve(package, 4);

    // Blocks of 20 units: a volume at x 0, one volume of two blocks at x 40 and 80, solid BSP at x 100.
    alc3::Cook cook;
    cook.meshes.resize(2);
    CollisionGeometry flat, packed;
    const auto block = [&](float x, Object* component, int mesh) {
        for (int axis = 0; axis < 3; ++axis)
            for (float side : {-10.f, 10.f}) {
                Vec3 q[4];
                const float u[] = {-10, 10, 10, -10}, w[] = {-10, -10, 10, 10};
                for (int i = 0; i < 4; ++i) {
                    float at[3];
                    at[axis] = side;
                    at[(axis + 1) % 3] = u[side > 0 ? i : 3 - i];
                    at[(axis + 2) % 3] = w[side > 0 ? i : 3 - i];
                    q[i] = {at[0] + x, at[1], at[2]};
                }
                for (int i = 1; i < 3; ++i) {
                    flat.add_triangle(q[0], q[i], q[i + 1], component ? volume : level, component,
                                      component ? CollisionSource::Brush : CollisionSource::Bsp, true, true);
                    if (component) cook.meshes[mesh].push_back({{q[0], q[i], q[i + 1]}, CollisionSource::Brush});
                }
            }
    };
    block(0, brush, 0);
    block(40, pair, 1);
    block(80, pair, 1);
    block(100, nullptr, 0);
    const float identity[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    for (uint32_t mesh : {0u, 1u}) {
        alc3::Placement placement{mesh * 12, 12 + mesh * 12, mesh, {}, {1, 1, 1}};
        std::copy(std::begin(identity), std::end(identity), std::begin(placement.matrix));
        cook.placements.push_back(placement);
    }
    flat.finalize();
    const std::vector<std::string> sources{package->name()};
    CHECK(flat.save_level_instanced(cache.path, linker, key, sources, &error, &cook));
    CHECK(packed.load_level_cooked(cache.path, linker, key, sources, &error, 3));
    CHECK_EQ(packed.triangle_count(), 48u);

    // The builder emits console packages. Only Mirror's Edge has this rule proven.
    auto& summary = const_cast<PackageSummary&>(package->summary());
    const auto console = summary;
    for (float x : {0.f, 100.f}) {
        const bool bsp = x > 0;
        const auto ray = [&](float from, float to, const LineTraceQuery* query = nullptr) {
            return packed.line_trace({x + 1, 2, from}, {x + 1, 2, to}, {}, nullptr, -2.f, false,
                                     SweepContact::Any, nullptr, query);
        };
        CHECK_NEAR(ray(5, -35).time, .375f, 1e-5f);
        summary.version = 536;
        summary.licensee = 43;
        for (float to : {-35.f, 35.f}) {
            const auto inside = ray(5, to);
            CHECK(inside.hit);
            CHECK_EQ(inside.time, 0.f);
            CHECK_NEAR(inside.location.z, 5.f, 1e-5f);
            CHECK_NEAR(inside.normal.z, to < 0 ? 1.f : -1.f, 1e-5f);
            CHECK(inside.source == (bsp ? CollisionSource::Bsp : CollisionSource::Brush));
            CHECK(inside.actor == (bsp ? level : volume));
            std::vector<CollisionHit> hits;
            LineTraceQuery query;
            query.hits = &hits;
            CHECK_EQ(ray(5, to, &query).time, 0.f);
            CHECK_EQ(hits.size(), 1u);
            if (hits.size() == 1) CHECK_EQ(hits[0].time, 0.f);
        }
        // Only the volume is known to hold a ray that also ends inside.
        CHECK_EQ(ray(5, -5).hit, !bsp);
        // From outside the face is the contact, and a ray through the whole block enters first.
        CHECK_NEAR(ray(30, 0).time, 2.f / 3, 1e-5f);
        CHECK_NEAR(ray(30, -30).time, 1.f / 3, 1e-5f);
        CHECK_NEAR(ray(30, -30).normal.z, 1.f, 1e-5f);
        CHECK(!ray(30, 12).hit);
        // On the face: inward it touches there.
        CHECK_EQ(ray(10, -30).time, 0.f);
        CHECK_NEAR(ray(10, -30).normal.z, 1.f, 1e-5f);
        // A box keeps its own rule.
        const auto me_box = packed.line_trace({x, 0, 30}, {x, 0, -30}, {1, 1, 1});
        CHECK_NEAR(me_box.time, 19.f / 60, 1e-5f);
        summary = console;
    }
    // The hollow of a volume that is not convex is outside it.
    summary.version = 536;
    summary.licensee = 43;
    CHECK(!packed.line_trace({60, 2, 5}, {60, 2, -35}).hit);
    CHECK_NEAR(packed.line_trace({60, 2, 5}, {100, 2, 5}).time, .25f, 1e-5f);
    summary = console;
}

TEST(alc3_short_sweeps_preserve_rank_and_read_live_filters) {
    Linker linker;
    LevelCollisionWorld world;
    auto add_floor = [&](const char* name, float x, float z) {
        CollisionGeometry flat;
        flat.add_triangle({x-8,-8,z}, {x+8,-8,z}, {x,8,z});
        flat.finalize();
        File file;
        std::string error;
        CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error));
        auto packed = std::make_unique<CollisionGeometry>();
        CHECK(packed->load_level_cooked(file.path, linker, key, {}, &error, 3));
        CHECK(world.adopt(name, std::move(packed)));
    };
    add_floor("far", 800.f, 1.f);
    add_floor("low", 0.f, 0.f);
    add_floor("tie", 0.f, 0.f);
    auto drop = [&](float x, const LineTraceQuery* q = nullptr) {
        return world.trace({x,0,10}, {x,0,-10}, {1,1,1}, nullptr, .6f, true,
                           SweepContact::Blocking, nullptr, q);
    };
    CHECK_EQ(drop(0).triangle, 1);
    bool allow = false;
    CollisionActorFilter gate = [&](const Object*) {
        // Recursion must not evict the outer query's candidate storage.
        for (int i = 0; i < 32; ++i) CHECK(!drop(1000.f + i * 300.f).hit);
        return allow;
    };
    LineTraceQuery q;
    q.filter = &gate;
    CHECK(!drop(0, &q).hit);
    allow = true;
    CHECK_EQ(drop(0, &q).triangle, 1);
    add_floor("high", 0.f, 3.f);
    CHECK_EQ(drop(0).triangle, 3);
    world.drop("far");
    CHECK_EQ(drop(0).triangle, 2);
    world.drop("high");
    CHECK_EQ(drop(0).triangle, 0);
    // Compare against a callback query over the full tree. Probe both
    // sides of cell boundaries and reuse the table past its capacity.
    LineTraceQuery full;
    full.accept = [](const void*, Object*, Object*, CollisionSource) { return true; };
    for (int i = 0; i < 80; ++i) {
        CHECK(!drop(130.f + i * 277.f).hit);
        const float x = float(i - 40) * .25f;
        const auto plain = drop(x, &full);
        const auto local = drop(x);
        CHECK_EQ(plain.hit, local.hit);
        CHECK_EQ(plain.triangle, local.triangle);
        CHECK_EQ(plain.time, local.time);
        CHECK_EQ(plain.normal.z, local.normal.z);
    }
    const Vec3 delta{0,0,-18};
    CHECK(world.trace({0,0,10}, {0,0,10}, {1,1,1}, nullptr, .6f, true,
                      SweepContact::Clearance, &delta).hit);
}

TEST(alc3_sweep_memo_isolated_by_level_and_cleared_on_slot_reuse) {
    Linker linker;
    LevelCollisionWorld world;
    auto floor = [&](const char* name, float z) {
        CollisionGeometry flat;
        flat.add_triangle({-8,-8,z}, {8,-8,z}, {0,8,z});
        flat.finalize();
        File file;
        std::string error;
        CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(file.path, linker, key, {}, &error, 3));
        CHECK(world.adopt(name, std::move(level)));
    };
    auto drop = [&] {
        return world.trace({0,0,10}, {0,0,-10}, {1,1,1}, nullptr, .6f, true, SweepContact::Blocking, nullptr);
    };
    // Same query and placement index. Only the owning level differs.
    floor("low", 0);
    floor("high", 3);
    const auto high = drop();
    CHECK(high.hit && high.triangle == 1);
    CHECK_EQ(drop().time, high.time);
    world.drop("high");
    const auto low = drop();
    CHECK(low.hit && low.time > high.time);
    world.drop("low");
    floor("replacement", 5);  // Reuses level slot zero with the same sweep key.
    const auto replacement = drop();
    CHECK(replacement.hit && replacement.triangle == 0 && replacement.time < high.time);
    CHECK_EQ(drop().time, replacement.time);
}

TEST(alc3_short_sweeps_project_each_shared_placement_in_its_own_frame) {
    Linker linker;
    LevelCollisionWorld world;
    for (float height : {0.f, 3.25f, -2.5f}) {
        // More than six local faces forces child box projections as well
        // as face transforms. Share one sloped mesh between two placements.
        alc3::Cook cook;
        auto& mesh = cook.meshes.emplace_back();
        for (int i = 0; i < 12; ++i) {
            const float x = 4.f * i;
            mesh.push_back({{{x-2,-3,0}, {x+2,-3,1}, {x,3,0}}, CollisionSource::StaticMesh});
        }
        CollisionGeometry flat;
        for (float side : {1.f, -1.f}) {
            const alc3::Placement placement{uint32_t(flat.triangle_count()), uint32_t(mesh.size()), 0,
                {0,1,0, -1,0,0, 0,0,1, 21.f*side,-16,height+side}, {1.5f,side,2.f}};
            cook.placements.push_back(placement);
            for (const auto& tri : mesh) {
                Vec3 corners[3];
                for (int i = 0; i < 3; ++i)
                    corners[i] = transform_collision_point<3>(placement.matrix, placement.scale, tri.p[i]);
                flat.add_triangle(corners[0], corners[1], corners[2], nullptr, nullptr, tri.source);
            }
        }
        flat.finalize();
        File file;
        std::string error;
        CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error, &cook));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(file.path, linker, key, {}, &error, 3));
        CHECK(level->is_instanced());
        CHECK_EQ(level->stats().vertices, 36u);
        CHECK(world.adopt("stairs", std::move(level)));
        for (int j = 0; j < 5; ++j) {
            for (int i = 0; i < 12; ++i) for (float side : {1.f, -1.f}) {
                const Vec3 from{21.f * side, 6.f * i - 16.f, 20.f * side};
                const Vec3 to{from.x, from.y, -from.z};
                const Vec3 extent = j % 2 ? Vec3{.25f, .25f, .5f} : Vec3{};
                const auto ref = world.level("stairs")->line_trace(
                    from, to, extent, nullptr, -2.f, true, SweepContact::Blocking);
                const auto actual = world.trace(
                    from, to, extent, nullptr, -2.f, true, SweepContact::Blocking);
                CHECK(ref.hit && actual.hit);
                CHECK_EQ(ref.triangle, actual.triangle);
                CHECK(!std::memcmp(&actual.time, &ref.time, sizeof(float)));
                CHECK(!std::memcmp(&actual.location, &ref.location, sizeof(Vec3)));
                CHECK(!std::memcmp(&actual.normal, &ref.normal, sizeof(Vec3)));

                // Short two-sided movement probes use the same local list.
                // Compare against a direct TLAS walk with the live callback
                // alternately rejecting and accepting the same placement.
                bool enabled = (j & 2) != 0;
                LineTraceQuery query;
                query.context = &enabled;
                query.accept = [](const void* ctx, Object*, Object*, CollisionSource) {
                    return *static_cast<const bool*>(ctx);
                };
                const auto full = world.level("stairs")->line_trace(
                    from, to, extent, nullptr, -2.f, false, SweepContact::Any, nullptr, &query);
                const auto local = world.trace(
                    from, to, extent, nullptr, -2.f, false, SweepContact::Any, nullptr, &query);
                CHECK_EQ(local.hit, enabled);
                CHECK_EQ(local.hit, full.hit);
                CHECK_EQ(local.triangle, full.triangle);
                CHECK_EQ(local.mesh_triangle, full.mesh_triangle);
                CHECK(local.actor == full.actor);
                CHECK(local.component == full.component);
                CHECK(local.material_interface == full.material_interface);
                CHECK(!std::memcmp(&local.time, &full.time, sizeof(float)));
                CHECK(!std::memcmp(&local.location, &full.location, sizeof(Vec3)));
                CHECK(!std::memcmp(&local.normal, &full.normal, sizeof(Vec3)));
            }
        }
        world.drop("stairs");
    }
}

TEST(alc3_pose_blocks_check_each_word_and_only_the_bound_flags) {
    MoverPoseBlocks blocks;
    std::array<uint8_t,65> a{}, c{};
    const auto bind = [&](int local, unsigned flags) {
        blocks.bind(1,13,33,37,49,1,13,25,local, (45u<<5)+1, (45u<<5)+2, flags);
        blocks.capture(a.data(), c.data());
    };
    bind(29,(45u<<5)+3);
    CHECK(blocks.matches(a.data(),c.data()));
    auto change = [&](uint8_t& byte, uint8_t bit, bool expected) {
        byte ^= bit;
        CHECK_EQ(blocks.matches(a.data(),c.data()),expected);
        byte ^= bit;
    };
    for (int i=1; i<25; ++i) change(a[i],128,false);
    for (int i=33; i<61; ++i) change(a[i],128,false);
    for (int i=1; i<41; ++i) change(c[i],128,false);
    for (int bit=0; bit<8; ++bit) change(c[45],uint8_t(1u<<bit),bit==0 || bit>3);
    change(a[30],1,true);
    CHECK(!blocks.matches(nullptr,c.data()));
    bind(30,(45u<<5)+3);
    CHECK(!blocks.ready);
    bind(29,(49u<<5)+3);
    CHECK(!blocks.ready);
    bind(29,UINT32_MAX);
    CHECK(!blocks.ready);
}

// Casts longer than a step have wider windows. Start them all over a rough
// floor, so that some reuse a window and some reach right up to its border.
TEST(alc3_wide_windows_give_what_the_full_tree_gives) {
    Linker linker;
    LevelCollisionWorld world;
    CollisionGeometry flat;
    alc3::Cook cook;
    const auto height = [](int x, int y) { return float((x * 7 + y * 13) & 31); };
    for (int tile = 0; tile < 16; ++tile) {
        auto& mesh = cook.meshes.emplace_back();
        const float ox = float(tile % 4) * 256 - 512, oy = float(tile / 4) * 256 - 512;
        for (int x = 0; x < 8; ++x)
            for (int y = 0; y < 8; ++y) {
                const auto at = [&](int i, int j) {
                    return Vec3{float(i) * 32, float(j) * 32, height(int(ox) / 32 + i, int(oy) / 32 + j)};
                };
                for (const auto& t : {std::array<Vec3, 3>{at(x, y), at(x + 1, y), at(x, y + 1)},
                                      std::array<Vec3, 3>{at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)}}) {
                    mesh.push_back({{t[0], t[1], t[2]}, CollisionSource::StaticMesh});
                    const auto put = [&](Vec3 v) { return Vec3{v.x + ox, v.y + oy, v.z}; };
                    flat.add_triangle(put(t[0]), put(t[1]), put(t[2]), nullptr, nullptr, CollisionSource::StaticMesh);
                }
            }
        cook.placements.push_back({uint32_t(tile) * 128, uint32_t(mesh.size()), uint32_t(tile),
                                   {1,0,0, 0,1,0, 0,0,1, ox,oy,0}, {1,1,1}});
    }
    flat.finalize();
    File file;
    std::string error;
    CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error, &cook));
    auto packed = std::make_unique<CollisionGeometry>();
    CHECK(packed->load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(world.adopt("floor", std::move(packed)));
    uint32_t state = 7;
    const auto random = [&](float lo, float hi) {
        state = state * 1664525u + 1013904223u;
        return lo + (hi - lo) * float(state >> 8) / 16777216.f;
    };
    int hits = 0, misses = 0, differences = 0;
    for (int i = 0; i < 4000; ++i) {
        // Eight casts from almost the same place, then a jump.
        static Vec3 from;
        if (i % 8 == 0) from = {random(-300, 300), random(-300, 300), random(8, 60)};
        from.x += random(-20, 20);
        const Vec3 to{from.x + random(-224, 224), from.y + random(-224, 224), from.z + random(-30, 20)};
        const Vec3 box = i % 3 ? Vec3{2, 2, 5} : Vec3{};
        const auto full = world.level("floor")->line_trace(from, to, box);
        const auto near = world.trace(from, to, box);
        ++(full.hit ? hits : misses);
        differences += full.hit != near.hit || full.triangle != near.triangle || full.time != near.time ||
                       std::memcmp(&full.normal, &near.normal, sizeof(Vec3)) != 0;
    }
    CHECK(hits > 500 && misses > 500);
    CHECK_EQ(differences, 0);
}

// The compact row of a mover stands for its live pose. Write each word it
// stands for, directly, and compare with a level that was loaded a moment ago.
TEST(alc3_mover_rows_see_each_live_word_and_follow_removal) {
    Linker linker;
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core");
    const int object = pkg.import("Core", "Class", core, "Object");
    for (int i = 0; i < 3; ++i) {
        pkg.add_export(object, 0, 0, ("Mover" + std::to_string(i)).c_str());
        pkg.add_export(object, 0, 1 + 2 * i, "Component");
    }
    File source, cache;
    source.write(pkg.build());
    std::string error;
    linker.add_package(Package::load_file(source.path, &error));
    CHECK(linker.link());
    const auto* package = linker.packages()[0].get();
    auto& summary = const_cast<PackageSummary&>(package->summary());
    summary.version = 536;  // the movers of this game have the complete transform
    summary.licensee = 43;

    struct ActorPose { Vec3 location; Rot3 rotation; float scale; Vec3 axes, pivot; uint32_t flags; };
    struct LocalPose { uint32_t absolute; Vec3 translation; Rot3 rotation; float scale; Vec3 axes; };
    std::vector<std::unique_ptr<Property>> fields;
    const auto field = [&](const char* name, PropKind kind, int size, size_t offset, uint32_t mask = 0) {
        auto p = std::make_unique<Property>();
        p->name = names().make(name);
        p->pk = kind;
        p->elem_size = size;
        p->offset = int(offset);
        p->bool_mask = mask;
        fields.push_back(std::move(p));
        return fields.back().get();
    };
    Class actor_class, component_class;
    Class moving;  // the parent of InterpActor and KActor
    moving.name = names().make("DynamicSMActor");
    actor_class.name = names().make("InterpActor");
    actor_class.super = &moving;
    const auto s12 = [&](const char* name, size_t at) { return field(name, PropKind::Struct, 12, at); };
    const auto s4 = [&](const char* name, size_t at) { return field(name, PropKind::Float, 4, at); };
    actor_class.own_props = {s12("Location", offsetof(ActorPose, location)), s12("Rotation", offsetof(ActorPose, rotation)),
        s4("DrawScale", offsetof(ActorPose, scale)), s12("DrawScale3D", offsetof(ActorPose, axes)),
        s12("PrePivot", offsetof(ActorPose, pivot)),
        field("bCollideActors", PropKind::Bool, 4, offsetof(ActorPose, flags), 4)};
    component_class.own_props = {s12("Translation", offsetof(LocalPose, translation)),
        s12("Rotation", offsetof(LocalPose, rotation)), s4("Scale", offsetof(LocalPose, scale)),
        s12("Scale3D", offsetof(LocalPose, axes)), field("AbsoluteTranslation", PropKind::Bool, 4, 0, 1),
        field("AbsoluteRotation", PropKind::Bool, 4, 0, 2), field("AbsoluteScale", PropKind::Bool, 4, 0, 4)};

    ActorPose poses[3];
    LocalPose locals[3];
    Object *actors[3], *components[3];
    alc3::Cook cook;
    const alc3::LocalTriangle triangle{{{-20,-20,0}, {20,-20,0}, {0,20,4}}, CollisionSource::StaticMesh};
    cook.meshes.push_back({triangle});
    CollisionGeometry flat;
    for (int i = 0; i < 3; ++i) {
        actors[i] = linker.resolve(package, 1 + 2 * i);
        components[i] = linker.resolve(package, 2 + 2 * i);
        CHECK(components[i]->outer == actors[i]);
        const float x = float(i) * 100;
        poses[i] = {{x, 0, 0}, {}, 1.f, {1,1,1}, {}, 4};
        locals[i] = {0, {}, {}, 1.f, {1,1,1}};
        actors[i]->cls = &actor_class;
        actors[i]->props = reinterpret_cast<uint8_t*>(&poses[i]);
        components[i]->cls = &component_class;
        components[i]->props = reinterpret_cast<uint8_t*>(&locals[i]);
        cook.placements.push_back({uint32_t(i), 1, 0, {1,0,0, 0,1,0, 0,0,1, x,0,0}, {1,1,1}});
        flat.add_triangle({x-20,-20,0}, {x+20,-20,0}, {x,20,4}, actors[i], components[i], triangle.source);
    }
    flat.finalize();
    const std::vector<std::string> sources{package->name()};
    CHECK(flat.save_level_instanced(cache.path, linker, key, sources, &error, &cook));
    CollisionGeometry kept;
    CHECK(kept.load_level_cooked(cache.path, linker, key, sources, &error, 3));
    int differences = 0, hits = 0, unseen = 0, left_out = 0;
    std::vector<CollisionGeometry::MarkedGeometry> places;
    const auto mover_marks = [](const Object* o) -> uint8_t { return o && o->cls && o->cls->name == names().make("InterpActor"); };
    const auto named = [&](const Object* actor, const Vec3& a, const Vec3& b) {
        static const Object* wanted;
        wanted = actor;
        places.clear();
        kept.marked_geometry([](const Object* o) -> uint8_t { return o && o == wanted; }, places);
        return std::any_of(places.begin(), places.end(), [&](const auto& at) { return kept.line_near(at, a, b); });
    };
    const auto compare = [&] {
        CollisionGeometry fresh;
        CHECK(fresh.load_level_cooked(cache.path, linker, key, sources, &error, 3));
        for (float x = -24; x < 240; x += 6)
            for (const float y : {-12.f, 5.f}) {
                const Vec3 a{x, y, 60}, b{x, y, -60};
                const auto now = kept.line_trace(a, b), want = fresh.line_trace(a, b);
                hits += want.hit;
                // A line that meets a mover also comes near one of the places that the level names for him now.
                unseen += want.hit && !named(want.actor, a, b);
                left_out += !named(actors[0], a, b);
                differences += now.hit != want.hit || now.time != want.time || now.actor != want.actor ||
                               std::memcmp(&now.normal, &want.normal, sizeof(Vec3)) != 0;
            }
    };
    compare();
    CHECK(hits > 20);
    CHECK(left_out > hits);
    places.clear();
    kept.marked_geometry(mover_marks, places);
    CHECK_EQ(places.size(), size_t(3));
    for (int i = 0; i < 3; ++i) {
        const auto pose = poses[i];
        const auto local = locals[i];
        const auto back = [&] { poses[i] = pose; locals[i] = local; };
        for (int k = 0; k < 3; ++k) {
            const float shift = 3.f + float(k);
            (&poses[i].location.x)[k] += shift; compare(); back(); compare();
            (&poses[i].axes.x)[k] = 1.5f; compare(); back(); compare();
            (&poses[i].pivot.x)[k] = shift; compare(); back(); compare();
            (&locals[i].translation.x)[k] = shift; compare(); back(); compare();
            (&locals[i].axes.x)[k] = .5f; compare(); back(); compare();
            (&poses[i].rotation.pitch)[k] = 5000; compare(); back(); compare();
            (&locals[i].rotation.pitch)[k] = 5000; compare(); back(); compare();
        }
        poses[i].scale = 1.25f; compare(); back(); compare();
        locals[i].scale = .75f; compare(); back(); compare();
        poses[i].location.x += 9; locals[i].absolute = 1; compare(); back(); compare();
        poses[i].flags = 0; compare(); back(); compare();
        // The object takes another block of properties at the same place.
        ActorPose other = pose;
        other.location.z = 7;
        actors[i]->props = reinterpret_cast<uint8_t*>(&other); compare();
        actors[i]->props = reinterpret_cast<uint8_t*>(&poses[i]); compare();
    }
    CHECK_EQ(differences, 0);
    CHECK_EQ(unseen, 0);
    // Under a mark the last look at the movers counts until a store is told.
    {
        const auto top = [&] { return kept.line_trace({0,-12,60}, {0,-12,-60}); };
        const auto tell = [&] { note_mover_store(actors[0], false); };
        const float rest = top().location.z;
        {
            const MoverMarkScope tick;
            CHECK_EQ(top().location.z, rest);
            poses[0].location.z += 9;
            CHECK_EQ(top().location.z, rest);  // nobody has told it
            tell();
            CHECK(top().location.z > rest + 8.5f);
            poses[0].location.z -= 9;
            note_mover_store(components[0], false);  // a part of the mover counts as well
            CHECK_EQ(top().location.z, rest);
            poses[0].flags = 0;
            tell();
            CHECK(!top().hit);
            poses[0].flags = 4;
            tell();
            CHECK_EQ(top().location.z, rest);
            note_mover_store(actors[0], true);  // lent: the holder stores without a word
            poses[0].location.z += 9;
            CHECK(top().location.z > rest + 8.5f);
            tell();  // and nothing is kept until the tick ends
            poses[0].location.z -= 9;
            CHECK_EQ(top().location.z, rest);
        }
        {
            const MoverMarkScope next;  // the first query of a tick reads all
            CHECK_EQ(top().location.z, rest);
        }
        {
            const MoverMarkScope next;
            poses[0].location.z += 9;
            CHECK(top().location.z > rest + 8.5f);
            poses[0].location.z -= 9;
        }
        CHECK_EQ(top().location.z, rest);  // no mark outside of a tick
        const MoverMarkScope tick;
        CHECK(top().hit);
        kept.remove_objects({actors[0], components[0]});
        CHECK(!top().hit);
        compare();
    }
    // The rows of the movers behind a removed one move up with them.
    kept.remove_objects({actors[0], components[0]});
    CHECK(!kept.line_trace({0,-12,60}, {0,-12,-60}).hit);
    poses[2].location.z = 9;
    CHECK(kept.line_trace({100,-12,60}, {100,-12,-60}).actor == actors[1]);
    CHECK(kept.line_trace({200,-12,60}, {200,-12,-60}).actor == actors[2]);
    CHECK(kept.line_trace({200,-12,60}, {200,-12,-60}).location.z > 8.5f);
    for (int i = 0; i < 3; ++i) {
        actors[i]->props = components[i]->props = nullptr;
        actors[i]->cls = components[i]->cls = nullptr;
    }
}

TEST(alc3_live_mover_rechecks_pose_bits_after_direct_writes) {
    Linker linker;
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core");
    const int object = pkg.import("Core", "Class", core, "Object");
    pkg.add_export(object, 0, 0, "Mover");
    pkg.add_export(object, 0, 1, "Component");
    File source, cache;
    source.write(pkg.build());
    std::string error;
    linker.add_package(Package::load_file(source.path, &error));
    CHECK(linker.link());
    const auto* package = linker.packages()[0].get();
    auto* actor = linker.resolve(package, 1);
    auto* component = linker.resolve(package, 2);
    CHECK(component->outer == actor);
    Class actor_class, component_class;
    Class moving;  // the parent of InterpActor and KActor
    moving.name = names().make("DynamicSMActor");
    actor_class.name = names().make("InterpActor");
    actor_class.super = &moving;
    Property location, scale;
    for (auto* property : {&location, &scale}) {
        property->pk = PropKind::Struct;
        property->elem_size = sizeof(Vec3);
    }
    location.name = names().make("Location");
    scale.name = names().make("Scale3D");
    Property collision;
    collision.name = names().make("bCollideActors");
    collision.pk = PropKind::Bool;
    collision.elem_size = 4;
    collision.offset = sizeof(Vec3);
    collision.bool_mask = 4;
    actor_class.own_props = {&location, &collision};
    component_class.own_props = {&scale};
    struct { Vec3 location; uint32_t flags; } live_pose{{30, 0, 0}, 4};
    auto& live_location = live_pose.location;
    Vec3 live_scale{1, 1, 1};
    actor->cls = &actor_class;
    actor->props = reinterpret_cast<uint8_t*>(&live_pose);
    component->cls = &component_class;
    component->props = reinterpret_cast<uint8_t*>(&live_scale);

    const alc3::LocalTriangle triangle{{{-6,-6,0}, {6,-6,0}, {0,6,0}}, CollisionSource::StaticMesh};
    alc3::Cook cook;
    cook.meshes.push_back({triangle});
    cook.placements.push_back({0, 1, 0, {1,0,0, 0,1,0, 0,0,1, 30,0,0}, {1,1,1}});
    CollisionGeometry flat, packed;
    flat.add_triangle({24,-6,0}, {36,-6,0}, {30,6,0}, actor, component, triangle.source);
    flat.finalize();
    const std::vector<std::string> sources{package->name()};
    CHECK(flat.save_level_instanced(cache.path, linker, key, sources, &error, &cook));
    CHECK(packed.load_level_cooked(cache.path, linker, key, sources, &error, 3));

    const auto ray = [&](float x) { return packed.line_trace({x,0,10}, {x,0,-10}); };
    CHECK(ray(30).actor == actor);
    CHECK(ray(30).actor == actor);

    // Rebind a complete actor layout so the stationary fast path is
    // exercised as well as the partial/default layout above.
    struct Transform {
        Vec3 location;
        uint32_t flags;
        Rot3 rotation;
        float scale;
        Vec3 scale3d;
    } transform{live_location, 4, {}, 1.f, {1,1,1}};
    Class complete;
    complete.name = actor_class.name;
    Property rotation, uniform, axes;
    rotation.name = names().make("Rotation");
    rotation.pk = PropKind::Struct;
    rotation.elem_size = sizeof(Rot3);
    rotation.offset = offsetof(Transform, rotation);
    uniform.name = names().make("DrawScale");
    uniform.pk = PropKind::Float;
    uniform.elem_size = sizeof(float);
    uniform.offset = offsetof(Transform, scale);
    axes.name = names().make("DrawScale3D");
    axes.pk = PropKind::Struct;
    axes.elem_size = sizeof(Vec3);
    axes.offset = offsetof(Transform, scale3d);
    complete.own_props = {&location, &collision, &rotation, &uniform, &axes};
    actor->cls = &complete;
    actor->props = reinterpret_cast<uint8_t*>(&transform);
    for (int i = 0; i < 16; ++i) {
        transform.location.z = float(i % 5);
        transform.rotation.yaw = i * 4096;
        transform.scale = i & 1 ? 2.f : 1.f;
        transform.scale3d.x = i & 2 ? .5f : 1.f;
        const auto fresh = ray(30);
        const auto cached = ray(30);
        CHECK(fresh.hit && cached.hit && cached.actor == actor && cached.component == component);
        CHECK_EQ(fresh.time, cached.time);
        CHECK(std::memcmp(&fresh.location, &cached.location, sizeof(Vec3)) == 0);
        CHECK(std::memcmp(&fresh.normal, &cached.normal, sizeof(Vec3)) == 0);
        CHECK(fresh.material_interface == cached.material_interface);
        CHECK(fresh.producer_phys_material == cached.producer_phys_material);
    }
    transform = {live_location, 4, {}, 1.f, {1,1,1}};
    CHECK(!ray(35).hit);
    transform.scale3d.x = 2.f;
    CHECK(ray(35).hit);
    transform.scale = .5f;
    CHECK(!ray(35).hit);
    actor->cls = &actor_class;
    actor->props = reinterpret_cast<uint8_t*>(&live_pose);
    live_location = {1030, 0, 2};  // beyond the cooked TLAS, in the same tick
    CHECK(!ray(30).hit);
    CHECK(ray(1030).component == component);
    CHECK_EQ(ray(1030).time, 0.4f);
    CHECK(!packed.point_check({1035,-2,2}, {}));
    live_scale.x = 2;
    CHECK(packed.point_check({1035,-2,2}, {}));

    // A nested query can refresh the cached pose. The outer query keeps its
    // original candidate, exactly as with a freshly transformed instance.
    struct Context { CollisionGeometry* packed; Vec3* location; } context{&packed, &live_location};
    LineTraceQuery filter;
    filter.context = &context;
    filter.accept = [](const void* input, Object*, Object*, CollisionSource) {
        const auto& ctx = *static_cast<const Context*>(input);
        ctx.location->z = 6;
        const auto hit = ctx.packed->line_trace({1030,0,10}, {1030,0,-10});
        CHECK(hit.hit);
        CHECK_EQ(hit.time, 0.2f);
        return true;
    };
    const auto outer = packed.line_trace({1030,0,10}, {1030,0,-10}, {}, nullptr, -2.f, false,
                                         SweepContact::Any, nullptr, &filter);
    CHECK(outer.hit);
    CHECK_EQ(outer.time, 0.4f);
    CHECK_EQ(ray(1030).time, 0.2f);
    // A cached window without a static surface must still test a door
    // which moves into it, even if it is far outside its authored box.
    LevelCollisionWorld world;
    auto live = std::make_unique<CollisionGeometry>();
    CHECK(live->load_level_cooked(cache.path, linker, key, sources, &error, 3));
    Vec3 low{}, high{};
    CHECK(!world.component_box(component, &low, &high));
    CHECK(world.adopt("door", std::move(live)));
    CHECK(world.component_box(component, &low, &high));
    const float old_x = low.x;
    live_location.x += 64.f;
    CHECK(world.component_box(component, &low, &high));
    CHECK_NEAR(low.x, old_x + 64.f, .001f);
    live_location.x -= 64.f;
    world.drop("door");
    CHECK(!world.component_box(component, &low, &high));
    live = std::make_unique<CollisionGeometry>();
    CHECK(live->load_level_cooked(cache.path, linker, key, sources, &error, 3));
    CHECK(world.adopt("door", std::move(live)));
    CHECK(world.component_box(component, &low, &high));
    auto drop = [&] {
        return world.trace({2030,0,10}, {2030,0,-10}, {1,1,1}, nullptr, .6f, true,
                           SweepContact::Blocking);
    };
    CHECK(!drop().hit);
    auto blocked = [&] {
        return world.ray_blocked({2030,0,40},{2030,0,-40},nullptr,actor,RayPurpose::Visibility);
    };
    live_location.x = 2030.f;
    CHECK(blocked());
    live_location.x = 1030.f;
    CHECK(!blocked());
    live_location.x = 2030.f;
    CHECK(drop().component == component);
    live_location.z = 0.f;
    CHECK_NEAR(drop().time, .45f, .001f);
    LineTraceQuery batch;
    auto probe = [&] {
        return world.trace({2030,0,10}, {2030,0,-10}, {1,1,1}, nullptr, .6f, true,
                           SweepContact::Blocking, nullptr, &batch);
    };
    batch.nearby_movers = true;
    batch.sweep_batch = world.next_sweep_batch();
    // The first cast excludes the door. A cast outside that window must
    // use every mover, even though its pose is still in the same batch.
    CHECK(!world.trace({1030,0,10}, {1030,0,-10}, {1,1,1}, nullptr, .6f, true,
                       SweepContact::Blocking, nullptr, &batch).hit);
    CHECK_NEAR(probe().time, .45f, .001f);
    batch.sweep_batch = world.next_sweep_batch();
    CHECK_NEAR(probe().time, .45f, .001f);
    CHECK_NEAR(probe().time, .45f, .001f);
    // HitWall can move the same actor between two movement batches.
    live_location.z = 3.f;
    batch.sweep_batch = world.next_sweep_batch();
    CHECK_NEAR(probe().time, .30f, .001f);
    live_location.z = 2.f;
    CHECK_NEAR(drop().time, .35f, .001f);
    live_pose.flags = 8;
    live_location.z = 4.f;
    CHECK(!drop().hit);
    CHECK(!ray(2030).hit);
    CHECK(!packed.point_check({2030,0,4}, {}));
    const auto explicit_hit = packed.line_trace({2030,0,10}, {2030,0,-10}, {}, component);
    CHECK(explicit_hit.actor == actor && explicit_hit.component == component);
    CHECK_EQ(explicit_hit.time, .3f);
    live_location.z = 5.f;
    live_pose.flags |= 4;
    CHECK(drop().component == component);
    CHECK_NEAR(drop().time, .2f, .001f);

    // A mover that stands still keeps its leaves and its last sweeps. Any
    // move, also back to an earlier place, must give what the full tree gives.
    alc3::Cook relief;
    relief.meshes.emplace_back();
    CollisionGeometry shape, whole;
    const auto height = [](int x, int y) { return float((x * 7 + y * 3) & 15); };
    for (int x = -40; x < 40; x += 8)
        for (int y = -40; y < 40; y += 8) {
            const Vec3 p[4] = {{float(x), float(y), height(x, y)}, {float(x + 8), float(y), height(x + 8, y)},
                               {float(x), float(y + 8), height(x, y + 8)}, {float(x + 8), float(y + 8), height(x + 8, y + 8)}};
            for (const auto& t : {std::array<int, 3>{0, 1, 2}, std::array<int, 3>{1, 3, 2}}) {
                relief.meshes[0].push_back({{p[t[0]], p[t[1]], p[t[2]]}, CollisionSource::StaticMesh});
                const auto at = [&](int k) { return Vec3{p[t[k]].x + 30, p[t[k]].y, p[t[k]].z}; };
                shape.add_triangle(at(0), at(1), at(2), actor, component, CollisionSource::StaticMesh);
            }
        }
    relief.placements.push_back({0, uint32_t(relief.meshes[0].size()), 0, {1,0,0, 0,1,0, 0,0,1, 30,0,0}, {1,1,1}});
    shape.finalize();
    File dense;
    CHECK(shape.save_level_instanced(dense.path, linker, key, sources, &error, &relief));
    CHECK(whole.load_level_cooked(dense.path, linker, key, sources, &error, 3));
    LevelCollisionWorld lift;
    auto placed = std::make_unique<CollisionGeometry>();
    CHECK(placed->load_level_cooked(dense.path, linker, key, sources, &error, 3));
    CHECK(lift.adopt("lift", std::move(placed)));
    live_scale.x = 1.f;
    int hits = 0;
    for (const float z : {0.f, 3.f, 0.f, -2.f, 3.f}) {
        live_location = {2030.f + z, 0, z};
        for (int i = 0; i < 80; ++i) {
            const float x = 2010.f + float(i % 8) * 5.f, y = float(i % 5) * 6.f - 12.f;
            const Vec3 from{x, y, 34}, to{x + float(i % 3), y, 4};
            const auto near = lift.trace(from, to, {4, 4, 8}, nullptr, -2.f, true, SweepContact::Blocking);
            const auto full = whole.line_trace(from, to, {4, 4, 8}, nullptr, -2.f, true, SweepContact::Blocking);
            hits += full.hit;
            CHECK_EQ(near.hit, full.hit);
            CHECK_EQ(near.time, full.time);
            CHECK_EQ(near.mesh_triangle, full.mesh_triangle);
            CHECK(!std::memcmp(&near.normal, &full.normal, sizeof(Vec3)));
        }
    }
    CHECK(hits > 200);
    world.forget_objects({actor, component});
    CHECK(!drop().hit);

    packed.remove_objects({actor, component});
    CHECK(!ray(1030).hit && !ray(30).hit);
    actor->props = component->props = nullptr;
    actor->cls = component->cls = nullptr;
}

TEST(alc3_bakes_degenerate_placements_and_rejects_bad_rank_or_node) {
    CollisionGeometry flat, loaded;
    Linker linker;
    File file;
    std::string error;
    flat.add_box({10, 0, 0}, {2, 2, 2});
    flat.finalize();
    // A surviving run from a singular placement must use the exact ALC1 corners.
    alc3::Cook cook;
    cook.placements.push_back({0, uint32_t(flat.triangle_count()), UINT32_MAX, {}, {0, 1, 1}});
    CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error, &cook));
    CHECK(loaded.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(flat.same_triangles(loaded, &error));
    const auto original = file.read();
    CHECK_EQ(unsigned(original[156]), 1u);
    auto damaged = original;
    const size_t rank = damaged.size() - 20 - flat.triangle_count() * 3;
    std::copy_n(damaged.begin() + rank, 3, damaged.begin() + rank + 3);
    rehash(damaged);
    file.write(damaged);
    CHECK(!loaded.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(error == "ALC3: rank permutation");
    CHECK(!loaded.resident_block());

    damaged = original;
    const size_t node = 160 + key.size() + sizeof(alc3::Mesh) + flat.stats().vertices * sizeof(Vec3);
    const uint32_t invalid = 1;  // right child may not alias the left
    std::memcpy(damaged.data() + node + 24, &invalid, sizeof invalid);
    rehash(damaged);
    file.write(damaged);
    CHECK(!loaded.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(error == "ALC3: mesh BVH");
}

TEST(alc3_roundtrip_rejects_shrunk_instance_box) {
    CollisionGeometry flat, packed;
    Linker linker;
    File file;
    std::string error;
    flat.add_box({0,0,0}, {2,2,2});
    flat.finalize();
    CHECK(flat.save_level_instanced(file.path, linker, key, {}, &error));

    auto image = file.read();
    const auto word = [&](size_t offset) {
        uint32_t value;
        std::memcpy(&value, image.data() + offset, sizeof value);
        return value;
    };
    const size_t instance = alc3::kHeader + key.size() + word(136) * sizeof(alc3::Mesh) +
        word(16) * sizeof(Vec3) + word(144) * sizeof(alc3::Node);
    const float shrunk_hi_y = 0.f;
    const size_t hi_y = offsetof(alc3::Instance, box) + offsetof(alc3::Box, hi) + offsetof(Vec3, y);
    std::memcpy(image.data() + instance + hi_y, &shrunk_hi_y, sizeof shrunk_hi_y);
    rehash(image);
    file.write(image);

    CHECK(packed.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(!flat.same_triangles(packed, &error));
    CHECK(error == "ALC3: instance box does not contain triangle corner");
    uint64_t stored, computed;
    bool contained;
    CHECK(packed.instanced_corner_hash(stored, computed, contained, &error));
    CHECK_EQ(stored, computed);
    CHECK(!contained);
}

namespace {
std::vector<uint8_t> terrain_package(int collision_tessellation, bool cooked_world_override = false, int padding = 0) {
    amrtest::PkgBuilder pkg;
    const int engine = pkg.import("Core", "Package", 0, "Engine");
    const int terrain = pkg.import("Core", "Class", engine, "Terrain");
    const int terrain_component = pkg.import("Core", "Class", engine, "TerrainComponent");
    if (padding) {
        const int object = pkg.import("Core", "Class", engine, "Object");
        for (int i = 0; i < padding; ++i) pkg.add_export(object, 0, 0, "Pad" + std::to_string(i));
    }
    const int actor = pkg.add_export(terrain, 0, 0, "Ground");
    const int component = pkg.add_export(terrain_component, 0, actor, "Section");
    auto integer = [&](amrtest::Bytes& body, const char* name, int value) {
        pkg.put_name(body, name);
        pkg.put_name(body, "IntProperty");
        body.i32(4).i32(0).i32(value);
    };

    auto& heightmap = pkg.body(actor);
    heightmap.i32(0);
    integer(heightmap, "NumVerticesX", 5);
    integer(heightmap, "NumVerticesY", 3);
    integer(heightmap, "MaxTesselationLevel", 2);
    integer(heightmap, "CollisionTesselationLevel", collision_tessellation);
    pkg.put_name(heightmap, "TerrainComponents");
    pkg.put_name(heightmap, "ArrayProperty");
    heightmap.i32(8).i32(0).i32(1).i32(component);
    pkg.put_name(heightmap, "None");
    heightmap.i32(15);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 5; ++x)
            heightmap.u16(32768 + 128*x*y);
    heightmap.i32(15);
    for (int i = 0; i < 15; ++i)
        heightmap.u8(i == 2 ? alc3::kHole : i == 1 ? alc3::kFlip : 0);

    auto& section = pkg.body(component);
    section.i32(0);
    integer(section, "SectionSizeX", 2);
    integer(section, "SectionSizeY", 1);
    integer(section, "TrueSectionSizeX", 4);
    integer(section, "TrueSectionSizeY", 2);
    pkg.put_name(section, "None");
    section.i32(15);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 5; ++x)
            section.f32(float(x)).f32(float(y)).f32(float(x*y) + (cooked_world_override ? 4.f : 0.f));
    return pkg.build();
}
}

TEST(me_stream_collision_late_terrain_resumes_before_binding) {
    // A real height grid behind several batches of exports. The deadline is
    // already past on every visit, so progress cannot depend on host speed.
    File source, image;
    source.write(terrain_package(2, false, 769));
    Linker lk;
    std::string error;
    lk.add_package(Package::load_file(source.path, &error));
    CHECK(lk.link());
    const auto& level = lk.packages().front()->name();
    LevelCollisionSourceHashes hashes;
    LevelCollisionIdentity whole, sliced;
    CHECK(level_collision_identity(lk, level, "", &whole, &error, &hashes, 3));
    CollisionGeometry flat;
    CHECK(flat.cook_level_instanced(image.path, lk, level, whole.key, whole.sources, &error));

    LevelCollisionWalk walk;
    int terrain_pauses = 0;
    for (int tick = 0; tick < 128 && walk.phase != LevelCollisionWalk::Done; ++tick) {
        CHECK(level_collision_identity(lk, level, "", &sliced, &error, &hashes, 3, false, nullptr, &walk, 1));
        if (walk.phase == LevelCollisionWalk::Terrain && walk.cursor) {
            ++terrain_pauses;
            CHECK_EQ(walk.cursor, size_t(terrain_pauses) * 256);
            CHECK(sliced.key.empty());
        }
    }
    CHECK_EQ(terrain_pauses, 3);
    CHECK(walk.phase == LevelCollisionWalk::Done);
    CHECK(sliced.key == whole.key && sliced.sources == whole.sources && sliced.digest == whole.digest);
    CollisionGeometry packed;
    CHECK(packed.prepare_level_cooked(image.path, sliced.key, &error, nullptr, {}, 0, 0, 3));
    CollisionGeometry::BindCursor cursor;
    int ticks = 0;
    while (!cursor.done && ++ticks < 32)
        CHECK(packed.bind_level_cooked(lk, sliced.sources, &error, &cursor, 1));
    CHECK(cursor.done && ticks > 1);
    CHECK(packed.has_terrain_section() && flat.same_triangles(packed, &error));
    const auto hit = packed.line_trace({.5f,.5f,8.f}, {.5f,.5f,-8.f});
    CHECK(hit.hit && hit.source == CollisionSource::Terrain && hit.location.z == .5f);
    CHECK(!packed.line_trace({2.5f,.5f,8.f}, {2.5f,.5f,-8.f}).hit);
}

TEST(alc3_terrain_native_grid_sampling_holes_sweeps_and_tessellation) {
    for (int setting : {1, 2}) {
        Linker lk;
        std::string error;
        lk.add_package(Package::load("TerrainLevel", terrain_package(setting), &error));
        CHECK(lk.link());
        auto* pkg = lk.packages()[0].get();
        CHECK(package_has_terrain(*pkg));
        File file;
        CollisionGeometry flat, packed;
        CHECK(flat.cook_level_instanced(file.path, lk, pkg->name(), key, {pkg->name()}, &error));
        CHECK(packed.load_level_cooked(file.path, lk, key, {pkg->name()}, &error, 3));
        CHECK(flat.same_triangles(packed, &error));
        CHECK(packed.has_terrain_section());
        CHECK_EQ(packed.stats().terrain_triangles, 8u);
        CHECK_EQ(packed.triangle_count(), 8u);
        // Two cell diagonals on a nonplanar surface, with exact dyadic heights.
        const auto first = packed.line_trace({.5f,.5f,8.f}, {.5f,.5f,-8.f});
        CHECK(first.hit && first.source == CollisionSource::Terrain);
        CHECK(first.actor == lk.resolve(pkg, 1) && first.component == lk.resolve(pkg, 2));
        CHECK_EQ(first.location.z, .5f);
        const auto flipped = packed.line_trace({1.5f,.5f,8.f}, {1.5f,.5f,-8.f});
        CHECK(flipped.hit);
        CHECK_EQ(flipped.location.z, .5f);
        // Visibility at the coarse patch origin removes all four fine cells.
        for (const Vec3 p : {Vec3{2.5f,.5f,8.f}, Vec3{3.5f,1.5f,8.f}}) {
            CHECK(!packed.line_trace(p, {p.x,p.y,-8.f}).hit);
            CHECK(!packed.line_trace(p, {p.x,p.y,-8.f}, {.1f,.1f,.25f}).hit);
        }
        const Vec3 point{.5f,.5f,.5f};
        CHECK(packed.point_check(point, {.1f,.1f,.1f}));
        CHECK(!packed.point_check({2.5f,.5f,1.25f}, {.1f,.1f,.1f}));
        auto sweep = packed.line_trace({.5f,.5f,8.f}, {.5f,.5f,-8.f}, {.1f,.1f,.25f}, nullptr, .5f, true);
        CHECK(sweep.hit && sweep.normal.z >= .5f && sweep.location.z > first.location.z);
        CHECK(!packed.line_trace({.5f,.5f,-8.f}, {.5f,.5f,8.f}, {}, nullptr, -2.f, true).hit);
        CHECK(!packed.line_trace({.5f,.5f,8.f}, {.5f,.5f,-8.f}, {}, lk.resolve(pkg, 1)).hit);
        CHECK(packed.line_trace({.5f,.5f,8.f}, {.5f,.5f,-8.f}, {}, lk.resolve(pkg, 2)).hit);
        Vec3 corners[3];
        CHECK(packed.triangle_vertices(first.triangle, corners));
        CHECK_EQ(corners[0].z, 0.f);
        CHECK_EQ(corners[2].z, 1.f);
        CHECK(!packed.triangle_vertices(packed.triangle_count(), corners));
    }
}

TEST(alc3_terrain_preserves_cooked_override_and_rejects_bad_tile_bounds) {
    Linker lk;
    std::string error;
    lk.add_package(Package::load("TerrainLevel", terrain_package(2, true), &error));
    CHECK(lk.link());
    File file;
    CollisionGeometry flat, packed;
    CHECK(flat.cook_level_instanced(file.path, lk, "TerrainLevel", key, {"TerrainLevel"}, &error));
    CHECK(packed.load_level_cooked(file.path, lk, key, {"TerrainLevel"}, &error, 3));
    const auto hit = packed.line_trace({.5f,.5f,8.f}, {.5f,.5f,-8.f});
    CHECK(hit.hit);
    CHECK_EQ(hit.location.z, 4.5f);
    auto bytes = file.read();
    const float wrong_top = 5.f;
    const size_t tile_offset = alc3::kHeader + key.size() + sizeof(uint32_t);
    std::memcpy(bytes.data() + tile_offset + offsetof(alc3::Box, hi) + offsetof(Vec3, z),
                &wrong_top, sizeof wrong_top);
    rehash(bytes);
    file.write(bytes);
    CHECK(!packed.load_level_cooked(file.path, lk, key, {"TerrainLevel"}, &error, 3));
    CHECK(error == "ALC3 terrain: sample outside tile");
}

namespace {
// Terrain actor plus components on a shared height grid. Heights are dyadic
// (32768 + 128*(x+y)) and the cooked vertices follow the same equation, so the
// tile keeps uint16 samples and the cell flags alone decide visibility.
struct TerrainLayout {
    struct Section {
        int base_x, base_y, cells_x, cells_y;
    };
    int width = 9, height = 5, max_tess = 4, collision_tess = 4;
    std::vector<Section> sections;
    std::vector<uint8_t> info;  // width * height, one byte per grid vertex
};

std::vector<uint8_t> terrain_layout_package(const TerrainLayout& layout) {
    amrtest::PkgBuilder pkg;
    const int engine = pkg.import("Core", "Package", 0, "Engine");
    const int terrain = pkg.import("Core", "Class", engine, "Terrain");
    const int terrain_component = pkg.import("Core", "Class", engine, "TerrainComponent");
    const int actor = pkg.add_export(terrain, 0, 0, "Ground");
    std::vector<int> components;
    for (const auto& section : layout.sections)
        components.push_back(pkg.add_export(terrain_component, 0, actor, "Section"));
    auto integer = [&](amrtest::Bytes& body, const char* name, int value) {
        pkg.put_name(body, name);
        pkg.put_name(body, "IntProperty");
        body.i32(4).i32(0).i32(value);
    };

    auto& heightmap = pkg.body(actor);
    heightmap.i32(0);
    integer(heightmap, "NumVerticesX", layout.width);
    integer(heightmap, "NumVerticesY", layout.height);
    integer(heightmap, "MaxTesselationLevel", layout.max_tess);
    integer(heightmap, "CollisionTesselationLevel", layout.collision_tess);
    pkg.put_name(heightmap, "TerrainComponents");
    pkg.put_name(heightmap, "ArrayProperty");
    heightmap.i32(int32_t(4 + 4 * components.size())).i32(0).i32(int32_t(components.size()));
    for (int component : components) heightmap.i32(component);
    pkg.put_name(heightmap, "None");
    heightmap.i32(int32_t(layout.width * layout.height));
    for (int y = 0; y < layout.height; ++y)
        for (int x = 0; x < layout.width; ++x)
            heightmap.u16(uint16_t(32768 + 128 * (x + y)));
    heightmap.i32(int32_t(layout.width * layout.height));
    for (int y = 0; y < layout.height; ++y)
        for (int x = 0; x < layout.width; ++x)
            heightmap.u8(layout.info[size_t(y) * layout.width + x]);

    for (size_t i = 0; i < layout.sections.size(); ++i) {
        const auto& section = layout.sections[i];
        auto& body = pkg.body(components[i]);
        body.i32(0);
        integer(body, "SectionBaseX", section.base_x);
        integer(body, "SectionBaseY", section.base_y);
        integer(body, "SectionSizeX", section.cells_x / layout.max_tess);
        integer(body, "SectionSizeY", section.cells_y / layout.max_tess);
        integer(body, "TrueSectionSizeX", section.cells_x);
        integer(body, "TrueSectionSizeY", section.cells_y);
        pkg.put_name(body, "None");
        body.i32(int32_t((section.cells_x + 1) * (section.cells_y + 1)));
        for (int row = 0; row <= section.cells_y; ++row) {
            for (int col = 0; col <= section.cells_x; ++col) {
                const float x = float(section.base_x + col), y = float(section.base_y + row);
                body.f32(x).f32(y).f32(x + y);
            }
        }
    }
    return pkg.build();
}

// The two corners both triangles of a cell share: the quad diagonal.
void shared_edge(const CollisionGeometry& geometry, size_t first, Vec3 out[2]) {
    Vec3 a[3], b[3];
    CHECK(geometry.triangle_vertices(first, a));
    CHECK(geometry.triangle_vertices(first + 1, b));
    int found = 0;
    for (const Vec3& p : a)
        for (const Vec3& q : b)
            if (!std::memcmp(&p, &q, sizeof p) && found < 2) out[found++] = p;
    CHECK_EQ(found, 2);
}
}  // namespace

TEST(alc3_terrain_hole_lookup_uses_max_tessellation_patch_origin) {
    TerrainLayout layout;
    layout.sections.push_back({0, 0, 8, 4});
    layout.info.assign(size_t(layout.width) * layout.height, 0);
    // A hole bit on a fine cell that is no patch origin must not hide anything.
    layout.info[1 * layout.width + 1] = alc3::kHole;
    // Bit 0 at a patch origin hides its whole 4x4 max-tessellation patch.
    layout.info[0 * layout.width + 4] = alc3::kHole;
    // Bit 1 picks the other diagonal and is read at the fine cell.
    layout.info[1 * layout.width + 2] = alc3::kFlip;

    Linker lk;
    std::string error;
    lk.add_package(Package::load("TerrainLevel", terrain_layout_package(layout), &error));
    CHECK(lk.link());
    auto* pkg = lk.packages()[0].get();
    File file;
    CollisionGeometry flat, packed;
    CHECK(flat.cook_level_instanced(file.path, lk, "TerrainLevel", key, {"TerrainLevel"}, &error));
    CHECK(packed.load_level_cooked(file.path, lk, key, {"TerrainLevel"}, &error, 3));
    CHECK(flat.same_triangles(packed, &error));
    // 32 cells, one patch origin hole removes 16 of them.
    CHECK_EQ(packed.stats().terrain_triangles, 32u);
    CHECK_EQ(packed.triangle_count(), 32u);

    // The fine-cell hole bit left the quad under it visible.
    const auto fine = packed.line_trace({1.5f, 1.5f, 8.f}, {1.5f, 1.5f, -8.f});
    CHECK(fine.hit && fine.source == CollisionSource::Terrain);
    CHECK_EQ(fine.location.z, 3.f);
    CHECK(packed.point_check({1.5f, 1.5f, 3.f}, {.1f, .1f, .1f}));

    // Every cell of the patch whose origin byte is set is gone, on all paths.
    for (const Vec3 p : {Vec3{4.5f, .5f, 8.f}, Vec3{5.5f, 1.5f, 8.f}, Vec3{7.5f, 3.5f, 8.f}}) {
        CHECK(!packed.line_trace(p, {p.x, p.y, -8.f}).hit);
        CHECK(!packed.line_trace(p, {p.x, p.y, -8.f}, {.1f, .1f, .25f}).hit);
        CHECK(!packed.point_check({p.x, p.y, p.x + p.y}, {.1f, .1f, .1f}));
    }

    // Cell (2,1) is the flipped one: its two triangles share B-C, not A-D.
    // Ids stay dense over visible cells, so row 0 contributes 0..7 and the
    // flipped cell (index 10) is the third visible cell of row 1.
    Vec3 flipped[2], clear[2];
    shared_edge(packed, 12, flipped);
    shared_edge(packed, 8, clear);
    const Vec3 bc[2] = {{3.f, 1.f, 4.f}, {2.f, 2.f, 4.f}}, ad[2] = {{0.f, 1.f, 1.f}, {1.f, 2.f, 3.f}};
    auto same_pair = [](const Vec3 got[2], const Vec3 want[2]) {
        return (!std::memcmp(&got[0], &want[0], sizeof(Vec3)) &&
                !std::memcmp(&got[1], &want[1], sizeof(Vec3))) ||
               (!std::memcmp(&got[0], &want[1], sizeof(Vec3)) &&
                !std::memcmp(&got[1], &want[0], sizeof(Vec3)));
    };
    CHECK(same_pair(flipped, bc));
    CHECK(same_pair(clear, ad));
}

TEST(alc3_terrain_fully_hidden_component_adds_no_floor) {
    TerrainLayout layout;
    layout.sections.push_back({0, 0, 4, 4});
    layout.sections.push_back({4, 0, 4, 4});
    layout.info.assign(size_t(layout.width) * layout.height, 0);
    // The second component covers a hole: its patch origin byte is set.
    layout.info[0 * layout.width + 4] = alc3::kHole;

    Linker lk;
    std::string error;
    lk.add_package(Package::load("TerrainLevel", terrain_layout_package(layout), &error));
    CHECK(lk.link());
    auto* pkg = lk.packages()[0].get();
    File file;
    CollisionGeometry flat, packed;
    CHECK(flat.cook_level_instanced(file.path, lk, "TerrainLevel", key, {"TerrainLevel"}, &error));
    CHECK(packed.load_level_cooked(file.path, lk, key, {"TerrainLevel"}, &error, 3));
    CHECK(flat.same_triangles(packed, &error));
    // Only the solid component contributes, though both carry 25 vertices.
    CHECK_EQ(packed.stats().terrain_triangles, 32u);
    CHECK_EQ(packed.triangle_count(), 32u);

    const auto solid = packed.line_trace({1.5f, 1.5f, 8.f}, {1.5f, 1.5f, -8.f});
    CHECK(solid.hit && solid.source == CollisionSource::Terrain);
    CHECK(solid.actor == lk.resolve(pkg, 1) && solid.component == lk.resolve(pkg, 2));
    CHECK_EQ(solid.location.z, 3.f);

    // A quad grid built from the hidden component's vertices would put floor at
    // z = x+y here; the decoded mesh has none of it.
    for (const Vec3 p : {Vec3{4.5f, .5f, 14.f}, Vec3{5.5f, 1.5f, 14.f}, Vec3{7.5f, 3.5f, 14.f}}) {
        CHECK(!packed.line_trace(p, {p.x, p.y, -32.f}).hit);
        CHECK(!packed.line_trace(p, {p.x, p.y, -32.f}, {.1f, .1f, .25f}).hit);
        CHECK(!packed.point_check({p.x, p.y, p.x + p.y}, {.25f, .25f, .25f}));
    }
    CHECK(!packed.line_trace({6.f, 2.f, 20.f}, {6.f, 2.f, -20.f}, {}, lk.resolve(pkg, 3)).hit);
}

TEST(level_collision_sync_bundle_missing_identity_fails_closed) {
 Linker lk; LevelCollisionWorld world; std::string error;
 bundle_config({true,"/absent-ec-bundles",std::string(64,'a')});
 CHECK(!world.add(lk,"MissingLevel",&error));
 bundle_config({});
 CHECK(error.find("collision bundle REQUIRED:")==0);
 CHECK_EQ(world.fallbacks(),0);
}

namespace {
// A key as level_collision_identity writes it: the length of the name, then the name.
std::vector<uint8_t> solids_key() {
    std::vector<uint8_t> out(4);
    out[0] = uint8_t(std::strlen(alc3::kSolidsAlgorithm));
    out.insert(out.end(), alc3::kSolidsAlgorithm, alc3::kSolidsAlgorithm + out[0]);
    while (out.size() % 8) out.push_back(0);
    return out;
}

// A floor of the level BSP, 32 thick with its top at 0, and beside it a crate with one hull.
struct SolidLevel {
    CollisionGeometry flat;
    alc3::Cook cook;
    SolidLevel() {
        flat.add_box({100, 64, -16}, {100, 64, 16}, nullptr, nullptr, CollisionSource::Bsp);
        const Vec3 half{16, 16, 16}, at{600, 0, 0};
        flat.add_box(at, half, nullptr, nullptr, CollisionSource::Convex);
        flat.finalize();
        const BspPlane sides[6] = {{{0, 0, 1}, 0}, {{0, 0, -1}, 32}, {{1, 0, 0}, 200}, {{-1, 0, 0}, 0}, {{0, 1, 0}, 128}, {{0, -1, 0}, 0}};
        for (int16_t i = 0; i < 6; ++i)
            cook.solids.nodes.push_back({sides[i], {int16_t(i < 5 ? i + 1 : -1), -1}, -1, int16_t(i < 5 ? -1 : 0),
                                         i ? 0u : 2u | 2u << 24, uint16_t(i), 4, 0});
        cook.solids.root_outside = true;
        cook.solids.materials = {-11, -12, -13, -14, -15, -16};
        cook.solids.planes = {0, 1, 2, 3, 4, 5};
        cook.solids.leaves.push_back({{{0, 0, -32}, {200, 128, 0}}, 0, 6});
        auto& mesh = cook.meshes.emplace_back();
        alc3::LocalHull hull{{{-16, -16, -16}, {16, 16, 16}}, {}, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}}, {}, {}, CollisionSource::Convex};
        for (int i = 0; i < 8; ++i) hull.points.push_back({i & 1 ? 16.f : -16.f, i & 2 ? 16.f : -16.f, i & 4 ? 16.f : -16.f});
        for (uint32_t i = 0; i < 12; ++i) {
            Vec3 p[3];
            flat.triangle_vertices(12 + i, p);
            for (auto& v : p) v.x -= at.x;
            mesh.push_back({{p[0], p[1], p[2]}, CollisionSource::Convex});
            hull.triangles.push_back(i);
        }
        cook.hulls.push_back({hull});
        cook.placements.push_back({12, 12, 0, {1, 0, 0, 0, 1, 0, 0, 0, 1, at.x, at.y, at.z}, {1, 1, 1}});
    }
};

size_t solids_offset(const std::vector<uint8_t>& image) {
    const auto word = [&](size_t offset) { uint32_t v; std::memcpy(&v, image.data() + offset, 4); return size_t(v); };
    const size_t meshes = alc3::kHeader + word(12) + sizeof(alc3::Front);
    size_t at = meshes + word(136) * sizeof(alc3::Mesh) + word(meshes - 4) * 8 + word(148) * (sizeof(alc3::Instance) + 4) +
                word(152) * sizeof(alc3::Node) + word(20) * 3;
    at = (at + 3) & ~size_t(3);
    for (size_t m = 0; m < word(136); ++m) {
        alc3::Mesh mesh;
        std::memcpy(&mesh, image.data() + meshes + m * sizeof mesh, sizeof mesh);
        if (alc3::mesh_bytes(mesh) < alc3::kSharedBytes) at += alc3::mesh_bytes(mesh);
    }
    return at;
}
}

TEST(alc3_solids_section_keeps_the_tree_and_the_hulls) {
    SolidLevel level;
    CollisionGeometry loaded;
    Linker linker;
    File file;
    std::string error;
    const auto key = solids_key();
    CHECK(level.flat.save_level_instanced(file.path, linker, key, {}, &error, &level.cook));
    CHECK(loaded.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(level.flat.same_triangles(loaded, &error));
    const auto image = file.read();
    CHECK_EQ(unsigned(image[4]), alc3::kSolidsVersion);
    const size_t at = solids_offset(image);

    // The hull comes back with the bits of the package, and its triangles are those of the packed mesh.
    alignas(8) static uint8_t copy[1 << 16];
    CHECK(image.size() < sizeof copy);
    std::copy(image.begin(), image.end(), copy);
    const auto word = [&](size_t offset) { uint32_t v; std::memcpy(&v, copy + offset, 4); return size_t(v); };
    alc3::View view;
    view.meshes = reinterpret_cast<const alc3::Mesh*>(copy + alc3::kHeader + word(12) + sizeof(alc3::Front));
    std::vector<alc3::Part> parts;
    size_t behind = at;
    for (size_t m = word(136); m--;) {  // this level has small meshes only, right before the solids
        behind -= alc3::mesh_bytes(view.meshes[m]);
        parts.insert(parts.begin(), alc3::Part(copy + behind, view.meshes[m]));
    }
    view.parts = parts.data();
    size_t next = at;
    bool terrain = true;
    CHECK(alc3::prepare_solids(view, next, image.size() - word(24) * 20, copy, uint32_t(word(20)), &terrain, &error));
    CHECK(!terrain && view.solids && view.solids->hulls == 1 && view.solids->hulls_without_triangle == 0);
    if (!view.solids) return;
    unsigned sets = 0;
    for (size_t m = 0; m < word(136); ++m) {
        const auto& set = view.mesh_hulls[m];
        if (!set.count) continue;
        ++sets;
        const auto& hull = view.hulls[set.first];
        const auto& want = level.cook.hulls[0][0];
        CHECK_EQ(set.count, 1u);
        CHECK(!std::memcmp(&hull.box, &want.box, sizeof hull.box));
        CHECK(hull.points == 8 && hull.faces == 3 && hull.edges == 3 && hull.triangles == 12);
        CHECK(!std::memcmp(view.hull_vectors + hull.vectors, want.points.data(), 8 * sizeof(Vec3)));
        CHECK(!std::memcmp(view.hull_vectors + hull.vectors + 8, want.faces.data(), 3 * sizeof(Vec3)));
        CHECK(!std::memcmp(view.hull_vectors + hull.vectors + 11, want.edges.data(), 3 * sizeof(Vec3)));
        for (uint32_t i = 0; i < hull.triangles; ++i) {
            const auto& t = parts[m].triangles[view.hull_triangles[hull.triangle + i]];
            for (int c = 0; c < 3; ++c)
                CHECK(!std::memcmp(&parts[m].vertices[t.vertex[c]], &level.cook.meshes[0][i].p[c], sizeof(Vec3)));
        }
    }
    CHECK_EQ(sets, 1u);

    const struct { size_t offset; uint32_t value; const char* why; } damage[] = {
        {0, 8, "ALC3 solids: section length"},
        {sizeof(alc3::SolidCounts) + 16, 0xffff0000u, "ALC3 solids: BSP tree"},                                         // the root as a child
        {sizeof(alc3::SolidCounts) + 5 * sizeof(alc3::BspNode) + 20, 0x0001ffffu, "ALC3 solids: BSP node"},             // a second leaf
        {sizeof(alc3::SolidCounts) + 6 * sizeof(alc3::BspNode) + 28, 5, "ALC3 solids: plane of a leaf hull"},           // see below
    };
    for (const auto& d : damage) {
        auto bad = image;
        std::memcpy(bad.data() + at + d.offset, &d.value, 4);
        rehash(bad);
        file.write(bad);
        CollisionGeometry other;
        CHECK(!other.load_level_cooked(file.path, linker, key, {}, &error, 3));
        if (&d != &damage[3]) CHECK(error == d.why);  // a hull with a plane less leaves one that nothing owns
        else CHECK(error == "ALC3 solids: arrays that nothing owns");
    }

    // More than the counts of a hull can say: no file.
    level.cook.hulls[0][0].points.resize(65536);
    CHECK(!level.flat.save_level_instanced(file.path, linker, key, {}, &error, &level.cook));
    CHECK(error == "ALC3 cook: a hull with more than 65,535 points, directions or triangles");
}

TEST(alc3_box_asks_the_tree_of_a_level_not_its_faces) {
    SolidLevel level;
    CollisionGeometry loaded;
    Linker linker;
    File file;
    std::string error;
    CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
    CHECK(loaded.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    const Vec3 crouched{30, 30, 61}, tall{30, 30, 90};
    const auto fall = loaded.line_trace({100, 64, 66}, {100, 64, 56}, crouched);
    CHECK(fall.hit && fall.source == CollisionSource::Bsp && fall.normal.z == 1.f);
    CHECK_NEAR(fall.time, .5f, 1e-6f);
    CHECK_EQ(fall.triangle, 2);
    // 29 units in the floor and on the way up: the PC lets her stand up. The face in the box is not a contact.
    for (const auto contact : {SweepContact::Any, SweepContact::Blocking})
        CHECK(!loaded.line_trace({100, 64, 61}, {100, 64, 119}, tall, nullptr, -2.f, false, contact).hit);
    // The move ends .05 above the floor, less than the pull-back.
    LineTraceQuery query;
    CHECK(!loaded.line_trace({100, 64, 66}, {100, 64, 61.05f}, crouched, nullptr, -2.f, false, SweepContact::Any, nullptr, &query).hit);
    query.past_end = true;
    const auto late = loaded.line_trace({100, 64, 66}, {100, 64, 61.05f}, crouched, nullptr, -2.f, false, SweepContact::Any, nullptr, &query);
    CHECK(late.hit && late.time > 1.f && box_bsp_time(late.time, 4.95f) < 1.f);
    // The crate still answers.
    const auto side = loaded.line_trace({500, 0, 0}, {600, 0, 0}, crouched, nullptr, -2.f, false, SweepContact::Any, nullptr, &query);
    CHECK(side.hit && side.source == CollisionSource::Convex);
}

// Cranes_Off_Art of the PC keeps nodes that no walk from the root reaches. They have no corners and point at nodes in use.
TEST(alc3_spare_nodes_of_a_tree_do_not_refuse_the_level) {
    SolidLevel level;
    CollisionGeometry loaded;
    Linker linker;
    File file;
    std::string error;
    auto& nodes = level.cook.solids.nodes;
    for (int16_t i = 1; i < 6; ++i) {
        auto spare = nodes[size_t(i)];
        spare.triangles = 0, spare.vertices = 0, spare.coplanar = i;
        nodes.push_back(spare);
    }
    CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
    CHECK(loaded.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    const auto fall = loaded.line_trace({100, 64, 66}, {100, 64, 56}, {30, 30, 61});
    CHECK(fall.hit && fall.source == CollisionSource::Bsp && fall.normal.z == 1.f && fall.triangle == 2);
    CHECK_NEAR(fall.time, .5f, 1e-6f);

    // Two ways from the root to one node, or a way back, still refuse it.
    for (const int16_t to : {int16_t(3), int16_t(1)}) {
        SolidLevel bad;
        bad.cook.solids.nodes[4].coplanar = to;
        CHECK(bad.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &bad.cook));
        CollisionGeometry refused;
        CHECK(!refused.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
        CHECK(error == "ALC3 solids: BSP tree");
    }
}

TEST(alc3_line_asks_the_tree_and_the_hull) {
    SolidLevel level;
    CollisionGeometry loaded;
    Linker linker;
    File file;
    std::string error;
    CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
    CHECK(loaded.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    const auto down = loaded.line_trace({100, 64, 66}, {100, 64, -34});
    CHECK(down.hit && down.source == CollisionSource::Bsp && down.normal.z == 1.f);
    CHECK_NEAR(down.time, .66f, 1e-6f);
    CHECK(down.triangle == 2 || down.triangle == 3);
    // It names the one of the two triangles that lies around the place.
    int named[2] = {0, 0};
    for (const Vec3 at : {Vec3{20, 100, 0}, Vec3{180, 20, 0}, Vec3{20, 20, 0}, Vec3{180, 100, 0}, Vec3{150, 110, 0}, Vec3{40, 10, 0}}) {
        const auto met = loaded.line_trace({at.x, at.y, 66}, {at.x, at.y, -34});
        CHECK(met.hit && (met.triangle == 2 || met.triangle == 3));
        if (!met.hit || (met.triangle != 2 && met.triangle != 3)) return;
        ++named[met.triangle - 2];
        Vec3 v[3];
        CHECK(loaded.triangle_vertices(size_t(met.triangle), v));
        int left = 0, right = 0;
        for (int k = 0; k < 3; ++k) {
            const Vec3 &p = v[k], &q = v[(k + 1) % 3];
            const float side = (q.x - p.x) * (at.y - p.y) - (q.y - p.y) * (at.x - p.x);
            left += side > 0;
            right += side < 0;
        }
        CHECK(!left || !right);
    }
    CHECK(named[0] && named[1]);
    // In the solid it touches at once, whichever way it goes, also when it ends there.
    for (const float to : {-34.f, 66.f, -20.f}) {
        const auto in = loaded.line_trace({100, 64, -10}, {100, 64, to});
        CHECK(in.hit && in.source == CollisionSource::Bsp);
        CHECK_EQ(in.time, 0.f);
        CHECK(in.normal.z * (to + 10.f) <= 0.f);
    }
    CHECK(!loaded.line_trace({100, 64, 66}, {100, 64, 1}).hit);
    CHECK(!loaded.line_trace({-1, 64, 66}, {-1, 64, -66}).hit);
    ray_triangles = true;  // the faces alone let the short one go
    CHECK(!loaded.line_trace({100, 64, -10}, {100, 64, -20}).hit);
    ray_triangles = false;
}

TEST(level_collision_bsp_chain_keeps_ties_and_rebases_after_drop) {
    Linker linker;
    LevelCollisionWorld world;
    const auto add = [&](const char* name, bool tree) {
        SolidLevel level;
        if (!tree) {
            level.cook.solids.nodes.clear();
            level.cook.solids.planes.clear();
            level.cook.solids.leaves.clear();
        }
        File file;
        std::string error;
        CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
        auto loaded = std::make_unique<CollisionGeometry>();
        CHECK(loaded->load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
        CHECK(world.adopt(name, std::move(loaded)));
    };
    LineTraceQuery query;
    query.part = LineTraceQuery::Part::Bsp;
    const auto trace = [&] {
        return world.trace({100,64,66}, {100,64,56}, {30,30,61}, nullptr, -2, false,
                           SweepContact::Any, nullptr, &query);
    };
    add("prefix", false);
    CHECK(!trace().hit);
    add("first", true);
    add("gap", false);
    add("second", true);
    CHECK_EQ(trace().triangle, 24 + 2);
    world.drop("first");
    CHECK_EQ(trace().triangle, 48 + 2);
    world.drop("prefix");
    CHECK_EQ(trace().triangle, 24 + 2);
    world.drop("second");
    CHECK(!trace().hit);
    add("first", true);
    CHECK_EQ(trace().triangle, 24 + 2);
}

// The two parts of a line check leave out levels whose tree is far and look at the near things only. A level that is asked
// alone, with nothing left out, must agree.
TEST(level_collision_parts_of_a_check_miss_nothing) {
    SolidLevel level;
    Linker linker;
    File file;
    std::string error;
    CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
    auto loaded = std::make_unique<CollisionGeometry>();
    CHECK(loaded->load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    const auto& alone = *loaded;
    LevelCollisionWorld world;
    CHECK(world.adopt("solids", std::move(loaded)));
    uint32_t seed = 7;
    const auto draw = [&](float lo, float hi) {
        seed = seed * 1664525u + 1013904223u;
        return lo + (hi - lo) * float(seed >> 8) / 16777216.f;
    };
    int trees = 0, late = 0, things = 0;
    for (int i = 0; i < 20000; ++i) {
        const Vec3 extent = i % 3 ? Vec3{30, 30, i % 2 ? 90.f : 45.f} : Vec3{};
        const bool box = i % 4 < 2;
        const Vec3 near = box ? Vec3{600, 0, 0} : Vec3{100, 64, -16}, size = box ? Vec3{16, 16, 16} : Vec3{100, 64, 16};
        const int k = int(draw(0, 3));
        const auto axis = [](auto& v, int n) -> auto& { return n == 0 ? v.x : n == 1 ? v.y : v.z; };
        Vec3 a, d;
        for (int n = 0; n < 3; ++n) {
            const float reach = axis(size, n) + axis(extent, n);
            axis(a, n) = axis(near, n) + draw(-reach, reach);
            axis(d, n) = draw(-4, 4);
        }
        // Towards one side, and it ends up to a few units before or behind it.
        const float way = draw(-1, 1) < 0 ? -1.f : 1.f, far = i % 5 ? draw(1, 90) : draw(90, 400);
        axis(a, k) = axis(near, k) - way * (axis(size, k) + axis(extent, k) + far);
        axis(d, k) = way * (far + draw(-2, 3));
        const Vec3 b{a.x + d.x, a.y + d.y, a.z + d.z};
        const auto same = [](const CollisionHit& p, const CollisionHit& q) {
            return p.hit == q.hit && (!p.hit || (p.time == q.time && p.triangle == q.triangle && p.source == q.source &&
                                                 !std::memcmp(&p.normal, &q.normal, sizeof(Vec3))));
        };
        LineTraceQuery query;
        query.past_end = true;
        query.simple_box = query.simple_line = true;
        query.part = LineTraceQuery::Part::Bsp;
        const auto tree = alone.line_trace(a, b, extent, nullptr, -2, false, SweepContact::Any, nullptr, &query);
        CHECK(same(tree, world.trace(a, b, extent, nullptr, -2, false, SweepContact::Any, nullptr, &query)));
        trees += tree.hit;
        late += tree.hit && tree.time >= 1.f;
        query.part = LineTraceQuery::Part::Things;
        query.first_found = true;
        std::vector<CollisionHit> found[2];
        query.hits = &found[0];
        const auto thing = alone.line_trace(a, b, extent, nullptr, -2, false, SweepContact::Any, nullptr, &query);
        query.hits = &found[1];
        CHECK(same(thing, world.trace(a, b, extent, nullptr, -2, false, SweepContact::Any, nullptr, &query)));
        CHECK(found[0].size() == found[1].size() && (found[0].empty() || same(found[0][0], found[1][0])));
        things += thing.hit;
    }
    CHECK(trees > 2000 && late > 20 && things > 2000);
    std::printf("  %d met the tree, %d of them past the end, %d the hull\n", trees, late, things);
}

TEST(alc3_cook_of_another_version_stops_with_a_clear_line) {
    SolidLevel level;
    Linker linker;
    File file;
    std::string error;
    CollisionGeometry loaded;
    CHECK(level.flat.save_level_instanced(file.path, linker, key, {}, &error, &level.cook));
    CHECK_EQ(unsigned(file.read()[4]), 3u);
    CHECK(loaded.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(!loaded.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    CHECK(error == "ALC3: this collision was cooked as version 3, this program needs version 7: cook the chapter again");
    CHECK(!loaded.resident_block());
    CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
    CHECK(!loaded.load_level_cooked(file.path, linker, key, {}, &error, 3));
    CHECK(error == "ALC3: this collision was cooked as version 7, this program needs version 3: cook the chapter again");
    // The solids of version 5 had no materials.
    auto old = file.read();
    old[4] = 5;
    rehash(old);
    file.write(old);
    CHECK(!loaded.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    CHECK(error == "ALC3: this collision was cooked as version 5, this program needs version 7: cook the chapter again");
}

// Answers of the PC walk (0x00dbab60 in an emulator) through made trees. `split` is the height of the node before a triangle,
// see alc3::Triangle. The wall and the fence lie 30 beside the box, the other one crosses its middle.
TEST(alc3_a_box_walks_the_leaves_of_a_mesh_like_the_pc) {
    Linker linker;
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core"), object = pkg.import("Core", "Class", core, "Object");
    pkg.add_export(object, 0, 0, "Pipe");
    pkg.add_export(object, 0, 1, "Component");
    File source;
    source.write(pkg.build());
    std::string error;
    linker.add_package(Package::load_file(source.path, &error));
    CHECK(linker.link());
    const auto* package = linker.packages()[0].get();
    auto& summary = const_cast<PackageSummary&>(package->summary());
    summary.version = 536;
    summary.licensee = 43;
    Object *actor = linker.resolve(package, 1), *component = linker.resolve(package, 2);
    const std::vector<std::string> sources{package->name()};
    struct Tri { Vec3 p[3]; uint8_t split; };
    const Vec3 wall[3] = {{-200, 0, -200}, {200, 0, -200}, {0, 0, 300}}, across[3] = {{-5, 200, -200}, {-5, -200, -200}, {-5, 0, 300}},
               fence[3] = {{-200, 0, -200}, {-200, 3, -200}, {-200, 0, 300}}, far[3] = {{400, 300, -50}, {400, 310, -50}, {400, 300, 50}};
    const auto tri = [](const Vec3 (&p)[3], int split) { return Tri{{p[0], p[1], p[2]}, uint8_t(split)}; };
    const Vec3 start{0, 30.00005f, 0}, down{-22, 30, 0}, further{0, 30.0000896f, 0}, short_of{-22, 30.0000362f, 0};
    struct Row { std::vector<Tri> mesh; Vec3 from, to; int triangle; bool inside; } rows[] = {
        // The box of the leaf of the wall begins at y 30: it is met at the end of the move, the other leaf at its start.
        {{tri(wall, 0), tri(across, 1)}, start, down, 1, true},
        {{tri(across, 0), tri(wall, 1)}, start, down, 0, true},
        // The fence makes the leaf 3 thicker. The start lies in both, the left one is asked and ends the walk.
        {{tri(wall, 0), tri(fence, 0), tri(across, 1)}, start, down, 0, false},
        {{tri(across, 0), tri(wall, 1), tri(fence, 0)}, start, down, 0, true},
        // One leaf keeps the earliest of its triangles.
        {{tri(wall, 0), tri(across, 0)}, start, down, 1, true},
        // The wall alone answers, but the move never meets the box of its leaf.
        {{tri(wall, 0), tri(far, 1)}, further, short_of, -1, false},
        {{tri(wall, 0), tri(fence, 0), tri(far, 1)}, further, short_of, 0, false},
    };
    for (const auto& row : rows) {
        CollisionGeometry flat, loaded;
        alc3::Cook cook;
        auto& mesh = cook.meshes.emplace_back();
        cook.hulls.emplace_back();
        for (const auto& t : row.mesh) {
            flat.add_triangle(t.p[0], t.p[1], t.p[2], actor, component, CollisionSource::StaticMesh);
            mesh.push_back({{t.p[0], t.p[1], t.p[2]}, CollisionSource::StaticMesh, 0, t.split});
        }
        flat.finalize();
        cook.placements.push_back({0, uint32_t(row.mesh.size()), 0, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, {1, 1, 1}});
        File file;
        CHECK(flat.save_level_instanced(file.path, linker, solids_key(), sources, &error, &cook));
        CHECK(loaded.load_level_cooked(file.path, linker, solids_key(), sources, &error, 3));
        if (!loaded.resident_block()) return;
        LineTraceQuery query;
        query.complex = true;
        const auto hit = loaded.line_trace(row.from, row.to, {30, 30, 90}, nullptr, -2.f, false, SweepContact::Any, nullptr, &query);
        CHECK_EQ(hit.hit ? hit.triangle : -1, row.triangle);
        if (row.triangle < 0) continue;
        CHECK(hit.time == 0.f && hit.start_penetrating == row.inside);
        CHECK(row.inside ? hit.normal.x > .99f : hit.normal.y > .99f);
    }
}

// A sweep in the game makes such a tree. The next one goes into the memory of the last, and holds nothing of it.
TEST(alc3_the_tree_of_the_next_mesh_takes_no_memory) {
    struct Mesh {
        std::vector<Vec3> points;
        std::vector<alc3::Triangle> triangles;
        alc3::Part part;
        Mesh(int count, int leaf, float at) {
            for (int i = 0; i < count; ++i) {
                alc3::Triangle t{};
                for (int k = 0; k < 3; ++k) {
                    t.vertex[k] = uint16_t(points.size());
                    points.push_back({at + i * 10.f + k, k == 1 ? 5.f : 0.f, k == 2 ? 7.f : 0.f});
                }
                t.ordinal = uint16_t(count - 1 - i);  // our order is another one than that of the package
                t.source = uint8_t(CollisionSource::StaticMesh);
                // Leaves of the same size: the height of a division is that of the lowest set bit of its number.
                if (leaf && t.ordinal && t.ordinal % leaf == 0) {
                    uint32_t height = 1;
                    for (int n = t.ordinal / leaf; n % 2 == 0; n /= 2) ++height;
                    t.set_split(height);
                }
                triangles.push_back(t);
            }
            part.vertices = points.data();
            part.triangles = triangles.data();
        }
    };
    const Mesh large(160, 5, 0), small(20, 5, 900), leaf(4, 0, 50), whole(12, 0, 70);  // `whole`: the cook left no tree
    const auto same = [](const alc3::FaceTree& a, const alc3::FaceTree& b) {
        return a.of == b.of && a.at == b.at && a.nodes.size() == b.nodes.size() &&
               (a.nodes.empty() || !std::memcmp(a.nodes.data(), b.nodes.data(), a.nodes.size() * sizeof(alc3::Node)));
    };
    alc3::FaceTree kept;
    kept.make(large.part, 160);
    CHECK_EQ(kept.nodes.size(), size_t(63));  // 32 leaves
    CHECK_EQ(kept.nodes.capacity(), kept.nodes.size());
    const auto* at = kept.at.data();
    const auto* nodes = kept.nodes.data();
    for (const auto* mesh : {&small, &leaf, &whole, &small, &large}) {
        const auto count = uint32_t(mesh->triangles.size());
        alc3::FaceTree fresh;
        fresh.make(mesh->part, count);
        kept.make(mesh->part, count);
        CHECK(same(kept, fresh));
        CHECK_EQ(fresh.nodes.empty(), mesh == &whole);
        CHECK(kept.at.data() == at && kept.nodes.data() == nodes);
    }
}

// What the PC writes into a hit: the element of a mesh that a line met, the body of a hull, the surface of the BSP. A box names
// no element.
TEST(alc3_contact_names_its_material) {
    SolidLevel level;
    const Vec3 half{16, 16, 16}, at{900, 0, 0};
    level.flat.add_box(at, half, nullptr, nullptr, CollisionSource::StaticMesh);
    level.flat.finalize();
    auto& mesh = level.cook.meshes.emplace_back();
    level.cook.hulls.emplace_back();
    for (uint32_t i = 0; i < 12; ++i) {
        Vec3 p[3];
        level.flat.triangle_vertices(24 + i, p);
        for (auto& v : p) v.x -= at.x;
        mesh.push_back({{p[0], p[1], p[2]}, CollisionSource::StaticMesh, uint8_t(i / 2)});  // an element for each side
    }
    level.cook.placements.push_back({24, 12, 1, {1, 0, 0, 0, 1, 0, 0, 0, 1, at.x, at.y, at.z}, {1, 1, 1}, 1});
    level.cook.placements[0].materials = 0;
    level.cook.materials = {{5, 40, 1, -7}, {6, 0, 6, -30, -31, -32, -33, -34, -35}};
    Linker linker;
    File file;
    std::string error;
    CollisionGeometry loaded;
    CHECK(level.flat.save_level_instanced(file.path, linker, solids_key(), {}, &error, &level.cook));
    CHECK(loaded.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
    if (!loaded.resident_block()) return;
    CHECK(level.flat.same_triangles(loaded, &error));
    LineTraceQuery query;
    query.material = query.bsp_material = true;
    const auto ask = [&](Vec3 from, Vec3 to, Vec3 box = {}) {
        return loaded.line_trace(from, to, box, nullptr, -2.f, false, SweepContact::Any, nullptr, &query);
    };
    // Each side of the box by a line.
    unsigned seen = 0;
    for (const Vec3 way : {Vec3{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}) {
        const auto hit = ask({at.x + 50 * way.x, 3 + 50 * way.y, 5 + 50 * way.z}, {at.x, 3, 5});
        CHECK(hit.hit && hit.source == CollisionSource::StaticMesh && hit.materials && hit.materials->mesh == 6 && hit.materials->count == 6);
        if (!hit.materials) return;
        CHECK_EQ(hit.section, (hit.triangle - 24) / 2);
        seen |= 1u << hit.section;
    }
    CHECK_EQ(seen, 63u);
    const auto box = ask({at.x, 0, 90}, at, {10, 10, 10});
    CHECK(box.hit && box.source == CollisionSource::StaticMesh && box.section == (box.triangle - 24) / 2);  // 0x00dba97f
    for (const Vec3 size : {Vec3{}, Vec3{10, 10, 10}}) {
        const auto crate = ask({600, 0, 90}, {600, 0, 0}, size);
        CHECK(crate.hit && crate.source == CollisionSource::Convex && crate.materials && crate.materials->body == 40 && crate.section == -1);
    }
    // The top of the floor is node 0 with the first material, its side x = 200 is node 2 with the third.
    const auto floor = ask({100, 64, 66}, {100, 64, -34}), side = ask({300, 64, -16}, {150, 64, -16});
    CHECK(floor.hit && floor.source == CollisionSource::Bsp && floor.materials && floor.materials->count == 6);
    if (floor.materials) CHECK_EQ(floor.materials->list()[floor.section], -11);
    if (side.materials) CHECK_EQ(side.materials->list()[side.section], -13);
    CHECK(!ask({100, 64, 66}, {100, 64, -34}, {10, 10, 10}).materials);
    query.bsp_material = false;
    CHECK(!ask({100, 64, 66}, {100, 64, -34}).materials);
    query.material = false;
    CHECK(!ask({600, 0, 90}, {600, 0, 0}).materials);

    // A list that is damaged is no file.
    const auto image = file.read();
    const size_t begin = solids_offset(image);
    const int32_t first[3] = {6, 0, 6};  // the head of the second mesh
    const auto found = std::search(image.begin() + long(begin), image.end(), reinterpret_cast<const uint8_t*>(first), reinterpret_cast<const uint8_t*>(first + 3));
    CHECK(found != image.end());
    const auto word_of = [&](size_t offset) { uint32_t v; std::memcpy(&v, image.data() + offset, 4); return size_t(v); };
    const size_t instances = alc3::kHeader + word_of(12) + sizeof(alc3::Front) + word_of(136) * sizeof(alc3::Mesh) + word_of(alc3::kHeader + word_of(12) + 4) * 8;
    const struct { size_t offset; uint32_t value; } damage[] = {
        {size_t(found - image.begin()), 0xfffffffeu},                        // a mesh that is none
        {size_t(found - image.begin()) + 8, 5},                              // an element less than its triangles name
        {size_t(found - image.begin()) + 8, 100},                            // past the end of the lists
        {instances + offsetof(alc3::Instance, materials), 3},                // inside a list
        {instances + offsetof(alc3::Instance, materials), 0},                // the list of the BSP
        {begin + sizeof(alc3::SolidCounts) + offsetof(alc3::BspNode, material), 6},
    };
    for (const auto& d : damage) {
        auto bad = image;
        std::memcpy(bad.data() + d.offset, &d.value, d.offset == damage[5].offset ? 2 : 4);
        rehash(bad);
        file.write(bad);
        CollisionGeometry other;
        CHECK(!other.load_level_cooked(file.path, linker, solids_key(), {}, &error, 3));
        if (error.rfind("ALC3 solids: ", 0)) std::printf("    damage %zu: %s\n", size_t(&d - damage), error.c_str());
        CHECK(error.rfind("ALC3 solids: ", 0) == 0);
    }
}

namespace {
// The same field of boxes in every level, one mesh of the cook, and `more` boxes of another kind that are the level's own.
struct FieldLevel {
    CollisionGeometry flat;
    File file;
    std::string error;
    explicit FieldLevel(int more, int boxes = 900) {
        for (int i = 0; i < boxes; ++i) flat.add_box({float(i * 10), float(i % 7), 0}, {2, 3, 4});
        for (int i = 0; i < more; ++i) flat.add_box({float(i * 10), 500.f + more, 0}, {2, 3, 4}, nullptr, nullptr, CollisionSource::Convex);
        flat.finalize();
        Linker linker;
        CHECK(flat.save_level_instanced(file.path, linker, solids_key(), {}, &error));
    }
    std::unique_ptr<CollisionGeometry> load(CollisionMeshList* known) {
        Linker linker;
        auto out = std::make_unique<CollisionGeometry>();
        if (!out->load_level_cooked(file.path, linker, solids_key(), {}, &error, 3, known)) return {};
        return out;
    }
};
// The first mesh of the file, as the loader knows it.
alc3::SharedMesh first_mesh(const std::vector<uint8_t>& image) {
    const auto word = [&](size_t offset) { uint32_t v; std::memcpy(&v, image.data() + offset, 4); return size_t(v); };
    const size_t lead = alc3::kHeader + word(12);
    alc3::SharedMesh out;
    std::memcpy(&out.mesh, image.data() + lead + sizeof(alc3::Front), sizeof out.mesh);
    std::memcpy(&out.sum, image.data() + lead + sizeof(alc3::Front) + word(136) * sizeof out.mesh, 8);
    out.size = alc3::mesh_bytes(out.mesh);
    out.bytes.reset(new uint8_t[out.size]);
    std::memcpy(out.bytes.get(), image.data() + word(lead), out.size);
    return out;
}
struct OwnMeshes {
    const bool before = own_meshes;
    explicit OwnMeshes(bool on) { own_meshes = on; }
    ~OwnMeshes() { own_meshes = before; }
};
}

TEST(alc3_levels_share_a_mesh_until_the_last_one_leaves) {
    OwnMeshes share(false);
    FieldLevel a(1), b(3), c(5);
    CollisionMeshList known;
    auto first = a.load(&known), second = b.load(&known);
    CHECK(first && second);
    if (!first || !second) return;
    CHECK_EQ(first->shared_meshes().size(), 1u);
    CHECK_EQ(known.alive(), 1u);
    CHECK(first->shared_meshes()[0] == second->shared_meshes()[0]);
    CHECK(first->shared_meshes()[0]->size > 64 * 1024);  // more than one window of the comparison
    CHECK(second->stats().bytes < first->stats().bytes + 4096);  // both without the mesh; the list counts it
    CHECK_EQ(size_t(*known.held()), first->shared_meshes()[0]->size);
    // The level that brought it leaves first.
    first.reset();
    CHECK_EQ(known.alive(), 1u);
    CHECK(b.flat.same_triangles(*second, &b.error));
    auto third = c.load(&known);
    CHECK(third && third->shared_meshes()[0] == second->shared_meshes()[0]);
    second.reset();
    CHECK(third && c.flat.same_triangles(*third, &c.error));
    // After the last one nothing is left, and the next load reads the file again.
    third.reset();
    CHECK_EQ(known.alive(), 0u);
    CHECK_EQ(size_t(*known.held()), 0u);
    auto again = a.load(&known);
    CHECK(again && a.flat.same_triangles(*again, &a.error));
    CHECK_EQ(known.alive(), 1u);
    // Loading a level anew into the same object, as after a death.
    Linker linker;
    CHECK(again->load_level_cooked(a.file.path, linker, solids_key(), {}, &a.error, 3, &known));
    CHECK(a.flat.same_triangles(*again, &a.error));
    CHECK_EQ(known.alive(), 1u);

    OwnMeshes apart(true);
    auto alone = b.load(&known);
    CHECK(alone && alone->shared_meshes()[0] != again->shared_meshes()[0]);
    CHECK(b.flat.same_triangles(*alone, &b.error));
}

TEST(alc3_two_chapters_share_no_mesh) {
    OwnMeshes share(false);
    FieldLevel a(1), b(3);
    auto chapter = std::make_unique<LevelCollisionWorld>();
    auto next = std::make_unique<LevelCollisionWorld>();
    auto first = a.load(chapter->meshes.get()), second = b.load(next->meshes.get());
    CHECK(first && second && first->shared_meshes()[0] != second->shared_meshes()[0]);
    CHECK_EQ(next->meshes->alive(), 1u);
    // The first chapter ends while a level of it is still in the hands of a loader.
    CHECK(chapter->adopt("A", std::move(first)));
    auto late = b.load(chapter->meshes.get());
    chapter.reset();
    CHECK(late && b.flat.same_triangles(*late, &b.error));
    CHECK(second && b.flat.same_triangles(*second, &b.error));
}

// The memory that the world reports is what its levels and their meshes hold, whoever brought the mesh and whoever left.
TEST(alc3_the_world_counts_a_shared_mesh_while_it_stays) {
    for (const bool apart : {false, true}) {
        OwnMeshes share(apart);
        FieldLevel a(1), b(3);
        LevelCollisionWorld world;
        const auto expect = [&] {
            std::set<const alc3::SharedMesh*> meshes;
            size_t bytes = 0;
            for (const char* name : {"A", "B"}) if (const auto* level = world.level(name)) {
                bytes += level->stats().bytes;
                for (const auto& mesh : level->shared_meshes()) if (meshes.insert(mesh.get()).second) bytes += mesh->size;
            }
            CHECK_EQ(world.stats().bytes, bytes);
            return meshes.size();
        };
        CHECK(world.adopt("A", a.load(world.meshes.get())));
        CHECK_EQ(expect(), 1u);
        const size_t one = world.stats().bytes;
        CHECK(world.adopt("B", b.load(world.meshes.get())));
        CHECK_EQ(expect(), apart ? 2u : 1u);
        world.drop("A");
        CHECK_EQ(expect(), 1u);
        CHECK(world.stats().bytes > one / 2);
        CHECK(world.adopt("A", a.load(world.meshes.get())));
        CHECK_EQ(expect(), apart ? 2u : 1u);
        world.drop("B");
        world.drop("A");
        CHECK_EQ(expect(), 0u);
        CHECK_EQ(world.stats().bytes, 0u);
    }
}

// A bundle hands over the image in memory and says how long it is. That must be the length in the header.
TEST(alc3_an_image_of_another_length_is_refused) {
    FieldLevel a(1);
    const auto whole = a.file.read();
    const auto load = [&](size_t bytes) {
        CollisionMeshList known;
        std::unique_ptr<uint8_t[]> image(new uint8_t[whole.size() + 64]());
        std::memcpy(image.get(), whole.data(), whole.size());
        CollisionGeometry out;
        Linker linker;
        const bool good = out.prepare_level_cooked(a.file.path, solids_key(), &a.error, nullptr, std::move(image), bytes, whole.size() + 64, 3, &known) &&
                          out.bind_level_cooked(linker, {}, &a.error);
        CHECK_EQ(known.alive(), size_t(good));
        return good && a.flat.same_triangles(out, &a.error);
    };
    CHECK(load(whole.size()));
    for (const size_t bytes : {size_t(alc3::kHeader), size_t(4096), whole.size() - 1, whole.size() + 1}) {
        CHECK(!load(bytes));
        CHECK(a.error == "ALC3: image capacity");
    }
}

TEST(alc3_a_mesh_of_the_same_name_with_other_bytes_stays_apart) {
    OwnMeshes share(false);
    FieldLevel a(1);
    const auto image = a.file.read();
    const auto real = first_mesh(image);
    CHECK(real.size > 2 * 64 * 1024);
    CollisionMeshList elsewhere;
    const auto checked = a.load(&elsewhere);
    if (!checked) return;
    for (const size_t at : {size_t(0), size_t(64 * 1024 - 1), size_t(64 * 1024), real.size - 1}) {
        for (const bool real_too : {false, true}) {
            auto other = std::make_shared<alc3::SharedMesh>(first_mesh(image));
            other->bytes[at] ^= 1;
            CollisionMeshList known;
            known.add(other);
            const auto& behind = checked->shared_meshes()[0];
            if (real_too) known.add(behind);
            auto level = a.load(&known);
            CHECK(level && a.flat.same_triangles(*level, &a.error));
            if (!level) continue;
            CHECK(level->shared_meshes()[0] != other);
            CHECK(!std::memcmp(level->shared_meshes()[0]->bytes.get(), real.bytes.get(), real.size));
            CHECK_EQ(level->shared_meshes()[0] == behind, real_too);
        }
    }
}

TEST(alc3_a_load_that_stops_leaves_the_shared_meshes_whole) {
    OwnMeshes share(false);
    FieldLevel a(1), b(3);
    const auto whole = b.file.read();
    const auto mesh = first_mesh(whole);
    const size_t begin = whole.size() - mesh.size;  // its only shared mesh ends the file
    for (const bool resident : {true, false}) {
        CollisionMeshList known;
        std::unique_ptr<CollisionGeometry> first;
        if (resident) first = a.load(&known);
        const size_t before = known.alive();
        CHECK_EQ(before, size_t(resident));
        const auto refused = [&](const std::vector<uint8_t>& bytes) {
            b.file.write(bytes);
            CHECK(!b.load(&known));
            CHECK_EQ(known.alive(), before);
        };
        for (const size_t cut : {size_t(100), begin - 40, begin, begin + 1, begin + 64 * 1024, whole.size() - 1})
            refused({whole.begin(), whole.begin() + std::ptrdiff_t(cut)});
        auto longer = whole;
        longer.push_back(0);
        refused(longer);
        // A byte of the mesh is wrong on the card. The last bit of a corner moves it by a hair, often to the inside of its
        // box: only the checksum of the mesh sees that.
        for (const size_t at : {begin, begin + 70000, begin + mesh.size / 2}) {
            auto bad = whole;
            bad[at] ^= 0x40;
            refused(bad);
        }
        for (size_t corner = 0; corner < 40; ++corner) {
            auto bad = whole;
            bad[begin + corner * 12] ^= 1;
            refused(bad);
        }
        b.file.write(whole);
        auto second = b.load(&known);
        CHECK(second && b.flat.same_triangles(*second, &b.error));
        if (first) CHECK(a.flat.same_triangles(*first, &a.error));
        if (first && second) CHECK(first->shared_meshes()[0] == second->shared_meshes()[0]);
    }
}

// The loader looks for a mesh in the moment in which the game drops the last level with it. It gets a whole mesh or none.
TEST(alc3_the_last_owner_leaves_while_a_loader_asks) {
    alc3::Mesh name{};
    name.vertices = 64, name.nodes = 2, name.triangles = 30;
    const size_t size = 4096;
    CollisionMeshList known;
    std::atomic<int> round{0}, ready{0};
    std::shared_ptr<const alc3::SharedMesh> last;
    constexpr int kRounds = 20000;
    std::thread game([&] {
        for (int i = 1; i <= kRounds; ++i) {
            while (round.load(std::memory_order_acquire) != i) {}
            last.reset();
            ready.store(i, std::memory_order_release);
        }
    });
    int taken = 0, broken = 0;
    for (int i = 1; i <= kRounds; ++i) {
        auto mesh = std::make_shared<alc3::SharedMesh>();
        mesh->mesh = name;
        mesh->sum = 7;
        mesh->size = size;
        mesh->bytes.reset(new uint8_t[size]);
        std::memset(mesh->bytes.get(), i & 255, size);
        last = std::move(mesh);
        known.add(last);
        round.store(i, std::memory_order_release);
        for (volatile int spin = i % 512; spin > 0;) spin = spin - 1;
        size_t after = 0;
        const auto got = known.find(name, 7, size, after);
        while (ready.load(std::memory_order_acquire) != i) {}
        if (!got) continue;
        ++taken;
        for (size_t b = 0; b < size; ++b) broken += got->bytes[b] != uint8_t(i & 255);
    }
    game.join();
    CHECK_EQ(broken, 0);
    CHECK_EQ(known.alive(), 0u);
    std::printf("  the loader won %d of %d times\n", taken, kRounds);
    CHECK(taken > 0 && taken < kRounds);
}

// Every triangle of the staged levels of a zone, with one list for all: the corners of each level are those of its own cook
// before and after the others leave.
TEST(me_campaign_shared_meshes_keep_every_corner) {
    OwnMeshes share(false);
    const char* roots[] = {std::getenv("ME_STORY_STAGE"), std::getenv("ME_FLIGHT_STAGE")};
    size_t levels = 0, shared = 0, blocks = 0;
    for (const char* root : roots) {
        if (!root) continue;
        std::vector<std::filesystem::path> zones;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::follow_directory_symlink))
            if (entry.is_directory() && entry.path().filename() == "collision") zones.push_back(entry.path());
        std::sort(zones.begin(), zones.end());
        for (const auto& zone : zones) {
            std::vector<std::filesystem::path> files;
            for (const auto& entry : std::filesystem::directory_iterator(zone))
                if (entry.path().extension() == ".alc") files.push_back(entry.path());
            std::sort(files.begin(), files.end());
            CollisionMeshList known;
            std::vector<std::unique_ptr<CollisionGeometry>> loaded;
            const auto whole = [&](const CollisionGeometry& level) {
                uint64_t stored = 0, computed = 1;
                bool inside = false;
                std::string error;
                return level.instanced_corner_hash(stored, computed, inside, &error) && stored == computed && inside;
            };
            for (const auto& path : files) {
                std::vector<uint8_t> key;
                auto level = std::make_unique<CollisionGeometry>();
                std::string error;
                const bool ok = level->prepare_level_cooked(path.string(), key, &error, nullptr, {}, 0, 0, 3, &known, &key);
                if (!ok) std::printf("  %s: %s\n", path.string().c_str(), error.c_str());
                CHECK(ok && whole(*level));
                shared += level->shared_meshes().size();
                loaded.push_back(std::move(level));
                ++levels;
            }
            blocks += known.alive();
            // The oldest leave first, then every other one.
            for (const size_t step : {3u, 2u}) {
                for (size_t i = 0; i < loaded.size(); i += step) loaded[i].reset();
                for (const auto& level : loaded) CHECK(!level || whole(*level));
            }
            loaded.clear();
            CHECK_EQ(known.alive(), 0u);
        }
    }
    if (!levels) {
        std::printf("SKIP: needs ME_STORY_STAGE or ME_FLIGHT_STAGE\n");
        return;
    }
    std::printf("  %zu levels hold %zu meshes in %zu blocks\n", levels, shared, blocks);
    CHECK(blocks < shared);
}
