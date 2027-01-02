#include "test.h"
#include "temp_dir.h"
#include "vita/texture_pack.h"
#include "vita/scene_file.h"
#include "core/cache_hash.h"
#include "core/texture.h"
#include "../../tools/me_scene_writer.h"

#include <algorithm>
#include <fstream>
#include <random>
#include <set>

using namespace amr::vita;

namespace {
struct Fixture {
    amrtest::TempDir dir{"me-textures-XXXXXX"};
    const std::string path = dir.path + "/textures.vtp";
    const std::vector<std::string> names{"unique.vtex", "chain.vtex", "sky.vtex"};
    TexturePack pack;
    std::vector<uint8_t> data[2];
    std::string why;

    Fixture() {
        pack.names = TexturePack::names_key(names);
        pack.entries = {
            {1, 0, 512 * 512 * 4, 1048640, 512, 512, 8, 1, 0, 0},
            {0, 32, 48, 144, 4, 4, 1, 3, 1, 1},
            {0, 0, 32, 96, 8, 4, 3, 1, 2, 1},
        };
        data[0].assign(80, 11);
        data[1].resize(512 * 512 * 4);
        std::mt19937 random(987);
        for (size_t i = 0; i < TexturePack::kBlockBytes; ++i) data[1][i] = uint8_t(random());
        CHECK(pack.write(path, data, why));
    }

    std::vector<uint8_t> read(size_t offset, size_t size) const {
        std::ifstream input(path, std::ios::binary);
        std::vector<uint8_t> bytes(size);
        input.seekg(offset);
        CHECK(input.read(reinterpret_cast<char*>(bytes.data()), size));
        return bytes;
    }
};
}

TEST(me_texture_pack_standalone_and_prefetched) {
    Fixture fx;
    TexturePack pack;
    CHECK(pack.open(fx.path, fx.why));
    CHECK(pack.matches(fx.names));
    CHECK(!pack.matches({"chain.vtex", "unique.vtex", "sky.vtex"}));
    CHECK(!pack.matches({"chain.vtex"}));
    if (pack.blocks.size() != 5) { CHECK(false); return; }
    CHECK_EQ(pack.blocks[1].stored, TexturePack::kBlockBytes);
    CHECK(pack.blocks[2].stored < TexturePack::kBlockBytes);
    CHECK_EQ(pack.entries[1].levels, 3u);
    CHECK_EQ(pack.entries[1].offset, 32u);
    for (unsigned i = 0; i < 2; ++i) {
        const auto& span = pack.spans[i];
        const auto& expected = fx.data[i];
        CHECK_EQ(span.identity, TexturePack::key(expected.data(), expected.size()));
        std::vector<uint8_t> out(expected.size() + 16, 0x7d);
        CHECK(!pack.upload(fx.path, i, out.data(), expected.size() - 1, nullptr, 0, fx.why));
        CHECK(pack.upload(fx.path, i, out.data(), expected.size(), nullptr, 0, fx.why));
        CHECK(std::equal(expected.begin(), expected.end(), out.begin()));
        auto prefetched = fx.read(span.offset, span.stored);
        std::fill_n(out.begin(), expected.size(), 0);
        CHECK(pack.upload("", i, out.data(), expected.size(), prefetched.data(), prefetched.size(), fx.why));
        CHECK(std::equal(expected.begin(), expected.end(), out.begin()));
        CHECK(std::all_of(out.end() - 16, out.end(), [](uint8_t b) { return b == 0x7d; }));
        CHECK(!pack.upload("", i, out.data(), out.size(), prefetched.data(), prefetched.size()-1, fx.why));
        prefetched[0] ^= 0x10;
        CHECK(!pack.upload("", i, out.data(), out.size(), prefetched.data(), prefetched.size(), fx.why));
    }
}

