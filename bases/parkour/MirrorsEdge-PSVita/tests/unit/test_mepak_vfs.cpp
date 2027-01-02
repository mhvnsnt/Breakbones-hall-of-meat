#include "test.h"
#include "temp_dir.h"
#include "core/package.h"
#include "core/activation_timing.h"
#include "core/animtree.h"
#include "core/linker.h"
#include "core/anim.h"
#include <cstring>
#include "core/lz_block.h"
#include "core/vfs.h"
#include "vita/me_chapter_build.h"
#include "vita/me_chapter_mount.h"
#include "vita/mirror_file.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using namespace amr::vfs;

void build_archive(const fs::path& src, const fs::path& pack) {
    const std::string cmd = std::string("\"")+ME_PACK_TOOL+"\" --root \""+src.string()+
                                "\" --out \""+pack.string()+"\" --verify";
    CHECK_EQ(std::system(cmd.c_str()),0);
}

struct Fixture {
    fs::path dir = fs::temp_directory_path()/("test-mpk-"+std::to_string(getpid()));
    fs::path pack = dir/"test.mepak", root = dir/"view";
    std::string source;
    Fixture() {
        fs::create_directories(dir/"src/sub");
        fs::create_directories(root/"sub");
        std::mt19937 rng(881);
        source.resize(3*block_size+111);
        for (size_t i = 0; i < source.size(); ++i)
            source[i] = char(i < block_size ? rng() : i%37);
        for (auto name : {"sub/One.upk","other.upk"}) std::ofstream(dir/"src"/name,std::ios::binary) << source;
        std::ofstream(dir/"src/audio.vap",std::ios::binary) << "bank" << source;
        std::ofstream(dir/"src/film.mp4") << "loose";
        build_archive(dir/"src",pack);
        CHECK(mount_pack(pack,root));
    }
    ~Fixture() { unmount_pack(pack); fs::remove_all(dir); }
};
void check_retail_chapter(const char* path);

TEST(mepak_vfs_boot_flags_only_scan_the_root) {
    Fixture t;
    BootFlags flags;
    std::ofstream(t.root/"no_city.flag") << "1";
    std::ofstream(t.root/"sub/test.flag");
    std::ofstream(t.root/"gpu_measure.flag") << "payload";
    std::ofstream(t.root/"log.flag.old");
    flags.scan(t.root);
    CHECK(flags.has("no_city.flag") && flags.has("gpu_measure.flag"));
    CHECK(!flags.has("test.flag") && !flags.has("log.flag"));
    fs::remove(t.root/"no_city.flag");
    CHECK(flags.has("no_city.flag"));
    flags.scan(t.root);
    CHECK(!flags.has("no_city.flag"));
    flags.scan(t.root/"missing");
    fs::create_directory(t.root/"missing");
    std::ofstream(t.root/"missing/late.flag");
    CHECK(flags.has("late.flag"));
}

#ifdef AMR_TEST_SWITCHES
TEST(mepak_vfs_stdio_single_probe_and_negative_directory) {
    Fixture t;
    const auto folder = t.root/"game/Engine/Config";
    fs::create_directories(t.dir/"src/game/Engine/Config");
    std::ofstream(t.dir/"src/game/Engine/Config/Base.ini") << "packed";
    const auto added = t.dir/"settings.mepak";
    build_archive(t.dir/"src",added);
    const auto generation = config_generation();
    CHECK(mount_pack(added,t.root));
    CHECK(config_generation() != generation);
    auto first = [](const fs::path& path) {
        auto* f = open_stdio(path);
        if (!f) return -1;
        const int c = std::fgetc(f);
        std::fclose(f);
        return c;
    };
    auto before = loose_probes();
    CHECK(first(t.root/"sub/One.upk") == int(uint8_t(t.source.front())));
    CHECK_EQ(loose_probes() - before, 1u);
    CHECK(first(folder/"Base.ini") == 'p');
    before = loose_probes();
    CHECK(first(folder/"Base.ini") == 'p');
    CHECK(amr::vfs::exists((folder/"Base.ini").string()));
    CHECK_EQ(loose_probes(), before);
    CHECK(!amr::vfs::exists((t.root/"save/test").string()));
    fs::create_directory(t.root/"save");
    std::ofstream(t.root/"save/test") << "save";
    CHECK(amr::vfs::exists((t.root/"save/test").string()));
    fs::create_directories(folder);
    std::ofstream(folder/"Base.ini") << "loose";
    CHECK(mount_pack(added,t.root));
    CHECK(first(folder/"Base.ini") == 'l');
    fs::remove_all(t.root/"game");
    CHECK(mount_pack(added,t.root));
    CHECK(first(folder/"Base.ini") == 'p');
    const auto remounted = config_generation();
    unmount_pack(added);
    CHECK(config_generation() != remounted);
    fs::create_directories(folder);
    std::ofstream(folder/"Base.ini") << "loose";
    CHECK(amr::vfs::exists((folder/"Base.ini").string()));
}
#endif

