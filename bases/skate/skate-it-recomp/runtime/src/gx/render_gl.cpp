// Native OpenGL 3.3 renderer for the GX command stream.
//
// GX state decoded by the command processor (gx::state) is translated into
// GL state and generated shaders per draw. The EFB is an off-screen
// framebuffer at a configurable multiple of 640x528, stored top row first
// like EFB memory. EFB copies become GL textures that later texture binds at
// the same address pick up; display (XFB) copies are presented on VI retrace.

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <string>
#include <unordered_map>
#include <vector>

#include "../config.h"
#include "../cpu.h"
#include "../hw/hw.h"
#include "../overlay.h"
#include "../input.h"
#include "../log.h"
#include "../memory.h"
#include "gl.h"
#include "gx.h"
#include "render.h"
#include "prompts.h"
#include "shadergen.h"
#include "texdecode.h"
#include "vtxload.h"

namespace host_input {
void handle_event(const SDL_Event& e);
void update(SDL_Window* win);
void init();
}  // namespace host_input

namespace app_icon {
void set_metadata();
void apply(SDL_Window* window);
}
namespace audio {
extern std::atomic<uint64_t> g_underruns, g_blocks;
extern uint64_t g_late_blocks, g_max_late_us, g_stale_blocks;
int queue_ms();
}
namespace ax {
extern uint64_t g_frames, g_voices, g_assert_count, g_aux_repeats, g_out_repeats;
}
namespace cpu {
extern std::atomic<uint64_t> g_idle_ns;
}
extern volatile int g_dump_request;

uint64_t sim_step();  // game_hooks.cpp

namespace profiler {
void snapshot_maps();
}

namespace render {

int g_scale = 2;
bool g_widescreen = true;
std::string g_dump_dir;
std::string g_shader_cache = "shaders.cache";
int g_dump_every = 60;

namespace {

SDL_Window* g_window = nullptr;
SDL_Window* g_render_window = nullptr;  // the render thread's context is current on this one (hidden)
SDL_GLContext g_ctx = nullptr;
bool g_ready = false;
std::atomic<bool> g_efb_dirty{false};  // resolution / MSAA change pending
bool g_dbg_nodepth = getenv("SKATEIT_DEBUG_NODEPTH") != nullptr;
bool g_dbg_flat = getenv("SKATEIT_DEBUG_FLAT") != nullptr;
bool g_dbg_nocull = getenv("SKATEIT_DEBUG_NOCULL") != nullptr;
bool g_has_aniso = false;

constexpr int kEfbW = 640, kEfbH = 528;

// ---------------------------------------------------------------- helpers
float f32(uint32_t v) {
    float f;
    memcpy(&f, &v, 4);
    return f;
}

void rgba8888(uint32_t v, float out[4]) {
    out[0] = ((v >> 24) & 255) / 255.0f;
    out[1] = ((v >> 16) & 255) / 255.0f;
    out[2] = ((v >> 8) & 255) / 255.0f;
    out[3] = (v & 255) / 255.0f;
}

uint64_t hash_bytes(const uint8_t* p, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

// Faster change check for larger blocks (four independent lanes).
uint64_t hash_fast(const uint8_t* p, size_t n) {
    uint64_t h[4] = {n, 0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull};
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t v[4];
        memcpy(v, p + i, 32);
        for (int k = 0; k < 4; k++) {
            h[k] = (h[k] ^ v[k]) * 0x9FB21C651E98DF25ull;
            h[k] ^= h[k] >> 32;
        }
    }
    uint64_t t = hash_bytes(p + i, n - i);
    for (uint64_t x : h) t = (t ^ x) * 0x100000001B3ull, t ^= t >> 29;
    return t;
}

GLuint compile(GLenum type, const std::string& src) {
    GLuint s = glCreateShader(type);
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        LOG_ERR("shader compile failed:\n%s\n--- source ---\n%s", log, src.c_str());
        glDeleteShader(s);
        return 0;
    }
    return s;
}

void bind_gx_attributes(GLuint p) {
    using namespace shadergen;
    glBindAttribLocation(p, A_POS, "a_pos");
    glBindAttribLocation(p, A_NRM, "a_nrm");
    glBindAttribLocation(p, A_BINRM, "a_binrm");
    glBindAttribLocation(p, A_TANGENT, "a_tangent");
    glBindAttribLocation(p, A_COL0, "a_col0");
    glBindAttribLocation(p, A_COL1, "a_col1");
    glBindAttribLocation(p, A_MTX0, "a_mtx0");
    glBindAttribLocation(p, A_MTX1, "a_mtx1");
    glBindAttribLocation(p, A_MTX2, "a_mtx2");
    for (int i = 0; i < 8; i++) glBindAttribLocation(p, A_TEX0 + i, ("a_tex" + std::to_string(i)).c_str());
}

GLuint link(GLuint vs, GLuint fs, bool gx_attribs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    if (gx_attribs) bind_gx_attributes(p);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        LOG_ERR("program link failed: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

// ---------------------------------------------------------------- EFB
struct Efb {
    GLuint fbo = 0, color = 0, depth = 0;  // render target (multisampled if samples > 1)
    GLuint read_fbo = 0, read_color = 0, read_depth = 0;  // single-sample view for copies
    int w = 0, h = 0, samples = 1;
} g_efb;

GLuint make_tex(int w, int h, GLenum ifmt, GLenum fmt, GLenum type, bool linear) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    return t;
}

GLuint fbo_for(GLuint tex) {
    GLuint f;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return f;
}

void invalidate_gl_cache();

void destroy_efb() {
    GLuint tex[4] = {g_efb.color, g_efb.depth, 0, 0};
    int n = 2;
    if (g_efb.samples > 1) { tex[2] = g_efb.read_color; tex[3] = g_efb.read_depth; n = 4; }
    glDeleteTextures(n, tex);
    glDeleteFramebuffers(1, &g_efb.fbo);
    if (g_efb.samples > 1) glDeleteFramebuffers(1, &g_efb.read_fbo);
    g_efb = Efb{};
}

GLuint make_ms_tex(int w, int h, int samples, GLenum ifmt) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, t);
    glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, ifmt, w, h, GL_TRUE);
    return t;
}

