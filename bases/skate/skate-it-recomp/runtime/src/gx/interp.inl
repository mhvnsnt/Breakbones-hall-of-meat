// Frame blending (included by render_gl.cpp, inside its anonymous namespace).
//
// The game simulates and draws gameplay at a fixed 60 frames a second. To show
// more, each game frame is recorded as a list of draws and EFB copies. When
// the next one is complete, every draw is matched with its counterpart in the
// previous frame, and the frame is drawn again for points in time between the
// two with blended matrices (camera, objects, shadow projection) and blended
// vertices (the skater is skinned by the CPU, in world space). This happens
// entirely on the render thread and never changes the simulation.
//
// Shown frames follow a steady clock and are put on screen by the output
// thread (output.inl). Every game frame carries the number of its simulation
// step (kStepReg), so a frame's place in time comes from the game's own clock,
// not from when it happened to be finished.
namespace blend {

using vtxload::HostVertex;
using shadergen::UniformData;

std::atomic<double> g_rate{0};  // frames a second to show (0 = off)

constexpr uint8_t kDrawBp[] = {0x00, 0x40, 0x41, 0x43, 0x59, 0x20, 0x21};
constexpr uint32_t kDrawXf[] = {0x101A, 0x101B, 0x101D, 0x101E};
constexpr uint8_t kCopyBp[] = {0x40, 0x41, 0x43, 0x49, 0x4A, 0x4B, 0x4F, 0x50, 0x51};
constexpr int kNumDrawBp = sizeof(kDrawBp), kNumCopyBp = sizeof(kCopyBp);
constexpr int kSamples = 6;                 // vertex positions compared between frames
constexpr uint32_t kMaxSkinned = 20000;     // vertices of a draw kept for blending
constexpr float kMaxMove = 1.5f;            // metres an object may move per frame

struct Op {
    bool copy = false;
    uint32_t ctrl = 0;       // copy: BP 0x52
    uint32_t regs[12] = {};  // kDrawBp + kDrawXf, or kCopyBp
    uint64_t key = 0;
    GLuint prog = 0, tex[8] = {};
    uint32_t copy_addr[8] = {};  // texture is the EFB copy at this address
    uint64_t samp[8] = {};
    uint32_t used = 0, prim = 0, count = 0;
    GLint first = 0;
    size_t ubo = 0;
    int uni = 0, row = 0;  // uniform block; position matrix row of the first vertex
    bool persp = false, nrm = false;
    bool geo = false;      // vertices are in the geometry cache
    uint32_t pos_mtx = 0;  // texture matrices (bit = (row - 30) / 3) applied to positions
    int shadow_ref = -1;   // CAMERA: matched draw with the same position texture matrices
    int verts = -1;        // offset of the vertex copy, if kept
    float s[kSamples][3] = {};
    // Match in the previous frame.
    enum Mode { AS_IS, CAMERA, MATCHED } mode = AS_IS;
    int prev = -1;
    bool skin = false;     // blend vertices
    bool wheels = false;   // four spinning wheels: blend their positions only
    float hub[4][2][3];    // their centers: previous, current
};

struct Frame {
    std::vector<Op> ops;
    std::vector<UniformData> unis;
    std::vector<HostVertex> verts;
    bool valid = false, has_view = false;
    float view[3][4] = {}, proj[4] = {};
    void clear() {
        ops.clear();
        unis.clear();
        verts.clear();
        valid = has_view = false;
    }
};
Frame g_cur, g_prev;
bool g_recording = false;
uint64_t g_uni_serial = 0;       // counts uniform uploads (draw)
size_t g_uni_off = 0;            // offset of the last upload
uint64_t g_rec_serial = ~0ull;   // upload last recorded
uint64_t g_begin_written = 0;    // vertex stream position at the frame start
uint64_t g_begin_ns = 0;
std::unordered_map<uint64_t, uint8_t> g_still;  // draws whose vertices don't change: frames seen unchanged

uint64_t g_done_ns = 0, g_last_slot = 0;
double g_replay_ns = 2e6, g_parse_ns = 6e6;
uint64_t g_blended = 0, g_cuts = 0;

// The simulation step and step rate of a game frame, written into its command
// stream by the game thread (an unused BP register): step | rate << 16.
constexpr uint8_t kStepReg = 0x5A;

// Timeline: when the frame of step `g_step` was expected to be finished. The
// movement from the previous frame to it is shown from then (plus the delay)
// until the next one is expected.
double g_sched = 0;
uint32_t g_step = 0;
double g_step_ns = 1e9 / 60;     // real time per step (longer in slow motion)
double g_span = 1e9 / 60;        // real time until the next frame is expected
double g_delay = 6e6;            // safety: frames are shown this much later
double g_errs[8] = {};           // recent arrival times against the timeline
uint32_t g_err_n = 0;
uint64_t g_repeats = 0, g_doubles = 0;
float g_move_scale = 1;          // steps between the two frames

// How many frames a second to show. Fewer than asked for only while frames are
// really finished too late to be shown on time (measured by the output thread),
// not because the GPU looks slow: it lowers its clock when it has little to do,
// and showing fewer frames would keep it there.
struct Load {
    double rate = 0;          // current target, 0 = everything asked for
    uint64_t since = 0;       // last change
    double wait_s = 1;        // before trying more again
    uint32_t seen = 0;        // finished frames looked at
    uint64_t bad_since = 0;
} g_load;
// The most they may be delayed to even out late ones (longer once only the
// game's own frames are shown: another program needs the GPU).
double max_delay() { return g_load.rate > 0 && g_load.rate < 61 ? 18e6 : 11e6; }

// GPU time of game frames and blended frames (timer queries, read back when
// ready, so measuring never waits), for the log.
struct GpuTimer {
    static constexpr int N = 32;
    GLuint q[N] = {};
    bool pending[N] = {};
    int next = 0;
    bool open = false;
    double ns = 0;  // average
    void begin() {
        if (open) return;
        if (!q[0]) glGenQueries(N, q);
        if (pending[next]) return;  // GPU far behind: skip this one
        glBeginQuery(GL_TIME_ELAPSED, q[next]);
        open = true;
    }
    void end() {
        if (!open) return;
        glEndQuery(GL_TIME_ELAPSED);
        open = false;
        pending[next] = true;
        next = (next + 1) % N;
    }
    void collect() {
        for (int i = 0; i < N; i++) {
            if (!pending[i]) continue;
            GLuint ready = 0, v = 0;
            glGetQueryObjectuiv(q[i], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!ready) continue;
            glGetQueryObjectuiv(q[i], GL_QUERY_RESULT, &v);
            pending[i] = false;
            ns = ns == 0 ? (double)v : ns + ((double)v - ns) * 0.1;
        }
    }
    int waiting() const {
        int n = 0;
        for (bool p : pending) n += p;
        return n;
    }
};
GpuTimer g_gpu_main, g_gpu_blend;
bool wanted() { return g_rate.load(std::memory_order_relaxed) > 0 && gx::threaded() && output::threaded(); }
bool active() { return wanted() && g_done_ns && SDL_GetTicksNS() - g_done_ns < 150000000ull; }

// ---- recording ----
void begin_if_needed() {
    if (!g_cur.ops.empty()) return;
    g_recording = wanted() && g_cap == CAP_OFF;
    g_begin_written = g_vstream.written;
    g_begin_ns = SDL_GetTicksNS();
    g_rec_serial = ~0ull;
    if (g_recording) g_gpu_main.begin();
}

void record_draw(GLuint prog, uint32_t prim, uint32_t count, GLint first, uint32_t used, bool nrm, const GeoEntry* geo,
                 const shadergen::VSKey& vs) {
    begin_if_needed();
    if (!g_recording) return;
    Op op;
    for (int i = 0; i < kNumDrawBp; i++) op.regs[i] = bp(kDrawBp[i]);
    for (int i = 0; i < 4; i++) op.regs[kNumDrawBp + i] = xf(kDrawXf[i]);
    op.prog = prog;
    op.prim = prim;
    op.count = count;
    op.first = first;
    op.used = used;
    op.nrm = nrm;
    op.geo = geo != nullptr;
    for (uint32_t i = 0; i < vs.num_texgens; i++) {
        if ((vs.texgen[i] >> 4 & 7) || (vs.texgen[i] >> 7 & 31)) continue;  // not a plain transform of the position
        int r = (int)(i < 4 ? gx::state.cp[0x30] >> (6 + 6 * i) : gx::state.cp[0x40] >> (6 * (i - 4))) & 63;
        if (r >= 30 && r < 60) op.pos_mtx |= 1u << ((r - 30) / 3);
    }
    op.persp = !(xf(0x1026) & 1);
    op.row = std::min<int>(geo ? geo->row : g_verts[0].mtx[0], 60);
    uint64_t h = (uint64_t)prog << 40 ^ (uint64_t)count << 8 ^ prim << 4 ^ (op.persp ? 1 : 0);
    for (int m = 0; m < 8; m++) {
        if (!(used & (1u << m))) continue;
        op.tex[m] = g_gl.tex[m];
        if (g_gl.tex[m] == g_map_tex[m]) {  // (not replaced by a button prompt)
            op.samp[m] = g_map_samp[m];
            op.copy_addr[m] = g_map_copy[m];
        }
        h = (h ^ (op.copy_addr[m] ? op.copy_addr[m] : op.tex[m]) ^ (uint64_t)m << 56) * 0x100000001B3ull;
        h ^= h >> 31;
    }
    op.key = h;
    if (g_rec_serial != g_uni_serial || g_cur.unis.empty()) {
        g_cur.unis.push_back(g_uni);
        g_rec_serial = g_uni_serial;
    }
    op.uni = (int)g_cur.unis.size() - 1;
    op.ubo = g_uni_off;
    if (geo) memcpy(op.s, geo->sample, sizeof(op.s));
    else for (int i = 0; i < kSamples; i++) memcpy(op.s[i], g_verts[(size_t)i * (count - 1) / (kSamples - 1)].pos, 12);
    if (!geo && nrm && count >= 24 && count <= kMaxSkinned) {
        auto it = g_still.find(h);
        if (it == g_still.end() || it->second < 3) {
            op.verts = (int)g_cur.verts.size();
            g_cur.verts.insert(g_cur.verts.end(), g_verts.begin(), g_verts.end());
        }
    }
    g_cur.ops.push_back(op);
}

// ---- matching ----
void xform(const float (*m)[4], const float* p, float* o) {
    for (int r = 0; r < 3; r++) o[r] = m[r][0] * p[0] + m[r][1] * p[1] + m[r][2] * p[2] + m[r][3];
}
// a * inverse(b) for rigid transforms.
void rel(const float (*a)[4], const float (*b)[4], float (*o)[4]) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) o[r][c] = a[r][0] * b[c][0] + a[r][1] * b[c][1] + a[r][2] * b[c][2];
    for (int r = 0; r < 3; r++) o[r][3] = a[r][3] - (o[r][0] * b[0][3] + o[r][1] * b[1][3] + o[r][2] * b[2][3]);
}
float dist(const float* a, const float* b) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// The view matrix: levels are drawn in world space, so it is the position
// matrix of the biggest perspective draw.
void find_view(Frame& f) {
    const Op* best = nullptr;
    for (const Op& op : f.ops)
        if (!op.copy && op.persp && !op.nrm && (!best || op.count > best->count)) best = &op;
    if (!best || best->count < 300) return;
    memcpy(f.proj, f.unis[(size_t)best->uni].proj[0], sizeof(f.proj));
    memcpy(f.view, f.unis[(size_t)best->uni].xf_mtx[best->row], sizeof(f.view));
    for (int r = 0; r < 3; r++) {
        float l = f.view[r][0] * f.view[r][0] + f.view[r][1] * f.view[r][1] + f.view[r][2] * f.view[r][2];
        if (!(l > 0.98f && l < 1.02f)) return;
    }
    f.has_view = true;
}

