#include "host_checks.h"
#include "me_force_field.h"
#include "particle_cylinder.h"
#include "particle_kill_box.h"
#include "particle_look.h"
#include "particle_turn.h"
#include "particle_visual.h"
#include "ue_math.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <deque>
#include <map>
#include <tuple>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

namespace amr::particles {
#if ME_HOST_CHECKS
bool draw_unseen = std::getenv("ME_PARTICLE_UNSEEN") != nullptr;
float cover_limit = std::getenv("ME_PARTICLE_COVER_LIMIT") ? float(std::atof(std::getenv("ME_PARTICLE_COVER_LIMIT"))) : 0.f;
#else
bool draw_unseen = false;
float cover_limit = 0;
#endif

namespace {
constexpr float tau = 6.283185307179586f;
constexpr Vec3 one{1,1,1};
Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 mul(Vec3 a, float b) { return {a.x*b, a.y*b, a.z*b}; }
Vec3 mul(Vec3 a, Vec3 b) { return {a.x*b.x, a.y*b.y, a.z*b.z}; }
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
float length(Vec3 v) { return std::sqrt(dot(v,v)); }
Vec3 unit(Vec3 a) { const float n = length(a); return n > 1e-6f ? mul(a, 1/n) : Vec3{}; }
Vec3 rotated(const VisualPose& p, Vec3 v) {
    return add(add(mul(p.axes[0],v.x),mul(p.axes[1],v.y)),mul(p.axes[2],v.z));
}
Vec3 normal(const VisualPose& p, Vec3 v) { return rotated(p, mul(v, p.scale)); }
Vec3 point(const VisualPose& p, Vec3 v) { return add(p.origin, normal(p,v)); }
Vec3 inverse_normal(const VisualPose& p, Vec3 v) {
    return {p.scale.x ? dot(v,p.axes[0])/p.scale.x : 0,
            p.scale.y ? dot(v,p.axes[1])/p.scale.y : 0,
            p.scale.z ? dot(v,p.axes[2])/p.scale.z : 0};
}
float bounded(float v, float hi) { return std::isfinite(v) ? std::clamp(v, 0.f, hi) : 0; }
uint8_t byte(float v) { return uint8_t(bounded(v, 1) * 255.f + .5f); }

struct XYZ {
    std::vector<float> x, y, z;
    void resize(size_t n) { x.resize(n); y.resize(n); z.resize(n); }
    void reserve(size_t n) { x.reserve(n); y.reserve(n); z.reserve(n); }
    Vec3 get(size_t i) const { return {x[i], y[i], z[i]}; }
    void set(size_t i, Vec3 v) { x[i]=v.x; y[i]=v.y; z[i]=v.z; }
    void copy(size_t dst, size_t src) { set(dst, get(src)); }
};

struct OrbitPayload {
    XYZ base_offset, offset, rotation, base_rate, rate;
    void resize(size_t n) {
        base_offset.resize(n); offset.resize(n); rotation.resize(n); base_rate.resize(n); rate.resize(n);
    }
    void reserve(size_t n) {
        base_offset.reserve(n); offset.reserve(n); rotation.reserve(n); base_rate.reserve(n); rate.reserve(n);
    }
    void copy(size_t dst, size_t src) {
        base_offset.copy(dst,src); offset.copy(dst,src); rotation.copy(dst,src);
        base_rate.copy(dst,src); rate.copy(dst,src);
    }
};

struct Live {
    XYZ position, velocity, base_velocity, size, base_size, color, base_color, orbit;
    std::vector<float> rotation, rotation_rate, base_rotation_rate, age, lifetime, relative, alpha, base_alpha;
    std::vector<float> subuv_time, blend;
    std::vector<uint8_t> first, second;
    std::vector<std::array<float,4>> dynamic;
    std::vector<Vec3> mesh_rotation, mesh_rotation_rate, base_mesh_rotation_rate;
    size_t count() const { return age.size(); }
    auto vectors() { return std::tie(position,velocity,base_velocity,size,base_size,color,base_color,orbit); }
    auto scalars() {
        return std::tie(rotation,rotation_rate,base_rotation_rate,age,lifetime,relative,alpha,base_alpha,
                        subuv_time,blend,first,second,dynamic,mesh_rotation,mesh_rotation_rate,base_mesh_rotation_rate);
    }
    void reserve(size_t n, bool has_dynamic, bool mesh) {
        std::apply([&](auto&... c) { (c.reserve(n), ...); }, vectors());
        std::apply([&](auto&... c) { (c.reserve(n), ...); },
                   std::tie(rotation,rotation_rate,base_rotation_rate,age,lifetime,relative,alpha,base_alpha,
                            subuv_time,blend,first,second));
        if (has_dynamic) dynamic.reserve(n);
        if (mesh) { mesh_rotation.reserve(n); mesh_rotation_rate.reserve(n); base_mesh_rotation_rate.reserve(n); }
    }
    void resize(size_t n, bool has_dynamic, bool mesh) {
        std::apply([&](auto&... c) { (c.resize(n), ...); }, vectors());
        const size_t nd = has_dynamic ? n : 0;
        std::apply([&](auto&... c) { (c.resize(n), ...); },
                   std::tie(rotation,rotation_rate,base_rotation_rate,age,lifetime,relative,alpha,base_alpha,
                            subuv_time,blend,first,second));
        dynamic.resize(nd);
        mesh_rotation.resize(mesh ? n : 0);
        mesh_rotation_rate.resize(mesh ? n : 0);
        base_mesh_rotation_rate.resize(mesh ? n : 0);
    }
    void copy(size_t dst, size_t src) {
        std::apply([&](auto&... c) { (c.copy(dst,src), ...); }, vectors());
        std::apply([&](auto&... c) { ((c.empty() ? void() : void(c[dst]=c[src])), ...); }, scalars());
    }
};

struct SpawnPlan {
    size_t births = 0, rate_births = 0;
    float start = 0, increment = 0;
};

struct TrailPoint {
    TrailEdges edges;
    float birth = 0, lifetime = 0;
    Vec3 color{1,1,1};
    float alpha = 1;
};

struct Trail2State {
    std::deque<TrailPoint> points;
    TrailEdges last{};
    Vec3 tangent{};
};

struct Emitter {
    const Slot* slot = nullptr;
    const Lod* level = nullptr;
    VisualPriority priority = VisualPriority::Effect;
    Random rng;
    std::vector<Random> seeded;
    std::vector<size_t> sibling_slot, sibling_cursor;
    std::vector<XYZ> acceleration;
    std::vector<OrbitPayload> orbits;
    std::vector<uint8_t> fired;
    Live live;
    SpawnPlan spawn;
    std::unique_ptr<Trail2State> trail;
    bool mesh_fov_marker = false, inherit_mesh_rotation = false;
    bool mesh_cue = false, mesh_fallback = false;
    Vec3 old_origin{}, mesh_min{}, mesh_max{};
    float delay = 0, duration = 0, seconds = 0, loop_time = 0, time = 0, fraction = 0;
    int lod = -1, loops = 0;
    bool paused = false, has_dynamic = false;
    Vec3 attractor{};
    float attractor_range = 0, attractor_scale = 1;

    void reserve(size_t n) {
        // Preallocate a capped chunk for this emitter's admitted records.
        // Grow geometrically in 32-record blocks when its previous chunk fills.
        size_t capacity = live.age.capacity();
        if (n > capacity) {
            const size_t grown = std::max(n,capacity*2);
            const size_t limit = level && level->mesh ? VisualSimulator::mesh_budget : VisualSimulator::budget;
            capacity = std::min(limit,(grown+31)&~size_t(31));
        }
        live.reserve(capacity,has_dynamic,level && level->mesh);
        for (size_t j = 0; level && j < level->modules.size(); ++j) {
            if (level->modules[j].kind == Kind::Acceleration) acceleration[j].reserve(capacity);
            if (level->modules[j].kind == Kind::Orbit) orbits[j].reserve(capacity);
        }
    }
    void resize(size_t n) {
        live.resize(n,has_dynamic,level && level->mesh);
        for (size_t j = 0; level && j < level->modules.size(); ++j) {
            if (level->modules[j].kind == Kind::Acceleration) acceleration[j].resize(n);
            if (level->modules[j].kind == Kind::Orbit) orbits[j].resize(n);
        }
    }
    template<class Predicate> void cull(Predicate dead) {
        size_t count = live.count();
        for (size_t i = count; i-- > 0;) {
            if (!dead(i)) continue;
            const size_t last = --count;
            if (i == last) continue;
            live.copy(i,last);
            for (size_t j = 0; j < level->modules.size(); ++j) {
                if (level->modules[j].kind == Kind::Acceleration) acceleration[j].copy(i,last);
                if (level->modules[j].kind == Kind::Orbit) orbits[j].copy(i,last);
            }
        }
        if (count != live.count()) resize(count);
    }
};

struct Component {
    uint32_t generation = 0;
    std::shared_ptr<const Program> program;
    std::vector<VisualParameter> parameters;
    std::vector<Emitter> emitters;
    std::vector<size_t> births;
    VisualPose pose;
    Vec3 owner_scale{1,1,1};
    float dt = 0, fov = 0, world_dilation = 1;
    float fluid_dt = 0;    // the part of dt that the fluid goes through
    size_t work_index = 0;

    float missed = 0;      // seconds that it was not simulated, because nobody could see it
    float missed_fluid = 0;
    float reach = 0;       // the farthest part of it from its origin
    bool returning = false, late = false;
    bool shown = true;     // false: its owner, its component or its level is hidden
    int lod = 0;  // of the automatic method: kept while the effect is out of sight, as on the PC

