#include "automation/device_record.h"
#include "automation/me_route.h"
#include "me_census.h"
#include "me_route_events.h"
#include "me_tutorial_run.h"
#include "me_route_jitter.h"
#include "me_route_men.h"
#include "me_host_audio.h"
#include "me_host_display.h"
#include "host/world_state_hash.h"
#include "route_stage.h"
#include "world_dump.h"
#include "me_route_break.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/me_fade.h"
#include "core/test_switch.h"
#include "hull_watch.h"
#include "me_route_heap.h"
#include "me_route_draws.h"
#include "me_route_light.h"
#include "me_route_people.h"
#include "me_route_points.h"
#include "me_route_aircraft.h"
#include "me_route_limit.h"
#include "me_route_menus.h"
#include "particle_cost.h"
#include "me_route_cost.h"
#include "me_route_work.h"
#include "me_console_stream.h"
#include "vita/frame_pipeline.h"
#include "vita/frame_probe.h"
#include "vita/scene_file.h"
#include <fstream>
#include <optional>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <fcntl.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

using namespace amr;
using namespace amr::vita;

// ME_ROUTE_STATE_HASH=N writes beside the table a hash of the LastRenderTime of all actors after each tick, and of
// every property of every object, loaded or made by the game, after each Nth: that one takes 0.2 s. N:FROM:TO takes
// it after each tick of that window too, to name the first tick that differs. The hash of ME_ROUTE_COST covers only the
// place and the physics of the actors.
class StateTable {
    std::unique_ptr<FILE,decltype(&std::fclose)> out{nullptr,std::fclose};
    int every = 1, from = 0, to = -1;
public:
    explicit StateTable(const std::string& table) {
        const char* n = std::getenv("ME_ROUTE_STATE_HASH");
        if (!n) return;
        std::sscanf(n,"%d:%d:%d",&every,&from,&to);
        every = std::max(1,every);
        out.reset(std::fopen((table+".state.tsv").c_str(),"w"));
    }
    void row(World& w, int frame) {
        if (!out) return;
        CacheHash seen;
        for (auto* actor : w.actors()) {
            if (!actor || !actor->props) continue;
            const float time = w.get_float(actor,"LastRenderTime");
            seen.update(&time,sizeof time);
        }
        std::fprintf(out.get(),"%d\t%016llx",frame,static_cast<unsigned long long>(seen.digest()));
        if (frame%every == 0 || (frame >= from && frame <= to)) {
            WorldStateHash state;
            const auto sum = state.world(w);
            std::fprintf(out.get(),"\t%016llx\t%zu\t%zu",static_cast<unsigned long long>(sum),state.made,state.by_path);
        }
        std::fputc('\n',out.get());
    }
};

// ME_ROUTE_WRONG=WHAT:TICK plays a game that is wrong on purpose from the first tick with a living guard after TICK, to
// show that a check sees it: his controller has waited 1 ms more for its first timer (timer), his weapon holds one more
// round (weapon), his controller has him as its enemy (enemy), or it misses that tick (skip).
class WrongGame {
    char what[16] = "";
    int tick = -1;
    Object* skipped = nullptr;
    static int32_t* number(World& w, Object* o, const char* name) {
        const auto* p = o ? w.prop_of(o,name) : nullptr;
        return p && p->pk == PropKind::Int ? reinterpret_cast<int32_t*>(o->props + p->offset) : nullptr;
    }
    static float* first_timer(World& w, Object* actor) {
        auto* list = w.prop_of(actor,"Timers");
        auto* type = list ? prop_struct_type(prop_inner(list)) : nullptr;
        auto* count = type ? type->find_prop(names().make("Count")) : nullptr;
        const auto* items = list ? reinterpret_cast<const ScriptArray*>(actor->props + list->offset) : nullptr;
        return count && items->num ? reinterpret_cast<float*>(static_cast<uint8_t*>(items->data) + count->offset) : nullptr;
    }
    static Object* guard(World& w, bool timer) {
        const auto* type = w.linker().find_class("TdGame.TdAIController");
        for (auto* a : w.actors()) {
            if (!type || !a || a->id || !a->props || !a->is_a(type) || !w.is_live(a)) continue;
            auto* pawn = w.get_object(a,"Pawn");
            const auto* health = pawn && w.is_live(pawn) ? number(w,pawn,"Health") : nullptr;
            if (!health || *health <= 0 || !number(w,w.get_object(pawn,"Weapon"),"AmmoCount")) continue;
            if (w.bot_in_setup(pawn)) continue;  // his controller does not tick yet, so a missed tick would change nothing
            if (!timer || first_timer(w,a)) return a;
        }
        return nullptr;
    }
    bool is(const char* name) const { return !std::strcmp(what,name); }
public:
    WrongGame() {
        const char* asked = std::getenv("ME_ROUTE_WRONG");
        if (asked && (std::sscanf(asked,"%15[a-z]:%d",what,&tick) != 2 || !(is("timer") || is("weapon") || is("enemy") || is("skip"))))
            throw std::runtime_error("ME_ROUTE_WRONG is timer, weapon, enemy or skip, then :TICK");
    }
    void before(World& w, int frame) {
        if (tick < 0 || frame < tick || !is("skip")) return;
        if (!(skipped = guard(w,true))) return;
        w.set_bool(skipped,"bStatic",true);  // the engine ticks no static actor
        if (!w.get_bool(skipped,"bStatic")) throw std::runtime_error("ME_ROUTE_WRONG: his tick cannot be stopped");
    }
    void after(World& w, int frame) {
        if (tick < 0 || frame < tick) return;
        auto* a = is("skip") ? skipped : guard(w,is("timer"));
        if (!a) return;
        auto* pawn = w.get_object(a,"Pawn");
        if (is("skip")) w.set_bool(a,"bStatic",false);
        else if (is("timer")) *first_timer(w,a) += 0.001f;
        else if (is("weapon")) ++*number(w,w.get_object(pawn,"Weapon"),"AmmoCount");
        else w.set_object(a,"Enemy",pawn);
        std::fprintf(stderr,"wrong on purpose: %s of %s at tick %d\n",what,a->path().c_str(),frame);
        tick = -1;
    }
};

