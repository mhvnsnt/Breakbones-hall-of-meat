#include "checkpoint_runtime.h"
// The shared engine scenario (scenario.h).
#include "scenario.h"
#include "activation_bundle.h"

#include <ctime>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "animtree.h"
#include "audio_runtime.h"
#include "body_blob.h"
#include "cache_hash.h"
#include "config.h"
#include "game.h"
#include "instance.h"
#include "kismet.h"
#include "linker.h"
#include "movement.h"
#include "natives_gfx.h"
#include "names.h"
#include "natives_engine.h"
#include "native_retention.h"
#include "package.h"
#include "particle_life.h"
#include "particle_source.h"
#include "player.h"
#include "props.h"
#include "streaming.h"
#include "world.h"
#include "actor_collision.h"
#include "collision_cook.h"
#include "level_collision.h"
#include "async_level_loader.h"
#include "checkpoint.h"
#include "natives_kynapse.h"
#include "core/sphinx/world_service.h"
#include "detmath.h"

namespace amr {
namespace {

const char* const kDefaultScriptPackages[] = {
    "Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
};
const char* const kDefaultLevels[] = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};

// printf into a std::string. The first pass uses a stack buffer; a longer line
// is formatted again into a heap buffer of the size vsnprintf reported, so no
// line is truncated (the host printed with printf and never truncated).
std::string format(const char* fmt, ...) {
    char stack[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(stack, sizeof stack, fmt, ap);
    va_end(ap);
    if (n < 0) return std::string();
    if (size_t(n) < sizeof stack) return std::string(stack, size_t(n));
    std::vector<char> buf(size_t(n) + 1);
    va_start(ap, fmt);
    std::vsnprintf(buf.data(), buf.size(), fmt, ap);
    va_end(ap);
    return std::string(buf.data(), size_t(n));
}


std::string checkpoint_pack_identity(const std::string& packages) {
    const auto slash = packages.find_last_of("/:");
    const auto root = slash == std::string::npos ? std::string(".") : packages.substr(0, slash);
    if (auto id = read_pack_stamp(root + "/pack-id"); !id.empty()) return id;
    // Unsealed development packs have no manifest. Bind those saves to this
    // directory and its script packages, rather than treating every such
    // pack as interchangeable.
    Sha256 identity;
    identity.update(packages.data(), packages.size());
    for (const char* name : kDefaultScriptPackages) {
        uint64_t size = 0;
        Sha256Digest content{};
        if (!sha256_file(packages + "/" + name + ".upk", &size, &content)) return {};
        identity.update(content.data(), content.size());
    }
    return "dev:" + sha256_hex(identity.digest());
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(b, e - b);
}

// One startup phase's package reads: the card bytes (readahead included), the
// bytes the parsers served from them, the reads' size histogram and the wall
// time spent inside PackageFile::read(). A phase with no reads prints nothing.
void log_io(ScenarioHost& host, const char* phase, const IoCounters& before) {
    const IoCounters d = io_delta(before);
    if (d.requests == 0) return;
    const double mb = 1024.0 * 1024.0;
    host.log(format("io %-11s %6llu reads %8.2f MB card, %8.2f MB served "
                    "(%4.1f%% of card), %8.1f ms in read (%5.2f MB/s), %llu hits %llu jumps; "
                    "sizes %s",
                    phase, static_cast<unsigned long long>(d.reads),
                    double(d.disk_bytes) / mb, double(d.served_bytes) / mb,
                    d.disk_bytes ? 100.0 * double(d.served_bytes) / double(d.disk_bytes) : 0.0,
                    double(d.read_us) / 1000.0,
                    d.read_us ? double(d.disk_bytes) / mb / (double(d.read_us) / 1e6) : 0.0,
                    static_cast<unsigned long long>(d.window_hits),
                    static_cast<unsigned long long>(d.jump_reads), io_histogram(d).c_str()));
}

void log_native_asset_memory(ScenarioHost& host, const Linker& lk, const char* phase) {
    const auto anim = animtree_asset_memory(lk);
    const auto collision = collision_native_asset_memory(lk);
    auto log_class = [&](const char* name, const AnimAssetClassMemory& row) {
        host.log(format("native assets %s %s retained %llu exports, %llu cooked bytes, "
                        "%llu resident cooked bytes, %llu decoded exports, %llu decoded bytes",
                        phase, name, static_cast<unsigned long long>(row.retained),
                        static_cast<unsigned long long>(row.cooked_bytes),
                        static_cast<unsigned long long>(row.retained_bytes),
                        static_cast<unsigned long long>(row.decoded),
                        static_cast<unsigned long long>(row.decoded_bytes)));
    };
    log_class("AnimSequence", anim.sequence);
    log_class("SkeletalMesh", anim.mesh);
    host.log(format("native assets %s decoded terrain %llu bytes, breakable mesh %llu bytes",
                    phase, static_cast<unsigned long long>(collision.terrain_bytes),
                    static_cast<unsigned long long>(collision.breakable_mesh_bytes)));
    for (const auto& pkg : lk.packages()) {
        std::map<std::string, size_t> retained;
        for (size_t i = 0; i < pkg->exports().size(); ++i) {
            const size_t bytes = pkg->retained_native_export_bytes(i);
            if (bytes) retained[pkg->class_name_of_export(i)] += bytes;
        }
        for (const auto& entry : retained)
            host.log(format("native package %s %s %s retained %llu bytes, released %d",
                            phase, pkg->name().c_str(), entry.first.c_str(),
                            static_cast<unsigned long long>(entry.second), int(pkg->released())));
        const auto row = collision_native_asset_memory(*pkg);
        if (row.terrain_bytes || row.breakable_mesh_bytes)
            host.log(format("native package %s %s decoded Terrain %llu bytes, StaticMesh %llu bytes",
                            phase, pkg->name().c_str(), static_cast<unsigned long long>(row.terrain_bytes),
                            static_cast<unsigned long long>(row.breakable_mesh_bytes)));
    }
}

// One startup phase's AMB1 work: the sections it decoded (one sequential read
// each) and the export bodies it served from them. A phase that used no blob
// prints nothing.
void log_blob(ScenarioHost& host, const char* phase, const BodyBlobCounters& before) {
    const BodyBlobCounters d = body_blob_delta(before);
    std::string sections;
    for (int s = 0; s < kBlobSections; ++s) {
        if (!d.sections[s]) continue;
        if (!sections.empty()) sections += ", ";
        sections += format("%s %llu reads %.2f MB stored %.2f MB raw, %.1f + %.1f ms",
                           body_blob_section_name(s),
                           static_cast<unsigned long long>(d.sections[s]),
                           double(d.stored[s]) / 1048576.0, double(d.raw[s]) / 1048576.0,
                           double(d.read_us[s]) / 1000.0, double(d.decode_us[s]) / 1000.0);
    }
    if (sections.empty() && d.bodies == 0 && d.misses.empty()) return;
    host.log(format("body blob  %-11s %s%s%llu bodies, %.2f MB served%s%s", phase,
                    sections.c_str(), sections.empty() ? "" : "; ",
                    static_cast<unsigned long long>(d.bodies),
                    double(d.body_bytes) / 1048576.0,
                    d.misses.empty() ? "" : "; package file for ", d.misses.c_str()));
}

void log_bodies(ScenarioHost& host, const char* phase, const BodyIoCounters& before) {
    const BodyIoCounters d = body_io_delta(before);
    if (d.prefix_reads == 0 && d.whole_reads == 0) return;
    const double mb = 1024.0 * 1024.0;
    host.log(format("io bodies %-11s %6llu prefixes %7.2f MB of %7.2f MB serial (%.1f B each), "
                    "%6llu whole %7.2f MB",
                    phase, static_cast<unsigned long long>(d.prefix_reads),
                    double(d.prefix_bytes) / mb, double(d.prefix_serial) / mb,
                    d.prefix_reads ? double(d.prefix_bytes) / double(d.prefix_reads) : 0.0,
                    static_cast<unsigned long long>(d.whole_reads), double(d.whole_bytes) / mb));
}

std::string pose_line(World& world, Object* pawn, const char* label, int frame, float time) {
    if (!pawn) return format("%s frame %d t %.3f: no pawn", label, frame, double(time));
    const Vec3 loc = world.get_vec(pawn, "Location");
    const Vec3 vel = world.get_vec(pawn, "Velocity");
    const Vec3 acc = world.get_vec(pawn, "Acceleration");
    const Rot3 rot = world.get_rot(pawn, "Rotation");
    const float speed = detmath::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
    return format("%s frame %d t %.3f loc (%.2f, %.2f, %.2f) vel (%.2f, %.2f, %.2f) speed %.2f "
                  "acc (%.2f, %.2f, %.2f) rot (%d, %d, %d) physics %u ground %.2f",
                  label, frame, double(time), loc.x, loc.y, loc.z, vel.x, vel.y, vel.z,
                  double(speed), acc.x, acc.y, acc.z, rot.pitch, rot.yaw, rot.roll,
                  unsigned(world.get_byte(pawn, "Physics")), double(world.get_float(pawn, "GroundSpeed"))) +
           movement_pose_suffix(pawn);
}

int stop(ScenarioHost& host, ScenarioStats* st, int code, const std::string& text) {
    st->exit_code = code;
    st->error = text;
    host.error(text);
    return code;
}

// A scripted route: waypoints the pawn walks to through the normal input path
// (aBaseY/aTurn on the player's PlayerInput), then optional "use" presses and
// waits. The tick keeps the pawn's heading on the next stop with a proportional
// aTurn, so the route does not depend on a hand-tuned frame table and survives
// a few units of physics drift between the host and the Vita.
struct RouteStop {
    float x = 0.f;
    float y = 0.f;
    float radius = 110.f;
    int wait = 0;                 // frames to stand once arrived
    const char* action = nullptr; // "use" once on arrival
    const char* label = "";
    bool arrived = false;
    bool acted = false;
    int wait_left = 0;
};

class RouteRunner {
public:
    void add(float x, float y, float radius, int wait, const char* action, const char* label) {
        RouteStop s;
        s.x = x;
        s.y = y;
        s.radius = radius;
        s.wait = wait;
        s.action = action;
        s.label = label;
        stops_.push_back(s);
    }

    bool active() const { return !stops_.empty() && at_ < stops_.size(); }
    size_t size() const { return stops_.size(); }
    const RouteStop* current() const { return at_ < stops_.size() ? &stops_[at_] : nullptr; }
    size_t current_index() const { return at_; }
    int reached() const {
        int n = 0;
        for (const RouteStop& s : stops_) n += s.arrived ? 1 : 0;
        return n;
    }

    // One frame of input on the pawn's controller. The axes go through
    // LocalPlayer::set_axis exactly as the schedule's do.
    void tick(World& world, Vm& vm, Object* pawn, Object* controller, LocalPlayer& player, int frame,
              ScenarioHost& host, const std::string& route) {
        // Replay sends an explicit button-up sample on the following frame.
        player.set_context_button(false);
        if (!active() || !pawn || !controller) {
            player.set_axis("aBaseY", 0.f);
            player.set_axis("aTurn", 0.f);
            return;
        }
        RouteStop& s = stops_[at_];
        const Vec3 loc = world.get_vec(pawn, "Location");
        const float dx = s.x - loc.x;
        const float dy = s.y - loc.y;
        const float dist = detmath::sqrt(dx * dx + dy * dy);

        if (!s.arrived && dist <= s.radius) {
            s.arrived = true;
            s.wait_left = s.wait;
            no_progress_ = 0;
            host.log(format("route %s stop %u/%u %s at (%.2f, %.2f, %.2f)", route.c_str(),
                            unsigned(at_ + 1), unsigned(stops_.size()), s.label, loc.x, loc.y,
                            loc.z));
        }
        // Keep a blocked stop pending. A timeout must never advance the route
        // past collision or masquerade as waypoint success.
        if (!s.arrived) {
            if (last_stop_ != at_) {
                last_stop_ = at_;
                no_progress_ = 0;
            } else if (dist > last_dist_ - 0.5f) {
                if (++no_progress_ == 120)
                    host.log(format("route %s stop %u/%u %s blocked at (%.2f, %.2f, %.2f); "
                                    "stop remains pending", route.c_str(), unsigned(at_ + 1),
                                    unsigned(stops_.size()), s.label, loc.x, loc.y, loc.z));
            } else {
                no_progress_ = 0;
            }
            last_dist_ = dist;
        }
        if (s.arrived) {
            player.set_axis("aBaseY", 0.f);
            player.set_axis("aTurn", 0.f);
            // Allow the ordinary touch pass to populate CurrentContextActor.
            if (s.action && !s.acted && !std::strcmp(s.action, "use") &&
                s.wait_left <= s.wait - 5) {
                s.acted = true;
                ++action_attempts_;
                const Kismet* const kismet = world.kismet();
                const int before = kismet ? kismet->event_activations() : 0;
                const ContextActionResult result = player.set_context_button(true);
                action_accepted_ += result.accepted;
                action_started_ += result.context_started;
                const int events = kismet ? kismet->event_activations() - before : 0;
                action_events_ += events;
                host.log(format("route %s stop %u %s: context press accepted %d, dispatched %d, "
                                "script ok %d, context started %d, synchronous event delta %d; "
                                "diagnostic activation disabled",
                                route.c_str(), unsigned(at_ + 1), s.label, result.accepted,
                                result.dispatched, result.script_ok, result.context_started, events));
            }
            if (s.wait_left-- <= 0) ++at_;
            return;
        }

        const int32_t want = int32_t(detmath::atan2(dy, dx) * (65536.f / 6.28318530718f));
        const Rot3 cr = world.get_rot(controller, "Rotation");
        int32_t error = (want - cr.yaw) & 0xffff;
        if (error > 32767) error -= 65536;
        // Steer through the device axes. Ease forward through sharp corners; the
        // cooked PlayerInput/PlayerMove determines rotation and acceleration.
        const float turn = std::max(-1.f, std::min(1.f, float(error) / 4000.f));
        player.set_axis("aTurn", turn);
        player.set_axis("aBaseY", std::abs(error) > 2500 ? 0.05f : (dist < 160.f ? 0.6f : 0.85f));
    }

    void report(ScenarioHost& host, const std::string& route) const {
        host.log(format("route %s: %d/%u stops reached", route.c_str(), reached(),
                        unsigned(stops_.size())));
        host.log(format("route %s actions: %d attempted, %d accepted, %d observed started, "
                        "%d synchronous events; waypoint arrival is not interaction success; "
                        "public axes and common collision; original-game equivalence unproven",
                        route.c_str(), action_attempts_, action_accepted_, action_started_, action_events_));
    }

private:
    int action_attempts_ = 0;
    int action_accepted_ = 0;
    int action_started_ = 0;
    int action_events_ = 0;
    std::vector<RouteStop> stops_;
    size_t at_ = 0;
    size_t last_stop_ = size_t(-1);
    float last_dist_ = 0.f;
    int no_progress_ = 0;
};

uint32_t float_bits(float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof u);
    return u;
}

// Raw float bits for the host/Vita determinism diff (ScenarioOptions::bit_dump).
// Printed decimals hide every difference below the precision of the format;
// these values are exact and compare as hex. `stop` is the route waypoint the
// frame's input was steering to, so the route's own distance/atan2 inputs are
// in the dump too.
std::string bit_dump_line(World& world, Object* pawn, Object* controller, int frame,
                          const RouteStop* stop, size_t stop_index) {
    const Vec3 loc = world.get_vec(pawn, "Location");
    const Vec3 vel = world.get_vec(pawn, "Velocity");
    const Vec3 acc = world.get_vec(pawn, "Acceleration");
    const Rot3 rot = world.get_rot(pawn, "Rotation");
    const Rot3 crot = controller ? world.get_rot(controller, "Rotation") : Rot3{0, 0, 0};
    float dx = 0.f, dy = 0.f, dist = 0.f;
    if (stop) {
        dx = stop->x - loc.x;
        dy = stop->y - loc.y;
        dist = detmath::sqrt(dx * dx + dy * dy);
    }
    return format("bits f%d loc %08x %08x %08x vel %08x %08x %08x acc %08x %08x %08x "
                  "rot %d %d %d ctrl %d %d %d stop %u dx %08x dy %08x dist %08x",
                  frame, unsigned(float_bits(loc.x)), unsigned(float_bits(loc.y)),
                  unsigned(float_bits(loc.z)), unsigned(float_bits(vel.x)),
                  unsigned(float_bits(vel.y)), unsigned(float_bits(vel.z)),
                  unsigned(float_bits(acc.x)), unsigned(float_bits(acc.y)),
                  unsigned(float_bits(acc.z)), rot.pitch, rot.yaw, rot.roll, crot.pitch,
                  crot.yaw, crot.roll, unsigned(stop_index), unsigned(float_bits(dx)),
                  unsigned(float_bits(dy)), unsigned(float_bits(dist)));
}


// Resident-byte report behind ScenarioOptions::memory_report. Every number comes
// from a container's capacity or an allocation the runtime made (Package::memory,
// Linker::memory_report, CollisionStats::bytes); the residual against the
// platform heap sample is reported as "other" instead of being guessed away.
std::vector<std::string> memory_report_lines(Linker& lk, const char* when,
                                             const HeapSample& heap) {
    std::vector<std::string> out;
    const MemoryReport r = lk.memory_report();
    CollisionWorld* trace_world = collision_world();
    CollisionWorld* move_world = movement_collision();
    const uint64_t collision_trace = trace_world ? trace_world->stats().bytes : 0;
    const uint64_t collision_move =
        move_world && move_world != trace_world ? move_world->stats().bytes : 0;
    const uint64_t collision = collision_trace + collision_move;
    const uint64_t accounted = r.accounted() + collision;
    out.push_back(format("memory %s: heap used %llu B, accounted %llu B, other %llu B", when,
                         static_cast<unsigned long long>(heap.used),
                         static_cast<unsigned long long>(accounted),
                         static_cast<unsigned long long>(
                             heap.used > accounted ? heap.used - accounted : 0)));
    out.push_back(format("  packages: images %llu B, tables %llu B, bodies %llu B, scratch %llu B",
                         static_cast<unsigned long long>(r.package_images),
                         static_cast<unsigned long long>(r.package_tables),
                         static_cast<unsigned long long>(r.package_bodies),
                         static_cast<unsigned long long>(r.package_scratch)));
    if (r.particle_images)
        out.push_back(format("  APT1 particle images: %llu B",
                            static_cast<unsigned long long>(r.particle_images)));
    if (const BodyBlobCounters b = body_blob_counters(); b.packages > 0) {
        uint64_t resident = 0;
        for (const auto& p : lk.packages())
            if (p->body_blob()) resident += p->body_blob()->resident();
        out.push_back(format("  body blob: %llu/%llu packages, %llu B stored, %llu B decoded "
                             "(sections released with the bodies)",
                             static_cast<unsigned long long>(b.used),
                             static_cast<unsigned long long>(b.packages),
                             static_cast<unsigned long long>(b.stored[0] + b.stored[1] + b.stored[2]),
                             static_cast<unsigned long long>(b.raw[0] + b.raw[1] + b.raw[2])));
    }
    out.push_back(format("  objects: %llu (%llu B structs, %llu B slots)",
                         static_cast<unsigned long long>(r.object_count),
                         static_cast<unsigned long long>(r.object_structs),
                         static_cast<unsigned long long>(r.object_slots)));
    out.push_back(format("  property values: %llu buffers, %llu B; strings/arrays %llu B",
                         static_cast<unsigned long long>(r.property_buffers),
                         static_cast<unsigned long long>(r.property_values),
                         static_cast<unsigned long long>(r.value_storage)));
    out.push_back(format("  script bytecode %llu B, struct defaults %llu B, field arrays %llu B",
                         static_cast<unsigned long long>(r.script_bytes),
                         static_cast<unsigned long long>(r.struct_defaults),
                         static_cast<unsigned long long>(r.field_arrays)));
    out.push_back(format("  path index: %llu entries, text %llu B, slots %llu B; names interned "
                         "%llu (%llu B)",
                         static_cast<unsigned long long>(r.path_entries),
                         static_cast<unsigned long long>(r.path_text),
                         static_cast<unsigned long long>(r.path_slots),
                         static_cast<unsigned long long>(r.names),
                         static_cast<unsigned long long>(r.name_table)));
    out.push_back(format("  collision geometry: trace %llu B, movement %llu B",
                         static_cast<unsigned long long>(collision_trace),
                         static_cast<unsigned long long>(collision_move)));
    for (const MemoryReport::Row& row : r.rows) {
        out.push_back(format("  pkg %s: objects %llu/%llu B, props %llu B (values %llu B), tables "
                             "%llu B, bodies %llu B, scratch %llu B, bytecode %llu B, defaults "
                             "%llu B",
                             row.package.c_str(),
                             static_cast<unsigned long long>(row.object_count),
                             static_cast<unsigned long long>(row.objects),
                             static_cast<unsigned long long>(row.props),
                             static_cast<unsigned long long>(row.values),
                             static_cast<unsigned long long>(row.tables),
                             static_cast<unsigned long long>(row.bodies),
                             static_cast<unsigned long long>(row.scratch),
                             static_cast<unsigned long long>(row.scripts),
                             static_cast<unsigned long long>(row.defaults)));
    }
    return out;
}

// The schedule owns the axis strings throughout the tick. Apply every
// matching row in file order, including repeated writes to the same axis.
template<class Axis>
void sample_frame(const std::vector<InputRange>& inputs, int frame, FrameInput& out, Axis axis) {
    for (const InputRange& r : inputs) {
        if (frame < r.first || frame > r.last) continue;
        switch (r.button) {
        case InputButton::LockOn: out.lockon = true; continue;
        case InputButton::RangeFire: out.rangefire = true; continue;
        case InputButton::Aim: out.aim = true; continue;
        case InputButton::Shrink: out.shrink = true; continue;
        case InputButton::Context: out.context = true; continue;
        case InputButton::Vorpal: out.vorpal = true; continue;
        case InputButton::Jump: out.jump = true; continue;
        // accept and circle hold the GFx-mapped Cross and Circle, as ui_accept
        // and ui_back do.
        case InputButton::Accept: out.ui_buttons |= ui_button(UiButton::Accept); continue;
        case InputButton::Back: out.ui_buttons |= ui_button(UiButton::Back); continue;
        case InputButton::None: break;
        }
        // PlayerInput axes start with 'a'. Other spellings are legal for
        // callers that build InputRange directly, including an empty axis.
        if (!r.axis.empty() && r.axis.front() == 'a') {
            axis(r.axis, r.value);
            continue;
        }
        if (r.axis == "ui_accept" || r.axis == "ui_back" || r.axis == "ui_start") {
            const auto button = r.axis == "ui_accept" ? UiButton::Accept :
                r.axis == "ui_back" ? UiButton::Back : UiButton::Start;
            if (r.value > 0) out.ui_buttons |= ui_button(button);
        } else {
            axis(r.axis, r.value);
        }
    }
}

int run(ScenarioHost& host, ScenarioOptions opt, ScenarioStats* st,
        const CheckpointSnapshot* boot, bool slot_available, const std::string& checkpoint_pack,
        const CheckpointSnapshot* saved_slot, ChapterProgress& story_profile) {
    if (boot) {
        core_natives_seed(0x12345678u);
        gfx_reset();
    }
    // Denormals must behave the same on the host and the Vita before any math
    // runs; no flush-to-zero, no default-NaN mode, round to nearest.
    detmath::configure_fp();
    if (!checkpoint_start_mode(opt.start))
        return stop(host, st, 2, "unknown start '" + opt.start + "' (checkpoint|playerstart|w1_combat_checkpoint|w1_blade_approach)");
    // The per-frame float bit dump: --bitdump on the host is the AMR_BITDUMP
    // environment variable, the Vita app sets it from run.cfg's bitdump key.
    const char* bit_env = std::getenv("AMR_BITDUMP");
    const bool bit_dump = opt.bit_dump || (bit_env && *bit_env && std::strcmp(bit_env, "0"));
    if (opt.levels.empty())
        opt.levels.assign(std::begin(kDefaultLevels), std::end(kDefaultLevels));
    if (opt.start == "w1_blade_approach" &&
        std::find(opt.levels.begin(), opt.levels.end(), kW1BladeStartLevel) == opt.levels.end()) {
        opt.levels.push_back(kW1BladeStartLevel);
        if (!opt.packages.empty() &&
            std::find(opt.packages.begin(), opt.packages.end(), kW1BladeStartLevel) == opt.packages.end())
            opt.packages.push_back(kW1BladeStartLevel);
    }
    if (opt.packages.empty()) {
        for (const char* n : kDefaultScriptPackages) opt.packages.push_back(n);
        opt.packages.insert(opt.packages.end(), opt.levels.begin(), opt.levels.end());
    }
    if (opt.coalesced.empty()) {
        for (const std::string& guess :
             {opt.package_dir + "/Coalesced_INT.bin", opt.package_dir + "/../Coalesced_INT.bin"}) {
            if (host.file_exists(guess)) {
                opt.coalesced = guess;
                break;
            }
        }
    }
    // The deployed pack's data root: the directory above the packages. Both the
    // collision cache and the cooked body blobs are identified against its
    // pack-id stamp, so the stamp is read once before anything loads.
    const size_t data_slash = opt.package_dir.find_last_of("/:");
    const std::string data_root =
        data_slash == std::string::npos ? std::string(".") : opt.package_dir.substr(0, data_slash);
    const auto pack_id = read_pack_stamp(data_root + "/pack-id");
    package_body_pack_id(pack_id);
    bundle_diagnostics(); // Discard diagnostics from an earlier scenario.
    bundle_config({opt.load_bundle,data_root+"/bundles",package_body_pack_id()});
    struct BundleReset { ~BundleReset(){bundle_config({});} } bundle_reset;
    if (opt.load_bundle && (!opt.level_collision || !opt.level_collision_cook_dir.empty() || opt.collision_cache_disabled))
        return stop(host,st,1,"load_bundle requires cooked per-level collision");

    NativeRetention retention_image;
    const NativeRetention* retention = nullptr;
    if (opt.release_packages) {
        const auto path = opt.native_retention_file.empty()
            ? data_root + "/native-retention/" + opt.levels.front() + ".nrm"
            : opt.native_retention_file;
        std::string error;
        const auto open = retention_image.open(path, opt.levels.front(), error);
        if (open == NativeRetention::Open::Invalid)
            return stop(host, st, 1, error);
        if (open == NativeRetention::Open::Missing && !opt.native_retention_file.empty())
            return stop(host, st, 1, "native retention manifest not found: " + path);
        if (open == NativeRetention::Open::Ready) {
            if (retention_image.pack_id != pack_id)
                return stop(host, st, 1, "native retention: pack-id absent/mismatch");
            retention = &retention_image;
            host.log("native retention: " + path);
        }
    }

    // Load.
    // Startup read accounting is on for every phase up to the first tick: the
    // package loader times each read in perf::kIo, and the phase lines below
    // report the card bytes, the served bytes and the read-size histogram.
    // `profile` may already have turned the timers on for the ticks, so the
    // original state is restored once the world starts.
    const bool perf_was_on_at_entry = perf::on;
    const bool exclusive_at_entry = perf::exclusive_on;
    perf::exclusive_on = false;
    perf::on = opt.startup_profile;
    const double t_load = host.now_ms();
    const IoCounters io_load = io_counters();
    const BodyIoCounters bodies_load = body_io_counters();
    const BodyBlobCounters blobs_load = body_blob_counters();
    Linker lk;
    // Join private I/O before scenario-owned data and allocation diagnostics die.
    struct LoaderDrain {
        ~LoaderDrain(){if(auto* forest=level_collision_world())forest->async_loader.reset();}
    } loader_drain;
    for (const std::string& name : opt.packages) {
        std::string err;
        std::unique_ptr<Package> pkg;
        try {
            pkg = host.load_package(opt.package_dir + "/" + name + ".upk", opt.stream_packages, &err);
        } catch (const std::bad_alloc&) {
            err = "out of memory";
        } catch (const std::exception& e) {
            err = e.what();
        }
        if (!pkg) {
            ++st->packages_failed;
            if (!opt.continue_on_package_error) return stop(host, st, 1, name + ": " + err);
            host.error(name + ": " + err);
            continue;
        }
        if (retention && !retention->validate(*pkg, err)) return stop(host, st, 1, err);
        ++st->packages_loaded;
        lk.add_package(std::move(pkg));
    }
    host.phase_done("load", host.now_ms() - t_load, host.heap());
    if (opt.load_bundle) for (const auto& line : bundle_diagnostics()) host.log(line);
    log_io(host, "load", io_load);
    log_bodies(host, "load", bodies_load);
    host.log(body_blob_path_line());
    log_blob(host, "load", blobs_load);
    if (lk.packages().empty()) return stop(host, st, 1, "no package loaded");

    // Link.
    const double t_link = host.now_ms();
    const IoCounters io_link = io_counters();
    const BodyIoCounters bodies_link = body_io_counters();
    const BodyBlobCounters blobs_link = body_blob_counters();
    if (opt.particle_cook) {
        std::string error;
        const std::string directory = opt.particle_cook_dir.empty()
            ? data_root + (opt.particle_cook_in_bundles ? "/bundles" : "/particles")
            : opt.particle_cook_dir;
        if (!lk.configure_particle_cook(directory, &error)) return stop(host, st, 1, error);
    }
    const bool link_ok = lk.link();
    host.phase_done("link", host.now_ms() - t_link, host.heap());
    log_io(host, "link", io_link);
    log_bodies(host, "link", bodies_link);
    log_blob(host, "link", blobs_link);
    if (!link_ok) return stop(host, st, 1, "link failed");
    {
        const LinkStats& ls = lk.stats();
        st->exports = ls.exports;
        st->imports = ls.imports;
        st->imports_unresolved = ls.imports_unresolved;
        st->imports_synthesized = ls.imports_synthesized;
        st->fields_parsed = ls.fields_parsed;
        st->fields_failed = ls.fields_failed;
        st->scripts = ls.scripts;
        st->scripts_ok = ls.scripts_ok;
        st->scripts_failed = ls.scripts_failed;
        st->linked_objects = lk.objects().empty() ? 0 : int(lk.objects().size() - 1);
    }

    // Config: the coalesced container holds both the ini and the .int files.
    ConfigDb config;
    bool have_config = false;
    std::string config_error;
    const double t_config = host.now_ms();
    const IoCounters io_config = io_counters();
    Sha256Digest config_digest{};
    if (!opt.coalesced.empty())
        have_config = load_coalesced(opt.coalesced, &config, &config_error, retention ? &config_digest : nullptr);
    if (retention && (!have_config || config_digest != retention->config_digest))
        return stop(host, st, 1, "native retention: Coalesced config identity mismatch");
    host.phase_done("config_load", host.now_ms() - t_config, host.heap());
    log_io(host, "config_load", io_config);

    // Instantiate every object's property storage; config is applied after the
    // class defaults exist and before the level objects are built.
    InstanceStats ist;
    ConfigStats cfg_stats;
    const double t_inst = host.now_ms();
    const IoCounters io_inst = io_counters();
    const BodyIoCounters bodies_inst = body_io_counters();
    const BodyBlobCounters blobs_inst = body_blob_counters();
    // The phase's own sub-timers: the perf zones are on since the load phase,
    // and the clock-read count is logged with the line so the instrumentation's
    // own cost is visible.
    const uint64_t clock_reads_before = perf::now_calls;
    const bool inst_ok = instantiate_all(lk, &ist, [&] {
        if (opt.defaults_observer) opt.defaults_observer(lk, -3);
        if (!have_config) return;
        const double t_apply = host.now_ms();
        const IoCounters io_apply = io_counters();
        cfg_stats = apply_config(lk, config, config);
        host.phase_done("config_apply", host.now_ms() - t_apply, host.heap());
        log_io(host, "config_apply", io_apply);
    });
    if (opt.defaults_observer) opt.defaults_observer(lk, -2);
    host.phase_done("instantiate", host.now_ms() - t_inst, host.heap());
    auto us_ms = [](uint64_t us) { return double(us) / 1000.0; };
    auto cat_ms = [](perf::Category c) { return double(perf::rows[c].us) / 1000.0; };
    host.log(format("instantiate sub: passes struct defaults %.1f / class defaults %.1f / "
                    "level objects %.1f ms; inside: object setup %.1f, body parse %.1f, "
                    "tagged list %.1f, buffer reset %.1f, deep copy %.1f, struct defaults %.1f ms "
                    "(nested perf sums, %llu clock reads)",
                    us_ms(ist.us_struct_defaults), us_ms(ist.us_class_defaults),
                    us_ms(ist.us_objects), cat_ms(perf::kInstanceFloor),
                    cat_ms(perf::kInstanceBody), cat_ms(perf::kInstanceTags),
                    cat_ms(perf::kInstanceReset), cat_ms(perf::kInstanceCopy),
                    cat_ms(perf::kInstanceDefaults),
                    static_cast<unsigned long long>(perf::now_calls - clock_reads_before)));
    {
        // The body fetch inside `body parse`: the only file read an instance
        // needs, so the rest of the body time is parse work.
        const double read_ms = cat_ms(perf::kInstanceBodyRead);
        const double body_ms = cat_ms(perf::kInstanceBody);
        const double io_ms = double(io_delta(io_inst).read_us) / 1000.0;
        host.log(format("instantiate body: %.1f ms of body parse is the body fetch "
                        "(%.1f%% of it), of which %.1f ms in the read calls; %llu fetches",
                        read_ms, body_ms > 0.0 ? 100.0 * read_ms / body_ms : 0.0, io_ms,
                        static_cast<unsigned long long>(perf::rows[perf::kInstanceBodyRead].calls)));
    }
    log_io(host, "instantiate", io_inst);
    log_bodies(host, "instantiate", bodies_inst);
    log_blob(host, "instantiate", blobs_inst);
    if (blobs_inst.bodies > 0 || blobs_inst.sections[2] > 0) {
        // What the blob holds while the world is being built: three decoded
        // sections plus the index and the per-export entries, per package.
        uint64_t resident = 0;
        for (const auto& p : lk.packages())
            if (p->body_blob()) resident += p->body_blob()->resident();
        host.log(format("body blob memory: %llu B resident at the end of instantiate "
                        "(sections, index, entries)",
                        static_cast<unsigned long long>(resident)));
    }
    if (!inst_ok) return stop(host, st, 1, "instantiate failed");
    st->instance_objects = ist.objects;
    st->instance_cdos = ist.cdos;
    st->instance_archetypes = ist.archetypes;
    st->instance_struct_defaults = ist.struct_defaults;
    st->tags_parsed = ist.tags_parsed;
    st->tags_failed = ist.tags_failed;
    st->config_files = int(config.files.size());
    st->config_sections = config.sections;
    st->config_keys = config.keys;
    st->config_applied = cfg_stats.props_applied;
    st->config_inherited = cfg_stats.props_inherited;

    if (have_config)
        host.log(format("config %s: %d keys, %d properties applied, %d inherited; applied before "
                        "the level objects",
                        opt.coalesced.c_str(), config.keys, cfg_stats.props_applied,
                        cfg_stats.props_inherited));
    else if (!opt.coalesced.empty())
        host.log(format("config %s not readable (%s); level objects use cooked defaults",
                        opt.coalesced.c_str(), config_error.c_str()));
    else
        host.log("config: no Coalesced_INT.bin found; level objects use cooked defaults");
    // Prepare Alice's mesh and the sequences her tree names while the package
    // bodies are resident. With released packages the clips stay cooked until
    // first playback.
    animtree_preload(lk, opt.release_packages, opt.particle_blade_probe, !retention);
    animtree_measure_deferred_decodes(lk, opt.memory_report);
    if (opt.particle_life && opt.particle_vis && opt.release_packages)
        animtree_preload_particle_sockets(lk,lk.objects());

    if (retention) {
        const double preload_start = host.now_ms();
        const auto io_preload = io_counters();
        for (const auto& p : lk.packages()) retention->stage(lk, *p);
        host.phase_done("native_asset_retain", host.now_ms() - preload_start, host.heap());
        log_io(host, "native_asset_retain", io_preload);
    }

    // Package read accounting, sampled before any release. The streamed bodies
    // are only read for linking and instantiation; free them before the world
    // starts so the heap holds only live data.
    for (const auto& p : lk.packages()) {
        st->package_file_bytes += p->file_size();
        st->package_bytes_read += p->file_bytes_read();
        st->package_table_bytes += p->table_bytes_read();
        st->export_bytes_total += p->export_bytes_total();
        st->exports_total += static_cast<uint64_t>(p->exports().size());
        st->exports_opened += static_cast<uint64_t>(p->exports_read());
        for (size_t e = 0; e < p->exports().size(); ++e)
            st->bodies_resident += static_cast<uint64_t>(p->body_bytes_loaded(e));
    }
    if (const BodyBlobCounters b = body_blob_counters(); b.packages > 0) {
        st->body_blob_packages = b.packages;
        st->body_blob_used = b.used;
        st->body_blob_bodies = b.bodies;
        st->body_blob_body_bytes = b.body_bytes;
        for (int i = 0; i < kBlobSections; ++i) {
            st->body_blob_stored += b.stored[i];
            st->body_blob_raw += b.raw[i];
        }
        for (const auto& p : lk.packages())
            if (p->body_blob()) st->body_blob_resident += p->body_blob()->resident();
    }
    // World and natives.
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    if (opt.chapter_arrival >= 0)
        world.set_chapter_arrival(static_cast<uint8_t>(opt.chapter_arrival));
    world.checkpoint_boot = boot;
    if (const auto* candidate = boot ? boot : saved_slot) {
        try {
            checkpoint_validate_runtime(vm, *candidate);
        } catch (const std::exception& e) {
            if (boot) return stop(host, st, 1, std::string("checkpoint load rejected: ") + e.what());
            host.log(std::string("Title Continue unavailable: ") + e.what());
            slot_available = false;
        }
    }
    world.checkpoint_available = slot_available;
    if (have_config) world.ui().configure(config);
    world.set_game_config(config);
    world.original_begin_route = opt.begin_route == "original";
    world.capture_level_actor_arrays(lk.objects(), !retention);
    if (opt.release_packages) {
        world.capture_volume_model_bounds(lk.objects());
        // Cooked actor arrays are captured; collision is the remaining byte
        // reader. Drop the cached prefixes now and let that pass re-read each body it needs into the
        // parser's single scratch buffer; the file stays open until the build
        // finishes (release_package_bytes() closes it after).
        const double t_rel = host.now_ms();
        for (const auto& p : lk.packages()) p->release_bodies();
        host.phase_done("release_bodies", host.now_ms() - t_rel, host.heap());
    }

    world.register_natives();
    register_engine_actor_natives(vm, world);
    register_checkpoint_natives(vm);
    std::unique_ptr<std::FILE, decltype(&std::fclose)> particle_trace(nullptr, &std::fclose);
    if (opt.particle_life) {
        ParticleLifeConfig particle_config;
        particle_config.visual = opt.particle_vis != 0;
        world.enable_particle_life(particle_config);
        register_particle_natives(vm, world);
        if (!opt.particle_trace.empty()) {
            particle_trace.reset(std::fopen(opt.particle_trace.c_str(), "w"));
            if (particle_trace) world.particle_life()->set_trace(particle_trace.get());
        }
    }
    register_kynapse_natives(vm, world);
    register_kismet_natives(vm, world, opt.kismet_trace && opt.kismet_trace_from == 0);
    world.kismet()->set_tutorial_standin(opt.tutorial_standin);
    world.kismet()->set_bink_backend(opt.bink_backend);
    if (boot) world.kismet()->set_checkpoint_boot(true);
    if (!opt.route.empty()) {
        if (Kismet* k = world.kismet()) k->set_trace(true);
    }

    std::string adopt_err;
    const double t_adopt = host.now_ms();
    const IoCounters io_adopt = io_counters();
    const bool adopted = world.adopt_levels(opt.levels, &adopt_err);
    host.phase_done("adopt", host.now_ms() - t_adopt, host.heap());
    if (opt.load_bundle) for (const auto& line : bundle_diagnostics()) host.log(line);
    log_io(host, "adopt", io_adopt);
    if (!adopted) return stop(host, st, 1, "adopt_levels: " + adopt_err);
    host.log(format("level actors %llu, WorldInfo %s",
                    static_cast<unsigned long long>(world.actors().size()),
                    world.world_info()->path().c_str()));

    // Level streaming: the packages load on request through the same host
    // loader and linker; the event sink prints every load/visibility change.
    const std::string package_dir = opt.package_dir;
    const bool stream_mode = opt.stream_packages;
    Streaming::Loader loader = [&host, package_dir, stream_mode](const std::string& name,
                                                                std::string* err) {
        return host.load_package(package_dir + "/" + name + ".upk", stream_mode, err);
    };
    auto stream_owner = register_streaming(vm, world, loader, opt.release_packages);
    stream_owner->set_stock_kismet_actions(opt.stock_streaming_kismet || opt.chapter_arrival >= 0);
    // After the engine and streaming natives so these definitions win.
    register_anim_natives(vm, world);
    register_gfx_natives(vm);
    register_audio_natives(vm, world);
    if (opt.live_pad) register_live_camera_natives(vm);
    else if (std::any_of(opt.inputs.begin(), opt.inputs.end(), [](const InputRange& range) {
        return range.button == InputButton::LockOn || range.button == InputButton::Vorpal ||
               range.button == InputButton::RangeFire || range.button == InputButton::Jump ||
               range.button == InputButton::Aim || range.button == InputButton::Shrink;
    })) register_ability_camera_natives(vm);
    vm.configure_fast_paths(opt.vm_fastpath);
    world.configure_touch_broadphase(opt.touch_broadphase);
    Streaming* streaming = stream_owner.get();
    if (streaming) streaming->set_native_retention(retention);
    if (streaming && (opt.async_load == 2 || (opt.load_bundle && opt.async_load)))
        streaming->enable_package_worker(package_dir, read_pack_stamp(data_root + "/pack-id"));
    CheckpointStart checkpoint;
    const auto checkpoint_log = [&host](const std::string& line) { host.log(line); };
    std::unique_ptr<CheckpointRuntime> checkpoint_runtime;
    if (!opt.save_dir.empty() && opt.levels.front() != "AliceEntry") {
        checkpoint_runtime = std::make_unique<CheckpointRuntime>(opt.save_dir, streaming, checkpoint_log,
                                                                 checkpoint_pack,
                                                                 [&host] { return host.checkpoint_utc_seconds(); });
        world.checkpoint_runtime = checkpoint_runtime.get();
    }
    if (streaming) {
        streaming->set_event_sink([&host](const StreamingEvent& e) {
            host.log(format("stream f%d %s loaded %d visible %d actors %llu", e.frame,
                            e.level.c_str(), e.loaded ? 1 : 0, e.visible ? 1 : 0,
                            static_cast<unsigned long long>(e.actors)));
        });
        std::string stream_err;
        if (!streaming->initialize(opt.levels, &stream_err))
            host.log("streaming: " + stream_err);
        // The chapter start decides the view the first streaming pass uses and
        // the checkpoint's saved level flags. Both go in before the volumes are
        // evaluated and before the collision worlds are built.
        if (boot) {
            streaming->begin_checkpoint_restore(boot->levels, boot->location,
                                                checkpoint_boot_order(*boot).loaded);
        } else if (opt.start == "checkpoint") {
            std::string cp_why;
            if (checkpoint_begin(world, *streaming, &checkpoint, &cp_why)) {
                host.log(format("checkpoint start %s %s saved (%.2f, %.2f, %.2f) yaw %d; "
                                "%llu saved streaming levels, deferred load queue",
                                checkpoint.map.c_str(), checkpoint.node_name.c_str(),
                                checkpoint.location.x, checkpoint.location.y,
                                checkpoint.location.z, checkpoint.yaw,
                                static_cast<unsigned long long>(chapter1_checkpoint().levels.size())));
            } else {
                host.log("checkpoint start unavailable (" + cp_why + "); using PlayerStart");
            }
        } else if (opt.start == "w1_blade_approach") {
            if (!w1_blade_approach_begin(world, *streaming, &checkpoint))
                return stop(host, st, 1, "w1_blade_approach: authored Trigger_9 start is unavailable");
            host.log("start w1_blade_approach at " + checkpoint.node->path());
        } else if (opt.start == "w1_combat_checkpoint") {
            std::string cp_why;
            if (w1_combat_checkpoint_begin(world, *streaming, &checkpoint, &cp_why)) {
                host.log(format("start w1_combat_checkpoint (named test start): %s Teleport "
                                "Target %s -> %s at (%.2f, %.2f, %.2f) yaw %d; streaming from "
                                "the volumes at that point",
                                kW1CombatCheckpointAction, cp_why.c_str(),
                                checkpoint.node->path().c_str(), checkpoint.location.x,
                                checkpoint.location.y, checkpoint.location.z, checkpoint.yaw));
            } else {
                host.log("start w1_combat_checkpoint unavailable (" + cp_why + "); using PlayerStart");
            }
        } else {
            host.log("start PlayerStart (the map's literal start; pre-checkpoint state)");
        }
        // Load the starting volumes before the collision worlds are built, so
        // the trace world already has the streamed sublevels' triangles; the
        // movement world keeps the startup subset.
        if (streaming && opt.have_stream_view) {
            streaming->set_start_view(opt.stream_view);
            host.log(format("stream view override (%.2f, %.2f, %.2f)", opt.stream_view.x,
                            opt.stream_view.y, opt.stream_view.z));
        }
        streaming_level_start();
        if (boot) {
            for (const auto& row : boot->levels)
                if (row.load && streaming->has_level(row.name) &&
                    (!streaming->level_loaded(row.name) ||
                     row.visible != streaming->level_visible(row.name)))
                    return stop(host, st, 1, "checkpoint streaming restore failed: " + row.name);
        }
    }

    int request_frame=-1; std::string request_level;
    if (!opt.stream_request.empty()) {
        const size_t colon=opt.stream_request.find(':');
        if (colon==std::string::npos || colon==0 || colon+1==opt.stream_request.size())
            return stop(host,st,1,"stream_request expected FRAME:LEVEL");
        try {
            size_t used=0; request_frame=std::stoi(opt.stream_request.substr(0,colon),&used);
            if(used!=colon || request_frame<0) throw std::invalid_argument("frame");
        } catch(const std::exception&) {return stop(host,st,1,"stream_request invalid frame");}
        request_level=opt.stream_request.substr(colon+1);
    }

    // Level collision for the pawn physics and the Actor trace natives. Built
    // after adoption and the starting volume loads, before BeginPlay. The
    // startup level set is the pawn's walking world; the trace world also
    // holds the streamed levels.
    set_cooked_collision_flags(opt.collision_cooked_flags);
    std::string collision_summary, collision_error;
    const std::vector<std::string> collision_levels =
        streaming ? streaming->loaded_levels() : opt.levels;
    const double t_collision = host.now_ms();
    const IoCounters io_collision = io_counters();
    if(opt.async_load && (!opt.level_collision || !opt.level_collision_cook_dir.empty() || opt.collision_cache_disabled))
        return stop(host,st,1,"async_load requires cooked per-level collision");
    if (opt.level_collision) {
        host.log("collision per-level EXPERIMENTAL: exact global traversal tie parity unresolved");
        actor_collision_reset(); actor_collision_bind(lk);
        auto forest=std::make_unique<LevelCollisionWorld>();
        forest->format=opt.level_collision==2 ? 3 : 1;
        forest->hash_pipeline = opt.collision_hash_pipeline;
        forest->verify_corners=opt.collision_cache_verify;
        forest->require_async=opt.async_load!=0;
        forest->cache_dir=opt.level_collision_cache_dir.empty() ? data_root+"/collision/levels" : opt.level_collision_cache_dir;
        forest->log=[&host](const std::string& line){host.log(line);};
        forest->coalesced=have_config ? opt.coalesced : "";
        forest->cook_dir=opt.level_collision_cook_dir;
        forest->cache_disabled=opt.collision_cache_disabled;
        const bool cache_read=forest->cook_dir.empty() && !forest->cache_disabled;
        const bool receipt=cache_read && forest->format==3 &&
            forest->open_identity_receipt(forest->cache_dir+"/identity.receipt",pack_id);
        if (receipt) host.log("collision source receipt enabled for this installation");
        if(opt.async_load || receipt) {
            auto loader=std::make_unique<AsyncLevelLoader>(forest->cache_dir,opt.package_dir,
                forest->coalesced,pack_id,forest->format,forest->verify_corners);
            if (opt.async_load && !loader->error().empty())return stop(host,st,1,loader->error());
            if (loader->error().empty()) forest->async_loader=std::move(loader);
        }
        if(forest->async_loader) {
            host.log("async loader core 2 priority low budget 33554432 depth 1; package link/instantiate remain owner-synchronous; readiness barriers may stall");
            if(!collision_levels.empty())forest->async_loader->prefetch(collision_levels.front());
        }
        for (size_t i = 0; i < collision_levels.size(); ++i) {
            const auto* next = i + 1 < collision_levels.size() ? &collision_levels[i + 1] : nullptr;
            // A frame-zero scripted request is already known here. Let the
            // private worker read it during startup and the first render hook,
            // without moving its logical request or publication.
            if (!next && request_frame == 0 &&
                std::find(collision_levels.begin(), collision_levels.end(), request_level) == collision_levels.end())
                next = &request_level;
            if (!forest->add(lk, collision_levels[i], &collision_error, next))
                return stop(host, st, 1, collision_error);
        }
        host.log(format("collision: %llu resident levels, %llu triangles, %llu BVH nodes, %.2f MB; per-level fallbacks %llu",
            (unsigned long long)forest->size(),(unsigned long long)forest->stats().triangles,
            (unsigned long long)forest->stats().bvh_nodes,double(forest->stats().bytes)/1048576.,
            (unsigned long long)forest->fallbacks()));
        set_level_collision_world(std::move(forest));
    } else {
    std::string cache_file = opt.collision_cache_file;
    if (cache_file.empty()) {
        cache_file = data_root + "/collision/world.acc";
    }
    if (opt.collision_cache_disabled) cache_file.clear();
    std::vector<uint8_t> cache_key;
    double t_identity = 0.0;
    if (!opt.collision_cook_file.empty() || (!cache_file.empty() && host.file_exists(cache_file))) {
        CollisionIdentityCost check_cost;
        const double t_check=host.now_ms();
        const bool key_ok=collision_cache_key(lk, collision_levels, have_config ? opt.coalesced : "",
            &cache_key, &collision_error, opt.collision_cook_file.empty() ? cache_file : "",
            data_root+"/pack-id", opt.collision_cache_verify, &check_cost);
        host.log(format("collision identity: %s %s, %llu stats, %llu bytes read, %llu package bytes, %.3f ms",
            opt.collision_cook_file.empty() ? (opt.collision_cache_verify ? "full" : "default") : "cook",
            key_ok ? "PASS" : "MISS", (unsigned long long)check_cost.package_stats,
            (unsigned long long)check_cost.bytes_read, (unsigned long long)check_cost.package_bytes_read,
            host.now_ms()-t_check));
        t_identity = host.now_ms() - t_check;
        if (!key_ok) {
            host.log("collision cache key unavailable: " + collision_error);
            cache_file.clear();
            if (!opt.collision_cook_file.empty()) return stop(host, st, 1, collision_error);
        }
    }
    // Where the collision phase's time goes: the card read and its hash, the
    // LZ4 blocks, the byte-plane de-plane, the group reference fix-up, the
    // validation/adopt passes and the identity check that runs before them. One
    // line, no behaviour change; the next console run shows which one to attack.
    CollisionDecodeCost decode_cost;
    if (install_level_collision(lk, collision_levels, &collision_summary, &collision_error,
                                cache_file, cache_key, opt.collision_cook_file, &decode_cost)) {
        // load_cooked resets the struct, so the identity time goes in after it.
        decode_cost.identity_us = uint64_t(std::max(0.0, t_identity) * 1000.0);
        host.log(collision_summary);
        auto ms = [](uint64_t us) { return double(us) / 1000.0; };
        const uint64_t cache = decode_cost.open_us + decode_cost.io_us + decode_cost.hash_us +
                               decode_cost.alloc_us + decode_cost.decode_us +
                               decode_cost.deplane_us + decode_cost.groups_us +
                               decode_cost.verify_us + decode_cost.adopt_us;
        host.log(format("collision sub: cache decode %.1f ms = open %.1f + card read %.1f "
                        "(%.2f MB, %.2f MB/s) + hash %.1f + alloc %.1f + lz4 %.1f (%.2f MB decode) "
                        "+ deplane %.1f (%.2f MB) + groups %.1f + verify %.1f + adopt %.1f; "
                        "identity check %.1f ms; fallback build %.1f ms",
                        ms(cache), ms(decode_cost.open_us), ms(decode_cost.io_us),
                        double(decode_cost.read_bytes) / (1024.0 * 1024.0),
                        decode_cost.io_us
                            ? double(decode_cost.read_bytes) / 1048576.0 /
                                  (double(decode_cost.io_us) / 1e6)
                            : 0.0,
                        ms(decode_cost.hash_us), ms(decode_cost.alloc_us),
                        ms(decode_cost.decode_us),
                        double(decode_cost.raw_bytes) / (1024.0 * 1024.0),
                        ms(decode_cost.deplane_us),
                        double(decode_cost.deplane_bytes) / (1024.0 * 1024.0),
                        ms(decode_cost.groups_us), ms(decode_cost.verify_us),
                        ms(decode_cost.adopt_us), ms(decode_cost.identity_us),
                        ms(decode_cost.build_us)));
    } else {
        host.log("collision: none (" + collision_error + "); pawns stay on the walking plane");
    }
    if (!opt.collision_cook_file.empty() && !collision_error.empty())
        return stop(host, st, 1, collision_error);
    }
    host.phase_done("collision", host.now_ms() - t_collision, host.heap());
    log_io(host, "collision", io_collision);
    if (opt.release_packages) {
        if (!retention) {
            const double preload_start = host.now_ms();
            const auto io_preload = io_counters();
            animtree_retain_level_assets(lk, lk.objects(), collision_levels);
            host.phase_done("native_asset_retain", host.now_ms() - preload_start, host.heap());
            log_io(host, "native_asset_retain", io_preload);
        }
        const double release_start = host.now_ms();
        if (streaming) streaming->release_package_bytes();
        else for (const auto& p : lk.packages()) if (p) p->release_bytes();
        host.phase_done("release", host.now_ms() - release_start, host.heap());
        if (opt.memory_report) log_native_asset_memory(host, lk, "after release");
    }

    // Game startup: the local player exists between Login and PostLogin.
    const double t0 = host.now_ms();
    const IoCounters io_startup = io_counters();
    LocalPlayer local_player(world, vm);
    GameStartup game = start_game(world, vm, opt.game_options, &local_player);
    if (game.error.empty() && opt.chapter_arrival >= 0)
        apply_chapter_progress(world, game, story_profile);
    const double t1 = host.now_ms();
    host.phase_done("startup", t1 - t0, host.heap());
    log_io(host, "startup", io_startup);
    // The startup phases are measured; the ticks keep whatever the caller
    // asked for, so a plain run does not pay a clock read per read.
    perf::on = perf_was_on_at_entry;
    st->steps_begin_play = vm.stats().steps;
    if (opt.memory_report)
        st->memory_after_startup = memory_report_lines(lk, "after startup", host.heap());

    // Initial placement: with --start playerstart the pawn spawns at
    // PlayerStart, a little above the floor. With the default checkpoint start
    // it is placed at the chapter 1 checkpoint (PathNode_9, where the intro
    // cinematic leaves Alice) through src/core/checkpoint.cpp. The common floor
    // snap below stands it on the walkable floor; later frames follow the floor
    // and fall off edges. Routes keep their tuned starting yaw, which is the
    // only part of their old handoff that stays.
    RouteRunner route;
    auto find_node = [&](const char* name) -> Object* {
        for (Object* a : world.actors())
            if (a && a->props && !a->name.none() && names().str(a->name) == name) return a;
        return nullptr;
    };
    auto start_at_node = [&](const char* node_name, int yaw) -> bool {
        Object* node = find_node(node_name);
        if (!node || !game.pawn) return false;
        Vec3 loc = world.get_vec(node, "Location");
        loc.z += 78.f;  // CollisionHeight: place_pawn_on_floor drops onto the floor
        world.set_vec(game.pawn, "Location", loc);
        Rot3 rot = world.get_rot(node, "Rotation");
        rot.yaw = int16_t(yaw);
        rot.pitch = 0;
        rot.roll = 0;
        world.set_rot(game.pawn, "Rotation", rot);
        world.set_rot(game.pawn, "DesiredRotation", rot);
        if (game.player_controller) world.set_rot(game.player_controller, "Rotation", rot);
        return true;
    };
    if (opt.start == "checkpoint" && checkpoint.prepared && game.pawn) {
        std::string cp_why;
        if (checkpoint_place_pawn(world, checkpoint, game.pawn, &cp_why)) {
            // Restore the control frame as well as the pawn. Possession left
            // DesiredRotation and the controller facing the literal PlayerStart;
            // allowing that pending target to turn the restored pawn back would
            // make the first input relative to a different spawn orientation.
            const Rot3 restored = world.get_rot(game.pawn, "Rotation");
            world.set_rot(game.pawn, "DesiredRotation", restored);
            if (game.player_controller)
                world.set_rot(game.player_controller, "Rotation", restored);
            const Vec3 saved = world.get_vec(game.pawn, "Location");
            // This build's collision floor can sit up to a unit inside the saved
            // capsule centre; the downward sweep then starts inside the floor and
            // does not move the pawn. If the snap did not raise it, lift past the
            // penetration and drop onto the same floor the physics uses.
            const bool snapped = place_pawn_on_floor(world, game.pawn);
            Vec3 loc = world.get_vec(game.pawn, "Location");
            if (!snapped || loc.z < saved.z + 0.5f) {
                world.set_vec(game.pawn, "Location",
                              Vec3{saved.x, saved.y, saved.z + 4.f});
                place_pawn_on_floor(world, game.pawn);
                loc = world.get_vec(game.pawn, "Location");
            }
            host.log(format("checkpoint restore %s %s saved (%.2f, %.2f, %.2f) yaw %d; "
                            "floor snap (%.2f, %.2f, %.2f), streaming flags applied",
                            checkpoint.map.c_str(), checkpoint.node_name.c_str(), saved.x,
                            saved.y, saved.z, checkpoint.yaw, loc.x, loc.y, loc.z));
        } else {
            host.log("checkpoint restore failed: " + cp_why);
        }
    }
    if ((opt.start == "w1_combat_checkpoint" || opt.start == "w1_blade_approach") &&
        checkpoint.prepared && game.pawn) {
        std::string cp_why;
        if (w1_combat_checkpoint_place_pawn(world, checkpoint, game.pawn, &cp_why)) {
            const Rot3 placed = world.get_rot(game.pawn, "Rotation");
            world.set_rot(game.pawn, "DesiredRotation", placed);
            if (game.player_controller) world.set_rot(game.player_controller, "Rotation", placed);
            const bool snapped = place_pawn_on_floor(world, game.pawn);
            const Vec3 loc = world.get_vec(game.pawn, "Location");
            host.log(format("%s pawn on %s (%.2f, %.2f, %.2f) yaw %d; floor "
                            "snap %d (%.2f, %.2f, %.2f)",
                            opt.start.c_str(), checkpoint.node_name.c_str(), checkpoint.location.x,
                            checkpoint.location.y, checkpoint.location.z, checkpoint.yaw,
                            snapped ? 1 : 0, loc.x, loc.y, loc.z));
        } else {
            host.log(opt.start + " placement failed: " + cp_why);
        }
    }
    if (opt.route == "chapter1_first_event") {
        opt.inputs.clear();
        InputRange walk;
        walk.axis = "aBaseY";
        walk.first = 5;
        walk.last = 45;
        walk.value = 1.f;
        opt.inputs.push_back(walk);
        InputRange turn;
        turn.axis = "aTurn";
        turn.first = 5;
        turn.last = 10;
        turn.value = -0.75f;
        opt.inputs.push_back(turn);
        if (checkpoint.prepared && game.pawn) {
            const Vec3 loc = world.get_vec(game.pawn, "Location");
            host.log(format("route chapter1_first_event: start PathNode_9 (%.2f, %.2f, %.2f) "
                            "yaw -32768 from the checkpoint restore (the trigger covers the "
                            "checkpoint), then 41 frames west through the Doctor_Ins hallway",
                            loc.x, loc.y, loc.z));
        } else if (start_at_node("PathNode_9", -32768)) {
            const Vec3 loc = world.get_vec(game.pawn, "Location");
            host.log(format("route chapter1_first_event: start PathNode_9 (%.2f, %.2f, %.2f) "
                            "yaw -32768; the intro cinematic/checkpoint handoff is reproduced here "
                            "(the trigger covers the checkpoint), then 41 frames west through the "
                            "Doctor_Ins hallway",
                            loc.x, loc.y, loc.z));
        } else {
            host.log("route chapter1_first_event: PathNode_9 or the pawn is missing");
        }
    } else if (opt.route == "chapter1_progress") {
        // The same checkpoint handoff as chapter1_first_event, then the
        // player-driven events the level places after it: the hallway touch
        // trigger, the Doctor_S context interaction and its use press, the
        // LSP_DocUp touch triggers and their sound/switch outputs, the
        // LSP_DocLow lower-floor triggers. The pawn walks on every loaded
        // level's collision (the streamed sublevels join the startup set), so
        // the floor continues past the startup package's hallway.
        opt.inputs.clear();
        // Waypoints planned on the collision world (A* over a 20-unit grid with
        // a 27x27x80 probe, then line-of-sight simplified), with the corridor
        // around the central wall kept explicit: the hallway floor has a hole
        // between x 35480 and 35520 that only the south corridor at y 1740
        // crosses.
        route.add(35800.f, 1740.f, 55.f, 0, nullptr, "south corridor");
        route.add(35600.f, 1740.f, 55.f, 0, nullptr, "south corridor");
        route.add(35400.f, 1740.f, 55.f, 0, nullptr, "south corridor");
        route.add(35300.f, 1740.f, 55.f, 0, nullptr, "corner");
        route.add(35300.f, 1900.f, 55.f, 0, nullptr, "north corridor");
        // LSP_DocUp Trigger_4 (35298,2068): SeqAct_Switch_1.
        route.add(35300.f, 2070.f, 70.f, 0, nullptr, "DocUp Trigger_4");
        // The Doctor_S context interaction: west through the doorway south of
        // the wall, into Trigger_2's tall cylinder around ContextActor_0
        // (34823,2077); stand in it and press use.
        route.add(35300.f, 2010.f, 55.f, 0, nullptr, "context doorway");
        route.add(35100.f, 2010.f, 55.f, 0, nullptr, "context doorway");
        route.add(34980.f, 2010.f, 55.f, 0, nullptr, "context room");
        route.add(34860.f, 2070.f, 55.f, 30, "use", "ContextActor_0");
        // Back east through the doorway, then south along the open strip to
        // LSP_DocUp Trigger_3 (34916,1458): SeqAct_PlaySound_8. The north and
        // west pockets are walled off from this room in the collision world.
        route.add(34980.f, 2010.f, 55.f, 0, nullptr, "context doorway");
        route.add(35100.f, 2010.f, 55.f, 0, nullptr, "context doorway");
        route.add(35300.f, 2010.f, 55.f, 0, nullptr, "context doorway");
        route.add(35220.f, 1590.f, 55.f, 0, nullptr, "south strip");
        route.add(34960.f, 1450.f, 60.f, 0, nullptr, "DocUp Trigger_3");
        route.add(34960.f, 1410.f, 70.f, 0, nullptr, "DocUp Trigger_3");
        if (checkpoint.prepared && game.pawn) {
            const Vec3 loc = world.get_vec(game.pawn, "Location");
            host.log(format("route chapter1_progress: start PathNode_9 (%.2f, %.2f, %.2f) from the "
                            "checkpoint restore, %u stops; walks the loaded levels' collision",
                            loc.x, loc.y, loc.z, unsigned(route.size())));
        } else if (start_at_node("PathNode_9", -32768)) {
            const Vec3 loc = world.get_vec(game.pawn, "Location");
            host.log(format("route chapter1_progress: start PathNode_9 (%.2f, %.2f, %.2f), %u "
                            "stops; walks the loaded levels' collision",
                            loc.x, loc.y, loc.z, unsigned(route.size())));
        } else {
            host.log("route chapter1_progress: PathNode_9 or the pawn is missing");
        }
    } else if (!opt.route.empty()) {
        return stop(host, st, 2, "unknown route '" + opt.route + "'");

    }
    if (game.pawn && !boot) place_pawn_on_floor(world, game.pawn);
    int completed_checkpoint_frame = 0;
    if (boot) {
        completed_checkpoint_frame = checkpoint_apply(world, streaming, game, *boot, checkpoint_log);
        world.checkpoint_boot = nullptr;
    }

    host.log(format("game class %s", game.game_class.c_str()));
    if (game.game)
        host.log(format("WorldInfo.Game %s (class %s)", game.game->path().c_str(),
                        game.game->cls ? game.game->cls->path().c_str() : "?"));
    else
        host.log(format("WorldInfo.Game None (%s)", game.error.c_str()));
    Class* pc_class = lk.find_class("Engine.PlayerController");
    Class* pawn_class = lk.find_class("Engine.Pawn");
    int controllers = 0, pawns = 0;
    for (Object* a : world.actors()) {
        if (!world.is_live(a) || !a->cls) continue;
        if (pc_class && a->is_a(pc_class)) ++controllers;
        if (pawn_class && a->is_a(pawn_class)) ++pawns;
    }
    st->controllers = controllers;
    st->pawns = pawns;
    if (game.player_controller)
        host.log(format("player controller %s (class %s); controllers in the world %d",
                        game.player_controller->path().c_str(),
                        game.player_controller->cls ? game.player_controller->cls->path().c_str() : "?",
                        controllers));
    else
        host.log(format("player controller None (%s); controllers in the world %d",
                        game.error.c_str(), controllers));
    if (game.local_player)
        host.log(format("local player %s: input %s, camera %s", game.local_player->path().c_str(),
                        game.player_input ? game.player_input->path().c_str() : "None",
                        game.player_camera ? game.player_camera->path().c_str() : "None"));
    else
        host.log(format("local player None (%s)", game.error.c_str()));
    if (game.pawn) {
        const Vec3 loc = world.get_vec(game.pawn, "Location");
        const Rot3 rot = world.get_rot(game.pawn, "Rotation");
        host.log(format("pawn %s (class %s) at (%.2f, %.2f, %.2f) rotation (%d, %d, %d); pawns %d",
                        game.pawn->path().c_str(),
                        game.pawn->cls ? game.pawn->cls->path().c_str() : "?", loc.x, loc.y, loc.z,
                        rot.pitch, rot.yaw, rot.roll, pawns));
        host.log(format("pawn ground speed %.2f, accel rate %.2f, rotation rate (%d, %d, %d), "
                        "physics %u",
                        world.get_float(game.pawn, "GroundSpeed"),
                        world.get_float(game.pawn, "AccelRate"),
                        world.get_rot(game.pawn, "RotationRate").pitch,
                        world.get_rot(game.pawn, "RotationRate").yaw,
                        world.get_rot(game.pawn, "RotationRate").roll,
                        unsigned(world.get_byte(game.pawn, "Physics"))));
    } else {
        host.log(format("pawn None; pawns %d", pawns));
    }
    if (game.player_start)
        host.log(format("player start %s at PlayerStart location (%.2f, %.2f, %.2f)",
                        game.player_start->path().c_str(),
                        world.get_vec(game.player_start, "Location").x,
                        world.get_vec(game.player_start, "Location").y,
                        world.get_vec(game.player_start, "Location").z));
    else
        host.log("player start None");
    host.log(format("startup: %.1f ms, %llu steps, %llu actors live, %llu steps recorded",
                    t1 - t0, static_cast<unsigned long long>(st->steps_begin_play),
                    static_cast<unsigned long long>(world.actors().size()),
                    static_cast<unsigned long long>(game.steps.size())));
    for (const std::string& s : game.steps) host.log("  | " + s);

    if (!opt.inputs.empty()) {
        std::string line = "input:";
        for (const InputRange& r : opt.inputs)
            line += format(" %s[%d..%d]=%.3f", r.axis.c_str(), r.first, r.last, double(r.value));
        host.log(line);
    }
    if (opt.every > 0 && game.pawn)
        host.log(pose_line(world, game.pawn, "pose", 0, float(world.time())));
    if (opt.every > 0 && !animtree_has_frame_observer()) {
        animtree_set_trace_options(false, opt.every);
        animtree_set_frame_observer(
            [&host](const AnimFrameTrace& t) { host.log(animtree_trace_line(t)); });
    }
    const double t_ticks = host.now_ms();
    if (opt.defaults_observer) opt.defaults_observer(lk, -1);
    if (opt.start == "checkpoint" && checkpoint.prepared) {
        if (Kismet* k = world.kismet())
            for (const auto& saved : chapter1_checkpoint().delayed_audio)
                k->restore_delayed_activation(saved.op, saved.input, saved.remaining);
    }
    if (opt.particle_blade_probe && game.pawn)
        animtree_bind_blade_probe(lk,apt::property(game.pawn,"Mesh").object());
    bool probe_reported_sphinx_failure = false;
    auto probe_blade_combo = [&](int tick) {
        if (!opt.particle_blade_probe || !game.pawn || tick < 300) return;
        const int phase = (tick-300)%240;
        if (phase > 80 || phase%40 != 0) return;
        const char* clip_name = blade_probe_clips[phase/40];
        Object* mesh = apt::property(game.pawn,"Mesh").object();
        animtree_bind_blade_probe(lk,mesh);
        auto* tree = animtree_runtime(world,mesh);
        const Name clip = names().make(clip_name);
        if (!tree || !tree->valid() || !tree->find_sequence(clip)) {
            host.log(format("particle blade probe f%d missing clip %s",tick,clip_name));
            return;
        }
        for (auto* slot : tree->nodes()) {
            if (!apt::is_a(slot,"AliceGameAnimNode_BlendBySlot_Pawn") &&
                !apt::is_a(slot,"AnimNodeSlot")) continue;
            if (tree->play_custom_anim(slot,clip,1.f,.04f,.1f,false,true,0.f) > 0) {
                host.log(format("particle blade probe f%d clip %s slot %s",
                                tick,clip_name,slot->path().c_str()));
                return;
            }
        }
        // Some combat-checkpoint archetypes only expose locomotion nodes
        // until the weapon grant. Reuse the active idle node in this probe.
        for (auto* node : tree->nodes()) {
            if (!apt::is_a(node,"AnimNodeSequence")) continue;
            const auto sequence = apt::property(node,"AnimSeqName").as<Name>(PropKind::Name);
            const auto name = names().str(sequence);
            if (name != "AliceW_Idle_Random_1" && name != blade_probe_clips[0] &&
                name != blade_probe_clips[1] && name != blade_probe_clips[2]) continue;
            if (tree->set_anim(node,clip) && tree->play_anim(node,false,1.f,true,0.f,true)) {
                host.log(format("particle blade probe f%d clip %s sequence %s",
                                tick,clip_name,node->path().c_str()));
                return;
            }
        }
        host.log(format("particle blade probe f%d missing slot for %s",tick,clip_name));
    };
    const bool exclusive_requested = perf_was_on_at_entry || exclusive_at_entry;
    CacheHash pawn_bits;
    unsigned pawn_rows = 0;
    std::vector<perf::RootTick> roots;
    if (opt.root_profile) roots.reserve(opt.ticks);
    perf::reset_exclusive();
    const char* failed_button = nullptr;
    const auto gameplay_io = io_counters();
    bool lockon_down = false;
    bool vorpal_down = false;
    bool range_fire_down = false, accept_down = false, back_down = false, context_down = false;
    bool jump_down = false;
    bool aim_down = false;
    bool shrink_down = false;
    ScenarioFrame frame{&world, &local_player, &game, 0, &lk};
    double ti = 0;
    float frame_dt = opt.dt;
    bool stop_frame = false, request_failed = false;
    const std::function<bool(bool, float&)> prepare_tick = [&](bool gameplay, float& dt) {
        const int i = frame.frame;
        frame.gameplay_tick = gameplay;
        if (gameplay && !opt.route.empty() && route.active() && game.pawn && game.player_controller)
            route.tick(world, vm, game.pawn, game.player_controller, local_player, i, host, opt.route);
        if (opt.frames.begin && !opt.frames.begin(frame, &dt)) {
            stop_frame = true;
            return false;
        }
        if (!(dt > 0.f)) dt = opt.dt;
        if (gameplay) probe_blade_combo(i);
        frame_dt = dt;
        ti = host.now_ms();
        perf::exclusive_on = exclusive_requested;
        if (!gameplay) return true;
        if (request_frame >= 0 && i >= request_frame) {
            if (!streaming || !streaming->request(request_level,true))
                request_failed = true;
            if (request_failed) return false;
            request_frame = -1;
            host.log(format("scripted stream request frame %d level %s",i,request_level.c_str()));
        }
        if (!opt.stream_probe.empty() && streaming) {
            const std::string level="Chapter1_W1_VoT_06b";
            streaming->set_view_location(Vec3{1.e8f,1.e8f,1.e8f});
            if ((opt.stream_probe=="overlap" && i<70) ||
                (opt.stream_probe=="warm" && (i<10 || (i>=70 && i<130))))
                streaming->release_request(level);
            if (opt.stream_probe=="warm") {
                if (i==10 || i==130) { streaming->request(level,true); host.log(format("warm request f%d",i)); }
                if (i==70) { streaming->release_request(level); host.log("warm release f70"); }
            } else {
                if (i==10) {
                    if (auto* forest=level_collision_world(); forest && forest->async_loader)
                        forest->async_loader->prefetch(level, true);
                    host.log("overlap prefetch f10");
                }
                if (i==70) { streaming->request(level,true); host.log("overlap demand f70"); }
            }
        }
        return true;
    };
    const int first = opt.resume_checkpoint_tape ? completed_checkpoint_frame : 0;
    st->resume_tape_first_frame = first;
    if (first && request_frame < first) request_frame = -1;
    double startup_tick_ms[3]{};
    for (int i = first; i < opt.ticks; ++i) {
        if (checkpoint_runtime) checkpoint_runtime->poll_write(world);
        // The input device state at the start of the frame: every axis zeroed,
        // then the schedule's current values written on PlayerInput.
        local_player.begin_frame();
        if (opt.kismet_trace && opt.kismet_trace_from > 0 && i + 1 == opt.kismet_trace_from)
            world.kismet()->set_trace(true);
        FrameInput sample;
        sample_frame(opt.inputs, i, sample, [&](const std::string& axis, float value) {
            local_player.set_axis(axis.c_str(), value);
        });
        const bool lockon = sample.lockon, vorpal = sample.vorpal, jump = sample.jump;
        world.ui().set_buttons(sample.ui_buttons);
        if (opt.tutorial_standin) {
            const bool accept = (sample.ui_buttons & ui_button(UiButton::Accept)) != 0;
            const bool back = (sample.ui_buttons & ui_button(UiButton::Back)) != 0;
            if (!accept && accept_down) world.kismet()->gfx_key_up(13);
            if (!back && back_down) world.kismet()->gfx_key_up(27);
            accept_down = accept;
            back_down = back;
        }
        // Combat bindings act on gameplay ticks only; a menu pause holds their
        // edges until gameplay resumes.
        if (!world.ui().runtime().gameplay_paused()) {
            if (sample.context || context_down) {
                const auto used = local_player.set_context_button(sample.context);
                if (used.dispatched)
                    host.log(format("input f%d StartContextAction %s", i, used.script_ok ? "dispatched" : "failed"));
                context_down = sample.context;
            }
            // Cooked XboxTypeS_LeftTrigger and XboxTypeS_X combat binding edges.
            if (lockon != lockon_down) {
                const bool ok = world.event_parms(game.player_controller, "ChangeCameraMode",
                    [&](Function* fn, uint8_t* parms) {
                        if (Property* toggle = fn->find_prop(names().make("bToggleTargeting")))
                            bool_set(toggle, parms + toggle->offset, lockon);
                    });
                host.log(format("input f%d ChangeCameraMode %s %s", i, lockon ? "true" : "false",
                                ok ? "dispatched" : "failed"));
                if (!ok) {
                    failed_button = "ChangeCameraMode";
                    break;
                }
                Object* target = world.get_object(game.player_controller, "TargetingActor");
                Object* weapon = world.get_object(game.pawn, "Weapon");
                Object* inventory = world.get_object(game.pawn, "InvManager");
                Object* item = world.get_object(inventory, "InventoryChain");
                host.log(format("input f%d lock target %s combat %d lock allowed %d equipped %s inventory %s",
                                i, target ? target->path().c_str() : "None",
                                world.get_bool(game.pawn, "bCanCombat"),
                                world.get_bool(game.pawn, "bCanLockon"),
                                weapon ? weapon->path().c_str() : "None",
                                item ? item->path().c_str() : "None"));
                lockon_down = lockon;
            }
            if (jump != jump_down) {
                const char* exec = jump ? "Jump" : "JumpButtonReleased";
                Object* receiver = jump ? world.get_object(game.player_controller, "PlayerInput") : game.pawn;
                const bool dispatch = update_input_key_level(local_player.player_input(), names().make("XboxTypeS_A"),
                    jump ? InputKeyEvent::Pressed : InputKeyEvent::Released);
                const bool ok = !dispatch || world.event(receiver, exec);
                host.log(format("input f%d %s %s", i, exec, !dispatch ? "duplicate" : ok ? "dispatched" : "failed"));
                if (!ok) {
                    failed_button = exec;
                    break;
                }
                jump_down = jump;
            }
            if (vorpal != vorpal_down) {
                const char* exec = vorpal ? "VorpalBladeFirePress" : "VorpalBladeFireRelease";
                const bool ok = world.event(game.player_controller, exec);
                host.log(format("input f%d %s %s", i, exec, ok ? "dispatched" : "failed"));
                if (!ok) {
                    failed_button = exec;
                    break;
                }
                vorpal_down = vorpal;
            }
            if (sample.aim && !aim_down) {
                const bool ok = world.event(game.player_controller, "EnterFPSByRS");
                const auto* state = vm.current_state_frame(game.player_controller);
                host.log(format("input f%d EnterFPSByRS %s state=%s active=%d", i,
                                ok ? "dispatched" : "failed",
                                state && state->state ? state->state->path().c_str() : "None",
                                world.get_bool(game.player_controller, "bFirstPersonViewActive")));
                Object* controller = game.player_controller;
                Object* pawn = world.get_object(controller, "Pawn");
                host.log(format("input f%d aiming gates combat=%d aiming=%d cinematic=%d disabled=%d jump_pad=%d special=%d turning=%d physics=%d targeting=%d non_game_camera=%d", i,
                    world.get_bool(pawn, "bCanCombat"), world.get_bool(pawn, "bCanAiming"),
                    world.get_bool(controller, "bCinematicMode"),
                    world.get_bool(local_player.player_input(), "bDisableInputInCinematic"),
                    world.get_bool(pawn, "bInJumpPad"), world.get_byte(pawn, "SpecialMove"),
                    world.get_bool(pawn, "bIsTurning"), world.get_byte(pawn, "Physics"),
                    world.get_bool(controller, "bTargetingModeActive"),
                    world.get_bool(local_player.player_camera(), "bNonGamePlayCamera")));
                if (!ok) {
                    failed_button = "EnterFPSByRS";
                    break;
                }
            }
            aim_down = sample.aim;
            if (sample.shrink != shrink_down) {
                // Feed the cooked shrink commands without the shoulder's
                // separate sprint commands. PostSaveCheckpoint checks this
                // key level before it can request UnShrinking.
                update_input_key_level(local_player.player_input(), names().make("XboxTypeS_LeftShoulder"),
                                       sample.shrink ? InputKeyEvent::Pressed : InputKeyEvent::Released);
                const char* exec = sample.shrink ? "ChangeShrinkingMode" : "UnShrinking";
                const bool ok = world.event(game.player_controller, exec);
                host.log(format("input f%d %s %s", i, exec, ok ? "dispatched" : "failed"));
                if (!ok) {
                    failed_button = exec;
                    break;
                }
                shrink_down = sample.shrink;
            }
            if (sample.rangefire != range_fire_down) {
                const char* exec = sample.rangefire ? "RangeWeaponFirePress" : "RangeWeaponFireRelease";
                const bool ok = world.event(game.player_controller, exec);
                host.log(format("input f%d %s %s", i, exec, ok ? "dispatched" : "failed"));
                if (!ok) {
                    failed_button = exec;
                    break;
                }
                range_fire_down = sample.rangefire;
            }
        }
        frame.frame = i;
        frame.gameplay_tick = false;
        if (opt.frames.ui_input && !opt.frames.ui_input(frame)) break;
        if (opt.root_profile) roots.emplace_back();
        bool gameplay_tick = false;
        {
            perf::RootTickScope root_sample(opt.root_profile ? &roots.back() : nullptr);
            gameplay_tick = world.tick(opt.dt, prepare_tick);
            if (stop_frame) {
                if (opt.root_profile) roots.pop_back();
                break;
            }
            if (request_failed) return stop(host, st, 1, "scripted stream request failed: " + request_level);
            if (opt.load_bundle) for (const auto& line : bundle_diagnostics()) host.log(line);
            if (auto* service = world.sphinx_service(); service && !service->failure().empty()) {
                if (!opt.particle_blade_probe) return stop(host, st, 1, "Sphinx: " + service->failure());
                if (!probe_reported_sphinx_failure) {
                    host.log("particle blade probe continued after Sphinx stopped: " + service->failure());
                    probe_reported_sphinx_failure = true;
                }
            }
            if (game.player_controller)
                game.pawn = world.get_object(game.player_controller, "Pawn");
            if (gameplay_tick && checkpoint_runtime) checkpoint_runtime->end_tick(world);
            if (opt.defaults_observer) opt.defaults_observer(lk, i);
            {
                perf::RootZone<perf::RootAudio> root_audio;
                perf::ExclusiveZone audio(perf::kAudioMix);
                audio_tick(frame_dt, !gameplay_tick);
            }
        }
        perf::exclusive_on = false;
        const double tick_ms = host.now_ms() - ti;
        if (st->ticks_done < 3) startup_tick_ms[st->ticks_done] = tick_ms;
        if (opt.live_pad && st->tick_ms.size() >= 3900)
            st->tick_ms.erase(st->tick_ms.begin(), st->tick_ms.begin() + 300);
        st->tick_ms.push_back(tick_ms);
        ++st->ticks_done;
        if (exclusive_requested && i == 29) {
            host.log("exclusive window first 30 ticks (activation included)");
            perf::report_exclusive([&](const char* fmt, auto... args) { host.log(format(fmt, args...)); }, 30);
            perf::reset_exclusive();
        }
        if ((bit_dump || opt.pawn_bit_hash) && game.pawn) {
            const auto row = bit_dump_line(world, game.pawn, game.player_controller, i + 1,
                                           route.current(), route.current_index());
            if (opt.pawn_bit_hash) {
                pawn_bits.update(row.data(), row.size());
                pawn_bits.update("\n", 1);
                ++pawn_rows;
            }
            if (bit_dump) host.log(row);
        }
        if (bit_dump) {
            const auto& ui = world.ui().runtime();
            host.log(format("ui-bits f%d %llu %016llx", i + 1,
                            static_cast<unsigned long long>(ui.event_count()),
                            static_cast<unsigned long long>(ui.event_digest())));
        }
        if (opt.frames.end && !opt.frames.end(frame, tick_ms)) break;
        if (const auto& travel = world.chapter_travel(); !travel.map.empty()) {
            if (opt.follow_chapter_travel) story_profile = capture_chapter_progress(world, game);
            st->travel_map = travel.map;
            st->travel_chapter = travel.chapter;
            st->travel_chapter_index = travel.index;
            host.log("chapter travel requested " + travel.map + " / " + travel.chapter +
                     " (" + std::to_string(travel.index) + ")");
            break;
        }
        if (world.ui().title_continue()) {
            st->title_continue = true;
            break;
        }
        if (world.ui().title_new_game()) {
            st->title_new_game = true;
            break;
        }
        if (opt.every > 0 && game.pawn && (i + 1) % opt.every == 0)
            host.log(pose_line(world, game.pawn, "pose", i + 1, float(world.time())));
        if (opt.every > 0 && (i + 1) % opt.every == 0)
            if (Kismet* k = world.kismet())
                for (const std::string& line : k->spawned_report(i + 1)) host.log(line);
    }
    perf::exclusive_on = false;
    if (opt.live_pad) local_player.release_live_keys();
    if (checkpoint_runtime) {
        checkpoint_runtime->drain();
        world.checkpoint_runtime = nullptr;
    }
    host.log(format("gameplay package reopens %llu",
                    static_cast<unsigned long long>(io_delta(gameplay_io).native_reopens)));
    st->tick_total_ms = host.now_ms() - t_ticks;
    if (opt.pawn_bit_hash)
        host.log(format("pawn bit hash rows %u digest %016llx", pawn_rows,
                        static_cast<unsigned long long>(pawn_bits.digest())));
    if (opt.root_profile && !roots.empty()) {
        static constexpr const char* labels[perf::RootCount] = {
            "world tick", "script VM", "audio mix", "anim tree", "collision", "Kismet",
            "particle life/visual", "UI runtime", "Sphinx/fight", "streaming/collision activation"
        };
        for (size_t i = 0; i < std::min<size_t>(3, roots.size()); ++i) {
            std::string row = format("root profile startup tick %llu total_ms=%.6f",
                static_cast<unsigned long long>(i+first+1), startup_tick_ms[i]);
            for (int p = 0; p < perf::RootCount; ++p)
                row += format(" [%s]=%.6f", labels[p], roots[i].ns[p] / 1e6);
            host.log(row);
        }
        const size_t from = std::min<size_t>(30, roots.size() - 1);
        const size_t count = roots.size() - from;
        // Preserve the original C2 receipt for sealed validators and give
        // the additional scopes a separate clock-read accounting.
        unsigned long long reads = 0, extended_reads = 0;
        for (int phase = 0; phase < perf::RootCount; ++phase) {
            const bool extended = phase >= perf::RootParticle;
            unsigned long long calls = 0;
            uint64_t total = 0;
            std::vector<uint64_t> values;
            values.reserve(count);
            for (size_t i = from; i < roots.size(); ++i) {
                calls += roots[i].calls[phase];
                total += roots[i].ns[phase];
                values.push_back(roots[i].ns[phase]);
            }
            (extended ? extended_reads : reads) += 2 * calls;
            std::sort(values.begin(), values.end());
            host.log(format("root profile %ssteady %s ms p50 %.6f p95 %.6f mean %.6f calls/tick %.3f",
                extended ? "extended " : "", labels[phase],
                values[(count - 1) / 2] / 1e6, values[(95 * count - 1) / 100] / 1e6,
                total / (1e6 * count), double(calls) / count));
        }
        host.log(format("root profile steady ticks %u clock reads %llu reads/tick %.3f (simulation only)",
                        static_cast<unsigned>(count), reads, double(reads) / count));
        host.log(format("root profile extended steady ticks %u clock reads %llu reads/tick %.3f (simulation only)",
                        static_cast<unsigned>(count), extended_reads, double(extended_reads) / count));
    }
#ifdef AMR_FIGHT_DIAGNOSTICS
    if (auto* service = world.sphinx_service()) {
        const auto report = service->report();
        if (!report.empty()) host.log(report);
    }
#endif
    if (exclusive_requested) host.log("exclusive window remaining ticks (after tick 30)");
    if (exclusive_requested)
        perf::report_exclusive([&](const char* fmt, auto... args) { host.log(format(fmt, args...)); }, st->ticks_done > 30 ? st->ticks_done - 30 : 0);
    host.phase_done("ticks", st->tick_total_ms, host.heap());
    st->steps_ticks = vm.stats().steps - st->steps_begin_play;
    if (opt.memory_report) {
        st->memory_end = memory_report_lines(lk, "at end", host.heap());
        log_native_asset_memory(host, lk, "at end");
        auto log_decode = [&](const char* name, const AnimAssetDecodeSample& sample) {
            if (sample.cooked_bytes)
                host.log(format("native first use %s %llu bytes %.3f ms %s", name,
                                static_cast<unsigned long long>(sample.cooked_bytes),
                                sample.milliseconds, sample.path.c_str()));
        };
        log_decode("AnimSequence", animtree_largest_deferred_sequence(lk));
        log_decode("SkeletalMesh", animtree_largest_deferred_mesh(lk));
    }

    // The collision worlds the run used: traces see every level the streaming
    // hook loaded. The pawn uses the same world for manual and replay input.
    if (CollisionWorld* trace_world = collision_world()) {
        const CollisionStats& ts = trace_world->stats();
        CollisionWorld* move_world = movement_collision();
        const CollisionStats& ms = move_world ? move_world->stats() : ts;
        host.log(format("collision worlds: traces %llu triangles (%.2f MB), movement %llu "
                        "triangles (%.2f MB), %llu BVH nodes",
                        static_cast<unsigned long long>(ts.triangles),
                        double(ts.bytes) / (1024.0 * 1024.0),
                        static_cast<unsigned long long>(ms.triangles),
                        double(ms.bytes) / (1024.0 * 1024.0),
                        static_cast<unsigned long long>(ts.bvh_nodes)));
    }

    if (game.pawn) {
        host.log(pose_line(world, game.pawn, "final", st->ticks_done, float(world.time())));
        st->have_pawn = true;
        st->pawn_location = world.get_vec(game.pawn, "Location");
        st->pawn_velocity = world.get_vec(game.pawn, "Velocity");
        st->pawn_rotation = world.get_rot(game.pawn, "Rotation");
        st->pawn_speed = detmath::sqrt(st->pawn_velocity.x * st->pawn_velocity.x +
                                   st->pawn_velocity.y * st->pawn_velocity.y +
                                   st->pawn_velocity.z * st->pawn_velocity.z);
        st->pawn_ground_speed = world.get_float(game.pawn, "GroundSpeed");
    } else {
        host.log(pose_line(world, nullptr, "final", st->ticks_done, float(world.time())));
    }
    if (local_player.object())
        host.log(format("player ticks %d, last frame axes: forward %.3f turn %.3f strafe %.3f",
                        local_player.ticks(), double(local_player.axis("aBaseY")),
                        double(local_player.axis("aTurn")), double(local_player.axis("aStrafe"))));
    host.log(format("%d ticks of %.4f s: %.1f ms total, %.3f ms per tick, %llu steps per tick",
                    st->ticks_done, double(opt.dt), st->tick_total_ms,
                    st->ticks_done ? st->tick_total_ms / st->ticks_done : 0.0,
                    static_cast<unsigned long long>(
                        st->ticks_done ? st->steps_ticks / uint64_t(st->ticks_done) : 0)));

    int in_state = 0, running_code = 0, with_timers = 0;
    for (Object* a : world.actors()) {
        StateFrame& sf = vm.state_of(a);
        if (sf.state) ++in_state;
        if (sf.code_offset >= 0 || sf.latent) ++running_code;
        Property* tp = world.prop("Timers");
        if (tp && reinterpret_cast<ScriptArray*>(a->props + tp->offset)->num > 0) ++with_timers;
    }
    st->actors_live = world.actors().size();
    st->in_state = in_state;
    st->running_code = running_code;
    st->with_timers = with_timers;
    st->game_time = world.time();
    host.log(format("actors %llu: in a state %d, state code pending %d, with timers %d; game time "
                    "%.3f s",
                    static_cast<unsigned long long>(world.actors().size()), in_state, running_code,
                    with_timers, world.time()));

    if (streaming) {
        streaming->refresh_read_stats();
        if (opt.async_load > 0 || opt.root_profile)
            for (const auto& line : streaming->activation_report()) host.log(line);
        const StreamingStats& ss = streaming->stats();
        st->stream_levels = ss.levels;
        st->stream_initial = ss.initial;
        st->stream_loaded = ss.loaded;
        st->stream_failed = ss.failed;
        st->stream_requests = ss.requests;
        st->stream_events = ss.events;
        st->stream_actors_added = ss.actors_added;
        st->stream_objects = ss.objects;
        st->stream_tags_parsed = ss.tags_parsed;
        st->stream_tags_failed = ss.tags_failed;
        st->stream_file_bytes = ss.file_bytes;
        st->stream_bytes_read = ss.bytes_read;
        st->stream_export_bytes = ss.export_bytes;
        host.log(format("streaming %d levels (%d initial), %d loaded, %d failed; %d requests, %d "
                        "events, %d actors added, %d objects; %llu B read of %llu B in %llu B of "
                        "export bodies; tags %d parsed %d failed",
                        ss.levels, ss.initial, ss.loaded, ss.failed, ss.requests, ss.events,
                        ss.actors_added, ss.objects, static_cast<unsigned long long>(ss.bytes_read),
                        static_cast<unsigned long long>(ss.file_bytes),
                        static_cast<unsigned long long>(ss.export_bytes), ss.tags_parsed,
                        ss.tags_failed));
    }

    std::vector<std::pair<int, std::string>> errs;
    for (const auto& kv : world.event_errors()) errs.emplace_back(kv.second, kv.first);
    for (auto& error : take_native_export_errors()) errs.emplace_back(1, std::move(error));
    std::sort(errs.rbegin(), errs.rend());
    st->script_error_groups = errs.size();
    host.log(format("script error groups %llu", static_cast<unsigned long long>(errs.size())));
    for (size_t i = 0; i < errs.size() && i < opt.max_errors; ++i)
        host.log(format("  %6d  %s", errs[i].first, errs[i].second.c_str()));
    if (!vm.missing_natives().empty()) {
        host.log(format("unimplemented natives %llu",
                        static_cast<unsigned long long>(vm.missing_natives().size())));
        for (const std::string& n : vm.missing_natives()) host.log("  ! " + n);
    }
    st->runtime_notes = world.notes().size();
    host.log(format("runtime notes %llu", static_cast<unsigned long long>(world.notes().size())));
    for (const std::string& n : world.notes()) host.log("  | " + n);
    {
        const std::string matinee_report = kismet_matinee_report(world);
        if (!matinee_report.empty()) host.log(matinee_report);
    }
    if (opt.kismet_trace) {
        // Through the host log so the Vita card log carries the trace too.
        if (const Kismet* k = world.kismet()) {
            host.log(format("kismet trace (%llu lines, frame 0 = level start):",
                            static_cast<unsigned long long>(k->trace_lines().size())));
            for (const auto& entry : k->trace_lines()) host.log("  " + entry.second);
        }
        kismet_print_summary(world);
        if (const Kismet* k = world.kismet()) {
            for (const auto& entry : k->trace_lines()) {
                const auto& line = entry.second;
                if (line.find(" out ") != std::string::npos &&
                    line.find(" \"Finished\"") != std::string::npos)
                    host.log("kismet finished " + line);
            }
        }
    }
    if (!opt.route.empty()) {
        if (const Kismet* k = world.kismet()) {
            host.log(format("route %s kismet: %d touch firings, %d event activations, %d op "
                            "activations",
                            opt.route.c_str(), k->touch_activations(), k->event_activations(),
                            k->activations()));
            std::vector<std::pair<int, std::string>> counts;
            for (const auto& kv : k->event_class_counts()) counts.emplace_back(kv.second, kv.first);
            std::sort(counts.begin(), counts.end(),
                      [](const auto& a, const auto& b) {
                          if (a.first != b.first) return a.first > b.first;
                          return a.second < b.second;
                      });
            for (const auto& c : counts)
                host.log(format("  e %3d %s", c.first, c.second.c_str()));
            counts.clear();
            for (const auto& kv : k->op_class_counts()) counts.emplace_back(kv.second, kv.first);
            std::sort(counts.begin(), counts.end(),
                      [](const auto& a, const auto& b) {
                          if (a.first != b.first) return a.first > b.first;
                          return a.second < b.second;
                      });
            for (const auto& c : counts)
                host.log(format("  k %3d %s", c.first, c.second.c_str()));
            for (const std::string& line : k->touch_trace()) host.log("  t " + line);
        } else {
            host.log("route " + opt.route + " kismet: no instance");
        }
        route.report(host, opt.route);
    }
    if (opt.touch_broadphase == TouchBroadphaseMode::Check)
        host.log(format("touch_broadphase checked %llu ordered queries",
                        static_cast<unsigned long long>(world.touch_broadphase_checks())));
    if (opt.vm_fastpath == VmFastPath::Check) {
        const auto& fast = vm.fast_path_stats();
        host.log(format("vm_fastpath checked %llu mismatches %llu",
                        static_cast<unsigned long long>(fast.runs),
                        static_cast<unsigned long long>(fast.mismatches)));
        static constexpr const char* names[] = {"", "CalcAngleBetweenVectors", "GetCurrentStepInfo",
                                                 "IsInValidRange", "InSight", "CanSeeEx", "InitAPC"};
        for (size_t i = 1; i < std::size(names); ++i)
            host.log(format("vm_fastpath %s %llu", names[i],
                            static_cast<unsigned long long>(fast.by_body[i])));
        for (const auto& detail : fast.details) host.log("vm_fastpath mismatch " + detail);
    }
    st->vm_log_lines = vm.log().size();
    host.log(format("vm log lines %llu", static_cast<unsigned long long>(vm.log().size())));
    const bool vm_log_all = std::getenv("AMR_VM_LOG_ALL") != nullptr;
    std::unordered_set<std::string> shown;
    size_t shown_lines = 0;
    for (const std::string& line : vm.log()) {
        if (!vm_log_all && shown_lines >= opt.vm_log_lines) break;
        if (opt.vm_log_distinct && !shown.insert(line).second) continue;
        host.log("  | " + line);
        ++shown_lines;
    }

    st->steps_total = vm.stats().steps;
    st->vm_calls = vm.stats().calls;
    st->native_calls = vm.stats().native_calls;
    st->max_depth = vm.stats().max_depth;
    if (AudioRuntime* audio = audio_instance(vm)) {
        audio->shutdown_output();
        if (opt.audio_finished) opt.audio_finished(*audio);
    }
    if (failed_button)
        return stop(host, st, 1, std::string("input: ") + failed_button + " failed");
    if (opt.start == "w1_blade_approach" && !errs.empty())
        return stop(host, st, 1, "w1_blade_approach: " + errs.front().second);
    if (auto* forest=level_collision_world()) forest->save_identity_receipt();
    return 0;
}

}  // namespace

