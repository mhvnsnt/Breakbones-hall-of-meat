#include "core/ui/widget_markup.h"

#include <algorithm>

namespace amr::ui {
namespace {

constexpr size_t kNone = std::u16string_view::npos;
constexpr char16_t kOpen = 2, kClose = 3;

// 0xC85EB0. A backslash hides the character behind it.
size_t find(std::u16string_view text, char16_t what, size_t from = 0) {
    for (size_t i = from; i < text.size(); ++i) {
        if (text[i] == u'\\') ++i;
        else if (text[i] == what) return i;
    }
    return kNone;
}
size_t find_open(std::u16string_view text, bool plain) {
    const size_t at = find(text, kOpen);
    return plain ? at : std::min(at, find(text, u'<'));
}

}  // namespace

std::vector<Chunk> chunks(std::u16string_view text, bool plain) {
    std::vector<Chunk> out;
    text = text.substr(0, text.find(u'\0'));
    while (!text.empty()) {
        Chunk c;
        size_t size;
        c.markup = text[0] == kOpen || (!plain && text[0] == u'<');
        if (c.markup) {
            const size_t end = find(text, text[0] == kOpen ? kClose : u'>');
            if (end == kNone) break;
            size = end + 1;
            const auto inside = text.substr(1, end - 1);
            // The PC looks for the colon as far as the last character of the markup.
            const size_t colon = find(text.substr(0, size), u':', 1);
            c.store = colon == kNone ? inside : text.substr(1, colon - 1);
            if (colon != kNone) c.field = text.substr(colon + 1, end - colon - 1);
        } else {
            size = std::min(find_open(text, plain), text.size());
        }
        c.source = text.substr(0, size);
        text.remove_prefix(size);
        out.push_back(std::move(c));
    }
    return out;
}

bool has_markup(std::u16string_view text, bool plain) {
    text = text.substr(0, text.find(u'\0'));
    const size_t at = find_open(text, plain);
    return at != kNone && find(text, plain ? kClose : u'>', at) != kNone;
}

}  // namespace amr::ui
