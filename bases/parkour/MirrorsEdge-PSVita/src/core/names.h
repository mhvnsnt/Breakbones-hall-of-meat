// Global name table. UE3 compares names case-insensitively, so interning keys
// on the lower-case spelling and keeps the first spelling seen for display.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "literal.h"
#include "name_block.h"
#include "perf.h"

namespace amr {

struct Name {
    uint32_t index = 0;   // 0 is always "None"
    int32_t number = 0;   // UE3 instance suffix: 0 = none, n = "_<n-1>"
    bool operator==(const Name& o) const { return index == o.index && number == o.number; }
    bool operator!=(const Name& o) const { return !(*this == o); }
    bool none() const { return index == 0 && number == 0; }
};

// Each package reader gives every name its own strings, as before.
// names_apart.flag on the console, ME_NAMES_APART on the host.
extern bool names_apart;

// The text of two names, as UE3 compares them. The table shows the spelling it
// has met first, so the text of a live name can differ from the text in a cooked
// file, or from a literal, in its capitals. Compare two live names with ==.
inline bool same_name(std::string_view a, std::string_view b) {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (low(a[i]) != low(b[i])) return false;
    return true;
}

class NameTable {
public:
    // `block` is for the table of one package on its reader thread.
    explicit NameTable(bool profile = true, bool block = false) : profile_(profile) {
        if (block) block_.emplace();
        intern("None");
    }
    uint32_t intern(const std::string& s) {
        if (block_) return block_->intern(s);
        std::string k = lower(s);
        auto it = map_.find(k);
        if (it != map_.end()) return it->second;
        uint32_t id = uint32_t(text_.size());
        text_.push_back(s);
        map_.emplace(std::move(k), id);
        return id;
    }
    // Same, for text without a string of its own. `key` is scratch of the caller.
    uint32_t intern(std::string_view s, std::string& key) {
        if (block_) return block_->intern(s);
        key.assign(s);
        for (char& c : key)
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        auto it = map_.find(key);
        if (it != map_.end()) return it->second;
        const uint32_t id = uint32_t(text_.size());
        text_.emplace_back(s);
        map_.emplace(key, id);
        return id;
    }
    // Before the names of a package. Only a block takes the hint.
    void reserve(size_t names, size_t bytes) {
        if (block_) block_->reserve(names, bytes);
    }
    bool in_block() const { return block_.has_value(); }
    // Same, for the string literals that dominate the per-tick lookups (the
    // engine's property and event names). A hit costs one comparison of the
    // address. The memo behind it re-checks the text, so it is correct for
    // any buffer a caller passes. Single-threaded runtime, like the table itself.
    uint32_t intern(const char* s) {
        const uint32_t known = literal(s);
        if (known != UINT32_MAX) return known;
        if (block_) {
            const uint32_t id = block_->intern(s);
            keep_literal(s, id);
            return id;
        }
        auto it = literal_memo_.find(s);
        if (it != literal_memo_.end() && it->second.text == s) {
            keep_literal(s, it->second.index);
            return it->second.index;
        }
        const uint32_t id = intern(std::string(s));
        literal_memo_[s] = Memo{id, s};
        keep_literal(s, id);
        return id;
    }
    // The index of a literal seen before, else UINT32_MAX.
    uint32_t literal(const char* s) const {
        const Literal& slot = literals_[address_slot(s, nullptr, kLiteralBits)];
        return slot.text == s ? slot.index : UINT32_MAX;
    }
    // For the off switch, once names have been made already.
    void forget_literals() { literals_.fill(Literal{}); }
    void keep_literal(const char* s, uint32_t index) {
        if (is_literal(s)) literals_[address_slot(s, nullptr, kLiteralBits)] = {s, index};
    }
    Name make(const std::string& s, int32_t number = 0) {
        if (profile_ && perf::on) perf::bump(perf::kNameMake);
        return Name{intern(s), number};
    }
    Name make(const char* s, int32_t number = 0) {
        if (profile_ && perf::on) perf::bump(perf::kNameMake);
        return Name{intern(s), number};
    }
    // A name built from text the way UE3 FName::Init splits it
    // (SplitNameWithCheck): empty text is None, and a trailing "_<digits>"
    // becomes the instance number unless the digits are several and start
    // with 0 or exceed MAXINT. "Grunt_Min_die_2" is "Grunt_Min_die", number 3.
    Name make_split(const std::string& s) {
        if (s.empty()) return Name{};
        const size_t last = s.size() - 1;
        auto digit = [&](size_t i) { return s[i] >= '0' && s[i] <= '9'; };
        if (digit(last)) {
            size_t ch = last;
            while (digit(ch) && ch > 0) --ch;
            if (s[ch] == '_' && (s[ch + 1] != '0' || last - ch == 1)) {
                uint64_t value = 0;
                bool fits = true;
                for (size_t i = ch + 1; i <= last && fits; ++i) {
                    value = value * 10 + uint64_t(s[i] - '0');
                    fits = value <= 0x7FFFFFFFu;
                }
                if (fits) {
                    const int32_t number = value == INT32_MAX ? INT32_MIN : int32_t(value) + 1;
                    return ch ? make(s.substr(0, ch), number) : Name{};
                }
            }
        }
        return make(s);
    }
    // Returns index or UINT32_MAX when the name was never interned.
    uint32_t find(const std::string& s) const {
        if (block_) return block_->find(s);
        auto it = map_.find(lower(s));
        return it == map_.end() ? UINT32_MAX : it->second;
    }
    // Not for a block: it has no strings.
    const std::string& text(uint32_t index) const { return text_[index]; }
    // Until the next name.
    std::string_view view(uint32_t index) const {
        return block_ ? block_->text(index) : std::string_view(text_[index]);
    }
    std::string str(const Name& n) const {
        if (n.index >= size()) return "<bad-name>";
        std::string text(view(n.index));
        if (n.number == 0) return text;
        // The largest accepted decimal suffix uses the high bit of the
        // raw instance number in the cook. Decode it without signed overflow.
        const int32_t suffix = n.number == INT32_MIN ? INT32_MAX : n.number - 1;
        text += '_';
        text += std::to_string(suffix);
        return text;
    }
    size_t size() const { return block_ ? block_->size() : text_.size(); }

