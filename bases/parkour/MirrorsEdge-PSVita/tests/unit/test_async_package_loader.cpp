#include "test.h"
#include "temp_dir.h"
#include "pkg_builder.h"
#include "core/async_package_loader.h"
#include "core/streaming.h"
#include "core/world.h"
#include "core/arrival_timing.h"
#include "core/instance.h"
#include "core/body_blob.h"
#include "core/body_blob_cook.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>
using namespace amr;
using namespace amrtest;
namespace {
struct Fixture {
    const TempDir scratch{"amr-async-package-XXXXXX"};
    const std::string& dir = scratch.path;
    void write(bool fields = false) {
        PkgBuilder b;
        const auto core = b.import("Core", "Package", 0, "Core");
        const auto cls = b.import("Core", "Class", core, "Object");
        auto e = b.add_export(fields ? 0 : cls, 0, 0, "DT_Private_Object");
        auto& body = b.body(e); body.i32(0);
        b.put_name(body, "Count"); b.put_name(body, "IntProperty");
        body.i32(4).i32(0).i32(123456); b.put_name(body,"None");
        auto data = b.build(); std::ofstream f(dir+"/Level.upk",std::ios::binary);
        f.write(reinterpret_cast<const char*>(data.data()),data.size());
    }
};
}
TEST(async_package_private_names_headers_and_raw_value_parity) {
    Fixture f; f.write();
    AsyncPackageLoader worker(f.dir, "");
    const auto name_count = names().size(); const auto calls = perf::now_calls;
    CHECK(worker.prefetch("Level")); CHECK(!worker.prefetch("Level"));
    // Owner changes its table and counters concurrently with the worker. TSan
    // checks that private parsing never visits either live mutable structure.
    for (int i=0;i<300;++i) names().make("DT_Owner_"+std::to_string(i));
    CHECK(names().find("DT_Private_Object") == UINT32_MAX);
    auto result = worker.take("Level"); CHECK(result.package != nullptr); CHECK(result.error.empty());
    CHECK(result.request_us <= result.start_us); CHECK(result.start_us <= result.finish_us);
    CHECK(result.overlap_us <= result.finish_us - result.start_us);
    CHECK(result.take_us > 0);
    CHECK_EQ(perf::now_calls, calls); CHECK(names().size() > name_count);
    if (!result.package) return;
    auto& pkg = *result.package;
    CHECK(names().str(pkg.exports()[0].name) == "DT_Private_Object");
    Reader r = pkg.export_reader(0); r.i32(); auto tag = pkg.prepared_tag(r.here());
    CHECK(tag != nullptr); if (!tag) return;
    CHECK_EQ(tag->size, 4); CHECK(names().str(tag->name) == "Count");
    Linker lk; Class cls; Property count;
    count.pk=PropKind::Int; count.name=names().make("Count"); count.offset=0;count.elem_size=4;count.array_dim=1;
    cls.all_props.push_back(&count);cls.own_props.push_back(&count);
    int32_t cached=0, raw=0; InstanceStats a,b;
    CHECK_EQ(parse_tagged_properties(lk,pkg,r,&cls,reinterpret_cast<uint8_t*>(&cached),&a),1);
    auto p = Package::load_file(f.dir+"/Level.upk", &result.error);
    Reader rr=p->export_reader(0);rr.i32();
    CHECK_EQ(parse_tagged_properties(lk,*p,rr,&cls,reinterpret_cast<uint8_t*>(&raw),&b),1);
    CHECK_EQ(cached,123456);CHECK_EQ(cached,raw);CHECK_EQ(r.pos(),rr.pos());
    pkg.release_bytes(); CHECK(pkg.prepared_tag(reinterpret_cast<const uint8_t*>(1)) == nullptr);
}
TEST(async_package_cancel_shutdown_missing_and_fields_fail_closed) {
    Fixture f;f.write();
    for (int i=0;i<15;++i) {
        AsyncPackageLoader worker(f.dir, ""); CHECK(!worker.prefetch("../Level"));
        CHECK(worker.prefetch("Level")); worker.cancel("Level");
        if (i%2) { auto r=worker.take("Level");CHECK(r.package != nullptr); }
    }
    { AsyncPackageLoader worker(f.dir, ""); auto r=worker.take("Missing"); CHECK(!r.package);CHECK(!r.error.empty()); }
    f.write(true);
    { AsyncPackageLoader worker(f.dir, ""); auto r=worker.take("Level");CHECK(!r.package);CHECK(r.error.find("instance-only")!=std::string::npos); }
}
TEST(async_package_field_bodies_cancel_and_resume_names) {
    Fixture f;
    f.write(true);
    AsyncPackageLoader worker(f.dir, "");
    AsyncPackageLoader::Result result;
    const auto path = f.dir + "/Level.upk";
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    auto poll = [&](unsigned& units) {
        if (std::chrono::steady_clock::now() > until) throw std::runtime_error("worker timeout");
        std::this_thread::yield();
        return worker.poll_bodies("Level", units, result);
    };
    CHECK(worker.start_bodies("Level", path));
    unsigned units = 1;
    while (units) CHECK(!poll(units));
    worker.cancel("Level");
    CHECK(!poll(units));
    CHECK(worker.start_bodies("Level", path + ".missing"));
    while (!poll(units)) {}
    CHECK(!result.package && !result.error.empty());
    CHECK(worker.start_bodies("Level", path));
    unsigned used = 0;
    for (;;) {
        units = 1;
        const bool done = poll(units);
        used += 1 - units;
        if (done) break;
    }
    CHECK(used > 3);
    CHECK(result.package && result.error.empty());
    if (!result.package) return;
    CHECK(result.package->body_bytes_loaded(0) > 0);
    CHECK(names().str(result.package->exports()[0].name) == "DT_Private_Object");
    CHECK(names().str(result.package->imports().back().name) == "Object");
    CHECK(names().str(result.package->fname()) == "Level");
}