void create_efb() {
    g_efb.w = kEfbW * g_scale;
    g_efb.h = kEfbH * g_scale;
    GLint max_samples = 1;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    g_efb.samples = std::max(1, std::min(config::s.msaa, (int)max_samples));
    GLenum target = g_efb.samples > 1 ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
    if (g_efb.samples > 1) {
        g_efb.color = make_ms_tex(g_efb.w, g_efb.h, g_efb.samples, GL_RGBA8);
        g_efb.depth = make_ms_tex(g_efb.w, g_efb.h, g_efb.samples, GL_DEPTH_COMPONENT24);
    } else {
        g_efb.color = make_tex(g_efb.w, g_efb.h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, true);
        g_efb.depth = make_tex(g_efb.w, g_efb.h, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, false);
    }
    glGenFramebuffers(1, &g_efb.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, g_efb.color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, target, g_efb.depth, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) LOG_ERR("render: EFB incomplete");
    glClearColor(0, 0, 0, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (g_efb.samples > 1) {
        g_efb.read_color = make_tex(g_efb.w, g_efb.h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, true);
        g_efb.read_depth = make_tex(g_efb.w, g_efb.h, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, false);
        glGenFramebuffers(1, &g_efb.read_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_efb.read_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_efb.read_color, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_efb.read_depth, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) LOG_ERR("render: EFB resolve incomplete");
    } else {
        g_efb.read_fbo = g_efb.fbo;
        g_efb.read_color = g_efb.color;
        g_efb.read_depth = g_efb.depth;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
    LOG_INFO("render: EFB %dx%d, %dx MSAA", g_efb.w, g_efb.h, g_efb.samples);
    invalidate_gl_cache();
}

// Makes the single-sample EFB view current (resolves MSAA).
void resolve_efb(int x, int y, int w, int h) {
    if (g_efb.samples <= 1) return;
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_efb.read_fbo);
    glBlitFramebuffer(x, y, x + w, y + h, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    invalidate_gl_cache();  // (framebuffer and scissor bindings changed)
}

// ---------------------------------------------------------------- copies
struct CopyTex {
    GLuint tex = 0, fbo = 0;
    int w = 0, h = 0;       // GX texels
    int pw = 0, ph = 0;     // host pixels
    uint64_t serial = 0;
    uint64_t frame = 0;     // XFB copies: g_xfb_count when copied
};
std::unordered_map<uint32_t, CopyTex> g_tex_copies;  // by dest address
std::unordered_map<uint32_t, CopyTex> g_xfb_copies;   // by dest address
uint64_t g_copy_serial = 0;
uint32_t g_last_xfb = 0;
uint64_t g_last_xfb_serial = 0, g_presented_serial = 0;
uint64_t g_xfb_count = 0;  // display copies (game frames)
std::atomic<uint64_t> g_frames_done{0};  // the same, for the game thread

GLuint g_copy_prog = 0;
GLint g_copy_u_rect = -1, g_copy_u_mode = -1, g_copy_u_depth = -1, g_copy_u_quant = -1, g_copy_u_soft = -1, g_copy_u_src = -1;
GLuint g_empty_vao = 0;

const char* kCopyVS = R"(#version 330 core
uniform vec4 u_rect;
out vec2 v_uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    v_uv = u_rect.xy + p * u_rect.zw;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Conversion modes produce the RGBA a texture decode of the copied bytes
// would yield for the matching texture format.
const char* kCopyFS = R"(#version 330 core
uniform sampler2D u_color;
uniform sampler2D u_depth;
uniform int u_mode;
uniform int u_is_depth;
uniform int u_quant;  // target format precision: 0 8-bit, 1 4-bit, 2 RGB565, 3 RGB5A3
in vec2 v_uv;
out vec4 o;
uniform ivec3 u_soft;  // skater shadow map: size of a GX texel in pixels, source size in pixels (0 = off)
uniform ivec2 u_src;   // its position in the EFB, pixels
void main() {
    vec4 c = texture(u_color, v_uv);
    if (u_soft.x > 1) {
        // The game softens the skater's shadow by drawing the map six times,
        // a texel apart. At a higher resolution that left six hard edges side
        // by side. Averaging over one texel around each pixel fills the gaps.
        ivec2 p = ivec2(gl_FragCoord.xy);
        c = vec4(0.0);
        for (int y = 0; y < u_soft.x; y++)
            for (int x = 0; x < u_soft.x; x++)
                c += texelFetch(u_color, u_src + clamp(p + ivec2(x, y) - u_soft.x / 2, ivec2(0), u_soft.yz - 1), 0);
        c /= float(u_soft.x * u_soft.x);
    }
    if (u_is_depth != 0) {
        float z = texture(u_depth, v_uv).r * 16777215.0;
        float hi = floor(z / 65536.0), mid = mod(floor(z / 256.0), 256.0), lo = mod(z, 256.0);
        vec3 b = vec3(hi, mid, lo) / 255.0;
        if (u_mode == 1) o = vec4(b.x);                  // Z8 (high)
        else if (u_mode == 2) o = vec4(b.y);             // Z8M
        else if (u_mode == 3) o = vec4(b.z);             // Z8L
        else if (u_mode == 4) o = vec4(b.yyy, b.x);      // Z16 as IA8
        else if (u_mode == 5) o = vec4(b.zzz, b.y);      // Z16L
        else if (u_mode == 6) o = vec4(b.xxx, b.y);      // Z16 reversed
        else o = vec4(b, 1.0);                           // Z24X8
        return;
    }
    // Intensity (YUV) conversion as the hardware does it: integer
    // coefficients, divided by 256 with .5 rounded up.
    uvec3 raw = uvec3(round(clamp(c.rgb, 0.0, 1.0) * 255.0));
    uint yi = 66u * raw.r + 129u * raw.g + 25u * raw.b + 16u * 256u;
    yi = (yi >> 8) + ((yi >> 7) & 1u);
    float y = float(min(yi, 255u)) / 255.0;
    if (u_mode == 1) o = vec4(y);                // I4/I8
    else if (u_mode == 2) o = vec4(vec3(y), c.a);  // IA4/IA8
    else if (u_mode == 3) o = vec4(c.r);         // R4/R8
    else if (u_mode == 4) o = vec4(c.rrr, c.a);  // RA4/RA8
    else if (u_mode == 5) o = vec4(c.a);         // A8
    else if (u_mode == 6) o = vec4(c.g);         // G8
    else if (u_mode == 7) o = vec4(c.b);         // B8
    else if (u_mode == 8) o = vec4(c.ggg, c.r);  // RG8 read as IA8
    else if (u_mode == 9) o = vec4(c.bbb, c.g);  // GB8 read as IA8
    else if (u_mode == 10) o = vec4(c.rgb, 1.0); // RGB565
    else o = c;                                  // RGB5A3 / RGBA8
    // The copy is stored in the target format: drop the precision it lacks.
    // (Repeated copies, such as the blur passes of the skater's shadow,
    // otherwise drift: the +16 intensity offset kept accumulating and left a
    // faint shadow edge across the ground around the skater.)
    uvec4 q = uvec4(round(clamp(o, 0.0, 1.0) * 255.0));
    // The shadow map keeps smooth steps: only its lowest level, the constant
    // offset, is made exact.
    if (u_quant == 1 && u_soft.x > 1) o = max(vec4(17.0), 17.0 + (o * 255.0 - 31.0) * 1.0625) / 255.0;
    else if (u_quant == 1) o = vec4(q & 0xF0u) / 240.0;
    else if (u_quant == 2) o = vec4(vec3(q.rgb & uvec3(0xF8u, 0xFCu, 0xF8u)) / vec3(248.0, 252.0, 248.0), 1.0);
    else if (u_quant == 3) o = vec4(vec3(q.rgb & 0xF8u) / 248.0, float(q.a & 0xE0u) / 224.0);
}
)";

// ---------------------------------------------------------------- textures
struct TexEntry {
    GLuint tex = 0;
    uint64_t hash = 0, quick = 0;  // content hash; quick change check
    uint64_t checked_frame = ~0ull;
    int levels = 1;
};
std::unordered_map<uint64_t, TexEntry> g_textures;
std::unordered_map<GLuint, uint64_t> g_tex_params;  // last sampler state applied per texture
bool g_uni_dirty = true;  // XF/BP state changed since the last uniform upload
bool g_bp_dirty = true;   // BP-derived part of the uniforms needs recomputing
uint64_t g_frame = 0;
std::vector<uint8_t> g_tmem(1 << 20);
std::vector<uint8_t> g_decode_buf;

// ---------------------------------------------------------------- programs
struct ProgKey {
    shadergen::VSKey vs;
    shadergen::FSKey fs;
    bool operator==(const ProgKey&) const = default;
};
struct ProgKeyHash {
    size_t operator()(const ProgKey& k) const {
        return (size_t)hash_bytes(reinterpret_cast<const uint8_t*>(&k), sizeof(k));
    }
};
GLuint g_ubo = 0, g_vao = 0, g_vbo = 0, g_ibo = 0;
GLuint g_geo_vao = 0, g_geo_buf = 0;  // cached level geometry, in video memory
shadergen::UniformData g_uni;
int32_t g_tev_reg[4][4], g_tev_konst[4][4];

// Decoded vertices of the current draw (not zero-initialized storage).
struct VertBuf {
    std::unique_ptr<vtxload::HostVertex[]> p;
    size_t cap = 0, n = 0;
    void reserve(size_t want) {
        if (want <= cap) return;
        cap = std::max(want, cap * 2);
        p.reset(new vtxload::HostVertex[cap]);
    }
    bool empty() const { return n == 0; }
    vtxload::HostVertex* begin() { return p.get(); }
    vtxload::HostVertex* end() { return p.get() + n; }
    vtxload::HostVertex* data() { return p.get(); }
    vtxload::HostVertex& operator[](size_t i) { return p[i]; }
} g_verts;

// Streaming buffer for per-draw data (vertices, uniform blocks). Draws take
// consecutive ranges of one large buffer instead of re-specifying a buffer
// each time. With ARB_buffer_storage it stays persistently mapped (fenced in
// four segments); otherwise ranges are written with glBufferSubData and the
// buffer is orphaned when it wraps.
struct Stream {
    static constexpr int kSeg = 4;
    GLenum target = 0;
    GLuint buf = 0;
    size_t size = 0, pos = 0;
    uint64_t written = 0;  // total bytes
    int seg = 0;
    uint8_t* map = nullptr;
    GLsync fence[kSeg] = {};

    void init(GLenum t, size_t sz) {
        target = t;
        size = sz;
        glGenBuffers(1, &buf);
        glBindBuffer(target, buf);
        if (glBufferStorage && !getenv("SKATEIT_NO_PERSISTENT")) {
            GLbitfield fl = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
            glBufferStorage(target, (GLsizeiptr)size, nullptr, fl);
            map = (uint8_t*)glMapBufferRange(target, 0, (GLsizeiptr)size, fl);
        }
        if (!map) glBufferData(target, (GLsizeiptr)size, nullptr, GL_STREAM_DRAW);
    }
    // Moves to the next segment: fence the one being left, wait until the GPU
    // is done with the one being entered (from the previous lap).
    void enter(int s) {
        while (seg != s) {
            if (fence[seg]) glDeleteSync(fence[seg]);
            fence[seg] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            seg = (seg + 1) % kSeg;
            if (fence[seg]) {
                glClientWaitSync(fence[seg], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                glDeleteSync(fence[seg]);
                fence[seg] = nullptr;
            }
        }
    }
    // Copies n bytes in; returns their offset (a multiple of align).
    size_t put(const void* data, size_t n, size_t align) {
        size_t at = (pos + align - 1) / align * align;
        if (at + n > size) {
            at = 0;
            if (!map) glBindBuffer(target, buf), glBufferData(target, (GLsizeiptr)size, nullptr, GL_STREAM_DRAW);
        }
        if (map) {
            size_t seg_size = size / kSeg;
            int last = (int)((at + n - 1) / seg_size);
            if (at == 0 && pos != 0) enter(0);
            enter(last);
            memcpy(map + at, data, n);
        } else {
            glBindBuffer(target, buf);
            glBufferSubData(target, (GLintptr)at, (GLsizeiptr)n, data);
        }
        pos = at + n;
        written += n;
        return at;
    }
};
Stream g_vstream, g_ustream;
constexpr size_t kVertRing = 192u << 20, kGeoSpace = 128u << 20;

// Level geometry is drawn from the same indexed arrays every frame. Once a
// draw's stream and arrays were found unchanged, its decoded vertices stay in
// video memory and only the source data is compared (hashed) per frame.
struct GeoEntry {
    uint64_t arrays = 0;     // hash of the array contents
    vtxload::Range range[12];
    int ranges = 0;
    int changes = 0;         // contents differed (skinned meshes): give up for a while
    uint32_t retry = 0;
    GLint first = -1;        // in g_geo_buf, -1 = not stored yet
    vtxload::Present present{};
    float sample[6][3];      // see blend::Op
    uint8_t row = 0;
};
std::unordered_map<uint64_t, GeoEntry> g_geo;
size_t g_geo_used = 0;
uint64_t g_geo_hits = 0, g_geo_draws = 0;
GLint g_ubo_align = 256;

// Shadow of the GL state set per draw, to skip redundant calls. Code that
// changes state behind it (EFB copies, presentation, the menu) invalidates it.
struct GlCache {
    GLuint prog = ~0u, fbo = ~0u, tex[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    int active = -1;
    int scissor_on = -1, sc[4] = {-1, -1, -1, -1}, vp[4] = {-1, -1, -1, -1};
    int depth_on = -1, depth_mask = -1, cmask = -1, blend_on = -1, logic_on = -1, cull_on = -1;
    GLenum depth_func = 0, beq = 0, bs = 0, bd = 0, lop = 0, cull = 0;
    GLuint vao = 0;
} g_gl;
void invalidate_gl_cache() { g_gl = GlCache{}; }

void gl_enable(GLenum cap, int& cached, bool on) {
    if (cached == (int)on) return;
    cached = on;
    if (on) glEnable(cap); else glDisable(cap);
}
void bind_vao(GLuint vao) {
    if (g_gl.vao == vao) return;
    glBindVertexArray(vao);
    g_gl.vao = vao;
}
void bind_unit_tex(int unit, GLuint tex) {
    if (g_gl.tex[unit] == tex) return;
    if (g_gl.active != unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        g_gl.active = unit;
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    g_gl.tex[unit] = tex;
}

// ---------------------------------------------------------------- state helpers
uint32_t bp(uint32_t r) { return gx::state.bp[r]; }
uint32_t xf(uint32_t a) { return gx::state.xf[a]; }

uint32_t texreg(uint32_t base_lo, uint32_t base_hi, int map) {
    return map < 4 ? bp(base_lo + map) : bp(base_hi + map - 4);
}

// Shader programs are compiled by a separate thread with its own GL context
// (shared objects), so a new material doesn't stall the game. The keys of all
// programs used so far are kept in shaders.cache (made on this PC from the
// game's own rendering state) and compiled when the game starts.
struct Program {
    GLuint id = 0;
    bool ready = false;
};
std::unordered_map<ProgKey, Program, ProgKeyHash> g_programs;
uint64_t g_skipped_draws = 0;
constexpr uint32_t kShaderCacheMagic = 0x31435353u ^ (uint32_t)sizeof(ProgKey) << 8;

struct ShaderThread {
    SDL_GLContext ctx = nullptr;
    SDL_Window* window = nullptr;  // hidden
    std::thread thread;
    std::mutex m;
    std::condition_variable work, done;
    std::deque<ProgKey> queue;
    std::vector<std::pair<ProgKey, GLuint>> finished;
    std::atomic<int> num_finished{0};
    bool quit = false;
} g_shader_thread;

GLuint build_program(const ProgKey& key) {
    GLuint vs = compile(GL_VERTEX_SHADER, shadergen::vertex_shader(key.vs));
    std::string fsrc = shadergen::fragment_shader(key.fs);
    if (g_dbg_flat) {
        // Debug: shade by depth so geometry coverage is visible.
        size_t m = fsrc.rfind("  o_col = outc;");
        if (m != std::string::npos) fsrc.replace(m, 15, "  o_col = vec4(vec3(1.0 - gl_FragCoord.z) * 4.0, 1.0);");
    }
    GLuint fs = compile(GL_FRAGMENT_SHADER, fsrc), prog = 0;
    if (vs && fs) prog = link(vs, fs, true);
    if (prog) {
        glUseProgram(prog);
        GLuint bi = glGetUniformBlockIndex(prog, "GX");
        if (bi != GL_INVALID_INDEX) glUniformBlockBinding(prog, bi, 0);
        for (int i = 0; i < 8; i++) glUniform1i(glGetUniformLocation(prog, ("s_tex" + std::to_string(i)).c_str()), i);
    }
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    return prog;
}

void vertex_attributes();
void shader_thread_main() {
    ShaderThread& t = g_shader_thread;
    if (!SDL_GL_MakeCurrent(t.window, t.ctx)) LOG_ERR("render: shader thread has no GL context: %s", SDL_GetError());
    // A tiny draw per program: drivers finish compiling at the first use.
    GLuint color = 0, depth = 0, fbo = 0, vao = 0, vbo = 0, ubo = 0;
    color = make_tex(16, 16, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, false);
    depth = make_tex(16, 16, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, false);
    fbo = fbo_for(color);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    glViewport(0, 0, 16, 16);
    glEnable(GL_DEPTH_TEST);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    std::vector<uint8_t> zero(std::max(sizeof(vtxload::HostVertex) * 3, sizeof(shadergen::UniformData)));
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(vtxload::HostVertex) * 3), zero.data(), GL_STATIC_DRAW);
    vertex_attributes();
    glGenBuffers(1, &ubo);
    glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(shadergen::UniformData), zero.data(), GL_STATIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);
    for (;;) {
        ProgKey key;
        {
            std::unique_lock<std::mutex> lk(t.m);
            t.work.wait(lk, [&] { return t.quit || !t.queue.empty(); });
            if (t.quit) break;
            key = t.queue.front();
            t.queue.pop_front();
        }
        GLuint id = build_program(key);
        if (id) glDrawArrays(GL_TRIANGLES, 0, 3);
        glFinish();  // complete before another context uses it
        std::lock_guard<std::mutex> lk(t.m);
        t.finished.push_back({key, id});
        t.num_finished++;
        t.done.notify_all();
    }
    SDL_GL_MakeCurrent(nullptr, nullptr);
}

// Main thread, while the main context is current.
void start_shader_thread() {
    ShaderThread& t = g_shader_thread;
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    t.ctx = SDL_GL_CreateContext(g_window);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    // Its own (never shown) window: not all video drivers can use a context
    // without one, and some only pretend to.
    if (t.ctx) t.window = SDL_CreateWindow("Skate It shaders", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    bool ok = t.window && SDL_GL_MakeCurrent(t.window, t.ctx) && glGetString(GL_VERSION);
    if (ok) SDL_GL_MakeCurrent(t.window, nullptr);
    SDL_GL_MakeCurrent(g_window, g_ctx);
    if (!ok) {
        LOG_WARN("render: no background shader compilation: %s", SDL_GetError());
        if (t.ctx) SDL_GL_DestroyContext(t.ctx);
        if (t.window) SDL_DestroyWindow(t.window);
        t.ctx = nullptr;
        t.window = nullptr;
        return;
    }
    t.thread = std::thread(shader_thread_main);
}

void stop_shader_thread() {
    ShaderThread& t = g_shader_thread;
    if (!t.thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(t.m);
        t.quit = true;
        t.work.notify_all();
    }
    t.thread.join();
}

void remember_program(const ProgKey& key) {
    FILE* f = fopen(g_shader_cache.c_str(), "ab");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) fwrite(&kShaderCacheMagic, 4, 1, f);
    fwrite(&key, sizeof(key), 1, f);
    fclose(f);
}

void load_shader_cache() {
    FILE* f = fopen(g_shader_cache.c_str(), "rb");
    if (!f) return;
    uint32_t magic = 0;
    ProgKey key;
    size_t n = 0;
    bool good = fread(&magic, 4, 1, f) == 1 && magic == kShaderCacheMagic, background = g_shader_thread.ctx != nullptr;
    while (good && n < 4000 && fread(&key, sizeof(key), 1, f) == 1) {
        auto [it, fresh] = g_programs.try_emplace(key);
        if (!fresh) continue;
        n++;
        if (background) {
            std::lock_guard<std::mutex> lk(g_shader_thread.m);
            g_shader_thread.queue.push_back(key);
            g_shader_thread.work.notify_one();
        } else {
            it->second = {build_program(key), true};
        }
    }
    fclose(f);
    if (!good) remove(g_shader_cache.c_str());  // from another version
    LOG_INFO("render: %zu shaders from earlier sessions, compiling %s", n, background ? "in the background" : "now");
}

void take_finished_programs() {
    ShaderThread& t = g_shader_thread;
    if (!t.num_finished.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lk(t.m);
    for (auto& [k, id] : t.finished) g_programs[k] = {id, true};
    t.finished.clear();
    t.num_finished = 0;
}

// The program for a draw, or 0 if it can't be drawn (yet). `may_skip`: leave
// the draw out for the few frames its shader takes to compile.
GLuint get_program(const ProgKey& key, bool may_skip, int max_wait_ms) {
    auto [it, fresh] = g_programs.try_emplace(key);
    Program& p = it->second;  // (stays valid when others are added)
    if (p.ready) return p.id;
    cpu::ScopedTime st(cpu::T_SHADER);
    if (fresh) remember_program(key);
    ShaderThread& t = g_shader_thread;
    if (!t.ctx) {
        p = {build_program(key), true};
        g_gl.prog = ~0u;
        return p.id;
    }
    take_finished_programs();
    if (p.ready) return p.id;
    if (fresh || !may_skip) {  // needed now: goes first
        std::lock_guard<std::mutex> lk(t.m);
        auto q = std::find(t.queue.begin(), t.queue.end(), key);
        bool queued = q != t.queue.end();
        if (queued) t.queue.erase(q);
        if (fresh || queued) t.queue.push_front(key);  // (otherwise it is being compiled right now)
        t.work.notify_one();
    }
    if (may_skip) {
        g_skipped_draws++;
        return 0;
    }
    // In gameplay a 2D effect waits only briefly (once per frame) before it is
    // left out, too.
    static uint64_t waited_frame = ~0ull;
    if (max_wait_ms && waited_frame == g_xfb_count) {
        g_skipped_draws++;
        return 0;
    }
    waited_frame = g_xfb_count;
    auto until = std::chrono::steady_clock::now() + (max_wait_ms ? std::chrono::milliseconds(max_wait_ms) : std::chrono::hours(1));
    while (!p.ready) {
        {
            std::unique_lock<std::mutex> lk(t.m);
            if (!t.done.wait_until(lk, until, [&] { return !t.finished.empty(); })) {
                g_skipped_draws++;
                return 0;
            }
        }
        take_finished_programs();
    }
    return p.id;
}

// XF-derived uniforms are updated as the registers are written (most draws
// change only a matrix or two); BP-derived ones are recomputed when any BP
// register changed (fill_bp_uniforms).
void xf_uniform(uint32_t a, uint32_t v) {
    shadergen::UniformData& u = g_uni;
    if (a < 0x100) { u.xf_mtx[a / 4][a % 4] = f32(v); return; }
    if (a >= 0x400 && a < 0x460) { uint32_t i = a - 0x400; u.xf_nrm[i / 3][i % 3] = f32(v); return; }
    if (a >= 0x500 && a < 0x600) { uint32_t i = a - 0x500; u.xf_post[i / 4][i % 4] = f32(v); return; }
    if (a >= 0x600 && a < 0x680) {
        uint32_t l = (a - 0x600) / 16, o = (a - 0x600) % 16;
        if (o == 3) rgba8888(v, u.light_col[l]);
        else if (o >= 4 && o < 7) u.light_cosatt[l][o - 4] = f32(v);
        else if (o >= 7 && o < 10) u.light_distatt[l][o - 7] = f32(v);
        else if (o >= 10 && o < 13) u.light_pos[l][o - 10] = f32(v);
        else if (o >= 13) u.light_dir[l][o - 13] = f32(v);
        return;
    }
    switch (a) {
    case 0x100A: rgba8888(v, u.amb_col[0]); return;
    case 0x100B: rgba8888(v, u.amb_col[1]); return;
    case 0x100C: rgba8888(v, u.mat_col[0]); return;
    case 0x100D: rgba8888(v, u.mat_col[1]); return;
    case 0x101C: u.depth[0] = f32(v); return;
    case 0x101F: u.depth[1] = f32(v); return;
    case 0x1026: u.proj[1][2] = (float)(v & 1); return;
    }
    if (a >= 0x1020 && a < 0x1024) { u.proj[0][a - 0x1020] = f32(v); return; }
    if (a == 0x1024 || a == 0x1025) { u.proj[1][a - 0x1024] = f32(v); return; }
    if (a >= 0x1050 && a < 0x1058) { u.post_idx[a - 0x1050][0] = (int32_t)(v & 63); return; }
}

void fill_bp_uniforms() {
    using namespace shadergen;
    UniformData& u = g_uni;
    memcpy(u.tev_reg, g_tev_reg, sizeof(g_tev_reg));
    memcpy(u.tev_konst, g_tev_konst, sizeof(g_tev_konst));
    u.alpha_ref[0] = (int32_t)(bp(0xF3) & 255);
    u.alpha_ref[1] = (int32_t)((bp(0xF3) >> 8) & 255);
    for (int i = 0; i < 8; i++) {
        u.tex_scale[i][0] = (float)((bp(0x30 + i * 2) & 0xFFFF) + 1);
        u.tex_scale[i][1] = (float)((bp(0x31 + i * 2) & 0xFFFF) + 1);
        uint32_t img0 = texreg(0x88, 0xA8, i);
        u.tex_size[i][0] = (float)((img0 & 0x3FF) + 1);
        u.tex_size[i][1] = (float)(((img0 >> 10) & 0x3FF) + 1);
    }
    // Fog: A and C are floats with an 11-bit mantissa.
    auto fogf = [](uint32_t v) { return f32(((v >> 19) & 1) << 31 | ((v >> 11) & 0xFF) << 23 | (v & 0x7FF) << 12); };
    u.fog[0][0] = fogf(bp(0xEE));
    u.fog[0][1] = (float)(bp(0xEF) & 0xFFFFFF);
    u.fog[0][2] = (float)(bp(0xF0) & 31);
    u.fog[0][3] = fogf(bp(0xF1));
    u.fog[1][0] = ((bp(0xF2) >> 16) & 255) / 255.0f;
    u.fog[1][1] = ((bp(0xF2) >> 8) & 255) / 255.0f;
    u.fog[1][2] = (bp(0xF2) & 255) / 255.0f;
    u.const_alpha[0] = (int32_t)((bp(0x42) >> 8) & 1);
    u.const_alpha[1] = (int32_t)(bp(0x42) & 255);
    // Indirect matrices (IND_MTXA/B/C 0-2): 11-bit signed entries (1.0 =
    // 1024), exponent split over the three registers. Row 0 = (ma, mc, me),
    // row 1 = (mb, md, mf); w = right shift applied after the multiply.
    auto s11 = [](uint32_t x) { return (float)((int32_t)((x & 0x7FF) ^ 0x400) - 0x400); };
    for (int m = 0; m < 3; m++) {
        uint32_t a = bp(0x06 + m * 3), b = bp(0x07 + m * 3), c = bp(0x08 + m * 3);
        int scale = (int)(((a >> 22) & 3) | ((b >> 22) & 3) << 2 | ((c >> 22) & 3) << 4);
        u.ind_mtx[m][0][0] = s11(a); u.ind_mtx[m][0][1] = s11(b); u.ind_mtx[m][0][2] = s11(c);
        u.ind_mtx[m][1][0] = s11(a >> 11); u.ind_mtx[m][1][1] = s11(b >> 11); u.ind_mtx[m][1][2] = s11(c >> 11);
        u.ind_mtx[m][0][3] = u.ind_mtx[m][1][3] = (float)(17 - scale);
    }
    // Indirect coordinate scales (RAS1_SS0/1): right shifts per stage.
    for (int i = 0; i < 4; i++) {
        uint32_t ss = bp(i < 2 ? 0x25 : 0x26) >> ((i & 1) * 8);
        u.ind_scale[i][0] = (int32_t)(ss & 15);
        u.ind_scale[i][1] = (int32_t)((ss >> 4) & 15);
    }
}

GLenum depth_func(uint32_t f) {
    static const GLenum t[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    return t[f & 7];
}

GLenum blend_src(uint32_t f) {
    static const GLenum t[8] = {GL_ZERO, GL_ONE, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR,
                                GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA};
    return t[f & 7];
}
GLenum blend_dst(uint32_t f) {
    static const GLenum t[8] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR,
                                GL_SRC1_ALPHA, GL_ONE_MINUS_SRC1_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA};
    return t[f & 7];
}
GLenum logic_op(uint32_t f) {
    static const GLenum t[16] = {GL_CLEAR, GL_AND, GL_AND_REVERSE, GL_COPY, GL_AND_INVERTED, GL_NOOP,
                                 GL_XOR, GL_OR, GL_NOR, GL_EQUIV, GL_INVERT, GL_OR_REVERSE,
                                 GL_COPY_INVERTED, GL_OR_INVERTED, GL_NAND, GL_SET};
    return t[f & 15];
}

bool efb_has_alpha() { return (bp(0x43) & 7) == 1; }

void apply_scissor_viewport() {
    int off_x = (int)(bp(0x59) & 0x3FF) * 2, off_y = (int)((bp(0x59) >> 10) & 0x3FF) * 2;
    int top = (int)(bp(0x20) & 0x7FF) - off_y, left = (int)((bp(0x20) >> 12) & 0x7FF) - off_x;
    int bottom = (int)(bp(0x21) & 0x7FF) - off_y + 1, right = (int)((bp(0x21) >> 12) & 0x7FF) - off_x + 1;
    left = std::clamp(left, 0, kEfbW); right = std::clamp(right, 0, kEfbW);
    top = std::clamp(top, 0, kEfbH); bottom = std::clamp(bottom, 0, kEfbH);
    gl_enable(GL_SCISSOR_TEST, g_gl.scissor_on, true);
    int sc[4] = {left * g_scale, top * g_scale, std::max(0, right - left) * g_scale, std::max(0, bottom - top) * g_scale};
    if (memcmp(sc, g_gl.sc, sizeof(sc))) {
        memcpy(g_gl.sc, sc, sizeof(sc));
        glScissor(sc[0], sc[1], sc[2], sc[3]);
    }

    float xs = f32(xf(0x101A)), ys = f32(xf(0x101B));
    float xo = f32(xf(0x101D)), yo = f32(xf(0x101E));
    float vx = xo - std::fabs(xs) - (float)off_x, vy = yo - std::fabs(ys) - (float)off_y;
    float vw = 2 * std::fabs(xs), vh = 2 * std::fabs(ys);
    int vp[4] = {(int)std::lround(vx * g_scale), (int)std::lround(vy * g_scale), (int)std::lround(vw * g_scale),
                 (int)std::lround(vh * g_scale)};
    if (memcmp(vp, g_gl.vp, sizeof(vp))) {
        memcpy(g_gl.vp, vp, sizeof(vp));
        glViewport(vp[0], vp[1], vp[2], vp[3]);
    }
}


void set_blend(GLenum eq, GLenum s, GLenum d) {
    if (g_gl.beq != eq) {
        glBlendEquationSeparate(eq, eq);
        g_gl.beq = eq;
    }
    if (g_gl.bs != s || g_gl.bd != d) {
        glBlendFuncSeparate(s, d, s, d);
        g_gl.bs = s;
        g_gl.bd = d;
    }
}

void apply_pipeline_state() {
    uint32_t zm = bp(0x40);
    if ((zm & 1) && !g_dbg_nodepth) {
        gl_enable(GL_DEPTH_TEST, g_gl.depth_on, true);
        GLenum f = depth_func((zm >> 1) & 7);
        if (g_gl.depth_func != f) {
            glDepthFunc(f);
            g_gl.depth_func = f;
        }
    } else {
        gl_enable(GL_DEPTH_TEST, g_gl.depth_on, false);
    }
    int dmask = (zm & 0x11) == 0x11;
    if (g_gl.depth_mask != dmask) {
        glDepthMask(dmask ? GL_TRUE : GL_FALSE);
        g_gl.depth_mask = dmask;
    }

    uint32_t cm = bp(0x41);
    bool color_upd = cm & 8, alpha_upd = (cm & 16) && efb_has_alpha();
    int cmask = (color_upd ? 1 : 0) | (alpha_upd ? 2 : 0);
    if (g_gl.cmask != cmask) {
        glColorMask(color_upd, color_upd, color_upd, alpha_upd);
        g_gl.cmask = cmask;
    }
    if (cm & 2) {  // logic op
        gl_enable(GL_BLEND, g_gl.blend_on, false);
        gl_enable(GL_COLOR_LOGIC_OP, g_gl.logic_on, true);
        GLenum op = logic_op((cm >> 12) & 15);
        if (g_gl.lop != op) {
            glLogicOp(op);
            g_gl.lop = op;
        }
    } else if (cm & 1) {
        gl_enable(GL_COLOR_LOGIC_OP, g_gl.logic_on, false);
        gl_enable(GL_BLEND, g_gl.blend_on, true);
        if (cm & 0x800) {  // subtract: dst - src
            set_blend(GL_FUNC_REVERSE_SUBTRACT, GL_ONE, GL_ONE);
        } else {
            GLenum s = blend_src((cm >> 8) & 7), d = blend_dst((cm >> 5) & 7);
            if (!efb_has_alpha()) {  // destination alpha reads as 1
                if (s == GL_DST_ALPHA) s = GL_ONE;
                else if (s == GL_ONE_MINUS_DST_ALPHA) s = GL_ZERO;
                if (d == GL_DST_ALPHA) d = GL_ONE;
                else if (d == GL_ONE_MINUS_DST_ALPHA) d = GL_ZERO;
            }
            set_blend(GL_FUNC_ADD, s, d);
        }
    } else {
        gl_enable(GL_BLEND, g_gl.blend_on, false);
        gl_enable(GL_COLOR_LOGIC_OP, g_gl.logic_on, false);
    }

    uint32_t cull = (bp(0x00) >> 14) & 3;
    if (cull == 0 || g_dbg_nocull) {
        gl_enable(GL_CULL_FACE, g_gl.cull_on, false);
    } else {
        gl_enable(GL_CULL_FACE, g_gl.cull_on, true);
        // GX treats clockwise (screen space, y down) as front-facing. Our
        // clip-space y flip plus top-first EFB rows keep that winding as seen
        // by GL's (y-up) rule counter-clockwise -> GX front = GL back side.
        // Verified against the game: single-sided ground disappears otherwise.
        GLenum face = cull == 1 ? GL_BACK : cull == 2 ? GL_FRONT : GL_FRONT_AND_BACK;
        if (g_gl.cull != face) {
            glCullFace(face);
            g_gl.cull = face;
        }
    }
}

void dump_texture(uint64_t hash, uint32_t fmt, uint32_t w, uint32_t h, const uint8_t* rgba);

uint64_t g_map_hash[8] = {};  // content hash of the texture bound to each map (0 = EFB copy)
GLuint g_map_tex[8] = {};     // its GL texture, sampler state and EFB copy address (if one)
uint64_t g_map_samp[8] = {};
uint32_t g_map_copy[8] = {};

// Sampler state packed by bind_texture: mode0 (bits 0-16), GL minification
// filter (20-33), anisotropy (40-). `tex` must be bound on the active unit.
void apply_sampler(GLuint tex, uint64_t key) {
    static const GLenum wrap[4] = {GL_CLAMP_TO_EDGE, GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT};
    uint32_t mode0 = (uint32_t)(key & 0x1FFFF);
    g_tex_params[tex] = key;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wrap[mode0 & 3]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wrap[(mode0 >> 2) & 3]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (mode0 & 0x10) ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)((key >> 20) & 0x3FFF));
    float bias = (float)(int8_t)((mode0 >> 9) & 0xFF) / 32.0f;
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, bias);
    if (g_has_aniso) glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, (float)((key >> 40) & 0xFF));
}