// The board's wheels are one draw of four separate pieces, each a few
// centimeters wide. They turn up to once per frame: blending their vertices
// straight from one frame to the next would shrink them to a point halfway.
std::unordered_map<uint64_t, std::vector<uint8_t>> g_wheel_of;  // draw key -> wheel of each vertex, empty = no wheels

// Splits a triangle list into connected pieces; empty unless there are four of equal size.
std::vector<uint8_t> split_wheels(const HostVertex* v, uint32_t count) {
    std::vector<uint32_t> up(count);
    for (uint32_t i = 0; i < count; i++) up[i] = i;
    auto root = [&](uint32_t i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    };
    std::unordered_map<uint64_t, uint32_t> at;
    for (uint32_t i = 0; i < count; i++) {
        auto [it, fresh] = at.try_emplace(hash_bytes((const uint8_t*)v[i].pos, 12), i);
        if (!fresh) up[root(i)] = root(it->second);
        if (i % 3) up[root(i)] = root(i - 1);
    }
    std::vector<uint8_t> out(count);
    std::vector<uint32_t> roots;
    uint32_t size[4] = {};
    for (uint32_t i = 0; i < count; i++) {
        uint32_t r = root(i);
        size_t n = (size_t)(std::find(roots.begin(), roots.end(), r) - roots.begin());
        if (n == roots.size()) roots.push_back(r);
        if (n >= 4) return {};
        out[i] = (uint8_t)n;
        size[n]++;
    }
    for (uint32_t z : size)
        if (z != count / 4) return {};
    return out;
}

