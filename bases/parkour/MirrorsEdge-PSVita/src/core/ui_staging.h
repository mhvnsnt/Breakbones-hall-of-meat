#pragma once

#include <memory>

#include "ui_layout.h"

namespace amr {

// A single render owner polls this worker. The layout and pinned pages are
// immutable after publication. The transient bundle belongs to the owner
// until it requests another movie. No frame waits for the worker.
class UiStaging {
public:
    static constexpr size_t pinned_limit = 1152 * 1024;
    static constexpr size_t movie_limit = 1536 * 1024;

    explicit UiStaging(std::string path);
    ~UiStaging();
    const UiLayout* layout() const;
    const std::string* error() const;
    void request(UiAsset asset, const std::string& language);
    const uint8_t* pixels(uint16_t page) const;

private:
    struct Worker;
    std::unique_ptr<Worker> worker_;
};

} // namespace amr