    bool active = true, pending = false, pose_known = false, player_owned = false;
    bool suppress = false, reserved_cue = false;
};

struct SwingLayer {
    const Lod* lod;
    TrailPoint appearance;
};
struct Swing {
    std::shared_ptr<const Program> program;
    std::vector<SwingLayer> layers;
    std::deque<TrailPoint> points;
    float max_lifetime = 0, last_window = 0;
};

// The PC gives an emitter with a fluid the time of its fluid for all: its clock, the births, the modules, the age.
float step_of(const Component& c, const Lod& l) { return l.fluid ? c.fluid_dt : c.dt; }

bool spawnable(const Lod& lod) {
    if (!lod.visual) return false;
    if (lod.mesh) return !lod.visual->mesh_triangles.empty();
    return lod.visual->sprite || lod.trail.render_as_blade;
}

void trail_birth(TrailPoint& point, const Lod& lod, float time, Random& rng, const Parameters& params) {
    for (const auto& m : lod.modules) {
        if (m.kind == Kind::Lifetime) point.lifetime += m.value.scalar(time,rng,params);
        if (m.kind == Kind::Color || m.kind == Kind::ColorLife) {
            const float clock = m.kind == Kind::Color ? time : 0;
            if (m.value.valid()) point.color = m.value.value(clock,rng,params);
            if (m.extra.valid()) point.alpha = m.extra.scalar(clock,rng,params);
        }
    }
    if (!(point.lifetime > 0)) point.lifetime = .25f;
}

Vec3 hermite(Vec3 from, Vec3 to, Vec3 from_tangent, Vec3 to_tangent, float t) {
    const float t2 = t*t, t3 = t2*t;
    const float chord = length(sub(to,from));
    return add(add(mul(from,2*t3-3*t2+1),mul(to,3*t2-2*t3)),
               add(mul(from_tangent,chord*(t3-2*t2+t)),mul(to_tangent,chord*(t3-t2))));
}

void update_blade_trail(Emitter& e, const Component& c) {
    auto& trail = *e.trail;
    auto& points = trail.points;
    points.erase(std::remove_if(points.begin(),points.end(),[&](const auto& sample) {
        return e.seconds-sample.birth > sample.lifetime;
    }),points.end());
    if (!e.spawn.births) return;
    const auto& lod = *e.level;
    const auto& settings = lod.trail;
    TrailEdges pair;
    for (size_t edge = 0; edge < 2; ++edge) {
        const auto& p = settings.local_base_points[edge];
        pair[edge] = point(c.pose,{p[0],p[1],p[2]});
    }
    const auto previous = trail.last;
    Vec3 current_tangent = c.pose.axes[0];
    Vec3 old_tangent = trail.tangent;
    size_t request = 1;
    if (!points.empty()) {
        const Vec3 delta[] = {sub(pair[0],previous[0]),sub(pair[1],previous[1])};
        const float d0 = length(delta[0]), d1 = length(delta[1]);
        const float distance = std::max(d0,d1);
        if (!(distance > settings.min_particle_distance) || !std::isfinite(distance)) return;
        const Vec3 direction = delta[d1 > d0];
        if (dot(current_tangent,direction) < 0) current_tangent = mul(current_tangent,-1);
        if (dot(old_tangent,direction) < 0) old_tangent = mul(old_tangent,-1);
        const float interval = settings.use_min_particle_distance ?
            settings.min_particle_distance : settings.min_tessellation_distance;
        if (interval > 1e-8f && distance > interval)
            request += size_t(std::min(std::floor(double(distance)/interval),double(UINT32_MAX)));
    }
    trail.last = pair;
    trail.tangent = current_tangent;
    const size_t cap = size_t(std::min<uint64_t>(uint64_t(settings.max_trails) *
        settings.max_particles_per_trail,VisualSimulator::trail_budget));
    if (cap < 2) return;
    if (settings.loop_spawn && points.size()+request > cap) {
        const size_t remove = points.size()+request-cap+1;
        if (remove < points.size())
            points.erase(points.begin(),points.begin()+remove);
    }
    const size_t admitted = points.size() < cap ? std::min(request,cap-1-points.size()) : 0;
    const Parameters params{nullptr,&c.parameters};
    for (size_t i = 1; i <= admitted; ++i) {
        TrailPoint sample{pair,e.seconds};
        if (i < request) {
            const float t = float(i)/float(request);
            for (size_t edge = 0; edge < 2; ++edge)
                sample.edges[edge] = hermite(previous[edge],pair[edge],old_tangent,current_tangent,t);
        }
        trail_birth(sample,lod,e.time,e.rng,params);
        points.push_back(sample);
    }
}

void timing(Emitter& e, const Program& p) {
    const auto& l = *e.level;
    e.delay = l.delay_range ? l.delay_low + (l.delay-l.delay_low)*e.rng.draw() : l.delay;
    e.delay += p.delay_range ? p.delay_low+(p.delay-p.delay_low)*e.rng.draw() : p.delay;
    if (l.delay_first && e.loops) e.delay = 0;
    e.duration = e.delay + (l.duration_range ?
        l.duration_low+(l.duration-l.duration_low)*e.rng.draw() : l.duration);
}

void reset_seed(Emitter& e, size_t j, const Parameters& params) {
    const Module& m = e.level->modules[j];
    float parameter = 0;
    const bool instance = m.seed_from_instance && m.visual && params.scalar(m.visual->seed_key, &parameter)
        && std::isfinite(parameter) && std::fabs(parameter) < 2147483520.f;
    if (instance && !m.seed_is_index) {
        e.seeded[j].seed = uint32_t(int32_t(parameter));
        return;
    }
    const size_t count = m.seeds.size();
    if (!count) {
        e.seeded[j].seed = e.rng.seed ^ uint32_t(j * 16777619u);
        return;
    }
    const size_t n = instance ? size_t(std::clamp(parameter, 0.f, float(count-1))) :
        m.random_seed ? size_t(e.rng.draw()*float(count)) : 0;
    e.seeded[j].seed = uint32_t(m.seeds[n]);
}

void setup_lod(Emitter& e, int lod, const Component& c) {
    if (!e.slot->present || e.slot->lods.empty()) return;
    const int selected = lod >= 0 && size_t(lod) < e.slot->lods.size() ? lod : 0;
    if (selected == e.lod) return;
    const Lod* next = &e.slot->lods[size_t(selected)];
    if (!next->enabled || !spawnable(*next) ||
        (e.level && next->local != e.level->local)) e.resize(0);
    if (next->enabled && next->trail.render_as_blade) {
        if (!e.trail) e.trail = std::make_unique<Trail2State>();
    } else {
        e.trail.reset();
    }
    e.level = next;
    e.lod = selected;
    e.paused = !c.active && next->kill_on_deactivate;
    // A level that is switched off has its modules too, and a stop of the effect resizes their columns.
    const size_t n = next->modules.size();
    e.acceleration.resize(n);
    e.orbits.resize(n);
    if (!next->enabled || !spawnable(*next)) return;
    if (next->mesh) {
        e.mesh_min = e.mesh_max = next->visual->mesh_triangles.front().position;
        for (const auto& vertex : next->visual->mesh_triangles) {
            const auto& p = vertex.position;
            e.mesh_min = {std::min(e.mesh_min.x,p.x),std::min(e.mesh_min.y,p.y),std::min(e.mesh_min.z,p.z)};
            e.mesh_max = {std::max(e.mesh_max.x,p.x),std::max(e.mesh_max.y,p.y),std::max(e.mesh_max.z,p.z)};
        }
    }
    timing(e, *c.program);
    e.fired.assign(next->bursts.size(), 0);
    for (size_t i = 0; i < e.fired.size(); ++i)
        e.fired[i] = next->bursts[i].time < e.time;
    e.seeded.resize(n);
    e.sibling_slot.assign(n, c.emitters.size());
    e.sibling_cursor.assign(n, 0);
    e.has_dynamic = false;
    e.inherit_mesh_rotation = false;
    const Parameters params{nullptr, &c.parameters};
    for (size_t j = 0; j < n; ++j) {
        const Module& m = next->modules[j];
        if (m.seeded) reset_seed(e,j,params);
        if (m.kind == Kind::Dynamic) e.has_dynamic = true;
        if (m.kind == Kind::MeshRotation) e.inherit_mesh_rotation |= m.flag1;
        if (m.kind != Kind::Sibling || !m.visual || m.visual->source_key.empty()) continue;
        for (size_t k = 0; k < c.emitters.size(); ++k)
            if (c.program->slots[k].visual_name == m.visual->source_key) {
                e.sibling_slot[j] = k;
                break;
            }
    }
    e.resize(e.live.count());
}

void plan(Emitter& e, const Component& c) {
    e.spawn = {};
    if (!e.level || !e.level->enabled || !spawnable(*e.level) || e.paused) return;
    const Lod& l = *e.level;
    const float dt = step_of(c,l);
    const bool first = e.seconds == 0;
    e.seconds += dt;
    e.loop_time += dt;
    const bool looped = e.duration > .0001f &&
        (l.legacy ? e.seconds >= e.duration * float(e.loops+1) : e.loop_time >= e.duration);
    if (looped) {
        ++e.loops;
        if (!l.legacy) e.loop_time = c.late ? std::fmod(e.loop_time,e.duration) : e.loop_time-e.duration;
        std::fill(e.fired.begin(),e.fired.end(),0);
        if (l.recalc || (l.delay_first && e.loops==1)) timing(e,*c.program);
        for (size_t j = 0; j < l.modules.size(); ++j)
            if (l.modules[j].seeded && l.modules[j].reset_seed)
                reset_seed(e,j,Parameters{nullptr,&c.parameters});
    }
    const float clock = l.legacy ? (e.duration > .0001f ? std::fmod(e.seconds,e.duration) : e.seconds)
                                 : e.loop_time;
    e.time = clock - e.delay;
    e.cull([&](size_t i) { return e.live.relative[i] > 1; });
    if (!l.has_spawn || c.suppress || !c.active || e.time < 0 ||
        (!first && l.loops && e.loops >= l.loops && e.seconds >= e.duration*float(l.loops))) return;

    const Parameters p{nullptr, &c.parameters};
    const float scale = l.rate_scale.valid() ? l.rate_scale.scalar(e.time,e.rng,p) : 1;
    // The Grunt ink Trail2 serializes an empty local lookup and inherits
    // Default__ParticleModuleSpawn.Rate (20/s) from the Engine package.
    const float authored_rate = e.trail && !l.rate.valid() ? 20.f : l.rate.scalar(e.time,e.rng,p);
    const float rate = bounded(authored_rate * scale, 1e6f);
    size_t bursts = 0;
    for (size_t i = 0; i < l.bursts.size(); ++i) {
        const auto& b = l.bursts[i];
        if (e.fired[i] || b.time > e.time) continue;
        const float u = b.low >= 0 ? e.rng.draw() : 1;
        const int low = b.low >= 0 ? b.low : 0;
        bursts += size_t(bounded(float(low)+std::round(u*(float(b.count)-float(low))), 1e6f));
        e.fired[i] = 1;
    }
    const float rate_dt = bursts ? std::max(dt,.00001f) : dt;
    const float expected = e.fraction + rate * rate_dt;
    const float whole = std::floor(expected);
    e.spawn.rate_births = size_t(whole);
    e.spawn.increment = rate > 0 ? 1/rate : 0;
    e.spawn.start = rate_dt + (e.fraction-1)*e.spawn.increment;
    e.spawn.births = e.spawn.rate_births + bursts;
    e.fraction = expected-whole;
}

Vec3 force_space(const Module& m, const Component& c, const Lod& l, Vec3 v) {
    if (l.local && m.flag1) v = inverse_normal(c.pose,v);
    else if (!l.local && !m.flag1) v = normal(c.pose,v);
    return m.flag2 ? mul(v,c.pose.scale) : v;
}

void add_velocity(Live& p, size_t i, Vec3 v, bool base) {
    p.velocity.set(i,add(p.velocity.get(i),v));
    if (base) p.base_velocity.set(i,add(p.base_velocity.get(i),v));
}

void select_subuv(const Lod& l, const Module& m, Live& p, size_t i, float t,
                  Random& rng, const Parameters& params, bool birth) {
    const auto& v = *l.visual;
    if (!v.subuv) return;
    if (!birth && p.relative[i] > 1) return;
    const unsigned cells = unsigned(v.columns)*v.rows;
    float blend = 0;
    unsigned index;
    if (v.subuv >= 3) {
        if (!birth && v.random_changes == 0) return;
        const float period = v.random_changes > 0 ? .99f/(float(v.random_changes)+1) : 1;
        if (p.subuv_time[i] != 0 && p.relative[i]-p.subuv_time[i] <= period) return;
        blend = rng.draw();
        index = unsigned(blend * float(cells));
        p.subuv_time[i] = p.relative[i];
    } else {
        const float frame = m.value.scalar(t,rng,params);
        index = unsigned(bounded(frame, float(cells-1)));
        blend = bounded(std::fabs(frame-float(index)), 1);
    }
    const bool interpolated = v.subuv == 2 || v.subuv == 4;
    p.first[i] = uint8_t(index);
    p.second[i] = uint8_t(interpolated ? (index+1)%cells : index);
    p.blend[i] = interpolated ? blend : 0;
}

void apply_module(Emitter& e, const Component& c, size_t j, size_t i, bool birth) {
    const auto& l = *e.level;
    const auto& m = l.modules[j];
    const Parameters params{nullptr,&c.parameters};
    Random& rng = birth && m.seeded ? e.seeded[j] : e.rng;
    auto& p = e.live;
    const float t = e.time, life = p.relative[i], age = p.age[i], dt = step_of(c,l);
    auto value = [&](const Distribution& d, float clock, Vec3 fallback = {}) {
        return d.valid() ? d.value(clock,rng,params) : fallback;
    };
    auto scalar = [&](const Distribution& d, float clock, float fallback = 0) {
        return d.valid() ? d.scalar(clock,rng,params) : fallback;
    };
    switch (m.kind) {
    case Kind::Lifetime:
        if (birth) {
            p.lifetime[i] += scalar(m.value,t);
            if (p.lifetime[i] > 0) p.relative[i] = age/p.lifetime[i];
        }
        break;
    case Kind::Location:
        if (birth) {
            const Vec3 v = value(m.value,t);
            p.position.set(i,add(p.position.get(i),l.local?v:normal(c.pose,v)));
        }
        break;
    case Kind::Sphere: case Kind::Cylinder:
        if (birth) {
            const bool sphere = m.kind == Kind::Sphere;
            const unsigned axis = sphere ? 3 : std::min<unsigned>(m.mode,2);
            const Vec3 center = value(m.value,t);
            const Vec3 dir = primitive_direction(m.axes,rng);
            const float radius = scalar(m.extra,t);
            const float height = sphere ? 0 : scalar(m.third,t);
            const CylinderRules rules{axis,m.flag1,m.flag3};
            const Vec3 offset = sphere ? add(center,mul(m.flag1 || dot(dir,dir)>1 ? unit(dir) : dir,radius))
                                       : cylinder_offset(dir,center,radius,height,rules);
            const Vec3 placed = l.local ? offset : normal(c.pose,offset);
            p.position.set(i,add(p.position.get(i),placed));
            if (m.flag2) {
                const Distribution& scale = sphere ? m.third : m.visual->cylinder_velocity;
                const Vec3 v = sphere ? sub(placed,center) : cylinder_speed(placed,center,rules);
                add_velocity(p,i,mul(v,scalar(scale,t,1)),true);
            }
        }
        break;
    case Kind::Sibling:
        if (birth && e.sibling_slot[j] < c.emitters.size()) {
            const Emitter& src = c.emitters[e.sibling_slot[j]];
            const size_t count = &src == &e ? i : src.live.count();
            if (!count) break;
            size_t k;
            if (m.mode) {  // PC 0x00d71e80 counts before it takes one, so the first turn is that of the second particle
                if (++e.sibling_cursor[j] >= count) e.sibling_cursor[j] = 0;
                k = e.sibling_cursor[j];
            } else k = size_t(rng.draw()*float(count));
            Vec3 pos = src.live.position.get(k);
            Vec3 vel = src.live.velocity.get(k);
            if (src.level->local && !l.local) { pos = point(c.pose,pos); vel = normal(c.pose,vel); }
            if (!src.level->local && l.local) {
                pos = inverse_normal(c.pose,sub(pos,c.pose.origin)); vel = inverse_normal(c.pose,vel);
            }
            p.position.set(i,pos);
            if (m.flag1) add_velocity(p,i,mul(vel,m.scale),true);
        }
        break;
    case Kind::Velocity:
        if (birth) {
            const Vec3 direction = unit(sub(p.position.get(i),l.local?Vec3{}:c.pose.origin));
            const Vec3 v = force_space(m,c,l,value(m.value,t));
            Vec3 radial = mul(direction,scalar(m.extra,t));
            if (m.flag2) radial = mul(radial,c.pose.scale);
            add_velocity(p,i,add(v,radial),true);
        }
        break;
    case Kind::Acceleration: {
        if (birth) {
            const Vec3 a = value(m.value,t);
            e.acceleration[j].set(i,m.flag2?mul(a,c.pose.scale):a);
        }
        const Vec3 a = e.acceleration[j].get(i);
        add_velocity(p,i,mul(l.local&&m.flag1?inverse_normal(c.pose,a):a,birth?age:dt),true);
        break;
    }
    case Kind::AccelerationOverLife:
        if (!birth) {
            const Vec3 a = value(m.value,life);
            add_velocity(p,i,mul(l.local&&m.flag1?inverse_normal(c.pose,a):a,dt),true);
        }
        break;
    case Kind::VelocityOverLife:
        if (m.flag3) {
            const Vec3 v = value(m.value,life);
            const Vec3 output = birth ? (m.flag2?mul(v,c.pose.scale):v) : force_space(m,c,l,v);
            p.velocity.set(i,output);
            if (birth) p.base_velocity.set(i,output);
        } else if (!birth) {
            // PC 0x00d6f746: the plain value, in whatever space the speed is. Only an absolute speed is turned.
            p.velocity.set(i,mul(p.velocity.get(i),value(m.value,life,one)));
        }
        break;
    case Kind::AttractorPoint:
        if (!birth) {
            const Vec3 delta = sub(e.attractor,p.position.get(i));
            const float distance = length(delta);
            const float range = e.attractor_range;
            if (distance > 1e-6f && distance <= range) {
                const float strength = scalar(m.third,m.flag3?(range-distance)/range:t);
                add_velocity(p,i,mul(delta,strength*e.attractor_scale*dt/distance),m.flag2);
            }
        }
        break;
    case Kind::AttractorLine:  // PC 0x00d70400
        if (!birth) {
            const Vec3 line = sub(m.value.b,m.value.a), at = sub(p.position.get(i),c.pose.origin);
            const Vec3 foot = mul(line,dot(sub(at,m.value.a),line)/dot(line,line));
            // The PC does not add the first end to the foot, so with an end that is not 0 the line is not where it was drawn.
            float share = 0;
            if (line.x != 0) share = (foot.x-m.value.a.x)/line.x;
            if (share == 0 && line.y != 0) share = (foot.y-m.value.a.y)/line.y;
            if (share == 0 && line.z != 0) share = (foot.z-m.value.a.z)/line.z;
            if (!(share >= 0 && share <= 1)) break;
            const float range = scalar(m.extra,share);
            const Vec3 away = sub(at,foot);
            const float distance = length(away);
            if (distance > 0 && range >= distance)  // it turns about the line, it does not come nearer
                add_velocity(p,i,mul(cross(away,line),scalar(m.third,(range-distance)/range)*dt),false);
        }
        break;
    case Kind::ColorParameter:  // PC 0x00d75030: the first parameter of that name, whatever it holds
        if (birth) {
            Vec3 rgb = m.value.a;
            float alpha = m.extra.a.x;
            for (const auto& given : c.parameters) {
                if (given.key != m.visual->source_key) continue;
                const auto part = [&](int shift) { return std::min(float(given.color >> shift & 255)*.00390778f,1.f); };
                rgb = {part(16),part(8),part(0)};
                alpha = part(24);
                break;
            }
            p.color.set(i,rgb), p.base_color.set(i,rgb);
            p.alpha[i] = p.base_alpha[i] = alpha;
        }
        break;
    case Kind::Size:
        if (birth) {
            const Vec3 v = add(p.base_size.get(i),value(m.value,t));
            p.size.set(i,v);
            p.base_size.set(i,v);
        }
        break;
    case Kind::SizeLife: case Kind::SizeTime:
        if (m.kind == Kind::SizeLife || !birth) {
            const Vec3 v = value(m.value,m.kind==Kind::SizeLife?life:age,one);
            p.size.set(i,mul(p.size.get(i),{m.flag1?v.x:1,m.flag2?v.y:1,m.flag3?v.z:1}));
        }
        break;
    case Kind::SizeScale:
        if (!birth) p.size.set(i,mul(p.base_size.get(i),value(m.value,life,one)));
        break;
    case Kind::SizeSpeed: {  // PC 0x00d6bea0 at birth, 0x00d6bf70 in a tick
        const Vec3 way = p.velocity.get(i), by = value(m.value,life,one);
        const float speed = float(std::sqrt(double(way.x)*way.x+double(way.y)*way.y+double(way.z)*way.z));
        p.size.set(i,mul(p.size.get(i),{m.flag1?by.x*speed:1,m.flag2?by.y*speed:1,m.flag3?by.z*speed:1}));
        break;
    }
    case Kind::Color: case Kind::ColorLife:
        if (birth || m.kind == Kind::ColorLife) {
            const float clock = m.kind == Kind::Color ? t : life;
            const Vec3 rgb = value(m.value,clock,one);
            const float alpha = scalar(m.extra,clock,1);
            p.color.set(i,rgb);
            p.alpha[i] = alpha;
            if (birth) { p.base_color.set(i,rgb); p.base_alpha[i] = alpha; }
        }
        break;
    case Kind::ColorScale: {
        const float clock = m.flag2 ? t : life;
        p.color.set(i,mul(p.color.get(i),value(m.value,clock,one)));
        p.alpha[i] *= scalar(m.extra,clock,1);
        break;
    }
    case Kind::Rotation:
        if (birth) p.rotation[i] += scalar(m.value,t)*tau;
        break;
    case Kind::RotationRate:
        if (birth) p.base_rotation_rate[i] = p.rotation_rate[i] += scalar(m.value,t)*tau;
        break;
    case Kind::RotationRateLife:  // PC 0x00d6c550, 0x00d6c590
        p.rotation_rate[i] *= scalar(m.value,life,1);
        break;
    case Kind::MeshRotation:
        if (birth && l.mesh) p.mesh_rotation[i] = value(m.value,t);
        break;
    case Kind::MeshRotationRate:
        if (birth && l.mesh) p.base_mesh_rotation_rate[i] = p.mesh_rotation_rate[i] = value(m.value,t);
        break;
    case Kind::MeshRotationRateLife:  // PC 0x00d764d0, 0x00d76590: nothing on a sprite
        if (l.mesh) p.mesh_rotation_rate[i] = mul(p.mesh_rotation_rate[i],value(m.value,life,one));
        break;
    case Kind::SubUV:
        select_subuv(l,m,p,i,m.flag1?life/c.world_dilation:life,rng,params,birth);
        break;
    case Kind::Orbit: {
        auto& o = e.orbits[j];
        const auto& opts = m.visual->orbit_options;
        const unsigned phase = birth ? 1u : 2u;
        auto get = [&](size_t k, const Distribution& d) {
            return opts[k]&phase ? value(d,opts[k]&4?t:life) : Vec3{};
        };
        Vec3 off = get(0,m.value), rot = get(1,m.extra), rate = get(2,m.third);
        if (birth) {
            o.base_offset.set(i,off);
            o.base_rate.set(i,rate);
        } else {
            off = add(o.base_offset.get(i),off);
            rate = add(o.base_rate.get(i),rate);
            rot = add(o.rotation.get(i),rot);
        }
        o.offset.set(i,off); o.rotation.set(i,rot); o.rate.set(i,rate);
        break;
    }
    case Kind::Dynamic: {
        for (size_t k = 0; k < m.visual->dynamic.size(); ++k) {
            const auto& param = m.visual->dynamic[k];
            if (!birth && param.spawn_only) continue;
            const Vec3 vel = p.velocity.get(i);
            const float quantities[] = {1,vel.x,vel.y,vel.z,length(vel)};
            const bool use_value = !param.method || param.scale_velocity;
            p.dynamic[i][k] = quantities[std::min<unsigned>(param.method,4)] *
                (use_value?scalar(param.value,param.emitter_time?t:life,1):1);
        }
        break;
    }
    case Kind::KillHeight: case Kind::KillBox: case Kind::Collision:
        break; // emitter-wide limits sampled once in the update pass; the clock side meets the world
    }
}

VisualPose orbit_basis(Vec3 rot) {
    // Euler turns are roll, pitch and yaw in UE component axes.
    auto units = [](float angle) {
        return std::isfinite(angle) ? int32_t(std::fmod(angle,1.f)*65536.f) : 0;
    };
    float x[3], y[3], z[3];
    rot_axes(units(rot.y),units(rot.z),units(rot.x),x,y,z);
    return {{},{{x[0],x[1],x[2]},{y[0],y[1],y[2]},{z[0],z[1],z[2]}},one};
}

void orbit_update(Emitter& e, size_t i, float dt) {
    Vec3 total{}, offset{}, rotation{}, rate{};
    VisualPose basis;
    OrbitPayload* previous = nullptr;
    auto end_link = [&] {
        rotation = add(rotation,mul(rate,dt));
        previous->rotation.set(i,rotation);
        if (dot(rotation,rotation) > 1e-10f) {
            const VisualPose turn = orbit_basis(rotated(basis,rotation));
            for (Vec3& axis : basis.axes) axis = rotated(turn,axis);
            total = add(total,rotated(basis,offset));
        } else {
            total = add(total,offset);
        }
        offset = rotation = rate = {};
    };
    for (size_t j = 0; j < e.level->modules.size(); ++j) {
        const auto& m = e.level->modules[j];
        if (m.kind != Kind::Orbit) continue;
        auto& current = e.orbits[j];
        if (m.mode == 2 && previous) end_link();
        const Vec3 a = current.offset.get(i), r = current.rotation.get(i), v = current.rate.get(i);
        if (m.mode == 1) {
            offset = mul(offset,a); rotation = mul(rotation,r); rate = mul(rate,v);
        } else {
            offset = add(offset,a); rotation = add(rotation,r); rate = add(rate,v);
        }
        previous = &current;
    }
    if (previous) end_link();
    e.live.orbit.set(i,total);
}

// Each coordinate is contiguous and this integration dominates the simplest
// emitters. Non-integral sampling/branching stays scalar.
void integrate(std::vector<float>& at, const std::vector<float>& rate, float dt) {
    size_t i = 0;
#ifdef __ARM_NEON
    const auto step = vdupq_n_f32(dt);
    for (; i+4 <= at.size(); i+=4) {
        const auto a = vld1q_f32(at.data()+i);
        const auto r = vld1q_f32(rate.data()+i);
        vst1q_f32(at.data()+i,vaddq_f32(a,vmulq_f32(r,step)));
    }
#endif
    for (; i < at.size(); ++i) at[i] += rate[i]*dt;
}

bool updates(Kind kind) {
    switch (kind) {
    case Kind::Lifetime: case Kind::Location: case Kind::Sphere: case Kind::Cylinder:
    case Kind::Sibling: case Kind::Velocity: case Kind::Size: case Kind::Color: case Kind::ColorParameter:
    case Kind::Rotation: case Kind::RotationRate: case Kind::MeshRotation: case Kind::MeshRotationRate: return false;
    default: return true;
    }
}

// PC 0x00e84a50 asks each field once for each particle and adds the pushes, 0x00e82e30 hands the sum to the fluid as an
// acceleration in metres. A metre is 50 units. It gives the fields the speed in world units (a scale of 50 beside the pointer), not in
// metres a second as for a body.
Vec3 push_at(const std::vector<MeForceField>& fields, Vec3 place, Vec3 speed) {
    Vec3 sum{};
    for (const auto& f : fields) {
        if (place.x < f.low.x || place.y < f.low.y || place.z < f.low.z ||
            place.x > f.high.x || place.y > f.high.y || place.z > f.high.z) continue;
        Vec3 push;
        if (f.push(place,speed,&push)) sum = add(sum,push);
    }
    return mul(sum,50);
}

void simulate(Component& c, Emitter& e, size_t births, const std::vector<MeForceField>& fields) {
    if (!e.level || !e.level->enabled || !spawnable(*e.level) || e.paused) return;
    if (e.trail) {
        update_blade_trail(e,c);
        return;
    }
    const auto& l = *e.level;
    auto& p = e.live;
    const size_t burst_births = std::min(births,e.spawn.births-e.spawn.rate_births);
    const size_t continuous_births = births-burst_births;
    const size_t old_count = p.count();
    const float dt = step_of(c,l);
    const Fluid* const fluid = l.fluid && !fluid_move_off ? &*l.fluid : nullptr;
    // PC 0x01096b30: before the births, so the first tick of a piece multiplies its rate twice.
    if (l.mesh) p.mesh_rotation_rate = p.base_mesh_rotation_rate;
    const bool along = l.mesh && l.visual->alignment == 2;  // a piece points where it flew in the last tick
    for (size_t i = 0; along && i < old_count; ++i) p.mesh_rotation[i] = turn_along(p.velocity.get(i));
    // The fluid went through its step before the modules see the particles. A new one waits for the next step.
    const auto flow = [&](size_t i, float seconds) {
        Vec3 place = p.position.get(i), speed = p.velocity.get(i);
        const float piece = c.late ? .1f : .02f;  // up to twelve steps of a half second come together in catch_up
        for (float left = seconds; left > 1e-6f; left -= piece)
            fluid->move(place,speed,std::min(left,piece),fields.empty() ? Vec3{} : push_at(fields,place,speed));
        p.position.set(i,place), p.velocity.set(i,speed);
    };
    for (size_t i = 0; fluid && i < old_count; ++i) flow(i,dt);
    if (births) e.resize(old_count+births);
    for (size_t n = 0; n < births; ++n) {
        const size_t i = old_count+n;
        const bool at_rate = n < continuous_births;
        // A birth goes through the rest of its step below, as on the PC. The large steps of catch_up would show it.
        const float age = (at_rate ? bounded(e.spawn.start-float(n)*e.spawn.increment,dt) : 0)-(c.late ? dt : 0);
        p.position.set(i,l.local?Vec3{}:c.pose.origin);
        p.color.set(i,one); p.base_color.set(i,one);
        p.alpha[i]=p.base_alpha[i]=1;
        p.age[i]=age;
        if (e.has_dynamic) p.dynamic[i].fill(1);
        for (size_t j = 0; j < l.modules.size(); ++j) apply_module(e,c,j,i,true);
        const Vec3 travel = sub(e.old_origin,c.pose.origin);
        if (!l.local && at_rate && dot(travel,travel) > 1) {
            const float interpolation = 1.f-float(n+1)/float(e.spawn.rate_births);
            p.position.set(i,add(p.position.get(i),mul(travel,interpolation)));
        }
        if (fluid && c.late) flow(i,age+dt);
        else p.position.set(i,add(p.position.get(i),mul(p.velocity.get(i),age)));
        if (along) p.mesh_rotation[i] = add(p.mesh_rotation[i],turn_along(p.velocity.get(i)));  // PC 0x01093b10
    }
    e.old_origin = c.pose.origin;
    for (size_t i = 0; i < p.count(); ++i) {
        p.age[i] += dt;
        p.rotation_rate[i] = p.base_rotation_rate[i];
        if (p.lifetime[i] > 0) p.relative[i] += dt/p.lifetime[i];
        if (!fluid) p.velocity.set(i,p.base_velocity.get(i));
        p.size.set(i,p.base_size.get(i));
        p.color.set(i,p.base_color.get(i));
        p.alpha[i]=p.base_alpha[i];
    }
    bool orbit = false;
    // A long step of catch_up would show a particle far behind the limit that kills it: look where the step ends.
    const float ahead = c.late && !fluid ? dt : 0;
    for (size_t j = 0; j < l.modules.size(); ++j) {
        const auto& m = l.modules[j];
        if (!updates(m.kind) || !p.count()) continue;
        if (m.kind == Kind::KillHeight) {
            float height = m.value.scalar(e.time,e.rng,Parameters{nullptr,&c.parameters});
            if (m.flag3) height *= c.pose.scale.z;
            if (!m.flag2) height += c.pose.origin.z;
            e.cull([&](size_t i) {
                const Vec3 pos = add(p.position.get(i),mul(p.velocity.get(i),ahead));
                const float z = l.local ? normal(c.pose,pos).z : pos.z;
                return m.flag1 ? z < height : z > height;
            });
        } else if (m.kind == Kind::KillBox) {
            const Parameters params{nullptr,&c.parameters};
            Vec3 low = m.value.value(e.time,e.rng,params), high = m.extra.value(e.time,e.rng,params);
            if (!m.flag2) { low = add(low,c.pose.origin); high = add(high,c.pose.origin); }
            e.cull([&](size_t i) {
                const Vec3 pos = add(p.position.get(i),mul(p.velocity.get(i),ahead));
                return box_kills(l.local ? normal(c.pose,pos) : pos,low,high,m.flag1);
            });
        } else {
            if (m.kind == Kind::AttractorPoint) {
                const Parameters params{nullptr,&c.parameters};
                const bool transform = !l.local && !m.flag1;
                e.attractor = m.value.value(e.time,e.rng,params);
                if (transform) e.attractor = point(c.pose,e.attractor);
                e.attractor_scale = transform ? length(c.pose.scale) : 1;
                e.attractor_range = m.extra.scalar(e.time,e.rng,params) *
                    (transform ? e.attractor_scale : std::sqrt(3.f));
            }
            for (size_t i = 0; i < p.count(); ++i) apply_module(e,c,j,i,false);
            orbit |= m.kind == Kind::Orbit;
        }
    }
    if (orbit) for (size_t i = 0; i < p.count(); ++i) orbit_update(e,i,dt);
    if (!fluid) {
        integrate(p.position.x,p.velocity.x,dt);
        integrate(p.position.y,p.velocity.y,dt);
        integrate(p.position.z,p.velocity.z,dt);
    }
    integrate(p.rotation,p.rotation_rate,dt);
    for (size_t i = 0; i < p.mesh_rotation.size(); ++i)
        p.mesh_rotation[i] = add(p.mesh_rotation[i],mul(p.mesh_rotation_rate[i],dt));
}

// How far the parts of an effect are from its origin.
float reach_of(const Component& c) {
    float most = 0;
    for (const auto& e : c.emitters) {
        const auto& p = e.live;
        for (size_t i = 0; i < p.count(); ++i) {
            const Vec3 at = e.level->local ? point(c.pose,p.position.get(i)) : p.position.get(i);
            const Vec3 size = mul(p.size.get(i),c.pose.scale);
            most = std::max(most,length(sub(at,c.pose.origin))+std::max(std::fabs(size.x),std::fabs(size.y)));
        }
    }
    return std::isfinite(most) ? most : 0;
}

bool can_hold(const VisualView& v, Vec3 at, float reach) {
    const Vec3 to = sub(at,v.camera.origin);
    const float ahead = dot(to,v.camera.axes[0]);
    if (ahead < v.near-reach || ahead > v.far+reach) return false;
    const auto inside = [&](Vec3 side, float slope) {  // the plane of one edge of the screen
        return std::fabs(dot(to,side))-ahead*slope <= reach*std::sqrt(1+slope*slope);
    };
    return inside(v.camera.axes[1],v.tan_half_vertical*v.aspect) && inside(v.camera.axes[2],v.tan_half_vertical);
}

// The longest life that the emitters give, from a few draws. `share` is the part of a second that a fluid goes through.
float longest_life(const Component& c, float share) {
    float most = 0;
    const Parameters params{nullptr,&c.parameters};
    for (const auto& e : c.emitters) {
        if (!e.level) continue;
        Random rng = e.rng;
        for (const auto& m : e.level->modules)
            if (m.kind == Kind::Lifetime)
                for (int i = 0; i < 4; ++i)
                    most = std::max(most,m.value.scalar(0,rng,params)/(e.level->fluid ? share : 1));
    }
    return std::clamp(most,.25f,30.f);
}

// The clock of an effect goes on. What was born in that time has died since, so nothing is born.
void pass_time(Component& c, float seconds, float share) {
    for (auto& e : c.emitters) {
        if (!e.level) continue;
        float left = e.level->fluid ? seconds*share : seconds;
        const bool turns = e.duration > .0001f;
        if (turns && !e.level->loops) left = std::fmod(left,e.duration);
        for (int n = 0; left > 0 && n < 4; ++n) {
            if (turns && n == 1) {  // the first turn settled the delay and the duration: go through the whole ones at once
                const int whole = int(std::min(left/e.duration,1e6f));
                e.loops += whole;
                e.seconds += float(whole)*e.duration;
                left -= float(whole)*e.duration;
                if (!(left > 0)) break;
            }
            c.dt = c.fluid_dt = turns ? std::min(left,e.duration) : left;
            plan(e,c);
            left -= c.dt;
        }
        e.spawn = {};
        e.resize(0);
    }
}
} // namespace

bool replay_module(const Program& program, ModuleCall& call) {
    if (call.slot >= program.slots.size() || call.lod >= program.slots[call.slot].lods.size()) return false;
    Component c;
    c.program = {std::shared_ptr<const Program>{}, &program};
    c.pose = call.pose;
    c.dt = c.fluid_dt = call.dt;
    c.emitters.resize(program.slots.size());
    Emitter& e = c.emitters[call.slot];
    e.slot = &program.slots[call.slot];
    e.level = &e.slot->lods[call.lod];
    const size_t count = e.level->modules.size();
    if (!e.level->visual || call.module >= count) return false;
    e.acceleration.resize(count);
    e.orbits.resize(count);
    e.rng = call.rng;
    e.seeded.assign(count,call.rng);
    e.time = call.clock;
    e.resize(1);
    auto& p = e.live;
    auto& s = call.now;
    auto& push = e.acceleration[call.module];
    const bool pushes = e.level->modules[call.module].kind == Kind::Acceleration;
    auto exchange = [&](bool in) {
        auto vec = [&](auto& column, Vec3& v) { if (in) column.set(0,v); else v = column.get(0); };
        auto one = [&](auto& column, auto& v) { if (in) column[0] = v; else v = column[0]; };
        vec(p.position,s.position); vec(p.velocity,s.velocity); vec(p.base_velocity,call.base_velocity);
        vec(p.size,s.size); vec(p.base_size,call.base_size);
        vec(p.color,s.color); vec(p.base_color,call.base_color);
        one(p.alpha,s.alpha); one(p.base_alpha,call.base_alpha);
        one(p.age,s.age); one(p.lifetime,s.lifetime);
        one(p.relative,s.relative);
        one(p.rotation,s.rotation); one(p.rotation_rate,s.rotation_rate);
        one(p.base_rotation_rate,call.base_rotation_rate);
        one(p.first,s.first); one(p.second,s.second); one(p.blend,s.blend);
        one(p.subuv_time,call.image_time);
        if (pushes) vec(push,call.acceleration);
        if (e.level->mesh) { one(p.mesh_rotation,call.mesh_rotation); one(p.mesh_rotation_rate,call.mesh_rate); }
    };
    exchange(true);
    apply_module(e,c,call.module,0,call.birth);
    exchange(false);
    call.rng = e.rng;
    return true;
}

VisualPose visual_socket_attachment(const VisualPose& mesh, const VisualPose& socket,
                                    const VisualPose& relative, VisualPose ordinary,
                                    bool absolute_translation, bool absolute_rotation,
                                    bool absolute_scale) {
    const bool plain = socket.scale.x == 1 && socket.scale.y == 1 && socket.scale.z == 1;
    if (!absolute_translation)
        ordinary.origin = point(mesh,add(socket.origin,rotated(socket,plain ? relative.origin : mul(relative.origin,socket.scale))));
    float stretch[3]{1,1,1};
    for (size_t i = 0; i < 3; ++i) {
        Vec3 local_axis;
        if (!absolute_rotation) {
            local_axis = rotated(socket,relative.axes[i]);
            ordinary.axes[i] = rotated(mesh,local_axis);
        } else {
            const Vec3 axis = ordinary.axes[i];
            local_axis = {dot(axis,mesh.axes[0]),dot(axis,mesh.axes[1]),dot(axis,mesh.axes[2])};
        }
        if (!absolute_scale) {
            // Express the inherited stretch along the attached component's
            // axes. An axis-swapping socket must swap the scale factors too.
            const Vec3 scaled = mul(local_axis,mesh.scale);
            stretch[i] = std::copysign(length(scaled),dot(local_axis,scaled));
            if (!plain) {
                const Vec3 inner{dot(local_axis,socket.axes[0]),dot(local_axis,socket.axes[1]),dot(local_axis,socket.axes[2])};
                const Vec3 wide = mul(inner,socket.scale);
                stretch[i] *= std::copysign(length(wide),dot(inner,wide));
            }
        }
    }
    ordinary.scale = mul(ordinary.scale,{stretch[0],stretch[1],stretch[2]});
    return ordinary;
}

VisualPose mesh_fov_pose(const VisualPose& pose, const VisualView& view, float component_fov) {
    if (component_fov == 0.f) return pose;
    constexpr float half_radians = 0.008726646192371845f;
    const float numerator = view.player_horizontal_fov != 0.f ?
        std::tan(view.player_horizontal_fov*half_radians) : view.tan_half_vertical*view.aspect;
    const float factor = numerator/std::tan(component_fov*half_radians);
    if (!std::isfinite(factor)) return pose;
    const Vec3 forward = view.camera.axes[0];
    auto lateral_scale = [&](Vec3 value) {
        return add(value,mul(sub(value,mul(forward,dot(value,forward))),factor-1));
    };
    VisualPose result = pose;
    result.origin = add(view.camera.origin,lateral_scale(sub(pose.origin,view.camera.origin)));
    const float scales[] = {pose.scale.x,pose.scale.y,pose.scale.z};
    float warped_scales[3];
    for (size_t i = 0; i < 3; ++i) {
        const Vec3 basis = lateral_scale(mul(pose.axes[i],scales[i]));
        warped_scales[i] = length(basis);
        result.axes[i] = unit(basis);
    }
    result.scale = {warped_scales[0],warped_scales[1],warped_scales[2]};
    return result;
}

std::pair<size_t,size_t> anim_trail_window(const TrailSamples& samples, float from, float to,
                                          bool starts) {
    // Half-open windows share a boundary without emitting its sample twice.
    const auto upper = [&](float t) {
        return std::upper_bound(samples.begin(),samples.end(),t,
            [](float time,const TrailSample& sample) { return time < sample.time; });
    };
    if (to < from) return {};
    return {starts ? 0 : size_t(upper(from)-samples.begin()),size_t(upper(to)-samples.begin())};
}

VisualPriority visual_priority(const std::string& path, const std::string& emitter) {
    const auto name = NameTable::lower(path);
    const auto slot = NameTable::lower(emitter);
    auto contains = [&](const char* text) { return name.find(text) != std::string::npos; };
    if (contains("bladetrail") || contains("vorpalblade.vb_m_trail") || contains("vb_idlefx")) return VisualPriority::Blade;
    if (slot.find("smoke") != std::string::npos || contains("smokemain")) return VisualPriority::Smoke;
    if (contains("bubble_death") || contains("bodyspraydeath")) return VisualPriority::Death;
    if (contains("impact") || contains("imapct") || contains("dmg_") ||
        contains("bloodspsh") || contains("blockdeflect")) return VisualPriority::Contact;
    // Mirror's Edge: what stands in a level all the time gives its place to weapons, glass and blasts.
    if (contains("smokeeffects.")) return VisualPriority::Smoke;
    if (contains("leveleffects") || contains("slidetrasheffects.") || contains("lighteffects.")) return VisualPriority::Ambient;
    if (contains("idlefx") || contains("falling") || contains("waterfall") || contains("_idle"))
        return VisualPriority::Ambient;
    return VisualPriority::Effect;
}

struct VisualSimulator::Impl {
    struct Work { Component* component; size_t load = 0; };
    struct Candidate { Component* component; Emitter* emitter; Work* work; size_t slot, kept = 0; };

