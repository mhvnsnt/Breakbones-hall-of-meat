// The names of one package while a reader thread holds it: the text of all of
// them in one block and one index over it. The game's own table keeps strings.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace amr {

class NameBlock {
public:
    // Room for `names` names of `bytes` of text in all.
    void reserve(size_t names, size_t bytes) {
        // A reader adds a few of its own after the package's.
        text_.reserve(bytes + 512);
        starts_.reserve(names + 32);
        size_t want = 64;
        while (want < (names + 32) * 2) want *= 2;
        if (want > slots_.size()) index(want);
    }
    uint32_t intern(std::string_view s) {
        if ((size() + 1) * 2 > slots_.size()) index(slots_.empty() ? 64 : slots_.size() * 2);
        uint32_t& slot = slots_[place(s)];
        if (!slot) {
            text_.insert(text_.end(), s.begin(), s.end());
            starts_.push_back(uint32_t(text_.size()));
            slot = uint32_t(size());
        }
        return slot - 1;
    }
    uint32_t find(std::string_view s) const {
        return slots_.empty() ? UINT32_MAX : slots_[place(s)] - 1;  // An empty place is 0.
    }
    // Until the next intern().
    std::string_view text(uint32_t index) const {
        return {text_.data() + starts_[index], starts_[index + 1] - starts_[index]};
    }
    size_t size() const { return starts_.size() - 1; }
    size_t text_bytes() const { return text_.capacity(); }
    size_t index_bytes() const { return (starts_.capacity() + slots_.capacity()) * sizeof(uint32_t); }

private:
    static uint8_t lower(char c) { return uint8_t(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); }
    static bool same(std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (lower(a[i]) != lower(b[i])) return false;
        return true;
    }
    // Where `s` is, or the empty place where it goes. At least half are empty.
    size_t place(std::string_view s) const {
        uint32_t h = 2166136261u;
        for (char c : s) h = (h ^ lower(c)) * 16777619u;
        h ^= h >> 15;
        for (size_t i = h & (slots_.size() - 1);; i = (i + 1) & (slots_.size() - 1))
            if (!slots_[i] || same(text(slots_[i] - 1), s)) return i;
    }
    void index(size_t places) {
        slots_.clear();
        slots_.reserve(places);
        slots_.resize(places);
        for (uint32_t i = 0; i < size(); ++i) slots_[place(text(i))] = i + 1;
    }

    std::vector<char> text_;
    std::vector<uint32_t> starts_{0};  // One more than the names: the end of the last.
    std::vector<uint32_t> slots_;      // Index + 1, 0 when empty. A power of two.
};

}  // namespace amr
