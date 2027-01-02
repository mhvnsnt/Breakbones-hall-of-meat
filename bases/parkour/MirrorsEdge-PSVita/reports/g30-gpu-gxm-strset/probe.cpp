// Mac host probe for measure.py. Only the two primary scene submission loops
// and their classifier are linked. The fake addresses identify GXM resources.
// A digest includes draw order, index contents and every float as stored.
#include <CommonCrypto/CommonDigest.h>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <cstring>
#include "me_path_view.h"
#include "vita/lamp_light.h"
#include "vita/me_scene_material.h"
// The non-Vita header still refers to the Vita-only measurement flag.
namespace amr::vita {
static struct {
    bool wanted;
} empty_;
} // namespace amr::vita
#define private public
#include "vita/render.h"
#undef private
using namespace amr;
using namespace amr::vita;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
#ifdef CHECK_PIXELS
void pixels(const std::string&, const SceneData&, const std::vector<SceneDraw>&,
            const std::vector<uint16_t>&, const Camera&, float, std::ostream&);
#endif
extern "C" int thread_selfcounts(int, void *, size_t);
struct Meter {
    uint64_t instructions, cycles;
};
static Meter ins() {
    Meter c{};
    if (thread_selfcounts(1, &c, sizeof c))
        std::abort();
    return c;
}
static bool active, record;
static int allocations;
void *operator new(size_t n) {
    if (active)
        ++allocations;
    if (auto *p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept {
    std::free(p);
}
static std::vector<uint32_t> words;
static const uint8_t *vbase;
static const uint16_t *ibase;
static Renderer *renderer;
struct Counts {
    int draws, vp, fp, tex, vbuf, fbuf, uniforms, stream, cull;
};
static Counts c;
template <class T> T *id(size_t n) {
    return reinterpret_cast<T *>(n);
}
template <class... T> inline void emit(T... args) {
    if (record) {
        uint32_t a[] = {uint32_t(args)...};
        words.insert(words.end(), std::begin(a), std::end(a));
    }
}
extern "C" {
void sceGxmSetVertexProgram(SceGxmContext *, const SceGxmVertexProgram *p) {
    ++c.vp;
    emit(1, uintptr_t(p));
}
void sceGxmSetFragmentProgram(SceGxmContext *, const SceGxmFragmentProgram *p) {
    ++c.fp;
    emit(2, uintptr_t(p));
}
int sceGxmSetFragmentTexture(SceGxmContext *, unsigned u, const SceGxmTexture *p) {
    ++c.tex;
    if (record)
        emit(3, u,
             p == &renderer->white_texture_
                 ? 0u
                 : 1 + ((uintptr_t(p) - uintptr_t(renderer->textures_.data())) / sizeof(Renderer::Texture)));
    return 0;
}
int sceGxmReserveVertexDefaultUniformBuffer(SceGxmContext *, void **p) {
    ++c.vbuf;
    emit(4);
    *p = id<void>(1);
    return 0;
}
int sceGxmReserveFragmentDefaultUniformBuffer(SceGxmContext *, void **p) {
    ++c.fbuf;
    emit(5);
    *p = id<void>(2);
    return 0;
}
int sceGxmSetUniformDataF(void *b, const SceGxmProgramParameter *p, unsigned at, unsigned n, const float *f) {
    ++c.uniforms;
    emit(6, uintptr_t(b), uintptr_t(p), at, n);
    if (record) {
        auto i = words.size();
        words.resize(i + n);
        std::memcpy(words.data() + i, f, 4 * n);
    }
    return 0;
}
int sceGxmSetVertexStream(SceGxmContext *, unsigned u, const void *p) {
    ++c.stream;
    emit(7, u, static_cast<const uint8_t *>(p) - vbase);
    return 0;
}
void sceGxmSetCullMode(SceGxmContext *, SceGxmCullMode m) {
    ++c.cull;
    emit(8, m);
}
void sceGxmSetTwoSidedEnable(SceGxmContext *, SceGxmTwoSidedMode m) {
    emit(9, m);
}
void sceGxmSetFrontDepthWriteEnable(SceGxmContext *, SceGxmDepthWriteMode m) {
    emit(10, m);
}
int sceGxmDraw(SceGxmContext *, SceGxmPrimitiveType prim, SceGxmIndexFormat fmt, const void *p, unsigned n) {
    ++c.draws;
    const auto *first = static_cast<const uint16_t *>(p);
    emit(11, prim, fmt, first - ibase, n);
    if (record) {
        auto i = words.size();
        words.resize(i + (n + 1) / 2);
        std::memcpy(words.data() + i, p, n * 2);
    }
    return 0;
}
}
namespace amr::vita {
constexpr int kVertexStride = sizeof(SceneVertex);
uint64_t sceKernelGetProcessTimeWide() {
    return 0;
}
int Renderer::lamp_for(size_t, uint32_t) {
    std::abort();
}
void Renderer::shutdown() {
}
#include METHOD_FILE
} // namespace amr::vita
static void programs(Renderer &r) {
    r.hsr_opaque_ = true;
    r.scene_cull_ = true;
    r.half_ready_ = true;
    r.vertex_program_vc_ = id<SceGxmVertexProgram>(1);
    r.vertex_program_lit_ = id<SceGxmVertexProgram>(2);
    unsigned k = 1;
    auto fp = [&]() { return id<SceGxmFragmentProgram>(++k); };
    auto param = [&]() { return id<SceGxmProgramParameter>(++k); };
    for (auto *h : {&r.hsr_[0], &r.hsr_[1], &r.half_[0], &r.half_[1]}) {
        for (auto &p : h->patched)
            p = fp();
        h->tint = param();
        h->direction = param();
        if (h == &r.hsr_[1])
            h->lm = param();
    }
    for (auto p :
         {&r.fragment_opaque_, &r.fragment_blend_, &r.fragment_additive_, &r.fragment_modulate_,
          &r.fragment_lit_opaque_, &r.fragment_lit_blend_, &r.fragment_lit_additive_,
          &r.fragment_lit_modulate_, &r.fragment_decal_, &r.decal_light_[0].fs, &r.decal_light_[1].fs})
        *p = fp();
    for (auto p :
         {&r.vc_wvp_param_, &r.lit_wvp_param_, &r.vc_emission_param_, &r.tint_param_, &r.alpha_param_,
          &r.lit_tint_param_, &r.lm_tint_param_, &r.dir_tint_param_, &r.lit_alpha_param_})
        *p = param();
}
int main(int argc, char **argv) {
    if (argc != 4)
        return 2;
    std::string file = argv[1], why;
    SceneData input;
    SceneLods lods;
    if (!load_scene_file(file, &input, &why) ||
        !load_scene_lods(file + ".vsl", file, input, &lods, &why, false))
        throw std::runtime_error(why);
    me::path_view::Zone zone;
    if (!zone.open(std::move(input), std::move(lods), &why))
        throw std::runtime_error(why);
    auto &scene = zone.scene;
    Renderer r;
    renderer = &r;
    programs(r);
    r.lod_options_ = zone.console_options();
    r.vertex_base_ = scene.vertices.data();
    vbase = static_cast<uint8_t *>(r.vertex_base_);
    std::vector<uint16_t> indices(scene.indices.size());
    ibase = r.index_base_ = indices.data();
    std::vector<float> centers;
    for (const auto &d : scene.draws) {
        double x = 0, y = 0, z = 0;
        for (unsigned j = 0; j < d.vertex_count; ++j) {
            const auto &v = scene.vertices.at(d.first_vertex + j);
            x += v.x;
            y += v.y;
            z += v.z;
        }
        const auto n = std::max(1u, d.vertex_count);
        centers.insert(centers.end(), {float(x / n), float(y / n), float(z / n)});
    }
    if (!r.lod_stream_.reset(zone.lods, scene.draws, &centers, r.lod_options_, indices.data(),
                             indices.size() * 2))
        return 3;
    std::vector<int> slots(scene.textures.size());
    std::iota(slots.begin(), slots.end(), 0);
    r.tables_.publish(scene, scene.textures, slots);
    r.textures_.resize(slots.size());
    for (size_t i = 0; i < slots.size(); ++i) {
        auto path = fs::path(file).parent_path().parent_path().parent_path() / "textures" / scene.textures[i];
        char h[8];
        if (!std::ifstream(path, std::ios::binary).read(h, 8) || std::memcmp(h, "VTX1", 4))
            throw std::runtime_error(path.string());
        r.textures_[i].srgb = h[7] & 1;
    }
    std::vector<SceneBindingState> states(scene.bindings.size());
    for (auto &st : states) {
        st.visible = true;
        for (int k = 0; k < 4; ++k)
            st.delta[k * 5] = 1;
    }
    r.tables_.set_movers(std::move(states));
    words.reserve(4 * indices.size() + 512 * scene.draws.size());
    std::ifstream cameras(argv[2]);
    std::ofstream trace(argv[3], std::ios::binary);
    std::cout << "tick,draws,vp,fp,tex,vbuf,fbuf,uniforms,stream,cull,opaque,masked,alpha,allocs,steady,ins,"
                 "ns,cycles,cpu\n";
    int tick;
    float fov;
    Camera cam;
    while (cameras >> tick >> cam.x >> cam.y >> cam.z >> cam.yaw >> cam.pitch >> fov) {
        cam.fov_y = camera_vertical_fov(fov, 960.f / 544);
        cam.zfar = 1000000;
        r.lod_stream_.select(cam, 960, 960.f / 544, r.lod_options_.bias);
        r.lod_stream_.upload();
#if CANDIDATE
        r.prepare_scene_order(r.lod_stream_.draws());
#endif
        // Measure the first submission with hashing, then the same view
        // without serializing commands. No file I/O enters the timed loop.
        record = true;
        words.clear();
        c = {};
        allocations = 0;
        active = true;
        r.draw_frame(cam, nullptr);
        active = false;
        record = false;
        const Counts calls = c;
        const int first = allocations;
        if (!calls.draws || r.material_audit_.lacks())
            throw std::runtime_error("incomplete scene");
#ifdef CHECK_PIXELS
        std::vector<SceneDraw> ordered;
        auto append = [&](const auto& bucket) {
            for (const auto& entry : bucket)
                ordered.push_back(r.lod_stream_.draws().at(entry.index));
        };
        append(r.opaque_order_);
        append(r.masked_order_);
        append(r.blended_order_);
        if (ordered.size() != size_t(calls.draws))
            throw std::runtime_error("draw count mismatch");
        pixels(file, scene, ordered, indices, cam, fov, trace);
        continue;
#endif
        unsigned char hash[32];
        CC_SHA256(words.data(), CC_LONG(words.size() * 4), hash);
        trace.write((char *)hash, sizeof hash);
        allocations = 0;
        constexpr int reps = 40;
        active = true;
        const auto cpu = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        const auto t = Clock::now();
        const auto a = ins();
        for (int j = 0; j < reps; ++j) {
#if CANDIDATE
            r.prepare_scene_order(r.lod_stream_.draws());
#endif
            r.draw_frame(cam, nullptr);
        }
        const auto b = ins();
        const auto end = Clock::now();
        const auto endCPU = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        active = false;
        if (c.draws != calls.draws * (reps + 1))
            std::abort();
        std::cout << tick << ',' << calls.draws << ',' << calls.vp << ',' << calls.fp << ',' << calls.tex
                  << ',' << calls.vbuf << ',' << calls.fbuf << ',' << calls.uniforms << ',' << calls.stream
                  << ',' << calls.cull << ',' << r.opaque_order_.size() << ',' << r.masked_order_.size()
                  << ',' << r.blended_order_.size() << ',' << first << ',' << allocations << ','
                  << (b.instructions - a.instructions) / reps << ','
                  << std::chrono::duration_cast<std::chrono::nanoseconds>(end - t).count() / reps << ','
                  << (b.cycles - a.cycles) / reps << ',' << (endCPU - cpu) / reps << '\n';
    }
    return trace && cameras.eof() && c.draws > 0 ? 0 : 4;
}