    using ImageKey = std::weak_ptr<const apt::Image>;
    std::map<ImageKey, std::map<uint32_t,std::shared_ptr<const Program>>,
             std::owner_less<ImageKey>> cooked;
    std::map<uint32_t,Component> components;
    std::map<uint32_t,Swing> swings;
    float trail_clock = 0;

    std::shared_ptr<const Program> visual_program(const VisualCommand& cmd) {
        if (!cmd.image) return cmd.program;
        auto& compiled = cooked[cmd.image][cmd.template_id];
        if (!compiled) compiled = std::make_shared<const Program>(decode(*cmd.image,cmd.template_id,true));
        return compiled;
    }

    void trail_window(const VisualCommand& cmd) {
        const auto& window = cmd.window;
        if (!window.samples) return;
        auto it = swings.find(cmd.component);
        if (window.starts) {
            Swing swing;
            swing.program = visual_program(cmd);
            if (!swing.program) return;
            Random rng{cmd.component};
            for (const auto& slot : swing.program->slots) {
                if (slot.lods.empty()) continue;
                const auto& lod = slot.lods.front();
                if (!lod.anim_trail || !lod.enabled || !lod.visual) continue;
                auto& layer = swing.layers.emplace_back(SwingLayer{&lod,{}});
                trail_birth(layer.appearance,lod,0,rng,{});
                swing.max_lifetime = std::max(swing.max_lifetime,layer.appearance.lifetime);
            }
            if (swing.layers.empty()) return;
            it = swings.insert_or_assign(cmd.component,std::move(swing)).first;
        }
        if (it == swings.end()) return;
        it->second.last_window = trail_clock;
        auto& points = it->second.points;
        const auto& samples = *window.samples;
        const auto [first,last] = anim_trail_window(samples,window.from,window.to,window.starts);
        for (size_t i = first; i < last; ++i) {
            if (points.size() == 64) points.pop_front();
            const auto& sample = samples[i];
            points.push_back({{point(cmd.pose,sample.edges[0]),point(cmd.pose,sample.edges[1])},trail_clock});
        }
    }

