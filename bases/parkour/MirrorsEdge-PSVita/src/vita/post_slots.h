#pragma once

namespace amr::vita {

// Each reader can keep its table for many frames. A frame number alone
// cannot identify a free slot after a run of unchanged colours. Keep the
// last two bindings, including repeats. The shared scene buffers already
// require retirement before the next submission.
class PostSlots {
public:
    static constexpr unsigned count = 3;
    unsigned current() const { return current_; }

    unsigned bind(unsigned frame, bool write) {
        // The first bind can use the original allocation even when it
        // needs a build. No draw has sampled this table yet.
        if (previous_ == count) return previous_ = current_;
        const unsigned last = current_;
        if (write) {
            current_ = frame % count;
            while (current_ == last || current_ == previous_) current_ = (current_ + 1) % count;
        }
        previous_ = last;
        return current_;
    }
private:
    unsigned current_ = 0, previous_ = count;
};

} // namespace amr::vita