// ME_SKIN_HASH=1 writes a hash of all skinned vertices of each frame beside the
// table. ME_SKIN_THREAD=1 skins as the console does, on a second thread during
// the next tick, and starts late on some frames: the file must stay the same.
// Skin for the memory table without a trace in the heap it measures: on the
// console these streams are GPU memory, not newlib's.
class MappedStreams {
    AliceDrawVertex* base = nullptr;
    size_t bytes = 0;
    AliceDrawVertex *arms = nullptr, *legs = nullptr;
    std::array<AliceDrawVertex*,2*Sp01VitaCharacters::kMaxDraws> rows{};
    size_t count = 0;
    std::vector<size_t> sizes;
    Sp01VitaCharacters::NpcSkinSlot kept;
    std::unique_ptr<FILE,decltype(&std::fclose)> hashes{nullptr,std::fclose};
    std::unique_ptr<FramePipeline> render;
    void hash(const Sp01VitaCharacters& cast, int frame) {
        uint64_t sum = 1469598103934665603ull, word;
        const auto mix = [&](const AliceDrawVertex* row, size_t vertices) {
            const auto* p = reinterpret_cast<const char*>(row);
            for (const auto* end = p + vertices*sizeof *row; p != end; p += sizeof word) {
                std::memcpy(&word,p,sizeof word);
                sum = (sum ^ word)*1099511628211ull;
                sum ^= sum >> 29;
            }
        };
        mix(arms,cast.upper.vertices.size());
        mix(legs,cast.parts[0].vertices.size());
        for (size_t i = 0; i < count; ++i)
            if (const int mesh = cast.draw_mesh(i); mesh >= 0 && kept.rows[i].output)
                mix(kept.rows[i].output,cast.npcs[size_t(mesh)].vertices.size());
        std::fprintf(hashes.get(),"%d\t%016llx\n",frame,(unsigned long long)sum);
    }
public:
    explicit MappedStreams(const std::string& table) {
        if (std::getenv("ME_SKIN_HASH")) hashes.reset(std::fopen((table+".skinhash.tsv").c_str(),"w"));
        if (std::getenv("ME_SKIN_THREAD")) render = std::make_unique<FramePipeline>(true);
    }
    bool wanted() const { return hashes || render; }
    void join() { if (render) render->wait(); }
    void open(const Sp01VitaCharacters& cast) {
        if (base) munmap(base,bytes);
        base = nullptr;
        kept = {};
        sizes = cast.draw_capacities();
        size_t total = cast.upper.vertices.size() + cast.parts.at(0).vertices.size();
        for (auto n : sizes) total += 2*n;
        bytes = total*sizeof(AliceDrawVertex);
        void* map = mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
        if (map == MAP_FAILED) throw std::runtime_error("cannot map the skin streams");
        auto* at = base = static_cast<AliceDrawVertex*>(map);
        const auto take = [&](size_t n) { auto* p = at; at += n; return p; };
        arms = take(cast.upper.vertices.size());
        legs = take(cast.parts[0].vertices.size());
        count = sizes.size();
        for (size_t bank = 0; bank < 2; ++bank)
            for (size_t i = 0; i < count; ++i) rows[bank*count+i] = take(sizes[i]);
    }
    ~MappedStreams() { render.reset(); if (base) munmap(base,bytes); }
    void skin(Sp01VitaCharacters& cast, int frame) {
        if (!base) return;
        if (sizes != cast.draw_capacities()) join(), open(cast);  // as in me_skin_rows.h
        SkinRows::check(cast,sizes);
        const auto work = [this,&cast,frame] {
            if (render) std::this_thread::sleep_for(std::chrono::milliseconds(frame%4*(frame%4)));
            if (!cast.skin_multi(arms,legs,rows.data(),count,&kept,rows.data()+count))
                throw std::runtime_error("cannot skin the cast");
            if (hashes) hash(cast,frame);
        };
        if (render) render->submit(work);
        else work();
    }
};

static void trace_inputs(World& world, Object* factory) {
    auto* k = world.kismet();
    std::map<Object*,std::vector<Object*>> incoming;
    for (auto* seq : k->sequences()) for (auto* node : k->sequence_objects(seq))
        if (node && node->props)
            for (auto* dest : k->linked_ops(node,nullptr,false)) incoming[dest].push_back(node);
    std::set<Object*> seen;
    std::vector<Object*> stack{factory};
    while (!stack.empty()) {
        auto* current = stack.back();
        stack.pop_back();
        if (!seen.insert(current).second) continue;
        auto* source = world.get_object(current,"Originator");
        std::fprintf(stderr," upstream %s calls=%d triggers=%d enabled=%d open=%d event=%s source=%s\n",
            current->path().c_str(),apt::property(current,"ActivateCount").as<int>(PropKind::Int),
            apt::property(current,"TriggerCount").as<int>(PropKind::Int),world.get_bool(current,"bEnabled"),
            world.get_bool(current,"bOpen"),names().str(world.get_name(current,"EventName")).c_str(),
            source ? source->path().c_str() : "-");
        for (auto* previous : incoming[current]) {
            std::fprintf(stderr," wire %s -> %s\n",previous->path().c_str(),current->path().c_str());
            stack.push_back(previous);
        }
    }
}

// Expensive optional graph audit for a no-target move. Only inspect links.
static void trace_action(const route::Report& r, Sp01VitaSession& game, Object* op, int pin) {
    auto& world = game.story().scene.world;
    const auto cls = op->cls->path();
    if (cls == "Engine.SeqAct_AIMoveToActor" && pin == 0) {
        auto* k = world.kismet();
        std::fprintf(stderr,"AI frame=%d E%d %s\n",r.frame,game.active_zone_index(),op->path().c_str());
        for (const char* desc : {"Target","Targets"}) {
            for (auto* v : k->variables_matching(op,nullptr,desc)) {
                auto* value = world.get_object(v,"ObjValue");
                std::fprintf(stderr," target %s %s\n",v->path().c_str(),value ? value->path().c_str() : "null");
                for (auto* seq : k->sequences()) for (auto* node : k->sequence_objects(seq)) {
                    if (!node || !node->cls || node==op) continue;
                    const auto inputs = k->variables_matching(node,nullptr,"");
                    if (std::find(inputs.begin(),inputs.end(),v)==inputs.end()) continue;
                    std::fprintf(stderr," linked %s\n",node->path().c_str());
                    if (!value && node->cls->path().find("Factory") != std::string::npos)
                        trace_inputs(world,node);
                }
            }
        }
    }
    if (cls.find("Factory")!=std::string::npos || cls.find("SpawnAI")!=std::string::npos)
        std::fprintf(stderr,"factory frame=%d E%d %s pin=%d\n",r.frame,game.active_zone_index(),op->path().c_str(),pin);
}

