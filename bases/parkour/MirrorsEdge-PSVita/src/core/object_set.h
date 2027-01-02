#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace amr {
struct Object;

// Trial switch: a level leaves as before 'What a departure looks up'. The path
// index and the music index are brought up to date in the tick of the
// departure, and a set asks its table about every address.
extern bool unload_slow;

// A set of objects in the order of their insertion, by address. It never reads
// an object, so it can be asked about one that has been freed. A level is tens
// of thousands of objects: one flat table takes the place of a node each.
class ObjectSet {
public:
    using value_type = Object*;
    using const_iterator = std::vector<Object*>::const_iterator;

    ObjectSet() = default;
    ObjectSet(std::initializer_list<Object*> objects) : ObjectSet(objects.begin(), objects.end()) {}
    template <class It> ObjectSet(It first, It last) {
        for (; first != last; ++first) insert(*first);
    }

    // True when it was not in the set.
    bool insert(Object* o) {
        if ((list_.size() + 1) * 2 > slots_.size()) grow((list_.size() + 1) * 2);
        const size_t at = find(o);
        if (slots_[at]) return false;
        list_.push_back(o);
        slots_[at] = uint32_t(list_.size());
        mark(o);
        return true;
    }
    size_t count(const Object* o) const {
        if (slots_.empty()) return 0;
        // Most questions are about objects that stay. A small table answers
        // nearly all of them without a look at the large ones.
        const uint32_t bit = hash(o) >> (shift_ - 2);
        if (!(maybe_[bit / 32] >> (bit % 32) & 1)) return 0;
        return slots_[find(o)] != 0;
    }
    // Its position in the order of insertion, size() when it is not in the set.
    size_t place(const Object* o) const {
        const size_t slot = slots_.empty() ? 0 : slots_[find(o)];
        return slot ? slot - 1 : size();
    }

    const_iterator begin() const { return list_.begin(); }
    const_iterator end() const { return list_.end(); }
    size_t size() const { return list_.size(); }
    bool empty() const { return list_.empty(); }
    void reserve(size_t n) {
        list_.reserve(n);
        if (n * 2 > slots_.size()) grow(n * 2);
    }
    void clear() {
        list_.clear();
        slots_.clear();
        maybe_.clear();
    }

private:
    static uint32_t hash(const Object* o) { return uint32_t(reinterpret_cast<uintptr_t>(o) >> 3) * 0x9e3779b1u; }
    void mark(const Object* o) {
        const uint32_t bit = hash(o) >> (shift_ - 2);
        maybe_[bit / 32] |= 1u << (bit % 32);
    }
    size_t find(const Object* o) const {
        const size_t mask = slots_.size() - 1;
        size_t at = hash(o) >> shift_;
        while (slots_[at] && list_[slots_[at] - 1] != o) at = (at + 1) & mask;
        return at;
    }
    void grow(size_t wanted) {
        size_t size = 16;
        shift_ = 28;
        while (size < wanted) {
            size *= 2;
            --shift_;
        }
        slots_.assign(size, 0);
        maybe_.assign(size / 8, unload_slow ? UINT32_MAX : 0);
        for (size_t i = 0; i < list_.size(); ++i) {
            slots_[find(list_[i])] = uint32_t(i + 1);
            mark(list_[i]);
        }
    }

    std::vector<Object*> list_;
    std::vector<uint32_t> slots_;  // position in list_ plus one, 0: free
    std::vector<uint32_t> maybe_;  // four bits per slot, set for the hash of each member
    unsigned shift_ = 28;
};

// Takes the objects of a set out of a table that has objects as keys. Reads
// the table, not the set: a level is much longer than what is kept about it.
template <class Table> void erase_keys(Table& table, const ObjectSet& removed) {
    for (auto it = table.begin(); it != table.end();)
        if (removed.count(it->first)) it = table.erase(it);
        else ++it;
}

}  // namespace amr