bool find_wheels(Op& op, const Op& p) {
    if (op.prim != 2 || op.count % 12 || op.count < 192 || op.count > 6000) return false;
    const HostVertex* now = &g_cur.verts[(size_t)op.verts];
    auto [it, fresh] = g_wheel_of.try_emplace(op.key);
    if (fresh) it->second = split_wheels(now, op.count);
    const std::vector<uint8_t>& wheel = it->second;
    if (wheel.empty()) return false;
    for (int k = 0; k < 2; k++) {
        const HostVertex* v = k ? now : &g_prev.verts[(size_t)p.verts];
        float lo[4][3], hi[4][3];
        double sum[4][3] = {};
        for (auto& l : lo) for (float& x : l) x = 1e9f;
        for (auto& h : hi) for (float& x : h) x = -1e9f;
        for (uint32_t i = 0; i < op.count; i++)
            for (int c = 0; c < 3; c++) {
                int w = wheel[i];
                lo[w][c] = std::min(lo[w][c], v[i].pos[c]);
                hi[w][c] = std::max(hi[w][c], v[i].pos[c]);
                sum[w][c] += v[i].pos[c];
            }
        for (int w = 0; w < 4; w++)
            for (int c = 0; c < 3; c++) {
                if (hi[w][c] - lo[w][c] > 0.12f) return false;
                op.hub[w][k][c] = (float)(sum[w][c] / (op.count / 4));
            }
    }
    return true;
}