// A death on a route is a shot, a fall or a fault. Name who took the health.
static void trace_hit(const route::Report& r, Sp01VitaSession& game, int& health) {
    auto& w = game.story().scene.world;
    auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
    const int now = pawn && w.is_live(pawn) ? apt::property(pawn, "Health").as<int>(PropKind::Int) : health;
    if (now < health) {
        auto* by = w.get_object(pawn, "LastHitBy");
        auto* body = by ? w.get_object(by, "Pawn") : nullptr;
        const auto at = body ? w.get_vec(body, "Location") : Vec3{};
        std::fprintf(stderr, "hit frame=%d E%d health=%d->%d by=%s at=%.0f,%.0f,%.0f\n", r.frame, game.active_zone_index(),
                     health, now, body ? body->path().c_str() : "none", double(at.x), double(at.y), double(at.z));
    }
    health = now;
}

// ME_ROUTE_VOICES=1 prints each line the voice manager lets a policeman say, in the
// words of the PC recorder (ORACLE_VOICES): frame, id, variation, sub, voice, speaker, cue,
// then the seconds before the next line may come.
static void trace_voices(World& w, int frame, int& count) {
    auto* manager = w.get_object(w.get_object(w.world_info(),"Game"),"VoiceOverManager");
    const auto rows = apt::property(manager,"DebugHistory");
    if (!manager || rows.array().num == count) return;
    count = rows.array().num;
    if (!count) { std::fprintf(stderr,"voice ready %d\n",frame); return; }
    const auto item = rows.element(0);
    const auto number = [&](const char* field) { return item.field(field).as<int>(PropKind::Int); };
    const int id = item.field("VO").as<uint8_t>(PropKind::Byte);
    const auto* cue = apt::property(manager,"VoiceOvers").element(id).field("SCue").element(number("variation"))
                          .field("Cues").element(number("subvariant")).object();
    const auto* speaker = w.get_object(manager,"LastSpeaker");
    const auto name = [](const Object* o) { return o ? names().str(o->name) : std::string("None"); };
    std::fprintf(stderr,"voice %d %d %d %d %d %s %s %.2f\n",frame,id,number("variation"),number("subvariant"),number("voice"),
                 name(speaker).c_str(),name(cue).c_str(),w.get_float(manager,"NextTriggerDelay"));
}

// ME_ROUTE_TICKS=1 writes one row per tick beside the table. The names shared
// with the PC recorder let tools/pc_oracle/diff.py compare the two.
class RouteTicks {
    std::unique_ptr<FILE,decltype(&std::fclose)> out{nullptr,std::fclose}, cameras{nullptr,std::fclose}, movers{nullptr,std::fclose};
    std::map<const void*,Vec3> places;
public:
    explicit RouteTicks(const std::string& table) {
        if (!std::getenv("ME_ROUTE_TICKS")) return;
        cameras.reset(std::fopen((table+".cameras.tsv").c_str(),"w"));
        if (cameras) std::fputs("# zone\tcamera\tx\ty\tz\tyaw\tpitch\tfov\texposure\tgamma\n",cameras.get());
        out.reset(std::fopen((table+".ticks.csv").c_str(),"w"));
        if (!out) throw std::runtime_error("cannot open tick trace");
        if (std::getenv("ME_ROUTE_MOVERS")) movers.reset(std::fopen((table+".movers.tsv").c_str(),"w"));
        std::fputs("label,tick,frame,zone,loc_x,loc_y,loc_z,vel_x,vel_y,vel_z,acc_x,acc_y,acc_z,rot_yaw,input_forward,input_strafe,view_pitch,view_yaw,physics,"
                   "move_state,lx,ly,rx,ry,buttons,fov,default_fov\n",out.get());
    }
    void row(Sp01VitaSession& game, int frame, int line, const PadSample& pad) {
        if (!out) return;
        auto& w = game.story().scene.world;
        auto* pc = w.local_player()->controller();
        auto* pawn = w.get_object(pc,"Pawn");
        const bool live = pawn && w.is_live(pawn);
        const auto p = live ? w.get_vec(pawn,"Location") : Vec3{}, v = live ? w.get_vec(pawn,"Velocity") : Vec3{},
                   a = live ? w.get_vec(pawn,"Acceleration") : Vec3{};
        // ME_ROUTE_MOVERS=1: the movers that changed place in this tick, up to 60 m from her.
        if (const auto* cls = movers ? w.linker().find_class("Engine.InterpActor") : nullptr) {
            size_t cursor = 0;
            while (auto* m = w.next_actor_of_class(cls,&cursor)) {
                if (!w.is_live(m)) continue;
                const auto q = w.get_vec(m,"Location");
                auto [it,fresh] = places.emplace(m,q);
                const Vec3 last = it->second;
                it->second = q;
                if (fresh || (last.x == q.x && last.y == q.y && last.z == q.z)) continue;
                const float dx = q.x-p.x, dy = q.y-p.y, dz = q.z-p.z;
                if (dx*dx+dy*dy+dz*dz < 6000.f*6000.f)
                    std::fprintf(movers.get(),"%d\t%s\t%.1f\t%.1f\t%.1f\n",frame,m->path().c_str(),double(q.x),double(q.y),double(q.z));
            }
        }
        auto* input = w.get_object(pc,"PlayerInput");
        const auto view = w.get_rot(pc,"Rotation");
        PlayerCameraPOV pov;
        std::string why;
        if (!game.player_view(pov,why)) pov.fov = -1;
        else if (cameras) std::fprintf(cameras.get(),"E%d\tt%d\t%.2f\t%.2f\t%.2f\t%.5f\t%.5f\t%.3f\t1\t2\n",game.active_zone_index(),frame,
            double(pov.location.x),double(pov.location.y),double(pov.location.z),pov.rotation.yaw*3.14159265358979/32768,
            pov.rotation.pitch*3.14159265358979/32768,double(pov.fov));
        auto* camera = w.get_object(pc,"PlayerCamera");
        std::fprintf(out.get(),"route,%d,%d,%d,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%d,%.9g,%.9g,%d,%d,%d,%d,%d,%d,%d,%d,%u,%.9g,%.9g\n",
            line,frame,game.active_zone_index(),double(p.x),double(p.y),double(p.z),double(v.x),double(v.y),double(v.z),
            double(a.x),double(a.y),double(a.z),live ? w.get_rot(pawn,"Rotation").yaw : 0,
            double(w.get_float(input,"aForward")),double(w.get_float(input,"aStrafe")),
            view.pitch,view.yaw,live ? w.get_byte(pawn,"Physics") : 0,live ? w.get_byte(pawn,"MovementState") : 0,
            pad.lx,pad.ly,pad.rx,pad.ry,unsigned(pad.buttons),double(pov.fov),
            camera ? double(w.get_float(camera,"DefaultFOV")) : -1.);
    }
};

