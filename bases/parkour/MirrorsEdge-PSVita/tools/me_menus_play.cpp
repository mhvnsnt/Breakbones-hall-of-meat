// Walks through the menus of the player's packages as a player does, without a picture: each step presses a button and
// says which scene is on top, what has the focus, whether the game stands still and which command came out.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#ifdef __GLIBC__
#include <malloc.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#endif

#include "automation/menu_hint.h"
#include "core/audio_runtime.h"
#include "core/kismet.h"
#include "core/me_films.h"
#include "core/me_sp01.h"
#include "core/me_language.h"
#include "core/me_title.h"
#include "core/player.h"
#include "core/me_campaign.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/loading_words.h"
#include "core/ui/widget_objects.h"
#include "host/ui_picture.h"
#include "vita/me_menu_start.h"
#include "vita/me_ui_gxm.h"
#include "me_settings_effects.h"

namespace {
using namespace amr;

const struct { const char* name; uint32_t bit; } kButtons[] = {
    {"cross", MeMenuPad::Cross}, {"circle", MeMenuPad::Circle}, {"square", MeMenuPad::Square}, {"triangle", MeMenuPad::Triangle},
    {"up", MeMenuPad::Up}, {"down", MeMenuPad::Down}, {"left", MeMenuPad::Left}, {"right", MeMenuPad::Right},
    {"l", MeMenuPad::L}, {"r", MeMenuPad::R}, {"start", MeMenuPad::Start}, {"select", MeMenuPad::Select}};

std::string text(World& w, Object* o, const char* name) {
    const auto value = apt::property(o, name);
    return value.data && value.property->pk == PropKind::Str ? str_get(value.array()) : "";
}

void say(MeMenus& menus, World& w, const std::string& step) {
    auto& r = menus.runtime();
    std::string line = step + "\t";
    const auto scenes = apt::property(r.client, "ActiveScenes").array();
    Object* top = nullptr;
    for (int32_t i = 0; i < scenes.num; ++i) {
        top = static_cast<Object**>(scenes.data)[i];
        line += (i ? ">" : "") + names().str(w.get_name(top, "SceneTag"));
    }
    auto* focus = top ? r.focused(top) : nullptr;
    line += "\t" + (focus ? names().str(focus->name) : std::string("-"));
    line += menus.paused() ? "\tpaused" : "\truns";
    if (auto* player = w.local_player(); player && player->controller())
        if (auto* pawn = w.get_object(player->controller(), "Pawn")) {
            const auto at = w.get_vec(pawn, "Location");
            char text[96];
            std::snprintf(text, sizeof text, "\tat %.0f %.0f %.0f health %d", double(at.x), double(at.y), double(at.z),
                          int(apt::property(pawn, "Health").as<int32_t>(PropKind::Int)));
            line += text;
        }
    std::cout << line << '\n';
    for (const auto& note : menus.take_notes()) std::cout << "note\t" << note << '\n';
    if (menus.take_plain_pause()) std::cout << "plain pause\t\n";
}

// An event of the scripts, without parameters: event:pawn:Suicide, event:game:RestartFromLastCheckpoint.
void call(World& w, const std::string& who, const std::string& event) {
    auto* player = w.local_player();
    auto* controller = player ? player->controller() : nullptr;
    auto* object = who == "game" ? w.get_object(w.world_info(), "Game") : who == "pawn" ? w.get_object(controller, "Pawn") : controller;
    if (!object || !w.event(object, event.c_str())) std::cout << "no event\t" << who << '\t' << event << '\n';
}

// The hidden bags that the profile of the player holds, by their numbers, as the scripts answer.
void bags(World& w) {
    auto* player = w.local_player();
    Object* profile = nullptr;
    const auto result = [](Function* f, const uint8_t* parms, auto& out) {
        if (auto* p = f->return_prop) std::memcpy(&out, parms + p->offset, sizeof out);
    };
    if (player) w.event_parms(player->controller(), "GetProfileSettings", [](Function*, uint8_t*) {}, [&](Function* f, const uint8_t* p) { result(f, p, profile); });
    std::cout << "bags\t" << (profile ? "" : "no profile");
    for (int32_t i = 0; profile && i < 32; ++i) {
        uint32_t found = 0;
        w.event_parms(profile, "IsHiddenBagFound", [&](Function* f, uint8_t* parms) {
            if (auto* p = f->find_prop(names().make("BagIndex"))) std::memcpy(parms + p->offset, &i, sizeof i);
        }, [&](Function* f, const uint8_t* p) { result(f, p, found); });
        if (found) std::cout << i << ' ';
    }
    std::cout << '\n';
}

// The objects of the classes with this word in their name, and what refers to them in a sequence.
void list(World& w, const std::string& word) {
    for (const auto* o : w.linker().objects()) {
        if (!o || !o->cls || o->path().find("Default__") != std::string::npos) continue;
        const auto type = names().str(o->cls->name);
        if (type.find(word) == std::string::npos) continue;
        std::cout << "object\t" << type << '\t' << o->path();
        for (const auto* property : o->cls->all_props) {
            const auto name = names().str(property->name);
            const auto value = apt::property(const_cast<Object*>(o), name.c_str());
            if (!value.data) continue;
            if (value.property->pk == PropKind::Object && value.object()) std::cout << '\t' << name << '=' << value.object()->path();
            if (value.property->pk == PropKind::Bool && value.flag()) std::cout << '\t' << name;
            if (value.property->pk == PropKind::Int) std::cout << '\t' << name << '=' << value.as<int32_t>(PropKind::Int);
            if (value.property->pk == PropKind::Array && prop_inner(value.property)->pk == PropKind::Int) {
                std::cout << '\t' << name << "=[";
                for (int32_t i = 0; i < value.array().num; ++i) std::cout << (i ? " " : "") << value.element(i).as<int32_t>(PropKind::Int);
                std::cout << ']';
            }
            if (value.property->pk == PropKind::Str) std::cout << "\t" << name << "=\"" << str_get(value.array()) << "\"";
            if (value.property->pk == PropKind::Name) std::cout << '\t' << name << '=' << names().str(value.as<Name>(PropKind::Name));
        }
        std::cout << '\n';
    }
}

int problems(MeRuntime& rt, World& w) {
    for (const auto& line : rt.vm->log()) std::cout << "log\t" << line << '\n';
    for (const auto& name : rt.vm->missing_natives()) std::cout << "missing\t" << name << '\n';
    for (const auto& item : w.event_errors()) std::cout << "error\t" << item.first << '\t' << item.second << '\n';
    return int(rt.vm->missing_natives().size() + w.event_errors().size());
}

const char* go_name(MeMenuOrder::Go go) {
    static const char* const text[] = {"none", "play", "main menu", "quit", "unknown", "absent"};
    return text[int(go)];
}
}  // namespace

