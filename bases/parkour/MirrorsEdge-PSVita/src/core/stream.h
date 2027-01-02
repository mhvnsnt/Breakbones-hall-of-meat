// Bounds-checked byte reader for UE3 package data (big-endian on Xbox 360).
// Errors are sticky: after the first out-of-range read every value is 0 and
// ok() stays false, so a parser can check once at the end of a block.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace amr {

// How far into a buffer a parse reaches: the largest end position any read or
// seek asked for. A loader that reads export bodies from disk uses it to tell
// which part of a body the runtime needs (the tagged prefix) and which part it
// never touches (the cooked native data after the tags).
struct ReaderTrace {
    size_t max_pos = 0;
    // Set when a read asked for bytes that were not loaded (a streaming body
    // that was read only up to its tag list). The read fails; a nonzero count
    // means a parse needed more of the body than the loader kept.
    bool overrun = false;
};

class Reader {
public:
    Reader() = default;
    Reader(const uint8_t* data, size_t size, bool big_endian = true)
        : d_(data), n_(size), be_(big_endian), loaded_(size) {}

    bool ok() const { return ok_; }
    size_t pos() const { return p_; }
    size_t size() const { return n_; }
    size_t remaining() const { return p_ <= n_ ? n_ - p_ : 0; }
    // Bytes that are backed by real data. A streamed body may hold only its
    // tagged prefix while size() still reports the full serial size.
    size_t loaded() const { return loaded_; }
    void set_loaded(size_t n) { loaded_ = n < n_ ? n : n_; }
    const uint8_t* data() const { return d_; }
    const uint8_t* here() const { return d_ + p_; }
    // Copies of a reader share the trace, so a value parsed through a
    // sub-reader still counts towards the enclosing body.
    void trace(ReaderTrace* t) { trace_ = t; }
    void seek(size_t p) {
        if (p > n_) { fail(); return; }
        p_ = p;
        if (trace_ && p_ > trace_->max_pos) trace_->max_pos = p_;
    }
    void skip(size_t k) { seek(p_ + k); }
    void fail() { ok_ = false; p_ = n_; }

    uint8_t u8() {
        if (!need(1)) return 0;
        return d_[p_++];
    }
    uint16_t u16() {
        if (!need(2)) return 0;
        uint16_t v = be_ ? uint16_t(d_[p_] << 8 | d_[p_ + 1]) : uint16_t(d_[p_ + 1] << 8 | d_[p_]);
        p_ += 2;
        return v;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint8_t* b = d_ + p_;
        uint32_t v = be_ ? (uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3])
                         : (uint32_t(b[3]) << 24 | uint32_t(b[2]) << 16 | uint32_t(b[1]) << 8 | b[0]);
        p_ += 4;
        return v;
    }
    int32_t i32() { return int32_t(u32()); }
    uint64_t u64() {
        uint64_t a = u32(), b = u32();
        return be_ ? (a << 32 | b) : (b << 32 | a);
    }
    float f32() {
        uint32_t v = u32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    void bytes(void* out, size_t k) {
        // An empty serialized array can have a null destination. Still
        // check the cursor against the loaded prefix and update its trace.
        if (!k) { need(0); return; }
        if (!need(k)) { std::memset(out, 0, k); return; }
        std::memcpy(out, d_ + p_, k);
        p_ += k;
    }
    // FString: int32 length including the terminator; negative means UTF-16.
    // UTF-16 is narrowed to Latin-1 with '?' for anything above 0xFF; the
    // runtime keeps script strings as 8-bit (see docs/KNOWN_DIVERGENCES.md).
    // The same text without a string of its own: in the bytes of the reader, or
    // in `wide` when the file holds UTF-16.
    std::string_view fstring_view(std::string& wide) {
        const Reader start = *this;
        const int32_t n = i32();
        if (n <= 0) {
            *this = start;
            return wide = fstring();
        }
        if (!need(size_t(n))) return {};
        std::string_view s(reinterpret_cast<const char*>(d_ + p_), size_t(n));
        p_ += size_t(n);
        while (!s.empty() && s.back() == '\0') s.remove_suffix(1);
        return s;
    }
    std::string fstring() {
        int32_t n = i32();
        std::string s;
        if (n > 0) {
            if (!need(size_t(n))) return s;
            s.assign(reinterpret_cast<const char*>(d_ + p_), size_t(n));
            p_ += size_t(n);
        } else if (n < 0) {
            if (n < -(1 << 24) || !need(size_t(-n) * 2)) { fail(); return s; }
            s.reserve(size_t(-n));
            for (int32_t i = 0; i < -n; ++i) {
                uint16_t c = u16();
                s.push_back(c < 0x100 ? char(c) : '?');
            }
        }
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }

private:
    bool need(size_t k) {
        if (!ok_ || k > n_ || p_ > n_ - k) { fail(); return false; }
        if (p_ + k > loaded_) {
            if (trace_) trace_->overrun = true;
            fail();
            return false;
        }
        if (trace_ && p_ + k > trace_->max_pos) trace_->max_pos = p_ + k;
        return true;
    }
    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    size_t p_ = 0;
    bool be_ = true;
    bool ok_ = true;
    size_t loaded_ = 0;
    ReaderTrace* trace_ = nullptr;
};

}  // namespace amr
