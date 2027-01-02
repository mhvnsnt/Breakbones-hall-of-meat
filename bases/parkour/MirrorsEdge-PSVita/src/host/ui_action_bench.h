#pragma once

#include <cstdint>

namespace amr {
class Linker;
struct ConfigDb;

// Random operations of the menus on settings, chapters, checkpoints and option buttons, and what ours did with them,
// for tools/ui_tree_bench/actions.py.
int ui_action_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
}  // namespace amr
