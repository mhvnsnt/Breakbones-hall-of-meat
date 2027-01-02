// Putting finished pictures on screen (included by render_gl.cpp, inside its
// anonymous namespace).
//
// A thread of its own, with its own GL context on the window, does nothing but
// show pictures at the time they are due. The render thread draws them into
// textures of a pool (its context is current on a hidden window) and queues
// them with a fence; it can be busy with the next game frame, or wait for the
// driver, without delaying the picture on screen.
namespace output {

struct Item {
    CopyTex* tex = nullptr;
    GLsync fence = nullptr;
    uint64_t at = 0;       // when to show it (SDL_GetTicksNS)
    uint64_t sched = 0;    // blended frames: `at` without the safety delay (0 = show at once)
    double content = 0;    // game time shown, in simulation steps (log)
    uint64_t ready_ns = 0; // when the GPU had drawn it (log)
};

constexpr int kPool = 18;
CopyTex g_pool[kPool];
std::atomic<bool> g_taken[kPool] = {};

std::mutex g_mutex;
std::condition_variable g_cv;
std::deque<Item> g_queue;
bool g_quit = false;
std::thread g_thread;
SDL_GLContext g_ctx = nullptr;      // current on the game window
std::atomic<uint64_t> g_shown_count{0}, g_skipped{0};

// How long after its undelayed time each recent blended frame was finished.
constexpr int kNeeds = 256;
std::atomic<int32_t> g_need_us[kNeeds] = {};
std::atomic<uint32_t> g_need_n{0};

bool threaded() { return g_ctx != nullptr; }

// ---- render thread ----
CopyTex* acquire() {
    for (int i = 0; i < kPool; i++)
        if (!g_taken[i].load(std::memory_order_acquire)) {
            g_taken[i].store(true, std::memory_order_relaxed);
            return &g_pool[i];
        }
    return nullptr;
}
int free_count() {
    int n = 0;
    for (auto& t : g_taken) n += !t.load(std::memory_order_relaxed);
    return n;
}
void release(CopyTex* c) { g_taken[c - g_pool].store(false, std::memory_order_release); }

void put_on_screen(const Item& it);
void queue(CopyTex* tex, uint64_t at, uint64_t sched, double content) {
    Item it{tex, nullptr, at, sched, content};
    if (!threaded()) {
        put_on_screen(it);
        release(tex);
        return;
    }
    it.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();  // visible to the other context
    std::lock_guard<std::mutex> lk(g_mutex);
    g_queue.push_back(it);
    g_cv.notify_one();
}
bool idle() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_queue.empty();
}

// ---- output thread ----
GLuint g_vao = 0;
bool g_vsync_applied = false, g_vsync_state = false;

void take_shot_request(std::string& path) {
    std::lock_guard<std::mutex> lk(g_shot_mutex);
    path.swap(g_shot_request);
}
bool shot_wanted() {
    std::lock_guard<std::mutex> lk(g_shot_mutex);
    return !g_shot_request.empty();
}

void put_on_screen(const Item& it) {
    bool vs = config::s.vsync;
    if (!g_vsync_applied || vs != g_vsync_state) {
        if (!vs || !SDL_GL_SetSwapInterval(-1)) SDL_GL_SetSwapInterval(vs ? 1 : 0);
        g_vsync_applied = true;
        g_vsync_state = vs;
    }
    if (!g_vao) glGenVertexArrays(1, &g_vao);
    draw_frame(it.tex, g_vao);
    std::string shot;
    take_shot_request(shot);
    if (!shot.empty()) {
        save_window_png(shot);
        LOG_INFO("render: screenshot %s", shot.c_str());
    }
    uint64_t n = g_shown_count.fetch_add(1, std::memory_order_relaxed);
    if (!g_dump_dir.empty() && n % (uint64_t)g_dump_every == 0) {  // debug (--dump-frames)
        char path[1024];
        snprintf(path, sizeof(path), "%s/frame_%06llu.png", g_dump_dir.c_str(), (unsigned long long)n);
        save_window_png(path);
    }
    uint64_t swap0 = SDL_GetTicksNS();
    {
        cpu::ScopedTime st(cpu::T_SWAP);
        SDL_GL_SwapWindow(g_window);
    }
    // SKATEIT_LOG_SHOWN=file: when each blended frame really went to the screen,
    // when it was due, the game time it shows (simulation steps), frames skipped so
    // far, how long the swap took and how late the GPU was done (ms).
    static FILE* lg = getenv("SKATEIT_LOG_SHOWN") ? fopen(getenv("SKATEIT_LOG_SHOWN"), "w") : nullptr;
    if (lg && it.sched)
        fprintf(lg, "%.6f %.6f %.4f %llu %.2f %.2f\n", (double)SDL_GetTicksNS() / 1e9, (double)it.at / 1e9, it.content,
                (unsigned long long)g_skipped.load(std::memory_order_relaxed), (double)(SDL_GetTicksNS() - swap0) / 1e6,
                (double)it.ready_ns / 1e6 - (double)it.at / 1e6);
}