// ME_DEVICE_RECORD=file: the record of the console (automation/device_record.h) without its pixels. The quad is
// what the renderer would be given: an intent, never a proof that a console drew it.
class RouteDevice {
    std::unique_ptr<FILE,decltype(&std::fclose)> out{nullptr,std::fclose};
    DeviceRecord record;
public:
    RouteDevice(const std::string& chapter, const std::string& start) {
        const char* path = std::getenv("ME_DEVICE_RECORD");
        if (!path) return;
        out.reset(std::fopen(path,"w"));
        if (!out) throw std::runtime_error("cannot open the device record");
        record.reserve(false);
        record.open_scene(chapter,start);
    }
    ~RouteDevice() { flush(); }
    AudioHeardRing* heard() { return record.heard(); }
    void tick(Sp01VitaSession& game, int frame) {
        if (!out) return;
        auto& story = game.story();
        const auto fade = me_screen_fade(story.scene.world);
        const ScreenQuad quad{{fade.color[0],fade.color[1],fade.color[2],fade.amount}};
        const uint32_t ms = uint32_t(int64_t(frame)*1000/30);
        record.tick(&story.scene.world,story.streaming ? &story.streaming->state() : nullptr,story.active_checkpoint(),
                    uint32_t(frame),ms,quad);
        if (auto shown = record.shown(quad); shown.record) {
            PlayerCameraPOV view;
            std::string none;
            if (game.player_view(view,none)) record.count_effects(shown,story.scene.world,view,960.f/544);
            record.present(shown,ms,nullptr,0,0,0);
        }
        if (frame % 300 == 0) flush();
    }
    void flush() {
        if (out) record.write([&](const std::string& line) { std::fprintf(out.get(),"%s\n",line.c_str()); });
    }
};

// Keep independent sessions in one process for Continue, as the title screen does.
static void heal(World& w) {
    auto* pawn = w.get_object(w.local_player()->controller(),"Pawn");
    if (!pawn || !w.is_live(pawn)) return;
    const int full = apt::property(pawn,"MaxHealth").as<int>(PropKind::Int);
    auto* at = const_cast<uint8_t*>(static_cast<const uint8_t*>(apt::property(pawn,"Health").data));
    int now = 0;
    std::memcpy(&now,at,sizeof now);
    if (now > 0) std::memcpy(at,&full,sizeof full);
}

