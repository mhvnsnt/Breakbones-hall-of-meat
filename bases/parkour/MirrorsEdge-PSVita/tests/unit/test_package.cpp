#include <cstring>
#include <filesystem>
#include <stdexcept>

#include <unistd.h>

#include "core/activation_timing.h"
#include "core/instance.h"
#include "core/animtree.h"
#include "core/collision.h"
#include "core/linker.h"
#include "core/native_retention.h"
#include "core/package_load_context.h"
#include "core/script.h"
#include "core/vm.h"
#include "pkg_builder.h"
#include "test.h"
#include "fixtures.h"

using namespace amr;
using namespace amrtest;

TEST(script_walk_visits_name_constants_at_the_operand_offset) {
    const Name expected = names().make("Comparison", 3);
    std::vector<uint8_t> code(10);
    code[0] = EX_NameConst;
    std::memcpy(code.data() + 1, &expected.index, 4);
    std::memcpy(code.data() + 5, &expected.number, 4);
    code[9] = EX_EndOfScript;
    ScriptVisitor visitor;
    int calls = 0;
    visitor.on_name_ref = [&](int32_t at, Name value) {
        CHECK_EQ(at, 1);
        CHECK(value == expected);
        ++calls;
    };
    CHECK(walk_script(code, visitor, nullptr));
    CHECK_EQ(calls, 1);
    code.resize(8);
    CHECK(!walk_script(code, visitor, nullptr));
    CHECK_EQ(calls, 1);
}

namespace {

// A package file in the system temp directory, removed when the test ends.
class TempPackage {
public:
    TempPackage(const std::string& stem, const std::vector<uint8_t>& bytes) {
        // The stem is unique per process: two concurrent runs of the suite
        // share the system temp directory and must not rewrite each other's
        // package files mid-read.
        path_ = std::filesystem::temp_directory_path() /
               (stem + "-" + std::to_string(::getpid()) + ".upk");
        std::FILE* f = std::fopen(path_.string().c_str(), "wb");
        if (f) {
            std::fwrite(bytes.data(), 1, bytes.size(), f);
            std::fclose(f);
        }
    }
    ~TempPackage() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
    std::string path() const { return path_.string(); }

private:
    std::filesystem::path path_;
};

// Class Thing with one Int property Count and instance Thing0:
//   [NetIndex][Count = 7][None][tail]  -- the tail stands in for the cooked
// native data (texture pixels, sound) the runtime never reads.
std::vector<uint8_t> build_instance_package(size_t tail) {
    PkgBuilder b;
    const int32_t core = b.import("Core", "Package", 0, "Core");
    const int32_t intp = b.import("Core", "Class", core, "IntProperty");
    const int32_t thing = b.add_export(0, 0, 0, "Thing");  // class_index 0 = Class
    const int32_t count = b.add_export(intp, 0, thing, "Count");
    const int32_t inst = b.add_export(thing, 0, 0, "Thing0");

    Bytes& pc = b.body(count);
    pc.i32(0);
    b.put_name(pc, "None");
    pc.i32(0).i32(0).i32(1).u64(0x1);  // SuperField, Next, ArrayDim, CPF_Edit

    Bytes& cl = b.body(thing);
    cl.i32(0).i32(0).i32(0).i32(count).i32(0).i32(0);  // NetIndex, SuperField,
                                                       // Next, Children, sizes
    cl.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);        // masks, labels, FuncMap
    cl.u32(0).i32(0);                                  // ClassFlags, Within
    b.put_name(cl, "None");                            // ConfigName
    cl.i32(0).i32(0);                                   // component map, interfaces
    b.put_name(cl, "None");                             // DLLBindName
    cl.i32(0);                                          // CDO

    Bytes& ib = b.body(inst);
    ib.i32(0);  // NetIndex
    b.put_name(ib, "Count");
    b.put_name(ib, "IntProperty");
    ib.i32(4).i32(0).i32(7);  // Size, ArrayIndex, value
    b.put_name(ib, "None");
    for (size_t i = 0; i < tail; ++i) ib.u8(uint8_t(i * 37 + 11));
    return b.build();
}

int32_t instance_count(const Linker& lk) {
    Object* o = nullptr;
    for (Object* c : lk.objects())
        if (c && c->path().size() >= 7 && c->path().compare(c->path().size() - 7, 7, ".Thing0") == 0)
            o = c;
    if (!o || !o->props || !o->cls) return -1;
    Property* p = o->cls->find_prop(names().make("Count"));
    if (!p) return -2;
    int32_t v = 0;
    std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

}  // namespace

