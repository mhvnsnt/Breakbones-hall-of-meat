#pragma once

#include "core/me_rigid_body.h"

// Every loose prop with its body for the length of a case, whatever the program starts with.
struct LooseNewWay {
    bool before = amr::loose_old;
    LooseNewWay() { amr::loose_old = false; }
    ~LooseNewWay() { amr::loose_old = before; }
};
