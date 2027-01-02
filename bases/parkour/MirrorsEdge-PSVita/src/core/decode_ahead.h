// Decodes the animations and the meshes that a package keeps on a thread of its own, before their first use.
//
// The game thread collects all that a decode reads, so the thread sees no object, package or name. The game
// thread alone frees requests. It never waits here in play: a request that is not finished when its asset is
// needed goes away, and the game thread decodes as it did before.
#pragma once

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "anim.h"
#include "native_thread.h"
#include "skelmesh.h"

namespace amr {
class ObjectSet;

// Each asset decoded at its first use, on the game thread. decode_ahead_slow.flag, ME_DECODE_AHEAD_SLOW
extern bool decode_ahead_slow;
// For tests: decode each asset on the game thread as well and stop if one bit differs. ME_DECODE_AHEAD_CHECK
extern bool decode_ahead_check;
// For tests: the thread never begins, as if the card and the processor were too slow. ME_DECODE_AHEAD_LATE
extern bool decode_ahead_late;
// For routes: clips that a level needs are ready only so many ticks after the question, as on a slow console. The
// console model has no time for the thread. ME_DECODE_AHEAD_TICKS
extern int decode_ahead_ticks;

struct AheadWork {
    size_t asked = 0, taken = 0, late = 0, dropped = 0;  // requests. late: the first use came before the result
    size_t waiting_bytes = 0;                            // decoded, and nobody has taken them
    uint64_t thread_us = 0;                              // from the begin of each decode to its end
};

struct DecodeInput {
    Package::KeptExport kept;
    bool mesh = false;
    AnimSequenceSource clip;  // all but its bytes
    size_t mesh_tail = 0;     // where the native data of the mesh begins
    SkelPlatform platform = SkelPlatform::Xenon;
};

struct DecodeOutput {
    bool ok = false;
    AnimSequenceSource clip_source;  // what the clip was decoded for
    AnimSequence clip;
    SkelMesh mesh;  // without the names and triangles of its bones and without its materials
};

// Nothing if the asset is not kept, or if its form is not one that the thread can read.
std::optional<DecodeInput> decode_input(Object* asset);

class DecodeReader {
public:
    DecodeReader() = default;
    ~DecodeReader();
    DecodeReader(const DecodeReader&) = delete;
    DecodeReader& operator=(const DecodeReader&) = delete;

    // `soon`: before the requests that are not.
    void ask(Object* asset, bool soon);
    // The result if it is there. In any case the request is over.
    std::optional<DecodeOutput> take(const Object* asset);
    // No request that was made with `soon` is left to do. `wait`: come back only then.
    bool settled(bool wait);
    void drop(const ObjectSet& leaving);

    AheadWork work() const;
    void run();  // the thread

private:
    struct Request {
        DecodeInput input;
        DecodeOutput output;
        bool soon = false, done = false;
        size_t bytes = 0;
    };
    bool start();
    void withdraw(std::unique_ptr<Request> request);
    void free_orphans();

    // Of the game thread.
    std::map<const Object*, std::unique_ptr<Request>> requests_;
    std::vector<std::unique_ptr<Request>> orphans_;  // the thread may still be at the first of them
    AheadWork work_;  // the requests only
    bool started_ = false;
    int looks_ = 0;  // since the last request made with `soon`, for decode_ahead_ticks

    // Under the lock.
    mutable WorkerSync sync_{true};
    std::deque<Request*> queue_;
    Request* running_ = nullptr;
    uint64_t thread_us_ = 0;
    bool closing_ = false;
    NativeThread<DecodeReader> thread_;
};

// The same bits, field by field.
bool same_decode(const AnimSequence& a, const AnimSequence& b);
bool same_decode(const SkelMesh& a, const SkelMesh& b);

}  // namespace amr