TEST(package_path_spelling_survives_private_names_cycles_and_missing_imports) {
    PkgBuilder b;
    auto root = b.import("Core", "Package", 0, "OptPathRoot");
    auto child = b.import("Core", "Class", root, "OptNumberedChild");
    auto empty = b.import("Core", "Class", child, "");
    auto cycle = b.import("Core", "Class", -4, "OptCycle");
    auto inner = b.add_export(child, 0, empty, "OptInner");
    b.add_export(child, 0, 0, "optinner");
    std::string err;
    auto bytes = b.build();
    auto p = Package::load("OptPaths", bytes, &err);
    CHECK(p);
    if (!p) return;
    CHECK(p->path_of(0).empty());
    CHECK(p->path_of(empty) == "OptPathRoot.OptNumberedChild");
    CHECK(p->path_of(inner) == "OptPathRoot.OptNumberedChild..OptInner");
    CHECK(p->index_name(1) == p->index_name(2));
    std::string repeated = "OptCycle";
    for (int i = 1; i < 64; ++i) repeated += ".OptCycle";
    CHECK(p->path_of(cycle) == repeated);
    const auto offset = size_t(p->summary().import_offset) + 28 + 24;
    auto patch = [&](size_t at, uint32_t value) {
        for (unsigned j = 0; j < 4; ++j) bytes[at + j] = uint8_t(value >> (24 - 8*j));
    };
    for (int32_t n : {1, -8, INT32_MIN, INT32_MIN + 1, INT32_MAX}) {
        patch(offset, uint32_t(n));
        TempPackage file("amr_private_paths", bytes);
        NameTable local(false, true);
        PackageLoadContext context(local, false);
        auto copy = Package::load_stream(file.path(), &err, context);
        CHECK(copy);
        if (!copy) return;
        CHECK(copy->path_of(child) == "OptPathRoot." + local.str(copy->index_name(child)));
    }
    patch(offset - 8, 9999);  // outer outside both maps
    CHECK(!Package::load("Corrupt", bytes, &err));
    bytes.resize(offset + 2);
    CHECK(!Package::load("Truncated", bytes, &err));

    Linker lk;
    CHECK(lk.link());
    auto* raw = p.get();
    CHECK(lk.link_package(std::move(p), nullptr, &err));
    CHECK(!lk.resolve(raw, cycle));
    CHECK(lk.stats().imports_unresolved == 1);
    CHECK(lk.resolve(raw, child) && lk.resolve(raw, child)->synthesized);
}

TEST(package_empty_array_checks_the_loaded_prefix_without_a_destination) {
    Reader empty;
    empty.bytes(nullptr, 0);
    CHECK(empty.ok());
    CHECK_EQ(empty.pos(), size_t(0));

    const uint8_t bytes[2] = {};
    Reader r(bytes, sizeof bytes);
    r.set_loaded(1);
    ReaderTrace trace;
    r.trace(&trace);
    r.seek(2);
    r.bytes(nullptr, 0);
    CHECK(!r.ok());
    CHECK(trace.overrun);
    CHECK_EQ(trace.max_pos, size_t(2));
}

TEST(package_rejects_bad_tag) {
    std::vector<uint8_t> junk(64, 0);
    std::string err;
    CHECK(!Package::load("Junk", junk, &err));
    CHECK(err == "bad package tag");
}

TEST(package_rejects_other_versions) {
    PkgBuilder b;
    auto bytes = b.build();
    bytes[6] = 0x02;  // low 16 bits of the version word: 0x02B3 = 691
    bytes[7] = 0xB3;
    std::string err;
    CHECK(!Package::load("V", bytes, &err));
    CHECK(err.find("691") != std::string::npos);
}

