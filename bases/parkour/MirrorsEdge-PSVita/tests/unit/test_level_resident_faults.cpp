// Faults that need no game data: the pack is made here, with one triangle in each level.
#include "core/cache_hash.h"
#include "vita/gpu_pipeline.h"
#include "vita/level_resident.h"
#include "test.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {
using namespace amr::vita;
using namespace amr::vita::levels;
namespace fs = std::filesystem;
using Names = Resident::Names;

struct Heap : Allocator {
    bool take(Block& b) override { b.base = new uint8_t[b.reserved()]; return true; }
    void give(Block& b) override { delete[] b.base; }
};

// Two levels of the same slot share every range, as two zones that never meet do in a real pack.
struct Made { const char* name; int slot; uint32_t vertices; };
constexpr uint32_t small = 192, large = 192*160*1024;  // 30 MB: still being read when the next frame comes

struct Pack {
    fs::path path;
    std::vector<uint32_t> ends;  // end of each level in the file, in the order given

    // spare: more places for indices and LODs than for vertices.
    explicit Pack(const std::vector<Made>& levels, int spare = 0, uint32_t lights = 0) {
        static unsigned serial = 0;
        path = fs::temp_directory_path() / ("levels-" + std::to_string(serial++) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".vlp");
        SceneDraw draw{};
        draw.vertex_count = draw.index_count = 3;
        draw.binding_index = draw.material_index = draw.lightmap_index = -1;
        const float center[3]{};
        const uint32_t counts[4]{1, 0, 0, 0};
        std::string meta(reinterpret_cast<const char*>(counts), sizeof counts);
        meta.append(reinterpret_cast<const char*>(&draw), sizeof draw);
        meta.append(reinterpret_cast<const char*>(center), sizeof center);
        SceneLodCluster cluster{};
        for (auto& n : cluster.count) n = 3;
        const uint32_t group = 0, words[3]{0, 1, 2};
        std::string lod(reinterpret_cast<const char*>(&group), sizeof group);
        lod.append(reinterpret_cast<const char*>(&cluster), sizeof cluster);
        lod.append(reinterpret_cast<const char*>(words), sizeof words);
        lod.push_back(0);

        Directory d;
        d.header.version = '1'; // This fixture writes absolute words.
        uint32_t slot_bytes = 0, at = uint32_t(sizeof(Header) + levels.size()*sizeof(Level));
        int slots = 0;
        for (const auto& m : levels) {
            slot_bytes = std::max(slot_bytes, m.vertices);
            slots = std::max(slots, m.slot+1);
        }
        for (const auto& m : levels) {
            Level l;
            std::strncpy(l.name, m.name, sizeof l.name - 1);
            if (m.vertices) {
                const auto place = [&](uint32_t start, size_t bytes) {
                    const Span s{start, uint32_t(bytes), at};
                    at += uint32_t(bytes);
                    return s;
                };
                l.metadata = place(0, meta.size());
                l.lod = place(m.slot*128, lod.size());
                l.vertices = place(m.slot*slot_bytes, m.vertices);
                l.indices = {uint32_t(m.slot*16), 6, 0};
                l.groups = l.clusters = 1;
                l.words = 3;
                amr::CacheHash hash;
                hash.update(meta.data(), meta.size());
                hash.update(lod.data(), lod.size());
                l.checksum = hash.digest();
            }
            ends.push_back(at);
            d.levels.push_back(l);
        }
        d.header.capacity[Light] = lights;
        d.header.capacity[Vertex] = slots*slot_bytes;
        d.header.capacity[Index] = (slots+spare)*16;
        d.header.capacity[Lod] = (slots+spare)*128;
        d.header.levels = uint32_t(levels.size());
        d.header.bytes = at;
        d.header.checksum = d.checksum();
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(&d.header), sizeof d.header);
        out.write(reinterpret_cast<const char*>(d.levels.data()), d.levels.size()*sizeof(Level));
        for (const auto& l : d.levels) {
            if (!l.vertices.bytes) continue;
            out.seekp(l.metadata.file);
            out << meta << lod;
        }
        out.close();
        fs::resize_file(path, at);
    }
    ~Pack() { std::error_code ignored; fs::remove(path, ignored); }
};

