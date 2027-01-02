#if defined(__vita__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE  // funopen
#endif
#include "core/card_writer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <string_view>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <string>

#include "core/engine_clock.h"
#include "core/host_checks.h"
#include "core/thread_layout.h"

namespace amr {

CardWriter& CardWriter::shared() {
    static CardWriter writer;
    return writer;
}

CardWriter::~CardWriter() {
    if (!started_) return;
    sync_.lock();
    closing_ = true;
    sync_.unlock();
    sync_.signal();
#ifdef __vita__
    sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
    sceKernelDeleteThread(thread_);
#else
    thread_.join();
#endif
}

#ifdef __vita__
int CardWriter::entry(unsigned int, void* args) {
    (*static_cast<CardWriter**>(args))->run();
    return 0;
}
#endif

// Under the lock.
bool CardWriter::start() {
    if (started_) return true;
    if (!sync_.ok()) return false;
#ifdef __vita__
    thread_ = create_thread(ThreadRole::CardWrite, entry, 64 * 1024);
    auto* self = this;
    if (thread_ < 0) return false;
    if (sceKernelStartThread(thread_, sizeof self, &self) < 0) {
        sceKernelDeleteThread(thread_);
        return false;
    }
#else
    thread_ = std::thread([this] { run(); });
#endif
    return started_ = true;
}

bool CardWriter::ensure_started() {
    sync_.lock();
    const bool ready = start();
    sync_.unlock();
    return ready;
}

void CardWriter::post(Job job, unsigned later_ms) {
    sync_.lock();
    const bool ready = start();
    if (ready) {
        jobs_.push_back({std::move(job), later_ms ? engine_clock_us() + uint64_t(later_ms) * 1000 : 0});
        ++posted_;
    }
    sync_.unlock();
    if (ready) sync_.signal();
    else job();
}

bool CardWriter::wait(unsigned limit_ms) {
    const auto end = engine_clock_us() + uint64_t(limit_ms) * 1000;
    sync_.lock();
    const uint64_t last = posted_;
    awaited_ = last;
    if (ended_ < last) sync_.signal();
    while (ended_ < last && engine_clock_us() < end) sync_.wait_releasing(true, true);
    const bool done = ended_ >= last;
    sync_.unlock();
    return done;
}

void CardWriter::run() {
    sync_.lock();
    for (;;) {
        while (!closing_) {
            if (jobs_.empty()) {
                sync_.wait_releasing();
                continue;
            }
            const uint64_t due = jobs_.front().due_us, now = due ? engine_clock_us() : 0;
            if (now >= due || jobs_.size() > 1 || awaited_ > ended_) break;
            sync_.wait_releasing(false, true, unsigned(due - now));
        }
        if (jobs_.empty()) break;
        {
            Job job = std::move(jobs_.front().job);
            jobs_.pop_front();
            sync_.unlock();
#if ME_HOST_CHECKS
            // A slow card, for the tests of what the game does meanwhile.
            if (const char* delay = std::getenv("AMR_CARD_DELAY_MS")) std::this_thread::sleep_for(std::chrono::milliseconds(std::min(20000, std::max(0, std::atoi(delay)))));
#endif
            try { job(); } catch (const std::exception&) {}  // a job reports its own failures
        }
        sync_.lock();
        ++ended_;
        sync_.signal(true);
    }
    sync_.unlock();
}

namespace {
// The game side fills `waiting`. The card side swaps it out, so both strings keep their room.
class CardLog {
public:
    CardLog(std::FILE* card, bool gather, const char* path, size_t limit, bool synchronous)
        : card_(card), gather_(gather), path_(limit ? path : ""), previous_(limit ? path_ + ".prev" : ""),
          limit_(limit), synchronous_(synchronous),
          prefix_(limit && !synchronous ? new char[kPrefix] : nullptr) {}

