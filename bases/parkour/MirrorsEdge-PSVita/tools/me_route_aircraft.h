#pragma once
#include "core/animtree.h"
#include "core/me_trace.h"
#include "core/player.h"
#include "vita/me_sp01_vita.h"
#include "vita/npc_cull.h"

namespace amr::vita {
// ME_ROUTE_AIRCRAFT=1 writes each TdVehicle_Helicopter per tick beside the table:
// its flight, its controller, its crew, and whether the picture shows it or why not.
class RouteAircraft {
    std::unique_ptr<FILE,decltype(&std::fclose)> out{nullptr,std::fclose};
    static Object* live(World& w, Object* o, const char* name) {
        auto* v = o ? w.get_object(o,name) : nullptr;
        return v && w.is_live(v) ? v : nullptr;
    }
    static int number(Object* o, const char* name) {
        return o ? apt::property(o,name).as<int>(PropKind::Int) : -1;
    }
    static int count(Object* o, const char* name) { return o ? apt::property(o,name).array().num : -1; }
    // How far the picture draws a point of the body, or one 500 units ahead, from its place of now.
    static double drawn_off(World& w, const Sp01VitaCharacters& cast, int slot) {
        if (slot < 0) return -1;
        const auto& row = cast.live_npc(size_t(slot));
        if (!row.visible || !row.component || row.matinee) return -1;
        auto* asset = apt::property(row.component,"SkeletalMesh").object();
        Vec3 origin{};
        Rot3 import{};
        if (row.kind == Sp01NpcMeshKind::Helicopter) {
            if (!animtree_mesh_import(w.linker(),asset,&origin,&import)) return -1;
        } else {
            const auto* tree = animtree_runtime(w,row.component);
            const auto* mesh = tree ? tree->mesh() : nullptr;
            if (!mesh) return -1;
            origin = mesh->mesh_origin;
            import = {mesh->rot_origin[0],mesh->rot_origin[1],mesh->rot_origin[2]};
        }
        Mat4 now;
        if (!animtree_mesh_matrix(w,row.component,origin,import,now)) return -1;
        const auto* carry = cast.draw_carry(size_t(slot));
        const Mat4 drawn = carry ? mat4_mul(*carry,row.placement) : row.placement;
        double worst = 0;
        for (const Vec3 point : {Vec3{},Vec3{500,0,0}}) {
            const Vec3 a = mat4_point(drawn,point), b = mat4_point(now,point);
            worst = std::max(worst,std::sqrt(double(a.x-b.x)*(a.x-b.x)+double(a.y-b.y)*(a.y-b.y)+double(a.z-b.z)*(a.z-b.z)));
        }
        return worst;
    }
    static std::string label(Object* o) { return o ? names().str(o->name) : std::string("-"); }
public:
    explicit RouteAircraft(const std::string& table) {
        if (!std::getenv("ME_ROUTE_AIRCRAFT")) return;
        out.reset(std::fopen((table+".aircraft.tsv").c_str(),"w"));
        if (!out) throw std::runtime_error("cannot open aircraft trace");
        std::fputs("frame\tzone\tcheckpoint\tname\tx\ty\tz\tvx\tvy\tvz\tax\tay\taz\tpitch\tyaw\troll\tphysics\thovering"
                   "\twant_x\twant_y\twant_z\taim_x\taim_y\taim_z\tside\tmax_acc\tmax_vel\tforce\tstate\tmove_target\tscripted"
                   "\tbest_node\tnodes\troute\ttarget_actor\tenemy\tgunners\tgunner\tgunner_state\tgx\tgy\tgz\tgyaw\tammo"
                   "\tplayer_x\tplayer_y\tplayer_z\tdistance\thidden\tlevel_visible\tslot\tpicture"
                   "\tdrawn_off\tgunner_drawn_off\tall_gunners\tbots\tammo_all\thealth\tnearest_volume\n",out.get());
    }
    bool enabled() const { return bool(out); }
    void row(Sp01VitaSession& game, int frame, const std::string& checkpoint, bool captured) {
        if (!out) return;
        auto& w = game.story().scene.world;
        auto* cls = w.linker().find_class("TdGame.TdVehicle_Helicopter");
        auto* player = live(w,w.local_player()->controller(),"Pawn");
        size_t cursor = 0;
        while (auto* a = cls ? w.next_actor_of_class(cls,&cursor) : nullptr) {
            if (!w.is_live(a)) continue;
            auto* c = live(w,a,"Controller");
            const auto* state = c ? w.script_state(c) : nullptr;
            const auto p = w.get_vec(a,"Location"), v = w.get_vec(a,"Velocity"), acc = w.get_vec(a,"Acceleration");
            const auto want = w.get_vec(a,"WantedPosition"), aim = w.get_vec(a,"AimAtPoint");
            const auto r = w.get_rot(a,"Rotation");
            Object* gunner = nullptr;
            int all = 0, bots = 0, rounds = 0;
            auto* pawns = w.linker().find_class("TdSpContent.TdBotPawn_SupportHelicopterGunner");
            size_t at = 0;
            while (auto* g = pawns ? w.next_actor_of_class(pawns,&at) : nullptr)
                if (w.is_live(g)) {
                    ++all;
                    rounds += std::max(0,number(live(w,g,"Weapon"),"AmmoCount"));
                    if (!gunner && w.get_object(g,"Base") == a) gunner = g;
                }
            auto* bot = w.linker().find_class("TdGame.TdBotPawn");
            at = 0;
            while (auto* g = bot ? w.next_actor_of_class(bot,&at) : nullptr) bots += w.is_live(g);
            auto* gc = live(w,gunner,"Controller");
            const auto* gs = gc ? w.script_state(gc) : nullptr;
            const auto gp = gunner ? w.get_vec(gunner,"Location") : Vec3{};
            const auto me = player ? w.get_vec(player,"Location") : Vec3{};
            const Vec3 d{p.x-me.x,p.y-me.y,p.z-me.z};
            int slot = -1, seat = -1;
            const char* picture = "not captured";
            if (captured) {
                auto& cast = game.characters();
                for (size_t i = 0; i < cast.live_npc_count(); ++i) {
                    if (cast.live_npc(i).actor == a) slot = int(i);
                    if (gunner && cast.live_npc(i).actor == gunner) seat = int(i);
                }
                PlayerCameraPOV pov;
                std::string why;
                if (!game.player_view(pov,why)) throw std::runtime_error(why);
                Camera eye;
                eye.znear = 0.f;
                eye.zfar = 1000000.f;
                camera_set_view(eye,pov.location,pov.rotation,pov.fov,960.f/544.f);
                SweepHit hit;
                if (slot < 0) picture = "no row";
                else if (w.get_bool(a,"bHidden")) picture = "hidden";
                else if (!sphere_in_frustum(frustum_from_camera(eye,960.f/544.f),p,1000.f)) picture = "outside view";
                else if (!cast.live_npc(size_t(slot)).visible) picture = "not drawn";
                else if (me_trace::world_ray(player,pov.location,{p.x,p.y,p.z+150.f},0xa2286,hit) && hit.actor != a)
                    picture = "drawn behind a wall";
                else picture = "seen";
            }
            // Distinguish an intentional hover on station from a pilot stranded between air nodes.
            float nearest = 1.e9f;
            size_t cursor_node = 0;
            auto* volume = w.linker().find_class("Engine.VolumePathNode");
            while (auto* node = volume ? w.next_actor_of_class(volume, &cursor_node) : nullptr) {
                const auto q = w.get_vec(node,"Location");
                nearest = std::min(nearest,std::hypot(q.x-p.x,q.y-p.y,q.z-p.z));
            }
            std::fprintf(out.get(),
                "%d\tE%d\t%s\t%s\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%d\t%d\t%d\t%d\t%d"
                "\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%d\t%.1f\t%.1f\t%.1f\t%s\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%d\t%s\t%s"
                "\t%.2f\t%.2f\t%.2f\t%d\t%d\t%.2f\t%.2f\t%.2f\t%.0f\t%d\t%d\t%d\t%s\t%.2f\t%.2f\t%d\t%d\t%d\t%d\t%.2f\n",
                frame,game.active_zone_index(),checkpoint.c_str(),label(a).c_str(),
                double(p.x),double(p.y),double(p.z),double(v.x),double(v.y),double(v.z),
                double(acc.x),double(acc.y),double(acc.z),r.pitch,r.yaw,r.roll,int(w.get_byte(a,"Physics")),
                int(w.get_bool(a,"bHovering")),double(want.x),double(want.y),double(want.z),
                double(aim.x),double(aim.y),double(aim.z),int(w.get_byte(a,"AimWithThisSide")),
                double(w.get_float(a,"MaxAcceleration")),double(w.get_float(a,"MaxVelocity")),double(w.get_float(a,"Force")),
                state && state->state ? label(state->state).c_str() : "-",label(live(w,c,"MoveTarget")).c_str(),
                label(live(w,c,"ScriptedMoveTarget")).c_str(),label(live(w,c,"BestAttackNode")).c_str(),
                count(c,"AttackNodes"),count(c,"RouteCache"),label(live(w,c,"TargetActor")).c_str(),
                label(live(w,c,"Enemy")).c_str(),number(a,"NumberOfGunners"),label(gunner).c_str(),
                gs && gs->state ? label(gs->state).c_str() : "-",double(gp.x),double(gp.y),double(gp.z),
                gunner ? w.get_rot(gunner,"Rotation").yaw : 0,number(live(w,gunner,"Weapon"),"AmmoCount"),
                double(me.x),double(me.y),double(me.z),
                std::sqrt(double(d.x)*d.x+double(d.y)*d.y+double(d.z)*d.z),int(w.get_bool(a,"bHidden")),
                int(w.actor_render_visible(a)),slot,picture,
                captured ? drawn_off(w,game.characters(),slot) : -1,captured ? drawn_off(w,game.characters(),seat) : -1,
                all,bots,rounds,number(player,"Health"),double(nearest));
        }
    }
};
} // namespace amr::vita