float g_back[3][4];  // current view space -> previous view space

// Pairs the current frame's draws with the previous frame's. False: nothing to
// blend (first frame, camera cut).
bool match() {
    find_view(g_cur);
    if (!g_prev.valid || !g_prev.has_view || !g_cur.has_view) return false;
    float fwd[3][4];
    rel(g_cur.view, g_prev.view, fwd);
    rel(g_prev.view, g_cur.view, g_back);
    float trace = fwd[0][0] + fwd[1][1] + fwd[2][2], t0[3] = {fwd[0][3], fwd[1][3], fwd[2][3]}, zero[3] = {};
    if (trace < 1.0f + 2.0f * 0.87f || dist(t0, zero) > 4.0f * g_move_scale) {  // over 30 degrees or 4 m
        g_cuts++;
        return false;
    }
    static std::unordered_map<uint64_t, std::vector<int>> by_key;
    for (auto& [k, v] : by_key) v.clear();
    for (size_t i = 0; i < g_prev.ops.size(); i++)
        if (!g_prev.ops[i].copy) by_key[g_prev.ops[i].key].push_back((int)i);
    if (by_key.size() > 20000) by_key.clear();
    if (g_still.size() > 20000) g_still.clear();
    // Parts of a character (drawn with normals) are paired in drawing order when
    // both frames have equally many of a kind: by distance alone, the left and
    // right shoe or the wheels got mixed up at speed.
    static std::unordered_map<uint64_t, std::pair<int, int>> parts;  // key -> count now, next
    parts.clear();
    for (const Op& op : g_cur.ops)
        if (!op.copy && op.nrm) parts[op.key].first++;
    for (Op& op : g_cur.ops) {
        op.mode = Op::AS_IS;
        op.prev = -1;
        op.skin = false;
        op.wheels = false;
        // 2D (HUD, post-processing) is left alone; orthographic draws with
        // normals are the skater in the shadow map.
        if (op.copy || (!op.persp && !op.nrm)) continue;
        // The score display and other tilted HUD parts have their own
        // perspective camera, which doesn't move with the world's.
        if (op.persp) {
            const float* pr = g_cur.unis[(size_t)op.uni].proj[0];
            if (std::fabs(pr[0] - g_cur.proj[0]) > 1e-3f || std::fabs(pr[2] - g_cur.proj[2]) > 1e-3f) continue;
        }
        float now_v[3], best_d = kMaxMove * g_move_scale;
        xform(&g_cur.unis[(size_t)op.uni].xf_mtx[op.row], op.s[0], now_v);
        int best = -1;
        auto it = by_key.find(op.key);
        bool in_order = false;
        if (it != by_key.end() && op.nrm) {
            auto& part = parts[op.key];
            in_order = part.first == (int)it->second.size();
            if (in_order) best = part.second++;
        }
        if (in_order) {
            const Op& p = g_prev.ops[(size_t)it->second[(size_t)best]];
            float moved = 0;
            for (int i = 0; i < kSamples; i++) moved = std::max(moved, dist(op.s[i], p.s[i]));
            if (moved > kMaxMove) best = -1;
        } else if (it != by_key.end()) {
            for (size_t n = 0; n < it->second.size(); n++) {
                int pi = it->second[n];
                if (pi < 0) continue;
                const Op& p = g_prev.ops[(size_t)pi];
                float d;
                if (op.persp) {
                    float pv[3], pn[3];
                    xform(&g_prev.unis[(size_t)p.uni].xf_mtx[p.row], p.s[0], pv);
                    xform(fwd, pv, pn);
                    d = dist(now_v, pn);
                } else {
                    d = dist(op.s[0], p.s[0]);
                }
                if (d < best_d) {
                    best_d = d;
                    best = (int)n;
                    if (d < 1e-4f) break;
                }
            }
        }
        if (best < 0) {
            if (op.persp) op.mode = Op::CAMERA;  // new or moved too far: treat as standing still in the world
            continue;
        }
        op.prev = it->second[(size_t)best];
        it->second[(size_t)best] = -1;
        op.mode = Op::MATCHED;
        const Op& p = g_prev.ops[(size_t)op.prev];
        if (!op.nrm) continue;
        float moved = 0;
        for (int i = 0; i < kSamples; i++) moved = std::max(moved, dist(op.s[i], p.s[i]));
        uint8_t& still = g_still[op.key];
        if (moved < 1e-6f) {
            if (still < 3) still++;
        } else {
            still = 0;
            op.skin = op.verts >= 0 && p.verts >= 0 && moved < kMaxMove * g_move_scale;
            if (op.skin) op.wheels = find_wheels(op, p);
        }
    }
    int ref = -1;
    for (size_t i = 0; i < g_cur.ops.size() && ref < 0; i++)
        if (g_cur.ops[i].mode == Op::MATCHED && g_cur.ops[i].persp && g_cur.ops[i].pos_mtx) ref = (int)i;
    if (ref < 0) return true;
    const Op& r = g_cur.ops[(size_t)ref];
    for (Op& op : g_cur.ops) {
        if (op.copy || op.mode != Op::CAMERA || !op.pos_mtx || (op.pos_mtx & ~r.pos_mtx)) continue;
        bool same = true;
        for (int m = 0; m < 10 && same; m++)
            if (op.pos_mtx & (1u << m))
                same = !memcmp(g_cur.unis[(size_t)op.uni].xf_mtx[30 + m * 3], g_cur.unis[(size_t)r.uni].xf_mtx[30 + m * 3], 48);
        if (same) op.shadow_ref = ref;
    }
    return true;
}

