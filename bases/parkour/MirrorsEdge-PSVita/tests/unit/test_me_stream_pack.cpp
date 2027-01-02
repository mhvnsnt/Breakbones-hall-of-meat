#include <new>

#include "test.h"
#include "temp_dir.h"
#include "../../tools/me_scene_writer.h"
#define main inline me_stream_pack_cli_for_test
#include "../../tools/me_stream_pack.cpp"
#undef main

TEST(me_stream_pack_level_bytes_do_not_depend_on_previous_storage) {
    Directory a, b;
    auto prepare = [](Directory& dir, unsigned char fill) {
        dir.header.levels = 1;
        auto& level = dir.levels.emplace_back();
        std::memset(static_cast<void*>(&level), fill, sizeof level);
        new (&level) Level{};
        level.name[0] = 'A';
        level.checksum = 42;
    };
    prepare(a, 0x11);
    prepare(b, 0x22);
    CHECK_EQ(std::memcmp(a.levels.data(), b.levels.data(), sizeof(Level)), 0);
    CHECK_EQ(a.checksum(), b.checksum());
    const auto* bytes = reinterpret_cast<const unsigned char*>(a.levels.data());
    for (size_t i = offsetof(Level, count) + sizeof(Level::count); i < offsetof(Level, checksum); ++i)
        CHECK_EQ(bytes[i], 0);
}

TEST(me_stream_pack_diffuse_reserve_after_bloom_and_fog) {
    amrtest::TempDir tmp{"me-diffuse-XXXXXX"};
    const auto layout = tmp.path + "/spans.tsv", scores = tmp.path + "/scores.tsv";
    std::ofstream{scores};  // test the baseline without promotions
    auto fits = [&](unsigned video, bool fog) {
        std::ofstream spans(layout);
        for (unsigned i = 0; i < PoolCount; ++i) spans << "P 0\n";
        spans << "B 0 " << video << "\nB 1 0\nB 2 1048576\nI tile 1 64 0\n";
        spans.close();
        try { diffuse_plan(layout.c_str(), scores.c_str(), fog); }
        catch (const std::runtime_error& e) {
            CHECK(std::string(e.what()) == "128 baseline fails diffuse reserve");
            return false;
        }
        return true;
    };
    // Haze-only spans must cover the extra light storage, one texture block,
    // the objectives page and another two MiB. Fog takes a separate block.
    constexpr auto minimum = 512 * 1024 + 256 * 1024 + 3 * MiB;
    CHECK(fits(minimum, false));
    CHECK(!fits(minimum - 1, false));
    CHECK(!fits(minimum, true));
    CHECK(fits(minimum + 256 * 1024, true));
}

