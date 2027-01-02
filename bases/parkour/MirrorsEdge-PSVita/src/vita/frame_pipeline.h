// Single render owner, at most one frame in flight. The caller prepares the
// next snapshot only after wait(); gameplay may run while submit() is busy.
#pragma once
#include "core/thread_layout.h"
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
namespace amr { namespace vita {
class FramePipeline {
public:
    explicit FramePipeline(bool enabled, ThreadRole role = ThreadRole::Render);
    ~FramePipeline();
    FramePipeline(const FramePipeline&) = delete;
    FramePipeline& operator=(const FramePipeline&) = delete;
    void submit(std::function<void()> work);
    void wait(); // propagates worker exceptions on the game thread
    bool busy() const; // game thread: the work given last still runs
    // Called by the running work: from here on it touches nothing that the game thread prepares for the next frame.
    void release();
    // Until release(), or the end of work that never calls it. wait() still comes before the next submit().
    void wait_released();
    template<class F> auto call(F&& work) -> decltype(work()) {
        if (!impl_) return work(); // disabled path makes no function/queue allocation
        using R = decltype(work());
        if constexpr (std::is_void<R>::value) {
            submit(std::forward<F>(work)); wait();
        } else {
            std::optional<R> result;
            submit([&] { result.emplace(work()); }); wait();
            return std::move(*result);
        }
    }
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} }
