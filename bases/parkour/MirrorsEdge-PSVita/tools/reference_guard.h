// Included first by reference_stores.py, never by a build. The compiler picks
// one of these overloads for every copy out of an object reference, so each
// one is reported with its exact type and place.
#pragma once
#include <cstring>
#include <type_traits>

namespace amr {
struct Object;
struct ScriptInterface;
struct ScriptDelegate;
template <class T>
constexpr bool copies_a_reference = std::is_convertible<T, const Object*>::value ||
                                    std::is_same<T, ScriptInterface>::value ||
                                    std::is_same<T, ScriptDelegate>::value;
}  // namespace amr

namespace std {
template <class T, class = enable_if_t<amr::copies_a_reference<T> && !is_same<T, nullptr_t>::value>>
[[deprecated("object reference store")]] inline void* memcpy(void* to, T const* from, size_t size) {
    return memcpy(to, static_cast<const void*>(from), size);
}
}  // namespace std
