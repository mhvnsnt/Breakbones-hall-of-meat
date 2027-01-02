#pragma once

#include <cstdint>

namespace amr {
class Linker;
class ConfigDb;

// Random labels, buttons, images, sliders and option buttons, random calls to them, and what each call did: what
// their components were told, what changed in them. tools/ui_tree_bench/widgets.py gives the same to the PC program.
int ui_widget_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// The same for tab controls with their buttons and pages, for tools/ui_tree_bench/tabs.py. ui_tab_bench.cpp
int ui_tab_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// Small functions that the others leave out, for tools/ui_tree_bench/rest.py. ui_rest_bench.cpp
int ui_rest_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// The same for lists that keep their elements from one order to the next, for tools/ui_tree_bench/lists.py. ui_list_bench.cpp
int ui_list_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// Random calls to a provider whose fields the scripts make, for tools/ui_tree_bench/fields.py. ui_field_bench.cpp
int ui_field_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// The bar of a time trial, for tools/ui_tree_bench/race.py. ui_race_bench.cpp
int ui_race_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// Random fields of the stores of texts and pictures, for tools/ui_tree_bench/texts.py. ui_field_bench.cpp
int ui_text_store_bench(Linker& linker, uint32_t seed, int count);
// The rows of the stores with random values, for tools/ui_tree_bench/rows.py. ui_field_bench.cpp
int ui_row_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// Random paths through random trees of providers, for tools/ui_tree_bench/paths.py. ui_field_bench.cpp
int ui_path_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count);
// The order in which the widgets of the open scenes are drawn, for tools/ui_tree_bench/draw.py. ui_draw_bench.cpp
int ui_draw_bench(Linker& linker, uint32_t seed, int count);
// What the interface asks about the player and the level, for tools/ui_tree_bench/game.py. ui_game_bench.cpp
int ui_game_bench(Linker& linker, uint32_t seed, int count);
// The cuts of a director track and the view of the player, for tools/ui_tree_bench/director.py. director_bench.cpp
int director_bench(Linker& linker, uint32_t seed, int count);
}  // namespace amr