// The words of a load over a page of one grey (ME_GROUND, 0..1), as the console draws them from the pack ME_PICTURES.
void picture_of(const LoadingWords& over, const std::string& file) {
    const char *from = std::getenv("ME_PICTURES"), *language = std::getenv("ME_LANGUAGE"), *shade = std::getenv("ME_GROUND");
    ui::PicturePack pack;
    ScreenInk ink;
    std::string why = "no ME_PICTURES";
    if (language) pack.set_language(language);
    if (!from || !pack.open(from, &why) || !ink.make(over, pack, 960, 544, &why)) return void(std::cout << "ink\t" << why << '\n');
    const uint32_t ground = shade ? uint32_t(std::atof(shade) * 255.) : 255u;
    std::vector<uint32_t> screen(960 * 544, 0xff000000u | ground * 0x010101u);
    ink.draw(screen.data(), 960);
    std::cout << "ink\t" << ink.memory() << " bytes\n";
    std::FILE* out = std::fopen(file.c_str(), "wb");
    if (!out) return;
    std::fprintf(out, "P6\n960 544\n255\n");
    for (const uint32_t p : screen) std::fwrite(&p, 1, 3, out);
    std::fclose(out);
}

// What the open scenes hold in video memory on the console, with the pack ME_PICTURES of me_cook_menus.
void memory(MeMenus& menus) {
    const char* pack = std::getenv("ME_PICTURES");
    const char* language = std::getenv("ME_LANGUAGE");
    ui::DrawList list;
    menus.runtime().draw(list);
    vita::MeUiGxm gxm;
    if (language) gxm.set_language(language);
    if (!pack || !gxm.init(pack)) return void(std::cout << "memory\tno pack " << gxm.error() << '\n');
    gxm.stage(list, {});
    gxm.flush();
    size_t letters = 0, pages = 0, all = 0, missing = 0, strangers = 0;
    for (const auto& p : gxm.loaded()) {
        if (p.source < 0) {
            ++missing;
            continue;
        }
        const auto bytes = gxm.pack()[size_t(p.source)].bytes;
        all += bytes;
        if (std::string(gxm.pack().name(size_t(p.source))).find("UI_Fonts_Final.") != std::string::npos) {
            letters += bytes, ++pages;
            // TdGame holds western letters under the same names: a language with its own must not show them.
            strangers += !p.texture->package || p.texture->package->name() != "UI_Fonts_Final";
        }
    }
    std::cout << "memory\tletters " << letters << " in " << pages << " pages\tall " << all << "\theld " << gxm.counts().video_bytes
              << "\twithout picture " << missing << "\tof another package " << strangers << '\n';
}

// The scenes that are open, over a grey ground. ME_GAME is the folder of the PC game, for the textures.
void picture(MeMenus& menus, const std::string& file) {
    auto& r = menus.runtime();
    ui::DrawList list;
    r.draw(list);
    const char* game = std::getenv("ME_GAME");
    if (std::getenv("ME_QUADS"))
        for (const auto& q : list.quads)
            std::cout << "quad\t" << (q.texture ? q.texture->path() : "") << '\t' << q.x[0] << ' ' << q.y[0] << ' ' << q.x[2] << ' ' << q.y[2]
                      << '\t' << q.color[0] << ' ' << q.color[1] << ' ' << q.color[2] << ' ' << q.color[3] << '\t' << q.column << '\n';
    std::cout << "picture\t" << file << '\t' << list.quads.size() << " quads, pale " << ui::background_pale(r) << '\n';
    const auto* size = r.viewport();
    if (!write_ui_picture(list, 1.f, int(size[0]), int(size[1]), game ? game : "", file, &r.world.linker()))
        std::cout << "no picture\n";
}

