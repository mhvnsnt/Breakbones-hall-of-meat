#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unistd.h>

#include "core/body_blob_cook.h"
#include "core/instance.h"
#include "core/package_load_context.h"
#include "test.h"

namespace {
using namespace amr;

// v536 map in export order; a run of small bodies ends in a tagged instance
// whose native tail is much larger than the reader's window.
struct StreamFixture {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("me-boot-" + std::to_string(::getpid()) + ".upk");
    std::vector<uint8_t> data;
    size_t table;

    void word(size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) data[at + i] = uint8_t(v >> (8 * i));
    }
    explicit StreamFixture(size_t count) {
        data.resize(92);
        word(0, kPackageTag);
        word(4, 536 | (43 << 16));
        word(20, 2);
        word(24, data.size());
        for (std::string name : {"None", "Probe"}) {
            const size_t start = data.size();
            data.resize(start + 4);
            word(start, name.size() + 1);
            data.insert(data.end(), name.begin(), name.end());
            data.resize(data.size() + 9);
        }
        table = data.size();
        word(28, count);
        word(32, table);
        word(40, table);
        data.resize(table + count * 72);
        word(44, data.size());
        word(8, data.size());
    }
    void body(size_t i, size_t size, bool instance) {
        const size_t entry = table + 72 * i;
        word(entry, instance ? 1 : 0);
        word(entry + 12, 1);
        word(entry + 32, size);
        word(entry + 36, data.size());
        const size_t at = data.size();
        data.resize(at + size);
        if (size >= 4) word(at, uint32_t(i + 42));
        if (size > 12) data.back() = uint8_t(i + 1);
    }
    std::unique_ptr<Package> open(PackageLoadContext& context) const {
        auto* f = std::fopen(path.string().c_str(), "wb");
        if (!f) return nullptr;
        const size_t n = std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
        if (n != data.size()) return nullptr;
        std::string error;
        return Package::load_stream(path.string(), &error, context);
    }
    ~StreamFixture() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

TEST(me_boot_dense_runs_skip_bulk_tails) {
    constexpr size_t count = 4 * 193;
    StreamFixture file(count);
    for (size_t i = 0; i < count; ++i) {
        const bool bulk = i % 193 == 192;
        file.body(i, bulk ? 512 * 1024 : 256, bulk);
    }
    NameTable local(false);
    PackageLoadContext context(local, false);
    context.geometry_fixed = true;
    auto package = file.open(context);
    CHECK(package);
    if (!package) return;
    const auto before = context.io;
    for (size_t i = 0; i < count; ++i) {
        auto r = package->export_reader(i);
        CHECK_EQ(r.u32(), i + 42);
        if (i % 193 == 192) {
            CHECK_EQ(r.u64(), 0u);  // None
            CHECK_EQ(package->body_bytes_loaded(i), 44u);
        } else {
            r.seek(255);
            CHECK_EQ(r.u8(), uint8_t(i + 1));
        }
        CHECK(r.ok());
    }
    CHECK(context.io.reads - before.reads <= 8);
    CHECK(context.io.disk_bytes - before.disk_bytes <= 4 * (192 * 256 + 4096));
    CHECK(package->io_error().empty());
}

TEST(me_boot_unordered_offsets_and_released_bodies) {
    StreamFixture file(5);
    file.body(0, 256, false);
    file.body(3, 13, false);
    file.body(1, 0, false);
    file.body(4, 96 * 1024, false);
    file.body(2, 128, true);
    NameTable local(false);
    PackageLoadContext context(local, false);
    auto package = file.open(context);
    CHECK(package);
    if (!package) return;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i : {0, 4, 2, 3, 0}) {
            auto r = package->export_reader(i);
            CHECK_EQ(r.u32(), i + 42);
            if (i == 4) {
                r.seek(96 * 1024 - 1);
                CHECK_EQ(r.u8(), 5);
            }
            CHECK(r.ok());
        }
        CHECK_EQ(package->export_reader(1).size(), 0u);
        CHECK(package->io_error().empty());
        package->release_bodies();
    }
}

TEST(me_boot_stamped_blobs_are_directory_local_and_optional) {
    StreamFixture file(2);
    auto dir = file.path;
    dir.replace_extension(".stage");
    if (!std::filesystem::create_directory(dir)) {
        CHECK(false);
        return;
    }
    file.path = dir / "Probe.upk";
    file.body(0, 32, false);
    file.body(1, 1024, true);
    NameTable local(false);
    PackageLoadContext context(local, false);
    context.blob_env_read = true;
    CHECK(file.open(context));
    const auto blob = dir / "Probe.amb";
    const auto stamp = dir / "me-boot.id";
    std::string error;
    const std::string id(64, 'a');
    CHECK(body_cook_package(file.path.string(), id, "", blob.string(), true, nullptr, &error));
    for (const auto& text : {std::string(64, 'b') + "\n", id + "\n", id}) {
        std::ofstream(stamp, std::ios::binary) << text;
        auto p = Package::load_stream(file.path.string(), &error, context);
        CHECK(p);
        if (!p) continue;
        CHECK_EQ(p->has_body_blob(), text == id + "\n");
        CHECK(context.pack_id.empty());
        CHECK_EQ(p->export_reader(0).u32(), 42u);
        CHECK_EQ(p->export_reader(1).u32(), 43u);
        CHECK_EQ(p->body_bytes_loaded(1), 44u);
        p->release_bodies();
        CHECK_EQ(p->export_reader(1).u32(), 43u);
        CHECK(p->io_error().empty());
    }
    std::filesystem::remove(stamp);
    std::filesystem::remove(blob);
    std::filesystem::remove(file.path);
    std::filesystem::remove(dir);
}