    void age_swings(float dt) {
        trail_clock += bounded(dt,1);
        for (auto it = swings.begin(); it != swings.end();) {
            auto& swing = it->second;
            while (!swing.points.empty() &&
                   trail_clock-swing.points.front().birth > swing.max_lifetime)
                swing.points.pop_front();
            if (swing.points.empty() && trail_clock-swing.last_window > swing.max_lifetime)
                it = swings.erase(it);
            else ++it;
        }
    }
    struct DrawOrder {
        const Component* component;
        const Emitter* emitter;
        float depth, distance;
    };
    mutable std::vector<DrawOrder> draw_order;
    std::vector<Work> work;
    std::vector<uint32_t> returning;
    bool sighted = false;
    VisualView view;
    std::vector<MeForceField> fields;
    std::vector<Candidate> candidates;
    std::vector<size_t> lanes[2];
    VisualStats counters;

    void queue(Component& c) {
        c.pending = true;
        c.work_index = work.size();
        work.push_back({&c});
    }

    // The effects that came into sight go through what they missed, together.
    void catch_up(const Dispatch& dispatch) {
        constexpr int steps = 12;
        constexpr float shortest = .25f;
        struct Late { Component* c; float dt, share; int left; };
        std::vector<Late> late;
        for (const uint32_t id : returning) {
            const auto it = components.find(id);
            if (it == components.end() || !it->second.returning) continue;
            auto& c = it->second;
            c.returning = false;
            const float share = std::clamp(c.missed_fluid/c.missed,.01f,1.f);
            const float life = longest_life(c,share);
            if (c.missed > life) { pass_time(c,c.missed-life,share); c.missed = life; }
            const int n = std::clamp(int(std::ceil(c.missed/shortest)),1,steps);
            late.push_back({&c,c.missed/float(n),share,n});
            c.missed = c.missed_fluid = 0;
            for (auto& e : c.emitters) e.old_origin = c.pose.origin;
        }
        returning.clear();
        for (bool any = !late.empty(); any;) {
            any = false;
            for (auto& l : late) {
                if (!l.left) continue;
                --l.left;
                l.c->dt = l.dt;
                l.c->fluid_dt = l.dt*l.share;
                l.c->late = true;
                queue(*l.c);
                any = true;
            }
            flush(dispatch);
        }
        for (auto& l : late) l.c->late = false;
    }