// Live allocations across the process, excluding pages kept free by the allocator.
void heap() {
#ifdef __GLIBC__
    const auto m = mallinfo2();
    std::cout << "heap\t" << m.uordblks + m.hblkhd << '\n';
#elif defined(__APPLE__)
    malloc_statistics_t stats{};
    malloc_zone_statistics(nullptr, &stats);
    std::cout << "heap\t" << stats.size_in_use << '\n';
#endif
}

// The interface calls the events of the running level by random names, some of them switched off: which ones are told, and
// for whom. By the script of a scene and by the action of a scene, in turn.
void events(ui::Runtime& r, uint32_t seed, int count) {
    auto& w = r.world;
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    std::vector<Object*> all;
    Object *scene = nullptr, *action = nullptr;
    for (auto* o : w.linker().objects()) {
        if (!o || !o->cls || !o->props || o->path().find("Default__") != std::string::npos) continue;
        if (apt::is_a(o, "SeqEvent_RemoteEvent") && !w.get_name(o, "EventName").none()) all.push_back(o);
        if (apt::is_a(o, "UIAction_ActivateLevelEvent") && apt::property(o, "OutputLinks").array().num == 2) action = o;
    }
    const auto open = apt::property(r.client, "ActiveScenes").array();
    if (open.num) scene = static_cast<Object**>(open.data)[0];
    if (all.empty() || !scene || !action) throw std::runtime_error("events: no level, no scene or no action");
    const auto number = [&](Object* o, const char* name) {
        return reinterpret_cast<int32_t*>(const_cast<uint8_t*>(apt::property(o, name).data));
    };
    auto* player = w.get_object(r.impl().player, "Actor");
    for (int n = 0; n < count; ++n) {
        std::cout << "events";
        for (auto* o : all) {
            w.set_bool(o, "bEnabled", dice(4) != 0);
            w.set_bool(o, "bPlayerOnly", false);
            *number(o, "TriggerCount") = *number(o, "MaxTriggerCount") = 0;
            w.set_object(o, "Instigator", nullptr);
            std::cout << '\t' << names().str(w.get_name(o, "EventName")) << ' ' << w.get_bool(o, "bEnabled");
        }
        const Name name = dice(8) ? w.get_name(all[dice(uint32_t(all.size()))], "EventName") : names().make("NobodyHearsThis");
        const bool by_action = n & 1;
        std::cout << "\nraise\t" << (by_action ? "action" : "scene") << '\t' << names().str(name) << '\n';
        int answer = -1;
        if (by_action) {
            w.set_name(action, "EventName", name);
            const auto links = apt::property(action, "OutputLinks");
            const auto impulse = [&](int i) { return links.element(i).field("bHasImpulse"); };
            for (int i = 0; i < 2; ++i) bool_set(impulse(i).property, const_cast<uint8_t*>(impulse(i).data), false);
            ui::action_ops(r, action).activated(r, action);
            answer = impulse(0).flag() + 2 * impulse(1).flag();
        } else {
            w.event_parms(scene, "ActivateLevelEvent", [&](Function* fn, uint8_t* parms) {
                std::memcpy(parms + fn->own_props[0]->offset, &name, sizeof name);
            }, [&](Function* fn, const uint8_t* parms) { answer = bool_get(fn->return_prop, parms + fn->return_prop->offset); });
        }
        std::cout << "raised\t" << answer;
        for (size_t i = 0; i < all.size(); ++i)
            for (int k = 0; k < *number(all[i], "TriggerCount"); ++k)
                std::cout << '\t' << i << ' ' << (w.get_object(all[i], "Instigator") == player && player ? "player" : "nobody");
        std::cout << '\n';
    }
}

// The voices of a language as the console opens them, with the captions of that language: how many of each, and one line.
void voices(MeTitle& title, const std::string& root, MeHudLanguage language) {
    const std::string dir = me_voice_dir(root + "/audio", language), code = me_language_code(language);
    std::cout << "voices\t" << (dir.empty() ? "none" : dir.substr(dir.find_last_of('/') + 1));
    AudioRuntimeOptions options;
    options.asset_dir = dir;
    options.captions = me_captions_path(dir, code);
    AudioRuntime audio(title.runtime().linker, title.world(), *title.runtime().vm);
    std::string error;
    const bool ready = !dir.empty() && audio.initialize(options, &error);
    AudioCaptions captions;
    if (!captions.load(options.captions)) captions.load(dir + "/audio.vst");
    std::cout << '\t' << (ready ? "ready" : "not ready") << '\t' << audio.stats().assets << '\t' << captions.language() << '\t';
    if (captions.size())
        for (uint32_t i = 0; i < captions.at(0).count(); ++i) std::cout << captions.at(0).text(i) << ' ';
    std::cout << '\n';
}