// A v536 package with one AnimSequence, one tagged value and a native tail.
void animation_package(const fs::path& path, const std::vector<uint8_t>& tail) {
    std::vector<uint8_t> b(92);
    auto word = [&](size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); };
    word(0, 0x9E2A83C1);
    word(4, 536 | (43 << 16));
    word(20, 3);
    word(24, b.size());
    for (const std::string name : {"None", "AnimSequence", "IntProperty"}) {
        const auto at = b.size();
        b.resize(at + 4 + name.size() + 9);
        word(at, name.size() + 1);
        std::memcpy(b.data() + at + 4, name.data(), name.size());
    }
    word(36, 1);
    word(40, b.size());
    b.resize(b.size() + 28);
    word(b.size() - 8, 1);
    word(28, 1);
    word(32, b.size());
    const auto at = b.size(), body = at + 76;
    word(44, at + 72);
    word(8, body);
    b.resize(body + 40);
    word(at, 0xffffffff);
    word(at + 12, 1);
    word(at + 32, 40 + tail.size());
    word(at + 36, body);
    word(body + 4, 1);
    word(body + 12, 2);
    word(body + 20, 4);
    b.insert(b.end(), tail.begin(), tail.end());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), b.size());
}

TEST(mepak_animation_payload_never_uses_a_second_codec) {
    amrtest::TempDir tmp("anp-raw-XXXXXX");
    const fs::path root(tmp.path), src = root/"input", archive = root/"test.mepak";
    fs::create_directories(src);
    std::ofstream(src/"animations.anp", std::ios::binary) << std::string(3 * block_size, 'a');
    build_archive(src, archive);
    MpkHeader h{};
    std::ifstream(archive, std::ios::binary).read(reinterpret_cast<char*>(&h), sizeof h);
    CHECK_EQ(h.entries, 1u);
    CHECK_EQ(h.blocks, 0u);
}

