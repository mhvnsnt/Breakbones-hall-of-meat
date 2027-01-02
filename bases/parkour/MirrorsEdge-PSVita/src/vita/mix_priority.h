#pragma once

#include <atomic>

namespace amr::vita {

// One mixer publishes its thread ID for one block. The drain must claim
// that block before reading the ID and never waits on the mixer.
class MixPriority {
public:
    void begin(int id) {
        id_ = id;
        state_.store(Low, std::memory_order_release);
    }

    bool low() const { return state_.load(std::memory_order_acquire) == Low; }

    template<class Restore> bool rescue(Restore restore) {
        State expected = Low;
        if (!state_.compare_exchange_strong(expected, Raising, std::memory_order_acquire)) return false;
        // A refusal belongs to this worker alone. Never arm a second drain attempt.
        state_.store(restore(id_) ? Idle : Retry, std::memory_order_release);
        return true;
    }

    // Only the mixer ends a block. Return its ID if it must restore itself.
    template<class Wait> int finish(Wait wait) {
        State state = state_.load(std::memory_order_acquire);
        for (;;) {
            if (state == Idle) return 0;
            if (state == Raising) {
                wait();
                state = state_.load(std::memory_order_acquire);
            } else if (state_.compare_exchange_strong(state, Idle, std::memory_order_acq_rel)) {
                return id_;
            }
        }
    }

private:
    enum State { Idle, Low, Raising, Retry };
    std::atomic<State> state_{Idle};
    int id_ = 0;  // published by Low, stable until the drain releases Raising
};

}  // namespace amr::vita