// ---- replay ----
template <size_t N>
void lerp_rows(float (*o)[4], const float (*p)[4], float a, float limit) {
    for (size_t r = 0; r < N; r++) {
        if (limit > 0 && std::fabs(o[r][3] - p[r][3]) > limit) continue;  // e.g. a scrolling texture wrapping around
        for (int c = 0; c < 4; c++) o[r][c] = p[r][c] + (o[r][c] - p[r][c]) * a;
    }
}

// Texture matrices (rows 30-59, three each). Those applied to positions (the
// skater's shadow looked up on the ground) are in world units and always
// blended. The others may be scrolling textures that wrap around: a jump is
// left alone.
void blend_tex_matrices(UniformData& o, const UniformData& p, uint32_t pos_mtx, bool only_pos, float a) {
    for (int m = 0; m < 10; m++) {
        bool pos = pos_mtx & (1u << m);
        if (only_pos && !pos) continue;
        lerp_rows<3>(o.xf_mtx + 30 + m * 3, p.xf_mtx + 30 + m * 3, a, pos ? 0.0f : 0.5f);
    }
}

void blend_uniforms(UniformData& o, const Op& op, float a) {
    o = g_cur.unis[(size_t)op.uni];
    if (op.mode == Op::MATCHED) {
        const UniformData& p = g_prev.unis[(size_t)g_prev.ops[(size_t)op.prev].uni];
        lerp_rows<30>(o.xf_mtx, p.xf_mtx, a, 0);
        blend_tex_matrices(o, p, op.pos_mtx, false, a);
        lerp_rows<32>(o.xf_nrm, p.xf_nrm, a, 0);
        lerp_rows<64>(o.xf_post, p.xf_post, a, 0.5f);
        lerp_rows<8>(o.light_pos, p.light_pos, a, 0);
        lerp_rows<8>(o.light_dir, p.light_dir, a, 0);
        for (int i = 0; i < 4; i++) o.proj[0][i] = p.proj[0][i] + (o.proj[0][i] - p.proj[0][i]) * a;
        return;
    }
    // Standing still in the world: only the camera moved - and the skater's
    // shadow on it. Its previous matrix is that of another draw with the same
    // current one.
    if (op.shadow_ref >= 0) {
        const Op& ref = g_cur.ops[(size_t)op.shadow_ref];
        blend_tex_matrices(o, g_prev.unis[(size_t)g_prev.ops[(size_t)ref.prev].uni], op.pos_mtx, true, a);
    }
    for (int m = 0; m < 30; m += 3) {
        float now[3][4];
        memcpy(now, o.xf_mtx[m], sizeof(now));
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) {
                float before = g_back[r][0] * now[0][c] + g_back[r][1] * now[1][c] + g_back[r][2] * now[2][c] +
                               (c == 3 ? g_back[r][3] : 0.0f);
                o.xf_mtx[m + r][c] = before + (now[r][c] - before) * a;
            }
    }
}