bool parse_input_schedule(const std::string& text, std::vector<InputRange>* out, std::string* why) {
    size_t at = 0;
    while (at < text.size()) {
        InputRange range;
        size_t comma = text.find(',', at);
        std::string item = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        at = comma == std::string::npos ? text.size() : comma + 1;
        if (item.empty()) continue;
        size_t c1 = item.find(':');
        if (c1 == std::string::npos) {
            *why = "input '" + item + "' has no frame range";
            return false;
        }
        std::string name = item.substr(0, c1);
        std::string rest = item.substr(c1 + 1);
        size_t c2 = rest.find(':');
        float value = 1.f;
        if (c2 != std::string::npos) {
            value = std::stof(rest.substr(c2 + 1));
            rest = rest.substr(0, c2);
        }
        size_t dash = rest.find('-');
        if (dash == std::string::npos) {
            *why = "input '" + item + "' has no frame range";
            return false;
        }
        range.first = std::stoi(rest.substr(0, dash));
        range.last = std::stoi(rest.substr(dash + 1));
        if (name == "forward") range.axis = "aBaseY";
        else if (name == "back") { range.axis = "aBaseY"; value = -value; }
        else if (name == "strafe") range.axis = "aStrafe";
        else if (name == "turn") range.axis = "aTurn";
        else if (name == "turnkey") range.axis = "aBaseX";
        else if (name == "lookup") range.axis = "aLookUp";
        else if (name == "up") range.axis = "aUp";
        else if (name == "mousex") range.axis = "aMouseX";
        else if (name == "mousey") range.axis = "aMouseY";
        else if (name == "ui_accept" || name == "ui_back" || name == "ui_start") range.axis = name;
        else if (name == "lockon" || name == "vorpal" || name == "rangefire" ||
                 name == "accept" || name == "use" || name == "jump" || name == "aim" || name == "shrink") {
            if (c2 != std::string::npos) {
                *why = "input button '" + name + "' does not take an axis value";
                return false;
            }
            range.button = name == "lockon" ? InputButton::LockOn :
                           name == "vorpal" ? InputButton::Vorpal :
                           name == "rangefire" ? InputButton::RangeFire :
                           name == "jump" ? InputButton::Jump :
                           name == "aim" ? InputButton::Aim :
                           name == "shrink" ? InputButton::Shrink :
                           name == "use" ? InputButton::Context : InputButton::Accept;
            range.axis = name;
        }
        else if (name == "circle") {
            // Circle holds the Back button ([GFxUI.KeyMap] key 27).
            if (c2 != std::string::npos) {
                *why = "input button 'circle' does not take an axis value";
                return false;
            }
            range.button = InputButton::Back;
            range.axis = name;
        }
        else {
            *why = "unknown input axis '" + name + "'";
            return false;
        }
        range.value = value;
        out->push_back(range);
    }
    return true;
}