void bind_texture(int map) {
    if (g_gl.active != map) {
        glActiveTexture(GL_TEXTURE0 + map);
        g_gl.active = map;
    }
    g_map_hash[map] = 0;
    g_map_tex[map] = 0;
    g_map_samp[map] = 0;
    g_map_copy[map] = 0;
    uint32_t img0 = texreg(0x88, 0xA8, map), img3 = texreg(0x94, 0xB4, map);
    uint32_t mode0 = texreg(0x80, 0xA0, map), mode1 = texreg(0x84, 0xA4, map);
    uint32_t tlut = texreg(0x98, 0xB8, map);
    uint32_t w = (img0 & 0x3FF) + 1, h = ((img0 >> 10) & 0x3FF) + 1, fmt = (img0 >> 20) & 15;
    uint32_t addr = (img3 & 0xFFFFFF) << 5;

    GLuint tex = 0;
    bool mips = false;
    auto cit = g_tex_copies.find(addr);
    if (cit != g_tex_copies.end() && cit->second.w == (int)w && cit->second.h == (int)h) {
        tex = cit->second.tex;
        g_map_copy[map] = addr;
    } else {
        uint32_t min_f = (mode0 >> 5) & 7;
        uint32_t max_lod = (mode1 >> 8) & 255;
        int levels = 1;
        if (min_f & 3) {
            levels = (int)(max_lod / 16) + 1;
            int maxdim = (int)std::max(w, h), cap = 1;
            while ((1 << cap) <= maxdim) cap++;
            levels = std::clamp(levels, 1, cap);
        }
        uint32_t total = 0;
        for (int l = 0; l < levels; l++)
            total += texdecode::level_size(fmt, std::max(1u, w >> l), std::max(1u, h >> l));
        if (!mem::valid_phys(addr, total)) {
            glBindTexture(GL_TEXTURE_2D, 0);
            g_gl.tex[map] = 0;
            return;
        }
        const uint8_t* src = mem::phys(addr);
        uint32_t tlut_ofs = (tlut & 0x3FF) << 9, tlut_fmt = (tlut >> 10) & 3;
        const uint8_t* pal = texdecode::is_palette(fmt) ? g_tmem.data() + (tlut_ofs & 0xFFFFF) : nullptr;
        uint64_t key = (uint64_t)addr << 32 ^ (uint64_t)fmt << 28 ^ (uint64_t)w << 14 ^ h ^ (uint64_t)levels << 60;
        uint64_t pal_hash = 0;
        if (pal) {
            uint32_t entries = fmt == texdecode::C4 ? 16 : fmt == texdecode::C8 ? 256 : 16384;
            pal_hash = hash_bytes(pal, std::min<uint32_t>(entries * 2, (uint32_t)g_tmem.size() - (tlut_ofs & 0xFFFFF)));
            key ^= pal_hash * 31 + tlut_fmt;
        }
        TexEntry& e = g_textures[key];
        if (e.checked_frame != g_frame) {
            e.checked_frame = g_frame;
            uint64_t quick = hash_fast(src, total) ^ pal_hash;
            if (!e.tex || quick != e.quick) {
                e.quick = quick;
                cpu::ScopedTime st(cpu::T_TEXTURE);
                uint64_t hsh = hash_bytes(src, total) ^ pal_hash;
                e.hash = hsh;
                if (!e.tex) glGenTextures(1, &e.tex);
                glBindTexture(GL_TEXTURE_2D, e.tex);
                g_gl.tex[map] = e.tex;
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                const uint8_t* p = src;
                for (int l = 0; l < levels; l++) {
                    uint32_t lw = std::max(1u, w >> l), lh = std::max(1u, h >> l);
                    g_decode_buf.resize((size_t)lw * lh * 4);
                    texdecode::decode(g_decode_buf.data(), p, fmt, lw, lh, pal, tlut_fmt);
                    if (l == 0) dump_texture(hsh, fmt, lw, lh, g_decode_buf.data());
                    glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, (GLsizei)lw, (GLsizei)lh, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                                 g_decode_buf.data());
                    p += texdecode::level_size(fmt, lw, lh);
                }
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
                e.levels = levels;
            }
        }
        tex = e.tex;
        mips = e.levels > 1;
        g_map_hash[map] = e.hash;
    }
    bind_unit_tex(map, tex);  // (unit `map` is active)
    uint32_t min_f = (mode0 >> 5) & 7;
    bool lin = min_f & 4;
    GLenum minf = lin ? GL_LINEAR : GL_NEAREST;
    if (mips && (min_f & 3) == 1) minf = lin ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST;
    else if (mips && (min_f & 3) == 2) minf = lin ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
    int aniso = (g_has_aniso && mips) ? config::s.anisotropy : 1;
    // Sampler state only changes occasionally: skip redundant (validating)
    // glTexParameter calls.
    uint64_t key = (uint64_t)(mode0 & 0x1FFFF) | (uint64_t)minf << 20 | (uint64_t)aniso << 40 | 1ull << 63;
    g_map_tex[map] = tex;
    g_map_samp[map] = key;
    if (g_tex_params[tex] != key) apply_sampler(tex, key);
}

