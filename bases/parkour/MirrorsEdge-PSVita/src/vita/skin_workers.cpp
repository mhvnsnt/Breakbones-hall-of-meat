#include <exception>
#include <system_error>
#include "core/native_thread.h"
#include "core/thread_layout.h"
#include "vita/skin_workers.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include "core/detmath.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <chrono>
#include <cstdlib>
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace amr { namespace vita {
namespace {
class Signal {
public:
#ifdef __vita__
    Signal() : id_(sceKernelCreateSema("amr_skin_signal", 0, 0, 1, nullptr)) {}
    ~Signal() { if (id_ >= 0) sceKernelDeleteSema(id_); }
    bool valid() const { return id_ >= 0; }
    void post() { sceKernelSignalSema(id_, 1); }
    void wait() { sceKernelWaitSema(id_, 1, nullptr); }
private:
    SceUID id_;
#else
    bool valid() const { return true; }
    void post() { std::lock_guard<std::mutex> lock(mutex_); set_ = true; cv_.notify_one(); }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [&] { return set_; }); set_ = false;
    }
private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool set_ = false;
#endif
};
uint16_t half_bits(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = int32_t((x >> 23) & 0xff) - 127;
    uint32_t mant = x & 0x7fffffu;
    if (exp > 15) return uint16_t(sign | 0x7c00u);
    if (exp < -24) return uint16_t(sign);
    if (exp < -14) {
        mant |= 0x800000u;
        const int shift = -14 - exp;
        uint32_t h = mant >> (13 + shift);
        if ((mant >> (12 + shift)) & 1u) ++h;
        return uint16_t(sign | h);
    }
    uint32_t h = (uint32_t(exp + 15) << 10) | (mant >> 13);
    if ((mant >> 12) & 1u) ++h;
    return uint16_t(sign | h);
}
// Alice's stream is split into chunks this size, so a lane that finishes early
// can take one while another lane is still posing a whole NPC row.
constexpr size_t kAliceChunk = 256;
} // namespace

struct SkinWorkers::Impl {
    // One unit of this frame's skin: a range of Alice's stream (body then the
    // outfits, in order) or one whole level-actor row. Both kinds are put on
    // the same least-loaded lane assignment, so the two dispatches the game
    // loop used to run back to back (one barrier each) became one.
    struct Item {
        size_t begin = 0;
        size_t end = 0;
        unsigned job = 0;      // npc_jobs index when kind == kRow
        bool row = false;
    };
    struct Worker {
        Impl* pool = nullptr;
        unsigned index = 0;
        Signal wake, done;
        std::atomic<bool> ready{false}, finished{false}, stop{false};
#ifdef __vita__
        SceUID thread = -1;
        static int entry(SceSize, void* args) {
            NativeThreadScope cleanup;
            Worker* self = *static_cast<Worker**>(args); self->loop(); return 0;
        }
#else
        std::thread thread;
#endif
        void loop() {
            detmath::configure_fp();
            for (;;) {
                wake.wait();
                if (stop.load(std::memory_order_acquire)) break;
                // Release/acquire edges also cover the native semaphore backend.
                if (!ready.exchange(false, std::memory_order_acquire)) continue;
                pool->run_lane(index);
                finished.store(true, std::memory_order_release);
                done.post();
            }
        }
    };
    Worker workers[2];
    unsigned lanes = 1;
#ifndef __vita__
    unsigned stress_seed = 0, dispatch = 0;
#endif
    const SkelMesh* mesh = nullptr;
    const SkelMesh* bind_mesh = nullptr;
    std::vector<BoneXform> bind;
    std::vector<Mat4> inverse_bind, palette, outfit_inverse_bind;
    // The body's positions take the actor matrix after the skin; its normals
    // rotate with it, so they use the palette the actor transform already
    // includes (the same product alice_skin_palette builds).
    std::vector<Mat4> body_normal_palette;
    std::vector<float> body_normal_rot;  // byte-space palette (alice_normal_palette)
    const AliceMesh* outfit_body = nullptr;
    const AliceMesh* body_mesh = nullptr;  // the AliceMesh the body loop draws
    size_t body_normals = 0;               // vertices with a cached bind normal
    Mat4 world;
    AliceDrawVertex* dst = nullptr;
    size_t body_count = 0, total = 0;
    bool write_normals = true;
    std::vector<OutfitState>* outfits = nullptr;
    // Level actors (docs/NPC.md): one item per whole instance.
    const std::vector<NpcSkinJob>* npc_jobs = nullptr;
    // This frame's work items and their lane assignment.
    std::vector<Item> items;
    std::vector<Item> lane_items[3];
    size_t lane_load[3] = {0, 0, 0};
    // Per-lane pose/palette scratch: lanes never share these.
    std::vector<BoneXform> npc_pose[3];
    std::vector<Mat4> npc_palette[3];
    std::vector<float> npc_normal_rot[3];