FrameInput frame_input(const std::vector<InputRange>& inputs, int frame) {
    FrameInput out;
    sample_frame(inputs, frame, out, [&](const std::string& axis, float value) {
        out.axes.emplace_back(axis, value);
    });
    return out;
}

bool parse_run_config(const std::string& text, RunConfig* out, std::string* why) {
    RunConfig cfg;
    size_t at = 0;
    int line_no = 0;
    while (at <= text.size()) {
        size_t nl = text.find('\n', at);
        std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        at = nl == std::string::npos ? text.size() + 1 : nl + 1;
        ++line_no;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t sep = line.find('=');
        if (sep == std::string::npos) sep = line.find_first_of(" \t");
        std::string key = trim(line.substr(0, sep));
        std::string value = sep == std::string::npos ? "" : trim(line.substr(sep + 1));
        if (key.empty() || value.empty()) {
            *why = "line " + std::to_string(line_no) + ": expected 'key value'";
            return false;
        }
        try {
            if (key == "level") {
                if (value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
                    throw std::invalid_argument("invalid package name");
                cfg.levels.push_back(value);
            } else if (key == "particle_cook_in_bundles" || key == "pawn_bit_hash") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                if (key == "pawn_bit_hash") cfg.pawn_bit_hash = value == "1";
                else cfg.particle_cook_in_bundles = value == "1";
            } else if (key == "particle_cook") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                cfg.particle_cook = value == "1";
            } else if (key == "root_profile" || key == "audio_diagnostics" || key == "startup_profile") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                if (key == "root_profile") cfg.root_profile = value == "1";
                else if (key == "audio_diagnostics") cfg.audio_diagnostics = value == "1";
                else cfg.startup_profile = value == "1";
            } else if (key == "particle_vis") {
                if (value != "0" && value != "1" && value != "2")
                    throw std::invalid_argument("expected 0, 1 or 2");
                cfg.particle_vis = std::stoi(value);
            } else if (key == "particle_blade_probe") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                cfg.particle_blade_probe = value == "1";
            } else if (key == "particle_probe") {
                const int layers = std::stoi(value);
                if (layers < 0 || layers > int(particles::VisualSimulator::budget))
                    throw std::invalid_argument("particle_probe is outside the sprite ring capacity");
                cfg.particle_probe = unsigned(layers);
                cfg.particle_vis_probe = true;
            } else if (key == "particle_life") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                cfg.particle_life = value == "1";
            } else if (key == "memory" || key == "exclusive_profile" || key == "audio_thread") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                if (key == "memory") cfg.memory_report = value == "1";
                else if (key == "exclusive_profile") cfg.exclusive_profile = value == "1";
                else cfg.audio_thread = value == "1";
            } else if (key == "ticks") {
                cfg.ticks = std::stoi(value);
                if (cfg.ticks < 0) throw std::out_of_range("negative");
            } else if (key == "dt") {
                // Fractions are exact in float on both platforms: "dt 1/30"
                // is the same float as the host default, while the decimal
                // 0.0333333 is 9 ulp smaller and makes every integration
                // drift apart (REPORT-AJ).
                const size_t slash = value.find('/');
                if (slash != std::string::npos) {
                    const float num = std::stof(value.substr(0, slash));
                    const float den = std::stof(value.substr(slash + 1));
                    if (!(den > 0.f)) throw std::out_of_range("not positive");
                    cfg.dt = num / den;
                } else {
                    cfg.dt = std::stof(value);
                }
                if (!(cfg.dt > 0.f)) throw std::out_of_range("not positive");
            } else if (key == "every") {
                cfg.every = std::stoi(value);
                if (cfg.every < 0) throw std::out_of_range("negative");
            } else if (key == "input") {
                // "input none" is the no-input run the host gets by omitting
                // --input; any other value is the host --input grammar.
                cfg.input = (value == "none" || value == "off") ? std::string() : value;
            } else if (key == "route") {
                cfg.route = value;
            } else if (key == "begin_route") {
                if (value != "original" && value != "legacy") throw std::invalid_argument("expected original or legacy");
                cfg.begin_route = value;
            } else if (key == "loader_cycles") {
                cfg.loader_cycles = std::stoi(value);
                if (cfg.loader_cycles < 0 || cfg.loader_cycles > 50)
                    throw std::invalid_argument("loader_cycles must be 0..50");
            } else if (key == "load_bundle") {
                if(value!="0" && value!="1")throw std::invalid_argument("load_bundle must be 0 or 1");
                cfg.load_bundle=value=="1";
            } else if (key == "async_load") {
                if(value!="0" && value!="1" && value!="2") throw std::invalid_argument("expected 0, 1 or 2");
                cfg.async_load=value[0]-'0';
            } else if (key == "collision_source") {
                if (value != "legacy" && value != "cooked_flags") {
                    *why = "collision_source must be legacy or cooked_flags";
                    return false;
                }
                cfg.collision_cooked_flags = value == "cooked_flags";
            } else if (key == "touch_broadphase") {
                if (!parse_touch_broadphase(value, cfg.touch_broadphase))
                    throw std::invalid_argument("expected 0, 1 or check");
            } else if (key == "vm_fastpath") {
                if (!parse_vm_fastpath(value, cfg.vm_fastpath))
                    throw std::invalid_argument("expected 0, 1 or check");
            } else if (key == "level_collision") {
                if(value!="0" && value!="1" && value!="2") throw std::invalid_argument("expected 0, 1 or 2");
                cfg.level_collision=unsigned(value[0]-'0');
            } else if (key == "collision_hash_pipeline") {
                if (value != "0" && value != "1") throw std::invalid_argument("expected 0 or 1");
                cfg.collision_hash_pipeline = value == "1";
            } else if (key == "stream_probe") {
                if(value!="warm" && value!="overlap") throw std::invalid_argument("expected warm or overlap");
                cfg.stream_probe=value;
            } else if (key == "stream_request") {
                const size_t colon=value.find(':'); size_t used=0;
                int frame=std::stoi(value.substr(0,colon),&used);
                if(colon==std::string::npos || used!=colon || frame<0 || colon+1==value.size())
                    throw std::invalid_argument("expected FRAME:LEVEL");
                cfg.stream_request=value;
            } else if (key == "collision_verify") {
                if (value != "0" && value != "1") {
                    *why = "line " + std::to_string(line_no) + ": collision_verify must be 0 or 1";
                    return false;
                }
                cfg.collision_verify = value == "1";
            } else if (key == "bitdump") {
                if (value != "0" && value != "1") {
                    *why = "line " + std::to_string(line_no) + ": bitdump must be 0 or 1";
                    return false;
                }
                cfg.bit_dump = value == "1";
            } else if (key == "start") {
                if (!checkpoint_start_mode(value)) {
                    *why = "line " + std::to_string(line_no) +
                           ": start must be checkpoint, playerstart, w1_combat_checkpoint or w1_blade_approach";
                    return false;
                }
                cfg.start = value;
            } else {
                *why = "line " + std::to_string(line_no) + ": unknown key '" + key + "'";
                return false;
            }
        } catch (const std::exception&) {
            *why = "line " + std::to_string(line_no) + ": bad value for '" + key + "': " + value;
            return false;
        }
    }
    *out = cfg;
    return true;
}