TEST(package_pc536_stream_and_whole_keep_script_offsets) {
    // A synthetic class with one component-map entry and an expression that
    // reads through a context. The PC skip is relative to the 4-byte header.
    std::vector<uint8_t> bytes;
    auto u16 = [&](uint16_t x) {
        bytes.push_back(uint8_t(x));
        bytes.push_back(uint8_t(x >> 8));
    };
    auto word = [&](uint32_t x) { u16(uint16_t(x)); u16(uint16_t(x >> 16)); };
    auto patch = [&](size_t at, uint32_t x) {
        for (int i = 0; i < 4; ++i) bytes[at + i] = uint8_t(x >> (8 * i));
    };
    word(kPackageTag); word(536 | (43 << 16)); word(0); word(0); word(8);
    const size_t tables = bytes.size();
    bytes.resize(tables + 28 + 16, 0);
    word(0); word(3716); word(60); word(0); word(0); word(0); word(0);
    patch(tables, 2); patch(tables + 4, bytes.size());
    for (std::string name : {"None", "Probe"}) {
        word(name.size() + 1);
        bytes.insert(bytes.end(), name.begin(), name.end());
        bytes.push_back(0);
        word(0); word(0);
    }
    patch(tables + 8, 1); patch(tables + 12, bytes.size()); patch(tables + 20, bytes.size());
    const size_t ex = bytes.size();
    word(0); word(0); word(0); word(1); word(0); word(0); word(0); word(0);
    word(0); word(0);
    word(1); word(1); word(0); word(1);
    bytes.resize(ex + 84, 0);
    const size_t body = bytes.size();
    patch(8, body); patch(ex + 36, body); patch(tables + 24, body);
    bytes.resize(body + 32, 0);
    word(16);
    bytes.push_back(EX_Context);
    bytes.push_back(EX_ObjectConst); word(1);
    u16(5); u16(4);
    bytes.push_back(EX_IntConst); word(42);
    bytes.push_back(EX_EndOfScript);
    bytes.resize(bytes.size() + 26 + 37, 0);  // state and class tails
    patch(ex + 32, bytes.size() - body);
    TempPackage file("pc536", bytes);
    std::string err;
    for (auto mode : {Package::Mode::kWhole, Package::Mode::kStream}) {
        auto p = Package::load_file(file.path(), mode, &err);
        CHECK(p != nullptr);
        if (!p) return;
        Linker lk;
        auto* pkg = p.get();
        lk.add_package(std::move(p));
        lk.link();
        CHECK_EQ(lk.stats().fields_failed, 0);
        CHECK_EQ(lk.stats().scripts_ok, 1);
        auto* node = static_cast<Class*>(lk.resolve(pkg, 1));
        CHECK(node && node->script.size() == 16);
        if (!node || node->script.size() != 16) return;
        CHECK_EQ(script_expr_end(node->script.data(), 16, 0, node), 15);
        Vm vm(lk);
        Frame f;
        f.node = node;
        f.code = node->script.data();
        f.code_size = int32_t(node->script.size());
        int32_t result = 0;
        vm.step(f, node, reinterpret_cast<uint8_t*>(&result));
        CHECK_EQ(result, 42);
        CHECK_EQ(f.ip, 15);
    }
    patch(ex + 40, 0x7fffffff);
    CHECK(!Package::load("BadComponents", bytes, &err));
    patch(ex + 40, 1);
    patch(4, 536 | (42 << 16));
    CHECK(!Package::load("WrongLicensee", bytes, &err));
    patch(4, 536 | (43 << 16));
    patch(tables + 28 + 16 + 12, 2);
    CHECK(!Package::load("Compressed", bytes, &err));
    CHECK(err.find("me_unpack.py") != std::string::npos);
}

TEST(package_reads_tables) {
    auto bytes = build_addone_package();
    std::string err;
    auto p = Package::load("TestPkg", bytes, &err);
    CHECK(p != nullptr);
    if (!p) { std::printf("    %s\n", err.c_str()); return; }
    CHECK_EQ(p->summary().version, 690);
    CHECK_EQ(p->summary().engine_version, 6759);
    CHECK_EQ(p->exports().size(), size_t(4));
    CHECK_EQ(p->imports().size(), size_t(4));
    CHECK(p->path_of(2) == "Thing.AddOne");
    CHECK(p->class_name_of_export(1) == "Function");
}