TEST(me_stream_renderer_reads_indices_past_the_video_boundary) {
    // At 16 index bytes per slot the second triangle starts at the next
    // video block. Its LOD also starts a new contiguous block.
    Pack pack({{"Head", 0, small}, {"Tail", MiB/4/16, small}}, 0, 2*MiB + MiB/8);
    struct Banks : Heap {
        size_t free = 5*MiB;
        size_t contiguous_free() const override { return free; }
        bool take(Block& b) override {
            if (b.memory == Memory::Contiguous) free -= b.reserved();
            if (b.pool == Index && !b.start) {
                // Pad with zeros so even a split regression reads a defined sentinel.
                b.base = new uint8_t[MiB/2]{};
                return true;
            }
            return Heap::take(b);
        }
    } banks;
    SceneLodOptions o;
    o.enabled = o.index16 = o.index_cdram = true;
    Resident resident(banks);
    std::string why;
    if (!resident.open(pack.path.string(), MiB/2, true, o, nullptr, why) ||
        !resident.update({"Tail"}, {}, [] {}, why)) throw std::runtime_error(why);
    std::vector<SceneDraw> draws;
    std::vector<float> centers;
    resident.upload(draws, centers);
    CHECK_EQ(draws.size(), 1u);
    if (draws.size() != 1) return;
    const auto& draw = draws.front();
    const auto& pools = resident.pools();
    const auto span = resident.directory().levels[1].indices;
    const auto* base = reinterpret_cast<const uint16_t*>(pools.address(Index, {0, 1}));
    const auto* to = pools.address(Index, span);
    CHECK_EQ(draw.first_index, span.start / 2);
    CHECK_EQ(draw.index_count, 3u);
    if (draw.first_index != span.start / 2 || draw.index_count != 3) return;
    const uint16_t triangle[]{0, 1, 2};
    CHECK(std::memcmp(base + draw.first_index, triangle, sizeof triangle) == 0);
    CHECK(pools.address(Index, {0, span.start + span.bytes}) != nullptr);
    const auto offset = uintptr_t(to) - uintptr_t(base);
    CHECK_EQ(offset, span.start);
    PipelinePages pages;
    pages.reset(resident.directory().header.capacity[Index]);
    CHECK(!pages.collision(offset, span.bytes));
    pages.read(draw.first_index * 2, draw.index_count * 2);
    CHECK(pages.collision(offset, span.bytes));
}

// A zone may still own its LOD indices after the scene has moved to the
// renderer. The display pack must wait for that owner to retire.
TEST(level_resident_waits_for_the_zone_lod_reserve) {
    Pack pack({{"Here", 0, small}});
    struct Banks : Heap {
        size_t contiguous = 0;
        bool take(Block& b) override {
            if (b.memory == Memory::Contiguous) contiguous += b.reserved();
            CHECK_EQ(SceneStorage::active_blocks(), 0u);
            return Heap::take(b);
        }
        void give(Block& b) override {
            if (b.memory == Memory::Contiguous) contiguous -= b.reserved();
            Heap::give(b);
        }
    } banks;
    struct Restore {
        SceneStorage::Hooks saved = SceneStorage::hooks();
        ~Restore() { SceneStorage::hooks() = saved; }
    } restore;
    static void* zone;
    SceneStorage::hooks().block = [](ScenePool pool, size_t bytes, int* id) -> void* {
        if (pool != ScenePool::Phycont || zone || bytes > 26*MiB) return nullptr;
        *id = 1;
        return zone = ::operator new(bytes);
    };
    SceneStorage::hooks().release = [](int) { ::operator delete(zone); zone = nullptr; };
    SceneLodOptions o;
    o.enabled = o.index16 = o.index_cdram = true;
    std::string why;
    {
        Resident resident(banks);
        auto open = [&] { return resident.open(pack.path.string(), 4*MiB, true, o, nullptr, why); };
        {
            SceneLods lods;
            lods.indices = SceneArray<uint32_t>(SceneAllocator<uint32_t>(SceneFallback::Reserve));
            lods.indices.resize(18*MiB / sizeof(uint32_t));
            SceneLods displayed = std::move(lods);
            CHECK(displayed.indices.data() == zone);
            CHECK_EQ(SceneStorage::active_blocks(), 1u);
            CHECK(!open());
            CHECK(why == "zone arrays still own kernel blocks");
            CHECK_EQ(banks.contiguous, 0u);
        }
        CHECK(!zone);
        CHECK_EQ(SceneStorage::active_blocks(), 0u);
        CHECK(open());
        CHECK_EQ(banks.contiguous, MiB);
    }
    CHECK_EQ(banks.contiguous, 0u);
}