TEST(me_boot_wsn1_replays_paths_and_rejects_a_single_changed_bit) {
    StreamFixture file(3);
    auto dir = file.path;
    dir.replace_extension(".wsn");
    if (!std::filesystem::create_directory(dir)) { CHECK(false); return; }
    file.path = dir / "Graph.upk";
    file.body(0, 99, false);  // v536 UClass, no fields or defaults
    file.data.back() = 0;
    file.body(2, 12, true);   // out-of-order serial offsets
    file.body(1, 12, true);
    file.word(file.table + 72 + 16, 8);  // Probe_7
    file.word(file.table + 144 + 8, 2);  // child
    file.word(file.table + 144 + 20, 2); // archetype
    file.word(file.table + 144 + 28, 0x1234);

    const auto blob = dir / "Graph.amb";
    const auto stamp = dir / "me-boot.id";
    const std::string id(64, 'c');
    std::ofstream(stamp, std::ios::binary) << id << '\n';
    std::string error;
    const auto run = [&](bool snapshot) {
        auto p = Package::load_file(file.path.string(), Package::Mode::kStream, &error);
        CHECK(p);
        if (!p) return;
        CHECK_EQ(p->has_body_blob(), snapshot);
        if (p->body_blob()) CHECK(p->body_blob()->snapshot());
        // Load both body sections first, so linking can only give bytes back.
        for (size_t i = 0; i < p->exports().size(); ++i) CHECK(p->export_reader(i).ok());
        const auto before = p->memory().blob;
        auto* raw = p.get();
        Linker linker;
        linker.add_package(std::move(p));
        CHECK(linker.link());
        CHECK(linker.errors().empty());
        if (snapshot) CHECK(before >= raw->memory().blob + 3 * sizeof(uint32_t));
        auto* parent = linker.resolve(raw, 2);
        auto* child = linker.resolve(raw, 3);
        CHECK(parent && child);
        if (!parent || !child) return;
        CHECK(linker.find("Graph.Probe_7") == parent);
        CHECK(linker.find("graph.probe_7.probe") == child);
        CHECK(child->archetype == parent && child->outer == parent);
        CHECK_EQ(child->flags, uint64_t(0x1234) << 32);
        CHECK_EQ(raw->export_reader(1).u32(), 43u);
        CHECK_EQ(raw->export_reader(2).u32(), 44u);
        InstanceStats stats;
        CHECK(instantiate_all(linker, &stats));
        CHECK_EQ(stats.objects, 2);
        CHECK(stats.errors.empty());
    };

    std::ofstream(file.path, std::ios::binary).write(reinterpret_cast<const char*>(file.data.data()), file.data.size());
    run(false);
    BodyCookInfo a, b;
    CHECK(body_cook_package(file.path.string(), id, "", blob.string(), true, &a, &error));
    CHECK(body_cook_package(file.path.string(), id, "", blob.string(), false, &b, &error));
    CHECK(!a.sha256.empty() && a.sha256 == b.sha256);
    run(true);
    // A package under another stem has different paths, even with the
    // same stamp, size, GUID and contents.
    const auto alias = dir / "Alias.upk";
    const auto other = dir / "Alias.amb";
    std::filesystem::copy_file(file.path, alias);
    std::filesystem::copy_file(blob, other);
    auto stale = Package::load_file(alias.string(), Package::Mode::kStream, &error);
    CHECK(stale && !stale->has_body_blob());
    stale.reset();
    std::filesystem::remove(alias);
    std::filesystem::remove(other);
    {
        std::fstream f(blob, std::ios::binary | std::ios::in | std::ios::out);
        // First stored WSN1 block, after the AMB1 header and block directory.
        const auto offset = blobfmt::kHeaderBase +
            (a.blocks[0] + a.blocks[1] + a.blocks[2]) * blobfmt::kBlockDesc;
        f.seekg(offset);
        const int byte = f.get();
        CHECK(byte != EOF);
        f.seekp(offset);
        f.put(char(byte ^ 1));
        CHECK(f.good());
    }
    run(false);
    std::filesystem::remove(blob);
    std::filesystem::remove(stamp);
    std::filesystem::remove(file.path);
    std::filesystem::remove(dir);
}
}  // namespace