int64_t ScenarioHost::checkpoint_utc_seconds() {
    return int64_t(std::time(nullptr));
}

int run_scenario(ScenarioHost& host, const ScenarioOptions& options, ScenarioStats* stats) {
    struct RestoreExtent {
        bool previous;
        ~RestoreExtent() { set_retail_extent(previous); }
    } restore{retail_extent_enabled()};
    (void)take_native_export_errors();
    ScenarioStats local;
    ScenarioStats* st = stats ? stats : &local;
    *st = ScenarioStats{};
    try {
        const std::string checkpoint_pack = options.save_dir.empty() ? std::string{} :
            checkpoint_pack_identity(options.package_dir);
        CheckpointSnapshot slot;
        CheckpointBootOrder boot_order;
        std::string why = "checkpoint storage is disabled";
        const auto read_slot = [&] {
            slot = {};
            if (options.save_dir.empty() || !read_checkpoint(options.save_dir, slot, why)) return false;
            if (checkpoint_pack.empty() || slot.pack_id != checkpoint_pack ||
                slot.core_revision != body_blob_revision()) {
                why = "checkpoint belongs to a different core revision or package pack";
                return false;
            }
            try {
                boot_order = checkpoint_boot_order(slot);
            } catch (const std::exception& e) {
                why = e.what();
                return false;
            }
            return true;
        };
        bool available = read_slot();
        bool loading = options.load_checkpoint;
        ScenarioOptions chapter = options;
        ChapterProgress story_profile;
        for (;;) {
            if (loading) {
                chapter.chapter_arrival = -1;
                if (!available) return stop(host, st, 1, "checkpoint load rejected: " + why);
                chapter.levels = boot_order.startup;
                chapter.packages.clear();
                chapter.start = "playerstart";
                chapter.route.clear();
            }
            set_retail_extent(chapter.retail_extent || chapter.chapter_arrival >= 0);
            const bool title = !chapter.levels.empty() && chapter.levels.front() == "AliceEntry";
            const int result = run(host, chapter, st, loading ? &slot : nullptr,
                                   available, checkpoint_pack, available ? &slot : nullptr, story_profile);
            const bool story = options.follow_chapter_travel && !st->travel_map.empty();
            if (result || (!story && !st->title_new_game && !st->title_continue)) return result;

            // run() has joined its writer and destroyed the world. Read the
            // published slot again, never the copy from before gameplay.
            loading = st->title_continue;
            if (!story) story_profile = {};
            available = read_slot();
            if (loading && !available)
                return stop(host, st, 1, "checkpoint travel rejected: " + why);

            // Preserve the shared frame budget across worlds. Resume tapes
            // and explicit native retention images belong to the old map.
            chapter.ticks -= st->ticks_done + st->resume_tape_first_frame;
            if (chapter.ticks <= 0) return result;
            chapter.resume_checkpoint_tape = false;
            chapter.levels.clear();
            chapter.chapter_arrival = -1;
            chapter.native_retention_file.clear();
            chapter.packages.clear();
            chapter.start = "playerstart";
            chapter.inputs.erase(std::remove_if(chapter.inputs.begin(), chapter.inputs.end(),
                                                [](const InputRange& input) {
                return input.axis == "ui_accept" || input.axis == "ui_back" || input.axis == "ui_start";
            }), chapter.inputs.end());
            if (story) {
                chapter.levels = {st->travel_map};
                chapter.chapter_arrival = st->travel_chapter_index;
                chapter.route.clear();
                chapter.collision_cache_file.clear();
                chapter.stream_request.clear();
                chapter.have_stream_view = false;
                host.log("Chapter travel: starting " + st->travel_map + " / " + st->travel_chapter);
                core_natives_seed(0x12345678u);
                gfx_reset();
            } else if (loading) {
                host.log(std::string(title ? "Title Continue: restoring " : "Checkpoint restart: restoring ") +
                         slot.map);
            } else {
                host.log("Title New Game: starting Chapter1_L1_P at PlayerStart");
                gfx_reset();
            }
            *st = ScenarioStats{};
        }
    } catch (const VmError& e) {
        return stop(host, st, 1, "script error " + e.message);
    } catch (const std::bad_alloc&) {
        return stop(host, st, 1, "out of memory");
    } catch (const std::exception& e) {
        return stop(host, st, 1, e.what());
    }
}

}  // namespace amr
