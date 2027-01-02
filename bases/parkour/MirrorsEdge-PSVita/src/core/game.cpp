// Game startup in the engine's order (game.h).
#include "game.h"
#include "checkpoint_runtime.h"
#include "config.h"

#include <cstring>
#include <string>
#include <vector>

#include "kismet.h"
#include "linker.h"
#include "live_camera.h"
#include "matinee.h"
#include "names.h"
#include "player.h"
#include "props.h"
#include "vm.h"
#include "world.h"

namespace amr {
namespace {

Property* parm_of(Function* fn, const char* name) {
    if (!fn) return nullptr;
    Property* p = fn->find_prop(names().make(name));
    return p && (p->prop_flags & CPF_Parm) ? p : nullptr;
}

void put_str_parm(Function* fn, uint8_t* parms, const char* name, const std::string& v) {
    if (Property* p = parm_of(fn, name))
        str_set(*reinterpret_cast<ScriptArray*>(parms + p->offset), v);
}

std::string get_str_parm(Function* fn, const uint8_t* parms, const char* name) {
    Property* p = parm_of(fn, name);
    if (!p) return {};
    return str_get(*reinterpret_cast<const ScriptArray*>(parms + p->offset));
}

void put_object_parm(Function* fn, uint8_t* parms, const char* name, Object* v) {
    if (Property* p = parm_of(fn, name)) std::memcpy(parms + p->offset, &v, sizeof v);
}

Object* get_object_parm(Function* fn, const uint8_t* parms, const char* name) {
    Property* p = parm_of(fn, name);
    Object* v = nullptr;
    if (p) std::memcpy(&v, parms + p->offset, sizeof v);
    return v;
}

Object* get_object_prop(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    Object* v = nullptr;
    if (p && p->pk == PropKind::Object) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

std::string value_of_str_prop(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return {};
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}

// GameInfo.DefaultGameType (config string) names the class, exactly as
// UGameInfo::GetDefaultGameClassPath reads it. Empty or unresolved falls back
// to Engine.GameInfo so the level still starts.
Class* pick_game_class(Linker& lk, World& world, const std::string& options, GameStartup* out) {
    Class* base = lk.find_class("Engine.GameInfo");
    if (lk.profile() == GameProfile::MirrorsEdge) {
        // UGameEngine::LoadMap: the address can name the game mode, "?Game=TdGame.TdMenuGameInfo".
        if (const auto at = NameTable::lower(options).find("?game="); at != std::string::npos) {
            const auto name = options.substr(at + 6, options.find('?', at + 6) - at - 6);
            if (auto* cls = lk.find_class(name); cls && base && class_is_a(cls, base)) {
                out->game_class = cls->path();
                out->steps.push_back("game class: " + out->game_class + " (option)");
                return cls;
            }
        }
        const auto* config = world.game_config();
        const auto* wi = world.world_info();
        const auto* file = config ? config->file("Game.ini") : nullptr;
        if (file && wi && wi->package) {
            for (const auto& section : file->sections) {
                const auto* map = section.find("FileName");
                const auto* mode = section.find("GameMode");
                if (!map || !mode || NameTable::lower(map->value) != NameTable::lower(wi->package->name()))
                    continue;
                auto* cls = lk.find_class(mode->value);
                if (!cls || !base || !class_is_a(cls, base)) break;
                out->game_class = cls->path();
                out->steps.push_back("game class: " + out->game_class + " (" + section.name + ")");
                return cls;
            }
        }
        out->error = "no loaded GameMode for the PC map";
        return nullptr;
    }
    std::string path = base && base->cdo ? value_of_str_prop(base->cdo, "DefaultGameType") : "";
    if (path.empty() || path == "None") path = "Engine.GameInfo";
    out->game_class = path;
    Class* cls = lk.find_class(path);
    auto is_game_info = [&](Class* c) {
        for (; c; c = c->super_class())
            if (c == base) return true;
        return false;
    };
    if (!cls || !is_game_info(cls)) {
        out->error = "DefaultGameType \"" + path + "\" is not a loaded GameInfo class";
        out->steps.push_back("game class: " + path + " not usable, falling back to Engine.GameInfo");
        cls = base;
        out->game_class = cls ? cls->path() : "";
    } else {
        out->steps.push_back("game class: " + path + " (GameInfo.DefaultGameType)");
    }
    return cls;
}

}  // namespace

GameStartup start_game(World& world, Vm& vm, const std::string& options,
                       LocalPlayer* local_player) {
    GameStartup out;
    out.options = options;
    Linker& lk = vm.linker();
    Object* wi = world.world_info();

    // W2 boots offline: cooked PostBeginPlay/AddCheats needs NM_Standalone.
    // Preserve the established listen-server emulation of the older routes,
    // where it also supports the legacy RestartPlayer path.
    const bool standalone = lk.profile() == GameProfile::MirrorsEdge ||
        (wi && wi->package && wi->package->name() == "Chapter1_W2_P");
    world.set_byte(wi, "NetMode", standalone ? 0 : 2);

    Class* game_class = pick_game_class(lk, world, options, &out);
    if (!game_class) {
        if (out.error.empty()) out.error = "no Engine.GameInfo class in the linked packages";
        return out;
    }

    // Spawn the GameInfo, then publish it as WorldInfo.Game, before InitGame:
    // Engine.GameInfo.InitGame spawns the BroadcastHandler, AccessControl and
    // checkpoint manager through Engine.Actor.Spawn, and those read the game.
    std::string why;
    Vec3 zero{0.f, 0.f, 0.f};
    Rot3 no_rot{0, 0, 0};
    out.game = world.spawn(game_class, nullptr, Name{}, zero, no_rot, nullptr, &why);
    if (!out.game) {
        out.error = "could not spawn " + game_class->path() + ": " + why;
        return out;
    }
    out.steps.push_back("spawned " + out.game->path() + " (Engine.Actor.Spawn)");
    // WorldInfo.Game is a WorldInfo property, not an Actor one: write it on the
    // object's own class (World::set_object only searches Engine.Actor).
    if (wi && wi->props && wi->cls) {
        Property* gp = wi->cls->find_prop(names().make("Game"));
        if (gp && gp->pk == PropKind::Object) {
            Object* game = out.game;
            store_reference(wi, gp->offset, game);
        }
    }
    out.steps.push_back("WorldInfo.Game = " + out.game->path());

    world.prepare_begin_play();

    // Engine.GameInfo.InitGame(Options, out ErrorMessage). The host passes every
    // parameter, including optionals, because a host call does not run the
    // compiled default-value prologue.
    world.event_parms(
        out.game, "InitGame",
        [&](Function* fn, uint8_t* p) { put_str_parm(fn, p, "Options", options); },
        [&](Function* fn, const uint8_t* p) { out.error = get_str_parm(fn, p, "ErrorMessage"); });
    out.steps.push_back("InitGame");
    if (!out.error.empty()) return out;

    if (world.checkpoint_boot) checkpoint_apply_game(world, out.game, *world.checkpoint_boot);

    // Engine.GameInfo.InitGameReplicationInfo: ReceivedGameClass on the game
    // replication info; it is None here and the script guards the context.
    world.event(out.game, "InitGameReplicationInfo");
    out.steps.push_back("InitGameReplicationInfo");

    // UWorld::BeginPlay: PreBeginPlay on every actor, then PostBeginPlay and
    // SetInitialState. GameInfo.PostBeginPlay spawns the game-specific helpers.
    world.begin_play();
    out.steps.push_back("BeginPlay on " + std::to_string(world.actors().size()) + " actors");

    // UWorld::SpawnPlayActor for the local player: PreLogin, Login, PostLogin.
    world.event_parms(
        out.game, "PreLogin",
        [&](Function* fn, uint8_t* p) {
            put_str_parm(fn, p, "Options", options);
            put_str_parm(fn, p, "Address", "127.0.0.1");
        },
        [&](Function* fn, const uint8_t* p) { out.error = get_str_parm(fn, p, "ErrorMessage"); });
    out.steps.push_back("PreLogin");
    if (!out.error.empty()) return out;

    world.event_parms(
        out.game, "Login",
        [&](Function* fn, uint8_t* p) {
            put_str_parm(fn, p, "Portal", "");
            put_str_parm(fn, p, "Options", options);
            // UniqueId stays zero: there is no online subsystem or signed-in user.
        },
        [&](Function* fn, const uint8_t* p) {
            out.error = get_str_parm(fn, p, "ErrorMessage");
            out.player_controller = get_object_parm(fn, p, "ReturnValue");
        });
    out.steps.push_back("Login");
    if (!out.player_controller) {
        if (out.error.empty()) out.error = "Login returned no PlayerController";
        return out;
    }
    out.steps.push_back("Login spawned " + out.player_controller->path());

    // The engine's local-player spawn sits between Login and PostLogin: it
    // creates the ULocalPlayer, points PlayerController.Player at it, and the
    // controller creates PlayerInput (InitInputSystem) and PlayerCamera
    // (SpawnPlayerCamera). PostLogin's RestartPlayer needs the camera: Alice's
    // SpawnDefaultPawnFor calls NewPlayer.PlayerCamera.InitializeFor(pawn).
    if (local_player) {
        std::string why;
        if (!local_player->create(out.player_controller, &why)) {
            out.error = "could not create the local player: " + why;
            out.steps.push_back("local player: " + why);
            return out;
        }
        out.local_player = local_player->object();
        out.player_input = local_player->player_input();
        out.player_camera = local_player->player_camera();
        out.steps.push_back("local player " + out.local_player->path() + " (Player), input " +
                            out.player_input->path() + ", camera " + out.player_camera->path());
        // The director tracks of the map move the view of every local player (0x00e42290).
        if (lk.profile() == GameProfile::MirrorsEdge && !director_tracks_off && world.kismet() && world.kismet()->matinee())
            world.kismet()->matinee()->directed_player = out.player_controller;
    }

    world.event_parms(
        out.game, "PostLogin",
        [&](Function* fn, uint8_t* p) {
            put_object_parm(fn, p, "NewPlayer", out.player_controller);
        });
    out.steps.push_back("PostLogin");

    // PostLogin calls RestartPlayer unless the match is delayed. If it did not,
    // call it the way GameInfo.StartMatch would, so the level always ends with
    // a possessed pawn.
    Object* pc = out.player_controller;
    out.pawn = get_object_prop(pc, "Pawn");
    if (!out.pawn) {
        world.event_parms(
            out.game, "RestartPlayer",
            [&](Function* fn, uint8_t* p) { put_object_parm(fn, p, "NewPlayer", pc); });
        out.steps.push_back("RestartPlayer (PostLogin did not spawn a pawn)");
        out.pawn = get_object_prop(pc, "Pawn");
    } else {
        out.steps.push_back("RestartPlayer (inside PostLogin)");
    }
    out.player_start = get_object_prop(pc, "StartSpot");
    return out;
}

}  // namespace amr