    void flush(const Dispatch& dispatch) {
        if (work.empty()) return;
        candidates.clear();
        // Keep still-live draining/un-ticked emitters in the same budget.
        // List in component/slot order for deterministic tie breaks.
        for (auto& entry : components) {
            auto& c = entry.second;
            if (c.missed > 0 || !c.shown) continue;  // out of sight
            c.reserved_cue = false;
            Work* job = nullptr;
            if (c.pending) {
                job = &work[c.work_index];
                c.births.assign(c.emitters.size(),0);
            }
            for (size_t i = 0; i < c.emitters.size(); ++i) {
                auto& e = c.emitters[i];
                e.mesh_cue = e.mesh_fallback = false;
                if (job) plan(e,c);
                const size_t requested = job && !e.trail ? e.spawn.births : 0;
                if (e.live.count() || requested) candidates.push_back({&c,&e,job,i,0});
                counters.requested += requested;
            }
        }
        std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a, const auto& b) {
            return a.emitter->priority > b.emitter->priority;
        });
        size_t sprite_free = budget, mesh_free = mesh_budget;
        const auto drawable = [](const Emitter& emitter) {
            const auto& material = emitter.level->visual->material;
            return !material.texture.empty() && !material.distortion;
        };
        // Keep one cue per critical activation before its supporting layers.
        // Prefer a textured sprite, then a mesh or its sprite fallback, then
        // a diagnostic sprite from an uncooked program.
        for (auto& item : candidates) {
            if (item.emitter->priority < VisualPriority::Death) break;
            if (!sprite_free || item.component->reserved_cue || item.emitter->level->mesh ||
                !drawable(*item.emitter)) continue;
            item.component->reserved_cue = true;
            item.kept = 1;
            --sprite_free;
        }
        for (auto& item : candidates) {
            auto& emitter = *item.emitter;
            if (emitter.priority < VisualPriority::Death) break;
            if (item.component->reserved_cue || !emitter.level->mesh || !drawable(emitter)) continue;
            if (!mesh_free && !sprite_free) continue;
            emitter.mesh_cue = true;
            emitter.mesh_fallback = mesh_free == 0;
            --(emitter.mesh_fallback ? sprite_free : mesh_free);
            item.component->reserved_cue = true;
            item.kept = 1;
        }
        for (auto& item : candidates) {
            if (!sprite_free || item.emitter->priority < VisualPriority::Death) break;
            if (item.component->reserved_cue || item.emitter->level->mesh) continue;
            item.component->reserved_cue = true;
            item.kept = 1;
            --sprite_free;
        }
        for (auto& item : candidates) {
            Emitter& e = *item.emitter;
            const size_t old = e.live.count();
            const size_t births = item.work ? e.spawn.births : 0;
            size_t& free = e.level->mesh ? mesh_free : sprite_free;
            const bool eligible = !e.level->mesh || (!e.mesh_fallback && drawable(e));
            const size_t grant = eligible ? std::min(free,old+births-item.kept) : 0;
            free -= grant;
            const size_t keep = grant+item.kept;
            const size_t surviving = std::min(old,keep);
            if (surviving != old) e.resize(surviving);
            counters.shed += old+births-keep;
            if (item.work) {
                const size_t admitted_births = keep-surviving;
                if (admitted_births) e.reserve(keep);
                item.work->component->births[item.slot] = admitted_births;
                item.work->load += keep;
            }
        }
        lanes[0].clear(); lanes[1].clear();
        size_t loads[2]{};
        for (size_t i = 0; i < work.size(); ++i) {
            size_t lane = (dispatch && loads[1] < loads[0]) ? 1 : 0;
            lanes[lane].push_back(i);
            loads[lane] += work[i].load;
        }
        auto run = [&](size_t lane) {
            for (size_t i : lanes[lane]) {
                auto& job = work[i];
                auto& c = *job.component;
                for (size_t s = 0; s < c.emitters.size(); ++s)
                    simulate(c,c.emitters[s],c.births[s],fields);
                c.pending = false;
            }
        };
        if (dispatch && loads[1] && loads[0]+loads[1] >= 128)
            dispatch([&] { run(0); }, [&] { run(1); });
        else { run(0); run(1); }
        work.clear();
    }
};