TEST(linker_parses_fields_and_bytecode) {
    Linker lk;
    lk.add_package(Package::load("TestPkg", build_addone_package(), nullptr));
    lk.link();
    const LinkStats& st = lk.stats();
    for (const auto& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
    CHECK_EQ(st.fields_parsed, 4);
    CHECK_EQ(st.fields_failed, 0);
    CHECK_EQ(st.scripts, 1);
    CHECK_EQ(st.scripts_ok, 1);
    auto* fn = static_cast<Function*>(lk.find("TestPkg.Thing.AddOne"));
    CHECK(fn && fn->kind == ObjKind::Function);
    if (!fn) return;
    CHECK_EQ(fn->script_size_mem, 16);
    CHECK_EQ(int(fn->script.size()), 16);
    CHECK_EQ(fn->num_parms, 2);
    CHECK(fn->return_prop && names().str(fn->return_prop->name) == "ReturnValue");
    CHECK_EQ(fn->parms_size, 8);
    // The local variable reference became a runtime object id in an 8-byte slot.
    Object* a = lk.find("TestPkg.Thing.AddOne.A");
    CHECK(a != nullptr);
    if (a) CHECK_EQ(mem_u32(&fn->script[3]), a->id);
    auto* cls = lk.find_class("TestPkg.Thing");
    CHECK(cls && lk.find_function(cls, names().make("AddOne")) == fn);
    CHECK(lk.natives_by_index().empty());
}

TEST(transcoder_rejects_unknown_token) {
    auto bytes = build_addone_package(/*bad_token=*/true);
    Linker lk;
    lk.add_package(Package::load("TestPkg", bytes, nullptr));
    lk.link();
    CHECK_EQ(lk.stats().scripts_failed, 1);
    bool found = false;
    for (const auto& e : lk.errors()) found |= e.find("unknown token 0x4C") != std::string::npos;
    CHECK(found);
}

TEST(package_stream_matches_whole_tables_and_bodies) {
    auto bytes = build_addone_package();
    TempPackage file("amr_stream_test", bytes);
    std::string err;
    auto whole = Package::load_file(file.path(), Package::Mode::kWhole, &err);
    CHECK(whole != nullptr);
    if (!whole) { std::printf("    %s\n", err.c_str()); return; }
    auto stream = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(stream != nullptr);
    if (!stream) { std::printf("    %s\n", err.c_str()); return; }
    CHECK_EQ(stream->name_map().size(), whole->name_map().size());
    CHECK_EQ(stream->imports().size(), whole->imports().size());
    CHECK_EQ(stream->exports().size(), whole->exports().size());
    CHECK_EQ(stream->summary().export_count, whole->summary().export_count);
    CHECK(whole->file_bytes_read() == whole->file_size());
    CHECK(stream->file_bytes_read() > 0);
    // Every body is byte-identical and every field body is read whole: the
    // linker parses those to the last byte.
    for (size_t e = 0; e < whole->exports().size(); ++e) {
        Reader a = whole->export_reader(e);
        Reader b = stream->export_reader(e);
        CHECK_EQ(b.size(), a.size());
        CHECK(b.loaded() == b.size());
        CHECK_EQ(stream->body_bytes_loaded(e), size_t(whole->exports()[e].serial_size));
        CHECK(a.ok());
        CHECK(b.ok());
        if (a.size() == b.size() && a.size() > 0) CHECK(std::memcmp(a.data(), b.data(), a.size()) == 0);
    }
    // Both link and run the same.
    Linker lk;
    lk.add_package(Package::load_file(file.path(), Package::Mode::kStream, &err));
    lk.link();
    CHECK_EQ(lk.stats().fields_failed, 0);
    CHECK_EQ(lk.stats().scripts_ok, 1);
}

TEST(package_stream_reads_only_the_tagged_prefix) {
    const size_t tail = 4096;
    auto bytes = build_instance_package(tail);
    const size_t instance = 3;  // Thing, Count, Thing0
    TempPackage file("amr_stream_inst", bytes);
    std::string err;
    auto whole = Package::load_file(file.path(), Package::Mode::kWhole, &err);
    auto stream = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(whole != nullptr);
    CHECK(stream != nullptr);
    if (!whole || !stream) { std::printf("    %s\n", err.c_str()); return; }
    CHECK_EQ(whole->exports()[instance - 1].serial_size, int32_t(40 + tail));
    Linker a;
    a.add_package(Package::load_file(file.path(), Package::Mode::kWhole, &err));
    a.link();
    InstanceStats sa;
    instantiate_all(a, &sa);
    Linker b;
    b.add_package(Package::load_file(file.path(), Package::Mode::kStream, &err));
    b.link();
    InstanceStats sb;
    instantiate_all(b, &sb);
    CHECK_EQ(instance_count(a), 7);
    CHECK_EQ(instance_count(b), 7);
    CHECK_EQ(sa.tags_parsed, sb.tags_parsed);
    CHECK_EQ(sa.native_bytes, sb.native_bytes);  // still counts the tail
    // The instance body stops after its None tag (40 bytes) plus the 40-byte
    // floor that covers the subobject layout probes.
    CHECK_EQ(b.packages()[0]->body_bytes_loaded(instance - 1), size_t(44));
    CHECK_EQ(b.packages()[0]->export_bytes_total(), uint64_t(118 + 40 + tail));
    CHECK_EQ(b.packages()[0]->export_bytes_read(), uint64_t(118 + 40 + tail));
}

TEST(package_release_drops_streamed_bodies) {
    auto bytes = build_instance_package(64);
    TempPackage file("amr_stream_rel", bytes);
    std::string err;
    auto p = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    Reader r = p->export_reader(2);
    CHECK_EQ(r.size(), size_t(104));
    CHECK(p->body_bytes_loaded(2) > 0);
    p->release_bytes();
    CHECK_EQ(p->body_bytes_loaded(2), size_t(0));
    Reader after = p->export_reader(2);
    CHECK_EQ(after.size(), size_t(104));  // size is still the serial size
    CHECK_EQ(after.loaded(), size_t(0));  // but there is nothing to read
}

TEST(package_retained_native_export_survives_release_and_is_consumed) {
    (void)take_native_export_errors();
    TempPackage file("amr_retained_native", build_instance_package(4096));
    std::string error;
    auto package = Package::load_file(file.path(), Package::Mode::kStream, &error);
    CHECK(package != nullptr);
    if (!package) return;
    constexpr size_t instance = 2;
    std::vector<uint8_t> expected;
    CHECK(package->read_native_export(instance, expected, &error));
    NativeExportEncoder encoder;
    CHECK(package->retain_native_export(instance, &error, &encoder));
    const size_t resident = package->retained_native_export_bytes(instance);
    CHECK(resident > 0);
    CHECK(resident < expected.size());
    package->release_bodies();
    package->release_bytes();
    CHECK(std::filesystem::remove(file.path()));
    CHECK_EQ(package->retained_native_export_bytes(instance), resident);

    const auto before = io_counters();
    std::vector<uint8_t> actual;
    // The start of the export, which stays for the read of all of it.
    for (const size_t size : {size_t(1), size_t(100), expected.size()}) {
        CHECK(package->peek_native_export(instance, size, actual));
        CHECK(actual == std::vector<uint8_t>(expected.begin(), expected.begin() + std::ptrdiff_t(size)));
    }
    CHECK(!package->peek_native_export(instance, expected.size() + 1, actual));
    CHECK(!package->peek_native_export(1, 4, actual));
    CHECK_EQ(package->retained_native_export_bytes(instance), resident);
    CHECK(package->read_native_export(instance, actual, &error));
    CHECK(actual == expected);
#ifdef AMR_TEST_SWITCHES
    // Whoever looks at used up bytes would take the asset for an empty one.
    bool refused = false;
    try {
        (void)package->peek_native_export(instance, 4, actual);
    } catch (const std::logic_error&) {
        refused = true;
    }
    CHECK(refused);
#else
    CHECK(!package->peek_native_export(instance, 4, actual));
#endif
    CHECK_EQ(package->retained_native_export_bytes(instance), size_t(0));
    CHECK(!package->read_native_export(instance, actual, &error));
    CHECK(!package->read_native_export(instance, actual, &error));
    CHECK(!package->read_native_export(1, actual, &error));
    CHECK(actual.empty());
    CHECK(error.find("unavailable after package release") != std::string::npos);
    CHECK_EQ(io_delta(before).native_reopens, uint64_t(0));
    CHECK_EQ(take_native_export_errors().size(), size_t(2));
}

TEST(package_terrain_alpha_survives_release_and_uncached_reads_fail_closed) {
    PkgBuilder builder;
    const int32_t engine = builder.import("Core", "Package", 0, "Engine");
    const int32_t terrain_type = builder.import("Core", "Class", engine, "Terrain");
    const auto first = builder.add_export(terrain_type, 0, 0, "Terrain_0");
    const auto second = builder.add_export(terrain_type, 0, 0, "Terrain_1");
    auto& body = builder.body(first);
    body.i32(0);
    for (const char* name : {"NumVerticesX", "NumVerticesY"}) {
        builder.put_name(body, name);
        builder.put_name(body, "IntProperty");
        body.i32(4).i32(0).i32(2);
    }
    builder.put_name(body, "None");
    body.u32(4).u64(0);             // heights
    body.u32(4).u32(0);             // flags
    body.u32(1).u32(4).u32(0x00005700); // one alpha map
    builder.body(second) = body;

    std::string error;
    auto package = Package::load("TerrainRetention", builder.build(), &error);
    CHECK(package);
    if (!package) return;
    Class cls;
    cls.name = names().make("Terrain");
    Object terrain;
    terrain.cls = &cls;
    terrain.package = package.get();
    terrain.export_index = first - 1;
    const auto* cached = terrain_alpha_maps(&terrain);
    CHECK(cached && cached->maps.size() == 1 && cached->maps[0][2] == 87);
    package->release_bytes();
    (void)take_native_export_errors();
    const auto before = io_counters();
    CHECK(terrain_alpha_maps(&terrain) == cached);
    CHECK(take_native_export_errors().empty());
    terrain.export_index = second - 1;
    CHECK(terrain_alpha_maps(&terrain) == nullptr);
    CHECK(terrain_alpha_maps(&terrain) == nullptr);
    CHECK_EQ(take_native_export_errors().size(), size_t(1));
    CHECK_EQ(io_delta(before).native_reopens, uint64_t(0));
}

TEST(package_released_shared_exports_report_streamed_level_misses_at_retention) {
    PkgBuilder builder;
    const int32_t engine = builder.import("Core", "Package", 0, "Engine");
    const int32_t sequence_type = builder.import("Core", "Class", engine, "AnimSequence");
    const int32_t mesh_type = builder.import("Core", "Class", engine, "SkeletalMesh");
    const int32_t static_type = builder.import("Core", "Class", engine, "StaticMesh");
    const auto clip = builder.add_export(sequence_type, 0, 0, "Clip");
    const auto mesh = builder.add_export(mesh_type, 0, 0, "Mesh");
    const auto shell = builder.add_export(static_type, 0, 0, "Shell");
    for (auto e : {clip, mesh, shell}) {
        auto& body = builder.body(e);
        body.i32(0);
        builder.put_name(body, "None");
        body.u32(0).u32(0).u32(0).u32(0);
    }
    std::string error;
    auto package = Package::load("SharedAssets", builder.build(), &error);
    CHECK(package);
    if (!package) return;
    package->release_bytes();
    (void)take_native_export_errors();
    Class sequence_class, mesh_class, static_class;
    sequence_class.name = names().make("AnimSequence");
    mesh_class.name = names().make("SkeletalMesh");
    static_class.name = names().make("StaticMesh");
    Object objects[3];
    const std::pair<Class*, int32_t> rows[] = {{&sequence_class, clip}, {&mesh_class, mesh}, {&static_class, shell}};
    for (int i = 0; i < 3; ++i) {
        objects[i].cls = rows[i].first;
        objects[i].package = package.get();
        objects[i].export_index = rows[i].second - 1;
    }
    Linker lk;
    const auto before = io_counters();
    animtree_retain_native_assets(lk, {&objects[0], &objects[1]}, "Chapter1_Test_NPC");
    auto errors = take_native_export_errors();
    CHECK_EQ(errors.size(), size_t(2));
    for (const auto& line : errors) {
        CHECK(line.find("SharedAssets export") != std::string::npos);
        CHECK(line.find("Chapter1_Test_NPC") != std::string::npos);
    }
    // Static mesh bounds and collision report the same miss instead of
    // returning nothing.
    Vec3 center{}, extent{};
    CHECK(!collision_static_mesh_bounds(&objects[2], center, extent));
    errors = take_native_export_errors();
    CHECK_EQ(errors.size(), size_t(1));
    CHECK(!errors.empty() && errors[0].find("SharedAssets export 3 Shell") != std::string::npos);
    CHECK_EQ(io_delta(before).native_reopens, uint64_t(0));
}

TEST(package_release_bodies_rereads_without_double_counting) {
    const size_t tail = 64;
    auto bytes = build_instance_package(tail);
    TempPackage file("amr_stream_relb", bytes);
    std::string err;
    auto p = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    Reader first = p->export_reader(2);
    CHECK(first.ok());
    CHECK(first.loaded() > 0);
    std::vector<uint8_t> whole(first.data(), first.data() + first.loaded());
    const uint64_t read_after_first = p->file_bytes_read();
    p->release_bodies();
    CHECK_EQ(p->body_bytes_loaded(2), size_t(0));
    // The collision build's reader re-fetches the prefix into the one scratch
    // buffer; the export was counted before, so the total does not grow.
    Reader again = p->export_reader(2);
    CHECK(again.ok());
    CHECK(again.loaded() > 0);
    CHECK(again.loaded() <= again.size());
    CHECK(std::memcmp(again.data(), whole.data(), again.loaded()) == 0);
    CHECK_EQ(p->file_bytes_read(), read_after_first);
    // A body nobody read before is a first read, so it is counted.
    const uint64_t before_field = p->file_bytes_read();
    Reader field = p->export_reader(1);
    CHECK(field.ok());
    CHECK(p->file_bytes_read() > before_field);
    // Closing the file keeps the total and makes later reads impossible.
    const uint64_t total = p->file_bytes_read();
    p->release_bytes();
    CHECK_EQ(p->file_bytes_read(), total);
    Reader gone = p->export_reader(2);
    CHECK_EQ(gone.loaded(), size_t(0));
}

TEST(package_keep_bodies_frees_the_others_and_counts_a_late_read) {
    auto bytes = build_instance_package(64);
    TempPackage file("amr_stream_keep", bytes);
    std::string err;
    auto p = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    const auto body = [&](size_t e) {
        Reader r = p->export_reader(e);
        CHECK(r.ok() && r.loaded() > 0);
        return std::vector<uint8_t>(r.data(), r.data() + r.loaded());
    };
    const auto field = body(1), instance = body(2);
    const auto before = p->memory().bodies;
    p->keep_bodies({2});
    CHECK_EQ(p->memory().bodies, uint64_t(instance.size()));
    CHECK(p->memory().bodies < before);
    // The kept body is served from memory, the other one from the file, once.
    const auto read = p->file_bytes_read();
    CHECK(body(2) == instance);
    CHECK_EQ(p->file_bytes_read(), read);
    CHECK_EQ(p->late_bodies(), 0u);
    CHECK(body(1) == field);
    CHECK_EQ(p->late_bodies(), 1u);
    CHECK(body(1) == field && body(2) == instance);
    CHECK_EQ(p->late_bodies(), 1u);
    p->release_bytes();
    CHECK_EQ(p->export_reader(2).loaded(), size_t(0));
}

TEST(package_io_counters_separate_card_bytes_from_served_bytes) {
    auto bytes = build_instance_package(64 * 1024);
    TempPackage file("amr_io_counters", bytes);
    std::string err;
    auto p = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    const IoCounters before = io_counters();
    const BodyIoCounters bodies_before = body_io_counters();
    Reader prefix = p->export_reader(2);  // the instance: tagged prefix only
    CHECK(prefix.ok());
    CHECK(prefix.loaded() < prefix.size());
    Reader field = p->export_reader(1);  // the property: read whole
    CHECK(field.ok());
    CHECK_EQ(field.loaded(), field.size());
    const IoCounters d = io_delta(before);
    // Every request is either a window hit or one card read, and the sizes
    // histogram covers exactly the reads.
    CHECK(d.requests >= 2);
    CHECK_EQ(d.window_hits + d.reads, d.requests);
    CHECK(d.reads >= 1);
    CHECK(d.disk_bytes >= d.served_bytes);
    uint64_t sized = 0;
    for (int i = 0; i < 8; ++i) sized += d.hist[i];
    CHECK_EQ(sized, d.reads);
    CHECK(!io_histogram(d).empty());
    const BodyIoCounters b = body_io_delta(bodies_before);
    CHECK_EQ(b.prefix_reads, uint64_t(1));
    CHECK_EQ(b.whole_reads, uint64_t(1));
    CHECK(b.prefix_bytes > 0);
    CHECK(b.prefix_bytes < b.prefix_serial);  // the cooked tail stayed on disk
}

TEST(package_window_reuses_partial_overlap) {
    // A header and table followed by sections on both sides of the window limit.
    constexpr size_t window = 16 * 1024, header = 512;
    std::vector<uint8_t> bytes(header + 3 * window + 97);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 37 + i / 251);
    TempPackage file("amr_io_overlap", bytes);
    NameTable local(false);
    PackageLoadContext context(local, false);
    context.geometry_fixed = true;
    context.window = window;
    auto reader = PackageFile::open(file.path(), nullptr, context);
    CHECK(reader);
    if (!reader) return;
    auto read = [&](size_t at, size_t n) {
        std::vector<uint8_t> out(n);
        CHECK(reader->read(at, out.data(), n));
        CHECK_EQ(std::memcmp(out.data(), bytes.data() + at, n), 0);
    };
    read(0, header);
    read(header, window);  // slide the overlapping bytes, fetch only 512 new ones
    CHECK_EQ(reader->bytes_disk(), window + header);
    CHECK_EQ(context.io.hist[0], 1u);
    read(header, window);  // the complete replacement window must still hit
    CHECK_EQ(context.io.window_hits, 1u);
    read(window, window + header);  // direct read consumes the last 512 cached bytes
    read(2 * window + header, window + 1);
    read(3 * window + header + 1, 96);
    CHECK_EQ(context.io.reads, 5u);
    CHECK_EQ(context.io.seeks, 0u);
    CHECK_EQ(context.io.disk_bytes, bytes.size());
    CHECK_EQ(reader->bytes_disk(), bytes.size());
    CHECK_EQ(context.io.served_bytes, bytes.size() + window + header);
    CHECK_EQ(reader->bytes_read(), context.io.served_bytes);
    read(0, header);  // a backward jump still repositions the file
    CHECK_EQ(context.io.seeks, 1u);
}