    explicit Impl(unsigned requested) {
#ifndef __vita__
        if (const char* seed = std::getenv("AMR_PIPELINE_STRESS_SEED"))
            stress_seed = unsigned(std::strtoul(seed, nullptr, 10));
#endif
        requested = std::max(1u, std::min(3u, requested));
        for (unsigned i = 0; i + 1 < requested; ++i) {
            Worker& w = workers[i]; w.pool = this; w.index = i + 1;
            if (!w.wake.valid() || !w.done.valid()) break;
#ifdef __vita__
            w.thread = create_thread(ThreadRole::Skin, Worker::entry, 64 * 1024);
            if (w.thread < 0) break;
            Worker* arg = &w;
            if (sceKernelStartThread(w.thread, sizeof arg, &arg) < 0) {
                sceKernelDeleteThread(w.thread); w.thread = -1; break;
            }
#else
            try { w.thread = std::thread([&w] { w.loop(); }); }
            catch (const std::system_error&) { break; }
#endif
            ++lanes;
        }
    }
    ~Impl() {
        for (unsigned i = 0; i + 1 < lanes; ++i) {
            Worker& w = workers[i]; w.stop.store(true, std::memory_order_release); w.wake.post();
        }
        for (unsigned i = 0; i + 1 < lanes; ++i) {
            Worker& w = workers[i];
#ifdef __vita__
            sceKernelWaitThreadEnd(w.thread, nullptr, nullptr); sceKernelDeleteThread(w.thread);
#else
            w.thread.join();
#endif
        }
    }
    // Body and outfit range [begin, end) of the Alice stream: the body's
    // vertices first, then every outfit's in order.
    void alice_range(size_t begin, size_t end) {
        const AliceMesh* body = body_normals ? body_mesh : nullptr;
        const bool normals = body && write_normals && !body_normal_rot.empty();
        const size_t bones = body_normal_rot.size() / 9;
        const bool neon = skin_impl()==SkinImpl::Neon && body_mesh &&
            body_mesh->skin_stream.size()==body_count;
        if (neon && begin<std::min(end,body_count))
            alice_skin_neon_range(*body_mesh,palette,body_normal_rot,dst,begin,
                std::min(end,body_count),write_normals,&world);
        for (size_t i = begin; !neon && i < std::min(end, body_count); ++i) {
            const SkelVertex& v = mesh->vertices[i];
            // Keep the two transforms separate: precombining matrices changes rounding.
            const Vec3 p = mat4_point(world, alice_skin_position(v, palette));
            dst[i].x = p.x; dst[i].y = p.y; dst[i].z = p.z;
            dst[i].u = half_bits(v.u); dst[i].v = half_bits(v.v);
            if (!normals || i >= body_normals) continue;
            // Positions come from the tree's SkelMesh, the bind normals from the
            // AliceMesh built out of it (same order, same bones, same weights).
            int sum = 0;
            for (int k = 0; k < 4; ++k) sum += v.weight[k];
            alice_skin_normal(body->vertices[i], body->bind_normals.data() + i * 4, sum,
                              body_normal_rot.data(), bones, &dst[i].nx, &dst[i].ny, &dst[i].nz);
        }
        size_t offset = body_count;
        for (OutfitState& outfit : *outfits) {
            if (!outfit.ok) continue;
            const size_t n = outfit.count();
            if (end > offset && begin < offset + n)
                alice_skin_vertices_range(outfit.mesh, outfit.palette, outfit.normal_rot,
                    outfit.target(), begin > offset ? begin - offset : 0,
                    std::min(end - offset, n), write_normals);
            offset += n;
        }
    }
    // One whole level actor: pose, palette and skin, on this lane's scratch.
    void npc_row(unsigned lane, unsigned k) {
        const NpcSkinJob& job = (*npc_jobs)[k];
        const AliceMesh& mesh = *job.mesh;
        std::vector<BoneXform>& pose = npc_pose[lane];
        std::vector<Mat4>& palette = npc_palette[lane];
        std::vector<float>& normal_rot = npc_normal_rot[lane];
        if (job.component_pose) {
            if (job.component_pose->size() == mesh.bones.size()) {
                palette.resize(mesh.bones.size());
                for (size_t i = 0; i < palette.size(); ++i)
                    palette[i] = mat4_mul(job.world, mat4_mul(
                        mat4_from_xform((*job.component_pose)[i]), mesh.bones[i].inv_bind));
            } else {
                // In bind pose, the component transform and inverse bind
                // cancel. No sampled pose is needed for a rigid weapon.
                palette.assign(mesh.bones.size(), job.world);
            }
        } else {
            const std::vector<BoneXform>* src = job.bind;
            if (job.clip) {
                alice_pose(mesh, *job.clip, job.time, true, false, &pose);
                if (pose.size() == mesh.bones.size()) src = &pose;
            }
            if (!src || src->size() != mesh.bones.size()) {
                // Preserve the placed actors' existing local-pose path.
                pose.resize(mesh.bones.size());
                for (size_t i = 0; i < pose.size(); ++i) pose[i] = mesh.bones[i].ref;
                src = &pose;
            }
            alice_skin_palette(mesh, *src, job.world, &palette);
        }
        const bool normals = job.write_normals;
        if (normals) alice_normal_palette(palette, &normal_rot);
        else normal_rot.clear();
        alice_skin_vertices_range(mesh, palette, normal_rot, job.dst, 0,
                                  mesh.vertices.size(), normals);
    }
    const std::function<void()>* auxiliary = nullptr;
    std::exception_ptr auxiliary_error;
    void run_lane(unsigned lane) {
        if (auxiliary) {
            try { (*auxiliary)(); } catch (...) { auxiliary_error = std::current_exception(); }
            return;
        }
#ifndef __vita__
        if (stress_seed) {
            uint32_t x = stress_seed ^ (dispatch * 747796405u) ^ (lane * 2891336453u);
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            std::this_thread::sleep_for(std::chrono::microseconds(x % 1500));
        }
#endif
        for (const Item& item : lane_items[lane]) {
            if (item.row) npc_row(lane, item.job);
            else alice_range(item.begin, item.end);
        }
    }
    void add_rows(const std::vector<NpcSkinJob>& jobs) {
        for (unsigned i = 0; i < jobs.size(); ++i) {
            const auto& job = jobs[i];
            if (job.mesh && job.dst && !job.mesh->vertices.empty())
                items.push_back({0, job.mesh->vertices.size(), i, true});
        }
    }
    // Largest item first onto the least loaded lane: the per-frame split depends
    // only on the visible set, so it is stable frame to frame and lane to lane.
    void assign() {
        // Preserve insertion order on ties without a temporary sort buffer:
        // body chunks in offset order, then NPCs in job order.
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
            const size_t na = a.end - a.begin, nb = b.end - b.begin;
            if (na != nb) return na > nb;
            if (a.row != b.row) return !a.row;
            return a.row ? a.job < b.job : a.begin < b.begin;
        });
        size_t load[3] = {0, 0, 0};
        for (unsigned lane = 0; lane < lanes; ++lane) lane_items[lane].clear();
        for (const Item& item : items) {
            unsigned best = 0;
            for (unsigned lane = 1; lane < lanes; ++lane)
                if (load[lane] < load[best]) best = lane;
            lane_items[best].push_back(item);
            load[best] += item.end - item.begin;
        }
        for (unsigned lane = 0; lane < 3; ++lane) lane_load[lane] = load[lane];
    }
    // Runs this frame's items: the workers are woken only when their lane has
    // something, and every lane completes before scratch, inputs or output can
    // be reused (one barrier for the whole frame).
    void run() {
        if (items.empty()) return;
#ifndef __vita__
        ++dispatch;
#endif
        bool woken[2] = {false, false};
        for (unsigned i = 0; i + 1 < lanes; ++i) {
            if (lane_items[i + 1].empty()) continue;
            auto& w = workers[i];
            w.finished.store(false, std::memory_order_relaxed);
            w.ready.store(true, std::memory_order_release); w.wake.post();
            woken[i] = true;
        }
        run_lane(0);
        for (unsigned i = 0; i + 1 < lanes; ++i) {
            if (!woken[i]) continue;
            auto& w = workers[i]; w.done.wait();
            while (!w.finished.load(std::memory_order_acquire)) {}
        }
    }
};