TEST(mepak_edge_boot_skips_sequence_compression) {
    amrtest::TempDir tmp("edge-anp-XXXXXX");
    const fs::path root(tmp.path), base = root/"plain", zone = root/"sp01_z0/plain";
    fs::create_directories(base);
    fs::create_directories(zone);
    std::ofstream(base/"me-boot.id") << std::string(64, 'a') << '\n';
    std::ofstream(zone/"me-boot.id") << std::string(64, 'b') << '\n';
    animation_package(base/"TdGame.upk", std::vector<uint8_t>(4096, 12));
    fs::copy_file(base/"TdGame.upk", zone/"TdGame.upk");
    animation_package(zone/"Local.upk", std::vector<uint8_t>(4096, 34));
    const auto cook = [&](std::string mode) {
        const auto cmd = std::string("\"") + ME_PACK_TOOL + "\" --animations " + mode + " \"" + tmp.path + "\"";
        CHECK_EQ(std::system(cmd.c_str()), 0);
    };
    const auto retain = [&](bool packed) {
        amr::AnimationPack chapter, shared;
        amr::NativeExportEncoder encoder;
        if (chapter.open(zone, false)) {
            CHECK(shared.open(base, true));
            encoder.chapter = &chapter;
            encoder.shared = &shared;
        }
        amr::Linker linker;
        amr::AnimationRetentionTiming timing;
        amr::AnimationRetentionScope scope(timing);
        for (const char* name : {"TdGame.upk", "Local.upk"}) {
            std::string error;
            auto p = amr::Package::load_file(zone/name, amr::Package::Mode::kStream, &error);
            if (!p) throw std::runtime_error(error);
            amr::Object clip;
            clip.package = p.get();
            clip.export_index = 0;
            amr::animtree_retain_native_asset(linker, &clip, "", encoder);
            p->release_bytes();
            amr::CookedBody b;
            CHECK(amr::read_cooked_body(*p, 0, &b));
            CHECK(b.owned == std::vector<uint8_t>(4096, name[0] == 'T' ? 12 : 34));
        }
        CHECK_EQ(shared.hits, unsigned(packed));
        CHECK_EQ(chapter.hits, unsigned(packed));
        CHECK_EQ(timing.compressions, packed ? 0u : 2u);
        CHECK_EQ(timing.reads, timing.compressions);
    };
    cook("shared");
    retain(false);
    const auto delta = [&] {
        cook("edge");
        std::ifstream in(zone/"animations.anp", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto first = delta();
    CHECK(!first.empty() && first == delta());
    CHECK(!fs::exists(root/"E0"));
    retain(true);
}

TEST(mepak_animation_shared_delta_stream_and_fallback) {
    using Pack = amr::AnimationPack;
    amrtest::TempDir tmp("anp-XXXXXX");
    const fs::path root(tmp.path), base = root/"plain", zone = root/"E0/plain";
    fs::create_directories(base);
    fs::create_directories(zone);
    std::ofstream(base/"me-boot.id") << std::string(64, 'a') << '\n';
    std::ofstream(zone/"me-boot.id") << std::string(64, 'b') << '\n';
    std::vector<uint8_t> common(3 * Pack::window_bytes + 99), local(4096, 42);
    std::mt19937 rng(31);
    for (auto& b : common) b = uint8_t(rng());
    animation_package(base/"TdGame.upk", common);
    animation_package(zone/"TdGame.upk", common);
    animation_package(zone/"Local.upk", local);
    auto cook = [&](std::string mode) {
        const auto cmd = std::string("\"") + ME_PACK_TOOL + "\" --animations " + mode + " \"" + tmp.path + "\"";
        CHECK_EQ(std::system(cmd.c_str()), 0);
    };
    cook("shared");
    cook("chapter");
    Pack shared, chapter;
    CHECK(shared.open(base, true));
    CHECK(chapter.open(zone, false));
    CHECK(fs::file_size(zone/"animations.anp") < local.size());
    auto load = [&](std::string name) {
        std::string error;
        auto p = amr::Package::load_file(zone/(name + ".upk"), amr::Package::Mode::kStream, &error);
        if (!p) throw std::runtime_error(error);
        return p;
    };
    for (bool global : {true, false}) {
        auto p = load(global ? "TdGame" : "Local");
        auto& pack = global ? shared : chapter;
        CHECK(!(global ? chapter : shared).retain(*p, 0, true, chapter));
        CHECK(pack.retain(*p, 0, true, chapter));
        CHECK(pack.buffer_bytes() <= Pack::window_bytes + sizeof(Pack::Row));
        CHECK_EQ(pack.seeks, 1u);
        CHECK_EQ(pack.reads, global ? 4u : 1u);
        p->release_bytes();
        amr::CookedBody b;
        CHECK(amr::read_cooked_body(*p, 0, &b));
        CHECK(b.owned == (global ? common : local));
    }
    std::ofstream(zone/"me-boot.id") << std::string(64, 'c') << '\n';
    CHECK(!chapter.open(zone, false));
    std::ofstream(zone/"me-boot.id") << std::string(64, 'b') << '\n';
    common.back() ^= 1;
    animation_package(zone/"TdGame.upk", common);
    cook("chapter");
    CHECK(chapter.open(zone, false));
    CHECK(!shared.retain(*load("TdGame"), 0, true, chapter));
    auto flip = [&](size_t offset) {
        std::fstream f(zone/"animations.anp", std::ios::binary | std::ios::in | std::ios::out);
        f.seekg(offset);
        const auto b = f.get();
        f.seekp(offset);
        f.put(char(b ^ 1));
    };
    flip(fs::file_size(zone/"animations.anp") - 1);
    auto p = load("Local");
    CHECK(!chapter.retain(*p, 0, true, chapter));
    CHECK_EQ(p->retained_native_export_bytes(0), 0u);
    amr::CookedBody original;
    CHECK(amr::read_cooked_body(*p, 0, &original));
    CHECK_EQ(original.tail, 40u);
    flip(sizeof(Pack::Header));
    CHECK(!chapter.open(zone, false));
}

// MPK1 uses raw LZ4 blocks. Check every short run, including matches
// that repeat their own output and matches ending at the last output byte.
TEST(mepak_vfs_short_runs_and_truncation) {
    for (unsigned literals = 1; literals <= 20; ++literals) {
        for (unsigned length = 4; length <= 21; ++length) {
            for (unsigned offset = 1; offset <= literals; ++offset) {
                std::vector<uint8_t> block, expected;
                const unsigned lit = literals < 15 ? literals : 15;
                const unsigned code = length < 19 ? length - 4 : 15;
                block.push_back(uint8_t((lit << 4) | code));
                if (lit == 15) block.push_back(uint8_t(literals - 15));
                for (unsigned i = 0; i < literals; ++i) {
                    block.push_back(uint8_t(31 + i));
                    expected.push_back(block.back());
                }
                block.push_back(uint8_t(offset));
                block.push_back(0);
                if (code == 15) block.push_back(uint8_t(length - 19));
                for (unsigned i = 0; i < length; ++i)
                    expected.push_back(uint8_t(31 + literals - offset + i % offset));
                std::vector<uint8_t> out(expected.size() + 2, 0xcd);
                CHECK(!amr::lz4_block_decode(block.data(), block.size() - 1, out.data() + 1, expected.size()));
                CHECK(!amr::lz4_block_decode(block.data(), block.size(), out.data() + 1, expected.size() - 1));
                CHECK_EQ(out[expected.size()], 0xcd);
                CHECK(amr::lz4_block_decode(block.data(), block.size(), out.data() + 1, expected.size()));
                CHECK(std::equal(expected.begin(), expected.end(), out.begin() + 1));
                CHECK_EQ(out.front(), 0xcd);
                CHECK_EQ(out.back(), 0xcd);
            }
        }
    }
}

TEST(mepak_vfs_lookup_boundaries_and_remount) {
    Fixture t;
    amr::FileVersion version{};
    const auto root = t.root.generic_string();
    const auto path = root + "/sUB\\oNe.UPK///";
    CHECK(packed_version(path, version) && version[0] == t.source.size());
    CHECK(!packed_version(root + "x/sub/One.upk", version));
    CHECK(!packed_version(root + "/../sub/One.upk", version));
    CHECK(!packed_version(root + "//sub/One.upk", version));
    CHECK(!packed_version(path + std::string("\0x", 2), version));
    CHECK(!packed_version(root, version));
    for (size_t n : {255u, 256u, 257u, 1100u}) {
        const std::string prefix(n - 12, 'a');
        CHECK(mount_pack(t.pack.string(), prefix));
        CHECK(packed_version(prefix + "/Sub/ONE.upk", version));
    }
    CHECK(mount_pack(t.pack.string(), "/"));
    CHECK(packed_version("/SUB/One.upk", version));
    CHECK(!packed_version("SUB/One.upk", version));
    CHECK(mount_pack(t.pack.string(), root));
    auto reader = File::open(root + "/sub/one.upk");
    CHECK(reader);
    if (!reader) return;
    std::atomic<bool> valid{true};
    std::thread worker([&] {
        amr::FileVersion v{};
        char data[17];
        for (unsigned i = 0; i < 2048; ++i) {
            if (packed_version(path, v) && v[0] != t.source.size()) valid = false;
            if (!reader->read_at(i, data, sizeof data) ||
                std::memcmp(data, t.source.data() + i, sizeof data)) valid = false;
        }
    });
    for (unsigned i = 0; i < 32; ++i) {
        unmount_pack(t.pack.string());
        CHECK(mount_pack(t.pack.string(), root));
    }
    worker.join();
    CHECK(valid.load());
}

TEST(mepak_vfs_random_sequential_and_concurrent) {
    Fixture t;
    std::ifstream disk(t.pack,std::ios::binary);
    MpkHeader h;
    disk.read(reinterpret_cast<char*>(&h),sizeof h);
    CHECK_EQ(h.entries,3u);
    CHECK_EQ(h.payloads,2u);
    CHECK_EQ(h.blocks,4u);
    std::vector<std::string> names;
    CHECK(!list_dir(t.root,nullptr));
    CHECK(list_dir(t.root,&names) && names.size()==3);
    CHECK(list_dir(t.root/"sub",&names) && names == std::vector<std::string>{"One.upk"});
    std::ofstream(t.root/"sub/ONE.upk") << "loose";
    CHECK(list_dir(t.root/"sub",&names) && names == std::vector<std::string>{"ONE.upk"});
    fs::remove(t.root/"sub/ONE.upk");
    CHECK(!exists((t.root/"film.mp4").string()));
    auto f = File::open(t.root/"SUB/one.upk");
    auto raw = File::open(t.root/"audio.vap");
    CHECK(f && raw);
    if (!f || !raw) return;
    uint64_t base = 0;
    std::string physical;
    CHECK(!f->backing_slice(&physical,&base));
    CHECK(raw->backing_slice(&physical,&base) && physical == t.pack && base%4096 == 0);
    std::string text(t.source.size()+4,' ');
    CHECK_EQ(raw->read(text.data(),text.size()),text.size());
    CHECK(text == "bank"+t.source);
    CHECK_EQ(f->read(text.data(),text.size()),t.source.size());
    CHECK(text.substr(0,t.source.size()) == t.source);
    CHECK(!f->read(text.data(),1) && !f->seek(f->size()+1));
    CHECK(f->seek(block_size-1) && f->read(text.data(),3)==3 && text.substr(0,3)==t.source.substr(block_size-1,3));
    CHECK(!f->read_at(UINT64_MAX,text.data(),1) && !f->read_at(f->size(),text.data(),1));
    std::atomic<bool> valid{true};
    std::thread workers[4];
    unsigned seed = 0;
    for (auto& worker : workers) worker = std::thread([&,seed=++seed] {
        std::mt19937 rng(seed);
        std::string bytes(block_size+17,' ');
        for (int i = 0; i < 80; ++i) {
            const size_t start = rng()%t.source.size();
            const auto count = std::min(bytes.size(),t.source.size()-start);
            if (!f->read_at(start,bytes.data(),count) || t.source.compare(start,count,bytes,0,count)) valid = false;
        }
    });
    for (auto& worker : workers) worker.join();
    CHECK(valid.load());
    std::ofstream(t.root/"other.upk") << "override";
    CHECK(input(t.root/"other.upk").str()=="override");
    std::ofstream(t.root/"loose_files.flag");
    CHECK(mount_pack(t.pack,t.root));
    CHECK(!exists((t.root/"sub/One.upk").string()));
    CHECK(f->read_at(0,text.data(),1)); // open readers survive unmount
    if (auto* path = std::getenv("ME_MEPAK_FLIGHT")) check_retail_chapter(path);
}
TEST(mepak_vfs_mirror_pictures_and_streamed_frames) {
    using namespace amr::vita;
    const auto root = fs::temp_directory_path()/("mpk-mirror-"+std::to_string(getpid()));
    const auto src = root/"input", archive = root/"test.mepak", view = root/"view";
    fs::create_directories(src);
    fs::create_directories(view);
    MirrorFile writer;
    writer.sources.resize(2);
    writer.skies = {{8,2,0,40}};
    writer.sky_bytes = 40;
    writer.looks.resize(1);
    auto& level = writer.levels["Town"];
    level.materials = 3;
    level.rows = {{1,0}};
    level.vertices = 20000; // Read frames across a block boundary after loading the sky.
    level.frames.resize(level.vertices);
    level.frames.back().turn[3] = 127;
    const std::vector<uint8_t> sky(40,7);
    CHECK(writer.write(src/"levels.mirror",sky));
    build_archive(src,archive);
    CHECK(mount_pack(archive,view));
    const auto path = view/"levels.mirror";
    const auto check = [&](int expected) {
        MirrorFile reader;
        std::vector<uint8_t> pictures(sky.size());
        std::vector<MirrorFrame> frames(level.vertices);
        CHECK(reader.open(path));
        CHECK(reader.load(pictures.data()) && pictures == sky);
        CHECK(reader.read_frames("Town",frames.data(),frames.size()));
        CHECK_EQ(int(frames.back().turn[3]),expected);
    };
    MirrorFile pinned;
    std::vector<uint8_t> pictures(sky.size());
    CHECK(pinned.open(path));
    CHECK(pinned.load(pictures.data()) && pictures == sky);
    check(127);
    level.frames.back().turn[3] = 91;
    CHECK(writer.write(path,sky));
    check(91);
    unmount_pack(archive);
    std::vector<MirrorFrame> frames(level.vertices);
    CHECK(pinned.read_frames("Town", frames.data(), frames.size()));
    CHECK_EQ(int(frames.back().turn[3]),127);
    fs::remove_all(root);
}

TEST(mepak_vfs_rejects_bad_crc) {
    Fixture t;
    unmount_pack(t.pack);
    std::fstream disk(t.pack,std::ios::binary|std::ios::in|std::ios::out);
    MpkHeader h;
    disk.read(reinterpret_cast<char*>(&h),sizeof h);
    disk.seekg(sizeof h+h.entries*sizeof(MpkEntry));
    MpkPayload p{};
    for (unsigned i = 0; i < h.payloads && !p.codec; ++i)
        disk.read(reinterpret_cast<char*>(&p),sizeof p);
    CHECK(p.codec == 1);
    auto corrupt = [&](size_t at) {
        disk.seekg(at);
        auto ch = disk.get();
        disk.seekp(at);
        disk.put(char(ch^1));
        disk.flush();
    };
    corrupt(p.offset+block_size+5);
    CHECK(mount_pack(t.pack,t.root));
    auto f = File::open(t.root/"other.upk");
    char c;
    CHECK(f && !f->read_at(block_size,&c,1));
    unmount_pack(t.pack);
    corrupt(sizeof h+2);
    CHECK(!mount_pack(t.pack,t.root));
}

void check_retail_chapter(const char* path) {
    const auto* chapter = amr::campaign::chapter_for_id("SP01b");
    CHECK(chapter);
    if (!chapter) return;
    const auto folder = fs::path(path).replace_extension().string();
    CHECK(!fs::exists(folder));
    CHECK(mount_pack(path,folder));
    // Exercise the same install, ALC revision and VLP3 sidecar checks as
    // the Vita chapter menu, then hash every VSC through the archive.
    CHECK(amr::chapter_build_problem(*chapter,folder).empty());
    amr::vita::levels::Directory levels;
    std::string why;
    CHECK(levels.open(folder+"/levels.vlp",why) &&
          levels.matches(folder,chapter->persistent,chapter->zones.size(),why,true));
    unmount_pack(path);
}
} // namespace

TEST(mepak_vfs_prologue_mount_and_scratch_lifetime) {
    using namespace amr;
    using namespace amr::vfs;
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path()/("mpk-prologue-"+std::to_string(getpid()));
    const auto src = root/"input", archive = root/"sp01a.mepak";
    fs::create_directories(src/"sp01_z0/scene");
    fs::create_directories(src/"sp01_z2/scene");
    std::ofstream(src/"sp01_z0/scene/Edge_p.vsc") << std::string(8192,'x');
    std::ofstream(src/"sp01_z2/scene/Edge_Pt2.vsc") << "second";
    build_archive(src,archive);
#ifdef AMR_TEST_SWITCHES
    CHECK(!has_decode_pool());
#endif
    std::unique_ptr<File> reader;
    {
        vita::ChapterMount mount(root,MeChapter::SP01);
        reader = File::open(root/"sp01_z0/scene/Edge_p.vsc");
        CHECK(reader);
        CHECK(input(root/"sp01_z2/scene/Edge_Pt2.vsc").str() == "second");
        std::vector<std::string> folders;
        CHECK(list_dir(root/"SP01_Z0",&folders) && folders == std::vector<std::string>{"scene"});
        CHECK(!exists((root/"sp01a/sp01_z0/scene/Edge_p.vsc").string()));
    }
    CHECK(!exists((root/"sp01_z0/scene/Edge_p.vsc").string()));
    char byte;
    CHECK(reader && reader->read_at(500,&byte,1) && byte=='x');
#ifdef AMR_TEST_SWITCHES
    CHECK(has_decode_pool());
#endif
    reader.reset();
    fs::remove(archive);
    fs::remove(src/"sp01_z0/scene/Edge_p.vsc");
    fs::rename(src/"sp01_z2/scene/Edge_Pt2.vsc",src/"raw.vap");
    build_archive(src,archive);
    {
        vita::ChapterMount raw(root,MeChapter::SP01);
        CHECK(input(root/"raw.vap").str()=="second");
#ifdef AMR_TEST_SWITCHES
        CHECK(!has_decode_pool());
#endif
    }
    std::ofstream(archive) << "cut";
    bool refused = false;
    try { vita::ChapterMount bad(root,MeChapter::SP01); }
    catch (const std::runtime_error&) { refused = true; }
    CHECK(refused);
    std::ofstream(root/"loose_files.flag");
    { vita::ChapterMount bypass(root,MeChapter::SP01); }
    fs::remove_all(root);
}
