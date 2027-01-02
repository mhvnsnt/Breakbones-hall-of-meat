// AMB1 body blob: the cook is deterministic, the blob serves exactly the bytes
// the file path serves, and every mismatch, corrupt block or release drops the
// blob and falls back to the package file.
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <future>
#include <condition_variable>
#include <string>
#include <vector>

#include <unistd.h>

#include "core/body_blob.h"
#include "core/body_blob_cook.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/package.h"
#include "core/package_load_context.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

// A package file plus its cooked blob in a fresh temp directory. The blob is
// cooked with the pack id the tests set on the loader, and the directory is
// removed when the object goes away.
class TempBlobPackage {
public:
    TempBlobPackage(const std::string& stem, const std::vector<uint8_t>& upk,
                    const std::string& pack_id, bool cook = true) {
        std::error_code ec;
        // The directory is unique per process: concurrent runs of the suite
        // share the system temp directory and must not cook into each other's
        // blob directories.
        dir_ = std::filesystem::temp_directory_path(ec) /
               ("amr_blob_" + stem + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir_, ec);
        upk_ = dir_ / (stem + ".upk");
        amb_ = dir_ / (stem + ".amb");
        std::FILE* f = std::fopen(upk_.string().c_str(), "wb");
        if (f) {
            std::fwrite(upk.data(), 1, upk.size(), f);
            std::fclose(f);
        }
        if (cook) {
            std::string err;
            cooked_ = body_cook_package(upk_.string(), pack_id, "", amb_.string(), true, &info_, &err);
            if (!cooked_) err_ = err;
        }
    }
    ~TempBlobPackage() {
        // The PC chapter loader uses the stamp beside each package when
        // no owner stamp is set. Never leak a synthetic ID into its boot.
        package_body_pack_id(previous_id_);
        package_body_blob_enabled(previous_enabled_);
        std::error_code ec;
        std::filesystem::remove(amb_, ec);
        std::filesystem::remove(upk_, ec);
        std::filesystem::remove(dir_, ec);
    }
    std::string upk() const { return upk_.string(); }
    std::string amb() const { return amb_.string(); }
    const BodyCookInfo& info() const { return info_; }
    bool cooked() const { return cooked_; }
    const std::string& error() const { return err_; }

private:
    const std::string previous_id_ = package_body_pack_id();
    const bool previous_enabled_ = package_body_blob_enabled();
    std::filesystem::path dir_, upk_, amb_;
    bool cooked_ = false;
    std::string err_;
    BodyCookInfo info_;
};

// Class Thing with one Int property Count, the class and property bodies as
// fields, and instance Thing0 carrying [NetIndex][Count = 7][None][tail]; the
// tail stands in for the cooked native data the runtime never reads.
std::vector<uint8_t> build_instance_fixture(size_t tail, uint32_t seed = 0) {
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
    cl.i32(0).i32(0).i32(0).i32(count).i32(0).i32(0);
    cl.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
    cl.u32(0).i32(0);
    b.put_name(cl, "None");
    cl.i32(0).i32(0);
    b.put_name(cl, "None");
    cl.i32(0);

    // In the eviction test the field section must exceed the read window,
    // otherwise every AMB body would be served from the cached header read.
    if (seed) {
        for (size_t i = 0; i < 24000; ++i) {
            seed = 1664525u * seed + 1013904223u;
            cl.u8(uint8_t(seed >> 24));
        }
    }

    Bytes& ib = b.body(inst);
    ib.i32(0);  // NetIndex
    b.put_name(ib, "Count");
    b.put_name(ib, "IntProperty");
    ib.i32(4).i32(0).i32(7);
    b.put_name(ib, "None");
    for (size_t i = 0; i < tail; ++i) ib.u8(uint8_t(i * 37 + 11));
    return b.build();
}

std::string blob_pack_id() { return std::string(64, 'a'); }

// Every export's served bytes, as text: "e:<size>/<loaded>:<fnv>".
std::vector<std::string> body_fingerprints(Package& p) {
    std::vector<std::string> out;
    for (size_t e = 0; e < p.exports().size(); ++e) {
        Reader r = p.export_reader(e);
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < r.loaded(); ++i) {
            h ^= r.data()[i];
            h *= 1099511628211ull;
        }
        out.push_back(std::to_string(e) + ":" + std::to_string(r.size()) + "/" +
                      std::to_string(r.loaded()) + ":" + std::to_string(h));
    }
    return out;
}

}  // namespace

