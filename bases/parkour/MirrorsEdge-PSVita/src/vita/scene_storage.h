// Storage of the big scene arrays (vertices, indices, LOD indices). They use
// the newlib heap. After a long session the heap can have 88 MB free and no
// hole of 21 MB: such an array then takes a kernel block of its own, outside
// the heap. The physically contiguous pool (26 MiB) comes first when
// loading a zone. The alternative level renderer uses this pool only after
// all zone arrays retire. Free finds the owner by address, so a vector can be moved
// between threads and between owners.
// The LOD indices stay for the whole zone, so they ask that pool before the
// heap: at the top of a full heap they would raise its highest arena.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <new>
#include <string>
#include <vector>
#ifdef __vita__
#include <psp2/kernel/sysmem.h>
#endif

namespace amr { namespace vita {

// During play the system pool belongs to the renderer and the textures: a read
// ahead must then give up instead of taking a block. Reserve is Block with the
// contiguous pool before the heap.
enum class SceneFallback : uint8_t { Block, None, Reserve };

enum class ScenePool : uint8_t { Phycont, User };

struct SceneBlock {
    std::atomic<void*> base{nullptr};
    int id = -1;
    ScenePool pool = ScenePool::User;
};

// Arrays that asked for the contiguous pool first: those that got it, and
// those that went on to the heap because it was full or refused.
struct ReserveCount {
    std::atomic<unsigned> taken{0}, full{0};
};

class SceneStorage {
public:
    // Tests replace these to make some of the owners fail.
    struct Hooks {
        void* (*heap)(size_t bytes);  // null when it fails
        void* (*block)(ScenePool pool, size_t bytes, int* id);  // null when it fails
        void (*release)(int id);
    };
    static Hooks& hooks() {
        static Hooks active{heap_alloc, block_alloc, block_free};
        return active;
    }

    // Check at a renderer handover, after all zone prefetch jobs have
    // joined. Count reservations too, without reading a moving slot's id.
    static size_t active_blocks() {
        size_t count = 0;
        for (auto& slot : slots_) if (slot.base.load()) ++count;
        return count;
    }

    // For a test on the console: the big arrays act as if the heap had no hole.
    static void refuse_heap() {
        hooks().heap = [](size_t bytes) -> void* { return bytes < kPhycontAlign ? heap_alloc(bytes) : nullptr; };
    }

    static void* allocate(size_t bytes, SceneFallback fallback) {
        const bool first = fallback == SceneFallback::Reserve && bytes >= kPhycontAlign;
        if (first) {
            void* const p = take_block(bytes, {ScenePool::Phycont});
            ++(p ? reserve_.taken : reserve_.full);
            if (p) return p;
        }
        if (void* p = hooks().heap(bytes)) return p;
        if (fallback != SceneFallback::None)
            if (void* p = take_block(bytes, {ScenePool::Phycont, ScenePool::User})) return p;
        refused_.store(bytes);
        throw std::bad_alloc();
    }

    static const ReserveCount& reserve_count() { return reserve_; }

    static void release(void* p) noexcept {
        for (auto& slot : slots_) {
            if (slot.base.load() != p) continue;
            // The kernel can give this address again as soon as it is free.
            const int id = slot.id;
            slot.base.store(nullptr);
            hooks().release(id);
            return;
        }
        ::operator delete(p);
    }

    template<class Array> static const char* owner(const Array& array) {
        if (!array.capacity()) return "none";
        for (const auto& slot : slots_)
            if (slot.base.load() == static_cast<const void*>(array.data()))
                return slot.pool == ScenePool::Phycont ? "phycont" : "user";
        return "heap";
    }

    // Reason for a load that ended in bad_alloc.
    static void describe_failure(std::string* error) {
        if (!error) return;
        const size_t bytes = refused_.exchange(0);
        *error = bytes ? "out of memory for a scene array of " + std::to_string(bytes) + " B"
                       : std::string("out of memory");
    }

private:
    static constexpr size_t kPhycontAlign = 1024 * 1024;
    static inline SceneBlock slots_[16];
    static inline ReserveCount reserve_;
    static inline std::atomic<size_t> refused_{0};

    // Null when no pool of the list can give the bytes.
    static void* take_block(size_t bytes, std::initializer_list<ScenePool> pools) {
        if (bytes > SIZE_MAX - (kPhycontAlign - 1)) return nullptr;
        for (auto& slot : slots_) {
            void* empty = nullptr;
            if (!slot.base.compare_exchange_strong(empty, &slot)) continue; // claimed
            for (auto pool : pools) {
                const size_t align = pool == ScenePool::Phycont ? kPhycontAlign : 4096;
                if (bytes < align) continue;  // no whole MiB for a small array
                slot.pool = pool;
                if (void* p = hooks().block(pool, (bytes + align - 1) & ~(align - 1), &slot.id)) {
                    slot.base.store(p);
                    return p;
                }
            }
            slot.base.store(nullptr);
            break;
        }
        return nullptr;
    }

    static void* heap_alloc(size_t bytes) {
        try { return ::operator new(bytes); } catch (const std::bad_alloc&) { return nullptr; }
    }
#ifdef __vita__
    static void* block_alloc(ScenePool pool, size_t bytes, int* id) {
        void* base = nullptr;
        *id = sceKernelAllocMemBlock("me_scene", pool == ScenePool::Phycont
                                         ? SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW
                                         : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, bytes, nullptr);
        if (*id < 0) return nullptr;
        if (sceKernelGetMemBlockBase(*id, &base) >= 0) return base;
        sceKernelFreeMemBlock(*id);
        return nullptr;
    }
    static void block_free(int id) { sceKernelFreeMemBlock(id); }
#else
    static void* block_alloc(ScenePool, size_t, int*) { return nullptr; }
    static void block_free(int) {}
#endif
};

// Any instance frees what another one allocated, so all compare equal. The
// fallback rule travels with a move.
template<class T> struct SceneAllocator {
    using value_type = T;
    using is_always_equal = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;

    SceneFallback fallback = SceneFallback::Block;

    SceneAllocator() = default;
    explicit SceneAllocator(SceneFallback rule) : fallback(rule) {}
    template<class U> SceneAllocator(const SceneAllocator<U>& other) : fallback(other.fallback) {}

    T* allocate(size_t n) {
        if (n > SIZE_MAX / sizeof(T)) throw std::bad_alloc();
        return static_cast<T*>(SceneStorage::allocate(n * sizeof(T), fallback));
    }
    void deallocate(T* p, size_t) noexcept { SceneStorage::release(p); }

    template<class U> bool operator==(const SceneAllocator<U>&) const { return true; }
    template<class U> bool operator!=(const SceneAllocator<U>&) const { return false; }
};
template<class T> using SceneArray = std::vector<T, SceneAllocator<T>>;

// Largest block that malloc can give now, to 64 KiB. The function pointers are
// volatile: the compiler may remove a plain malloc/free pair.
inline size_t largest_heap_block(size_t limit, void* (*alloc)(size_t) = std::malloc,
                                 void (*release)(void*) = std::free) {
    void* (*volatile take)(size_t) = alloc;
    void (*volatile give)(void*) = release;
    size_t low = 0, high = limit;
    while (high - low > 64 * 1024) {
        const size_t middle = low + (high - low) / 2;
        if (void* p = take(middle)) {
            give(p);
            low = middle;
        } else high = middle;
    }
    return low;
}

}}  // namespace amr::vita
