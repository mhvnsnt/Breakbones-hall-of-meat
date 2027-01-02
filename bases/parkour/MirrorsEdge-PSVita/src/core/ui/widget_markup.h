// The markup inside a text of the interface: <Store:Field>.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace amr::ui {

// A piece of a text: plain, or a markup with its two halves.
struct Chunk {
    std::u16string source;
    std::u16string store, field;
    bool markup = false;
    bool usable() const { return !store.empty() && !field.empty(); }  // 0xCA9560
};

// 0xCAAF90, 0xCAAEE0, 0xCA92B0, 0xCA94D0, 0xCA93E0. `plain` (bIgnoreMarkup) leaves <...> as text: only the pair of
// characters 2 and 3 is a markup then. A markup without its end drops the rest of the text, as on the PC.
std::vector<Chunk> chunks(std::u16string_view text, bool plain);

// 0xC87350. Whether a value brings a markup of its own.
bool has_markup(std::u16string_view text, bool plain);

}  // namespace amr::ui
