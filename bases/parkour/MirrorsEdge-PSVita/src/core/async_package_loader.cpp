#include "core/native_thread.h"
#include "engine_clock.h"
#include "core/thread_layout.h"
#include "async_package_loader.h"
#include "package_load_context.h"
#include "level_collision.h"
#include "detmath.h"
#include "exit_step.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <utility>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace amr {
namespace {
uint64_t now() {
    return engine_clock_us();
}
class Signal {
public:
#ifdef __vita__
    Signal() {
        id = sceKernelCreateSema("amr_pkg", 0, 0, 1, nullptr);
        if (id < 0) throw std::runtime_error("package loader semaphore");
    }
    ~Signal() { sceKernelDeleteSema(id); }
    void post() { sceKernelSignalSema(id, 1); }
    void wait() { sceKernelWaitSema(id, 1, nullptr); }
    SceUID id;
#else
    void post() { std::lock_guard<std::mutex> lock(mutex); ready = true; changed.notify_one(); }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return ready; }); ready = false;
    }
    std::mutex mutex;
    std::condition_variable changed;
    bool ready = false;
#endif
};
bool safe(const std::string& s) {
    return !s.empty() && s.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
}
}
struct AsyncPackageLoader::Impl {
    Signal wake, done;
    std::atomic<bool> stop{false}, published{false}, completed{false};
    bool pending = false, cancelled = false;
    std::string directory, pack_id, level, body_path;
    CollisionFiles collision_files;
    Package::NameTransfer transfer;
    struct MeshBatch {
        FileVersion version{};
        std::map<uint64_t, size_t> requests;
        std::map<uint64_t, std::vector<uint8_t>> ranges;
    };
    std::unique_ptr<MeshBatch> meshes;
    size_t window, block;
    bool blobs;
    BundleConfig bundles=bundle_config();
    struct ReadContext {
        NameTable names{false, !names_apart};
        PackageLoadContext load{names, false};
    };
    std::unique_ptr<ReadContext> context;
    Result result;
    ReadMark mark;                // of the worker until `completed`
    std::vector<ReadMark> marks;  // of the owner
    uint64_t previous_finish=0, busy_declines=0;
#ifdef __vita__
    SceUID thread = -1;
    static int entry(SceSize, void* arg) { NativeThreadScope cleanup; (**static_cast<Impl**>(arg)).loop(); return 0; }
#else
    std::thread thread;
    unsigned delay_us = 0;
#endif
    Impl(std::string dir, std::string id)
        : directory(std::move(dir)), pack_id(std::move(id)),
          window(package_read_window_bytes()), block(package_read_block_bytes()), blobs(package_body_blob_enabled()) {
#ifdef __vita__
        // Default160 +16 =176, within the supported user range 64..191. On any core:
        // level_display and the draw threads leave little of core 2 during play.
        thread = create_thread(ThreadRole::PackageRead, entry, 256*1024);
        if (thread < 0) throw std::runtime_error("package loader create rc " + std::to_string(int(thread)));
        auto self = this;
        if (sceKernelStartThread(thread, sizeof self, &self) < 0) {
            sceKernelDeleteThread(thread); throw std::runtime_error("package loader start");
        }
#else
        if (const char* delay = std::getenv("AMR_ASYNC_DELAY_US"))
            delay_us = unsigned(std::min(500000, std::max(0, std::atoi(delay))));
        thread = std::thread([this] { loop(); });
#endif
    }
    void wait() {
        if (!pending) return;
        done.wait();
        if (!completed.load(std::memory_order_acquire)) throw std::runtime_error("package publication");
        pending = false;
        if (marks.size() < 64) marks.push_back(std::move(mark));
    }
    ~Impl() {
        begin_exit_step(pending ? "package reader, a read is open" : "package reader");
        wait(); stop.store(true, std::memory_order_release); wake.post();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread, nullptr, nullptr); sceKernelDeleteThread(thread);
#else
        thread.join();
#endif
    }
    void read() {
        context = std::make_unique<ReadContext>();
        auto& load = context->load;
        load.window = window;
        load.block = block;
        load.geometry_fixed = true;
        load.blob_enabled = blobs;
        load.blob_env_read = true;
        load.pack_id = pack_id;
        load.bundles = bundles;
        if (meshes) {
            // No package pointer crosses this boundary. A changed or short
            // source leaves the owner on its normal package read path.
            load.window = 0;
            auto file = PackageFile::open(body_path, nullptr, load);
            if (!file || file->version() != meshes->version) return;
            for (const auto& [offset, count] : meshes->requests) {
                std::vector<uint8_t> bytes(count);
                if (file->read(offset, bytes.data(), count))
                    meshes->ranges.emplace(offset, std::move(bytes));
            }
            FileVersion after{};
            if (!file_version(body_path, after) || after != meshes->version)
                meshes->ranges.clear();
            return;
        }
        const auto begin = now();
        const bool bodies = !body_path.empty();
        result.package = Package::load_stream(bodies ? body_path : directory + "/" + level + ".upk",
                                              &result.error, load);
        const auto opened = now(); result.open_us = opened - begin;
        if (result.package && bodies) {
            auto& pkg = *result.package;
            const auto names_bytes = context->names.memory().total();
            for (size_t i = 0; i < pkg.exports().size(); ++i) {
                (void)pkg.export_reader(i);
                if (!pkg.io_error().empty()) result.error = pkg.io_error();
                if ((i % 64 == 63 || i + 1 == pkg.exports().size()) &&
                    pkg.memory().total() + names_bytes > kBudget)
                    result.error = "package body arena budget";
                if (!result.error.empty()) { result.package.reset(); break; }
            }
        } else if (result.package && !result.package->prepare_tags(&result.error, kBudget)) {
            result.package.reset();
        }
        result.tags_us = now() - opened;
        result.read_us = load.io.read_us;
        result.parse_us = result.open_us + result.tags_us - std::min(result.open_us + result.tags_us, result.read_us);
        result.bytes = load.io.disk_bytes; result.reads = load.io.reads;
        if (result.package) result.resident = result.package->memory().total() + context->names.memory().total();
        if (result.package && !collision_files.main.empty() && result.resident < kBudget) {
            const auto start = now();
            auto budget = kBudget - size_t(result.resident);
            auto collision = std::make_shared<PrivateCollision>();
            collision->known = collision_files.meshes;
            if (collision->prepare(collision_files.main, budget)) {
                if (!collision_files.volumes.empty()) {
                    auto volumes = std::make_unique<PrivateCollision>();
                    volumes->known = collision_files.volume_meshes;
                    if (volumes->prepare(collision_files.volumes, budget))
                        collision->volumes = std::move(volumes);
                }
                collision->sample_source(*result.package);
                result.collision = std::move(collision);
                result.resident = kBudget - budget;
            }
            result.collision_us = now() - start;
        }
        if (result.package && result.resident < kBudget) {
            const auto native = now();
            result.staged_bytes = result.package->stage_native_assets(kBudget - size_t(result.resident), &result.skipped);
            result.resident += result.staged_bytes;
            result.native_bytes = load.io.disk_bytes - result.bytes;
            result.native_us = now() - native;
        }
    }
    void loop() {
        detmath::configure_fp();
        for (;;) {
            wake.wait(); if (stop.load(std::memory_order_acquire)) break;
            if (!published.exchange(false, std::memory_order_acquire)) continue;
#ifndef __vita__
            if (delay_us) std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
#endif
            const auto began = ThreadMark::now();
            result.start_us=now(); result.idle_us=previous_finish ? result.start_us-previous_finish : 0;
            try { read(); }
            catch (const std::exception& e) { result.package.reset(); result.error = e.what(); }
            catch (...) { result.package.reset(); result.error = "package worker exception"; }
            result.finish_us=now(); previous_finish=result.finish_us;
            const auto ended = ThreadMark::now();
            mark = {level, bool(meshes), result.start_us, result.open_us, result.tags_us, result.finish_us,
                    ended.run_us - began.run_us, ended.preempted - began.preempted, ended.moved - began.moved,
                    ended.core, ended.priority};
            completed.store(true, std::memory_order_release); done.post();
        }
    }
};
AsyncPackageLoader::AsyncPackageLoader(std::string directory, std::string pack_id)
    : impl_(std::make_unique<Impl>(std::move(directory), std::move(pack_id))) {}