TEST(level_resident_boot_uses_zones_for_obsolete_or_truncated_packs) {
    Pack pack({{"Here", 0, small}});
    std::string why;
    CHECK(!use_level_pack(pack.path.string(), "", "Map", 1, why));
    CHECK(why.find("VLP3") != std::string::npos);
    fs::resize_file(pack.path, 10);
    CHECK(!use_level_pack(pack.path.string(), "", "Map", 1, why));
    CHECK(why.find("invalid level pack") != std::string::npos);
}

struct Display {
    Heap heap;
    Resident resident{heap};
    std::string why;
    size_t fences = 0;
    Resident::Requests requests;

    explicit Display(const Pack& pack) {
        SceneLodOptions o;
        o.enabled = o.index16 = o.index_cdram = true;
        if (!resident.open(pack.path.string(), 4*MiB, false, o, nullptr, why)) throw std::runtime_error(why);
    }
    bool update(const Names& visible, const Names& ahead) {
        return resident.update(visible, ahead, [this] { ++fences; }, why, requests);
    }
    // One frame after another until no prediction is left, as scene_app does.
    bool settle(const Names& visible, const Names& ahead) {
        if (!update(visible, ahead)) return false;
        while (resident.pending()) {
            while (!resident.completed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!update(visible, ahead)) return false;
        }
        return true;
    }
    Names drawn() const {
        Names names;
        for (const auto* c : resident.visible()) names.push_back(resident.directory().levels[c->level].name);
        return names;
    }
};

TEST(level_resident_sliced_arrival_keeps_hidden_bytes_until_release) {
    Pack pack({{"Here", 0, small}, {"Guess", 1, small}, {"Real", 1, small}});
    Display d(pack);
    auto gate = d.resident.share_gate();
    CHECK(d.settle({"Here"}, {"Guess"}));
    const auto id = gate->request("Real");
    d.requests = {{"Real", id}};
    CHECK(d.settle({"Here"}, {"Guess"}));
    CHECK(gate->entries().at(id).display_ready && !gate->ready(id));
    CHECK(!gate->publish(id));
    CHECK(!d.update({"Here", "Real"}, {}));
    CHECK(d.drawn() == Names{"Here"});
    CHECK(gate->game_ready(id) && gate->publish(id));
    CHECK(d.settle({"Here"}, {})); // The game is still integrating actors.
    CHECK(d.drawn() == Names{"Here"});
    CHECK(d.settle({"Here", "Real"}, {}));
    CHECK_EQ(d.resident.visible().at(1)->ticket, id);
    const auto fences = d.fences;
    CHECK(d.settle({"Here"}, {"Guess"}));
    CHECK_EQ(d.fences, fences+1);
    CHECK(gate->entries().at(id).published);
    CHECK_EQ(d.resident.pools().used(Vertex), 2u*small);
    CHECK(d.settle({"Here", "Real"}, {}));
    CHECK_EQ(d.resident.reads(), 3u);
    CHECK(gate->release(id));
    d.requests.clear();
    CHECK(d.settle({"Here"}, {}));
    CHECK_EQ(d.resident.pools().used(Vertex), size_t(small));
    CHECK_EQ(d.fences, fences+3);
}