TEST(me_texture_pack_rejects_malformed_or_stale_tables) {
    Fixture fx;
    TexturePack pack;
    CHECK(pack.open(fx.path, fx.why));
    const auto full = std::filesystem::file_size(fx.path);
    auto bytes = fx.read(0, full);
    if (bytes.size() < 200) { CHECK(false); return; }
    for (size_t off : {0, 5, 23, 80, 160}) {
        bytes[off] ^= 0x40;
        std::ofstream(fx.path, std::ios::binary).write(reinterpret_cast<char*>(bytes.data()), bytes.size());
        bytes[off] ^= 0x40;
        CHECK(!pack.open(fx.path, fx.why));
        CHECK(pack.entries.empty());
    }
    std::ofstream(fx.path, std::ios::binary).write(reinterpret_cast<char*>(bytes.data()), bytes.size()-1);
    CHECK(!pack.open(fx.path, fx.why));
    auto& t = fx.pack.entries[1];
    t.offset = 16;
    CHECK(!fx.pack.write(fx.path, fx.data, fx.why));  // overlaps another image
    t.offset = 32;
    t.levels = 4;
    CHECK(!fx.pack.write(fx.path, fx.data, fx.why));  // sampler would read past its slot
    t.levels = 3;
    t.swizzled = 0;
    CHECK(!fx.pack.write(fx.path, fx.data, fx.why));
}

TEST(me_texture_pack_zone_generation_and_fallback) {
    Fixture fx;
    TexturePack pack;
    const auto path = TexturePack::scene_path(fx.dir.path + "/map.vsc");
    const auto stamp = fx.dir.path + "/textures.gen";
    CHECK(path == fx.path);
    CHECK(pack.open(path, fx.why));
    std::unordered_map<std::string, size_t> sizes;
    for (size_t i = 0; i < fx.names.size(); ++i)
        sizes.emplace(fx.names[i], pack.entries[i].file_bytes);
    auto current = [&] {
        return pack.matches_sources(fx.names, sizes) && pack.current_generation(path, fx.dir.path);
    };
    CHECK(!current());
    uint64_t generation = 123;
    auto publish = [&] {
        CHECK(TexturePack::write_generation(stamp, generation,
                                           TexturePack::key(&generation, sizeof generation)));
    };
    publish();
    CHECK(!current());
    CHECK(TexturePack::write_generation(path + ".gen", generation, pack.index_checksum));
    CHECK(current());
    CHECK(!pack.matches_sources({"chain.vtex", "unique.vtex", "sky.vtex"}, sizes));
    ++sizes[fx.names[0]];
    CHECK(!current());
    --sizes[fx.names[0]];
    ++generation; // Same names and lengths, changed content.
    publish();
    CHECK(!current());
    CHECK(TexturePack::write_generation(path + ".gen", generation, pack.index_checksum ^ 1));
    CHECK(!current());
    CHECK(TexturePack::write_generation(path + ".gen", generation, pack.index_checksum));
    CHECK(current());
    CHECK(TexturePack::write_generation(stamp, generation,
                                       TexturePack::key(&generation, sizeof generation) ^ 1));
    CHECK(!current());
    publish();
    CHECK(current());
    std::ofstream(stamp, std::ios::app).put('x');
    CHECK(!current());
    sizes.erase(fx.names[0]);
    CHECK(!pack.matches_sources(fx.names, sizes));
    const auto& shared = pack.spans[0];
    CHECK(!TextureSpan{}.reusable(0, 0));
    CHECK(shared.reusable(shared.identity, shared.bytes));
    CHECK(!shared.reusable(shared.identity ^ 1, shared.bytes));
    CHECK(!shared.reusable(shared.identity, shared.bytes + 1));
    // Disk corruption after opening must not publish the partial arena.
    std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(shared.offset);
    f.put(char(fx.read(shared.offset, 1)[0] ^ 1));
    f.close();
    std::vector<uint8_t> arena(shared.bytes);
    CHECK(!pack.upload(path, 0, arena.data(), arena.size(), nullptr, 0, fx.why));
}

// The CLI is compiled into test_me_scene.cpp. Its readback compares both
// decoded spans and each ordered entry to an independent loose-file read.
int me_pack_textures_cli_for_test(int, char**);