TEST(package_read_window_is_a_bounded_knob) {
    const size_t window = package_read_window_bytes();
    const size_t block = package_read_block_bytes();
    package_read_window(4096);
    CHECK_EQ(package_read_window_bytes(), size_t(4096));
    CHECK_EQ(package_read_block_bytes(), size_t(256));
    package_read_window(1);  // clamped up
    CHECK_EQ(package_read_window_bytes(), size_t(1024));
    package_read_window(64 * 1024 * 1024);  // clamped down
    CHECK_EQ(package_read_window_bytes(), size_t(256 * 1024));
    // A body read under a small window never pulls more than the window, and
    // the bytes handed to the parser are the same as under a large one.
    auto bytes = build_instance_package(8 * 1024);
    TempPackage file("amr_io_window", bytes);
    std::string err;
    auto p = Package::load_file(file.path(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    package_read_window(1024);
    const IoCounters small_before = io_counters();
    Reader small = p->export_reader(2);
    const IoCounters small_d = io_delta(small_before);
    uint64_t biggest = 0;
    for (int i = 2; i < 8; ++i) biggest += small_d.hist[i];  // buckets above 16 KiB
    CHECK_EQ(biggest, uint64_t(0));
    CHECK(small.ok());
    package_read_window(window);
    Reader large = p->export_reader(2);
    CHECK(large.ok());
    CHECK_EQ(large.loaded(), small.loaded());
    CHECK_EQ(std::memcmp(large.data(), small.data(), small.loaded()), 0);
    package_read_window(window);
    CHECK_EQ(package_read_window_bytes(), window);
    CHECK_EQ(package_read_block_bytes(), block);
}

TEST(linker_path_index_keeps_duplicate_paths) {
    PathIndex index;
    Object a, b, c;
    index.add("core.object.thing", &a);
    index.add("core.object.other", &c);
    CHECK_EQ(index.size(), size_t(2));
    size_t n = 0;
    CHECK(index.lookup("core.object.thing", &n) != nullptr);
    CHECK_EQ(n, size_t(1));
    index.add("core.object.thing", &b);
    Object* const* list = index.lookup("core.object.thing", &n);
    CHECK(list != nullptr);
    CHECK_EQ(n, size_t(2));
    if (list && n == 2) {
        CHECK(list[0] == &a);
        CHECK(list[1] == &b);
    }
    CHECK(!index.contains("core.object.missing"));
    const PathIndex::Memory m = index.memory();
    CHECK(m.text > 0);
    CHECK(m.entries > 0);
    CHECK(m.slots > 0);
    CHECK(m.duplicates > 0);
    index.compact();
    CHECK(index.memory().total() > 0);
    CHECK_EQ(index.lookup("core.object.other", &n) != nullptr, true);
}

TEST(linker_memory_report_counts_the_graph) {
    auto bytes = build_addone_package();
    TempPackage file("amr_mem_report", bytes);
    std::string err;
    Linker lk;
    lk.add_package(Package::load_file(file.path(), Package::Mode::kStream, &err));
    lk.link();
    const MemoryReport r = lk.memory_report();
    CHECK(r.object_count > 0);
    CHECK(r.package_tables > 0);
    CHECK(r.package_bodies > 0);
    CHECK(r.path_entries > 0);
    CHECK(r.names > 0);
    CHECK(r.accounted() > r.name_table);
    CHECK(!r.rows.empty());
    uint64_t row_total = 0;
    for (const MemoryReport::Row& row : r.rows) row_total += row.objects + row.props;
    CHECK(row_total > 0);
}

TEST(native_retention_manifest_binds_level_and_export_identity) {
    PkgBuilder builder;
    const auto engine = builder.import("Core", "Package", 0, "Engine");
    const auto mesh_type = builder.import("Core", "Class", engine, "SkeletalMesh");
    const auto mesh = builder.add_export(mesh_type, 0, 0, "Mesh");
    builder.body(mesh).u32(123);
    std::string error;
    auto p = Package::load("Chapter1_Test_P", builder.build(), &error);
    CHECK(p);
    if (!p) return;

    NativeRetention input;
    input.level = p->name();
    input.pack_id.assign(64, 'a');
    input.packages[input.level] = {p->file_size(), p->summary().guid, uint32_t(p->exports().size()),
                                   {{uint32_t(mesh - 1), RetainedKind::SkeletalMesh}}};
    auto bytes = encode_native_retention(input);
    {
        TempPackage image("amr_retention_image", bytes);
        NativeRetention manifest;
        CHECK(manifest.open(image.path(), input.level, error) == NativeRetention::Open::Ready);
        CHECK(manifest.validate(*p, error));
        CHECK(manifest.open(image.path(), "Chapter1_Wrong_P", error) == NativeRetention::Open::Invalid);
        CHECK(manifest.packages.empty());
    }
    {
        // A rehashed image still needs to match the actual export class.
        input.packages[input.level].rows[0].kind = RetainedKind::Sequence;
        TempPackage wrong_class("amr_retention_wrong_class", encode_native_retention(input));
        NativeRetention manifest;
        CHECK(manifest.open(wrong_class.path(), input.level, error) == NativeRetention::Open::Ready);
        CHECK(!manifest.validate(*p, error));
    }
    {
        bytes.back() ^= 1;
        TempPackage corrupt("amr_retention_corrupt", bytes);
        NativeRetention manifest;
        CHECK(manifest.open(corrupt.path(), input.level, error) == NativeRetention::Open::Invalid);
        CHECK(error.find("checksum mismatch") != std::string::npos);
    }
    input.level.assign(256, 'x');
    bool rejected_long_name = false;
    try {
        (void)encode_native_retention(input);
    } catch (const std::invalid_argument&) {
        rejected_long_name = true;
    }
    CHECK(rejected_long_name);
}

TEST(native_retention_compressed_tail_preserves_offset_and_bytes) {
    PkgBuilder b;
    const auto index = uint32_t(b.add_export(0, 0, 0, "Test") - 1);
    // Stand-in for a tagged prefix and an easily compressible animation tail.
    constexpr size_t prefix = 64;
    for (size_t i = 0; i < 8192; ++i) b.body(int32_t(index + 1)).u8(uint8_t(i & 7));
    std::string error;
    auto p = Package::load("NativeTail", b.build(), &error);
    CHECK(p);
    if (!p) return;
    std::vector<uint8_t> original, decoded;
    CHECK(p->read_native_export(index, original, &error));
    if (original.size() <= prefix) return;
    NativeExportEncoder encoder;
    AnimationRetentionTiming times;
    auto* previous = animation_retention;
    {
        AnimationRetentionScope scope(times);
        CHECK(p->retain_native_tail(index, original, prefix, &encoder));
    }
    CHECK(animation_retention == previous);
    CHECK_EQ(times.compressions, 1u);
    CHECK_EQ(times.reads, 0u);  // the caller supplied the body
    CHECK(p->retained_native_export_bytes(index) > 0);
    CHECK(p->retained_native_export_bytes(index) < original.size() - prefix);
    p->release_bytes();
    size_t omitted = 0;
    CHECK(p->read_native_export(index, decoded, &error, &omitted));
    CHECK_EQ(omitted, prefix);
    CHECK(decoded == std::vector<uint8_t>(original.begin() + prefix, original.end()));
    CHECK_EQ(p->retained_native_export_bytes(index), size_t(0));
}