// A bank for two levels, and a third one arrives. The game goes on, and draws the third once another has left.
TEST(level_resident_full_bank_waits_for_a_departure) {
    Pack pack({{"Here", 0, small}, {"Old", 1, small}, {"New", 1, small}});
    Display d(pack);
    auto gate = d.resident.share_gate();
    const auto arrive = [&](const char* name) {
        const auto id = gate->request(name);
        d.requests.emplace_back(name, id);
        return id;
    };
    const auto old = arrive("Old");
    CHECK(d.settle({"Here"}, {}));
    CHECK(gate->game_ready(old) && gate->publish(old));
    CHECK(d.settle({"Here", "Old"}, {}));
    const auto id = arrive("New");
    CHECK(d.settle({"Here", "Old"}, {}));
    CHECK((d.drawn() == Names{"Here", "Old"}));
    CHECK(gate->no_room == "New");
    CHECK(gate->game_ready(id) && !gate->ready(id));
    // The game hides the old level. It is still loaded: its picture can be read again, so the new one gets its place.
    CHECK(d.settle({"Here"}, {}));
    CHECK(gate->no_room.empty());
    CHECK(gate->ready(id) && gate->publish(id));
    CHECK(d.settle({"Here", "New"}, {}));
    CHECK((d.drawn() == Names{"Here", "New"}));
    // A hidden level that lost its place does not fight for it.
    const auto reads = d.resident.reads();
    for (int frame = 0; frame < 5; ++frame) CHECK(d.settle({"Here", "New"}, {}));
    CHECK_EQ(d.resident.reads(), reads);
    // Shown again, it takes the place back from the one that is hidden now.
    CHECK(d.settle({"Here", "Old"}, {}));
    CHECK((d.drawn() == Names{"Here", "Old"}));
    CHECK(gate->entries().at(old).published && gate->entries().at(id).published);
}

// The vertices of the new level find a place and its indices do not. What it gives back is its own.
TEST(level_resident_a_claim_that_fails_half_way_leaves_the_others_their_memory) {
    // Six times `small` for the vertices, three places for the indices.
    Pack pack({{"One", 0, small}, {"Two", 1, small}, {"Three", 2, 2*small}, {"Four", 0, small}});
    Display d(pack);
    const Names shown{"One", "Two", "Three"};
    CHECK(d.settle(shown, {}));
    const auto& pools = d.resident.pools();
    size_t used[PoolCount];
    for (unsigned pool = 0; pool < PoolCount; ++pool) used[pool] = pools.used(pool);
    CHECK(d.settle({"One", "Two", "Three", "Four"}, {}));
    CHECK(d.drawn() == shown);
    CHECK(d.resident.no_room() == "Four");
    for (unsigned pool = 0; pool < PoolCount; ++pool) CHECK_EQ(pools.used(pool), used[pool]);
}

// The free memory is enough, but in two pieces. The levels on screen move together.
TEST(level_resident_full_bank_in_pieces_is_packed_again) {
    Pack pack({{"One", 0, small}, {"Two", 1, small}, {"Three", 2, small}, {"Wide", 2, 2*small}}, 1);
    // Six times `small`: One at 0, Two at 2, Three at 4. No hole has room for Wide.
    Display d(pack);
    CHECK(d.settle({"One", "Two", "Three"}, {}));
    CHECK((d.drawn() == Names{"One", "Two", "Three"}));
    CHECK(d.resident.pools().largest(Vertex) < 2*small);
    CHECK(d.settle({"One", "Two", "Three", "Wide"}, {}));
    CHECK((d.drawn() == Names{"One", "Two", "Three", "Wide"}));
    CHECK(d.resident.no_room().empty());
    d.resident.clear([] {});
    for (unsigned pool = 0; pool < PoolCount; ++pool) CHECK_EQ(d.resident.pools().used(pool), 0u);
}

