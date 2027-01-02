#pragma once
// The events of the engine that a check of the picture and of the sound needs. The engine says them where it
// does them. Without a listener an event costs one test.
#include <string>

namespace amr {

struct Object;

struct EngineEvents {
    virtual ~EngineEvents() = default;
    // `object` is null when the event has none.
    virtual void event(const char* marker, Object* object) = 0;
};

inline EngineEvents* engine_events = nullptr;

inline void engine_event(const char* marker, Object* object = nullptr) {
    if (engine_events) engine_events->event(marker, object);
}

}  // namespace amr
