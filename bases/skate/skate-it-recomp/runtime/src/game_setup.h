#pragma once

// The released program contains no game code (SKATEIT_GAME_MODULE): it builds
// the game module from the player's disc once and loads it.
namespace game_setup {

// Moves to the data folder and loads the game, after setting it up if needed.
// Returns -1 to go on and play, otherwise the exit code. Used arguments are
// removed from argc/argv.
int start(int& argc, char** argv);

}  // namespace game_setup