VisualSimulator::VisualSimulator() : impl_(std::make_unique<Impl>()) {}
VisualSimulator::~VisualSimulator() = default;

void VisualSimulator::advance(const std::vector<VisualCommand>& commands, const Dispatch& dispatch) {
    auto& s = *impl_;
    s.counters = {};
    for (auto it = s.cooked.begin(); it != s.cooked.end();) {
        if (it->first.expired()) it = s.cooked.erase(it);
        else ++it;
    }
    for (const auto& cmd : commands) {
        if (cmd.action == VisualAction::TrailWindow) { s.trail_window(cmd); continue; }
        if (cmd.action == VisualAction::TrailTick) { s.age_swings(cmd.dt); continue; }
        auto it = s.components.find(cmd.component);
        if (cmd.action != VisualAction::Step ||
            (it != s.components.end() && it->second.pending)) {
            // Commands can be interleaved with warm-up steps and callbacks.
            if (it != s.components.end() && it->second.pending) s.flush(dispatch);
        }
        if (cmd.action == VisualAction::Activate) {
            if (it != s.components.end() && it->second.generation > cmd.generation) continue;
            auto program = s.visual_program(cmd);
            if (!program) continue;
            auto& c = s.components[cmd.component];
            c = Component{};
            c.generation = cmd.generation;
            c.program = std::move(program);
            c.emitters.resize(c.program->slots.size());
            for (size_t i = 0; i < c.emitters.size(); ++i) {
                auto& e = c.emitters[i];
                e.slot = &c.program->slots[i];
                e.priority = visual_priority(c.program->path,e.slot->visual_name);
                e.rng.seed = 0x7d8f36abu ^ (cmd.component*0x85ebca6bu)
                    ^ (cmd.generation*0xc2b2ae35u) ^ uint32_t(i*0x9e3779b9u);
            }
            continue;
        }
        if (it == s.components.end() || it->second.generation != cmd.generation) continue;
        auto& c = it->second;
        switch (cmd.action) {
        case VisualAction::Activate:
        case VisualAction::TrailWindow:
        case VisualAction::TrailTick: break;
        case VisualAction::Remove: s.components.erase(it); break;
        case VisualAction::Kill:
            for (auto& e : c.emitters) {
                e.resize(0);
                if (e.trail) *e.trail = {};
            }
            break;
        case VisualAction::Deactivate:
            c.active = false;
            for (auto& e : c.emitters) if (e.level && e.level->kill_on_deactivate) {
                e.resize(0);
                e.paused = true;
                if (e.trail) *e.trail = {};
            }
            break;
        case VisualAction::Parameters:
            c.parameters = cmd.parameters;
            break;
        case VisualAction::Rewind:
            for (auto& e : c.emitters) {
                e.seconds = e.loop_time = e.time = 0;
                e.loops = 0;
                std::fill(e.fired.begin(),e.fired.end(),0);
            }
            break;
        case VisualAction::Show:
            c.shown = cmd.shown;
            if (!c.shown) c.returning = false;
            break;
        case VisualAction::Step: {
            c.pose = cmd.pose;
            c.owner_scale = cmd.owner_scale;
            c.dt = bounded(cmd.dt,1);
            c.fluid_dt = fluid_time(c.dt);
            c.fov = cmd.fov;
            c.world_dilation = cmd.world_dilation > 0 ? cmd.world_dilation : 1;
            c.player_owned = cmd.player_owned;
            c.suppress = cmd.suppress;
            // The PC gives the effects of this game a cube of a fixed size (0x012cb0e0). Before the first particle we
            // have only its origin, so take a room around it.
            const bool in_sight = c.shown && (!s.sighted || can_hold(s.view,c.pose.origin,std::max(c.reach,1000.f)));
            if (!cmd.by_distance) c.lod = cmd.lod;
            else if (s.sighted && in_sight)
                c.lod = level_at(c.program->distances,length(sub(c.pose.origin,s.view.camera.origin)));
            for (auto& e : c.emitters) {
                setup_lod(e,c.lod,c);
                if (e.level && e.level->mesh && (cmd.fov != 0.f || cmd.mesh_marked)) e.mesh_fov_marker = true;
                if (!c.pose_known || cmd.just_attached) e.old_origin = c.pose.origin;
            }
            c.pose_known = true;
            if (!in_sight) {
                c.missed += c.dt, c.missed_fluid += c.fluid_dt;
                c.returning = false;
            } else if (c.missed > 0) {
                c.missed += c.dt, c.missed_fluid += c.fluid_dt;
                if (!c.returning) s.returning.push_back(cmd.component);
                c.returning = true;
            } else {
                s.queue(c);
            }
            break;
        }
        }
    }
    s.flush(dispatch);
    if (!s.returning.empty()) s.catch_up(dispatch);
    s.counters.effects = s.components.size();
    for (auto& kv : s.components) {
        if (kv.second.missed > 0 || !kv.second.shown) ++s.counters.away;
        else if (s.sighted) kv.second.reach = std::max(kv.second.reach,reach_of(kv.second));
    }
    for (const auto& kv : s.components)
        for (const auto& e : kv.second.emitters)
            s.counters.live += e.live.count() + (e.trail ? e.trail->points.size() : 0);
    for (const auto& swing : s.swings) s.counters.swing_samples += swing.second.points.size();
    s.counters.live += s.counters.swing_samples;
}

void VisualSimulator::look_from(const VisualView& view) {
    impl_->sighted = true;
    impl_->view = view;
}

void VisualSimulator::pushed_by(const std::vector<MeForceField>& fields) {
    impl_->fields.clear();
    if (fluid_push_off) return;
    for (const auto& f : fields)
        if (f.particles) impl_->fields.push_back(f);
}

VisualStats VisualSimulator::stats() const { return impl_->counters; }

bool VisualSimulator::sample(uint32_t id, size_t slot, size_t i, Sample* out) const {
    const auto it = impl_->components.find(id);
    if (it == impl_->components.end() || slot >= it->second.emitters.size()) return false;
    const auto& p = it->second.emitters[slot].live;
    if (i >= p.count()) return false;
    *out = {p.position.get(i),p.velocity.get(i),p.size.get(i),p.color.get(i),p.orbit.get(i),
            p.alpha[i],p.age[i],p.lifetime[i],p.relative[i],p.rotation[i],p.rotation_rate[i],p.blend[i],
            p.first[i],p.second[i],p.dynamic.empty()?std::array<float,4>{}:p.dynamic[i],
            p.mesh_rotation.empty()?Vec3{}:p.mesh_rotation[i]};
    return true;
}

bool VisualSimulator::trail_sample(uint32_t id, size_t slot, size_t index, TrailEdges* out) const {
    const auto it = impl_->components.find(id);
    if (it == impl_->components.end() || slot >= it->second.emitters.size()) return false;
    const auto& trail = it->second.emitters[slot].trail;
    if (!trail || index >= trail->points.size()) return false;
    *out = trail->points[index].edges;
    return true;
}

