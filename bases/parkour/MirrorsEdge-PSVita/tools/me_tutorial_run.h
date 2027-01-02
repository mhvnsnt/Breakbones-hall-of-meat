#pragma once
#include "automation/route.h"

// The training chapter for me_auto_player: PACK is the data root of SP00, STAGE the directory of its cook.
// `from` is a lesson: the opening is played, then the game starts that lesson as its own restart does.
int run_tutorial(const char* pack, const char* stage, const std::vector<route::Step>& steps,
                 const std::string& table, const std::string& from);