// Draws the current frame again as of `a` (0 = previous, 1 = current frame).
void replay(float a, CopyTex& out) {
    cpu::ScopedTime st(cpu::T_REPLAY);
    uint32_t saved_bp[256], saved_xf[4];
    memcpy(saved_bp, gx::state.bp, sizeof(saved_bp));
    for (int i = 0; i < 4; i++) saved_xf[i] = xf(kDrawXf[i]);
    static std::vector<HostVertex> tmp;
    static UniformData u;
    invalidate_gl_cache();
    int last_uni = -1, last_prev = -1, last_ref = -1;
    uint32_t last_pos = 0;
    Op::Mode last_mode = Op::AS_IS;
    size_t blended_off = 0;
    size_t bound = ~(size_t)0;
    for (const Op& op : g_cur.ops) {
        if (op.copy) {
            for (int i = 0; i < kNumCopyBp; i++) gx::state.bp[kCopyBp[i]] = op.regs[i];
            g_xfb_override = &out;
            efb_copy(op.ctrl);
            g_xfb_override = nullptr;
            continue;
        }
        for (int i = 0; i < kNumDrawBp; i++) gx::state.bp[kDrawBp[i]] = op.regs[i];
        for (int i = 0; i < 4; i++) gx::state.xf[kDrawXf[i]] = op.regs[kNumDrawBp + i];
        if (g_gl.fbo != g_efb.fbo) {
            glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
            g_gl.fbo = g_efb.fbo;
        }
        if (g_gl.prog != op.prog) {
            glUseProgram(op.prog);
            g_gl.prog = op.prog;
        }
        size_t off = op.ubo;
        if (op.mode != Op::AS_IS) {
            int pu = op.mode == Op::MATCHED ? g_prev.ops[(size_t)op.prev].uni : -1;
            if (op.uni != last_uni || pu != last_prev || op.mode != last_mode || op.pos_mtx != last_pos || op.shadow_ref != last_ref) {
                blend_uniforms(u, op, a);
                blended_off = g_ustream.put(&u, sizeof(u), (size_t)g_ubo_align);
                last_uni = op.uni;
                last_pos = op.pos_mtx;
                last_ref = op.shadow_ref;
                last_prev = pu;
                last_mode = op.mode;
            }
            off = blended_off;
        }
        if (off != bound) {
            glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_ustream.buf, (GLintptr)off, sizeof(UniformData));
            bound = off;
        }
        for (int m = 0; m < 8; m++) {
            if (!(op.used & (1u << m))) continue;
            GLuint tex = op.tex[m];
            if (op.copy_addr[m]) {
                auto it = g_tex_copies.find(op.copy_addr[m]);
                if (it != g_tex_copies.end()) tex = it->second.tex;
            }
            bind_unit_tex(m, tex);
            if (op.samp[m] && g_tex_params[tex] != op.samp[m]) {
                if (g_gl.active != m) {
                    glActiveTexture(GL_TEXTURE0 + (GLenum)m);
                    g_gl.active = m;
                }
                apply_sampler(tex, op.samp[m]);
            }
        }
        apply_scissor_viewport();
        apply_pipeline_state();
        bind_vao(op.geo ? g_geo_vao : g_vao);
        GLint first = op.first;
        if (op.skin) {
            const HostVertex* v1 = &g_cur.verts[(size_t)op.verts];
            const HostVertex* v0 = &g_prev.verts[(size_t)g_prev.ops[(size_t)op.prev].verts];
            tmp.assign(v1, v1 + op.count);
            const uint8_t* wheel = op.wheels ? g_wheel_of[op.key].data() : nullptr;
            for (uint32_t i = 0; op.wheels && i < op.count; i++) {
                const float(*hub)[3] = op.hub[wheel[i]];
                for (int k = 0; k < 3; k++) tmp[i].pos[k] += (hub[0][k] - hub[1][k]) * (1.0f - a);
            }
            for (uint32_t i = 0; !op.wheels && i < op.count; i++) {
                float* o = tmp[i].pos;  // pos, nrm, binrm, tangent are contiguous
                const float* p = v0[i].pos;
                for (int k = 0; k < 12; k++) o[k] = p[k] + (o[k] - p[k]) * a;
            }
            first = (GLint)(g_vstream.put(tmp.data(), op.count * sizeof(HostVertex), sizeof(HostVertex)) / sizeof(HostVertex));
        }
        draw_range(op.prim, first, op.count);
    }
    memcpy(gx::state.bp, saved_bp, sizeof(saved_bp));
    for (int i = 0; i < 4; i++) gx::state.xf[kDrawXf[i]] = saved_xf[i];
    invalidate_gl_cache();
    g_uni_dirty = true;  // another uniform range is bound now
}