static int run(const std::string& chapter, const char* root, const char* stage, const std::vector<route::Step>& steps,
               const std::string& table_path, const std::string& start, bool resume, int frames = 0) {
    // ME_ROUTE_PART_STAGE=1 plays such a stage all the same.
    const auto* spec = campaign::chapter_for_id(chapter);
    if (const auto gap = spec ? stage_gap(*spec,stage) : std::string(); !gap.empty()) {
        if (!std::getenv("ME_ROUTE_PART_STAGE")) throw std::runtime_error("the stage is not complete: " + gap);
        std::fprintf(stderr,"part of a stage: %s\n",gap.c_str());
    }
    route::Player player(steps,30,start);
    std::unique_ptr<FILE,decltype(&std::fclose)> table(std::fopen(table_path.c_str(),"w"),std::fclose);
    if (!table) throw std::runtime_error("cannot open table");
    MeReport report(table.get(),30,steps,start);
    RouteHeap heap(table_path);
    RouteDraws draws(table_path);
    RouteAircraft aircraft(table_path);
    RouteLimit limit(table_path);
    RouteTicks ticks(table_path);
    RouteCost cost(table_path);
    RouteWork work(table_path);
    StateTable states(table_path);
    WrongGame wrong;
    me_fall_step = 1.f/60;
    me_edge_push_stops_grab = false;
    fall_holds = std::getenv("ME_FALL_HOLDS") != nullptr;
    Sp01VitaOptions opt;
    RouteDevice device(chapter,start);
    opt.heard = device.heard();
    opt.chapter = chapter;
    opt.root = root;
    opt.stage = stage;
    if (resume) opt.audio_checkpoint = start;
    sound_inline = std::getenv("ME_SOUND_INLINE") != nullptr;
    // ME_ROUTE_LATE_SOUNDS=N: the mix does not wait for a late sound, as on the console, and no read
    // begins during every other N ticks. 0: the card always answers.
    const char* late_sounds = std::getenv("ME_ROUTE_LATE_SOUNDS");
    const bool pc_stick = std::getenv("ME_ROUTE_PC_STICK") != nullptr;
    if (pc_stick) fall_holds = true;  // a run that is compared with the PC has its rule
    const char* hint = std::getenv("ME_FORWARD_HINT");
    me_forward_hint = hint && !pc_stick;  // the stick of the PC has its cut already
    me_auto_kick_glitch = std::getenv("ME_AUTO_KICK_GLITCH") != nullptr;
    me_forward_hint_keep_ours = hint && std::string_view(hint) == "keep_ours";
    const int card_ticks = late_sounds ? std::atoi(late_sounds) : 0;
    AudioRuntimeOptions::host_waits = !late_sounds;
    // The voice manager draws the take of every line once, while its level loads.
    if (const char* seed = std::getenv("ME_ROUTE_BOOT_SEED")) core_natives_seed(uint32_t(std::strtoul(seed,nullptr,0)));
    RouteMenus menus;
    me::ParticleCost particle_cost;
    Sp01VitaSession game;
    std::string why;
    if (!game.boot(opt,why)) throw std::runtime_error(why);
    menus.enable(game);
    auto& w = game.story().scene.world;
    StreamWatch watch;
    watch.open(std::getenv("ME_STREAM_WATCH"), stderr, game);
    watch_actions(report,game,std::getenv("ME_ROUTE_AI_TRACE") ? trace_action : nullptr, &watch);
    w.filter_static_ticks(true);
    w.report_native_gaps([](const std::string& gap) { std::fprintf(stderr,"%s\n",gap.c_str()); });
    // The prologue continues from its first playable tick, as in the menu.
    if (!game.start(why) || (resume && chapter == "SP01a" && !game.advance_to_playable_start(why)) ||
        (resume && !game.resume_checkpoint(start,why))) throw std::runtime_error(why);
    if (const char* seed = std::getenv("ME_ROUTE_SEED")) core_natives_seed(uint32_t(std::strtoul(seed,nullptr,0)));
    RouteJitter jitter;
    if (const auto* first = w.local_player()) jitter.start(w, w.get_object(first->controller(),"Pawn"));
    // It allocates and it computes: not in a run that measures either.
    std::optional<HullWatch> hulls;
    if (!limit.enabled() && !cost.enabled() && !work.enabled() && !std::getenv("ME_ROUTE_HEAP"))
        hulls.emplace(game.story().scene.collision);
#ifdef AMR_TEST_SWITCHES
    if (const char* fault = std::getenv("ME_TEST_SWITCH"); fault && !test_switch::set(fault))
        throw std::runtime_error(std::string("no test switch ") + fault);
#endif
    HostDisplay display;
    display.open(chapter, stage);
    MappedStreams streams(table_path);
    RoutePeople people(std::getenv("ME_ROUTE_PEOPLE"));
    RouteLight light;
    const bool capture = light.enabled() || people.enabled() || streams.wanted() || draws.enabled() || limit.enabled() || aircraft.enabled() || cost.enabled();
    if (std::getenv("ME_SPLIT_SKIN")) game.characters().skin_layout(SkinLayout::Split);
    if (std::getenv("ME_FULL_MESHES")) game.characters().full_meshes(true);
    if (std::getenv("ME_LEVEL_PACK")) game.characters().keep_weapons(true);  // as the console does when it streams
    if (capture && !game.load_characters(why)) throw std::runtime_error(why);
    draws.prepare(game.characters());
    people.prepare(game.characters());
    light.prepare(game.characters());
    cost.prepare(w);
    // The capture as the console does it, with the time of each part replaced by its cost.
    const bool snapshot = cost.enabled() && std::getenv("ME_ROUTE_COST_SNAPSHOT");
    SceneBindingPlan plan({});
    size_t full_syncs = 0, forced_paths = 0;
    static std::function<void()> next_part;
    const auto capture_snapshot = [&](int frame) {
        bool captured = false;
        cost.capture([&](const std::function<void(int)>& enter) {
            const auto* stream = &game.story().streaming->state();
            enter(0);
            const bool bound = plan.sync_bound(w,stream) != nullptr;
            enter(-1);
            FrameRecord record{};
            int part = 2;
            next_part = [&] { enter(part < 6 ? part++ : -1); };
            capture_clock = [] { next_part(); return uint64_t(0); };
            captured = game.capture_characters(why,&record);
            capture_clock = perf::bench_now;
            if (!bound) {
                const auto waiting = w.linker().unsettled_paths();
                enter(1);
                plan.sync(w,stream);
                enter(-1);
                ++full_syncs;
                forced_paths += waiting - w.linker().unsettled_paths();
            }
            plan.check(w,stream);
        }, frame, game.story().active_checkpoint());
        return captured;
    };
    // ME_ROUTE_UNHURT=1: full health in every tick, to find a way without the shots. Such a run proves nothing, so it never passes.
    const bool unhurt = std::getenv("ME_ROUTE_UNHURT") != nullptr;
    const bool fights = std::any_of(steps.begin(),steps.end(),[](const auto& s) { return s.op == "disarm" || s.op == "fight" || s.op == "ambush" || s.op == "gun"; });
    SkipButton skip;
    RouteBreak breaks(table_path);
    if (streams.wanted() || limit.enabled()) streams.open(game.characters());
    ConsoleStream console(std::getenv("ME_STREAM_CONSOLE"));
    display.read_ticks = console.display();
    // The sounds that were not in memory when the game asked, and the bytes held.
    auto* sounds = std::getenv("ME_ROUTE_SOUNDS") || late_sounds ? audio_instance(*game.runtime().vm) : nullptr;
    size_t cold = 0, most = 0;
    int line = -1, move = -1, health = 0, voices = -1;
    std::vector<int> zones;
    const bool say = std::getenv("ME_ROUTE_VOICES");
    bool timed = false;
    // ME_CENSUS=file: every actor near the player, for tools/difference_finder/compare.py.
    std::unique_ptr<Census> census;
    if (const char* path = std::getenv("ME_CENSUS")) census = std::make_unique<Census>(path,
            std::getenv("ME_CENSUS_EVERY") ? std::max(1,std::atoi(std::getenv("ME_CENSUS_EVERY"))) : 5,20000.f);
    // ME_KISMET_TRACE=file: the first script ops with their frame.
    const char* script_trace = std::getenv("ME_KISMET_TRACE");
    RouteEvents events;
    RoutePoints points;
    RouteMen men;
    bool skipping = false;
    const bool level_report = std::getenv("ME_ROUTE_LEVELS");
    std::string left_undrawn, held;
    size_t undrawn_said = 0;
    std::vector<std::string> late;  // levels that the drawn scene holds and shows once they are loaded
    for (int frame = 0; ; ++frame) {
        if (script_trace && w.kismet()) w.kismet()->set_trace(true);
        if (census) {
            PlayerCameraPOV view;
            game.player_view(view,why);
            const auto* player = w.local_player();
            census->observe(w,player && player->controller() ? w.get_object(player->controller(),"Pawn") : nullptr,view.rotation);
        }
        streams.join();
        if (display.enabled) {
            if (display.frame(game) && snapshot) plan.replace(display.scene.bindings);
        }
        else if (game.pending_zone_swap()) {
            int zone = game.target_zone_index();
            if (limit.enabled()) limit.sample(frame,game.active_zone_index(),game.story().active_checkpoint(),zone);
            std::vector<SceneBinding> rows;
            if (!load_scene_bindings(game.zone_scene_path(zone),&rows,&why) ||
                !game.commit_zone_swap(zone,SceneBindingPlan(rows),why)) throw std::runtime_error(why);
            late.clear();
            for (const auto& row : rows) if (row.late()) late.push_back(row.component);
        }
        // The levels that a pack must hold at once: those in memory and those on their way.
        if (level_report && game.story().streaming) {
            std::string out;
            for (const auto& l : game.story().streaming->state().levels()) if (l.loaded || l.pending) out += "+"+l.name;
            if (out != held) std::fprintf(stderr,"held frame=%d E%d %s %s\n",frame,game.active_zone_index(),
                game.story().active_checkpoint().c_str(),(held = out).c_str());
        }
        // ME_ROUTE_LEVELS=1: the levels in memory that the drawn zone leaves out, each time the list changes.
        if (level_report && game.story().streaming) {
            const auto* drawn = spec ? &spec->zones[size_t(game.active_zone_index())] : nullptr;
            std::string out;
            for (const auto& l : game.story().streaming->state().levels())
                if (l.loaded && drawn && std::find(drawn->begin(),drawn->end(),l.name) == drawn->end())
                    out += (std::find(late.begin(),late.end(),l.name) == late.end() ? " " : " late:")+l.name;
            if (out != left_undrawn)
                std::fprintf(stderr,"undrawn frame=%d E%d %s:%s\n",frame,game.active_zone_index(),
                    game.story().active_checkpoint().c_str(),(left_undrawn = out).c_str());
        }
        if (frame && capture) {
            if (!(snapshot ? capture_snapshot(frame-1) : game.capture_characters(why))) throw std::runtime_error(why);
            draws.sample(game,frame);
            people.sample(game,frame);
            light.sample(game,frame);
            streams.skin(game.characters(),frame);
            // What the chapter places and the character cook does not hold. Each is named once.
            for (const auto& list = game.characters().undrawn(); undrawn_said < list.size(); ++undrawn_said)
                std::fprintf(stderr,"not drawn frame=%d E%d: %s\n",frame,game.active_zone_index(),list[undrawn_said].c_str());
        }
        console.frame(game.story(), frame, display.reads());
        if (game.story().awaits_levels()) {  // no game time passes, so the route does not move on
            PadSample idle{};
            idle.dt = 1.f / 30;
            if (!game.tick_pad(idle)) throw std::runtime_error("tick stopped while the levels arrive");
            continue;
        }
        aircraft.row(game,frame,game.story().active_checkpoint(),frame && capture);
        report.missing_draws = draws.missing_count();
        if (hulls) {
            report.hull_sinks = int(hulls->count().sinks);
            report.hull_held = int(hulls->count().held);
            hulls->frame = frame;
        }
        heap.sample(w,frame,game.active_zone_index());
        heap.in_use(frame,game.story().active_checkpoint());
        points.sample(w,frame);
        points.heights(game.story().scene.collision,frame);
        if (menus.visit(game,frame)) return 0;
        if (fights) see_enemies(game);
        auto v = observe(game,player.needs_film(),player.needs_foe(),player.target());
        if (v.foe && frame%15 == 0 && std::getenv("ME_ROUTE_AI_TRACE"))
            std::fprintf(stderr,"foe %d %.1f %.1f %.1f\n",frame,v.foe_x,v.foe_y,v.foe_z);
        v.complete |= menus.chapter_over();
        if (unhurt) heal(w);
        const auto input = watch.drive(game, player, v);
        const bool skip_key = input.key == route::Key::Skip;
        events.before(w,frame,events.enabled() && film_to_skip(w,w.local_player()->controller()),skipping && !skip_key);  // the game answers to the release, see SkipButton
        skipping = skip_key;
        skip.update(game,input.key);
        auto pad = controls(input);
        if (pc_stick) stick_as_on_pc(pad);
        pad.buttons = jitter.keys(pad.buttons);
        limit.sample(frame,game.active_zone_index(),v.checkpoint,-1,player.done());
        timed = frames && report.frame >= frames;
        record(report,game,v,player,timed);
        if (zones.empty() || zones.back() != report.zone) zones.push_back(report.zone);
        ticks.row(game,frame,player.line(),pad);
        particle_cost.tick(game,frame);
        if (std::getenv("ME_ROUTE_AI_TRACE")) trace_hit(report,game,health);
        if (frame%15 == 0 || player.line()!=line || move!=v.move || player.done()) {
            line = player.line();
            move = v.move;
            std::fprintf(stderr,"%d E%d %s L%d %.1f %.1f %.1f yaw=%d m=%d dead=%d pad=%d,%d,%d,%u\n",
                frame,game.active_zone_index(),v.checkpoint.c_str(),line,v.x,v.y,v.z,v.yaw,move,int(v.dead),
                pad.lx,pad.ly,pad.rx,unsigned(pad.buttons));
        }
        if (player.done() || timed) { heap.end(frame); break; }
        cost.begin(frame);
        if (card_ticks && frame%card_ticks == 0 && sounds && sounds->mixer().feed())
            sounds->mixer().feed()->pause(frame/card_ticks%2 == 0);
        work.begin(w);
        wrong.before(w,frame);
        // ME_ROUTE_KILL="M R K": of the changes of the levels, number R of every M: the player dies K ticks after it begins.
        if (static const char* kill = std::getenv("ME_ROUTE_KILL"); kill && game.story().streaming) {
            static int every = 1, which = 0, after = 0, changes = -1, left = -1;
            static bool before = false;
            if (changes < 0) std::sscanf(kill,"%d %d %d",&every,&which,&after);
            const auto& levels = game.story().streaming->state();
            const bool changing = std::any_of(levels.levels().begin(),levels.levels().end(),[&](const auto& l) {
                return l.loaded != levels.wants_loaded(l.name) || l.visible != levels.wants_visible(l.name);
            });
            if (changing && !before && ++changes%every == which) left = after;
            before = changing;
            if (left >= 0 && left-- == 0) {
                const auto* player = w.local_player();
                auto* pawn = player && player->controller() ? w.get_object(player->controller(),"Pawn") : nullptr;
                if (pawn && w.is_live(pawn)) {
                    std::fprintf(stderr,"kill frame=%d change=%d changing=%d\n",frame,changes,int(changing));
                    w.event(pawn,"Suicide");
                }
            }
        }
        // ME_ROUTE_DIE=FRAME: she dies there once, to see what a restart puts back.
        if (static const char* die = std::getenv("ME_ROUTE_DIE"); die && frame == std::atoi(die)) {
            const auto* player = w.local_player();
            auto* pawn = player && player->controller() ? w.get_object(player->controller(),"Pawn") : nullptr;
            if (pawn && w.is_live(pawn)) w.event(pawn,"Suicide");
        }
        breaks.before(w,game.story(),frame);
        // ME_ROUTE_PUT="FRAME X Y Z;...": the player stands there from that frame on, to see what a detour brings.
        if (static const char* put = std::getenv("ME_ROUTE_PUT"); put) {
            int at = 0, read = 0;
            Vec3 to{};
            for (const char* p = put; std::sscanf(p,"%d %f %f %f%n",&at,&to.x,&to.y,&to.z,&read) == 4; p += read+1) {
                const auto* player = w.local_player();
                auto* pawn = player && player->controller() ? w.get_object(player->controller(),"Pawn") : nullptr;
                if (at == frame && pawn && w.is_live(pawn)) {
                    pawn_set_slide_base(w,pawn,nullptr,{0,0,1});
                    w.set_bool(pawn,"bJustTeleported",true);
                    w.set_vec(pawn,"Location",to);
                    for (const char* still : {"Velocity","Acceleration"}) w.set_vec(pawn,still,{});
                    w.set_float(pawn,"EnterFallingHeight",to.z);
                    std::fprintf(stderr,"put frame=%d at=%.0f,%.0f,%.0f\n",frame,to.x,to.y,to.z);
                }
                if (!p[read]) break;
            }
        }
        // ME_ROUTE_FLY="FRAME X Y Z VX VY VZ YAW": on that frame she is there in the air, just off a wall, with this speed.
        if (static const char* fly = std::getenv("ME_ROUTE_FLY"); fly) {
            int at = 0, yaw = 0;
            Vec3 to{}, speed{};
            const auto* player = w.local_player();
            auto* pawn = player && player->controller() ? w.get_object(player->controller(),"Pawn") : nullptr;
            if (std::sscanf(fly,"%d %f %f %f %f %f %f %d",&at,&to.x,&to.y,&to.z,&speed.x,&speed.y,&speed.z,&yaw) == 8 &&
                at == frame && pawn && w.is_live(pawn)) {
                const auto move = [&](uint8_t which) {
                    w.event_parms(pawn,"SetMove",[&](Function* fn,uint8_t* args) { args[fn->find_prop(names().make("NewMove"))->offset] = which; });
                };
                move(1);
                w.set_vec(pawn,"Velocity",{});
                for (auto* o : {pawn,player->controller()}) w.set_rot(o,"Rotation",{0,yaw,0});
                w.set_vec(pawn,"Location",to);
                actor_set_physics(w,pawn,2);
                move(2);
                move(12);
                w.set_vec(pawn,"Location",to);
                w.set_vec(pawn,"Velocity",speed);
                std::fprintf(stderr,"fly frame=%d at=%.2f,%.2f,%.2f\n",frame,to.x,to.y,to.z);
            }
        }
        const bool ticked = game.tick_pad(pad);
        if (ticked) work.end(w,frame,game.story().active_checkpoint(),display.enabled ? long(display.draws().size()) : -1);
        events.after(w,frame);
        men.after(w,frame);
        if (say) trace_voices(w,frame,voices);
        if (ticked) device.tick(game,frame);
        if (ticked) cost.end(w,frame,game.active_zone_index(),game.story().active_checkpoint());
        if (ticked) wrong.after(w,frame);
        if (ticked) states.row(w,frame);
        if (ticked) WorldDump::after(w,table_path,frame);
        if (ticked) breaks.after(w,game.story(),frame);
        if (sounds && audio_instance() != sounds) {  // the Edge opens its second bank with a new runtime
            sounds = audio_instance(*game.runtime().vm);
            cold = 0;
        }
        if (sounds) {
            most = std::max(most, sounds->mixer().encoded_bytes());
            for (const auto& waves = sounds->cold_waves(); cold < waves.size(); ++cold)
                std::fprintf(stderr,"sound_cold frame=%d zone=%d held=%zu bytes=%zu wave=%s\n",frame,
                    game.active_zone_index(),sounds->mixer().stats().encoded_bytes,sounds->mixer().encoded_bytes(),waves[cold].c_str());
            if (late_sounds)
                for (const auto& late : sounds->take_late())  // the words of the console log
                    std::fprintf(stderr,"sound_late frame=%d ms=%.1f start=%d wave=%s\n",frame,late.frames/48.,int(late.start),late.wave.c_str());
        }
        if (!ticked) {
            PlayerCameraPOV pov;
            game.player_view(pov,why);
            throw std::runtime_error("tick stopped: " + why);
        }
    }
    if (std::getenv("ME_ROUTE_STATE_HASH")) {
        WorldStateHash final;
        std::fprintf(stderr,"final world %016llx\n",static_cast<unsigned long long>(final.world(w)));
    }
    if (hulls) {
        const auto& n = hulls->count();
        std::fprintf(stderr,"hulls: %ld sweeps of pawns, %ld began inside with a way out, %ld held, %ld sank\n",
                     n.sweeps,n.inside,n.held,n.sinks);
        for (const auto& fault : hulls->faults()) std::fprintf(stderr,"hull %s\n",fault.c_str());
    }
    if (sounds) std::fprintf(stderr,"sounds cold=%zu game_thread=%d held=%zu most=%zu errors=%d\n",cold,
        sounds->stats().game_thread_reads,sounds->mixer().stats().encoded_bytes,most,sounds->stats().errors);
    if (late_sounds && sounds) sounds->flush_output();  // brings the counts of the mix
    if (late_sounds && sounds) std::fprintf(stderr,"sounds late=%llu ms=%.0f worst_ms=%.0f\n",
        static_cast<unsigned long long>(sounds->stats().late_voices),sounds->stats().late_frames/48.,sounds->stats().late_worst/48.);
    if (std::getenv("AMR_TRACE_ARRIVALS"))
        for (const auto& line : game.story().streaming->activation_report())
            if (!line.compare(0, 7, "stream ") || !line.compare(0, 7, "unload ") || !line.compare(0, 13, "decode ahead "))
                std::fprintf(stderr, "%s\n", line.c_str());
    if (script_trace && w.kismet())
        if (std::FILE* f = std::fopen(script_trace, "w")) {
            for (const auto& [at, line] : w.kismet()->trace_lines()) std::fprintf(f, "%d\t%s\n", at, line.c_str());
            std::fclose(f);
        }
    if (w.kismet()) for (const auto& cls : w.kismet()->stops())
        for (const auto& reason : cls.second) std::fprintf(stderr,"stop %d %s %s\n",
            reason.second,cls.first.c_str(),reason.first.c_str());
    if (const auto line = report.left_out_line(); !line.empty()) std::fprintf(stderr,"%s\n",line.c_str());
    if (!player.failure.empty()) std::fprintf(stderr,"%s\n",player.failure.c_str());
    for (const auto& name : report.moved) std::fprintf(stderr,"moved %s\n",name.c_str());
    if (w.vm().me_state) {
        const auto& c = w.vm().me_state->character_lights.counts;
        std::fprintf(stderr,"light: %llu sums, %llu in the picture before their first sum, %llu rays, %llu lamps in reach\n",
            static_cast<unsigned long long>(c.sums),static_cast<unsigned long long>(c.late),
            static_cast<unsigned long long>(c.rays),static_cast<unsigned long long>(c.near));
    }
    if (snapshot) {
        const auto& shapes = game.characters().arm_shapes().counts();
        std::fprintf(stderr,"arm shapes: %llu changes, %zu vertices, highest weight %.3f\n",
            static_cast<unsigned long long>(shapes.applied),shapes.vertices,shapes.most);
    }
    if (snapshot) std::fprintf(stderr,"mover bindings: full syncs %llu, searched by path %llu, path entries forced %llu\n",
        static_cast<unsigned long long>(full_syncs),static_cast<unsigned long long>(plan.questions()),static_cast<unsigned long long>(forced_paths));
    streams.join();
    if (std::ferror(table.get())) throw std::runtime_error("cannot write table");
    draws.finish();
    display.report();
    if (std::getenv("ME_ROUTE_EXIT_STEPS"))
        exit_step = [](const char* name) { std::fprintf(stderr, "exit_step %s\n", name); };
    const auto gap = spec && !timed ? zone_gap(*spec,steps,start,zones) : std::string();
    if (!gap.empty()) std::fprintf(stderr,"%s\n",gap.c_str());
    return !player.failure.empty() ? 2 : unhurt ? 3 : report.failed(player,timed) || !gap.empty() ? 1 : 0;
}

