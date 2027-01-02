// One thread for what the game writes to the card during play. A write there can take
// many frames, and the game thread must not wait for it.
#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>

#include "core/native_thread.h"

namespace amr {

class CardWriter {
public:
    using Job = std::function<void()>;
    static CardWriter& shared();
    CardWriter() = default;
    ~CardWriter();
    CardWriter(const CardWriter&) = delete;
    CardWriter& operator=(const CardWriter&) = delete;

    // For jobs that must never fall back to running on the caller.
    bool ensure_started();
    // Jobs run one at a time, in the order they were posted. Without a thread they run here.
    // One that may wait `later_ms` runs before that when another job is posted, or when somebody waits for it.
    void post(Job job, unsigned later_ms = 0);
    // Until every job posted so far has ended. False when the card takes longer. Not for a job.
    bool wait(unsigned limit_ms);

private:
    bool start();
    void run();
    WorkerSync sync_{true};
    struct Entry { Job job; uint64_t due_us; };
    std::deque<Entry> jobs_;
    uint64_t posted_ = 0, ended_ = 0, awaited_ = 0;
    bool started_ = false, closing_ = false;
#ifdef __vita__
    static int entry(unsigned int, void* args);
    int thread_ = -1;
#else
    std::thread thread_;
#endif
};

// Opens a text file whose lines reach the card on the thread of the CardWriter. Print to it as to
// any other file, from any thread. fclose waits until everything is written, and fails when the card refused some of it.
// Null when it cannot open. Without `gather` no line waits for more of them.
std::FILE* open_card_log(const char* path, const char* mode, bool gather = true);
// Start a new launch. The card worker keeps the two most recent segments.
// The synchronous diagnostic mode stops after one segment without reopening.
std::FILE* open_boot_log(const char* path, bool synchronous, size_t segment_bytes = 2u << 20);
// Lines wait this long for more of them, so that the card gets one write for many lines. 0: each line goes at once.
inline unsigned card_log_gather_ms = 250;
// Until all that was printed is on the card, for a line that may be the last one.
bool finish_card_log(std::FILE* log, unsigned limit_ms);

// An exception that nobody catches, on any thread, and an abort on this one write the lines of `log` before the
// program ends. Null before `log` is closed. A fault of the processor ends the program without a word.
void keep_last_lines(std::FILE* log);

}  // namespace amr