// True once the GPU has drawn the picture.
bool ready(Item& it, uint64_t timeout_ns) {
    if (!it.fence) return true;
    GLenum r = glClientWaitSync(it.fence, 0, timeout_ns);
    if (r == GL_TIMEOUT_EXPIRED) return false;
    glDeleteSync(it.fence);
    it.fence = nullptr;
    it.ready_ns = SDL_GetTicksNS();
    if (it.sched) {
        double us = ((double)SDL_GetTicksNS() - (double)it.sched) / 1e3;
        uint32_t n = g_need_n.load(std::memory_order_relaxed);
        g_need_us[n % kNeeds].store((int32_t)std::clamp(us, -1e6, 1e6), std::memory_order_relaxed);
        g_need_n.store(n + 1, std::memory_order_release);
    }
    return true;
}

void thread_main() {
    if (!SDL_GL_MakeCurrent(g_window, g_ctx)) LOG_ERR("render: output thread has no GL context: %s", SDL_GetError());
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    Item last;                                        // on screen
    std::deque<std::pair<CopyTex*, GLsync>> retired;  // replaced; free once the GPU no longer reads them
    uint64_t last_ns = 0;
    auto retire = [&](CopyTex* c) {
        if (c) retired.push_back({c, glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0)});
    };
    for (;;) {
        while (!retired.empty() && glClientWaitSync(retired.front().second, 0, 0) != GL_TIMEOUT_EXPIRED) {
            glDeleteSync(retired.front().second);
            release(retired.front().first);
            retired.pop_front();
        }
        Item it;
        {
            std::unique_lock<std::mutex> lk(g_mutex);
            if (g_queue.empty() && !g_quit) g_cv.wait_for(lk, std::chrono::milliseconds(4));
            if (g_quit) break;
            if (!g_queue.empty()) {
                it = g_queue.front();
                g_queue.pop_front();
            }
        }
        if (!it.tex) {
            // Nothing new: keep the settings menu alive, take screenshots.
            uint64_t t = SDL_GetTicksNS();
            double hz = config::s.fps_cap > 0 ? std::clamp(config::s.fps_cap, 30, 240) : 120;
            bool menu = overlay::is_visible() && (double)(t - last_ns) > 1e9 / hz;
            bool shot = shot_wanted() && t - last_ns > 40000000ull;
            if (last.tex && (menu || shot)) {
                last.sched = 0;
                put_on_screen(last);
                last_ns = t;
            }
            continue;
        }
        while (!ready(it, 4000000ull)) {
            std::lock_guard<std::mutex> lk(g_mutex);
            if (g_quit) break;
        }
        // Late: go straight to the newest picture that is due and finished.
        for (;;) {
            std::unique_lock<std::mutex> lk(g_mutex);
            if (g_queue.empty() || g_queue.front().at > SDL_GetTicksNS()) break;
            if (!ready(g_queue.front(), 0)) break;
            CopyTex* old = it.tex;
            it = g_queue.front();
            g_queue.pop_front();
            lk.unlock();
            g_skipped.fetch_add(1, std::memory_order_relaxed);
            release(old);  // (never shown)
        }
        uint64_t t = SDL_GetTicksNS();
        if (it.at > t) SDL_DelayPrecise(std::min<uint64_t>(it.at - t, 100000000ull));
        put_on_screen(it);
        last_ns = SDL_GetTicksNS();
        retire(last.tex);
        last = it;
    }
    SDL_GL_MakeCurrent(g_window, nullptr);
}

void stop() {
    if (!g_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_quit = true;
        g_cv.notify_one();
    }
    g_thread.join();
}

}  // namespace output