// Profile icon screen detection: distinct badge textures drawn per frame.
uint64_t g_badges[8] = {};
int g_badge_count = 0;
std::atomic<uint64_t> g_icon_screen_until_ns{0};  // read by the input code (game thread)

void note_badge(uint64_t h) {
    for (int i = 0; i < g_badge_count; i++)
        if (g_badges[i] == h) return;
    if (g_badge_count < 8) g_badges[g_badge_count++] = h;
}

// Called per displayed game frame (XFB copy).
void end_badge_frame() {
    if (g_badge_count >= 4) g_icon_screen_until_ns = SDL_GetTicksNS() + 300000000ull;
    g_badge_count = 0;
}

// Controller button prompts (prompts.cpp): a draw that samples one of the
// game's Wii button icons gets the controller icon instead, and its other
// maps (the menu's separate alpha mask) get the icon's own mask.
GLuint g_prompt_tex[prompts::ICON_COUNT][2] = {};

GLuint prompt_texture(prompts::Icon icon, int which) {
    GLuint& t = g_prompt_tex[icon][which];
    if (t) return t;
    const prompts::Image& im = which ? prompts::mask(icon) : prompts::color(icon);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, im.w, im.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, im.rgba.data());
    bool detailed = im.w > 64;  // (the small icons are filtered like the game's own)
    if (detailed) glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, detailed ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    invalidate_gl_cache();
    return t;
}

void apply_prompt_icons(uint32_t used) {
    prompts::Icon icon = prompts::NONE;
    int icon_map = -1;
    for (int m = 0; m < 8 && icon == prompts::NONE; m++)
        if ((used & (1u << m)) && g_map_hash[m]) {
            icon = prompts::icon_for(g_map_hash[m]);
            icon_map = m;
        }
    if (icon == prompts::NONE) return;
    for (int m = 0; m < 8; m++) {
        if (!(used & (1u << m))) continue;
        GLuint t = prompt_texture(icon, m == icon_map ? 0 : 1);
        bind_unit_tex(m, t);
    }
}

// Control-scheme screen with controller prompts: the Remote + Nunchuk option
// becomes a gamepad. The Nunchuk quad is widened to cover the option and gets
// the gamepad drawing; its cable and the Remote next to it are hidden. (The
// Remote texture is shared with the Remote-only option, so the center one is
// picked by its position just right of the Nunchuk.)
struct SchemeQuad {
    uint64_t frame = ~0ull;
    float x0 = 0, x1 = 0, y0 = 0, y1 = 0;  // view space
} g_nunchuk;

void view_pos(const vtxload::HostVertex& v, float& x, float& y) {
    auto f = [](uint32_t i) {
        float r;
        uint32_t u = gx::state.xf[i & 0x7FF];
        memcpy(&r, &u, 4);
        return r;
    };
    uint32_t pi = v.mtx[0];
    x = f(pi * 4) * v.pos[0] + f(pi * 4 + 1) * v.pos[1] + f(pi * 4 + 2) * v.pos[2] + f(pi * 4 + 3);
    y = f(pi * 4 + 4) * v.pos[0] + f(pi * 4 + 5) * v.pos[1] + f(pi * 4 + 6) * v.pos[2] + f(pi * 4 + 7);
}

void bind_all(uint32_t used, prompts::Icon icon, int color_map) {
    for (int m = 0; m < 8; m++) {
        if (!(used & (1u << m))) continue;
        GLuint t = prompt_texture(icon, m == color_map ? 0 : 1);
        bind_unit_tex(m, t);
    }
}

void apply_scheme_art(uint32_t used) {
    prompts::SchemePart part = prompts::PART_NONE;
    int map = -1;
    for (int m = 0; m < 8 && part == prompts::PART_NONE; m++)
        if ((used & (1u << m)) && g_map_hash[m]) {
            part = prompts::scheme_part(g_map_hash[m]);
            map = m;
        }
    if (part == prompts::PART_NONE || g_verts.empty()) return;
    float vx0 = 1e30f, vx1 = -1e30f, vy0 = 1e30f, vy1 = -1e30f;
    float mx0 = 1e30f, mx1 = -1e30f, my0 = 1e30f, my1 = -1e30f;
    for (auto& v : g_verts) {
        float x, y;
        view_pos(v, x, y);
        vx0 = std::min(vx0, x); vx1 = std::max(vx1, x);
        vy0 = std::min(vy0, y); vy1 = std::max(vy1, y);
        mx0 = std::min(mx0, v.pos[0]); mx1 = std::max(mx1, v.pos[0]);
        my0 = std::min(my0, v.pos[1]); my1 = std::max(my1, v.pos[1]);
    }
    if (part == prompts::PART_CABLE) {
        bind_all(used, prompts::HIDDEN, -1);
    } else if (part == prompts::PART_REMOTE) {
        float w = g_nunchuk.x1 - g_nunchuk.x0, cx = (vx0 + vx1) / 2;
        bool recent = g_nunchuk.frame != ~0ull && g_frame - g_nunchuk.frame <= 2;
        if (recent && cx > g_nunchuk.x0 && cx < g_nunchuk.x1 + 2.2f * w) bind_all(used, prompts::HIDDEN, -1);
    } else if (part == prompts::PART_NUNCHUK) {
        g_nunchuk = {g_frame, vx0, vx1, vy0, vy1};
        float w = mx1 - mx0, h = my1 - my0;
        if (w <= 0 || h <= 0) return;
        // Same on-screen aspect as the drawing (3:2), width ~2.5 Nunchuks.
        float sx = (vx1 - vx0) / w, sy = (vy1 - vy0) / h;
        float W = 2.5f * w, H = (W * sx / 1.5f) / std::max(1e-6f, sy);
        float nx0 = mx0 - 0.15f * w, ny0 = (my0 + my1) / 2 - H / 2;
        for (auto& v : g_verts) {
            float u = (v.pos[0] - mx0) / w, t = (v.pos[1] - my0) / h;
            v.pos[0] = nx0 + u * W;
            v.pos[1] = ny0 + t * H;
        }
        bind_all(used, prompts::CONTROLLER, map);
    }
}

// Debug: SKATEIT_DUMP_TEXTURES=<dir> saves each distinct texture (level 0)
// as <dir>/<hash>_<w>x<h>_f<fmt>.png.
void dump_texture(uint64_t hash, uint32_t fmt, uint32_t w, uint32_t h, const uint8_t* rgba) {
    static const char* dir = getenv("SKATEIT_DUMP_TEXTURES");
    static std::unordered_map<uint64_t, bool> done;
    if (!dir || done[hash]) return;
    done[hash] = true;
    char path[1024];
    snprintf(path, sizeof(path), "%s/%016llx_%ux%u_f%u.png", dir, (unsigned long long)hash, w, h, fmt);
    if (SDL_Surface* surf = SDL_CreateSurfaceFrom((int)w, (int)h, SDL_PIXELFORMAT_ABGR8888, (void*)rgba, (int)w * 4)) {
        SDL_SavePNG(surf, path);
        SDL_DestroySurface(surf);
    }
}

void make_keys(ProgKey& k, const vtxload::Present& pr) {
    memset(&k, 0, sizeof(k));
    k.vs.num_chans = xf(0x1009) & 3;
    for (int i = 0; i < 4; i++) k.vs.chan_ctrl[i] = xf(0x100E + i) & 0x7FFF;
    k.vs.num_texgens = std::min<uint32_t>(xf(0x103F) & 15, 8);
    for (uint32_t i = 0; i < k.vs.num_texgens; i++) k.vs.texgen[i] = xf(0x1040 + i) & 0x3FFFE;
    k.vs.dual_tex = xf(0x1012) & 1;
    if (k.vs.dual_tex)
        for (uint32_t i = 0; i < k.vs.num_texgens; i++)
            if (xf(0x1050 + i) & 0x100) k.vs.post_normalize |= 1u << i;
    k.vs.has_nrm = pr.nrm;
    k.vs.has_col = (pr.col[0] ? 1 : 0) | (pr.col[1] ? 2 : 0);

    uint32_t gen = bp(0x00);
    k.fs.num_stages = ((gen >> 10) & 15) + 1;
    k.fs.num_texgens = gen & 15;
    for (uint32_t s = 0; s < k.fs.num_stages; s++) {
        k.fs.color_env[s] = bp(0xC0 + s * 2) & 0xFFFFFF;
        k.fs.alpha_env[s] = bp(0xC1 + s * 2) & 0xFFFFFF;
    }
    for (int i = 0; i < 8; i++) k.fs.tref[i] = bp(0x28 + i) & 0xFFFFFF;
    for (int i = 0; i < 8; i++) k.fs.ksel[i] = bp(0xF6 + i) & 0xFFFFFF;
    k.fs.alpha_cmp = (bp(0xF3) >> 16) & 0xFF;
    k.fs.fog_type = (bp(0xF1) >> 20) & 15;
    for (uint32_t i = 0; i < k.vs.num_texgens; i++)
        if (xf(0x1040 + i) & 2) k.fs.tex_proj |= 1u << i;
    k.fs.dst_alpha = (bp(0x42) >> 8) & 1;
    // Indirect texturing: stages (GENMODE bits 16-18), their map/coord
    // (RAS1_IREF) and each TEV stage's indirect command (IND_CMD0-15).
    k.fs.num_ind = (gen >> 16) & 7;
    if (k.fs.num_ind) {
        k.fs.ind_ref = bp(0x27) & 0xFFFFFF;
        for (uint32_t s = 0; s < k.fs.num_stages; s++) k.fs.ind_cmd[s] = bp(0x10 + s) & 0x1FFFFF;
    }
}