namespace {
struct Quad {
    Vec3 center, right, up;
    std::array<uint8_t,4> rgba;
    uint8_t first, second, blend, exponent = 0;
};

float covered_pixels(const Quad& q, const VisualView& v, float depth) {
    // Billboard axes lie in the view plane. Project the center and half
    // extents once, then clip their conservative bounds to the viewport.
    const Vec3 center = sub(q.center,v.camera.origin);
    const Vec3 right = v.camera.axes[1], up = v.camera.axes[2];
    const float inv_y = 1.f/(depth*v.tan_half_vertical);
    const float inv_x = inv_y/v.aspect;
    const float x = dot(center,right)*inv_x, y = dot(center,up)*inv_y;
    const float dx = (std::fabs(dot(q.right,right))+std::fabs(dot(q.up,right)))*inv_x;
    const float dy = (std::fabs(dot(q.right,up))+std::fabs(dot(q.up,up)))*inv_y;
    if (!std::isfinite(x+dx) || !std::isfinite(y+dy)) return 0;
    const float width = std::min(x+dx,1.f)-std::max(x-dx,-1.f);
    const float height = std::min(y+dy,1.f)-std::max(y-dy,-1.f);
    return width > 0 && height > 0 ? width*height*(.25f*v.width*v.height) : 0;
}

// Use the unused high bits of the corner byte for a shared power-of-two
// RGB scale. Every vertex of the sprite uses the same scale.
uint8_t color_exponent(Vec3 rgb) {
    const float peak = bounded(std::max({rgb.x,rgb.y,rgb.z}),32768.f);
    float limit = 1;
    uint8_t exponent = 0;
    while (limit < peak) { limit *= 2; ++exponent; }
    return exponent;
}

Vec3 corner(const Quad& q, unsigned k) {
    return add(q.center,add(mul(q.right,k&1?1.f:-1.f),mul(q.up,k&2?-1.f:1.f)));
}
void append_quad(const Quad& q, VisualFrame& frame) {
    for (unsigned k = 0; k < 4; ++k) {
        const Vec3 p = corner(q,k);
        frame.vertices.push_back({p,{q.rgba[0],q.rgba[1],q.rgba[2],q.rgba[3]},
                                  q.first,q.second,uint8_t(k | (q.exponent << 2)),q.blend});
    }
}
struct GeometryTint {
    std::array<uint8_t,4> rgba;
    uint8_t exponent;
};

GeometryTint geometry_tint(Vec3 color, float alpha) {
    const uint8_t exponent = color_exponent(color);
    const float inv = 1.f/float(1u << exponent);
    return {{byte(color.x*inv),byte(color.y*inv),byte(color.z*inv),byte(alpha)},
            uint8_t(exponent<<2)};
}

ParticleVertex geometry_vertex(Vec3 position, GeometryUv uv, const GeometryTint& tint) {
    return {position,{tint.rgba[0],tint.rgba[1],tint.rgba[2],tint.rgba[3]},
            uv.cell,uv.cell,uint8_t(uv.corner|tint.exponent),0};
}

template<class Position>
float geometry_pixels(size_t count, const Position& position, const VisualView& view) {
    const Vec3 f = view.camera.axes[0], r = view.camera.axes[1], u = view.camera.axes[2];
    float left = 1, right = -1, bottom = 1, top = -1;
    float min_depth = view.far, max_depth = view.near;
    for (size_t i = 0; i < count; ++i) {
        const Vec3 relative = sub(position(i),view.camera.origin);
        const float depth = dot(relative,f);
        if (!std::isfinite(depth)) return 0;
        min_depth = std::min(min_depth,depth); max_depth = std::max(max_depth,depth);
        const float inv = 1.f/(std::max(depth,view.near)*view.tan_half_vertical);
        const float x = dot(relative,r)*inv/view.aspect, y = dot(relative,u)*inv;
        left = std::min(left,x); right = std::max(right,x);
        bottom = std::min(bottom,y); top = std::max(top,y);
    }
    if (min_depth >= view.far || max_depth <= view.near) return 0;
    if (min_depth < view.near) return float(view.width)*view.height;
    const float width = std::min(right,1.f)-std::max(left,-1.f);
    const float height = std::min(top,1.f)-std::max(bottom,-1.f);
    return width > 0 && height > 0 ? width*height*(.25f*view.width*view.height) : 0;
}

bool append_geometry(const ParticleVertex (&quad)[4], const VisualView& view, VisualFrame& frame) {
    const float pixels = geometry_pixels(4,[&](size_t i) { return quad[i].position; },view);
    if (!(pixels > 0)) return false;
    frame.pixels += pixels;
    frame.vertices.insert(frame.vertices.end(),std::begin(quad),std::end(quad));
    return true;
}

void append_batch(const VisualMaterial& material, size_t first, uint16_t columns,
                  uint16_t rows, bool two_tap, VisualPriority priority, VisualFrame& frame, float peak = 1,
                  bool mesh = false, Flip flip = {}) {
    const size_t count = frame.vertices.size()/4-first;
    if (!count) return;
    const double pixels = frame.pixels-frame.batch_pixels;
    frame.batch_pixels = frame.pixels;
    if (!frame.batches.empty()) {
        auto& prev = frame.batches.back();
        if (prev.material->key == material.key && prev.material->look == material.look && prev.material->texture == material.texture &&
            prev.material->blend == material.blend && prev.two_tap == two_tap &&
            prev.columns == columns && prev.rows == rows && prev.peak == peak && prev.mesh == mesh) {
            prev.count += count;
            prev.distance = frame.distance;
            prev.pixels += pixels;
            prev.priority = std::max(prev.priority,priority);
            return;
        }
    }
    frame.batches.push_back({&material,uint32_t(first),uint32_t(count),columns,rows,two_tap,priority,peak,mesh,flip,frame.distance,pixels});
}

void draw_ribbon(const std::deque<TrailPoint>& points, const SwingLayer* layer, const Lod& lod,
                 float clock, size_t& remaining, VisualPriority priority,
                 const VisualView& view, VisualFrame& frame) {
    const auto& material = lod.visual->material;
    if (points.size() < 2 || material.distortion || material.texture.empty()) return;
    const size_t first_quad = frame.vertices.size()/4;
    size_t oldest = 0;
    if (layer)
        while (oldest < points.size() && clock-points[oldest].birth > layer->appearance.lifetime)
            ++oldest;
    if (oldest+1 >= points.size() || !remaining) return;
    const auto section = [&](size_t index) {
        const auto& sample = points[index];
        const auto& style = layer ? layer->appearance : sample;
        const float age = clock-sample.birth;
        Vec3 color = style.color;
        float alpha = style.alpha;
        const float life = bounded(age/style.lifetime,1);
        bool alpha_curve = false;
        Random rng{uint32_t(index+1)};
        for (const auto& module : lod.modules) {
            if (module.kind != Kind::ColorScale && module.kind != Kind::ColorLife) continue;
            const bool scale = module.kind == Kind::ColorScale;
            const float t = scale && module.flag2 ? age : life;
            if (module.value.valid()) {
                const Vec3 v = module.value.value(t,rng,{});
                color = scale ? mul(color,v) : v;
            }
            if (module.extra.valid()) {
                const float value = module.extra.scalar(t,rng,{});
                alpha = scale ? alpha*value : value;
                alpha_curve = true;
            }
        }
        if (!alpha_curve) alpha *= bounded((1.f-life)*4.f,1.f);
        const float along = float(index-oldest)/float(points.size()-1-oldest);
        const auto tint = geometry_tint(color,alpha);
        const auto top = geometry_uv(along,0);
        const GeometryUv bottom{uint8_t(top.cell+geometry_uv_grid*(geometry_uv_grid-1)),
                                uint8_t(top.corner|2)};
        return std::array{geometry_vertex(sample.edges[0],top,tint),
                          geometry_vertex(sample.edges[1],bottom,tint)};
    };
    auto previous = section(oldest);
    for (size_t i = oldest+1; i < points.size() && remaining; ++i) {
        const auto next = section(i);
        const ParticleVertex quad[] = {previous[0],next[0],previous[1],next[1]};
        if (append_geometry(quad,view,frame)) --remaining;
        previous = next;
    }
    append_batch(material,first_quad,geometry_uv_grid,geometry_uv_grid,false,priority,frame);
}

VisualPose mesh_instance(const Component& c, const Emitter& e, size_t i, const VisualView& view) {
    const auto& l = *e.level;
    const auto& p = e.live;
    const Vec3 local_position = p.position.get(i);
    const bool warp = c.player_owned && c.fov != 0.f;
    VisualPose instance;
    instance.origin = add(l.local ? point(c.pose,local_position) : local_position,normal(c.pose,p.orbit.get(i)));
    Vec3 turns = p.mesh_rotation[i];
    turns.z += p.rotation[i]/tau;
    const auto rotation = orbit_basis(turns);
    for (size_t axis = 0; axis < 3; ++axis)
        instance.axes[axis] = l.local || e.inherit_mesh_rotation ?
            rotated(c.pose,rotation.axes[axis]) : rotation.axes[axis];
    instance.scale = mul(p.size.get(i),e.mesh_fov_marker ? c.owner_scale : c.pose.scale);
    if (warp) instance = mesh_fov_pose(instance,view,c.fov);
    return instance;
}

// The number that makes a particle with a look fade.
float fading(const Look& look, const Live& p, size_t i) {
    return look.alpha_from == 3 ? p.alpha[i] : look.alpha_from == 0 ? p.color.x[i] : look.alpha_from == 1 ? p.color.y[i] : p.color.z[i];
}
// The vertex of the PC holds floats, and some curves make the alpha go over 1 (its stride is 64 bytes, 0x00d9bb41).
float peak_of(const Look& look, const Live& p) {
    float peak = 1;
    if (look.fade != Fade::Erode)
        for (size_t i = 0; i < p.count(); ++i)
            while (peak < 64 && presence(look.fade,fading(look,p,i)) > peak) peak *= 2;
    return peak;
}

bool draw_mesh(const Component& c, const Emitter& e, size_t i, const VisualView& view, VisualFrame& frame, float peak = 1) {
    auto instance = mesh_instance(c,e,i,view);
    VisualPose turned = instance;  // for the normals: they shrink where the mesh grows
    for (size_t k = 0; k < 3; ++k) {
        const float s = k == 0 ? instance.scale.x : k == 1 ? instance.scale.y : instance.scale.z;
        turned.axes[k] = mul(instance.axes[k],s != 0 ? 1/s : 0);
    }
    instance.axes[0] = mul(instance.axes[0],instance.scale.x);
    instance.axes[1] = mul(instance.axes[1],instance.scale.y);
    instance.axes[2] = mul(instance.axes[2],instance.scale.z);
    const auto transform = [&](Vec3 local) {
        return add(instance.origin,rotated(instance,local));
    };
    const float pixels = geometry_pixels(8,[&](size_t corner) {
        return transform({corner&1 ? e.mesh_max.x : e.mesh_min.x,
                          corner&2 ? e.mesh_max.y : e.mesh_min.y,
                          corner&4 ? e.mesh_max.z : e.mesh_min.z});
    },view);
    if (!(pixels > 0)) return false;
    // This is a conservative screen bound for the whole instance. It avoids
    // projecting every triangle twice between CPU culling and the GPU draw.
    frame.pixels += pixels;
    const Look* const look = e.level->visual->material.look.get();
    Vec3 color = e.live.color.get(i);
    const bool pick = look && look->pick;
    const uint8_t chosen = pick ? picked(color.x,color.y) : 0;
    if (pick) color = {color.z,color.z,color.z};
    if (look && look->edge_white) color = {1,1,1};
    // The corner in the sheet of two by two, two steps of 255 away from the picture beside it.
    const auto in_sheet = [](uint8_t place, int cell) { return uint8_t((255*cell+std::clamp<int>(place,4,251))/2); };
    const auto tint = geometry_tint(color,look ? presence(look->fade,fading(*look,e.live,i))/peak : e.live.alpha[i]);
    const auto& triangles = e.level->visual->mesh_triangles;
    // The second triangle of each stream quad is degenerate.
    const bool rim = look && look->rim > 0, edge = look && look->edge_least < 1, one_sided = look && !look->two_sided;
    const auto place = [&](Vec3 local) {
        if (!look || !(look->line > 0)) return transform(local);
        // Not cut at 0: from an end behind the eye the width then grows as it should along the triangle.
        const float width = std::min(dot(sub(transform({local.x,0,0}),view.camera.origin),view.camera.axes[0])/look->line,1.f);
        return transform({local.x,local.y*width,local.z*width});
    };
    for (size_t t = 0; t < triangles.size(); t += 3) {
        const Vec3 at[3] = {place(triangles[t].position),place(triangles[t+1].position),place(triangles[t+2].position)};
        float facing[3] = {1,1,1};
        if (rim || edge || one_sided) {
            Vec3 sum{};
            for (size_t k = 0; k < 3; ++k) {
                const Vec3 n = unit(rotated(turned,triangles[t+k].normal));
                sum = add(sum,n);
                facing[k] = dot(n,unit(sub(view.camera.origin,at[k])));
            }
            const Vec3 plane = cross(sub(at[1],at[0]),sub(at[2],at[0]));
            // The normals of the mesh say which side of the triangle is the outer one.
            if (one_sided && dot(plane,sum)*dot(plane,sub(view.camera.origin,at[0])) < 0) continue;
        }
        for (size_t k = 0; k < 3; ++k) {
            const auto& v = triangles[t+k];
            frame.vertices.push_back(geometry_vertex(at[k],v.uv,tint));
            auto& made = frame.vertices.back();
            if (pick) made.first = in_sheet(v.u,chosen&1), made.second = in_sheet(v.v,chosen>>1);
            else if (look) made.first = v.u, made.second = v.v;
            if (edge)
                for (int channel = 0; channel < 3; ++channel) made.rgba[channel] = byte(tint.rgba[channel]/255.f*edge_of(*look,facing[k]));
            if (rim || (look && look->close > 0))
                made.rgba[3] = byte(tint.rgba[3]/255.f*(rim ? rim_of(*look,facing[k]) : 1)*
                                    close_of(*look,dot(sub(at[k],view.camera.origin),view.camera.axes[0])));
        }
        const auto last = frame.vertices.back();
        frame.vertices.push_back(last);
    }
    return true;
}

void draw_mesh_contact(const Component& c, const Emitter& e, const VisualView& view,
                       VisualFrame& frame) {
    // When 32 higher-priority instances already occupy the mesh batch, keep
    // one contact cue through the existing sprite stream.
    for (size_t i = 0; i < e.live.count(); ++i) {
        const float alpha = e.live.alpha[i];
        if (!(alpha > 0)) continue;
        const auto instance = mesh_instance(c,e,i,view);
        const float depth = dot(sub(instance.origin,view.camera.origin),view.camera.axes[0]);
        if (!(depth >= view.near && depth <= view.far)) continue;
        const float size = std::clamp(length(normal(instance,sub(e.mesh_max,e.mesh_min)))*.5f,1.f,64.f);
        const auto color = e.live.color.get(i);
        const uint8_t exponent = color_exponent(color);
        const float inverse = 1.f/float(1u << exponent);
        Quad cue{instance.origin,mul(view.camera.axes[1],size),mul(view.camera.axes[2],size),
                 {byte(color.x*inverse),byte(color.y*inverse),byte(color.z*inverse),byte(alpha)},
                 0,0,0,exponent};
        const float pixels = covered_pixels(cue,view,depth);
        if (!(pixels > 0)) continue;
        const auto first = uint32_t(frame.vertices.size()/4);
        append_quad(cue,frame);
        frame.pixels += pixels;
        append_batch(e.level->visual->material,first,1,1,false,e.priority,frame);
        return;
    }
}
} // namespace

