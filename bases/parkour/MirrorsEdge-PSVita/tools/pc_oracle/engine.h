// Just enough of the UE3 v536 object model to read and call script-visible
// state in MirrorsEdge.exe (GOG 41238, SHA-256 58de3df2...). Offsets other
// than the globals are measured from live reflection data, not assumed.
#pragma once
#include "guard.h"
#include <string>

namespace oracle {
struct Vec { float x, y, z; };
struct Rot { int32_t pitch, yaw, roll; };
struct Name { int32_t index, number; };
struct TArrayRaw { uint32_t* data; int32_t num, max; };
using Obj = uint8_t;

constexpr uint32_t kObjects = 0x0204a344, kNames = 0x0204e7d8;
constexpr uint32_t kEngineTickSlot = 0x01ced120 + 0x114;  // UTdGameEngine::Tick
constexpr uint32_t kWorld = 0x01ffbca4, kFarMoveActor = 0x00c15290, kExecSetLocation = 0x00ad6e70;
constexpr int kProcessEvent = 61, kPerformPhysics = 121, kPhysFalling = 126, kPhysWalking = 127, kStepUp = 132;
constexpr int kInputKey = 71;                         // UInput::InputKey slot
constexpr uint32_t kPlayerInputKey = 0x00c1c3c0;      // UPlayerInput::InputKey

template<class T> T& at(Obj* o, int offset) { return *reinterpret_cast<T*>(o + offset); }

struct Reflection {
    bool ready = false;
    int outer = 0x28, name = 0x2c, cls = 0x34;
    int next = 0, super = 0, children = 0, offset = 0, mask = 0;
    bool measure();
    std::string text(Name n) const;
    Name find_name(const char* text) const;  // index -1 when absent
    std::string name_of(Obj* o) const;
    std::string path_of(Obj* o) const;
    bool is_a(Obj* o, const char* class_name) const;
    // Offset of a property, searched from the object's class upwards.
    int prop(Obj* o, const char* property, uint32_t* bit = nullptr) const;
    Obj* function(Obj* o, const char* name) const;
    Obj* actor(const std::string& name) const;  // by object name, in the persistent level
};
extern Reflection g_ref;
bool readable(const void* p, size_t n);
// Calls a native script function with literal arguments, through the same
// exec entry point as bytecode does.
struct Args {
    uint8_t code[96]; int n = 0;
    Args& flag(bool v) { code[n++] = v ? 0x27 : 0x28; return *this; }
    Args& number(float v) { code[n++] = 0x1e; memcpy(code + n, &v, 4); n += 4; return *this; }
};
bool call_native(Obj* self, const char* function, Args args);
inline TArrayRaw& objects() { return *reinterpret_cast<TArrayRaw*>(kObjects); }
}  // namespace oracle