// The same with the tickets of the game. The levels are read again only once the game stands still behind the loading
// picture, and once only. A level that does not fit even then is named, with what is missing.
TEST(level_resident_full_bank_in_pieces_is_read_again_behind_the_loading_picture) {
    Pack pack({{"One", 0, small}, {"Two", 1, small}, {"Three", 2, small}, {"Wide", 2, 2*small}, {"More", 0, 2*small}, {"Other", 1, 2*small}}, 3);
    Display d(pack);
    auto gate = d.resident.share_gate();
    const auto arrive = [&](const char* name) {
        const auto id = gate->request(name);
        d.requests.emplace_back(name, id);
        return id;
    };
    Names shown{"One", "Two", "Three"};
    for (const auto& name : shown) arrive(name.c_str());
    CHECK(d.settle({}, {}));
    for (const auto& pair : gate->entries()) CHECK(gate->game_ready(pair.first) && gate->publish(pair.first));
    CHECK(d.settle(shown, {}));
    const auto wide = arrive("Wide");
    const auto reads = d.resident.reads();
    CHECK(d.settle(shown, {}));
    CHECK(gate->reload_wanted && !d.resident.reload_due() && d.resident.reads() == reads);
    CHECK(d.drawn() == shown);
    gate->reload_now = true;
    CHECK(d.resident.reload_due());
    CHECK(d.settle(shown, {}));
    CHECK(d.drawn() == shown);
    CHECK(!gate->reload_wanted && !d.resident.reload_due() && gate->no_room.empty());
    CHECK_EQ(d.resident.reads(), reads+4);
    CHECK(gate->game_ready(wide) && gate->publish(wide));
    shown.push_back("Wide");
    CHECK(d.settle(shown, {}));
    CHECK(d.drawn() == shown);
    CHECK_EQ(d.resident.reads(), reads+4);
    // One place of `small` is free, and this one needs two.
    const auto more = arrive("More");
    CHECK(d.settle(shown, {}));
    CHECK(!gate->reload_wanted && gate->no_room == "More" && gate->entries().at(more).no_room);
    const auto other = arrive("Other");  // two of them: each is named once
    for (int frame = 0; frame < 3; ++frame) CHECK(d.settle(shown, {}));
    CHECK_EQ(d.resident.shortages().too_big, 2u);
    gate->cancel(other);
    d.requests.pop_back();
    CHECK(d.settle(shown, {}));
    CHECK_EQ(d.resident.shortages().reloaded, 1u);
    CHECK_EQ(d.resident.reads(), reads+4);
    // The game loads it and does not show it: nobody has to wait for its picture.
    gate->quiet_for(more, true);
    CHECK(d.settle(shown, {}));
    CHECK(gate->no_room.empty() && gate->game_ready(more) && gate->ready(more));
}

TEST(level_resident_sliced_prediction_and_continue_use_live_tickets) {
    Pack pack({{"Here", 0, small}, {"Next", 1, small}});
    Display d(pack);
    auto gate = d.resident.share_gate();
    CHECK(d.settle({"Here"}, {"Next"}));
    auto id = gate->request("Next");
    d.requests = {{"Next", id}};
    CHECK(gate->game_ready(id));
    CHECK(d.settle({"Here"}, {}));
    CHECK(gate->ready(id));
    CHECK_EQ(d.resident.reads(), 2u);
    CHECK(gate->cancel(id));
    id = gate->request("Next");
    d.requests = {{"Next", id}};
    CHECK(d.update({"Here"}, {}));
    CHECK(d.resident.pending());
    CHECK(gate->cancel(id));
    const auto next = gate->request("Next");
    d.requests = {{"Next", next}};
    CHECK(d.settle({"Here"}, {}));
    CHECK(!gate->display_ready(id));
    CHECK(gate->game_ready(next) && gate->publish(next));
    CHECK(d.settle({"Here", "Next"}, {}));
    CHECK_EQ(d.resident.visible().at(1)->ticket, next);
    CHECK_EQ(d.resident.reads(), 4u);
}

TEST(level_resident_sliced_required_read_reports_failure_to_owner) {
    Pack pack({{"Here", 0, small}, {"Next", 1, small}});
    Display d(pack);
    auto gate = d.resident.share_gate();
    fs::resize_file(pack.path, pack.ends[0]);
    CHECK(d.settle({"Here"}, {"Next"}));
    const auto id = gate->request("Next");
    d.requests = {{"Next", id}};
    CHECK(!d.settle({"Here"}, {"Next"}));
    CHECK(d.why.find("Next") != std::string::npos);
    CHECK(gate->entries().count(id) && !gate->entries().at(id).display_ready);
    CHECK(gate->cancel(id));
    CHECK(d.drawn() == Names{"Here"});
}

