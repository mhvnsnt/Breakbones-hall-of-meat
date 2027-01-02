#pragma once
#include "vita/alice_file.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace amr::vita {

// The vertex rows of a cast in plain memory, for the tools that skin without a renderer. A change of the zone without a
// level pack gives the weapons other rows (Sp01VitaCharacters::load_weapons). The console makes a new renderer then, and
// a tool has to do the same: call fit() before each skin_multi. It refuses a mesh that is larger than its row, because
// the skinning would write behind the row without a word.
class SkinRows {
    std::vector<size_t> sizes_;
    std::vector<std::vector<AliceDrawVertex>> rows_;
    std::vector<AliceDrawVertex*> outputs_;
public:
    template <class Cast>  // Sp01VitaCharacters, or a small one in the tests
    static void check(const Cast& cast, const std::vector<size_t>& sizes) {
        for (size_t i = 0; i < sizes.size(); ++i)
            if (const int mesh = cast.draw_mesh(i); mesh >= 0 && cast.npcs[size_t(mesh)].vertices.size() > sizes[i])
                throw std::runtime_error("skin row " + std::to_string(i) + " has room for " + std::to_string(sizes[i]) +
                                         " vertices, its mesh has " + std::to_string(cast.npcs[size_t(mesh)].vertices.size()));
    }
    // True when the rows are new, so nothing that was skinned before is left in them.
    template <class Cast>
    bool fit(const Cast& cast) {
        auto sizes = cast.draw_capacities();
        const bool renewed = sizes != sizes_;
        if (renewed) {
            sizes_ = std::move(sizes);
            rows_.clear();
            outputs_.clear();
            for (const size_t n : sizes_) rows_.emplace_back(n);
            for (auto& row : rows_) outputs_.push_back(row.data());
        }
        check(cast, sizes_);
        return renewed;
    }
    AliceDrawVertex* const* outputs() const { return outputs_.data(); }
    size_t size() const { return rows_.size(); }
    const std::vector<AliceDrawVertex>& operator[](size_t i) const { return rows_[i]; }
};

}  // namespace amr::vita