// SKATEIT_LOG_SKATER=file: the skater in every frame shown: time, position (of
// the biggest part), whether that part was blended, and how many parts moved
// without being blended (they would visibly jump).
void log_skater(double at_ns, float a) {
    static FILE* f = getenv("SKATEIT_LOG_SKATER") ? fopen(getenv("SKATEIT_LOG_SKATER"), "w") : nullptr;
    if (!f) return;
    const Op* big = nullptr;
    int jumps = 0, lost = 0;
    uint32_t worst = 0;
    for (const Op& op : g_cur.ops) {
        if (op.copy || !op.nrm || !op.persp || op.geo) continue;
        if (!big || op.count > big->count) big = &op;
        static bool told = false;
        if (op.wheels && !told) { told = true; LOG_INFO("render: wheels found (%u vertices)", op.count); }
        if (op.prev < 0) { lost++; worst = op.count; continue; }
        float moved = 0;
        for (int i = 0; i < kSamples; i++) moved = std::max(moved, dist(op.s[i], g_prev.ops[(size_t)op.prev].s[i]));
        if (moved > 0.002f && !op.skin) { jumps++; worst = op.count; }
    }
    if (!big) return;
    float pos[3];
    bool blended = big->skin && a < 0.98f;
    for (int c = 0; c < 3; c++) {
        float now = big->s[2][c], was = big->prev >= 0 ? g_prev.ops[(size_t)big->prev].s[2][c] : now;
        pos[c] = blended ? was + (now - was) * a : now;
    }
    fprintf(f, "%.6f %.4f %.4f %.4f %d %d %d %u %.3f %llu\n", at_ns / 1e9, pos[0], pos[1], pos[2], blended, jumps, lost, worst, a,
            (unsigned long long)sim_step());
}

// ---- a game frame is complete ----

// Follows the timeline with a finished frame. Returns the number of simulation
// steps since the previous one.
int advance_timeline(uint64_t t) {
    uint32_t mark = bp(kStepReg), step = mark & 0xFFFF, rate = (mark >> 16) & 0xFF;
    double step_ns = rate >= 5 && rate <= 60 ? 1e9 / rate : 1e9 / 60;
    int delta = (int)((step - g_step) & 0xFFFF);
    double before = g_step_ns;  // (the rate in force since the previous frame)
    g_step = step;
    g_step_ns = step_ns;
    static int last_delta = 1;
    int next_delta = delta == last_delta ? std::max(1, delta) : 1;
    last_delta = delta;
    g_span = next_delta * step_ns;
    if (!g_done_ns || delta > 12 || t - g_done_ns > 250000000ull) {  // (re)start
        g_sched = (double)t;
        g_err_n = 0;
        g_span = step_ns;
        return 1;
    }
    if (delta == 0) g_repeats++;
    if (delta > 1) g_doubles++;
    g_sched += delta * before;
    double err = (double)t - g_sched;
    g_errs[g_err_n++ % 8] = err;
    g_sched += std::clamp(err * 0.03, -0.3e6, 0.3e6);
    if (g_err_n >= 8) {
        // Steps were lost (a long stall): the timeline would stay behind.
        double lo = *std::min_element(g_errs, g_errs + 8), hi = *std::max_element(g_errs, g_errs + 8);
        double shift = lo > 0.5 * step_ns ? lo : hi < -0.5 * step_ns ? hi : 0;
        if (shift != 0) {
            g_sched += shift;
            g_err_n = 0;
        }
    }
    return delta;
}

// Delay and number of frames from how recent frames did.
void control_load(uint64_t t, double full) {
    int32_t v[output::kNeeds];
    uint32_t n = output::g_need_n.load(std::memory_order_acquire);
    int have = (int)std::min<uint32_t>(n, output::kNeeds);
    if (have >= 16) {
        for (int i = 0; i < have; i++) v[i] = output::g_need_us[(n - 1 - (uint32_t)i) % output::kNeeds].load(std::memory_order_relaxed);
        int late = 0, recent = std::min(have, 24);
        for (int i = 0; i < recent; i++) late += v[i] * 1e3 > max_delay();
        bool bad = late * 3 > recent;
        int k = have * 98 / 100;
        std::nth_element(v, v + k, v + have);
        double want = std::clamp(v[k] * 1e3 + 1e6, 1e6, max_delay());
        g_delay += std::clamp(want - g_delay, -0.02e6, 0.4e6);

        double secs = (double)(t - g_load.since) / 1e9;
        if (!bad) g_load.bad_since = 0;
        else if (!g_load.bad_since) g_load.bad_since = t;
        double cur = g_load.rate > 0 ? std::min(g_load.rate, full) : full;
        if (bad && t - g_load.bad_since > 200000000ull && secs > 0.4 && cur > 61) {
            // Too much: one level down (multiples of 60).
            if (secs < 3) g_load.wait_s = std::min(g_load.wait_s * 2, 40.0);
            g_load.rate = std::max(60.0, (std::ceil(cur / 60 - 0.01) - 1) * 60);
            g_load.since = t;
            g_load.bad_since = 0;
            LOG_DBG("render: showing %.0f frames a second, the PC is busy", g_load.rate);
        } else if (!bad && g_load.rate > 0 && secs > g_load.wait_s && v[k] * 1e3 < 0.5 * max_delay()) {  // time to spare
            g_load.rate += 60;
            if (g_load.rate >= full - 0.5) g_load.rate = 0;
            g_load.since = t;
            LOG_DBG("render: showing %.0f frames a second again", g_load.rate > 0 ? g_load.rate : full);
        } else if (g_load.rate == 0 && secs > 10) {
            g_load.wait_s = 1;
        }
    }
}

