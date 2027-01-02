// Interface between the released program and the game module the setup builds
// from the player's disc (see tools/game_module.py).
#pragma once
#include "ppc_context.h"

struct GameModule {
    const PPCFuncEntry* functions;
    size_t function_count;
    const PPCSymbol* symbols;
    size_t symbol_count;
    const PPCFunc* originals;  // game functions behind the native replacements
};
typedef void (*GameModuleEntry)(void* const* host, GameModule* module);

#ifdef _WIN32
#define GAME_MODULE_EXPORT extern "C" __declspec(dllexport)
#else
#define GAME_MODULE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

void link_game_module(GameModuleEntry entry);
