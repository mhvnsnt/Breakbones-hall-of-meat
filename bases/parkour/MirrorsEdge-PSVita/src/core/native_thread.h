#pragma once

// A thread of the engine, and what it waits with: kernel objects on the Vita, std on the host.
#include "thread_layout.h"

#ifdef __vita__
#include <cstdlib>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#include <vitasdk/utils.h>

// The Vita pthread-embedded OS layer exports these but omits their prototypes
// from the public header. pte_osInit returns PTE_OS_OK (0) on success.
extern "C" int pte_osInit(void);
extern "C" int pte_thread_detach_np(void);

namespace amr {
// For a wait of a fraction of a millisecond. A yield alone would not let a thread of lower priority run.
inline void short_wait() { sceKernelDelayThread(20); }
}
#else
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace amr {
inline void short_wait() { std::this_thread::yield(); }
}
#endif

namespace amr {
namespace detail {
template<class Self>
bool attach_native_pte(void* const* slot, int (*initialize)(), Self self) {
    // The implicit pthread handle made by pthread_self is separate from the
    // Vita OS record used by pte_osThreadDelete. Install the latter first.
    return (*slot || initialize() == 0) && self();
}
} // namespace detail

inline void attach_native_tls();
inline void release_native_tls();

class NativeThreadScope {
public:
    NativeThreadScope() : NativeThreadScope(release_native_tls) { attach_native_tls(); }
    explicit NativeThreadScope(void (*release)()) : release_(release) {}
    ~NativeThreadScope() { release_(); }
    NativeThreadScope(const NativeThreadScope&) = delete;
    NativeThreadScope& operator=(const NativeThreadScope&) = delete;
private:
    void (*release_)();
};

#ifdef __vita__
inline void attach_native_tls() {
    auto* slot = static_cast<void* const*>(vitasdk_get_pthread_data(0));
    // Fail closed on allocation failure: a worker that silently returns here
    // could strand an owner waiting for it to service a queue.
    if (!detail::attach_native_pte(slot, pte_osInit, pthread_self)) std::abort();
}

// Run after all entry-local C++ objects die. The Vita port dispatches TSD
// destructors, frees TLS and newlib state, and attempts a kernel deletion.
// The running thread cannot be deleted here. Its owner still waits and deletes.
inline void release_native_tls() { (void)pte_thread_detach_np(); }

// Runs owner->run() at the place that thread_layout.h gives to the role.
template<class Owner> class NativeThread {
public:
    bool launch(ThreadRole role, unsigned stack, Owner* owner) {
        id_ = create_thread(role, entry, stack);
        if (id_ < 0) return false;
        auto* self = owner;
        if (sceKernelStartThread(id_, sizeof self, &self) >= 0) return true;
        sceKernelDeleteThread(id_);
        id_ = -1;
        return false;
    }
    void join() {
        if (id_ < 0) return;
        sceKernelWaitThreadEnd(id_, nullptr, nullptr);
        sceKernelDeleteThread(id_);
    }
private:
    static int entry(SceSize, void* arg) {
        NativeThreadScope cleanup;
        (**static_cast<Owner**>(arg)).run();
        return 0;
    }
    SceUID id_ = -1;
};

// The lock of a worker and its signals. Two-way users signal work and space
// separately so a waiter cannot consume its own notification.
class WorkerSync {
public:
    explicit WorkerSync(bool two_way = false)
        : two_way_(two_way), mutex_(sceKernelCreateMutex("amr_audio_mutex", 0, 0, nullptr)),
          work_(sceKernelCreateSema("amr_audio_work", 0, 0, 1, nullptr)),
          space_(two_way ? sceKernelCreateSema("amr_audio_space", 0, 0, 1, nullptr) : work_) {}
    ~WorkerSync() {
        if (space_ >= 0 && space_ != work_) sceKernelDeleteSema(space_);
        if (work_ >= 0) sceKernelDeleteSema(work_);
        if (mutex_ >= 0) sceKernelDeleteMutex(mutex_);
    }
    bool ok() const { return mutex_ >= 0 && work_ >= 0 && space_ >= 0; }
    void lock() { sceKernelLockMutex(mutex_, 1, nullptr); }
    void unlock() { sceKernelUnlockMutex(mutex_, 1); }
    void signal(bool producer = false) { sceKernelSignalSema(producer ? space_ : work_, 1); }
    bool wait_releasing(bool producer = false, bool timed = false, unsigned limit_us = 10000) {
        unlock();
        SceUInt timeout = timed ? limit_us : 20000;
        const int rc = sceKernelWaitSema(producer ? space_ : work_, 1,
                                         two_way_ && !timed ? nullptr : &timeout);
        lock();
        return timed && rc < 0;
    }
private:
    bool two_way_;
    SceUID mutex_, work_, space_;
};
#else
inline void attach_native_tls() {}
inline void release_native_tls() {}

template<class Owner> class NativeThread {
public:
    bool launch(ThreadRole, unsigned, Owner* owner) {
        thread_ = std::thread([owner] { owner->run(); });
        return true;
    }
    void join() { if (thread_.joinable()) thread_.join(); }
private:
    std::thread thread_;
};

class WorkerSync {
public:
    explicit WorkerSync(bool = false) {}
    bool ok() const { return true; }
    void lock() { mutex_.lock(); }
    void unlock() { mutex_.unlock(); }
    void signal(bool producer = false) { (producer ? space_ : work_).notify_all(); }
    bool wait_releasing(bool producer = false, bool timed = false, unsigned limit_us = 10000) {
        std::unique_lock<std::mutex> guard(mutex_, std::adopt_lock);
        auto& cv = producer ? space_ : work_;
        if (!timed) cv.wait(guard);
        const bool timeout = timed && cv.wait_for(guard, std::chrono::microseconds(limit_us)) ==
                                      std::cv_status::timeout;
        guard.release();
        return timeout;
    }
private:
    std::mutex mutex_;
    std::condition_variable work_, space_;
};
#endif
} // namespace amr