TEST(body_blob_cook_is_deterministic) {
    const std::string id = blob_pack_id();
    TempBlobPackage pkg("det", build_instance_fixture(4096), id);
    CHECK(pkg.cooked());
    if (!pkg.cooked()) std::printf("    %s\n", pkg.error().c_str());
    CHECK(pkg.info().prefixes == 1);   // Thing0
    CHECK(pkg.info().wholes >= 2);     // class and property bodies
    // A second cook of the same source bytes, revision and pack id is the same
    // file byte for byte.
    BodyCookInfo again;
    std::string err;
    const std::string second = pkg.amb() + ".2";
    CHECK(body_cook_package(pkg.upk(), id, "", second, true, &again, &err));
    CHECK(again.sha256 == pkg.info().sha256);
    CHECK_EQ(again.file_bytes, pkg.info().file_bytes);
    std::FILE* a = std::fopen(pkg.amb().c_str(), "rb");
    std::FILE* b = std::fopen(second.c_str(), "rb");
    CHECK(a != nullptr && b != nullptr);
    if (a && b) {
        std::vector<uint8_t> x(pkg.info().file_bytes), y(pkg.info().file_bytes);
        CHECK_EQ(std::fread(x.data(), 1, x.size(), a), x.size());
        CHECK_EQ(std::fread(y.data(), 1, y.size(), b), y.size());
        CHECK(std::memcmp(x.data(), y.data(), x.size()) == 0);
    }
    if (a) std::fclose(a);
    if (b) std::fclose(b);
    std::error_code ec;
    std::filesystem::remove(second, ec);
}

TEST(body_blob_serves_the_same_bodies_as_the_package_file) {
    TempBlobPackage pkg("same", build_instance_fixture(4096), blob_pack_id());
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    std::string err;
    auto blob = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(blob != nullptr);
    if (!blob) { std::printf("    %s\n", err.c_str()); return; }
    CHECK(blob->has_body_blob());
    const std::vector<std::string> from_blob = body_fingerprints(*blob);

    package_body_blob_enabled(false);
    auto file = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    package_body_blob_enabled(true);
    CHECK(file != nullptr);
    if (!file) return;
    CHECK(!file->has_body_blob());
    const std::vector<std::string> from_file = body_fingerprints(*file);
    CHECK_EQ(from_blob.size(), from_file.size());
    for (size_t i = 0; i < from_blob.size() && i < from_file.size(); ++i)
        CHECK(from_blob[i] == from_file[i]);
    // The instance body is still served as a prefix: the cooked tail stays out.
    CHECK(blob->body_bytes_loaded(2) < size_t(blob->exports()[2].serial_size));
    // The tables come from section 0: the map is the same as the file's.
    CHECK_EQ(blob->name_map().size(), file->name_map().size());
    CHECK_EQ(blob->exports().size(), file->exports().size());
    CHECK_EQ(blob->table_bytes_read(), file->table_bytes_read());
}

TEST(body_blob_entries_match_the_loader_scan) {
    TempBlobPackage pkg("scan", build_instance_fixture(2048), blob_pack_id());
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    std::string err;
    auto blob = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(blob != nullptr && blob->has_body_blob());
    if (!blob || !blob->has_body_blob()) return;
    package_body_blob_enabled(false);
    auto file = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    package_body_blob_enabled(true);
    CHECK(file != nullptr);
    if (!file) return;
    // cooked_body() is the cook's and the runtime's shared decision; the blob
    // must agree with it export by export, byte for byte.
    for (size_t e = 0; e < blob->exports().size(); ++e) {
        std::vector<uint8_t> want;
        bool whole = false;
        CHECK(file->cooked_body(e, &want, &whole));
        const uint8_t* data = nullptr;
        uint32_t bytes = 0;
        const bool served = blob->body_blob()->body(e, &data, &bytes);
        CHECK(served);
        if (!served) continue;
        CHECK_EQ(int(blob->body_blob()->section_of(e)), whole ? 1 : 2);
        CHECK_EQ(size_t(bytes), want.size());
        if (size_t(bytes) == want.size())
            CHECK(std::memcmp(data, want.data(), want.size()) == 0);
    }
}

TEST(body_blob_pack_id_mismatch_falls_back) {
    TempBlobPackage pkg("id", build_instance_fixture(512), blob_pack_id());
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    std::string err;
    package_body_pack_id(std::string(64, 'b'));
    package_body_blob_enabled(true);
    const BodyBlobCounters before = body_blob_counters();
    auto p = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    CHECK(!p->has_body_blob());
    const BodyBlobCounters counters = body_blob_delta(before);
    CHECK(counters.misses.find("pack id") != std::string::npos);
    // The plain path still serves every body.
    CHECK(p->export_reader(2).loaded() > 0);
    package_body_pack_id(blob_pack_id());
}