// The next zone is only a guess. A card error, or a file handle lost while the console sleeps,
// must not stop a game that still has everything it draws.
TEST(level_resident_a_failed_prediction_keeps_the_game) {
    Pack pack({{"Here", 0, small}, {"Next", 1, small}});
    Display d(pack);
    const auto whole = pack.path.string() + ".whole";
    fs::copy_file(pack.path, whole);
    fs::resize_file(pack.path, pack.ends[0]);
    CHECK(d.settle({"Here"}, {"Next"}));
    CHECK(d.drawn() == Names{"Here"});
    // Not one more read in each frame: the card is slow when it fails.
    for (int frame = 0; frame < 5; ++frame) CHECK(d.settle({"Here"}, {"Next"}));
    CHECK_EQ(d.resident.reads(), 2u);
    CHECK_EQ(d.resident.gate().entries().size(), 1u);
    // The level itself is asked for: this read has to be tried again.
    fs::rename(whole, pack.path);
    CHECK(d.settle({"Here", "Next"}, {}));
    CHECK((d.drawn() == Names{"Here", "Next"}));
}

TEST(level_resident_a_required_read_still_fails_closed) {
    Pack pack({{"Here", 0, small}, {"Next", 1, small}});
    Display d(pack);
    fs::resize_file(pack.path, pack.ends[0]);
    CHECK(d.settle({"Here"}, {"Next"}));
    CHECK(!d.update({"Here", "Next"}, {}));
    CHECK(d.why.find("Next") != std::string::npos);
    CHECK_EQ(d.resident.reads(), 3u);
    CHECK(d.drawn().empty());
}

