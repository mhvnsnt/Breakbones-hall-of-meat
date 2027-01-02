#pragma once
#include <functional>
#include <map>
#include <string>

#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/props.h"
#include "core/world.h"

namespace pcbench {
struct Bench {
    amr::World& world;
    amr::Vm& vm;
    Bench(amr::World& w, amr::Vm& v) : world(w), vm(v) {}
    std::map<std::string, amr::Object*> objects;
    amr::Object* object(const std::string& label) const;
    // An argument, a return value or the record of a call. The reference stays valid.
    uint32_t& loose(const std::string& key);
    const uint32_t* given(const std::string& key) const;
    bool has(const std::string& key) const { return given(key) != nullptr; }
    void event(const std::string& name);
    // For a script function that a case must answer: it gets what ours writes into the arguments and reads from them.
    using Write = std::function<void(amr::Function*, uint8_t*)>;
    using Read = std::function<void(amr::Function*, const uint8_t*)>;
    std::function<void(amr::Object*, const char* name, const Write&, const Read&)> answer;
    // The numbers that a script receives: event.SetMove.NewMove, event.Slide.EndTarget+4. The case names those it compares.
    void arguments(amr::Object* self, const std::string& name, const std::function<void(amr::Function*, uint8_t*)>& in);
    std::function<void(const std::string&)> on_event;  // what a script does when it hears it
    std::function<void(const char* name)> seen;  // for a script function without arguments: what it does to the case
    // Optional: sees the parameters of an event. The bench counts it all the same.
    std::function<void(const std::string& name, amr::Object* self, const Write& fill)> heard;
    std::vector<std::string> counted;  // the events that `heard` puts into an output of its own
    // What stands for the script of an event, with its parameters.
    std::map<std::string, std::function<void(amr::Object*, amr::Function*, const uint8_t*)>> scripts;
    float& number(const std::string& key) { return reinterpret_cast<float&>(loose(key)); }

private:
    std::map<std::string, uint32_t> loose_;
};
extern Bench* current;
// Called once for a case, gives the function to call for each row.
using Maker = std::function<std::function<void()>(Bench&)>;
struct Register { Register(const char* name, Maker make); };
}  // namespace pcbench