void VisualSimulator::build(const VisualView& v, VisualFrame& frame) const {
    frame.vertices.clear();
    frame.batches.clear();
    frame.pixels = frame.batch_pixels = frame.unseen_pixels = 0;
    frame.too_large_pixels = 0;
    frame.unseen = frame.too_large = 0;
    if (!(v.aspect > 0 && v.tan_half_vertical > 0)) return;

    size_t mesh_quads = 0;
    auto& order = impl_->draw_order;
    order.clear();
    const Vec3 forward = v.camera.axes[0], right = v.camera.axes[1], up = v.camera.axes[2];
    for (const auto& kv : impl_->components) {
        const Component& c = kv.second;
        for (const auto& e : c.emitters) {
            if (!e.live.count()) continue;
            if (c.missed > 0 || !c.shown) continue;  // out of sight
            const auto& m = e.level->visual->material;
            if (m.distortion || m.texture.empty()) continue;
            if (e.level->visual->render_mode && !e.level->mesh) continue;  // PC 0x00d9b820
            if (e.level->visual->one_texel() && !e.level->mesh) continue;  // one texel at the edge of its picture: nothing to see
            Vec3 center{};
            Vec3 orbit{};
            for (size_t i = 0; i < e.live.count(); ++i) {
                center = add(center,e.live.position.get(i));
                orbit = add(orbit,e.live.orbit.get(i));
            }
            const float inverse_count = 1.f/float(e.live.count());
            center = mul(center,inverse_count);
            orbit = normal(c.pose,mul(orbit,inverse_count));
            if (e.level->local) center = point(c.pose,center);
            center = add(center,orbit);
            const float depth = dot(sub(center,v.camera.origin),forward);
            if (std::isfinite(depth)) {
                const Vec3 way = sub(center,v.camera.origin);
                order.push_back({&c,&e,depth,dot(way,way)});
                if (e.level->mesh && !e.mesh_fallback)
                    mesh_quads += e.live.count()*(e.level->visual->mesh_triangles.size()/3);
            }
        }
    }
    std::stable_sort(order.begin(),order.end(),[](const auto& a, const auto& b) { return a.depth > b.depth; });
    frame.vertices.reserve(4*std::min(quad_capacity,impl_->counters.live+mesh_quads));
    for (const auto& entry : order) {
        const Component& c = *entry.component;
        const Emitter& e = *entry.emitter;
        const auto& l = *e.level;
        const auto& info = *l.visual;
        const auto& p = e.live;
        frame.distance = entry.distance;
        if (l.mesh) {
            const size_t first = frame.vertices.size()/4;
            const Look* const look = info.material.look.get();
            const float peak = look ? peak_of(*look,p) : 1;
            if (!e.mesh_fallback)
                for (size_t i = 0; i < p.count(); ++i)
                    if (look ? shows(*look,fading(*look,p,i)) : p.alpha[i] > 0) draw_mesh(c,e,i,v,frame,peak);
            if (e.mesh_cue && !look && first == frame.vertices.size()/4)  // the picture of a mesh is no sprite
                draw_mesh_contact(c,e,v,frame);
            else if (look) {
                const int side = look->pick ? 1 : look->side;  // a corner that chose is in the whole sheet
                append_batch(info.material,first,uint16_t(side),uint16_t(side),side > 1,e.priority,frame,peak,true,
                             look->pick ? Flip{} : flip(*look,v.seconds));
            }
            else
                append_batch(info.material,first,geometry_uv_grid,geometry_uv_grid,false,e.priority,frame);
            continue;
        }
        const float tangent = c.player_owned && c.fov > 0 && c.fov < 179 ?
            std::tan(c.fov*(tau/720.f)) : 0;
        const float warp = tangent > 0 ? (v.tan_half_vertical*v.aspect)/tangent : 1;
        auto fov_vector = [&](Vec3 at) { return add(at,mul(sub(at,mul(forward,dot(at,forward))),warp-1)); };
        const uint32_t first = uint32_t(frame.vertices.size()/4);
        const bool locked = info.lock_axis >= 1 && info.lock_axis <= 6;
        const SpriteAxes screen = locked ? locked_axes(info.lock_axis,[&](Vec3 axis) { return l.local ? normal(c.pose,axis) : axis; }) :
                                           SpriteAxes{right,up};
        const Look* const look = info.material.look.get();
        const auto fades = [&](size_t i) { return fading(*look,p,i); };
        const float peak = look ? peak_of(*look,p) : 1;
        const bool moves = look && look->side > 1;
        const Flip clock = moves && !look->steps && !look->ages ? flip(*look,v.seconds) : Flip{};
        for (size_t i = 0; i < p.count(); ++i) {
            if (look ? !shows(*look,fades(i)) : !(p.alpha[i] > 0)) continue;
            const Vec3 at = p.position.get(i);
            Vec3 center = add(l.local ? point(c.pose,at) : at,normal(c.pose,p.orbit.get(i)));
            if (warp != 1) center = add(v.camera.origin,fov_vector(sub(center,v.camera.origin)));
            const float depth = dot(sub(center,v.camera.origin),forward);
            if (!locked && !(depth >= v.near && depth <= v.far)) continue;
            const Vec3 size = mul(p.size.get(i),c.pose.scale);
            const float x = .5f*size.x, y = .5f*(info.alignment==0?size.x:size.y);
            if (!(std::fabs(x) > 0 && std::fabs(y) > 0)) continue;
            Vec3 r = screen.right, u = screen.up;
            if (info.alignment == 2 && !locked) {
                Vec3 velocity = p.velocity.get(i);
                if (l.local) velocity = normal(c.pose,velocity);
                const Vec3 planar = sub(velocity,mul(forward,dot(velocity,forward)));
                if (dot(planar,planar) > .0001f) { u = unit(planar); r = cross(u,forward); }
            } else {
                const float sn = std::sin(p.rotation[i]), cs = std::cos(p.rotation[i]);
                r = sub(mul(screen.right,cs),mul(screen.up,sn));  // clockwise, as the vertex shader of the PC
                u = add(mul(screen.up,cs),mul(screen.right,sn));
            }
            Quad q{center,mul(r,x),mul(u,y),{},p.first[i],p.second[i],byte(p.blend[i])};
            if (warp != 1) { q.right = fov_vector(q.right); q.up = fov_vector(q.up); }
            if (moves) {
                const Flip at = look->ages ? age_of(*look,p.relative[i]) : look->steps ? step_of(*look,fades(i)) : clock;
                q.first = at.first, q.second = at.second, q.blend = byte(at.blend);
            }
            const float pixels = locked ? geometry_pixels(4,[&](size_t k) { return corner(q,unsigned(k)); },v) : covered_pixels(q,v,depth);
            if (!(pixels > 0)) continue;
            const float thin = look && !look->add && !locked ? thinned(std::fmax(std::fabs(x),std::fabs(y))/(depth*v.tan_half_vertical)) : 1.f;
            if (!(thin > 0)) {
                ++frame.too_large;
                frame.too_large_pixels += pixels;
                continue;
            }
            Vec3 color = p.color.get(i);
            if (look && !draw_unseen && (pixels < unseen_pixels || most_of(*look,fades(i),depth,{color.x,color.y,color.z})*thin < unseen_change)) {
                ++frame.unseen;
                frame.unseen_pixels += pixels;
                continue;
            }
            frame.pixels += pixels;
            if (look && look->pick) q.first = q.second = picked(color.x,color.y), q.blend = 0, color = {color.z,color.z,color.z};
            q.exponent = color_exponent(color);
            const float inv_scale = 1.f/float(1u << q.exponent);
            q.rgba = {byte(color.x*inv_scale),byte(color.y*inv_scale),byte(color.z*inv_scale),
                      byte(look ? presence(look->fade,fades(i))/peak*close_of(*look,depth)*thin : p.alpha[i])};
            append_quad(q,frame);
        }
        if (moves)
            append_batch(info.material,first,uint16_t(look->side),uint16_t(look->side),true,e.priority,frame,peak);
        else
            append_batch(info.material,first,info.subuv ? info.columns : 1,info.subuv ? info.rows : 1,
                         info.subuv == 2 || info.subuv == 4,e.priority,frame,peak);
    }
    size_t segments = trail_budget;
    frame.distance = 0;
    // Every layer sees the same ring and keeps the cooked slot order.
    // Blade segments get their own reserve before ambient/ink trails.
    for (const auto& entry : impl_->swings)
        for (const auto& layer : entry.second.layers)
            draw_ribbon(entry.second.points,&layer,*layer.lod,impl_->trail_clock,segments,
                        VisualPriority::Blade,v,frame);
    for (bool critical : {true,false})
        for (const auto& entry : impl_->components)
            for (const auto& e : entry.second.emitters)
                if (e.trail && (e.priority >= VisualPriority::Contact) == critical)
                    draw_ribbon(e.trail->points,nullptr,*e.level,e.seconds,segments,e.priority,v,frame);
}

void build_particle_probe(const VisualView& v, unsigned quads, VisualFrame& frame) {
    static const VisualMaterial ink{"probe-ink","AliceGame/44096.vtex",VisualBlend::Translucent,false,{}};
    static const VisualMaterial smoke{"probe-smoke","AliceGame/44345.vtex",VisualBlend::Translucent,false,{}};
    const float z = v.near*2;
    const Vec3 center = add(v.camera.origin,mul(v.camera.axes[0],z));
    const float hh = v.tan_half_vertical*z*.5f;
    Quad q{center,mul(v.camera.axes[1],hh*v.aspect),mul(v.camera.axes[2],hh),
           {127,148,179,6},0,1,112};
    frame.vertices.clear();
    frame.batches.clear();
    frame.vertices.reserve(4*VisualSimulator::budget);
    quads = std::min<unsigned>(quads,VisualSimulator::budget);
    const unsigned ink_layers = quads/2;
    for (unsigned i = 0; i < VisualSimulator::budget; ++i) {
        const unsigned cells = i < ink_layers ? 16 : 4;
        q.first = uint8_t(i%cells);
        q.second = uint8_t((i+1)%cells);
        append_quad(q,frame);
    }
    frame.batches.push_back({&ink,0,ink_layers,4,4,true,VisualPriority::Effect,1,false,{}});
    frame.batches.push_back({&smoke,ink_layers,quads-ink_layers,2,2,true,VisualPriority::Effect,1,false,{}});
    frame.pixels = double(v.width)*v.height*.25*quads;
}

} // namespace amr::particles