TEST(level_resident_a_failed_read_promoted_to_demand_retries_once) {
    Pack pack({{"Here", 0, small}, {"Next", 1, small}});
    Display d(pack);
    const auto whole = pack.path.string() + ".whole";
    fs::copy_file(pack.path, whole);
    fs::resize_file(pack.path, pack.ends[0]);
    CHECK(d.update({"Here"}, {"Next"}));
    while (!d.resident.completed()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    fs::rename(whole, pack.path);
    CHECK(d.update({"Here", "Next"}, {}));
    CHECK_EQ(d.resident.reads(), 3u);
    CHECK((d.drawn() == Names{"Here", "Next"}));
}

// The route guess can be wrong or late, for instance when a trigger was missed. What the game
// shows now must always get the memory of what it might show later.
TEST(level_resident_demand_takes_the_place_of_a_prediction) {
    Pack pack({{"Here", 0, small}, {"Guess", 1, small}, {"Real", 1, small}});
    Display d(pack);
    CHECK(d.settle({"Here"}, {"Guess"}));
    CHECK(d.settle({"Here", "Real"}, {"Guess"}));
    CHECK((d.drawn() == Names{"Here", "Real"}));
    // The guess waits until the place is free again, then comes back.
    CHECK(d.settle({"Here"}, {"Guess"}));
    CHECK(d.settle({"Here", "Guess"}, {}));
    CHECK((d.drawn() == Names{"Here", "Guess"}));
    // A level that the game hides, but keeps loaded, is no better than a guess.
    CHECK(d.settle({"Real"}, {"Guess"}));
    CHECK(d.drawn() == Names{"Real"});
}

// Two visible levels can have the same planned ranges after a missed trigger. A guess
// waits, but a demand may take the unused slot without moving the first level.
TEST(level_resident_demand_uses_a_free_slot_until_release) {
    Pack pack({{"Here", 0, small}, {"Detour", 0, small}, {"Next", 1, small}});
    Display d(pack);
    CHECK(d.settle({"Here"}, {"Detour"}));
    CHECK_EQ(d.resident.reads(), 1u);
    const auto* here = d.resident.visible().at(0);
    if (!d.settle({"Here", "Detour"}, {})) { CHECK(false); return; }
    CHECK_EQ(d.resident.reads(), 2u);
    CHECK(here == d.resident.visible().at(0));
    CHECK((d.drawn() == Names{"Here", "Detour"}));
    const auto& pools = d.resident.pools();
    CHECK_EQ(pools.used(Vertex), 2u * small);
    CHECK_EQ(pools.used(Index), 12u);
    // Two places for three levels: the game goes on with what there is, and the third comes with the first free place.
    CHECK(d.settle({"Here", "Detour", "Next"}, {}));
    CHECK((d.drawn() == Names{"Here", "Detour"}));
    CHECK(d.resident.no_room() == "Next");
    CHECK(d.settle({"Here", "Next"}, {}));
    CHECK((d.drawn() == Names{"Here", "Next"}));
    CHECK(d.resident.no_room().empty());
    d.resident.clear([] {});
    for (unsigned pool = 0; pool < PoolCount; ++pool) CHECK_EQ(pools.used(pool), 0u);
    CHECK(d.settle({"Here", "Next"}, {}));
    CHECK_EQ(d.resident.reads(), 5u);
}

// A publication waits for the GPU and binds every material again. Music has no material.
TEST(level_resident_a_level_without_scenery_publishes_nothing) {
    Pack pack({{"Here", 0, small}, {"Music", 0, 0}});
    Display d(pack);
    CHECK(d.settle({"Here"}, {}));
    const auto generation = d.resident.generation(), fences = d.fences;
    CHECK(d.settle({"Here", "Music"}, {}));
    CHECK_EQ(d.resident.gate().entries().size(), 2u);
    CHECK(d.drawn() == Names{"Here"});
    CHECK(d.settle({"Here"}, {}));
    CHECK_EQ(d.resident.gate().entries().size(), 1u);
    CHECK(d.drawn() == Names{"Here"});
    CHECK_EQ(d.resident.generation(), generation);
    CHECK_EQ(d.fences, fences);
}

// Kismet moves levels one after another. A level that is hidden, or one without scenery, needs no
// read: the bytes already in flight must not start again from the first byte.
TEST(level_resident_a_change_without_a_read_keeps_the_prediction) {
    Pack pack({{"Here", 0, small}, {"Script", 0, 0}, {"Next", 1, large}});
    Display d(pack);
    CHECK(d.settle({"Here"}, {}));
    CHECK(d.update({"Here"}, {"Next"}));
    CHECK(d.update({"Here", "Script"}, {"Next"}));
    CHECK(d.update({"Script"}, {"Here", "Next"}));
    CHECK(d.update({"Here"}, {"Next"}));
    CHECK(d.settle({"Here"}, {"Next"}));
    CHECK_EQ(d.resident.reads(), 2u);
    CHECK(d.settle({"Here", "Next"}, {}));
    CHECK_EQ(d.resident.reads(), 2u);
}

// reads_after_show: the frame that shows a level starts no read ahead, the second one after it does.
// A read that the game waits for starts at once.
TEST(level_resident_guesses_can_wait_after_a_show) {
    struct Restore { bool was = amr::reads_after_show; ~Restore() { amr::reads_after_show = was; } } restore;
    for (const bool wait : {false, true}) {
        amr::reads_after_show = wait;
        Pack pack({{"Here", 0, small}, {"Next", 1, small}, {"Asked", 2, small}});
        Display d(pack);
        auto gate = d.resident.share_gate();
        CHECK(!d.resident.wait_ended());
        CHECK(d.update({"Here"}, {"Next"}));
        CHECK(d.drawn() == Names{"Here"});
        CHECK_EQ(d.resident.reads(), wait ? 1u : 2u);
        if (!wait) { CHECK(!d.resident.wait_ended()); continue; }
        CHECK(!d.resident.wait_ended());
        CHECK(d.update({"Here"}, {"Next"}));  // another reason to look changes nothing
        CHECK_EQ(d.resident.reads(), 1u);
        CHECK(d.resident.wait_ended());
        CHECK(d.update({"Here"}, {"Next"}));
        CHECK_EQ(d.resident.reads(), 2u);
        CHECK(!d.resident.wait_ended());
        CHECK(d.settle({"Here"}, {"Next"}));
        d.requests = {{"Asked", gate->request("Asked")}};
        CHECK(d.update({"Here", "Next"}, {}));
        CHECK_EQ(d.resident.reads(), 3u);
    }
}
} // namespace