SkinWorkers::SkinWorkers(unsigned n) : impl_(new Impl(n)) {}
SkinWorkers::~SkinWorkers() = default;
unsigned SkinWorkers::participants() const { return impl_->lanes; }
size_t SkinWorkers::lane_load(unsigned lane) const {
    return lane < 3 ? impl_->lane_load[lane] : 0;
}

void SkinWorkers::run_auxiliary(const std::function<void()>& main, const std::function<void()>& worker) {
    if (impl_->lanes == 1) { main(); worker(); return; }
    auto& w = impl_->workers[0];
    impl_->auxiliary = &worker;
    w.finished.store(false,std::memory_order_relaxed);
    w.ready.store(true,std::memory_order_release);
    w.wake.post();
    std::exception_ptr error;
    try { main(); } catch (...) { error = std::current_exception(); }
    w.done.wait();
    while (!w.finished.load(std::memory_order_acquire)) {}
    impl_->auxiliary = nullptr;
    auto lane_failure = std::move(impl_->auxiliary_error);
    if (error) std::rethrow_exception(error);
    if (lane_failure) std::rethrow_exception(lane_failure);
}

void outfit_attach(const AliceMesh& body, OutfitState* outfit) {
    outfit->attach.assign(outfit->mesh.bones.size(), -1);
    if (body.bind_world.empty() || outfit->mesh.bind_world.empty()) return;
    for (size_t i = 0; i < outfit->mesh.bones.size(); ++i) {
        const Vec3 p = outfit->mesh.bind_world[i].pos;
        int best = -1; float best_d2 = 1e30f;
        for (size_t j = 0; j < body.bones.size(); ++j) {
            const Vec3 q = body.bind_world[j].pos;
            const float dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_d2) { best_d2 = d2; best = int(j); }
        }
        outfit->attach[i] = best;
    }
}