// Steps: a button, a number of frames to wait, memory, camera, heap, made, bags, room:<bytes>, picture:<file.ppm>, list:<word of a class
// name>, last, which gives this level the place of the last chapter, looks:<parameter>, credits,
// seen:<frames>, scene:<path>, event:<game, pawn, player>:<name>, to:<widget>, which goes down until that one has the focus, playable, which goes to
// words:<film>:<map>[:<picture>], the texts of a load over white,
// where the pad rules, effects, which reads what the options have done to a chapter, or save, which reads where profile.sav goes on.
int main(int argc, char** argv) try {
    if (argc < 5) {
        std::cerr << "usage: me_menus_play title <data> <save> <folder:folder...> [step...]\n"
                     "       me_menus_play start <card> <save> <folder:folder...> <language of the console> [step...]\n"
                     "       me_menus_play story <data> <save> <stage> <folder:folder...> <options> [step...]\n"
                     "       me_menus_play whole <menu packages> <save> <stage> <folder:folder...> [step...]\n"
                     "       me_menus_play training <data> <save> <collision> <folder:folder...> <options> [step...]\n";
        return 2;
    }
    std::cout << std::unitbuf;
    const std::string mode = argv[1], data = argv[2], save = argv[3];
    // The console reads the chapters on the card before the title opens. On the host use
    // the table from me_chapter_table.py so Continue can resolve a late save too.
    if (const char* path = std::getenv("ME_CHAPTER_TABLE")) {
        std::ifstream table(path);
        if (!table || table.peek() == EOF) throw std::runtime_error(std::string("cannot read chapter table: ") + path);
        for (const auto& id : campaign::add_chapters(table)) throw std::runtime_error("chapter table mismatch: " + id);
    }
    std::string error;
    MeProfile profile = default_me_profile();
    load_me_profile(save, profile, error);
    vita::read_menu_settings(profile, save);
    // ME_SAVE=<chapter>:<checkpoint>: a game that was left there.
    if (const char* given = std::getenv("ME_SAVE")) {
        const std::string place = given;
        const auto at = place.find(':');
        if (at == std::string::npos || !me_chapter_for_id(place.substr(0, at), profile.current_chapter)) throw std::runtime_error("ME_SAVE");
        profile.last_checkpoint_name = place.substr(at + 1);
    }
    MeMenuPad pad;
    std::function<void()> effects, playable;
    const auto goes_on = [&] {
        MeProfile file = default_me_profile();
        load_me_profile(save, file, error);
        std::cout << "save\t" << me_chapter_id(file.current_chapter) << '\t' << file.last_checkpoint_name << '\n';
    };
    int next = 0;  // the first step that nobody did yet
    const char* asked = std::getenv("ME_LANGUAGE");
    std::string language = asked ? asked : "FRA";
    MeLanguageStart start{};
    if (mode == "start") {
        if (argc < 6) throw std::runtime_error("too few words");
        start = me_language_start(data, profile.chosen_language, std::atoi(argv[5]));
        language = me_language_code(start.language);
    }
    // ME_FILMS=<folder of tools/me_cook_films.py>: the films, by their length alone.
    std::unique_ptr<MeFilms> films;
    if (const char* folder = std::getenv("ME_FILMS")) {
        films = std::make_unique<MeFilms>(folder, language);
        films->log = [](const std::string& line) { std::cout << "log\t" << line << '\n'; };
    }
    me_films = films.get();
    std::string shown;
    double film_seconds = 0.;
    const auto film_news = [&](const char* how) {
        const std::string now = films && films->film() ? films->film()->name : "";
        if (now != shown && !shown.empty()) std::cout << "film\t" << shown << '\t' << how << '\t' << std::lround(film_seconds) << '\n';
        if (now != shown && !now.empty()) std::cout << "film\t" << now << "\tstarts\n", film_seconds = 0.;
        shown = now;
        film_seconds += pad.dt;
    };
    const auto cut = [](const std::string& list) {
        std::vector<std::string> out;
        std::istringstream in(list);
        for (std::string one; std::getline(in, one, ':');) out.push_back(one);
        return out;
    };
    const auto play = [&](MeMenus& menus, World& w, const std::function<MeMenuOrder()>& next_frame) {
        if (std::getenv("ME_VITA_VIEW")) menus.runtime().resize(960.f, 544.f);
        else menus.runtime().resize(1280.f, 720.f);
        say(menus, w, "start");
        if (auto* audio = std::getenv("ME_SOUND") ? audio_instance() : nullptr)
            audio->set_voice_observer([](const AudioMixer::Event& e) {
                using Kind = AudioMixer::Event::Kind;
                if (e.leaf < 0 || e.kind == Kind::Start)
                    std::cout << "sound\t" << (e.kind == Kind::Start ? "starts" : e.kind == Kind::Finish ? "ends" : "stops") << '\t' << e.instance << '\t' << e.cue << '\n';
            });
        if (auto* audio = audio_instance())
            audio->on_group_volume = [](const std::string& group, float gain) { std::cout << "volume\t" << group << '\t' << gain << '\n'; };
        const auto frame = [&] {
            const auto wanted = next_frame();
            menus.give_back();
            return wanted;
        };
        HintReader reader;
        size_t told = 0;
        while (next < argc) {
            const std::string step = argv[next++];
            if (step.rfind("wav:", 0) == 0) {  // wav:<file>: all that was heard since the start of this place
                auto* audio = audio_instance();
                if (!audio || !audio->write_wav(step.substr(4))) throw std::runtime_error("no sound for " + step);
                continue;
            }
            if (step == "sound") {
                const auto* audio = audio_instance();
                if (!audio) throw std::runtime_error("no sound");
                const auto& s = audio->stats();
                std::cout << "mixer\t" << (audio->ready() ? "ready" : "not ready: " + audio->error()) << "\theld " << s.encoded_bytes << "\terrors " << s.errors << '\n';
                continue;
            }
            if (step == "memory") {
                memory(menus);
                continue;
            }
            if (step.rfind("picture:", 0) == 0) {
                picture(menus, step.substr(8));
                continue;
            }
            if (step.rfind("drawn:", 0) == 0) {  // drawn:<texture>: where the open scenes show it, corner after corner
                ui::DrawList all;
                menus.runtime().draw(all);
                for (const auto& q : all.quads)
                    if (q.texture && names().str(q.texture->name) == step.substr(6)) {
                        std::cout << "drawn\t" << int(q.opacity) << '\t' << q.color[2];
                        for (int i = 0; i < 4; ++i) std::cout << '\t' << q.x[i] << '\t' << q.y[i];
                        std::cout << '\n';
                    }
                continue;
            }
            if (step.rfind("list:", 0) == 0) {
                list(w, step.substr(5));
                continue;
            }
            if (step == "camera") {  // where the player looks from: place, yaw, pitch, roll, field of view
                PlayerCameraPOV view;
                if (auto* player = w.local_player(); player && player->camera_pov(&view))
                    std::cout << "camera\t" << view.location.x << ' ' << view.location.y << ' ' << view.location.z << ' ' << view.rotation.yaw << ' '
                              << view.rotation.pitch << ' ' << view.rotation.roll << ' ' << view.fov << '\n';
                continue;
            }
            if (step == "save") {
                goes_on();
                continue;
            }
            if (step == "effects" && effects) {
                effects();
                continue;
            }
            if (step == "playable" && playable) {
                playable();
                say(menus, w, step);
                continue;
            }
            if (step.rfind("to:", 0) == 0) {
                const auto there = [&] {
                    const auto scenes = apt::property(menus.runtime().client, "ActiveScenes").array();
                    auto* top = scenes.num ? static_cast<Object**>(scenes.data)[scenes.num - 1] : nullptr;
                    auto* focus = top ? menus.runtime().focused(top) : nullptr;
                    return focus && names().str(focus->name) == step.substr(3);
                };
                for (int tries = 0; tries < 20 && !there(); ++tries) {
                    pad.buttons = MeMenuPad::Down;
                    frame();
                    pad.buttons = 0;
                    frame(), frame();
                }
                say(menus, w, step);
                if (!there()) throw std::runtime_error("no focus on " + step.substr(3));
                continue;
            }
            if (step.rfind("event:", 0) == 0) {
                const auto at = step.find(':', 6);
                call(w, step.substr(6, at - 6), step.substr(at + 1));
                say(menus, w, step);
                continue;
            }
            if (step == "made") {  // what the scripts made since the last time and is still there, by class and owner
                static std::map<std::string, int> before;
                std::map<std::string, int> now;
                menus.runtime().vm.for_each_created([&](Object& o) { ++now[names().str(o.cls->name) + " " + std::to_string(o.props_size) + " of " + (o.outer && o.outer->cls ? names().str(o.outer->cls->name) : "-")]; });
                for (const auto& row : now)
                    if (row.second != before[row.first]) std::cout << "made\t" << row.first << '\t' << row.second - before[row.first] << '\n';
                before = std::move(now);
                std::cout << "log lines\t" << menus.runtime().vm.log().size() << '\n';
                continue;
            }
            if (step == "last") {  // this level takes the place of the last chapter in the list of the game's maps
                Object *here = nullptr, *there = nullptr;
                menus.runtime().vm.for_each_created([&](Object& row) {
                    if (!row.cls || names().str(row.cls->name) != "UIDataProvider_TdMaps") return;
                    const auto file = NameTable::lower(ui::get_text(&row, "Filename"));
                    if (file == "edge_p") here = &row;
                    if (file == "scraper_p") there = &row;
                });
                if (!here || !there) throw std::runtime_error("no list of the maps");
                ui::set_text(here, "Filename", "Scraper_p");
                ui::set_text(there, "Filename", "Edge_p");
                continue;
            }
            if (step == "credits") {  // how far the names have gone: the first block that is shown, of how many, seconds, colour
                for (const auto scenes = apt::property(menus.runtime().client, "ActiveScenes").array(); auto* scene : {scenes.num ? static_cast<Object**>(scenes.data)[scenes.num - 1] : nullptr})
                    if (scene && apt::is_a(scene, "TdUIScene_TdCredits")) {
                        const auto* color = reinterpret_cast<const float*>(apt::property(scene, "CurrentCreditsTextColor").data);
                        std::cout << "credits\t" << apt::property(scene, "BlockWindowOffset").as<int32_t>(PropKind::Int) << '\t'
                                  << apt::property(scene, "NumBlocks").as<int32_t>(PropKind::Int) << '\t' << w.get_float(scene, "ScrollSpeed") << '\t' << color[0]
                                  << ' ' << color[1] << ' ' << color[2] << ' ' << color[3] << '\t' << pad.dt << '\n';
                    }
                continue;
            }
            if (step.rfind("scene:", 0) == 0) {  // scene:<path>: as the operation of a level opens it
                auto* source = w.linker().find(step.substr(6));
                Object* scene = nullptr;
                if (!source || !menus.runtime().open(source, 0, &scene) || !scene) throw std::runtime_error("not open: " + step.substr(6));
                say(menus, w, step);
                continue;
            }
            if (step.rfind("words:", 0) == 0) {  // words:<film>:<map>[:<picture>]: what the script writes over that film, drawn from ME_PICTURES
                const auto words = cut(step);
                if (words.size() > 3) menus.runtime().resize(960.f, 544.f);  // the screen of the picture
                const auto over = ui::loading_words(menus.runtime(), words.at(1), words.size() > 2 ? words[2] : "");
                std::map<std::pair<int, std::string>, int> rows;
                for (const auto& c : over.letters) ++rows[{int(c.y), over.pages[c.page]}];
                std::cout << step << '\t' << over.letters.size() << " letters\n";
                for (const auto& row : rows) std::cout << "row\t" << row.first.first << '\t' << row.second << '\t' << row.first.second << '\n';
                if (words.size() > 3) picture_of(over, words[3]);
                continue;
            }
            if (step.rfind("looks:", 0) == 0) {  // looks:<parameter>: what the scripts gave to the materials of the map that have it
                for (auto* o : w.linker().objects()) {
                    if (!o || !o->cls || names().str(o->cls->name) != "MaterialInstanceConstant") continue;
                    const float value = w.vm().me_state->material_params.get(MeMaterialParams::key(o->path(), step.substr(6)), -1.f);
                    if (value >= 0.f) std::cout << "look\t" << o->path() << '\t' << value << '\n';
                }
                continue;
            }
            if (step == "heap") {
                heap();
                continue;
            }
            if (step.rfind("room:", 0) == 0) {  // the free bytes that the pages find
                static size_t room;
                room = size_t(std::atoll(step.c_str() + 5));
                me_menu_room = [] { return room; };
                continue;
            }
            if (step == "bags") {
                bags(w);
                continue;
            }
            if (step == "kismet") {  // what the level's script did since the last time this was asked
                auto* graph = w.kismet();
                const auto& lines = graph->trace_lines();
                for (size_t i = graph->trace_enabled() ? told : lines.size(); i < lines.size(); ++i) std::cout << "kismet\t" << lines[i].second << '\n';
                told = lines.size();
                graph->set_trace(true);
                continue;
            }
            if (step == "levels") {  // the levels that somebody waits for
                if (auto* stream = streaming_instance())
                    for (const auto& level : stream->state().levels()) {
                        const bool load = stream->state().wants_loaded(level.name), show = stream->state().wants_visible(level.name);
                        if (level.failed || level.pending || (load && !level.loaded) || (show && !level.visible))
                            std::cout << "level\t" << level.name << "\tfailed " << level.failed << " pending " << level.pending << " wanted " << load
                                      << show << " there " << level.loaded << level.visible << '\n';
                    }
                continue;
            }
            if (step.rfind("flag:", 0) == 0) {  // flag:bDisableLoadFromLastCheckpoint, of the player's controller
                auto* player = w.local_player();
                std::cout << step << '\t' << int(player && w.get_bool(player->controller(), step.substr(5).c_str())) << '\n';
                continue;
            }
            if (step.rfind("disk:", 0) == 0) {  // disk:<EDiskAccessType>: the sign that the disk is at work, by the script of the display
                auto* hud = w.get_object(w.local_player()->controller(), "myHUD");
                const uint8_t kind = uint8_t(std::atoi(step.c_str() + 5));
                w.event_parms(hud, "NotifyDiskAccess", [&](Function* fn, uint8_t* parms) {
                    const int32_t yes = 1;
                    std::memcpy(parms + fn->own_props[0]->offset, &yes, sizeof yes);
                    parms[fn->own_props[1]->offset] = kind;
                }, [](Function*, const uint8_t*) {});
                auto& r = menus.runtime();
                auto* sign = w.get_object(w.get_object(r.client, "DiskAccessScene"), "IndicatorWidget");
                auto* label = w.get_object(sign, "IndicatorLabel");
                std::cout << "sign\t'" << ui::text_of(r, w.get_object(label, "StringRenderComponent"), false) << '\n';
                continue;
            }
            if (step.rfind("reach:", 0) == 0) {  // reach:<checkpoint>: the operation of the level that says so gets its impulse
                bool found = false;
                for (auto* op : w.linker().objects())
                    if (step == "reach:?" && op && op->cls && names().str(op->cls->name) == "SeqAct_TdCheckpoint" && op->path().find("Default__") == std::string::npos)
                        for (auto* target : w.kismet()->linked_object_values(op, "Checkpoint"))
                            std::cout << "point\t" << op->path() << '\t' << ui::get_text(target, "CheckpointName") << "\tskip " << w.get_bool(op, "skipSaveToDisk") << '\n';
                if (step == "reach:?") continue;
                for (auto* op : w.linker().objects()) {
                    if (found || !op || !op->cls || names().str(op->cls->name) != "SeqAct_TdCheckpoint" || op->path().find("Default__") != std::string::npos) continue;
                    for (auto* target : w.kismet()->linked_object_values(op, "Checkpoint"))
                        if (target && ui::get_text(target, "CheckpointName") == step.substr(6)) found = true;
                    if (!found) continue;
                    std::cout << "reach\t" << op->path() << "\tskip " << w.get_bool(op, "skipSaveToDisk") << '\n';
                    w.kismet()->activate_input(op, 0);
                }
                if (!found) throw std::runtime_error("no operation for " + step);
                continue;
            }
            // op:SeqAct_TdTutorialCompleted: the first operation of this class, or with this name, gets its impulse.
            // op:SeqAct_TdLevelCompleted:<map>:<checkpoint>: with another chapter to go to; without a checkpoint for the title.
            if (step.rfind("op:", 0) == 0) {
                const auto words = cut(step);
                const std::string point = words.size() > 3 ? words[3] : "";
                for (auto* op : w.linker().objects())
                    // only what stands in a level: the class has the same name, and comes first
                    if (op && op->cls && (names().str(op->cls->name) == words.at(1) || names().str(op->name) == words.at(1)) && op->path().find(".TheWorld.") != std::string::npos) {
                        std::cout << "op\t" << op->path() << '\n';
                        if (words.size() >= 3) {  // the runner checks both against its table
                            const_cast<campaign::ChapterSpec*>(campaign::chapter_for_map("Edge_p"))->completion = {words[2], point};
                            ui::set_text(op, "NextLevelName", words[2]);
                            ui::set_text(op, "NextCheckpointName", point);
                        }
                        w.kismet()->activate_input(op, 0);
                        break;
                    }
                continue;
            }
            if (step.rfind("events:", 0) == 0) {  // events:<seed>:<count>, for tools/ui_tree_bench/game.py
                events(menus.runtime(), uint32_t(std::atoi(step.c_str() + 7)), std::atoi(step.substr(step.rfind(':') + 1).c_str()));
                continue;
            }
            const bool seen = step.rfind("seen:", 0) == 0;  // seen:<frames>: drawn too, for what moves only when it is on the screen
            const bool routed = step.rfind("route:", 0) == 0;  // use the automated console player's menu buttons
            int frames = std::atoi(step.c_str() + (seen ? 5 : routed ? 6 : 0));
            MeMenuOrder order;
            for (const auto& button : kButtons)
                if (step == button.name) {
                    pad.buttons = button.bit;
                    order = frame();
                    pad.buttons = 0;
                    frames = 2;
                }
            while (frames-- > 0 && !order) {
                if (routed) pad.buttons = reader.button(menus);
                order = frame(), film_news("ends");
                if (routed) pad.buttons = 0;
                if (ui::DrawList all; seen && !order) menus.runtime().draw(all);
            }
            say(menus, w, step);
            if (order) {
                goes_on();
                std::cout << "order\t" << go_name(order.go) << '\t' << me_chapter_id(order.chapter) << '\t'
                          << order.checkpoint << '\t' << order.options << '\n';
                return order;
            }
        }
        return MeMenuOrder{};
    };
    // The film before a chapter: the steps go on during it.
    const auto opening = [&](const MeMenuOrder& order) {
        if (!films || !order.opening_film || !films->play(films->story_film(order.map), false)) return;
        film_news("");
        while (films->playing()) {
            const std::string step = next < argc ? argv[next] : "";
            const auto* button = std::find_if(std::begin(kButtons), std::end(kButtons), [&](const auto& b) { return step == b.name; });
            if (button != std::end(kButtons)) ++next, films->released(button->bit), film_news("skipped");
            int frames = 1;
            if (const int asked = std::atoi(step.c_str())) frames = asked, ++next;
            for (; frames-- > 0 && films->playing(); film_news("ends")) films->step(pad.dt);
        }
    };
    // ME_SOUND=<folder with the bank of the menus>, ME_VOICES=<folder with the bank of the level>: what plays, and wav:<file>.
    if (const char* menus = std::getenv("ME_SOUND")) {
        const char* voices = std::getenv("ME_VOICES");
        AudioRuntimeOptions options;
        options.asset_dir = voices ? voices : menus;
        options.menus = menus;
        options.capture = true;
        audio_set_options(options);
    }
    int faults = 0;
    // The three places of the program, each with its own machine, as on the console.
    const auto title = [&](const std::string& root, const std::string& folders) {
        MeTitle place(root, cut(folders), language);
        if (films) films->settings(place.runtime().config);
        place.start(&profile, save);
        for (const auto& step : place.steps()) std::cout << "startup\t" << step << '\n';
        const auto order = play(place.menus(), place.world(), [&] { return place.frame(pad); });
        faults += problems(place.runtime(), place.world());
        return order;
    };
    const auto training = [&](const std::string& root, const std::string& collision, const std::string& folders, const std::string& options) {
        me_real_menus = true;
        me_menu_folders = cut(folders);
        MeRuntime rt;
        if (!rt.boot(root, language, [](const std::string& line) { std::cerr << line << '\n'; }, MeRuntime::Use::PrepareWorld))
            throw std::runtime_error("training: no boot");
        MeWorld session(rt);
        if (!session.prepare(collision, error)) throw std::runtime_error(error);
        session.enable_menus(&profile, save, options);
        const auto game = session.start();
        if (!game.error.empty()) throw std::runtime_error(game.error);
        const auto order = play(*session.menus(), session.world, [&] {
            auto& menus = *session.menus();
            menus.keys(pad);
            PadSample sample;
            sample.dt = pad.dt;
            if (!menus.paused()) session.tick_pad(sample);
            else audio_tick(pad.dt, true);
            menus.step(pad.dt);
            return menus.take_order();
        });
        faults += problems(rt, session.world);
        return order;
    };
    const auto story = [&](const std::string& root, const std::string& stage, const std::string& folders, const std::string& options,
                           const std::string& checkpoint) {
        me_real_menus = !std::getenv("ME_NO_MENUS");  // the same level without them, to compare
        const auto levels = sp01::read_levels(stage + "/zone0.levels");
        MeRuntime rt;
        me_menu_folders = cut(folders);
        sp01::boot(rt, root, stage + "/plain", levels, language);
        sp01::Session session(rt);
        session.prepare(levels, stage);
        if (me_real_menus) session.enable_menus(&profile, save, options);
        const auto game = session.start();
        if (!game.error.empty()) throw std::runtime_error(game.error);
        if (!me_real_menus) {
            heap();
            PadSample sample;
            sample.dt = pad.dt;
            for (int i = 0; i < 60; ++i) session.tick(sample);
            heap();
            return MeMenuOrder{};
        }
        if (!checkpoint.empty() && (!session.advance_to_playable_start(error) || !session.resume_checkpoint(checkpoint, error)))
            throw std::runtime_error(error);
        auto& w = session.scene.world;
        playable = [&] {
            if (!session.advance_to_playable_start(error)) throw std::runtime_error("no playable start: " + error);
        };
        effects = [&] { print_settings_effects(session, profile, std::cout); };
        const auto order = play(*session.menus(), w, [&] {
            auto& menus = *session.menus();
            menus.keys(pad);
            PadSample sample;
            sample.dt = pad.dt;
            if (!menus.paused()) session.tick(sample);
            else audio_tick(pad.dt, true);
            menus.step(pad.dt);
            return menus.take_order();
        });
        faults += problems(rt, w);
        effects = playable = nullptr;
        return order;
    };
    if (mode == "start") {  // the start of the console: <card> <save> <folders after those of the card> <language of the console>
        auto folders = start.menus;
        for (const auto& one : cut(argv[4])) folders.push_back(one);
        std::cout << "language\t" << language << '\t' << start.card.size() << '\n';
        setenv("ME_LANGUAGE", language.c_str(), 1);
        MeTitle place(data, folders, language);
        place.start(&profile, save);
        voices(place, data, start.language);
        std::cout << "missing\t" << me_missing_voices(data, "SP00", start.language) << '\n';
        next = 6;
        play(place.menus(), place.world(), [&] { return place.frame(pad); });
        return problems(place.runtime(), place.world()) ? 1 : 0;
    }
    if (mode == "title") {
        next = 5;
        // Bracket any "heap" steps with the process footprint outside MeTitle.
        const bool measure = std::getenv("ME_TITLE_HEAP") != nullptr;
        if (measure) heap();
        title(data, argv[4]);
        if (measure) heap();
        if (ui::data_runtime()) throw std::runtime_error("the menus of the title are still kept");
        return faults ? 1 : 0;
    }
    if (argc < 6) throw std::runtime_error("too few words");
    const std::string stage = argv[4], folders = argv[5];
    if (mode == "whole") {  // from the title on, each order goes where it says, until the steps end
        next = 6;
        MeMenuOrder order;
        order.go = MeMenuOrder::Go::MainMenu;
        while (order && next < argc) {
            const auto now = std::exchange(order, {});
            opening(now);
            if (now.go == MeMenuOrder::Go::MainMenu) order = title(data, folders);
            else if (now.go != MeMenuOrder::Go::Play) break;
            else if (now.chapter == MeChapter::SP00) order = training(stage + "/sp00", stage + "/sp00/collision", folders, now.options);
            else if (now.chapter == MeChapter::SP01) order = story(stage, stage + "/sp01_z0", folders, now.options, now.checkpoint);
            else throw std::runtime_error(std::string("not on the stage: ") + me_chapter_id(now.chapter));
            // The place is gone. Its menus must leave nothing behind: the next skin may lie at the address of the old one.
            if (ui::data_runtime()) std::cerr << "the menus of a place that is gone are still kept\n", ++faults;
        }
        return faults ? 1 : 0;
    }
    if (argc < 7) throw std::runtime_error("too few words");
    next = 7;
    if (mode == "training") training(data, stage, folders, argv[6]);
    else story(data, stage, folders, argv[6], "");
    return faults ? 1 : 0;
} catch (const VmError& error) {
    std::cerr << "VM: " << error.message << '\n';
    return 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
