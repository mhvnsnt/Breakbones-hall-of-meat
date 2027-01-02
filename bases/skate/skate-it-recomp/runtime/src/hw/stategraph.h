#pragma once
#include <cstdint>
#include <string>
#include <vector>

// The skater's action and motion state graphs (data/state/*.stategraph):
// changes made in memory when the game loads them.
namespace stategraph {

struct Options {
    // Late (mid-air) flips. The game has scoring, trick book entries and input
    // rules for them, but no motion state that performs one.
    bool late_flips = false;
    // Tricks and manuals can start from everything done while riding (pushing,
    // braking, landing, bumps, the shuffle into switch), not only from some.
    bool responsive = false;
    // The board touching something in the middle of a flip makes the skater fall
    // (the game has this rule for grabs only).
    bool flip_falls = false;
};

// Returns false and leaves `data` alone if the file isn't one of the graphs or
// looks different than expected.
bool patch(const std::string& path, std::vector<uint8_t>& data, const Options& opt);

}  // namespace stategraph