TEST(body_blob_corrupt_sections_fall_back) {
    const std::string id = blob_pack_id();
    TempBlobPackage pkg("corrupt", build_instance_fixture(4096), id);
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    std::FILE* f = std::fopen(pkg.amb().c_str(), "r+b");
    CHECK(f != nullptr);
    if (!f) return;
    // Flip one byte of the last stored block (section 2, the instance prefix):
    // the header and the index still parse, so the section itself must fail and
    // that body must come from the package file.
    const uint64_t at = pkg.info().file_bytes - 8;
    CHECK_EQ(std::fseek(f, long(at), SEEK_SET), 0);
    uint8_t byte = 0;
    CHECK_EQ(std::fread(&byte, 1, 1, f), size_t(1));
    byte ^= 0x5A;
    CHECK_EQ(std::fseek(f, long(at), SEEK_SET), 0);
    CHECK_EQ(std::fwrite(&byte, 1, 1, f), size_t(1));
    std::fclose(f);

    package_body_pack_id(id);
    package_body_blob_enabled(true);
    std::string err;
    auto p = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    CHECK(p->has_body_blob());
    CHECK_EQ(p->export_reader(2).loaded(), size_t(44));
    // The served bytes are still the file's.
    package_body_blob_enabled(false);
    auto plain = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    package_body_blob_enabled(true);
    CHECK(plain != nullptr);
    if (plain) {
        const std::vector<std::string> a = body_fingerprints(*p);
        const std::vector<std::string> b = body_fingerprints(*plain);
        for (size_t i = 0; i < a.size() && i < b.size(); ++i) CHECK(a[i] == b[i]);
    }
}

TEST(body_blob_corrupt_tables_fall_back) {
    const std::string id = blob_pack_id();
    TempBlobPackage pkg("tables", build_instance_fixture(64), id);
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    std::FILE* f = std::fopen(pkg.amb().c_str(), "r+b");
    CHECK(f != nullptr);
    if (!f) return;
    // Section 0 is decoded at open: a damaged table section must reject the
    // blob before any parser sees a byte of it.
    const uint64_t at = pkg.info().file_bytes - 300;
    CHECK_EQ(std::fseek(f, long(at), SEEK_SET), 0);
    uint8_t byte = 0;
    CHECK_EQ(std::fread(&byte, 1, 1, f), size_t(1));
    byte ^= 0xFF;
    CHECK_EQ(std::fseek(f, long(at), SEEK_SET), 0);
    CHECK_EQ(std::fwrite(&byte, 1, 1, f), size_t(1));
    std::fclose(f);
    package_body_pack_id(id);
    package_body_blob_enabled(true);
    std::string err;
    auto p = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    CHECK(!p->has_body_blob());
    CHECK_EQ(p->exports().size(), size_t(3));
}

TEST(body_blob_release_serves_the_collision_build_from_the_file) {
    TempBlobPackage pkg("release", build_instance_fixture(1024), blob_pack_id());
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    std::string err;
    auto p = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    CHECK(p->has_body_blob());
    Reader first = p->export_reader(2);
    CHECK(first.ok());
    CHECK(first.loaded() > 0);
    // The blob's bytes live in the section the release frees, so keep a copy
    // before dropping it.
    std::vector<uint8_t> want(first.data(), first.data() + first.loaded());
    const uint64_t read_after_first = p->file_bytes_read();
    p->release_bodies();
    CHECK_EQ(p->body_bytes_loaded(2), size_t(0));
    // After the release the prefix is re-read from the package file, exactly as
    // it is for a package without a blob, and the repeat is not counted twice.
    Reader again = p->export_reader(2);
    CHECK(again.ok());
    CHECK_EQ(again.loaded(), want.size());
    CHECK(std::memcmp(again.data(), want.data(), want.size()) == 0);
    CHECK_EQ(p->file_bytes_read(), read_after_first);
}