// What a finished session left open in this process.
static void report_left_open() {
    if (!std::getenv("ME_ROUTE_EXIT_STEPS")) return;
    int files = 0;
    for (int fd = 0; fd < 1024; ++fd) files += fcntl(fd, F_GETFD) != -1;
#ifdef __APPLE__
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t threads = 0;
    task_threads(mach_task_self(), &list, &threads);
    std::fprintf(stderr, "left open files=%d threads=%u\n", files, threads);
#else
    std::fprintf(stderr, "left open files=%d\n", files);
#endif
}

int main(int argc, char** argv) try {
    std::string chapter;
    if (argc > 2 && std::string(argv[1]) == "--chapters") {  // a table of tools/me_chapter_table.py
        std::ifstream table(argv[2]);
        if (!table) throw std::runtime_error(std::string("cannot read ") + argv[2]);
        campaign::add_chapters(table);
        argc -= 2;
        argv += 2;
    }
    if (argc > 2 && std::string(argv[1]) == "--chapter") {
        chapter = argv[2];
        argc -= 2;
        argv += 2;
    }
    if (argc != 5 && argc != 6 && !(argc == 8 && std::string(argv[5]) == "--continue"))
        throw std::runtime_error("usage: me_auto_player [--chapters TABLE] [--chapter ID] DATA STAGE ROUTE TABLE [FROM | --continue AT EARLIER]");
    for (const std::string dir : {std::string(argv[1]),std::string(argv[2])}) {
        const auto pack = dir == argv[1] ? dir+"/base.mepak" : dir+".mepak";
        if (!vfs::exists(std::string(argv[1])+"/loose_files.flag") && vfs::exists(pack) &&
            !vfs::mount_pack(pack,dir)) throw std::runtime_error("invalid " + pack);
    }
    std::ifstream file(argv[3]);
    route::Window window;
    const auto steps = route::read(file, &window);
    if (chapter.empty()) chapter = window.chapter;
    if (chapter == "SP00") {
        if (window.frames || argc == 8) throw std::runtime_error("the training has no window and no Continue");
        return run_tutorial(argv[1],argv[2],steps,argv[4],argc == 6 ? argv[5] : steps.front().name);
    }
    if (window.frames) {
        if (argc != 5) throw std::runtime_error("window already specifies a checkpoint");
        report_left_open();
        const int result = run(chapter,argv[1],argv[2],steps,argv[4],window.start,
                               window.start != steps.front().name,window.frames);
        report_left_open();
        return result;
    }
    if (argc != 8)
        return run(chapter,argv[1],argv[2],steps,argv[4],argc == 6 ? argv[5] : steps.front().name,argc == 6);
    auto find = [&](const std::string& name) {
        return std::find_if(steps.begin(),steps.end(),[&](const auto& step) {
            return step.op == "check" && step.name == name;
        });
    };
    const auto at = find(argv[6]);
    if (at == steps.end() || find(argv[7]) >= at) throw std::runtime_error("invalid Continue pair");
    const int first = run(chapter,argv[1],argv[2],{steps.begin(),at+1},std::string(argv[4])+".before",
                          steps.front().name,false);
    if (first == 2) return first;
    return std::max(first,run(chapter,argv[1],argv[2],steps,argv[4],argv[7],true));
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