    bool print(const char* text, size_t size) {
        // The inline diagnostic mode can be called from the render thread.
        // Never rotate a handle there. Stop at the cap and flag an incomplete run.
        if (synchronous_) {
            const auto bytes = std::min(size, limit_ - used_);
            used_ += bytes;
            if (std::fwrite(text, 1, bytes, card_) != bytes || std::fflush(card_)) failed_ = true;
            if (size != bytes) failed_ = true;
            return !failed_;
        }
        bool first = false, block = false, full = false;
        sync_.lock();
        try {
            waiting_.append(text, size);
            first = !posted_;
            posted_ = true;
            block = !blocked_ && waiting_.size() >= kBlock;
            blocked_ |= block;
            full = waiting_.size() > kMost;
        } catch (const std::exception&) {
            sync_.unlock();
            return false;
        }
        sync_.unlock();
        // A second job behind the first ends its wait.
        if (first) CardWriter::shared().post([this] { write(); }, block || !gather_ ? 0 : card_log_gather_ms);
        if (block && !first) CardWriter::shared().post([] {});
        // A card that stopped must not fill the memory.
        if (full) CardWriter::shared().wait(kCloseMs);
        return true;
    }
    static int close(CardLog* log) {
        // The thread can still hold a log that the card did not take in time.
        if (!log->synchronous_ && !CardWriter::shared().wait(kCloseMs)) return -1;
        const bool lost = !log->card_ || std::fclose(log->card_) || log->failed_;
        delete log;
        return lost ? -1 : 0;
    }

private:
    static constexpr size_t kBlock = 16 << 10, kMost = 1 << 20;
    static constexpr unsigned kCloseMs = 10000;
    // The launch receipt, probe, route and switches precede gameplay. Freeze
    // complete lines only, even when a write ends in the middle of one.
    static constexpr size_t kPrefix = 32 << 10;
    void remember(const char* text, size_t size) {
        if (!prefix_ || used_ >= kPrefix || rotating_) return;
        std::memcpy(prefix_.get() + used_, text, std::min(size, kPrefix - used_));
    }
    void rotate() {
        // A previous short write invalidates the offset. Keep the last good
        // segment intact and append diagnostics to this one until close.
        if (failed_) return;
        rotating_ = true;
        if (std::fclose(card_)) failed_ = true;
        card_ = nullptr;
        // The card filesystem of the Vita cannot rename over an existing entry. Every host goes the same way.
        if (!failed_) std::remove(previous_.c_str());
        if (!failed_ && !std::rename(path_.c_str(), previous_.c_str())) {
            card_ = std::fopen(path_.c_str(), "wb");
            if (card_) {
                used_ = 0;
                const std::string_view start(prefix_.get(), std::min(kPrefix, limit_ / 2));
                const auto bytes = start.rfind('\n') + 1;
                if (start.substr(0, 14) == "MEDGE0001 boot" && bytes && bytes + 48 < limit_) {
                    char marker[48];
                    const auto n = size_t(std::snprintf(marker, sizeof marker, "boot continuation bytes=%lu\n",
                                                        static_cast<unsigned long>(bytes)));
                    if (std::fwrite(start.data(), 1, bytes, card_) != bytes ||
                        std::fwrite(marker, 1, n, card_) != n) failed_ = true;
                    used_ = bytes + n;
                }
                return;
            }
            // If creating the new segment failed, recover the original name.
            std::rename(previous_.c_str(), path_.c_str());
        }
        failed_ = true;
        card_ = std::fopen(path_.c_str(), "ab");
    }
    void write() {
        sync_.lock();
        writing_.clear();
        writing_.swap(waiting_);
        posted_ = blocked_ = false;
        sync_.unlock();
        size_t at = 0;
        while (card_ && at < writing_.size()) {
            if (limit_ && used_ == limit_ && !failed_) rotate();
            if (!card_) break;
            if (failed_) std::clearerr(card_);
            const auto left = writing_.size() - at;
            const auto bytes = limit_ && !failed_ ? std::min(left, limit_ - used_) : left;
            const auto n = std::fwrite(writing_.data() + at, 1, bytes, card_);
            remember(writing_.data() + at, n);
            used_ += n;
            at += n;
            if (n != bytes) { failed_ = true; break; }
        }
        if (!card_ || std::fflush(card_)) failed_ = true;
    }
    std::FILE* card_;
    const bool gather_;
    const std::string path_, previous_;
    const size_t limit_;
    const bool synchronous_;
    std::unique_ptr<char[]> prefix_;
    bool rotating_ = false;
    size_t used_ = 0;
    bool failed_ = false;  // of the thread of the card until close has waited for it
    WorkerSync sync_{true};
    std::string waiting_, writing_;
    bool posted_ = false, blocked_ = false;
};
}  // namespace

static std::FILE* card_stream(const char* path, const char* mode, bool gather, size_t limit, bool synchronous) {
    std::FILE* card = std::fopen(path, mode);
#ifdef _WIN32
    (void)gather;
    (void)limit;
    (void)synchronous;
    return card;
#else
    if (!card) return nullptr;
    auto* log = new CardLog(card, gather, path, limit, synchronous);
#if defined(__APPLE__) || defined(__vita__)
    std::FILE* file = funopen(log, nullptr, [](void* to, const char* text, int size) {
        return static_cast<CardLog*>(to)->print(text, size_t(size)) ? size : -1;
    }, nullptr, [](void* to) { return CardLog::close(static_cast<CardLog*>(to)); });
#else
    cookie_io_functions_t io{};
    io.write = [](void* to, const char* text, size_t size) -> ssize_t {
        return static_cast<CardLog*>(to)->print(text, size) ? ssize_t(size) : 0;
    };
    io.close = [](void* to) { return CardLog::close(static_cast<CardLog*>(to)); };
    std::FILE* file = fopencookie(log, "w", io);
#endif
    if (!file) CardLog::close(log);
    else if (!synchronous) std::setvbuf(file, nullptr, _IOLBF, 1024);
    return file;
#endif
}

std::FILE* open_card_log(const char* path, const char* mode, bool gather) {
    return card_stream(path, mode, gather, 0, false);
}

std::FILE* open_boot_log(const char* path, bool synchronous, size_t segment_bytes) {
    if (!segment_bytes) return nullptr;
#ifndef _WIN32
    // If the writer thread is unavailable, cap the first segment in place.
    // A render-thread caller must never end up doing the rotation.
    if (!synchronous && !CardWriter::shared().ensure_started()) synchronous = true;
#endif
    std::remove((std::string(path) + ".prev").c_str());
    return card_stream(path, "wb", true, segment_bytes, synchronous);
}

bool finish_card_log(std::FILE* log, unsigned limit_ms) {
    std::fflush(log);
    return CardWriter::shared().wait(limit_ms);
}

namespace {
std::atomic<std::FILE*> last_log{nullptr};
void write_last_lines() {
    if (auto* log = last_log.exchange(nullptr)) finish_card_log(log, 2000);
}
}  // namespace

void keep_last_lines(std::FILE* log) {
    last_log = log;
    static const bool once = [] {
        std::set_terminate([] {
            write_last_lines();
            std::abort();
        });
        // The C library of the Vita keeps signals per thread: this is the game thread.
        std::signal(SIGABRT, [](int) { write_last_lines(); });
        return true;
    }();
    (void)once;
}

}  // namespace amr
