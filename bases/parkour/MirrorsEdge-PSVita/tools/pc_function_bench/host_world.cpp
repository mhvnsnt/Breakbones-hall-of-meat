// The linker of macOS has no --wrap. This is the world without its two event functions, which host.cpp gives.
#ifdef __APPLE__
#define event event_of_the_game
#define event_parms event_parms_of_the_game
#include "core/world.cpp"
namespace pcbench {
bool real_event_parms(amr::World& w, amr::Object* self, const char* name, const std::function<void(amr::Function*, uint8_t*)>& in,
                      const std::function<void(amr::Function*, const uint8_t*)>& out, bool native) {
    return w.event_parms(self, name, in, out, native);
}
}
#endif