AsyncPackageLoader::~AsyncPackageLoader() = default;
bool AsyncPackageLoader::prefetch(const std::string& level, bool demand) {
#ifndef __vita__
    if (!demand) if (const char* enabled = std::getenv("AMR_ASYNC_PREFETCH"))
        if (std::string(enabled) == "0") return false;
#endif
    return start(level, {});
}
bool AsyncPackageLoader::start_bodies(const std::string& level, const std::string& path,
                                      const CollisionFiles& collision) {
    return !path.empty() && start(level, path, collision);
}
bool AsyncPackageLoader::start(const std::string& level, const std::string& path,
                               const CollisionFiles& collision) {
    release_cancelled();
    if (impl_->pending) { ++impl_->busy_declines; return false; }
    if (!safe(level)) return false;
    impl_->body_path = path;
    impl_->collision_files = collision;
    impl_->transfer = {};
    impl_->result = {}; impl_->result.request_us=now(); impl_->level = level; impl_->pending = true; impl_->cancelled = false;
    impl_->completed.store(false, std::memory_order_relaxed);
    impl_->published.store(true, std::memory_order_release); impl_->wake.post(); return true;
}
bool AsyncPackageLoader::start_meshes(const Package& pkg, const std::vector<size_t>& indices, size_t budget) {
    release_cancelled();
    if (impl_->pending || indices.empty() || pkg.source_path().empty() ||
        pkg.source_version() == FileVersion{} || !safe(pkg.name())) return false;
    auto batch = std::make_unique<Impl::MeshBatch>();
    batch->version = pkg.source_version();
    for (auto index : indices) {
        if (index >= pkg.exports().size()) continue;
        const auto& ex = pkg.exports()[index];
        if (ex.serial_offset < 0 || ex.serial_size <= 0) continue;
        const size_t count = size_t(ex.serial_size);
        if (count + 256 <= budget && batch->requests.emplace(ex.serial_offset, count).second)
            budget -= count + 256;
    }
    if (batch->requests.empty()) return false;
    impl_->meshes = std::move(batch);
    return start_bodies(pkg.name(), pkg.source_path());
}
bool AsyncPackageLoader::poll_meshes(Package& pkg, bool speculative) {
    Result result;
    unsigned units = 0;
    if (!impl_->meshes || !poll_bodies(pkg.name(), units, result, speculative)) return false;
    auto batch = std::move(impl_->meshes);
    if (result.error.empty() && batch->version == pkg.source_version() && !batch->ranges.empty()) {
        if (!pkg.staged_assets_) pkg.staged_assets_ = std::make_unique<Package::StagedAssets>();
        pkg.staged_assets_->ranges.merge(batch->ranges);
    }
    return true;
}
void AsyncPackageLoader::release_cancelled() {
    if (impl_->pending && impl_->cancelled && impl_->completed.load(std::memory_order_acquire)) {
        impl_->wait();
        impl_->result = {};
        impl_->transfer = {};
        impl_->meshes.reset();
        impl_->context.reset();
    }
}
bool AsyncPackageLoader::busy(bool wait) {
    if (wait && impl_->pending && impl_->cancelled) {
        impl_->done.wait();
        impl_->done.post();
    }
    release_cancelled();
    return impl_->pending;
}
bool AsyncPackageLoader::poll_bodies(const std::string& level, unsigned& units, Result& result, bool speculative) {
    if (!impl_->pending || impl_->cancelled || impl_->level != level || impl_->body_path.empty()) return false;
#ifndef __vita__
    // An unpaced simulation can otherwise spend hundreds of game ticks on
    // a few milliseconds of IO. Freeze simulated time at the read barrier.
    if (!impl_->completed.load(std::memory_order_acquire)) {
        if (speculative) return false;
        impl_->done.wait();
        impl_->done.post();
    }
#else
    (void)speculative;
    if (!impl_->completed.load(std::memory_order_acquire)) return false;
#endif
    auto& prepared = impl_->result;
    if (prepared.package && !prepared.package->transfer_names(impl_->transfer, units)) return false;
    impl_->wait();
    result = std::move(prepared);
    impl_->transfer = {};
    impl_->context.reset();
    return true;
}
std::vector<AsyncPackageLoader::ReadMark> AsyncPackageLoader::take_marks() { return std::exchange(impl_->marks, {}); }
AsyncPackageLoader::Result AsyncPackageLoader::take(const std::string& level) {
    const uint64_t begin = now();
    if (impl_->pending && (impl_->level != level || impl_->cancelled || !impl_->body_path.empty())) {
        impl_->wait(); impl_->result = {}; impl_->context.reset(); impl_->meshes.reset();
    }
    if (!impl_->pending && !prefetch(level, true)) { Result r; r.error = "unsafe package name"; return r; }
    impl_->wait(); Result result = std::move(impl_->result); result.take_us=begin; result.overlap_us=begin > result.start_us ? std::min(begin,result.finish_us)-result.start_us : 0; result.busy_declines=impl_->busy_declines; impl_->busy_declines=0; result.wait_us = now() - begin;
    if (result.package) {
        const uint64_t relocation = now();
        result.package->adopt_prepared();
        result.relocate_us = now() - relocation;
    }
    impl_->context.reset(); return result;
}
void AsyncPackageLoader::cancel(const std::string& level) {
    // A mesh read runs under the name of the file, and maps spell some levels
    // with other capitals. A missed cancel would keep the worker busy for good.
    if (impl_->pending && NameTable::lower(impl_->level) == NameTable::lower(level)) impl_->cancelled = true;
}
} // namespace amr