TEST(me_texture_pack_vtp_mip_layout) {
    amrtest::TempDir tmp{"me-vtp-mips-XXXXXX"};
    const std::filesystem::path dir(tmp.path);
    std::string why;
    SceneData scene;
    scene.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.draws = {{-1, 0, 3, 0, 3, 0}};
    scene.materials = {{0, 0, "Day"}};
    std::vector<uint8_t> expected;
    std::vector<size_t> sizes;
    auto add = [&](const char* name, int w, int h, amr::TextureFormat format,
                   std::initializer_list<size_t> offsets, size_t size) {
        amr::TextureData data;
        data.width = w;
        data.height = h;
        data.format = format;
        const size_t base = expected.size();
        expected.resize(base + size, 0);
        sizes.push_back(size);
        for (auto offset : offsets) {
            auto& m = data.mips.emplace_back();
            m.width = w;
            m.height = h;
            const auto n = amr::vita_texture_level_bytes(uint8_t(format), w, h);
            m.data.assign(n, uint8_t(data.mips.size()));
            std::fill_n(expected.begin() + base + offset, n, m.data.front());
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        }
        CHECK(amr::write_vita_texture(data, (dir / name).string(), &why));
        scene.textures.emplace_back(name);
    };
    add("square.vtex", 128, 128, amr::TextureFormat::DXT1,
        {0, 8192, 10240, 10752, 10880, 10912, 10920, 10928}, 10944);
    // The 2x8 level still spans two BC1 blocks.
    add("short.vtex", 64, 256, amr::TextureFormat::DXT1,
        {0, 8192, 10240, 10752, 10880, 10912, 10928, 10936}, 10944);
    add("full.vtex", 64, 256, amr::TextureFormat::DXT1,
        {0, 8192, 10240, 10752, 10880, 10912, 10928, 10936, 10944}, 10960);
    add("linear.vtex", 4, 4, amr::TextureFormat::G8, {0, 16, 32}, 48);
    const auto path = dir / "map.vsc";
    amr::me::write_scene(path, scene);
    std::string name = path.string();
    char program[] = "me_pack_textures";
    char* argv[] = {program, name.data()};
    if (me_pack_textures_cli_for_test(2, argv)) { CHECK(false); return; }
    TexturePack pack;
    const auto file = TexturePack::scene_path(name);
    if (!pack.open(file, why) || pack.entries.size() != sizes.size()) { CHECK(false); return; }
    size_t cursor = 0;
    for (size_t i = 0; i < sizes.size(); ++i) {
        CHECK_EQ(pack.entries[i].offset, cursor);
        CHECK_EQ(pack.entries[i].bytes, sizes[i]);
        cursor += sizes[i];
    }
    const auto part = pack.entries.front().part;
    std::vector<uint8_t> out(pack.spans[part].bytes);
    CHECK(pack.upload(file, part, out.data(), out.size(), nullptr, 0, why));
    CHECK(out == expected);
}

TEST(me_texture_pack_vtp_legacy_bc1) {
    amrtest::TempDir tmp{"me-vtp-legacy-XXXXXX"};
    const auto path = tmp.path + "/legacy.vtp";
    TexturePack pack, reader;
    pack.entries = {{0, 0, 10960, 11104, 128, 128, 1, 8, 0, 1}};
    std::vector<uint8_t> data[2];
    data[0].resize(10960);
    for (unsigned i = 0; i < 3; ++i)
        std::fill_n(data[0].begin() + 10912 + 16 * i, 8, uint8_t(i + 1));
    std::string why;
    CHECK(pack.write(path, data, why));
    CHECK(reader.open(path, why));
    std::vector<uint8_t> out(10960);
    CHECK(reader.upload(path, 0, out.data(), out.size(), nullptr, 0, why));
    CHECK(out == data[0]);
    for (unsigned wrong : {10928u, 10936u, 10952u, 10976u}) {
        pack.entries[0].bytes = wrong;
        data[0].resize(wrong);
        CHECK(!pack.write(path, data, why));
    }

    // G8 needs 16 bytes per level even though its 21 raw bytes fit in 32.
    pack.entries = {{0, 0, 32, 113, 4, 4, 6, 3, 0, 0}};
    data[0].resize(32);
    CHECK(!pack.write(path, data, why));
}

