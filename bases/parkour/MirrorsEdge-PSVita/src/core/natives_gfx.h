// GFxUI natives: the script-side contract of Scaleform without a Scaleform
// runtime. Each GFxMovie object (a movie player) gets a variable store, an
// open/close state and a call log; ActionScriptVoid paths and Invoke methods
// are recorded per movie so the first level's UI traffic can be measured.
// Nothing is drawn. Registered after natives_engine.cpp so these definitions
// win over the logged stubs (Start, Advance, SetFocus, ActionScriptVoid).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_set>

namespace amr {

class Vm;
class ObjectSet;
struct Object;

// One GFxMovie's script-visible state.
struct GfxMovieState {
    std::string movie;   // MovieInfo asset path, or the object path
    bool open = false;
    bool paused = false;
    bool focused = false;
    bool capture_input = false;
    float clock = 0.f;
    int viewport_x = 0, viewport_y = 0, viewport_w = 1280, viewport_h = 720;
    int stage_w = 1280, stage_h = 720;
    std::map<std::string, std::string> strings;
    std::map<std::string, float> numbers;
    std::map<std::string, bool> bools;
    std::map<std::string, Object*> objects;
};

// Measurements for the report. Every map is keyed by movie (the MovieInfo
// asset path) unless the name says otherwise.
struct GfxStats {
    std::map<std::string, uint64_t> native_calls;      // native entry point name
    std::map<std::string, uint64_t> callers;          // UnrealScript function
    std::map<std::string, uint64_t> movie_callers;    // "movie|script function"
    std::map<std::string, uint64_t> starts;            // movie
    std::map<std::string, uint64_t> closes;            // movie
    std::map<std::string, uint64_t> action_script;     // "movie|_root.path"
    std::map<std::string, uint64_t> invokes;           // "movie|method"
    std::map<std::string, uint64_t> fscommands;        // "cmd|arg"
    uint64_t total_native_calls = 0;
};

// Registers every GFxUI native that exists in the linked packages. Returns the
// number of functions registered.
int register_gfx_natives(Vm& vm);
// Number of functions the last register_gfx_natives call found in the packages.
int gfx_registered_count();

// The process-wide store and counters. Reset clears both (tests and tools).
GfxStats& gfx_stats();
std::map<std::string, GfxMovieState>& gfx_movies();
void gfx_reset();
void gfx_forget_objects(const ObjectSet& removed);
void gfx_clear_objects();

// The movie a GFxMovie object plays: its MovieInfo asset path when it has one.
std::string gfx_movie_name(Object* movie_object);

}  // namespace amr