TEST(async_package_selected_ranges_are_private_and_budgeted) {
    Fixture f;
    f.write();
    AsyncPackageLoader worker(f.dir, "");
    auto pkg = Package::load_file(f.dir + "/Level.upk", Package::Mode::kStream, nullptr);
    CHECK(pkg != nullptr);
    if (!pkg) return;
    const auto& ex = pkg->exports().front();
    const auto count = size_t(ex.serial_size);
    std::vector<uint8_t> expected(count), bytes(count);
    CHECK(pkg->read_range(ex.serial_offset, expected.data(), count));
    CHECK(!worker.start_meshes(*pkg, {0}, count));
    CHECK(worker.start_meshes(*pkg, {0, 0, SIZE_MAX}, count + 256));
    CHECK(worker.poll_meshes(*pkg, false));
    {
        ArrivalTick tick;
        const auto before = io_counters();
        CHECK(pkg->read_range(ex.serial_offset, bytes.data(), count));
        CHECK(bytes == expected);
        CHECK_EQ(io_delta(before).requests, 0u);
        CHECK_EQ(tick.finish().card_reads, 0u);
    }
    pkg->discard_staged_assets();
    CHECK(worker.start_meshes(*pkg, {0}, count + 256));
    worker.cancel("Level");
    CHECK(!worker.poll_meshes(*pkg, false));
    CHECK(worker.take("Level").package != nullptr);
}

// Escape_p names Escape_R1-R2_Slc_Lgts, its file is Escape_R1-R2_Slc_lgts. The
// streaming cancels with the name of the map.
TEST(async_package_cancel_frees_the_worker_under_the_name_of_the_map) {
    Fixture f;
    f.write();
    AsyncPackageLoader worker(f.dir, "");
    const auto path = f.dir + "/Level.upk";
    auto pkg = Package::load_file(path, Package::Mode::kStream, nullptr);
    CHECK(pkg != nullptr);
    if (!pkg) return;
    CHECK(worker.start_meshes(*pkg, {0}, 1u << 20));
    worker.cancel("LEVEL");
    bool started = false;
    for (int i = 0; i < 2000 && !started; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        started = worker.start_bodies("Next", path);
    }
    CHECK(started);
}