TEST(me_texture_pack_shared_cli_and_generation_replacement) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp{"me-pack-cli-XXXXXX"};
    const fs::path root(tmp.path), catalog = root / "textures", output = root / "out";
    fs::create_directory(catalog);
    std::string why;
    auto image = [&](uint8_t value) {
        amr::TextureData data;
        data.width = data.height = 4;
        data.format = amr::TextureFormat::RGB9E5;
        auto& mip = data.mips.emplace_back();
        mip.width = mip.height = 4;
        mip.data.assign(64, value);
        const auto source = root / "source.vtex";
        CHECK(amr::write_vita_texture(data, source.string(), &why));
        amr::Sha256Digest digest{};
        uint64_t bytes = 0;
        CHECK(amr::sha256_file(source.string(), &bytes, &digest));
        const auto name = amr::sha256_hex(digest) + ".vtex";
        fs::rename(source, catalog / name);
        return name;
    };
    const auto shared = image(42);
    auto scene = [&](const char* zone, std::vector<std::string> names) {
        const auto dir = root / zone / "scene";
        fs::create_directories(dir);
        SceneData s;
        s.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
        s.vertices.resize(3);
        s.indices = {0, 1, 2};
        s.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 0, 3, 0, 3, 1}};
        s.materials = {{0, 0, "Day"}, {1, 0, "Dawn"}};
        s.textures = std::move(names);
        const auto path = dir / "map.vsc";
        amr::me::write_scene(path, s);
        return path.string();
    };
    const auto first = scene("A", {shared, image(11)});
    const auto second = scene("B", {image(22), shared});
    const auto src = catalog.string(), dst = output.string();
    auto run = [](std::vector<std::string> args) {
        char program[] = "me_pack_textures";
        std::vector<char*> argv{program};
        for (auto& arg : args) argv.push_back(arg.data());
        return me_pack_textures_cli_for_test(int(argv.size()), argv.data());
    };
    CHECK(run({"--shared", "", first}) != 0);
    CHECK(run({"--shared", src, "--output", "", first}) != 0);
    CHECK(run({"--unknown", first}) != 0);
    CHECK(run({"--shared", src, first, "--unknown"}) != 0);
    const auto a = (output / "A/scene/textures.vtp").string();
    const auto b = (output / "B/scene/textures.vtp").string();
    const auto stamps = (output / "textures").string();
    CHECK_EQ(run({"--shared", src, "--output", dst, first}), 0);
    TexturePack standalone, left, right;
    CHECK(standalone.open(a, why) && standalone.current_generation(a, stamps));
    CHECK_EQ(standalone.spans[0].bytes, 0u);
    CHECK_EQ(standalone.spans[1].bytes, 128u);
    CHECK_EQ(run({"--shared", src, "--output", dst, first, second}), 0);
    CHECK(!standalone.current_generation(a, stamps));
    CHECK(left.open(a, why) && left.current_generation(a, stamps));
    CHECK(right.open(b, why) && right.current_generation(b, stamps));
    CHECK_EQ(left.spans[0].bytes, 64u);
    CHECK(right.spans[0].reusable(left.spans[0].identity, left.spans[0].bytes));
    CHECK_EQ(left.spans[1].bytes, 64u);
    CHECK_EQ(right.spans[1].bytes, 64u);
    CHECK(!fs::exists(catalog / "textures.gen"));
    CHECK(!fs::exists(root / "A/scene/textures.vtp"));
    // A directory cannot be replaced by a generation file. Close and
    // remove the temporary file even when the final rename fails.
    CHECK(!TexturePack::write_generation(dst, 1, 2));
    CHECK(!fs::exists(dst + ".tmp"));
    std::fstream file(catalog / shared, std::ios::in | std::ios::out | std::ios::binary);
    file.seekg(-1, std::ios::end);
    const int last = file.get();
    CHECK(last != EOF);
    file.seekp(-1, std::ios::end);
    file.put(char(last ^ 1));
    file.close();
    CHECK(run({"--shared", src, "--output", dst, first, second}) != 0);
    CHECK(left.current_generation(a, stamps));
}

