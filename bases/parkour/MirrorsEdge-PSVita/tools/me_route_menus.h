#pragma once
// ME_ROUTE_PAUSE=N[,N...]: at these ticks the route stops for the memory: what the program holds in play, with the pause open,
// with its options, with each page of them, and in play again. The last one ends the run. ME_ROUTE_MENUS=<folder:folder...>
// are the packages of the real menus; without it only the first number is there, to compare. With them, with or without
// stops, the route closes the windows that the level opens, and says where. "drawn" is a hash of all that a page draws.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef __GLIBC__
#include <malloc.h>
#endif

#include "automation/me_route.h"
#include "automation/menu_hint.h"
#include "core/cache_hash.h"
#include "core/me_campaign.h"
#include "core/me_menus.h"
#include "core/me_save.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include "core/ui/ui.h"
#include "vita/me_sp01_vita.h"

class RouteMenus {
    amr::MeProfile profile = amr::default_me_profile();
    std::vector<int> stops;
    bool over = false;
    amr::HintReader reader;
    bool release = false;

    static void drawn(amr::MeMenus& menus, const std::string& when, int frame) {
        amr::ui::DrawList list;
        menus.runtime().draw(list);
        amr::CacheHash hash;
        for (const auto& q : list.quads) {
            const auto path = q.texture ? q.texture->path() : std::string();
            hash.update(path.data(), path.size());
            hash.update(q.x, sizeof q.x), hash.update(q.y, sizeof q.y), hash.update(q.color, sizeof q.color);
            const float at[4] = {q.u0, q.v0, q.u1, q.v1};
            hash.update(at, sizeof at);
            const int32_t rest[4] = {q.blend, q.column, q.opacity, q.depth};
            hash.update(rest, sizeof rest);
        }
        std::printf("drawn\t%d\t%s\t%zu\t%016llx\n", frame, when.c_str(), list.quads.size(), static_cast<unsigned long long>(hash.digest()));
    }
    static void heap(const char* when, int frame) {
#ifdef __GLIBC__
        const auto m = mallinfo2();
        std::printf("pause\t%d\t%s\t%zu\n", frame, when, size_t(m.uordblks + m.hblkhd));
#endif
    }

public:
    RouteMenus() {
        const char* at = std::getenv("ME_ROUTE_PAUSE");
        std::istringstream ticks(at ? at : "");
        for (std::string one; std::getline(ticks, one, ',');) stops.push_back(std::atoi(one.c_str()));
        const char* folders = std::getenv("ME_ROUTE_MENUS");
        if (!folders) return;
        amr::me_real_menus = true;
        std::istringstream list(folders);
        for (std::string one; std::getline(list, one, ':');) amr::me_menu_folders.push_back(one);
    }
    void enable(amr::vita::Sp01VitaSession& game) {
        if (amr::me_real_menus) game.story().enable_menus(&profile, "", "?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE");
    }
    void enable(amr::MeWorld& training) {
        if (amr::me_real_menus) training.enable_menus(&profile, "", "");
    }
    // A step of the menus. The windows that the level opened are closed as a player does it.
    static void close_windows(amr::MeMenus* menus, int frame) {
        if (menus) {
            menus->step(1.f / 30), menus->give_back();
            for (const auto& note : menus->take_notes()) std::printf("note\t%d\t%s\n", frame, note.c_str());
        }
        amr::HintReader reader;
        for (int i = 0; menus && menus->hint_open(); ++i) {  // the game stands still: no tick of the route
            if (!i) std::printf("hint\t%d\tpaused %d\n", frame, int(menus->paused())), drawn(*menus, "hint", frame);
            if (i == 10 * reader.kFrames) throw std::runtime_error("the window of the level does not close");
            amr::MeMenuPad pad;
            pad.buttons = reader.button(*menus);
            menus->keys(pad);
            menus->step(pad.dt);
            menus->give_back();
        }
    }
    // The scripts of the PC have asked for the next chapter: our HUD, which says that a chapter is over, is not there with them.
    bool chapter_over() const { return over; }
    // True when the run is over.
    bool visit(amr::vita::Sp01VitaSession& game, int frame) {
        auto* menus = game.story().menus();
        close_windows(menus, frame);
        if (menus) {
            amr::MeMenuPad pad;
            pad.buttons = reader.button(*menus);
            if (pad.buttons || release) menus->keys(pad);
            release = pad.buttons != 0;
        }
        if (const auto order = menus ? menus->take_order() : amr::MeMenuOrder{}) {
            std::printf("order\t%d\tgo %d map %s checkpoint %s\n", frame, int(order.go), order.map.c_str(), order.checkpoint.c_str());
            over |= amr::vita::chapter_over(game.story().scene.world, order);
        }
        if (std::find(stops.begin(), stops.end(), frame) == stops.end()) return false;
        heap("play", frame);
        if (menus) {
            using Pad = amr::MeMenuPad;
            const auto press = [&](uint32_t button) {
                for (int i = 0; i < 40; ++i) {
                    Pad pad;
                    pad.buttons = i ? 0 : button;
                    menus->keys(pad);
                    menus->step(pad.dt);
                    menus->give_back();
                }
            };
            const auto top = [&] {
                const auto scenes = amr::apt::property(menus->runtime().client, "ActiveScenes").array();
                return scenes.num ? amr::names().str(amr::apt::property(static_cast<amr::Object**>(scenes.data)[scenes.num - 1], "SceneTag")
                                                         .as<amr::Name>(amr::PropKind::Name)) + std::string() : std::string("no scene");
            };
            press(Pad::Start);
            heap(top().c_str(), frame), drawn(*menus, top(), frame);
            if (!menus->paused()) {
                // A film may refuse it. With ME_ROUTE_PAUSE_REFUSED the route says so and goes on.
                if (!std::getenv("ME_ROUTE_PAUSE_REFUSED")) throw std::runtime_error("the pause did not open");
                std::printf("pause\t%d\trefused\t0\n", frame);
                return frame == stops.back();
            }
            press(Pad::Down), press(Pad::Cross);
            heap(top().c_str(), frame), drawn(*menus, top(), frame);
            for (int page = 0; page < 4; ++page) {
                if (page) press(Pad::Down);
                press(Pad::Cross);
                heap(top().c_str(), frame), drawn(*menus, top(), frame);
                press(Pad::Circle);
            }
            press(Pad::Circle), press(Pad::Circle);
            heap(top().c_str(), frame), drawn(*menus, top(), frame);
            if (menus->paused()) throw std::runtime_error("the pause did not close");
            for (const auto& note : menus->take_notes()) std::printf("note\t%s\n", note.c_str());
        }
        return frame == stops.back();
    }
};