TEST(async_package_owner_names_and_profiling_during_worker_reads) {
    Fixture f;
    PkgBuilder builder;
    const auto core = builder.import("Core", "Package", 0, "Core");
    const auto cls = builder.import("Core", "Class", core, "Object");
    for (int i = 0; i < 8192; ++i) {
        const auto e = builder.add_export(cls, 0, 0, "WorkerExport" + std::to_string(i));
        auto& body = builder.body(e);
        body.i32(0);
        builder.put_name(body, "None");
    }
    const auto bytes = builder.build();
    {
        std::ofstream out(f.dir + "/Level.upk", std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    auto& owner = names();
    const Name anchor = owner.make("OwnerStreamingAnchor");
    const bool profiling = perf::on, exclusive = perf::exclusive_on;
    perf::on = true;
    perf::exclusive_on = true;
    const auto name_calls = perf::rows[perf::kNameMake].calls;
    const auto zones = perf::exclusive_rows[perf::kIo].calls;
    const auto io = io_counters();

    unsigned owner_calls = 0;
    bool saw_private_table = false, stable_names = true, overlapped = false;
    auto clock_us = [] {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    };
    {
        AsyncPackageLoader worker(f.dir, "");
        for (int cycle = 0; cycle < 6; ++cycle) {
            CHECK(worker.prefetch("Level", true));
            std::vector<uint64_t> samples;
            const auto deadline = clock_us() + 600000;
            do {
                samples.push_back(clock_us());
                if (&names() != &owner) {
                    saw_private_table = true;
                    break;
                }
                // Compare indices and returned strings while interning on the owner.
                stable_names &= owner.make("OwnerStreamingAnchor") == anchor &&
                    owner.find("OwnerStreamingAnchor") == anchor.index &&
                    owner.str(anchor) == "OwnerStreamingAnchor";
                ++owner_calls;
                {
                    perf::Zone zone(perf::kIo);
                }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            } while (clock_us() < deadline && samples.size() < 1000);

            auto result = worker.take("Level");
            CHECK(result.package != nullptr);
            CHECK(result.reads > 0);
            for (const auto sample : samples)
                overlapped |= result.start_us < sample && sample < result.finish_us;
            if (result.package)
                CHECK(owner.str(result.package->exports().back().name) == "WorkerExport8191");
            if (saw_private_table) break;
        }
    }

    CHECK(names().make("OwnerStreamingAnchor") == anchor);
    ++owner_calls;
    {
        perf::Zone zone(perf::kIo);
    }
    perf::on = profiling;
    perf::exclusive_on = exclusive;
    CHECK(!saw_private_table);
    CHECK(stable_names);
    CHECK(overlapped);
    CHECK_EQ(perf::rows[perf::kNameMake].calls - name_calls, owner_calls);
    CHECK_EQ(perf::exclusive_rows[perf::kIo].calls - zones, owner_calls);
    CHECK_EQ(io_counters().reads, io.reads);
    CHECK_EQ(io_counters().disk_bytes, io.disk_bytes);
}

TEST(async_package_large_arena_body_survives_next_small_body) {
    Fixture f; PkgBuilder b;
    const auto core=b.import("Core","Package",0,"Core");
    const auto cls=b.import("Core","Class",core,"Object");
    // A short body first leaves a nonzero small-block cursor; then a dedicated
    // >256KiB body followed by another short body must preserve both images.
    for (int i=0;i<3;++i) {
        auto e=b.add_export(cls,0,0,"Arena"+std::to_string(i));auto& bytes=b.body(e);
        bytes.i32(0);b.put_name(bytes,"Payload");b.put_name(bytes,"StrProperty");
        const int n=i==1 ? 300000 : 32;bytes.i32(n).i32(0);
        for(int j=0;j<n;++j)bytes.u8(uint8_t(j*37+11));b.put_name(bytes,"None");
    }
    auto data=b.build();
    {std::ofstream out(f.dir+"/Level.upk",std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size());}
    AsyncPackageLoader worker(f.dir, "");auto result=worker.take("Level");CHECK(result.package!=nullptr);
    if(!result.package)return;
    for(size_t i=0;i<3;++i) {
        const auto& ex=result.package->exports()[i];Reader reader=result.package->export_reader(i);
        CHECK(reader.loaded()>0);CHECK(std::memcmp(reader.data(),data.data()+ex.serial_offset,reader.loaded())==0);
    }
}

TEST(async_package_blob_and_corrupt_blob_file_fallback_match) {
    Fixture f;f.write();const std::string stamp(64,'a');std::string error;BodyCookInfo info;
    CHECK(body_cook_package(f.dir+"/Level.upk",stamp,"",f.dir+"/Level.amb",true,&info,&error));
    std::vector<uint8_t> reference;
    {AsyncPackageLoader worker(f.dir,stamp);auto r=worker.take("Level");CHECK(r.package!=nullptr);
     if(!r.package)return;CHECK(r.package->has_body_blob());Reader b=r.package->export_reader(0);reference.assign(b.data(),b.data()+b.loaded());}
    // A bad header CRC is rejected and the ordinary file path still produces
    // exactly the same prepared body and owner-local names.
    {
        std::fstream file(f.dir+"/Level.amb",std::ios::in|std::ios::out|std::ios::binary);
        // The CRC depends on the cook revision and can already contain 99.
        file.seekg(172);
        char byte = 0;
        file.get(byte);
        CHECK(file.good());
        file.seekp(172);
        file.put(char(byte ^ 1));
        CHECK(file.good());
    }
    {AsyncPackageLoader worker(f.dir,stamp);auto r=worker.take("Level");CHECK(r.package!=nullptr);
     if(!r.package)return;CHECK(!r.package->has_body_blob());Reader b=r.package->export_reader(0);
     CHECK_EQ(b.loaded(),reference.size());CHECK(std::memcmp(b.data(),reference.data(),reference.size())==0);}
}

TEST(async_package_repeated_private_tables_survive_owner_unload_churn) {
    Fixture f; f.write();
    AsyncPackageLoader worker(f.dir, "");
    auto* owner = &names();
    for (int cycle=0; cycle<30; ++cycle) {
        CHECK(worker.prefetch("Level"));
        for (int i=0; i<100; ++i) names().make("EC_Churn_"+std::to_string(cycle*100+i));
        if (cycle%2) worker.cancel("Level");
        auto result=worker.take("Level");
        CHECK(&names()==owner); CHECK(result.package!=nullptr);
        if(result.package) {
            CHECK(names().str(result.package->exports()[0].name)=="DT_Private_Object");
            result.package->release_bytes();
        }
    }
}

#ifndef _WIN32
namespace {
template<class Make>
decltype(auto) with_slow_reader(Make make) {
    struct Restore {
        const char* old = std::getenv("AMR_ASYNC_DELAY_US");
        const std::string saved = old ? old : "";
        ~Restore() {
            if (old) setenv("AMR_ASYNC_DELAY_US", saved.c_str(), 1);
            else unsetenv("AMR_ASYNC_DELAY_US");
        }
    } restore;
    setenv("AMR_ASYNC_DELAY_US", "260000", 1);
    return make();
}
}

#ifdef AMR_TEST_SWITCHES
namespace {
enum class Budget { Fixed, Elastic, Model, Untimed };
void check_cancelled_mesh_tick(Budget budget) {
    Fixture f;
    f.write();
    auto package = Package::load_file(f.dir + "/Level.upk", Package::Mode::kStream, nullptr);
    CHECK(package != nullptr);
    if (!package) return;
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    LevelStreamGate gate;
    Streaming stream(lk, vm, world);
    stream.set_display_gate(gate);
    stream.set_stock_kismet_actions(true);
    stream.set_slice_units(8192);
    auto ignore = [](const Streaming::ArrivalHooks::Levels&) {};
    stream.set_arrival_hooks({ignore, ignore, ignore});
    const auto& source = *package;
    auto& reader = with_slow_reader([&]() -> auto& {
        return stream.stage_mesh_batch_for_test(std::move(package));
    });

    CHECK(reader.start_meshes(source, {0}, AsyncPackageLoader::kBudget));
    reader.cancel(source.name());
    if (budget == Budget::Model) stream.simulate(std::make_shared<StreamModel>());
    if (budget == Budget::Elastic) stream.set_tick_end(activation_clock() + 10000);
    else if (budget != Budget::Untimed) stream.set_slice_time(10000);
    stream.tick(1);
    CHECK_EQ(gate.entries().size(), 1u);
    if (gate.entries().empty()) return;
    const auto& entry = gate.entries().begin()->second;
    if (budget == Budget::Fixed || budget == Budget::Elastic) {
        // Check ownership and publication, independent of host stopwatch resolution.
        CHECK(reader.busy());
        CHECK(!entry.game_ready);
        CHECK(!reader.busy(true));
        stream.tick(2);
    }
    CHECK(entry.game_ready);
    CHECK(!reader.busy());
}
}
TEST(async_package_streaming_fixed_cancelled_mesh) { check_cancelled_mesh_tick(Budget::Fixed); }
TEST(async_package_streaming_elastic_cancelled_mesh) { check_cancelled_mesh_tick(Budget::Elastic); }
TEST(async_package_streaming_model_cancelled_mesh) { check_cancelled_mesh_tick(Budget::Model); }
TEST(async_package_streaming_untimed_cancelled_mesh) { check_cancelled_mesh_tick(Budget::Untimed); }
#endif

TEST(async_package_realtime_mesh_request_yields_to_cancelled_reader) {
    Fixture f;
    f.write();
    auto worker = with_slow_reader([&] { return AsyncPackageLoader(f.dir, ""); });
    CHECK(worker.start_bodies("Level", f.dir + "/Level.upk"));
    worker.cancel("Level");
    CHECK(worker.meshes_busy(false, true));
    CHECK(!worker.meshes_busy(false, false));
    CHECK(worker.start_bodies("Level", f.dir + "/Level.upk"));
    AsyncPackageLoader::Result read;
    unsigned units = 8192;
    CHECK(worker.poll_bodies("Level", units, read));
    CHECK(read.package != nullptr);
}
#endif

TEST(async_package_stages_mesh_without_collision_file) {
    Fixture f;
    PkgBuilder b;
    const auto engine = b.import("Core", "Package", 0, "Engine");
    const auto cls = b.import("Core", "Class", engine, "SkeletalMesh");
    const auto mesh = b.add_export(cls, 0, 0, "Body");
    auto& body = b.body(mesh);
    b.put_name(body.i32(0), "None");
    body.i32(1234);
    auto data = b.build();
    std::ofstream(f.dir + "/Level.upk", std::ios::binary).write(reinterpret_cast<const char*>(data.data()), data.size());
    AsyncPackageLoader worker(f.dir, "");
    auto result = worker.take("Level");
    CHECK(result.package && !result.collision);
    if (!result.package) return;
    CHECK(result.staged_bytes > 0 && result.resident <= AsyncPackageLoader::kBudget);
    CHECK(result.package->promote_native_asset(mesh - 1));
}

TEST(async_figure_prefix_and_faces_fit_even_when_mesh_compression_does_not) {
    Fixture f;
    PkgBuilder b;
    const auto engine = b.import("Core", "Package", 0, "Engine");
    for (auto type : {"SkeletalMesh", "FaceFXAsset", "FaceFXAnimSet"}) {
        const auto cls = b.import("Core", "Class", engine, type);
        auto& body = b.body(b.add_export(cls, 0, 0, type));
        b.put_name(body.i32(0), "None");
        for (int i = 0; i < (type[0] == 'S' ? 100000 : 100); ++i) body.i32(i);
    }
    auto data = b.build();
    const auto path = f.dir + "/Level.upk";
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), data.size());
    auto pkg = Package::load_stream(path, nullptr, owner_package_context());
    CHECK(pkg);
    if (!pkg) return;
    Package::StageMisses skipped;
    const auto used = pkg->stage_native_assets(96 * 1024, &skipped);
    CHECK_EQ(skipped.count, 1u);
    CHECK_EQ(skipped.bytes, uint64_t(pkg->exports().front().serial_size));
    CHECK(used && used <= 96 * 1024);
    const auto before = io_counters();
    for (const auto& ex : pkg->exports()) {
        std::vector<uint8_t> bytes(std::min<size_t>(32 * 1024, ex.serial_size));
        CHECK(pkg->read_range(ex.serial_offset, bytes.data(), bytes.size()));
        CHECK(!std::memcmp(data.data() + ex.serial_offset, bytes.data(), bytes.size()));
    }
    CHECK_EQ(io_delta(before).reads, 0u);
}