void vertex_attributes();
void setup_vertex_layout() {
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &g_ubo_align);
    if (g_ubo_align <= 0) g_ubo_align = 256;
    g_ustream.init(GL_UNIFORM_BUFFER, 64u << 20);
    glBindVertexArray(g_vao);
    g_vstream.init(GL_ARRAY_BUFFER, kVertRing);  // stays bound to the VAO's attributes
    LOG_INFO("render: streaming buffers %s", g_vstream.map ? "persistently mapped" : "via glBufferSubData");
    // Quads: one static index pattern covering the largest GX draw (65535).
    std::vector<uint32_t> quad;
    quad.reserve(65536 / 4 * 6);
    for (uint32_t q = 0; q + 3 < 65536; q += 4) {
        uint32_t i[6] = {q, q + 1, q + 2, q, q + 2, q + 3};
        quad.insert(quad.end(), i, i + 6);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(quad.size() * 4), quad.data(), GL_STATIC_DRAW);
    vertex_attributes();
    glGenVertexArrays(1, &g_geo_vao);
    glGenBuffers(1, &g_geo_buf);
    glBindVertexArray(g_geo_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_geo_buf);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)kGeoSpace, nullptr, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    vertex_attributes();
    glBindBuffer(GL_ARRAY_BUFFER, g_vstream.buf);
    invalidate_gl_cache();
}

// Attribute layout of the bound vertex array / array buffer.
void vertex_attributes() {
    using namespace shadergen;
    using HV = vtxload::HostVertex;
    auto off = [](size_t o) { return reinterpret_cast<const void*>(o); };
    glEnableVertexAttribArray(A_POS);
    glVertexAttribPointer(A_POS, 3, GL_FLOAT, GL_FALSE, sizeof(HV), off(offsetof(HV, pos)));
    glEnableVertexAttribArray(A_NRM);
    glVertexAttribPointer(A_NRM, 3, GL_FLOAT, GL_FALSE, sizeof(HV), off(offsetof(HV, nrm)));
    glEnableVertexAttribArray(A_BINRM);
    glVertexAttribPointer(A_BINRM, 3, GL_FLOAT, GL_FALSE, sizeof(HV), off(offsetof(HV, binrm)));
    glEnableVertexAttribArray(A_TANGENT);
    glVertexAttribPointer(A_TANGENT, 3, GL_FLOAT, GL_FALSE, sizeof(HV), off(offsetof(HV, tangent)));
    glEnableVertexAttribArray(A_COL0);
    glVertexAttribPointer(A_COL0, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(HV), off(offsetof(HV, col)));
    glEnableVertexAttribArray(A_COL1);
    glVertexAttribPointer(A_COL1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(HV), off(offsetof(HV, col) + 4));
    for (int i = 0; i < 3; i++) {
        glEnableVertexAttribArray(A_MTX0 + i);
        glVertexAttribIPointer(A_MTX0 + i, 4, GL_UNSIGNED_BYTE, sizeof(HV), off(offsetof(HV, mtx) + i * 4));
    }
    for (int i = 0; i < 8; i++) {
        glEnableVertexAttribArray(A_TEX0 + i);
        glVertexAttribPointer(A_TEX0 + i, 2, GL_FLOAT, GL_FALSE, sizeof(HV), off(offsetof(HV, tex) + i * 8));
    }
}


// ---------------------------------------------------------------- frame capture (debug)
// One frame (between two display copies) is logged draw by draw, with EFB
// snapshots every few draws and after each EFB copy.
enum CapState { CAP_OFF, CAP_ARMED, CAP_ON };
CapState g_cap = CAP_OFF;
std::string g_cap_dir;
FILE* g_cap_log = nullptr;
int g_cap_draw = 0, g_cap_shot = 0;