TEST(me_stream_pack_level_pack_mips) {
    amrtest::TempDir tmp{"me-vlp-mips-XXXXXX"};
    const fs::path root(tmp.path);
    fs::create_directory(root / "textures");
    std::string why;
    SceneData scene;
    scene.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    scene.vertices.resize(3);
    scene.vertices[1].x = scene.vertices[2].y = 1;
    scene.indices = {0, 1, 2};
    scene.draws = {{-1, 0, 3, 0, 3, 0}};
    scene.materials = {{0, 0, "Day"}};
    std::vector<std::vector<uint8_t>> tight, legacy;
    auto add = [&](const char* name, int w, int h, TextureFormat format,
                   std::initializer_list<size_t> offsets, size_t bytes, size_t old_bytes) {
        TextureData data;
        data.width = w;
        data.height = h;
        data.format = format;
        auto& current = tight.emplace_back(bytes);
        auto& old = legacy.emplace_back(old_bytes);
        size_t cursor = 0;
        for (auto offset : offsets) {
            auto& m = data.mips.emplace_back();
            m.width = w;
            m.height = h;
            const size_t n = vita_texture_level_bytes(uint8_t(format), w, h);
            m.data.assign(n, uint8_t(data.mips.size()));
            std::fill_n(current.begin() + offset, n, m.data.front());
            std::fill_n(old.begin() + cursor, n, m.data.front());
            cursor += (n + 15) & ~size_t(15);
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        }
        CHECK_EQ(cursor, old_bytes);
        CHECK(write_vita_texture(data, (root / "textures" / name).string(), &why));
        scene.textures.emplace_back(name);
    };
    add("square.vtex", 128, 128, TextureFormat::DXT1,
        {0,8192,10240,10752,10880,10912,10920,10928}, 10944, 10960);
    add("short.vtex", 64, 256, TextureFormat::DXT1,
        {0,8192,10240,10752,10880,10912,10928,10936}, 10944, 10960);
    add("full.vtex", 64, 256, TextureFormat::DXT1,
        {0,8192,10240,10752,10880,10912,10928,10936,10944}, 10960, 10976);
    add("linear.vtex", 4, 4, TextureFormat::G8, {0,16,32}, 48, 48);

    const auto path = (root / "Map.vsc").string();
    me::write_scene(path, scene);
    SceneLods lod;
    lod.levels = {"Map"};
    lod.groups = {0};
    lod.indices = {0,1,2,0,1,2,0,1,2};
    auto& cluster = lod.clusters.emplace_back();
    cluster.bounds = {{0,0,0},{1,1,0}};
    for (unsigned i = 0; i < 3; ++i) {
        cluster.first[i] = 3*i;
        cluster.count[i] = 3;
    }
    CHECK(write_scene_lods(path + ".vsl", path, lod, &why, &scene.draws));
    std::ofstream(root / "bytes.tsv") << "Map 72\n";
    std::ofstream(root / "cook.id", std::ios::binary) << std::string(sizeof(Sha256Digest), 'x');
    campaign::ChapterSpec spec;
    spec.persistent = "Map";
    spec.zones = {{"Map"}};
    Pack writer;
    writer.root = root;
    const auto file = (root / "levels.vlp").string();
    writer.run(spec, file, spec.zones, flight_estimate());
    auto verify = [&](const std::string& name, const auto& expected) {
        Directory dir;
        if (!dir.open(name, why) || dir.images.size() != expected.size()) { CHECK(false); return; }
        std::ifstream in(name, std::ios::binary);
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto& span = dir.images[i].span;
            CHECK_EQ(span.bytes, expected[i].size());
            std::vector<uint8_t> data(span.bytes);
            CHECK(in.seekg(span.file).read(reinterpret_cast<char*>(data.data()), data.size()));
            CHECK(data == expected[i]);
        }
    };
    verify(file, tight);

    // Rebuild the image section with g29/g30 padding and a valid VLP3 checksum.
    auto d = writer.d;
    const auto old_file = (root / "old.vlp").string();
    std::vector<char> prefix(d.images.front().span.file);
    CHECK(std::ifstream(file, std::ios::binary).read(prefix.data(), prefix.size()));
    std::ofstream out(old_file, std::ios::binary);
    out.write(prefix.data(), prefix.size());
    uint32_t used = 0;
    for (size_t i = 0; i < legacy.size(); ++i) {
        auto& image = d.images[i];
        image.desc.bytes = uint32_t(legacy[i].size());
        image.span = {used, image.desc.bytes, uint32_t(out.tellp())};
        used += image.span.bytes;
        out.write(reinterpret_cast<const char*>(legacy[i].data()), legacy[i].size());
    }
    d.header.capacity[Texture] = used;
    d.header.bytes = uint32_t(out.tellp());
    d.header.checksum = d.checksum();
    out.seekp(0).write(reinterpret_cast<const char*>(&d.header), sizeof d.header);
    out.seekp(sizeof(Header) + sizeof(Level)).write(reinterpret_cast<const char*>(d.images.data()),
                                                    d.images.size()*sizeof(levels::Image));
    out.close();
    verify(old_file, legacy);
    auto invalid = [&](unsigned id, uint32_t bytes) {
        auto bad = d;
        bad.images[id].span.bytes = bad.images[id].desc.bytes = bytes;
        CHECK(!bad.validate(why));
    };
    for (auto n : {10943u, 10945u, 10952u, 10961u, UINT32_MAX}) invalid(0, n);
    invalid(3, 32);
    d.images[3].desc.swizzled = 1; // A bogus flag cannot make G8 a tiled format.
    invalid(3, 32);
    d.images[3].desc.swizzled = 0;
    for (auto n : {0u, 4097u, 65535u}) {
        auto bad = d;
        bad.images[0].desc.width = uint16_t(n);
        CHECK(!bad.validate(why));
    }
    for (auto n : {0u, 17u, 255u}) {
        auto bad = d;
        bad.images[0].desc.levels = uint8_t(n);
        CHECK(!bad.validate(why));
    }
    d.images[0].span.file = UINT32_MAX;
    CHECK(!d.validate(why));
}