// Shows the game's own picture. The texture changes places with one of the
// pool, as the game may draw into this frame buffer again before it is shown.
void show_real(CopyTex* real, double at, double content) {
    CopyTex* c = output::acquire();
    if (!c) return;
    std::swap(c->tex, real->tex);
    std::swap(c->fbo, real->fbo);
    std::swap(c->w, real->w);
    std::swap(c->h, real->h);
    std::swap(c->pw, real->pw);
    std::swap(c->ph, real->ph);
    output::queue(c, (uint64_t)at, (uint64_t)(at - g_delay), content);
}

void end_frame(CopyTex* real) {
    uint64_t t = SDL_GetTicksNS();
    g_gpu_main.collect();
    g_gpu_blend.collect();
    int delta = advance_timeline(t);
    g_move_scale = (float)std::max(1, delta);
    bool ok = match();
    g_cur.valid = true;
    g_done_ns = t;
    g_parse_ns += ((double)(t - g_begin_ns) - g_parse_ns) * 0.1;
    if (delta == 0) return;  // the same moment again

    double full = std::max(1.0, g_rate.load(std::memory_order_relaxed));
    control_load(t, full);
    // The previous frame's state is shown at `start`, this one's at `end`.
    double span = g_span, start = g_sched + g_delay, end = start + span;
    double period = 1e9 / full, step1 = (double)g_step;
    bool enough_room = g_vstream.written - g_begin_written < g_vstream.size / 3;
    if (!ok || !enough_room) {
        g_last_slot = (uint64_t)end;
        log_blend_camera(end, g_cur.view, g_cur.view, 1.0f);
        log_skater(end, 1.0f);
        show_real(real, end, step1);
        return;
    }
    // Times to show in this interval: the steady clock's, or evenly spaced ones
    // when fewer are shown.
    double times[24];
    int n = 0, most = std::clamp(output::free_count() - 2, 1, 14);
    double next = (double)g_last_slot + period;
    if (next < start - 0.5 * period || next > end + period) next = start + period;
    for (; next <= end + 0.02 * period && n < 24; next += period) times[n++] = next;
    // A whole number of frames per step (e.g. 180 fps): stay in step with the
    // game's frames, the last one is then its own picture.
    double whole = std::round(span / period);
    if (whole >= 1 && std::fabs(span / period - whole) < 0.02 * whole) {
        n = std::min((int)whole, 24);
        for (int i = 0; i < n; i++) times[i] = start + span * (i + 1) / n;
    }
    int limit = g_load.rate > 0 ? std::max(1, (int)(g_load.rate * span / 1e9 + 0.05)) : 24;
    limit = std::min(limit, most);
    if (n > limit) {
        n = limit;
        for (int i = 0; i < n; i++) times[i] = start + span * (i + 1) / n;
    }
    for (int i = 0; i < n; i++) {
        float a = (float)std::clamp((times[i] - start) / span, 0.0, 1.0);
        double content = step1 - delta * (1.0 - a);
        g_last_slot = (uint64_t)times[i];
        log_blend_camera(times[i], g_prev.view, g_cur.view, a);
        log_skater(times[i], a);
        if (a >= 0.98f) {
            show_real(real, times[i], content);
            break;
        }
        CopyTex* out = output::acquire();
        if (!out) break;
        if (g_vstream.written - g_begin_written > g_vstream.size * 6 / 10) {
            output::release(out);
            break;
        }
        uint64_t r0 = SDL_GetTicksNS();
        g_gpu_blend.begin();
        replay(a, *out);
        g_gpu_blend.end();
        g_replay_ns += ((double)(SDL_GetTicksNS() - r0) - g_replay_ns) * 0.05;
        g_blended++;
        output::queue(out, (uint64_t)times[i], (uint64_t)(times[i] - g_delay), content);
    }
}

void record_copy(uint32_t ctrl) {
    begin_if_needed();
    bool to_xfb = ctrl & (1u << 14);
    if (g_recording) {
        Op op;
        op.copy = true;
        op.ctrl = ctrl;
        for (int i = 0; i < kNumCopyBp; i++) op.regs[i] = bp(kCopyBp[i]);
        g_cur.ops.push_back(op);
    }
    if (!to_xfb) return;
    g_gpu_main.end();
    if (g_recording && wanted()) {
        CopyTex* real = &g_xfb_copies[g_last_xfb];
        end_frame(real);
        g_presented_serial = real->serial;
        g_frame++;
        std::swap(g_prev, g_cur);
    } else {
        g_prev.clear();
        g_done_ns = 0;
    }
    g_cur.clear();
}

}  // namespace blend