TEST(body_blob_rejects_a_revision_or_version_mismatch) {
    TempBlobPackage pkg("rev", build_instance_fixture(64), blob_pack_id());
    CHECK(pkg.cooked());
    if (!pkg.cooked()) return;
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    std::string err;
    {
        // Cooked for another build: the header revision is the only difference
        // the reader can see, so this is the check that keeps a stale console
        // pack from serving the wrong bytes.
        BodyCookInfo info;
        const std::string other = pkg.amb() + ".rev";
        CHECK(body_cook_package(pkg.upk(), blob_pack_id(), std::string(64, 'c'), other, true, &info,
                                &err));
        std::error_code ec;
        std::filesystem::rename(other, pkg.amb(), ec);
    }
    const BodyBlobCounters before = body_blob_counters();
    auto p = Package::load_file(pkg.upk(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (p) CHECK(!p->has_body_blob());
    const BodyBlobCounters counters = body_blob_delta(before);
    CHECK(counters.misses.find("core revision") != std::string::npos);
}

TEST(body_blob_cook_rejects_a_bad_pack_id) {
    BodyCookInfo info;
    std::string err;
    const std::string amb = "/tmp/amr-bad-pack-" + std::to_string(::getpid()) + ".amb";
    CHECK(!body_cook_package("/nonexistent/Core.upk", "not-a-pack-id", "", amb, false,
                             &info, &err));
    CHECK(err.find("64 lowercase hex") != std::string::npos);
}

TEST(body_blob_crc32_matches_the_stage_tool) {
    // Python's zlib.crc32 is what tools/body_blob_format.py uses to check the
    // same identity and block bytes, so the two must agree exactly.
    CHECK_EQ(body_blob_crc32("123456789", 9), uint32_t(0xCBF43926u));
    CHECK_EQ(body_blob_crc32("", 0), uint32_t(0u));
    const char data[] = "The quick brown fox jumps over the lazy dog";
    // crc32 over a 43-byte string, computed with zlib.crc32 in Python.
    CHECK_EQ(body_blob_crc32(data, sizeof data - 1), uint32_t(0x414FA339u));
    // Chained calls (the cook hashes a file in 64 KiB pieces) equal one call.
    const uint32_t whole = body_blob_crc32(data, sizeof data - 1);
    const uint32_t part = body_blob_crc32(data + 10, sizeof data - 1 - 10, body_blob_crc32(data, 10));
    CHECK_EQ(part, whole);
}

namespace {
constexpr unsigned kStreamLimit = 24;
}

TEST(body_blob_stream_file_limit) {
    struct RestoreWindow {
        size_t bytes = package_read_window_bytes();
        ~RestoreWindow() { package_read_window(bytes); }
    } restore;
    package_read_window(16384);
    std::vector<std::unique_ptr<TempBlobPackage>> files;
    std::vector<std::unique_ptr<Package>> packages;
    std::vector<std::vector<uint8_t>> images;
    std::string err;
    for (int i = 0; i < 36; ++i) {
        images.push_back(build_instance_fixture(180000 + i, uint32_t(i + 1)));
        images.back().back() = uint8_t(i);
        files.push_back(std::make_unique<TempBlobPackage>(
            "fd" + std::to_string(i), images.back(), blob_pack_id()));
        CHECK(files.back()->cooked());
        if (!files.back()->cooked()) return;
    }
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    const auto before = body_blob_counters();
    for (auto& f : files) {
        auto p = Package::load_file(f->upk(), Package::Mode::kStream, &err);
        CHECK(p && p->has_body_blob());
        if (!p) return;
        packages.push_back(std::move(p));
        if (packages.size() == 1) CHECK_EQ(PackageFile::counts().live_open_files, 2u);
    }
    CHECK_EQ(body_blob_counters().used - before.used, 36u);
    std::printf("    PackageFile peak=%zu live=%zu\n", PackageFile::counts().peak_open_files,
                PackageFile::counts().live_open_files);
    CHECK(PackageFile::counts().peak_open_files <= kStreamLimit);
    const auto body_start = io_counters();
    uint64_t served = 0;
    for (size_t j = 0; j < packages.size(); ++j) {
        const size_t i = j * 17 % packages.size();
        auto& p = *packages[i];
        for (size_t e = 0; e < p.exports().size(); ++e) {
            Reader r = p.export_reader(e);
            served += r.loaded();
            CHECK(r.ok() && r.loaded() > 0);
            if (r.ok() && r.loaded())
                CHECK(std::memcmp(r.data(), images[i].data() + p.exports()[e].serial_offset,
                                  r.loaded()) == 0);
        }
        CHECK_EQ(p.file_bytes_read(), 4096u);
    }
    const auto blobs = body_blob_delta(before);
    CHECK(io_counters().reads - body_start.reads >= 36);
    CHECK_EQ(blobs.bodies, 108u);
    CHECK_EQ(blobs.body_bytes, served);
    // Force one raw stream back into the pool before body release.
    uint8_t tail = 0;
    CHECK(packages.back()->read_range(images.back().size() - 1, &tail, 1));
    CHECK_EQ(tail, images.back().back());
    for (auto& p : packages) p->release_bodies();
    // The last raw stream stays hot until eviction or rest. All AMBs closed.
    CHECK_EQ(PackageFile::counts().live_open_files, 1u);
    const auto io = io_counters();
    uint8_t bytes[79]{};
    for (size_t round = 0; round < 3; ++round) {
        for (size_t j = 0; j < packages.size(); ++j) {
            const size_t i = (17 * j + round) % packages.size();
            const auto offset = images[i].size() - sizeof bytes - round * 70001;
            CHECK(packages[i]->read_range(offset, bytes, sizeof bytes));
            CHECK(std::memcmp(bytes, images[i].data() + offset, sizeof bytes) == 0);
            CHECK_EQ(packages[i]->file_bytes_read(), 4096 + (i == 35) + (round + 1) * sizeof bytes);
        }
    }
    CHECK_EQ(io_counters().served_bytes - io.served_bytes, 108 * sizeof bytes);
    for (auto& p : packages) p->rest();
    CHECK_EQ(PackageFile::counts().live_open_files, 0u);
    for (size_t i = 0; i < packages.size(); ++i) {
        auto& p = *packages[i];
        CHECK(p.wake());
        CHECK(p.read_range(123, bytes, sizeof bytes));
        CHECK(std::memcmp(bytes, images[i].data() + 123, sizeof bytes) == 0);
        CHECK_EQ(p.file_bytes_read(), 4096 + (i == 35) + 3 * sizeof bytes);
    }
    packages.clear();
    CHECK_EQ(PackageFile::counts().live_open_files, 0u);
    CHECK(PackageFile::counts().peak_open_files <= kStreamLimit);
}

TEST(body_blob_missing_file_diagnostics) {
    TempBlobPackage f("missing_blob", build_instance_fixture(0), blob_pack_id(), false);
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    std::string err;
    auto p = Package::load_file(f.upk(), Package::Mode::kStream, &err);
    CHECK(p != nullptr);
    if (!p) return;
    CHECK(!PackageFile::open(f.amb(), &err));
    CHECK(err.find(f.amb()) != std::string::npos);
    CHECK(err.find(std::strerror(ENOENT)) != std::string::npos);
    CHECK(err.find("errno=" + std::to_string(ENOENT)) != std::string::npos);
    std::string why;
    CHECK(!BodyBlob::open(*p, f.amb(), &why, owner_package_context()));
    CHECK(why == err);
}

TEST(body_blob_reopen_rejects_changed_files) {
    const auto image = build_instance_fixture(300000);
    TempBlobPackage a("truncate", image, blob_pack_id(), false);
    TempBlobPackage b("replace", image, blob_pack_id(), false);
    TempBlobPackage c("other", image, blob_pack_id(), false);
    auto first = PackageFile::open(a.upk(), nullptr);
    auto second = PackageFile::open(b.upk(), nullptr);
    CHECK(first && second);
    if (!first || !second) return;
    uint8_t byte = 0;
    CHECK(first->read(10, &byte, 1));
    CHECK(second->read(11, &byte, 1));
    NameTable names(false);
    PackageLoadContext worker(names, false);
    std::vector<std::unique_ptr<PackageFile>> other;
    for (unsigned i = 0; i < kStreamLimit; ++i) {
        other.push_back(PackageFile::open(c.upk(), nullptr, worker));
        CHECK(other.back() != nullptr);
    }
    CHECK_EQ(PackageFile::counts().live_open_files, kStreamLimit);
    std::filesystem::resize_file(a.upk(), 12);
    const auto stamp = std::filesystem::last_write_time(b.upk());
    auto* out = std::fopen(b.upk().c_str(), "r+b");
    CHECK(out != nullptr);
    if (!out) return;
    CHECK_EQ(std::fseek(out, 290000, SEEK_SET), 0);
    CHECK(std::fputc(image[290000] ^ 1, out) != EOF);
    CHECK_EQ(std::fclose(out), 0);
    std::filesystem::last_write_time(b.upk(), stamp - std::chrono::seconds(10));
    CHECK(!first->read(290000, &byte, 1));
    CHECK(!second->read(290000, &byte, 1));
    CHECK_EQ(first->bytes_read(), 1u);
    CHECK_EQ(second->bytes_read(), 1u);
}

TEST(body_blob_wake_changed_version) {
    TempBlobPackage f("wake_version", build_instance_fixture(1024), blob_pack_id(), false);
    std::string err;
    auto p = Package::load_file(f.upk(), Package::Mode::kStream, &err);
    CHECK(p);
    if (!p) return;
    p->rest();
    const auto stamp = std::filesystem::last_write_time(f.upk());
    std::filesystem::last_write_time(f.upk(), stamp - std::chrono::seconds(10));
    CHECK(!p->wake());
    CHECK(errno == EIO);
    CHECK(p->io_error().find(f.upk()) != std::string::npos);
}

TEST(body_blob_retry_after_missing_stream) {
    const auto image = build_instance_fixture(180000, 42);
    TempBlobPackage f("retry", image, blob_pack_id());
    package_body_pack_id(blob_pack_id());
    package_body_blob_enabled(true);
    std::string err;
    auto p = Package::load_file(f.upk(), Package::Mode::kStream, &err);
    CHECK(p && p->has_body_blob());
    if (!p) return;
    NameTable names(false);
    PackageLoadContext ctx(names, false);
    ctx.geometry_fixed = ctx.blob_env_read = true;
    ctx.pack_id = blob_pack_id();
    ctx.window = 1024;
    auto blob = BodyBlob::open(*p, f.amb(), &err, ctx);
    CHECK(blob && blob->bind(p->exports(), &err));
    if (!blob) return;
    std::vector<std::unique_ptr<PackageFile>> other;
    for (unsigned i = 0; i < kStreamLimit; ++i) other.push_back(PackageFile::open(f.upk(), nullptr));
    other.clear();
    // Withhold the path without changing the original file's metadata.
    const auto dir = std::filesystem::path(f.amb()).parent_path();
    const auto moved = dir.string() + "_away";
    std::filesystem::rename(dir, moved);
    const uint8_t* data = nullptr;
    uint32_t length = 0;
    uint8_t byte = 0;
    const bool body = blob->body(0, &data, &length);
    const int reason = errno;
    const bool raw = p->read_range(image.size() - 1, &byte, 1);
    const int raw_reason = errno;
    std::filesystem::rename(moved, dir);
    CHECK(!body && reason == ENOENT);
    CHECK(!raw && raw_reason == ENOENT);
    CHECK(p->io_error().find(f.upk()) != std::string::npos);
    const auto first_error = p->io_error();
    CHECK(p->read_range(image.size() - 1, &byte, 1) && byte == image.back());
    CHECK(p->io_error() == first_error);
    p->rest();
    CHECK(p->read_range(image.size() - 1, &byte, 1) && byte == image.back());
    CHECK(p->io_error() == first_error);
    CHECK(blob->body(0, &data, &length));
    CHECK(data && length && !std::memcmp(data, image.data() + p->exports()[0].serial_offset, length));
}

#ifdef AMR_TEST_SWITCHES
namespace amr {
struct PackageFileTest {
    static void park(PackageFile& f) { f.park(); }
    static bool open(PackageFile& f) { return f.file_ != nullptr; }
    static void change_size(PackageFile& f) { ++f.size_; }
    static bool locked(PackageFile& f) {
        if (!f.file_lock_.try_lock()) return true;
        f.file_lock_.unlock();
        return false;
    }
};
}

namespace {
struct ResetHooks {
    ~ResetHooks() { PackageFile::hooks = {}; }
};
thread_local unsigned attempts;
}

TEST(body_blob_section_fault_short_read) {
    const auto image = build_instance_fixture(180000, 42);
    TempBlobPackage f("short", image, blob_pack_id());
    NameTable names(false);
    PackageLoadContext ctx(names, false);
    ctx.geometry_fixed = ctx.blob_env_read = true;
    ctx.pack_id = blob_pack_id();
    auto p = Package::load_stream(f.upk(), nullptr, ctx);
    CHECK(p && p->body_blob());
    if (!p || !p->body_blob()) return;
    ResetHooks reset;
    attempts = 0;
    PackageFile::hooks.read_file = [](void* dst, size_t n, std::FILE* file, const std::string& path) {
        if (path.compare(path.size() - 4, 4, ".amb") == 0) {
            ++attempts;
            --n;  // A real short transfer on the already open stream.
        }
        return std::fread(dst, 1, n, file);
    };
    for (size_t e : {0u, 1u}) {
        auto r = p->export_reader(e);
        const auto& ex = p->exports()[e];
        CHECK(r.ok() && r.loaded() == size_t(ex.serial_size));
        CHECK(r.data() && !std::memcmp(r.data(), image.data() + ex.serial_offset, r.loaded()));
    }
    for (int i = 0; i < 32; ++i) CHECK(!p->body_blob()->body(0, nullptr, nullptr));
    CHECK_EQ(attempts, 1u);
    CHECK_EQ(ctx.blobs.bodies, 0u);
    CHECK(p->io_error().empty());
}

TEST(body_blob_section_fault_reopen) {
    const auto image = build_instance_fixture(180000, 42);
    TempBlobPackage f("reopen", image, blob_pack_id());
    NameTable names(false);
    PackageLoadContext ctx(names, false);
    ctx.geometry_fixed = ctx.blob_env_read = true;
    ctx.pack_id = blob_pack_id();
    for (auto fault : {0, 1, 2}) {
        auto p = Package::load_stream(f.upk(), nullptr, ctx);
        CHECK(p && p->body_blob());
        if (!p || !p->body_blob()) return;
        std::vector<std::unique_ptr<PackageFile>> other;
        for (unsigned i = 0; i < kStreamLimit; ++i)
            other.push_back(PackageFile::open(f.upk(), nullptr));
        other.clear();
        ResetHooks reset;
        attempts = 0;
        if (fault == 0) {
            PackageFile::hooks.stat_file = [](const std::string&, FileVersion&) {
                ++attempts;
                errno = EIO;
                return false;
            };
        } else {
            PackageFile::hooks.open_file = [](const std::string&) -> std::FILE* {
                ++attempts;
                errno = EMFILE;
                return nullptr;
            };
        }
        auto& blob = *p->body_blob();
        CHECK(!blob.body(0, nullptr, nullptr));
        CHECK_EQ(attempts, 1u);
        if (fault == 2) {
            CHECK_EQ(errno, EMFILE);
            PackageFile::hooks = {};
            const uint8_t* data = nullptr;
            uint32_t length = 0;
            CHECK(blob.body(0, &data, &length));
            const auto& ex = p->exports()[0];
            CHECK_EQ(length, uint32_t(ex.serial_size));
            CHECK(data && !std::memcmp(data, image.data() + ex.serial_offset, length));
        } else {
            for (int i = 0; i < 32; ++i) CHECK(!blob.body(0, nullptr, nullptr));
            CHECK_EQ(attempts, 2u);
            PackageFile::hooks = {};
            CHECK(!blob.body(0, nullptr, nullptr));
            CHECK(blob.body(2, nullptr, nullptr));  // Only the field section failed.
        }
    }
}

TEST(body_blob_stat_without_errno) {
    TempBlobPackage f("stat", build_instance_fixture(0), blob_pack_id(), false);
    ResetHooks reset;
    PackageFile::hooks.stat_file = [](const std::string&, FileVersion&) {
        errno = 0;
        return false;
    };
    std::string error;
    CHECK(!PackageFile::open(f.upk(), &error));
    CHECK(error.find(f.upk()) != std::string::npos);
    CHECK(error.find("stat failed (errno=0)") != std::string::npos);
    CHECK_EQ(PackageFile::reserved_for_test(), 0u);
}

TEST(body_blob_failed_reservation) {
    TempBlobPackage f("emfile", build_instance_fixture(0), blob_pack_id(), false);
    ResetHooks reset;
    PackageFile::hooks.open_file = [](const std::string&) -> std::FILE* {
        errno = EMFILE;
        return nullptr;
    };
    std::string error;
    CHECK(!PackageFile::open(f.upk(), &error));
    CHECK(error.find(f.upk()) != std::string::npos);
    CHECK_EQ(PackageFile::reserved_for_test(), 0u);
}

TEST(body_blob_reservation_exception) {
    TempBlobPackage f("alloc", build_instance_fixture(0), blob_pack_id(), false);
    ResetHooks reset;
    PackageFile::hooks.open_file = [](const std::string&) -> std::FILE* { throw std::bad_alloc(); };
    bool caught = false;
    try {
        PackageFile::open(f.upk(), nullptr);
    } catch (const std::bad_alloc&) {
        caught = true;
    }
    CHECK(caught);
    CHECK_EQ(PackageFile::reserved_for_test(), 0u);
}

TEST(body_blob_reopen_size_and_lru) {
    TempBlobPackage f("lru", build_instance_fixture(300000), blob_pack_id(), false);
    std::vector<std::unique_ptr<PackageFile>> readers;
    uint8_t byte;
    for (unsigned i = 0; i < kStreamLimit; ++i) {
        readers.push_back(PackageFile::open(f.upk(), nullptr));
        CHECK(readers.back() && readers.back()->read(0, &byte, 1));
    }
    CHECK(!PackageFile::open(f.amb(), nullptr));
    CHECK(PackageFile::counts().live_open_files == kStreamLimit);
    CHECK(readers[0]->read(0, &byte, 1));  // a RAM hit must count as a use
    auto next = PackageFile::open(f.upk(), nullptr);
    CHECK(next && PackageFileTest::open(*readers[0]));
    CHECK(!PackageFileTest::open(*readers[1]));
    // Isolate the post-open length check from the preceding metadata check.
    PackageFileTest::change_size(*readers[1]);
    CHECK(!readers[1]->read(290000, &byte, 1));
    CHECK(errno == EIO && !readers[1]->io_error().empty());
}

namespace {
struct DiskGate {
    std::mutex mutex;
    std::condition_variable changed;
    unsigned arrived = 0;
    bool released = false;
    static thread_local DiskGate* current;
    static void block() {
        auto& gate = *current;
        std::unique_lock<std::mutex> guard(gate.mutex);
        ++gate.arrived;
        gate.changed.notify_all();
        gate.changed.wait(guard, [&] { return gate.released; });
    }
    bool wait(unsigned count) {
        std::unique_lock<std::mutex> guard(mutex);
        return changed.wait_for(guard, std::chrono::seconds(5), [&] { return arrived == count; });
    }
    void release() {
        std::lock_guard<std::mutex> guard(mutex);
        released = true;
        changed.notify_all();
    }
    std::future<bool> read(PackageFile& file, uint8_t expected) {
        return std::async(std::launch::async, [this, &file, expected] {
            current = this;
            PackageFile::before_disk_read = block;
            uint8_t byte;
            return file.read(0, &byte, 1) && byte == expected;
        });
    }
};
thread_local DiskGate* DiskGate::current = nullptr;
}

TEST(body_blob_independent_readers) {
    using namespace std::chrono_literals;
    const auto image = build_instance_fixture(300000);
    TempBlobPackage f("concurrent", image, blob_pack_id(), false);
    NameTable names(false);
    PackageLoadContext ctx(names, false);
    auto a = PackageFile::open(f.upk(), nullptr, ctx);
    auto b = PackageFile::open(f.upk(), nullptr);
    auto c = PackageFile::open(f.upk(), nullptr);
    CHECK(a && b && c);
    if (!a || !b || !c) return;
    PackageFileTest::park(*c);
    uint8_t byte;
    CHECK(b->read(0, &byte, 1));
    DiskGate gate;
    auto slow = gate.read(*a, image.front());
    CHECK(gate.wait(1));
    CHECK(PackageFileTest::locked(*a));
    auto fast = std::async(std::launch::async, [&] {
        c.reset();
        uint8_t x;
        return b->read(0, &x, 1) && x == image.front() &&
               b->read(image.size() - 1, &x, 1) && x == image.back();
    });
    CHECK(fast.wait_for(3s) == std::future_status::ready);
    gate.release();
    CHECK(slow.get());
    CHECK(fast.get());

    // Hold the pool itself. A hit and a parked destructor must still finish.
    PackageFileTest::park(*a);
    std::unique_lock<std::mutex> lock(PackageFile::pool_lock_for_test());
    auto hit = std::async(std::launch::async, [&] {
        a.reset();
        return b->read(image.size() - 1, &byte, 1);
    });
    CHECK(hit.wait_for(3s) == std::future_status::ready);
    lock.unlock();
    CHECK(hit.get());
    // Check the detach itself, before the second lock that returns capacity.
    std::promise<void> parking;
    lock.lock();
    auto parked = std::async(std::launch::async, [&] {
        parking.set_value();
        PackageFileTest::park(*b);
    });
    parking.get_future().wait();
    CHECK(parked.wait_for(100ms) == std::future_status::timeout);
    CHECK(PackageFileTest::open(*b));
    lock.unlock();
    parked.get();
    CHECK(b->read(0, &byte, 1));
    // An open destructor must also wait for the pool.
    std::promise<void> started;
    lock.lock();
    auto close = std::async(std::launch::async, [&] { started.set_value(); b.reset(); });
    started.get_future().wait();
    CHECK(close.wait_for(100ms) == std::future_status::timeout);
    lock.unlock();
    close.get();
    CHECK(PackageFile::counts().live_open_files == 0);
}

TEST(body_blob_all_slots_pinned) {
    using namespace std::chrono_literals;
    const auto image = build_instance_fixture(1024);
    TempBlobPackage f("pins", image, blob_pack_id(), false);
    NameTable names(false);
    std::vector<std::unique_ptr<PackageLoadContext>> contexts;
    std::vector<std::unique_ptr<PackageFile>> files;
    DiskGate gate;
    std::vector<std::future<bool>> reads;
    for (unsigned i = 0; i < kStreamLimit; ++i) {
        contexts.push_back(std::make_unique<PackageLoadContext>(names, false));
        files.push_back(PackageFile::open(f.upk(), nullptr, *contexts.back()));
        CHECK(files.back());
        if (!files.back()) { gate.release(); return; }
        reads.push_back(gate.read(*files.back(), image.front()));
    }
    CHECK(gate.wait(kStreamLimit));
    std::promise<void> started;
    auto next = std::async(std::launch::async, [&] {
        started.set_value();
        return PackageFile::open(f.upk(), nullptr);
    });
    started.get_future().wait();
    CHECK(next.wait_for(100ms) == std::future_status::timeout);
    gate.release();
    for (auto& read : reads) CHECK(read.get());
    const auto status = next.wait_for(5s);
    CHECK(status == std::future_status::ready);
    if (status != std::future_status::ready) files.clear();  // rescue missing pin notification
    CHECK(next.get());
    CHECK(PackageFile::counts().peak_open_files <= kStreamLimit);
}

TEST(body_blob_closing_slot_wakes_waiter) {
    using namespace std::chrono_literals;
    TempBlobPackage f("closing", build_instance_fixture(1024), blob_pack_id(), false);
    // Keep every other slot reserved in open_stdio. No victim or pin release
    // can wake the waiter until the closing stream returns its own slot.
    DiskGate opening, closing;
    std::vector<std::future<bool>> pending;
    for (unsigned i = 1; i < kStreamLimit; ++i) {
        pending.push_back(std::async(std::launch::async, [&] {
            NameTable names(false);
            PackageLoadContext ctx(names, false);
            DiskGate::current = &opening;
            PackageFile::hooks.open_file = [](const std::string&) -> std::FILE* {
                DiskGate::block();
                errno = EMFILE;
                return nullptr;
            };
            return !PackageFile::open(f.upk(), nullptr, ctx);
        }));
    }
    CHECK(opening.wait(kStreamLimit - 1));
    auto file = PackageFile::open(f.upk(), nullptr);
    CHECK(file);
    if (!file) { opening.release(); return; }
    std::atomic<bool> closed{false};
    static thread_local std::atomic<bool>* done;
    auto close = std::async(std::launch::async, [&] {
        DiskGate::current = &closing;
        done = &closed;
        PackageFile::hooks.close_file = [](std::FILE* stream) {
            DiskGate::block();
            *done = std::fclose(stream) == 0;
        };
        file.reset();
    });
    CHECK(closing.wait(1));
    CHECK_EQ(PackageFile::reserved_for_test(), kStreamLimit);
    std::promise<bool> decision;
    auto result = decision.get_future();
    static thread_local std::promise<bool>* waiting;
    auto next = std::async(std::launch::async, [&] {
        waiting = &decision;
        PackageFile::hooks.before_wait = [] {
            if (waiting) waiting->set_value(true);
            waiting = nullptr;
        };
        auto reader = PackageFile::open(f.upk(), nullptr);
        if (waiting) waiting->set_value(false);
        return reader && closed.load();
    });
    CHECK(result.wait_for(5s) == std::future_status::ready && result.get());
    closing.release();
    close.get();
    const auto status = next.wait_for(2s);
    CHECK(status == std::future_status::ready);
    if (status != std::future_status::ready) PackageFile::wake_waiters_for_test();
    opening.release();
    for (auto& request : pending) CHECK(request.get());
    CHECK(next.get());
    CHECK_EQ(PackageFile::reserved_for_test(), 0u);
}
#endif