TEST(me_texture_pack_flight_shared_catalog) {
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) {
        amrtest::skip("ME_FLIGHT_STAGE unset");
        return;
    }
    amrtest::TempDir dir{"me-zone-pack-XXXXXX"};
    std::string args[] = {"me_pack_textures", "--shared", std::string(stage) + "/textures",
        "--output", dir.path, std::string(stage) + "/E0/scene/Escape_p.vsc",
        std::string(stage) + "/E2/scene/Escape_p.vsc"};
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    if (me_pack_textures_cli_for_test(int(argv.size()), argv.data())) { CHECK(false); return; }

    // Derive the expected layout from the scenes: catalog files are named by
    // their content, so the shared span is the intersection of the two lists.
    // Fixed counts would only describe one particular cook.
    std::set<std::string> uses[2];
    for (int i = 0; i < 2; ++i) {
        SceneData scene;
        std::string why;
        if (!load_scene_file(args[5 + i], &scene, &why)) { CHECK(false); return; }
        uses[i].insert(scene.textures.begin(), scene.textures.end());
    }
    const auto common = std::count_if(uses[0].begin(), uses[0].end(),
                                      [&](const auto& name) { return uses[1].count(name) != 0; });
    CHECK(common > 0);

    TextureSpan previous;
    std::vector<uint8_t> retained;
    for (int zone : {0, 2}) {
        const auto file = dir.path + "/E" + std::to_string(zone) + "/scene/textures.vtp";
        TexturePack pack;
        std::string why;
        SceneData scene;
        if (!pack.open(file, why) || !load_scene_file(args[zone ? 6 : 5], &scene, &why)) {
            CHECK(false);
            return;
        }
        std::vector<std::string> names;
        std::unordered_map<std::string, size_t> sizes;
        for (const auto& name : scene.textures) {
            if (sizes.count(name)) continue;
            names.push_back(name);
            sizes[name] = std::filesystem::file_size(args[2] + "/" + name);
        }
        CHECK(pack.matches_sources(names, sizes));
        CHECK(pack.current_generation(file, dir.path + "/textures"));
        CHECK_EQ(pack.entries.size(), uses[zone ? 1 : 0].size());
        CHECK_EQ(std::count_if(pack.entries.begin(), pack.entries.end(),
                               [](const auto& t) { return t.part == TexturePack::kShared; }), common);
        uint64_t bytes[2]{};
        for (const auto& entry : pack.entries) bytes[entry.part] += entry.bytes;
        const auto& shared = pack.spans[TexturePack::kShared];
        const auto& own = pack.spans[TexturePack::kLocal];
        CHECK_EQ(shared.bytes, bytes[TexturePack::kShared]);
        CHECK_EQ(own.bytes, bytes[TexturePack::kLocal]);
        CHECK(shared.stored > 0 && shared.stored < shared.bytes);
        CHECK(own.stored > 0 && own.stored < own.bytes);
        CHECK_EQ(std::filesystem::file_size(file), uint64_t(own.offset) + own.stored);
        std::vector<uint8_t> cold(shared.bytes);
        CHECK(pack.upload(file, 0, cold.data(), cold.size(), nullptr, 0, why));
        if (zone == 0) {
            previous = shared;
            retained.swap(cold);
        } else {
            CHECK(shared.reusable(previous.identity, retained.size()));
            CHECK(retained == cold);
            std::vector<uint8_t> local(pack.spans[1].bytes);
            CHECK(pack.upload(file, 1, local.data(), local.size(), nullptr, 0, why));
            CHECK_EQ(TexturePack::key(local.data(), local.size()), pack.spans[1].identity);
        }
    }
}

TEST(me_texture_pack_legacy_scene_readback) {
    auto verify = [](const std::string& path) {
        const std::string file = TexturePack::scene_path(path);
        if (!std::filesystem::exists(file)) return; // loose-only stages
        TexturePack pack;
        SceneData scene;
        std::string why;
        if (!pack.open(file, why) || !load_scene_file(path, &scene, &why)) { CHECK(false); return; }
        std::vector<std::string> names;
        for (const auto& name : scene.textures)
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        CHECK(pack.matches(names));
        for (unsigned i = 0; i < 2; ++i) {
            std::vector<uint8_t> out(pack.spans[i].bytes);
            CHECK(pack.upload(file, i, out.data(), out.size(), nullptr, 0, why));
            CHECK_EQ(TexturePack::key(out.data(), out.size()), pack.spans[i].identity);
        }
    };
    if (const auto* root = std::getenv("ME_SCENE_DIR")) verify(std::string(root) + "/SP00.vsc");
    if (const auto* root = std::getenv("ME_SP01_SCENE_ROOT")) {
        verify(std::string(root) + "/sp01_z0/scene/Edge_p.vsc");
        verify(std::string(root) + "/sp01_z2/scene/Edge_Pt2.vsc");
    }
}
