#pragma once
#include "route.h"
#include <cstdio>
#include <array>
#include <map>
#include <set>

namespace route {
// Keep hidden actors in the observations. Only a visible actor requires a draw.
struct DrawAudit {
    int checked = 0, hidden = 0, missing = 0;
    const char* observe(bool actor_hidden, bool drawn) {
        ++checked;
        if (actor_hidden) {
            ++hidden;
            return "hidden";
        }
        if (drawn) return "drawn";
        ++missing;
        return "missing";
    }
};

// One row on each transition and minute, plus a terminal row even on a timeout.
// Unknown metrics use -1. A reference comparison must preserve that distinction.
struct Report {
    int actors = 0, enemies = 0, scripts = 0, natives = 0, actions = 0, streaming = 0;
    // Count fallback diagnostics separately from missing implementations.
    std::map<std::string,int> dispatched;
    std::set<std::string> left_out;  // actions that the engine skips by decision
    std::map<std::string,int> left_out_seen;
    int handled_actions = 0, missing_draws = -1;
    // Sweeps of a pawn that end deeper in a hull, or that a hull stops although the way out is free (tools/hull_watch.h).
    int hull_sinks = -1, hull_held = -1;
    void action_counts(const std::map<std::string,std::map<std::string,int>>& stops) {
        actions = handled_actions = 0;
        left_out_seen.clear();
        for (const auto& entry : stops) {
            int raw = 0, latent = 0;
            for (const auto& reason : entry.second) {
                if (reason.first == "action " + entry.first + " is not simulated") raw += reason.second;
                if (reason.first == "latent action needs a system this runtime does not have")
                    latent += reason.second;
            }
            if (left_out.count(entry.first)) {
                if (const int seen = std::max(raw,latent)) left_out_seen[entry.first] = seen;
                continue;
            }
            // One activation can take both fallbacks. An unimplemented latent
            // update still fails even if the activation itself was handled.
            const auto observed = dispatched.find(entry.first);
            const int covered = observed == dispatched.end() ? 0 : std::min(raw,observed->second);
            handled_actions += covered;
            actions += std::max(raw-covered,latent);
        }
    }
    // The pedestrians are off by default (core/crowd.h). Only then their spawners do not fail a route, and the end of the
    // route says so.
    static bool crowd_spawner(const std::string& cls) {
        return cls == "TdGame.SeqAct_TdCrowdSpawner" || cls == "Engine.SeqAct_CrowdSpawner";
    }
    void crowd(bool on) { if (!on) left_out.insert({"TdGame.SeqAct_TdCrowdSpawner","Engine.SeqAct_CrowdSpawner"}); }
    std::string left_out_line() const {
        std::string line;
        for (const auto& [name, times] : left_out_seen)
            line += (line.empty() ? "left out: " : ", ") + std::string(crowd_spawner(name) ? "crowd off, " : "") + name + " " +
                    std::to_string(times);
        return line;
    }
    int order = 0, frame = 0, zone = -1, hz;
    bool was_dead = false;
    long long memory = -1, cdram = -1, heap = -1, gap = -1;
    float count_ms = -1;  // of the frame that wrote the row: what the counts for it took. A real play does not have them
    std::string last, absent;
    std::vector<std::string> expected;
    size_t reached = 0;
    FILE* out;
    using Pose = std::array<float,6>;
    std::map<std::string,Pose> initial;
    std::set<std::string> doors, lifts, moved;

    Report(FILE* file, int rate, const std::vector<Step>& steps, const std::string& start)
        : hz(rate), out(file) {
        if (!out) throw std::runtime_error("cannot create route table");
        for (auto& s : steps) if (s.op == "check" && (s.name == start || !expected.empty()))
            expected.push_back(s.name);
        absent = absent_after_resume(steps,start);
        std::fprintf(out,"frame\thz\tzone\tcheckpoint\tline\tx\ty\tz\tmove\torder_errors\tscripts\tnatives\tactions\tstreaming\tactors\tenemies\tdoors\tlifts\tmovers\tstalled_ms\tmemory_bytes\tdeaths\tplanned\tcdram_free\theap_used\tgap_us\thandled_actions\tmissing_draws\thull_sinks\thull_held\tcount_ms\tresult\n");
    }
    void track(const std::string& name, std::string kind, Pose pose) {
        auto [it, fresh] = initial.emplace(name,pose);
        if (fresh || moved.count(name)) return;
        bool changed = false;
        for (int i=0; i<6; ++i) changed |= std::abs(it->second[i]-pose[i]) > 1;
        if (!changed) return;
        moved.insert(name);
        for (auto& c : kind) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
        if (kind.find("door") != std::string::npos) doors.insert(name);
        else if (kind.find("elev") != std::string::npos || kind.find("lift") != std::string::npos)
            lifts.insert(name);
    }
    bool checkpoint(const std::string& cp) {
        if (cp.empty() || cp == last) return false;
        last = cp;
        if (!absent.empty() && reached < expected.size() && expected[reached] == absent && cp != absent) ++reached;
        if (reached == expected.size() || cp != expected[reached]) ++order;
        else ++reached;
        return true;
    }
    // Only spend a full census on frames that will produce a table row.
    bool begin_frame(const View& v, int current_zone, bool done) {
        const bool changed = checkpoint(v.checkpoint) || zone != current_zone || was_dead != v.dead;
        zone = current_zone;
        was_dead = v.dead;
        return changed || done || !(frame % (60*hz));
    }
    bool failed(const Player& p, bool timed = false) const {
        return (timed ? reached == 0 : (!p.done() || reached != expected.size())) || !p.failure.empty() || order ||
               scripts > 0 || natives > 0 || actions > 0 || streaming > 0 || missing_draws > 0 || hull_sinks > 0 || hull_held > 0 || actors <= 0 ||
               p.max_stale >= hz*5 || memory <= 0 || p.deaths != p.planned;
    }
    void row(const View& v, const Player& p, bool end, bool timed = false) {
        std::fprintf(out,"%d\t%d\t%d\t%s\t%d\t%.1f\t%.1f\t%.1f\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%u\t%d\t%lld\t%d\t%d\t%lld\t%lld\t%lld\t%d\t%d\t%d\t%d\t%.1f\t%s\n",
            frame,hz,zone,v.checkpoint.c_str(),p.line(),v.x,v.y,v.z,v.move,order,scripts,natives,actions,
            streaming,actors,enemies,unsigned(doors.size()),unsigned(lifts.size()),unsigned(moved.size()),
            int(1000LL*p.max_stale/hz),memory,p.deaths,p.planned,cdram,heap,gap,handled_actions,missing_draws,hull_sinks,hull_held,count_ms,
            !end ? "running" : failed(p,timed) ? "fail" : timed ? "window" : "pass");
        std::fflush(out);
    }
};
} // namespace route