    // Resident bytes: the display spellings, the lower-case map keys and the
    // map itself. Counters for the memory report, not a behaviour.
    struct Memory {
        uint64_t text = 0;    // std::string objects + their heap text
        uint64_t keys = 0;    // lower-case key strings
        uint64_t map = 0;     // map nodes and buckets
        uint64_t total() const { return text + keys + map; }
    };
    Memory memory() const {
        Memory m;
        if (block_) {
            m.text = block_->text_bytes();
            m.map = block_->index_bytes();
            return m;
        }
        m.text = text_.capacity() * sizeof(std::string);
        for (const std::string& s : text_)
            if (s.capacity() >= 32) m.text += s.capacity() + 1;
        for (const auto& kv : map_) {
            if (kv.first.capacity() >= 32) m.keys += kv.first.capacity() + 1;
            m.map += sizeof(std::pair<const std::string, uint32_t>) + sizeof(void*);
        }
        m.map += map_.bucket_count() * sizeof(void*);
        return m;
    }

    static std::string lower(const std::string& s) {
        std::string r(s);
        for (char& c : r)
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return r;
    }

private:
    struct Memo {
        uint32_t index = 0;
        std::string text;
    };
    struct Literal {
        const char* text = nullptr;
        uint32_t index = UINT32_MAX;
    };
    static constexpr unsigned kLiteralBits = 11;
    std::array<Literal, size_t(1) << kLiteralBits> literals_{};
    bool profile_;
    std::optional<NameBlock> block_;  // Then the strings and the map stay empty.
    std::vector<std::string> text_;
    std::unordered_map<std::string, uint32_t> map_;
    std::unordered_map<const char*, Memo> literal_memo_;
};

NameTable& names();  // game-owner table

}  // namespace amr