void SkinWorkers::draw(const SkelMesh* mesh, const std::vector<BoneXform>& pose,
                       const AliceMesh& body, const Mat4& world, AliceDrawVertex* dst,
                       size_t count, std::vector<OutfitState>* outfits, bool write_normals,
                       const std::vector<NpcSkinJob>* jobs) {
    Impl& s = *impl_;
    s.mesh = mesh; s.world = world; s.dst = dst; s.outfits = outfits;
    s.write_normals = write_normals;
    s.body_mesh = &body;
    s.body_normals = std::min(body.vertices.size(), body.bind_normals.size() / 4);
    s.body_count = mesh && dst && pose.size() == mesh->bones.size() ?
        std::min(count, mesh->vertices.size()) : 0;
    if (s.body_count) {
        if (s.bind_mesh != mesh) {
            skel_bind_world(*mesh, &s.bind);
            s.inverse_bind.resize(s.bind.size());
            for (size_t i = 0; i < s.bind.size(); ++i)
                s.inverse_bind[i] = mat4_rigid_inverse(mat4_from_xform(s.bind[i]));
            s.bind_mesh = mesh;
        }
        s.palette.resize(pose.size());
        for (size_t i = 0; i < pose.size(); ++i)
            s.palette[i] = mat4_mul(mat4_from_xform(pose[i]), s.inverse_bind[i]);
        if (s.body_normals && write_normals) {
            s.body_normal_palette.resize(s.palette.size());
            for (size_t i = 0; i < s.palette.size(); ++i)
                s.body_normal_palette[i] = mat4_mul(world, s.palette[i]);
            alice_normal_palette(s.body_normal_palette, &s.body_normal_rot);
        } else s.body_normal_rot.clear();
    }
    if (s.outfit_body != &body) {
        s.outfit_inverse_bind.resize(body.bind_world.size());
        for (size_t i = 0; i < body.bind_world.size(); ++i)
            s.outfit_inverse_bind[i] = mat4_rigid_inverse(mat4_from_xform(body.bind_world[i]));
        s.outfit_body = &body;
    }
    s.total = s.body_count;
    // Outfits skin straight into the renderer's part buffer when the caller
    // gave one that fits, which drops a 24 B per vertex copy of every piece.
    for (OutfitState& outfit : *outfits) {
        if (!outfit.ok) continue;
        const size_t n = outfit.count();
        if (!(outfit.dst && outfit.dst_capacity >= n)) outfit.vertices.resize(n);
        outfit.palette.resize(outfit.mesh.bones.size());
        for (size_t i = 0; i < outfit.palette.size(); ++i) {
            const int j = outfit.attach[i];
            if (pose.size() != body.bind_world.size() || j < 0 || size_t(j) >= pose.size()) {
                outfit.palette[i] = world; continue;
            }
            const Mat4 delta = mat4_mul(mat4_from_xform(pose[size_t(j)]), s.outfit_inverse_bind[size_t(j)]);
            outfit.palette[i] = mat4_mul(world, delta);
        }
        if (write_normals) alice_normal_palette(outfit.palette, &outfit.normal_rot);
        else outfit.normal_rot.clear();
        s.total += n;
    }
    // One item list for the whole frame: Alice's stream in chunks, then every
    // visible level actor as a whole row.
    s.items.clear();
    if (s.total) {
        for (size_t begin = 0; begin < s.total; begin += kAliceChunk) {
            Impl::Item item;
            item.begin = begin;
            item.end = std::min(begin + kAliceChunk, s.total);
            s.items.push_back(item);
        }
    }
    s.npc_jobs = jobs;
    if (jobs) s.add_rows(*jobs);
    s.assign();
    s.run();
    s.npc_jobs = nullptr;
}

void SkinWorkers::draw(const SkelMesh* mesh, const std::vector<BoneXform>& pose,
                       const AliceMesh& body, const Mat4& world, AliceDrawVertex* dst,
                       size_t count, std::vector<OutfitState>* outfits, bool write_normals) {
    draw(mesh, pose, body, world, dst, count, outfits, write_normals, nullptr);
}

void SkinWorkers::skin_npcs(const std::vector<NpcSkinJob>& jobs) {
    Impl& s = *impl_;
    s.mesh = nullptr; s.dst = nullptr; s.outfits = nullptr;
    s.body_count = 0;
    s.total = 0;
    s.items.clear();
    s.npc_jobs = &jobs;
    s.add_rows(jobs);
    s.assign();
    s.run();
    s.npc_jobs = nullptr;
}
} }