void cap_snapshot(const char* tag) {
    invalidate_gl_cache();
    resolve_efb(0, 0, g_efb.w, g_efb.h);
    std::vector<uint8_t> px((size_t)g_efb.w * g_efb.h * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb.read_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, g_efb.w, g_efb.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    char path[1024];
    snprintf(path, sizeof(path), "%s/efb_%03d_%s.png", g_cap_dir.c_str(), g_cap_shot++, tag);
    if (SDL_Surface* surf = SDL_CreateSurfaceFrom(g_efb.w, g_efb.h, SDL_PIXELFORMAT_ABGR8888, px.data(), g_efb.w * 4)) {
        SDL_SavePNG(surf, path);
        SDL_DestroySurface(surf);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
    if (g_cap_log) fprintf(g_cap_log, "  -> snapshot %s\n", path);
}

void cap_draw(uint32_t prim, int vat, uint32_t count, const ProgKey& k, const vtxload::HostVertex* v0) {
    if (g_cap != CAP_ON || !g_cap_log) return;
    FILE* f = g_cap_log;
    fprintf(f, "draw %d prim %u n %u vat %d vcd %06X/%04X chans %u texgens %u stages %u | z %06X blend %06X cull %u acmp %06X fog %u dstA %06X\n",
            g_cap_draw, prim, count, vat, gx::state.cp[0x50], gx::state.cp[0x60], k.vs.num_chans, k.vs.num_texgens,
            k.fs.num_stages, bp(0x40), bp(0x41), (bp(0x00) >> 14) & 3, bp(0xF3), k.fs.fog_type, bp(0x42));
    for (uint32_t s = 0; s < k.fs.num_stages; s++) {
        uint32_t tref = (k.fs.tref[s / 2] >> ((s & 1) * 12)) & 0xFFF;
        fprintf(f, "   st%u tref map%u coord%u en%u chan%u  C %06X  A %06X", s, tref & 7, (tref >> 3) & 7, (tref >> 6) & 1,
                (tref >> 7) & 7, k.fs.color_env[s], k.fs.alpha_env[s]);
        if (tref & 0x40) {
            int m = tref & 7;
            uint32_t img0 = texreg(0x88, 0xA8, m), img3 = texreg(0x94, 0xB4, m), tl = texreg(0x98, 0xB8, m);
            uint32_t addr = (img3 & 0xFFFFFF) << 5;
            fprintf(f, "  tex %ux%u fmt %u @%08X tlut %06X%s mode %06X/%06X", (img0 & 0x3FF) + 1, ((img0 >> 10) & 0x3FF) + 1,
                    (img0 >> 20) & 15, addr, tl, g_tex_copies.count(addr) ? " [efb copy]" : "", texreg(0x80, 0xA0, m),
                    texreg(0x84, 0xA4, m));
            int c = (tref >> 3) & 7;
            fprintf(f, " cscale %u,%u", (bp(0x30 + c * 2) & 0xFFFF) + 1, (bp(0x31 + c * 2) & 0xFFFF) + 1);
            // Small lookup textures: their texels (once per address).
            static std::unordered_map<uint32_t, bool> shown;
            uint32_t tw = (img0 & 0x3FF) + 1, th = ((img0 >> 10) & 0x3FF) + 1, tf = (img0 >> 20) & 15;
            if (tw * th <= 4096 && !shown[addr] && !g_tex_copies.count(addr) && !texdecode::is_palette(tf) &&
                mem::valid_phys(addr, texdecode::level_size(tf, tw, th))) {
                shown[addr] = true;
                std::vector<uint8_t> px((size_t)tw * th * 4);
                texdecode::decode(px.data(), mem::phys(addr), tf, tw, th, nullptr, 0);
                for (uint32_t y = 0; y < th; y++) {
                    fprintf(f, "\n      texels row %u:", y);
                    uint32_t step = tw > 64 ? tw / 64 : 1;
                    for (uint32_t x = 0; x < tw; x += step)
                        fprintf(f, " %02x%02x%02x%02x", px[(y * tw + x) * 4], px[(y * tw + x) * 4 + 1],
                                px[(y * tw + x) * 4 + 2], px[(y * tw + x) * 4 + 3]);
                }
            }
        }
        fprintf(f, "\n");
    }
    if (k.fs.num_ind) {
        fprintf(f, "   indirect: %u stages, iref %06X, ss %06X/%06X, cmd", k.fs.num_ind, k.fs.ind_ref, bp(0x25), bp(0x26));
        for (uint32_t s = 0; s < k.fs.num_stages; s++) fprintf(f, " %06X", k.fs.ind_cmd[s]);
        for (uint32_t i = 0; i < k.fs.num_ind; i++) {
            int m = (k.fs.ind_ref >> (6 * i)) & 7, c = (k.fs.ind_ref >> (6 * i + 3)) & 7;
            uint32_t img0 = texreg(0x88, 0xA8, m), img3 = texreg(0x94, 0xB4, m);
            fprintf(f, "\n   ind%u map%d coord%d tex %ux%u fmt %u @%08X mode %06X cscale %u,%u", i, m, c, (img0 & 0x3FF) + 1,
                    ((img0 >> 10) & 0x3FF) + 1, (img0 >> 20) & 15, (img3 & 0xFFFFFF) << 5, texreg(0x80, 0xA0, m),
                    (bp(0x30 + c * 2) & 0xFFFF) + 1, (bp(0x31 + c * 2) & 0xFFFF) + 1);
        }
        fprintf(f, "\n   ind mtx0 %.0f %.0f %.0f / %.0f %.0f %.0f shift %.0f\n", g_uni.ind_mtx[0][0][0], g_uni.ind_mtx[0][0][1],
                g_uni.ind_mtx[0][0][2], g_uni.ind_mtx[0][1][0], g_uni.ind_mtx[0][1][1], g_uni.ind_mtx[0][1][2], g_uni.ind_mtx[0][0][3]);
    }
    for (uint32_t i = 0; i < k.vs.num_texgens; i++) fprintf(f, "   texgen%u %08X\n", i, k.vs.texgen[i]);
    for (int c = 0; c < 4; c++) fprintf(f, "   chan%d %04X", c, k.vs.chan_ctrl[c]);
    fprintf(f, "\n   regs C0 %d,%d,%d,%d K0 %d,%d,%d,%d  mat0 %08X amb0 %08X  v0 pos %.2f,%.2f,%.2f col %02X%02X%02X%02X tex0 %.3f,%.3f\n",
            g_tev_reg[1][0], g_tev_reg[1][1], g_tev_reg[1][2], g_tev_reg[1][3], g_tev_konst[0][0], g_tev_konst[0][1],
            g_tev_konst[0][2], g_tev_konst[0][3], xf(0x100C), xf(0x100A), v0->pos[0], v0->pos[1], v0->pos[2],
            v0->col[0][0], v0->col[0][1], v0->col[0][2], v0->col[0][3], v0->tex[0][0], v0->tex[0][1]);
    fprintf(f, "   konst");
    for (int i = 0; i < 4; i++)
        fprintf(f, " K%d %d,%d,%d,%d", i, g_tev_konst[i][0], g_tev_konst[i][1], g_tev_konst[i][2], g_tev_konst[i][3]);
    fprintf(f, "  sel (color/alpha)");
    for (uint32_t s = 0; s < k.fs.num_stages; s++) {
        uint32_t ks = k.fs.ksel[s / 2] >> ((s & 1) ? 14 : 4);
        fprintf(f, " %02X/%02X", ks & 31, (ks >> 5) & 31);
    }
    fprintf(f, "\n");
    for (int t = 0; t < 2; t++) {
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (uint32_t i = 0; i < count; i++)
            for (int a = 0; a < 2; a++) {
                lo[a] = std::min(lo[a], v0[i].tex[t][a]);
                hi[a] = std::max(hi[a], v0[i].tex[t][a]);
            }
        fprintf(f, "   attr tex%d s %.4f..%.4f t %.4f..%.4f\n", t, lo[0], hi[0], lo[1], hi[1]);
    }
    if (g_cap_draw % 8 == 7) cap_snapshot("draw");
    g_cap_draw++;
}

// ---------------------------------------------------------------- EFB copy
// With SKATEIT_TIMING: what the time of an unusually long game frame went to.
void log_slow_frame() {
    if (!cpu::g_timing) return;
    static uint64_t last = 0, idle0 = 0, ns0[cpu::T_COUNT] = {}, n0[cpu::T_COUNT] = {};
    static size_t geo0 = 0;
    uint64_t t = SDL_GetTicksNS(), idle = gx::gpu_idle_ns();
    double gap = last ? (double)(t - last) / 1e6 : 0, ms[cpu::T_COUNT];
    unsigned n[cpu::T_COUNT];
    for (int i = 0; i < cpu::T_COUNT; i++) {
        uint64_t v = cpu::g_time_ns[i], c = cpu::g_count[i];
        ms[i] = (double)(v - ns0[i]) / 1e6;
        n[i] = (unsigned)(c - n0[i]);
        ns0[i] = v;
        n0[i] = c;
    }
    if (gap > 24 && gap < 2000)
        LOG_INFO("slow frame: %.1f ms | game: sim %.1f (%u) presentation %.1f (%u) disc %.1f (%u) waiting for render %.1f | "
                 "render: idle %.1f shaders %.1f (%u) textures %.1f (%u) blended %.1f (%u) swap %.1f (%u) new geometry %d",
                 gap, ms[cpu::T_SIM], n[cpu::T_SIM], ms[cpu::T_PRES], n[cpu::T_PRES], ms[cpu::T_DISC], n[cpu::T_DISC],
                 ms[cpu::T_RINGWAIT], (double)(idle - idle0) / 1e6, ms[cpu::T_SHADER], n[cpu::T_SHADER], ms[cpu::T_TEXTURE],
                 n[cpu::T_TEXTURE], ms[cpu::T_REPLAY], n[cpu::T_REPLAY], ms[cpu::T_SWAP], n[cpu::T_SWAP], (int)(g_geo.size() - geo0));
    geo0 = g_geo.size();
    idle0 = idle;
    last = t;
}

void efb_copy_impl(uint32_t ctrl);
CopyTex* g_xfb_override = nullptr;  // blended frames: display copies go here
void efb_copy(uint32_t ctrl) {
    invalidate_gl_cache();
    efb_copy_impl(ctrl);
    invalidate_gl_cache();
}
void efb_copy_impl(uint32_t ctrl) {
    uint32_t src = bp(0x49), size = bp(0x4A);
    int sx = (int)(src & 0x3FF), sy = (int)((src >> 10) & 0x3FF);
    int sw = (int)(size & 0x3FF) + 1, sh = (int)((size >> 10) & 0x3FF) + 1;
    uint32_t dest = (bp(0x4B) & 0xFFFFFF) << 5;
    bool to_xfb = ctrl & (1u << 14);
    gx::stats.efb_copies++;

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    resolve_efb(sx * g_scale, sy * g_scale, sw * g_scale, sh * g_scale);

    if (g_cap == CAP_ON && g_cap_log)
        fprintf(g_cap_log, "COPY %s src %d,%d %dx%d -> %08X ctrl %06X pixfmt %u clear %u\n", to_xfb ? "XFB" : "TEX", sx, sy, sw,
                sh, dest, ctrl, bp(0x43) & 7, (ctrl >> 11) & 1);
    if (g_cap == CAP_ON && g_cap_log) cap_snapshot(to_xfb ? "before_xfb" : "before_copy");
    if (to_xfb && g_cap == CAP_ON && !g_xfb_override) {
        g_cap = CAP_OFF;
        fclose(g_cap_log);
        g_cap_log = nullptr;
        LOG_INFO("render: frame capture done (%d draws)", g_cap_draw);
    }
    if (to_xfb && g_cap == CAP_ARMED && !g_xfb_override) {
        g_cap = CAP_ON;
        g_cap_draw = g_cap_shot = 0;
        g_cap_log = fopen((g_cap_dir + "/frame.txt").c_str(), "w");
    }
    if (to_xfb) {
        CopyTex& c = g_xfb_override ? *g_xfb_override : g_xfb_copies[dest];
        int pw = sw * g_scale, ph = sh * g_scale;
        if (!c.tex || c.pw != pw || c.ph != ph) {
            if (c.tex) { glDeleteTextures(1, &c.tex); glDeleteFramebuffers(1, &c.fbo); }
            c.tex = make_tex(pw, ph, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, true);
            c.fbo = fbo_for(c.tex);
            c.pw = pw; c.ph = ph; c.w = sw; c.h = sh;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_efb.read_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, c.fbo);
        glBlitFramebuffer(sx * g_scale, sy * g_scale, (sx + sw) * g_scale, (sy + sh) * g_scale, 0, 0, pw, ph,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
        if (!g_xfb_override) {
            c.serial = ++g_copy_serial;
            end_badge_frame();
            g_last_xfb = dest;
            g_last_xfb_serial = c.serial;
            g_xfb_count++;
            c.frame = g_xfb_count;
            g_frames_done.store(g_xfb_count, std::memory_order_relaxed);
            log_slow_frame();
        }
    } else {
        uint32_t v = (ctrl >> 3) & 15;
        uint32_t fmt = (v >> 1) | ((v & 1) << 3);
        bool half = ctrl & (1u << 9);
        bool intensity = ctrl & (1u << 15);
        bool depth = (bp(0x43) & 7) == 3;
        int mode = 0;
        if (depth) {
            switch (fmt) {
            case 0: case 1: case 8: mode = 1; break;  // Z4 / Z8 (high byte)
            case 9: mode = 2; break;                  // Z8M
            case 10: mode = 3; break;                 // Z8L
            case 2: case 3: mode = 4; break;          // Z16 (A = high, I = mid)
            case 11: mode = 6; break;                 // Z16 reversed (A = mid, I = high)
            case 12: mode = 5; break;                 // Z16L (A = mid, I = low)
            default: mode = 0; break;                 // Z24X8
            }
        } else if (intensity && fmt <= 3) {
            mode = (fmt == 0 || fmt == 1) ? 1 : 2;
        } else {
            switch (fmt) {
            case 0: case 1: mode = 3; break;  // R4, R8
            case 2: case 3: mode = 4; break;  // RA4, RA8
            case 4: mode = 10; break;         // RGB565
            case 7: mode = 5; break;          // A8
            case 9: mode = 6; break;          // G8
            case 10: mode = 7; break;         // B8
            case 11: mode = 8; break;         // RG8
            case 12: mode = 9; break;         // GB8
            default: mode = 0; break;         // RGB5A3, RGBA8
            }
        }
        int tw = half ? std::max(1, sw / 2) : sw, th = half ? std::max(1, sh / 2) : sh;
        int pw = tw * g_scale, ph = th * g_scale;
        CopyTex& c = g_tex_copies[dest];
        if (!c.tex || c.pw != pw || c.ph != ph) {
            if (c.tex) { glDeleteTextures(1, &c.tex); glDeleteFramebuffers(1, &c.fbo); }
            c.tex = make_tex(pw, ph, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, config::s.bilinear_copies);
            c.fbo = fbo_for(c.tex);
            c.pw = pw; c.ph = ph;
        }
        c.w = tw; c.h = th;
        glBindFramebuffer(GL_FRAMEBUFFER, c.fbo);
        glViewport(0, 0, pw, ph);
        glUseProgram(g_copy_prog);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_efb.read_color);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, g_efb.read_depth);
        glUniform4f(g_copy_u_rect, (float)sx / kEfbW, (float)sy / kEfbH, (float)sw / kEfbW, (float)sh / kEfbH);
        glUniform1i(g_copy_u_mode, mode);
        glUniform1i(g_copy_u_depth, depth ? 1 : 0);
        // Precision of the target format: R4/I4 (0), RA4/IA4 (2), RGB565 (4), RGB5A3 (5).
        int quant = 0;
        if (!depth) quant = (fmt == 0 || fmt == 2) ? 1 : fmt == 4 ? 2 : fmt == 5 ? 3 : 0;
        glUniform1i(g_copy_u_quant, quant);
        bool shadow_map = quant == 1 && fmt == 0 && intensity && !half;
        glUniform3i(g_copy_u_soft, shadow_map ? g_scale : 0, pw, ph);
        glUniform2i(g_copy_u_src, sx * g_scale, sy * g_scale);
        glBindVertexArray(g_empty_vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        c.serial = ++g_copy_serial;
    }

    // Clear the source rectangle.
    if (ctrl & (1u << 11)) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
        glEnable(GL_SCISSOR_TEST);
        glScissor(sx * g_scale, sy * g_scale, sw * g_scale, sh * g_scale);
        uint32_t cm = bp(0x41), zm = bp(0x40);
        bool cu = cm & 8, au = cm & 16, zu = zm & 16;
        GLbitfield mask = 0;
        if (cu || au) {
            glColorMask(cu, cu, cu, au || !efb_has_alpha());
            uint32_t ar = bp(0x4F), gb = bp(0x50);
            float a = efb_has_alpha() ? ((ar >> 8) & 255) / 255.0f : 1.0f;
            glClearColor((ar & 255) / 255.0f, ((gb >> 8) & 255) / 255.0f, (gb & 255) / 255.0f, a);
            mask |= GL_COLOR_BUFFER_BIT;
        }
        if (zu) {
            glDepthMask(GL_TRUE);
            glClearDepth((bp(0x51) & 0xFFFFFF) / 16777215.0);
            mask |= GL_DEPTH_BUFFER_BIT;
        }
        if (mask) glClear(mask);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
    if (to_xfb && g_efb_dirty && !g_xfb_override) {
        g_efb_dirty = false;
        destroy_efb();
        g_scale = config::s.render_scale;
        create_efb();
    }
}

void load_tlut(uint32_t v) {
    uint32_t src = (bp(0x64) & 0xFFFFFF) << 5;
    uint32_t tmem = (v & 0x3FF) << 9;
    uint32_t bytes = ((v >> 10) & 0x7FF) * 32;
    if (!mem::valid_phys(src, bytes) || tmem + bytes > g_tmem.size()) return;
    memcpy(g_tmem.data() + tmem, mem::phys(src), bytes);
}

// Draws a range of the vertex stream with a GX primitive type.
void draw_range(uint32_t prim, GLint first, uint32_t count) {
    switch (prim) {
    case 0: case 1:  // quads (static index pattern, see setup_vertex_layout)
        glDrawElementsBaseVertex(GL_TRIANGLES, (GLsizei)(count / 4 * 6), GL_UNSIGNED_INT, nullptr, first);
        break;
    case 2: glDrawArrays(GL_TRIANGLES, first, (GLsizei)count); break;
    case 3: glDrawArrays(GL_TRIANGLE_STRIP, first, (GLsizei)count); break;
    case 4: glDrawArrays(GL_TRIANGLE_FAN, first, (GLsizei)count); break;
    case 5: glDrawArrays(GL_LINES, first, (GLsizei)count); break;
    case 6: glDrawArrays(GL_LINE_STRIP, first, (GLsizei)count); break;
    default: glDrawArrays(GL_POINTS, first, (GLsizei)count); break;
    }
}

// SKATEIT_LOG_CAMERA=file: time, camera position and view direction of every
// gameplay frame shown, to check game speed and smoothness.
FILE* camera_log() {
    static FILE* f = getenv("SKATEIT_LOG_CAMERA") ? fopen(getenv("SKATEIT_LOG_CAMERA"), "w") : nullptr;
    return f;
}
void log_blend_camera(double at_ns, const float (*v0)[4], const float (*v1)[4], float a) {
    FILE* f = camera_log();
    if (!f) return;
    fprintf(f, "%.6f", at_ns / 1e9);
    auto eye = [](const float (*m)[4], int c) {
        return -((double)m[0][c] * m[0][3] + (double)m[1][c] * m[1][3] + (double)m[2][c] * m[2][3]);
    };
    for (int c = 0; c < 3; c++) fprintf(f, " %.5f", eye(v0, c) + (eye(v1, c) - eye(v0, c)) * a);
    for (int c = 0; c < 3; c++) fprintf(f, " %.6f", v0[2][c] + (v1[2][c] - v0[2][c]) * a);
    fprintf(f, "\n");
}

CopyTex* g_shown = nullptr;  // menus: the picture last shown

// Screenshots: requested by the game thread, taken by the output thread.
std::string g_shot_request;
std::mutex g_shot_mutex;
std::atomic<int> g_shots_in_flight{0};
void save_window_png(const std::string& path);
void draw_frame(CopyTex* c, GLuint vao);

#include "output.inl"

#include "interp.inl"
#include "cursor.inl"

}  // namespace

// ---------------------------------------------------------------- interface

void init() {}

void cp_written(uint8_t, uint32_t) {}
void xf_written(uint32_t addr, uint32_t v) {
    g_uni_dirty = true;
    xf_uniform(addr, v);
}

void bp_written(uint8_t reg, uint32_t, uint32_t v) {
    g_uni_dirty = true;
    g_bp_dirty = true;
    if (!g_ready) return;
    if (reg >= 0xE0 && reg <= 0xE7) {
        int idx = (reg - 0xE0) / 2;
        bool konst = v & (1u << 23);
        auto s11 = [](uint32_t x) { return (int32_t)((x & 0x7FF) ^ 0x400) - 0x400; };
        int32_t(*dst)[4] = konst ? g_tev_konst : g_tev_reg;
        if (!(reg & 1)) {
            dst[idx][0] = s11(v);
            dst[idx][3] = s11(v >> 12);
        } else {
            dst[idx][2] = s11(v);
            dst[idx][1] = s11(v >> 12);
        }
        return;
    }
    switch (reg) {
    case 0x52:
        efb_copy(v);
        if (v & (1u << 14)) late_cursor::picture_done(&g_xfb_copies[g_last_xfb]);
        blend::record_copy(v);
        break;
    case 0x65: load_tlut(v); break;
    default: break;
    }
}

// The cache entry of a draw, or null if it isn't cacheable. `store`: found
// unchanged for the first time, decode it and keep the result.
static GeoEntry* geo_lookup(const uint8_t* data, uint32_t count, int vat, uint32_t stride, bool& store) {
    uint64_t key = hash_fast(data, (size_t)count * stride) ^ vtxload::format_key(vat) * 31 ^ (uint64_t)count << 48;
    if (g_geo.size() > 20000) {
        blend::g_recording = false;  // (this frame's recorded draws refer to it)
        g_geo.clear();
        g_geo_used = 0;
    }
    auto [it, fresh] = g_geo.try_emplace(key);
    GeoEntry& e = it->second;
    if (fresh) e.ranges = vtxload::array_ranges(data, count, vat, e.range);
    if (e.ranges < 0) return nullptr;
    if (e.changes >= 3) {  // changes all the time; look again later
        if (++e.retry < 200) return nullptr;
        e.retry = 0;
        e.changes = 2;
    }
    uint64_t h = 1;
    for (int i = 0; i < e.ranges; i++) h = h * 0x100000001B3ull ^ hash_fast(mem::phys(e.range[i].addr), e.range[i].len);
    if (fresh || h != e.arrays) {
        if (!fresh) e.changes++;
        e.arrays = h;
        e.first = -1;  // (its old space is reclaimed when the cache is reset)
        return nullptr;
    }
    if (e.first >= 0) return &e;
    size_t need = (size_t)count * sizeof(vtxload::HostVertex);
    if (g_geo_used + need > kGeoSpace) {
        LOG_DBG("render: geometry cache reset (%zu draws)", g_geo.size());
        blend::g_recording = false;
        g_geo.clear();
        g_geo_used = 0;
        return nullptr;
    }
    e.first = (GLint)(g_geo_used / sizeof(vtxload::HostVertex));
    g_geo_used += need;
    e.changes = 0;
    store = true;
    return &e;
}

void draw(uint32_t prim, int vat, uint32_t count, const uint8_t* data, uint32_t stride) {
    if (!g_ready || count == 0) return;
    vtxload::Present pr{};
    GeoEntry* geo = nullptr;
    bool geo_store = false;
    if (count >= 48 && g_cap == CAP_OFF && !(xf(0x1026) & 1)) {
        g_geo_draws++;
        geo = geo_lookup(data, count, vat, stride, geo_store);
    }
    bool cached = geo && geo->first >= 0 && !geo_store;
    if (cached) {
        pr = geo->present;
        g_verts.n = 0;
        g_geo_hits++;
    } else {
        g_verts.reserve(count);
        g_verts.n = count;
        vtxload::load(data, count, vat, g_verts.data(), pr);
    }

    ProgKey key;
    make_keys(key, pr);
    // While a new shader is compiled, the object keeps the one it had (its light
    // or shadow setup changed); leaving it out made it flicker. One seen for the
    // first time is left out for those frames, except characters: they are waited for.
    static std::unordered_map<uint64_t, GLuint> last_prog;
    uint64_t object = (uint64_t)(texreg(0x94, 0xB4, 0) & 0xFFFFFF) << 32 ^ (uint64_t)count << 8 ^ (uint64_t)pr.nrm << 1 ^ (xf(0x1026) & 1);
    GLuint before = 0;
    if (auto it = last_prog.find(object); it != last_prog.end()) before = it->second;
    bool in_game = blend::wanted(), character = pr.nrm && !geo;
    GLuint prog = get_program(key, in_game && (before || (!(xf(0x1026) & 1) && !character)), in_game ? (character ? 60 : 3) : 0);
    if (prog) {
        if (prog != before) {
            if (last_prog.size() > 20000) last_prog.clear();
            last_prog[object] = prog;
        }
    } else {
        prog = before;
    }
    if (!prog) {
        if (geo_store) geo->first = -1;  // (its vertices were not stored)
        return;
    }

    if (g_gl.fbo != g_efb.fbo) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
        g_gl.fbo = g_efb.fbo;
    }
    if (g_gl.prog != prog) {
        glUseProgram(prog);
        g_gl.prog = prog;
    }
    if (g_uni_dirty) {
        g_uni_dirty = false;
        if (g_bp_dirty) {
            g_bp_dirty = false;
            fill_bp_uniforms();
        }
        size_t off = g_ustream.put(&g_uni, sizeof(g_uni), (size_t)g_ubo_align);
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_ustream.buf, (GLintptr)off, sizeof(g_uni));
        blend::g_uni_off = off;
        blend::g_uni_serial++;
    }

    // Textures referenced by enabled TEV stages.
    uint32_t used = 0;
    for (uint32_t s = 0; s < key.fs.num_stages; s++) {
        uint32_t tref = (key.fs.tref[s / 2] >> ((s & 1) * 12)) & 0xFFF;
        if (tref & 0x40) used |= 1u << (tref & 7);
    }
    for (uint32_t i = 0; i < key.fs.num_ind; i++) used |= 1u << ((key.fs.ind_ref >> (6 * i)) & 7);  // indirect maps
    for (int m = 0; m < 8; m++)
        if (used & (1u << m)) bind_texture(m);
    if (prompts::enabled()) {
        apply_prompt_icons(used);
        apply_scheme_art(used);
    }
    for (int m = 0; m < 8; m++)
        if ((used & (1u << m)) && g_map_hash[m] && prompts::is_profile_badge(g_map_hash[m])) note_badge(g_map_hash[m]);

    if (!geo && late_cursor::take(prog, prim, count, used)) return;

    apply_scissor_viewport();
    apply_pipeline_state();
    GLuint cap_query = 0;
    if (g_cap == CAP_ON) {
        cap_draw(prim, vat, count, key, g_verts.data());
        glGenQueries(1, &cap_query);
        glBeginQuery(GL_SAMPLES_PASSED, cap_query);
    }

    bind_vao(geo ? g_geo_vao : g_vao);
    static uint64_t cam_frame = ~0ull;
    if (camera_log() && !cached && !blend::wanted() && cam_frame != g_xfb_count && count > 5000 && !(xf(0x1026) & 1)) {
        cam_frame = g_xfb_count;
        const float(*m)[4] = &g_uni.xf_mtx[g_verts[0].mtx[0]];
        log_blend_camera((double)SDL_GetTicksNS(), m, m, 1.0f);
    }
    constexpr size_t kVs = sizeof(vtxload::HostVertex);
    GLint first;
    if (geo && geo_store) {
        glBindBuffer(GL_ARRAY_BUFFER, g_geo_buf);
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)((size_t)geo->first * kVs), (GLsizeiptr)(count * kVs), g_verts.data());
        glBindBuffer(GL_ARRAY_BUFFER, g_vstream.buf);
        geo->present = pr;
        geo->row = g_verts[0].mtx[0];
        for (int i = 0; i < blend::kSamples; i++) memcpy(geo->sample[i], g_verts[(size_t)i * (count - 1) / (blend::kSamples - 1)].pos, 12);
    }
    if (geo) first = geo->first;
    else first = (GLint)(g_vstream.put(g_verts.data(), count * kVs, kVs) / kVs);
    draw_range(prim, first, count);
    blend::record_draw(prog, prim, count, first, used, pr.nrm, geo, key.vs);
    if (cap_query) {
        glEndQuery(GL_SAMPLES_PASSED);
        GLuint samples = 0;
        glGetQueryObjectuiv(cap_query, GL_QUERY_RESULT, &samples);
        // First vertex in view space via its position matrix.
        const vtxload::HostVertex& v = g_verts[0];
        int pi = v.mtx[0];
        float vp[3];
        for (int r = 0; r < 3; r++)
            vp[r] = f32(xf(pi * 4 + r * 4)) * v.pos[0] + f32(xf(pi * 4 + r * 4 + 1)) * v.pos[1] +
                    f32(xf(pi * 4 + r * 4 + 2)) * v.pos[2] + f32(xf(pi * 4 + r * 4 + 3));
        if (g_cap_log)
            fprintf(g_cap_log, "   => samples %u  mtx %d view %.1f,%.1f,%.1f  proj %s %.3f %.3f %.3f %.3f %.3f %.3f\n", samples,
                    pi, vp[0], vp[1], vp[2], (xf(0x1026) & 1) ? "ortho" : "persp", f32(xf(0x1020)), f32(xf(0x1021)),
                    f32(xf(0x1022)), f32(xf(0x1023)), f32(xf(0x1024)), f32(xf(0x1025)));
        glDeleteQueries(1, &cap_query);
    }
}

