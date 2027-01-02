#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <sys/mman.h>
#include <thread>

#include "core/player.h"
#include "vita/level_resident.h"
#include "vita/me_level_display.h"
#include "vita/me_sp01_vita.h"

namespace amr::vita {

// Run the display half of a replay against the same streaming state. There
// are no queued GPU submissions on the host, so retirement is synchronous.
class HostDisplay {
    struct Memory final : levels::Allocator {
        size_t used = 0;
        bool take(levels::Block& b) override {
            if (b.memory == levels::Memory::Contiguous) {
                if (used + b.reserved() > 26*levels::MiB) return false;
                used += b.reserved();
            }
            // Kernel blocks on the console. Keep them out of the heap that ME_ROUTE_LIMIT counts.
            void* map = mmap(nullptr,b.reserved(),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
            if (map == MAP_FAILED) return false;
            b.base = static_cast<uint8_t*>(map);
            return true;
        }
        void give(levels::Block& b) override {
            if (b.memory == levels::Memory::Contiguous) used -= b.reserved();
            munmap(b.base,b.reserved());
        }
    } memory_;
    LevelDisplay request_;
    const campaign::ChapterSpec* chapter_ = nullptr;
    std::vector<unsigned> textures_;
    std::vector<SceneDraw> draws_;
    std::vector<float> centers_;
    size_t reads_ = 0;
    unsigned left_ = 0;
    std::string missing_;
    unsigned frame_ = 0, lacking_ = 0, held_ = 0;  // frames that drew less than the game showed, in play and behind the loading picture

public:
    levels::Resident resident{memory_};
    SceneData scene;
    SceneLodOptions options;
    Camera camera{};
    bool enabled = false;
    std::function<unsigned(const std::string&)> read_ticks;  // of one level on the console. Empty: the next tick has it
    bool reads() const { return left_ && resident.pending(); }
    const auto& draws() const { return draws_; }

    void open(const std::string& chapter, const std::string& stage) {
        const auto* path = std::getenv("ME_LEVEL_PACK");
        if (!path) return;
        chapter_ = campaign::chapter_for_id(chapter);
        if (!chapter_) throw std::runtime_error("no chapter " + chapter);
        auto& o = options;
        o.enabled = o.index16 = o.index_cdram = true;
        o.cull_pixels = 14;
        o.cull_min_distance = 2500;
        o.camera_pos_epsilon = 12;
        o.camera_ang_epsilon = .01f;
        o.bias = 1.45f;
        std::string why;
        // ME_BANK_CUT="0:12 2:4": pools with so many MiB less than the pack asks for.
        if (const char* cut = std::getenv("ME_BANK_CUT")) {
            unsigned pool, mib;
            for (int n = 0; std::sscanf(cut, "%u:%u%n", &pool, &mib, &n) == 2 && pool < levels::PoolCount; cut += n)
                resident.cut[pool] = uint32_t(mib*levels::MiB);
        }
        if (!resident.open(path, 80*levels::MiB, true, o, [](const char* line) {
                if (!std::strncmp(line, "stream_", 7) && !std::strstr(line, "stream_reader") && !std::strstr(line, "stream_chunk")) std::fprintf(stderr, "%s\n", line);
            }, why)) throw std::runtime_error(why);
        if (!resident.directory().matches(stage, chapter_->persistent, chapter_->zones.size(), why))
            throw std::runtime_error(why);
        enabled = true;
    }

    bool frame(Sp01VitaSession& session, bool commit = true) {
        if (!enabled) return false;
        const int zone = session.target_zone_index();
        const size_t before = resident.generation();
        std::string why;
        // A level arrives once its display is there. A read that began in one tick ends before the
        // next one, or the tick of the arrival would follow the load of this machine.
        resident.held = false;
        while (resident.pending() && !resident.completed()) std::this_thread::sleep_for(std::chrono::microseconds(20));
        if (left_) --left_;
        resident.held = reads();
        if (request_.sample(*chapter_, session, resident) || resident.completed() || resident.reload_due()) {
            if (!resident.update(request_.visible, request_.ahead, [] {}, why, request_.requests)) throw std::runtime_error(why);
            if (before != resident.generation()) resident.assemble(scene, textures_);
            if (commit && zone != session.active_zone_index() &&
                !session.commit_zone_swap(zone, SceneBindingPlan(scene.bindings), why))
                throw std::runtime_error(why);
        }
        if (reads_ != resident.reads()) {
            reads_ = resident.reads();
            left_ = read_ticks && resident.pending() ? read_ticks(resident.reading()) : 0;
        }
        std::string missing;
        for (const auto& name : request_.visible) {
            const auto& all = resident.directory().levels;
            const auto level = std::find_if(all.begin(), all.end(), [&](const auto& l) { return name == l.name; });
            const auto& shown = resident.visible();
            if (level != all.end() && level->vertices.bytes && std::none_of(shown.begin(), shown.end(),
                    [&](const auto* c) { return c->level == unsigned(level-all.begin()); })) missing += " " + name;
        }
        if (!missing.empty()) ++(session.story().world_held() ? held_ : lacking_);
        if (missing != missing_) std::fprintf(stderr, "display frame=%u E%d lacks%s\n", frame_, zone, missing.empty() ? " nothing" : missing.c_str());
        ++frame_;
        missing_ = missing;
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        camera.znear = session.near_clip();
        camera.zfar = 1e6f;
        camera_set_view(camera, view.location, view.rotation, view.fov, 960.f/544);
        resident.select(camera, 960, 960.f/544, 1.45f);
        resident.upload(draws_, centers_);
        return resident.generation() != before;
    }

    // How often the pools were too small, on this run.
    void report() const {
        if (!enabled) return;
        const auto& s = resident.shortages();
        std::fprintf(stderr, "display pools: elsewhere=%u hidden=%u reloaded=%u waited=%u too_big=%u frames that lack a level=%u, held=%u\n",
                    s.elsewhere, s.hidden, s.reloaded, s.waited, s.too_big, lacking_, held_);
    }
};

} // namespace amr::vita
