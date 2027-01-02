// ME_ROUTE_EVENTS=file: what happens around a film that the player may skip, one line for each event, in the
// format of the device log (tools/gates/scenes.py reads both):
//   device f=<frame> ev=<skip_input | matinee_seek | matinee_completed | film_seen | trace_full> id=<action or -> quad=- grid=- nomat=0
// A line says what the engine did, never what the route asked for.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>

#include "core/kismet.h"
#include "core/world.h"

namespace amr {
class RouteEvents {
public:
    RouteEvents() {
        const char* path = std::getenv("ME_ROUTE_EVENTS");
        if (!path) return;
        out_.reset(std::fopen(path, "w"));
        if (!out_) throw std::runtime_error(std::string("cannot write ") + path);
    }

    bool enabled() const { return bool(out_); }

    // Before the button and the tick of a frame. `film`: a film that may be skipped is playing.
    void before(World& w, int frame, bool film, bool skip_released) {
        if (!out_ || !w.kismet()) return;
        if (film && frame > until_) row(frame, "film_seen", "-");
        if (film) until_ = frame + 90;  // the end of the film comes some frames after the skip
        w.kismet()->set_trace(frame <= until_);  // the trace of a whole chapter does not fit
        if (skip_released) row(frame, "skip_input", "-");
    }

    void after(World& w, int frame) {
        if (!out_ || !w.kismet()) return;
        const auto& lines = w.kismet()->trace_lines();
        for (; next_ < lines.size(); ++next_) {
            const std::string& text = lines[next_].second;
            static const std::string seek = "matinee set position ", complete = "matinee complete ";
            if (!text.compare(0, complete.size(), complete)) row(frame, "matinee_completed", text.substr(complete.size()));
            else if (!text.compare(0, seek.size(), seek)) {
                const auto id = text.find(' ', seek.size());
                // Position 0 is the rewind of an action before it plays again, no skip.
                if (id != std::string::npos && std::strtof(text.c_str() + seek.size(), nullptr) > 0) row(frame, "matinee_seek", text.substr(id + 1));
            }
        }
        if (!full_ && lines.size() >= Kismet::kTraceLineLimit) full_ = true, row(frame, "trace_full", "-");
    }

private:
    void row(int frame, const char* event, const std::string& id) {
        // "Package.Class Name" of the trace becomes "Package.Name": one word in the line.
        const auto dot = id.find('.'), space = id.rfind(' ');
        const std::string word = dot < space && space != std::string::npos ? id.substr(0, dot + 1) + id.substr(space + 1) : id;
        std::fprintf(out_.get(), "device f=%d ev=%s id=%s quad=- grid=- nomat=0\n", frame, event, word.c_str());
    }

    struct Close { void operator()(FILE* f) const { if (f) std::fclose(f); } };
    std::unique_ptr<FILE, Close> out_;
    size_t next_ = 0;
    int until_ = -1;
    bool full_ = false;
};
}  // namespace amr