void invalidate_vertex_cache() {}
void flush() {}

// The game stopped drawing although interrupts still arrive (this runs in one):
// log where it is stuck, once per hang, so the log of a freeze is useful.
static void watch_for_hang() {
    static uint64_t frames = 0, since = 0;
    static int dumps = 0;
    uint64_t f = g_frames_done.load(std::memory_order_relaxed), t = SDL_GetTicksNS();
    if (f != frames || !since) {
        frames = f;
        since = t;
        dumps = 0;
        return;
    }
    if (f < 300 || dumps >= 3 || t - since < 3000000000ull + (uint64_t)dumps * 700000000ull) return;
    if (!dumps) LOG_ERR("game: no new frame for 3 s, logging what the game is doing");
    dumps++;
    g_dump_request = 1;
    g_irq_pending = 1;
}

// Game thread, per retrace: window/input events here (SDL wants them on the
// thread that created the window), the frame itself on the render thread.
static void on_vblank() {
    poll_events();
    watch_for_hang();
    gx::submit_present(hw::vi::xfb_address());
}

void gpu_thread_begin() {
    if (!SDL_GL_MakeCurrent(g_render_window, g_ctx)) LOG_ERR("render: GL context not available on the render thread: %s", SDL_GetError());
}
void gpu_thread_end() {
    stop_shader_thread();
    SDL_GL_MakeCurrent(g_render_window, nullptr);
    output::stop();
}
double display_hz() {
    if (!g_window) return 60.0;
    const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_window));
    return m && m->refresh_rate > 1.0f ? (double)m->refresh_rate : 60.0;
}
void stop() {
    gx::stop_gpu_thread();
    stop_shader_thread();  // (still running without a render thread)
    output::stop();
}

namespace {

// Final presentation: XFB -> window, with optional edge smoothing.
const char* kPresentVS = R"(#version 330 core
out vec2 v_uv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    v_uv = vec2(p.x, 1.0 - p.y);  // XFB rows are top-first
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Edge-directed smoothing in the spirit of FXAA: blend along the local edge
// direction where luma contrast is high.
const char* kPresentFS = R"(#version 330 core
uniform sampler2D u_tex;
uniform vec2 u_texel;
uniform int u_aa;
in vec2 v_uv;
out vec4 o;
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
void main() {
    vec3 c = texture(u_tex, v_uv).rgb;
    if (u_aa == 0) { o = vec4(c, 1.0); return; }
    float lnw = luma(texture(u_tex, v_uv + vec2(-1.0, -1.0) * u_texel).rgb);
    float lne = luma(texture(u_tex, v_uv + vec2( 1.0, -1.0) * u_texel).rgb);
    float lsw = luma(texture(u_tex, v_uv + vec2(-1.0,  1.0) * u_texel).rgb);
    float lse = luma(texture(u_tex, v_uv + vec2( 1.0,  1.0) * u_texel).rgb);
    float lm = luma(c);
    float lo = min(lm, min(min(lnw, lne), min(lsw, lse)));
    float hi = max(lm, max(max(lnw, lne), max(lsw, lse)));
    if (hi - lo < max(0.04, hi * 0.12)) { o = vec4(c, 1.0); return; }
    vec2 dir = vec2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));
    float reduce = max((lnw + lne + lsw + lse) * 0.03125, 1.0 / 128.0);
    float scale = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * scale, vec2(-8.0), vec2(8.0)) * u_texel;
    vec3 a = 0.5 * (texture(u_tex, v_uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                    texture(u_tex, v_uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 b = a * 0.5 + 0.25 * (texture(u_tex, v_uv - dir * 0.5).rgb + texture(u_tex, v_uv + dir * 0.5).rgb);
    float lb = luma(b);
    o = vec4((lb < lo || lb > hi) ? a : b, 1.0);
}
)";

GLuint g_present_prog = 0;
GLint g_present_u_texel = -1, g_present_u_aa = -1;
uint64_t g_last_swap_ns = 0;

uint64_t now_ns() { return SDL_GetTicksNS(); }

// The window: the picture, scaled to fit, and the settings menu.
void draw_frame(CopyTex* c, GLuint vao) {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(g_window, &ww, &wh);
    int dx = 0, dy = 0, dw = ww, dh = wh;
    if (config::s.aspect != config::ASPECT_STRETCH) {
        float aspect = config::s.aspect == config::ASPECT_4_3 ? 4.0f / 3.0f : 16.0f / 9.0f;
        dh = (int)(ww / aspect);
        if (dh > wh) { dh = wh; dw = (int)(wh * aspect); }
        dx = (ww - dw) / 2;
        dy = (wh - dh) / 2;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, ww, wh);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (c && c->tex) {
        glViewport(dx, dy, dw, dh);
        glUseProgram(g_present_prog);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, c->tex);
        glUniform2f(g_present_u_texel, 1.0f / (float)c->pw, 1.0f / (float)c->ph);
        glUniform1i(g_present_u_aa, config::s.fxaa ? 1 : 0);
        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glViewport(0, 0, ww, wh);
    overlay::render();
}

}  // namespace

namespace {
void save_window_png(const std::string& path) {
    int ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(g_window, &ww, &wh);
    auto px = std::make_shared<std::vector<uint8_t>>((size_t)ww * wh * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px->data());
    // Encode on a worker thread; the game thread must not stall.
    g_shots_in_flight++;
    std::thread([px, ww, wh, path] {
        std::vector<uint8_t> flipped(px->size());
        for (int y = 0; y < wh; y++)
            memcpy(&flipped[(size_t)y * ww * 4], &(*px)[(size_t)(wh - 1 - y) * ww * 4], (size_t)ww * 4);
        if (SDL_Surface* surf = SDL_CreateSurfaceFrom(ww, wh, SDL_PIXELFORMAT_ABGR8888, flipped.data(), ww * 4)) {
            if (!SDL_SavePNG(surf, path.c_str())) LOG_WARN("render: screenshot failed: %s", SDL_GetError());
            SDL_DestroySurface(surf);
        }
        g_shots_in_flight--;
    }).detach();
}
}  // namespace

// Lets pending screenshot writes finish before the process exits.
void wait_screenshots() {
    auto pending = [] {
        std::lock_guard<std::mutex> lk(g_shot_mutex);
        return !g_shot_request.empty();
    };
    // Called on the game thread, which also queues the presentations: queue
    // one so a pending request is taken.
    if (pending()) gx::submit_present(hw::vi::xfb_address());
    for (int i = 0; i < 500 && (pending() || g_shots_in_flight.load() > 0); i++) SDL_Delay(10);
}

void request_screenshot(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_shot_mutex);
    g_shot_request = path;
}
bool profile_icon_screen() { return SDL_GetTicksNS() < g_icon_screen_until_ns.load(std::memory_order_relaxed); }
void request_capture(const std::string& dir) { g_cap_dir = dir; g_cap = CAP_ARMED; }

void apply_settings() {
    if (!g_ready) return;
    g_widescreen = config::s.aspect != config::ASPECT_4_3;
    if (config::s.render_scale != g_scale || std::min(config::s.msaa, 8) != g_efb.samples) g_efb_dirty = true;
}

// Main thread, main context current: gives the window to the output thread and
// moves the main context to a hidden window.
static void start_output() {
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    SDL_GLContext ctx = SDL_GL_CreateContext(g_window);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    SDL_Window* hidden = ctx ? SDL_CreateWindow("Skate It render", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN) : nullptr;
    bool ok = hidden && SDL_GL_MakeCurrent(hidden, g_ctx) && glGetString(GL_VERSION) && SDL_GL_MakeCurrent(g_window, ctx) &&
              glGetString(GL_VERSION);
    if (!ok) {
        LOG_WARN("render: no output thread, frames are not blended: %s", SDL_GetError());
        SDL_GL_MakeCurrent(g_window, g_ctx);
        if (ctx) SDL_GL_DestroyContext(ctx);
        if (hidden) SDL_DestroyWindow(hidden);
        g_render_window = g_window;
        overlay::init(g_window, g_ctx);
        return;
    }
    overlay::init(g_window, ctx);  // (drawn by the output thread)
    g_render_window = hidden;
    SDL_GL_MakeCurrent(hidden, g_ctx);
    using Query = unsigned (SDLCALL*)(void*, void*, int, int*);
    int prio = 0;
    if (auto q = (Query)SDL_EGL_GetProcAddress("eglQueryContext")) q(SDL_EGL_GetCurrentDisplay(), g_ctx, 0x3100, &prio);
    LOG_INFO("render: output thread started, GPU priority %s", prio == 0x3101 ? "high" : "normal");
    output::g_ctx = ctx;
    output::g_thread = std::thread(output::thread_main);
}

// The GPU serves the game before background programs, where the driver allows
// it (EGL_IMG_context_priority; a wish, never an error where supported).
static SDL_EGLint* SDLCALL context_attributes(void*, SDL_EGLDisplay, SDL_EGLConfig) {
    auto* a = (SDL_EGLint*)SDL_malloc(3 * sizeof(SDL_EGLint));
    if (a) a[0] = 0x3100 /* EGL_CONTEXT_PRIORITY_LEVEL_IMG */, a[1] = 0x3101 /* HIGH */, a[2] = 0x3038 /* EGL_NONE */;
    return a;
}

