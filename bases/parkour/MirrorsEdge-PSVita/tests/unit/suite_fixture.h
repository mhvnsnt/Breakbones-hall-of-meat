#pragma once

#include <optional>

namespace amrtest {

void register_fixture_cleanup(void (*cleanup)());

// Called before every case, for what must be the same whatever ran before it.
struct EachCase {
    explicit EachCase(void (*start)());
};

// Share expensive cooked data across cases. A World may use engine statics
// first initialized by a later test, so destroy it while main is still running.
template<class T>
T& suite_fixture() {
    static std::optional<T> value;
    if (!value) {
        value.emplace();
        register_fixture_cleanup([] { value.reset(); });
    }
    return *value;
}

}  // namespace amrtest
