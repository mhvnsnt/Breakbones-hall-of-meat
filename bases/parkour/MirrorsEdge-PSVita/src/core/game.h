// Game startup in the engine's order: the GameInfo, InitGame, BeginPlay, then
// the local player's PreLogin / Login / PostLogin and RestartPlayer.
//
// The order and the events come from the game's cooked script
// (Engine.GameInfo.InitGame, .PreLogin, .Login, .PostLogin, .RestartPlayer,
// .FindPlayerStart, .SpawnDefaultPawnFor, Engine.Controller.Possess) and from
// the vanilla UGameEngine::LoadMap sequence. docs/ENGINE_NATIVES.md records
// each step with the function it comes from.
#pragma once

#include <string>
#include <vector>

namespace amr {

struct Object;
class LocalPlayer;
class Vm;
class World;

struct GameStartup {
    std::string game_class;          // path read from GameInfo.DefaultGameType
    Object* game = nullptr;          // WorldInfo.Game
    Object* player_controller = nullptr;
    Object* pawn = nullptr;
    Object* player_start = nullptr;  // the PlayerStart RestartPlayer used
    Object* local_player = nullptr;  // Engine.LocalPlayer, PlayerController.Player
    Object* player_input = nullptr;  // Engine.PlayerController.PlayerInput
    Object* player_camera = nullptr; // Engine.PlayerController.PlayerCamera
    std::string options;             // URL options given to InitGame/Login
    std::string error;               // last ErrorMessage an event returned
    std::vector<std::string> steps;  // "GameInfo: spawned X", in order
};

// Runs the game part of UGameEngine::LoadMap on an adopted level. The level
// actors must exist; `World::begin_play` is called here, after InitGame, as the
// engine does. When `local_player` is given it is created between Login and
// PostLogin (the engine's local-player spawn owns that window), so the camera
// exists before RestartPlayer asks for it. A missing event is not an error;
// script errors are counted in World::event_errors().
GameStartup start_game(World& world, Vm& vm, const std::string& options = "?Name=Player",
                       LocalPlayer* local_player = nullptr);

}  // namespace amr