bool create_window(int width, int height, bool fullscreen) {
    app_icon::set_metadata();
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        // e.g. Wayland with no active output: try the other video drivers.
        LOG_WARN("SDL video init failed: %s; trying other video drivers", SDL_GetError());
        bool ok = false;
        for (int i = 0; i < SDL_GetNumVideoDrivers() && !ok; i++) {
            const char* drv = SDL_GetVideoDriver(i);
            if (!strcmp(drv, "offscreen") || !strcmp(drv, "dummy")) continue;
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, drv);
            ok = SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
            if (ok) LOG_INFO("render: using video driver '%s'", drv);
        }
        if (!ok) {
            LOG_ERR("SDL video init failed: %s", SDL_GetError());
            return false;
        }
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    Uint64 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                   (fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
    g_window = SDL_CreateWindow("Skate It", width, height, flags);
    if (!g_window) {
        LOG_ERR("window creation failed: %s", SDL_GetError());
        return false;
    }
    app_icon::apply(g_window);
    SDL_EGL_SetAttributeCallbacks(nullptr, nullptr, context_attributes, nullptr);
    g_ctx = SDL_GL_CreateContext(g_window);
    if (!g_ctx) {
        SDL_EGL_SetAttributeCallbacks(nullptr, nullptr, nullptr, nullptr);
        g_ctx = SDL_GL_CreateContext(g_window);
    }
    if (!g_ctx) {
        LOG_ERR("OpenGL 3.3 context creation failed: %s", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(g_window, g_ctx);
    if (!gl::load([](const char* n) { return reinterpret_cast<void*>(SDL_GL_GetProcAddress(n)); })) return false;
    g_has_aniso = SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic") ||
                  SDL_GL_ExtensionSupported("GL_ARB_texture_filter_anisotropic");
    g_scale = config::s.render_scale;
    LOG_INFO("render: %s / %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));

    create_efb();
    glGenBuffers(1, &g_ubo);
    glGenBuffers(1, &g_vbo);
    glGenBuffers(1, &g_ibo);
    glGenVertexArrays(1, &g_vao);
    glGenVertexArrays(1, &g_empty_vao);
    setup_vertex_layout();
    memset(g_tev_reg, 0, sizeof(g_tev_reg));
    memset(g_tev_konst, 0, sizeof(g_tev_konst));

    GLuint vs = compile(GL_VERTEX_SHADER, kCopyVS), fs = compile(GL_FRAGMENT_SHADER, kCopyFS);
    if (!vs || !fs) return false;
    g_copy_prog = link(vs, fs, false);
    glUseProgram(g_copy_prog);
    glUniform1i(glGetUniformLocation(g_copy_prog, "u_color"), 0);
    glUniform1i(glGetUniformLocation(g_copy_prog, "u_depth"), 1);
    g_copy_u_rect = glGetUniformLocation(g_copy_prog, "u_rect");
    g_copy_u_mode = glGetUniformLocation(g_copy_prog, "u_mode");
    g_copy_u_depth = glGetUniformLocation(g_copy_prog, "u_is_depth");
    g_copy_u_quant = glGetUniformLocation(g_copy_prog, "u_quant");
    g_copy_u_soft = glGetUniformLocation(g_copy_prog, "u_soft");
    g_copy_u_src = glGetUniformLocation(g_copy_prog, "u_src");

    vs = compile(GL_VERTEX_SHADER, kPresentVS);
    fs = compile(GL_FRAGMENT_SHADER, kPresentFS);
    if (!vs || !fs) return false;
    g_present_prog = link(vs, fs, false);
    glUseProgram(g_present_prog);
    glUniform1i(glGetUniformLocation(g_present_prog, "u_tex"), 0);
    g_present_u_texel = glGetUniformLocation(g_present_prog, "u_texel");
    g_present_u_aa = glGetUniformLocation(g_present_prog, "u_aa");

    // Debug: SKATEIT_DUMP_PROMPTS=<dir> writes the generated prompt icons as PNGs.
    if (const char* dir = getenv("SKATEIT_DUMP_PROMPTS")) {
        for (int i = 1; i < prompts::ICON_COUNT; i++) {
            for (int which = 0; which < 2; which++) {
                const prompts::Image& im = which ? prompts::mask((prompts::Icon)i) : prompts::color((prompts::Icon)i);
                if (SDL_Surface* sf = SDL_CreateSurfaceFrom(im.w, im.h, SDL_PIXELFORMAT_ABGR8888, (void*)im.rgba.data(), im.w * 4)) {
                    std::string path = std::string(dir) + "/" + prompts::name((prompts::Icon)i) + (which ? "_mask.png" : ".png");
                    SDL_SavePNG(sf, path.c_str());
                    SDL_DestroySurface(sf);
                }
            }
        }
    }
    start_shader_thread();
    load_shader_cache();
    start_output();
    host_input::init();
    hw::on_vblank = on_vblank;
    profiler::snapshot_maps();
    g_ready = true;
    apply_settings();
    // The render thread takes over the GL context.
    if (!getenv("SKATEIT_GX_SYNC")) SDL_GL_MakeCurrent(g_render_window, nullptr);
    gx::start_gpu_thread();
    return true;
}

static void log_stats() {
    static uint64_t t0 = 0, xfb0 = 0, pres0 = 0, ax0 = 0, under0 = 0, draws0 = 0, idle0 = 0, late0 = 0, stale0 = 0, axlate0 = 0, auxrep0 = 0, outrep0 = 0;
    uint64_t presented = output::g_shown_count.load(std::memory_order_relaxed);
    uint64_t t = SDL_GetTicksNS();
    if (!t0) t0 = t;
    if (t - t0 < 5000000000ull) return;
    double sec = (t - t0) / 1e9;
    uint64_t xfb = g_xfb_count, ax_frames = ax::g_frames, under = audio::g_underruns, draws = gx::stats.draws;
    uint64_t idle = cpu::g_idle_ns;
    LOG_INFO("perf: game %.1f fps (cpu idle %.0f%%), shown %.1f fps, %.0f draws/frame, %zu shaders | audio %.0f%% speed, "
             "queue %d ms, %llu underruns, %llu late (max %.1f ms), %llu stale (aux %llu, ax %llu), %llu ax late, %llu voices",
             (xfb - xfb0) / sec, (idle - idle0) / 1e9 / sec * 100, (presented - pres0) / sec,
             (xfb - xfb0) ? (double)(draws - draws0) / (xfb - xfb0) : 0.0,
             g_programs.size(), (ax_frames - ax0) / sec / (32000.0 / 96) * 100, audio::queue_ms(),
             (unsigned long long)(under - under0), (unsigned long long)(audio::g_late_blocks - late0),
             audio::g_max_late_us / 1000.0, (unsigned long long)(audio::g_stale_blocks - stale0),
             (unsigned long long)(ax::g_aux_repeats - auxrep0), (unsigned long long)(ax::g_out_repeats - outrep0),
             (unsigned long long)(ax::g_assert_count - axlate0), (unsigned long long)ax::g_voices);
    if (cpu::g_timing) {
        LOG_INFO("timing: geometry cache: %.0f%% of draws, %zu entries, %.0f MB", 100.0 * (double)g_geo_hits / (double)std::max<uint64_t>(1, g_geo_draws),
                 g_geo.size(), (double)g_geo_used / 1048576.0);
        g_geo_hits = g_geo_draws = 0;
        LOG_INFO("timing: blending: commands %.1f ms, blended frame %.2f ms, GPU %.1f + %.1f ms, delay %.1f ms, %.0f fps wanted, "
                 "%llu blended, %llu skipped, %llu cuts, %llu repeated and %llu double steps",
                 blend::g_parse_ns / 1e6, blend::g_replay_ns / 1e6, blend::g_gpu_main.ns / 1e6, blend::g_gpu_blend.ns / 1e6,
                 blend::g_delay / 1e6, blend::g_load.rate > 0 ? blend::g_load.rate : blend::g_rate.load(),
                 (unsigned long long)blend::g_blended, (unsigned long long)output::g_skipped.load(),
                 (unsigned long long)blend::g_cuts, (unsigned long long)blend::g_repeats, (unsigned long long)blend::g_doubles);
        static uint64_t prev[cpu::T_COUNT] = {}, prevc[cpu::T_COUNT] = {};
        double ms[cpu::T_COUNT], n[cpu::T_COUNT];
        for (int i = 0; i < cpu::T_COUNT; i++) {
            ms[i] = (cpu::g_time_ns[i] - prev[i]) / 1e6 / sec; prev[i] = cpu::g_time_ns[i];
            n[i] = (cpu::g_count[i] - prevc[i]) / sec; prevc[i] = cpu::g_count[i];
        }
        LOG_INFO("timing (ms per second): sim %.0f (%.0f steps), presentation %.0f (%.0f calls; gx %.0f inside), present %.0f, idle %.0f",
                 ms[cpu::T_SIM], n[cpu::T_SIM], ms[cpu::T_PRES], n[cpu::T_PRES], ms[cpu::T_GX], ms[cpu::T_PRESENT], (idle - idle0) / 1e6 / sec);
        static uint64_t d0 = 0, e0 = 0, c0 = 0;
        LOG_INFO("timing: irq checks %.0f/s, decrementer %.0f/s, external %.0f/s", (cpu::g_irq_checks - c0) / sec,
                 (cpu::g_irq_dec - d0) / sec, (cpu::g_irq_ext - e0) / sec);
        d0 = cpu::g_irq_dec; e0 = cpu::g_irq_ext; c0 = cpu::g_irq_checks;
    }
    axlate0 = ax::g_assert_count;
    auxrep0 = ax::g_aux_repeats;
    outrep0 = ax::g_out_repeats;
    late0 = audio::g_late_blocks;
    stale0 = audio::g_stale_blocks;
    audio::g_max_late_us = 0;
    idle0 = idle;
    t0 = t; xfb0 = xfb; pres0 = presented; ax0 = ax_frames; under0 = under; draws0 = draws;
}

// Between game frames: read the mouse / stick and show the picture again if
// the cursor moved, up to the FPS cap.
void menu_poll() {
    static uint64_t last = 0;
    if (!g_ready || !gx::threaded() || !late_cursor::g_visible.load(std::memory_order_relaxed)) return;
    double hz = config::s.fps_cap > 0 ? std::min(config::s.fps_cap, 240) : 240;
    if (config::s.vsync) hz = std::min(hz, display_hz());
    if (hz < 70) return;  // the game's own frames are enough
    uint64_t t = SDL_GetTicksNS();
    if (t - last < (uint64_t)(1e9 / hz)) return;
    last = t;
    poll_events();
    gx::submit_present(hw::vi::xfb_address());
}
void set_blend_rate(double hz) { blend::g_rate.store(hz, std::memory_order_relaxed); }

void present(uint32_t xfb_phys) {
    if (!g_ready) return;
    cpu::ScopedTime st(cpu::T_PRESENT);
    if (!gx::threaded()) poll_events();
    log_stats();
    if (blend::active()) return;  // blended frames are on their way
    // Prefer the XFB the VI scans out; fall back to the latest display copy.
    CopyTex* c = nullptr;
    auto it = g_xfb_copies.find(xfb_phys & 0x1FFFFFE0);
    // A copy at the scanned-out address that is several frames older than
    // the newest one is stale (the game copied elsewhere, e.g. with another
    // buffer layout): showing it flashed old frames such as the title screen.
    if (it != g_xfb_copies.end() && it->second.frame + 4 >= g_xfb_count) c = &it->second;
    else if (g_last_xfb_serial) c = &g_xfb_copies[g_last_xfb];
    bool fresh = c && c->tex && c->serial != g_presented_serial;
    bool cursor_moved = !fresh && g_shown && late_cursor::moved(g_shown);
    if (!fresh && !cursor_moved) return;  // (the output thread keeps the settings menu alive)
    if (!fresh) c = g_shown;

    // FPS cap: frames are shown on a steady schedule of 1/cap; one arriving
    // a little early (timing jitter) still counts for its slot, so a game
    // rate at or just under the cap never loses frames.
    uint64_t t = now_ns();
    int cap = config::s.fps_cap;
    if (cap > 0) {
        uint64_t period = 1000000000ull / (uint64_t)cap;
        if (g_last_swap_ns && t + period / 4 < g_last_swap_ns + period) return;
        g_last_swap_ns = (g_last_swap_ns && t < g_last_swap_ns + 2 * period) ? std::max(t - period / 4, g_last_swap_ns + period) : t;
    } else {
        g_last_swap_ns = t;
    }
    if (fresh) {
        g_presented_serial = c->serial;
        g_shown = c;
        g_frame++;
    }

    CopyTex* out = output::acquire();
    if (!out) return;
    late_cursor::compose(c, *out);
    output::queue(out, SDL_GetTicksNS(), 0, 0);
    invalidate_gl_cache();
    glBindFramebuffer(GL_FRAMEBUFFER, g_efb.fbo);
}

bool poll_events() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            LOG_INFO("window closed");
            config::save();
            begin_exit();
            gx::stop_gpu_thread();
            shutdown();
            finish_exit();
        }
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_F11 && !e.key.repeat) {
            config::s.fullscreen = !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN);
            SDL_SetWindowFullscreen(g_window, config::s.fullscreen);
            config::save();
        }
        if (e.type == SDL_EVENT_WINDOW_RESIZED && e.window.windowID == SDL_GetWindowID(g_window) && !(SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN)) {
            config::s.window_width = e.window.data1;
            config::s.window_height = e.window.data2;
        }
        if (overlay::process_event(e)) continue;
        host_input::handle_event(e);
    }
    overlay::pump();
    host_input::update(g_window);
    return true;
}

void shutdown() {
    stop_shader_thread();
    output::stop();
    if (output::g_ctx) SDL_GL_MakeCurrent(g_window, output::g_ctx);
    overlay::shutdown();
    if (output::g_ctx) SDL_GL_DestroyContext(output::g_ctx);
    output::g_ctx = nullptr;
    if (g_ctx) SDL_GL_DestroyContext(g_ctx);
    if (g_window) SDL_DestroyWindow(g_window);
    g_ctx = nullptr;
    g_window = nullptr;
}

}  // namespace render
