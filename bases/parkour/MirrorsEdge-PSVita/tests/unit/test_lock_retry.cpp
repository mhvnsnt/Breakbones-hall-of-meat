// The short retry before the game thread sleeps for the heap (src/vita/lock_waits.h).
#include "test.h"
#include "vita/lock_waits.h"

using namespace amr::vita;

TEST(lock_retry_ends_with_the_lock_or_at_its_limit) {
    CHECK(!lock_retry);  // A trial asks for it.
    for (const unsigned free_at : {0u, 7u, 49u, 50u, 51u, 1000u}) {
        uint64_t time = 1000;
        int attempts = 0, pauses = 0;
        const bool taken = try_for(kLockRetryUs, [&] { ++attempts; return time - 1000 >= free_at; },
                                   [&] { return time; }, [&] { ++pauses; ++time; });
        CHECK_EQ(taken, free_at <= kLockRetryUs);
        CHECK_EQ(attempts, pauses);
        CHECK(time - 1000 <= kLockRetryUs);
        if (taken) CHECK_EQ(time - 1000, uint64_t(free_at ? free_at : 1));
    }
}
