#include "ui_staging.h"

#include <algorithm>
#include <atomic>
#include <stdexcept>

#include "native_thread.h"
#include "thread_layout.h"

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace amr {

struct UiStaging::Worker {
    enum class Status { Loading, Ready, Failed };
    std::atomic<Status> status{Status::Loading};
    std::atomic<bool> indexed{false}, stopping{false};
    UiLayout layout;
    std::string path, failure, language;
    UiAsset requested = UiAsset::Unknown;
    std::vector<uint8_t> pinned, transient;
    std::vector<size_t> pinned_offsets, transient_offsets;
    static constexpr size_t missing = size_t(-1);

#ifdef __vita__
    SceUID wake = -1, thread = -1;
    static int entry(SceSize, void* arg) {
        NativeThreadScope tls;
        (**static_cast<Worker**>(arg)).run();
        return 0;
    }
    void post() { sceKernelSignalSema(wake, 1); }
    void wait() { sceKernelWaitSema(wake, 1, nullptr); }
#else
    std::mutex mutex;
    std::condition_variable signal;
    bool pending = false;
    std::thread thread;
    void post() {
        std::lock_guard<std::mutex> lock(mutex);
        pending = true;
        signal.notify_one();
    }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        signal.wait(lock, [&] { return pending; });
        pending = false;
    }
#endif

    explicit Worker(std::string source) : path(std::move(source)) {
#ifdef __vita__
        wake = sceKernelCreateSema("amr_ui_io", 0, 0, 1, nullptr);
        if (wake < 0) throw std::runtime_error("UI I/O semaphore unavailable");
        thread = create_thread(ThreadRole::UiRead, entry, 64 * 1024);
        auto self = this;
        if (thread < 0 || sceKernelStartThread(thread, sizeof self, &self) < 0) {
            if (thread >= 0) sceKernelDeleteThread(thread);
            sceKernelDeleteSema(wake);
            throw std::runtime_error("UI I/O thread unavailable");
        }
#else
        thread = std::thread([this] { run(); });
#endif
    }

    ~Worker() {
        stopping.store(true, std::memory_order_release);
        post();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread, nullptr, nullptr);
        sceKernelDeleteThread(thread);
        sceKernelDeleteSema(wake);
#else
        thread.join();
#endif
    }

    bool stage(const std::vector<uint16_t>& pages, size_t limit,
               std::vector<uint8_t>& bytes, std::vector<size_t>& offsets) {
        offsets.assign(layout.page_count(), missing);
        size_t size = 0;
        for (auto id : pages) {
            offsets[id] = size;
            size += layout.page(id).bytes;
        }
        // Release the previous allocation before growing or reading a new bundle.
        std::vector<uint8_t>().swap(bytes);
        if (size > limit) return false;
        bytes.resize(size);
        for (auto id : pages)
            if (!layout.read_page(id, bytes.data() + offsets[id])) return false;
        return true;
    }

    void run() {
        try {
            if (!layout.load(path, &failure)) {
                status.store(Status::Failed, std::memory_order_release);
                return;
            }
            if (!stage(layout.pinned_pages(), pinned_limit, pinned, pinned_offsets))
                throw std::runtime_error("pinned atlas read or size limit");
            indexed.store(true, std::memory_order_release);
            status.store(Status::Ready, std::memory_order_release);
        } catch (const std::exception& e) {
            failure = e.what();
            status.store(Status::Failed, std::memory_order_release);
            return;
        }

        for (;;) {
            wait();
            if (stopping.load(std::memory_order_acquire)) return;
            // Acquire the request fields published by the owner.
            if (status.load(std::memory_order_acquire) != Status::Loading) continue;
            try {
                failure.clear();
                auto pages = layout.movie_pages(requested, language);
                pages.erase(std::remove_if(pages.begin(), pages.end(),
                                           [&](auto id) { return pinned_offsets[id] != missing; }),
                            pages.end());
                if (!stage(pages, movie_limit, transient, transient_offsets))
                    failure = "movie atlas read or size limit";
            } catch (const std::exception& e) {
                failure = e.what();
            }
            status.store(failure.empty() ? Status::Ready : Status::Failed, std::memory_order_release);
        }
    }
};

UiStaging::UiStaging(std::string path) : worker_(std::make_unique<Worker>(std::move(path))) {}
UiStaging::~UiStaging() = default;

const UiLayout* UiStaging::layout() const {
    return worker_->indexed.load(std::memory_order_acquire) ? &worker_->layout : nullptr;
}

const std::string* UiStaging::error() const {
    return worker_->status.load(std::memory_order_acquire) == Worker::Status::Failed
        ? &worker_->failure : nullptr;
}

void UiStaging::request(UiAsset asset, const std::string& language) {
    auto& w = *worker_;
    if (!layout() || w.status.load(std::memory_order_acquire) == Worker::Status::Loading ||
        (w.requested == asset && w.language == language)) return;
    w.requested = asset;
    w.language = language;
    w.status.store(Worker::Status::Loading, std::memory_order_release);
    w.post();
}

const uint8_t* UiStaging::pixels(uint16_t page) const {
    const auto& w = *worker_;
    if (!layout() || page >= w.pinned_offsets.size()) return nullptr;
    if (w.pinned_offsets[page] != Worker::missing)
        return w.pinned.data() + w.pinned_offsets[page];
    if (w.status.load(std::memory_order_acquire) != Worker::Status::Ready ||
        page >= w.transient_offsets.size() || w.transient_offsets[page] == Worker::missing)
        return nullptr;
    return w.transient.data() + w.transient_offsets[page];
}

} // namespace amr
