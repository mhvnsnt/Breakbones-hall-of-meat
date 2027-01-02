#include "core/ui/widget_list.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core/ui/widget_text.h"

namespace amr::ui {

float ListLayout::column(int32_t i) const {
    float width = 0.f;
    if (columns_mode == CellSize::Uniform) {
        if (!columns.empty()) width = (size[0] - bar) / float(int32_t(columns.size()));
        return width != 0.f ? width : column_width;
    }
    if (i >= 0 && i < int32_t(columns.size())) width = columns[size_t(i)].size;
    if (width == 0.f) width = column_width;
    return std::max(width, minimum_column);
}

float ListLayout::row(int32_t i, bool unformatted) const {
    if (rows_mode == CellSize::Uniform && visible >= 1)
        if (const float height = size[1] / float(visible); height != 0.f) return height;
    float tall = 0.f, around = 0.f;
    const auto look = [&](const ListCell& cell) {
        float h = cell.size[1];
        if (h == 0.f || unformatted) {
            h = cell.line;
            if (cell.auto_scale == uint8_t(AutoScale::Resolution)) h = h * height * (1.f / 768.f);
            else if (cell.auto_scale == uint8_t(AutoScale::None)) h = cell.scale * h;
        }
        tall = std::max(tall, h);
        around = std::max(around, cell.padding[1] * 2.f);
    };
    if (rows_mode == CellSize::Constrain || rows_mode == CellSize::AdjustList) {
        if (i < 0 || i >= count())
            for (const auto& c : columns) look(c.header);
        else
            for (const auto& c : rows[size_t(i)].cells) look(c);
    }
    if (tall == 0.f) tall = row_height;
    return padding + around + tall;
}

bool ListLayout::set_top(int32_t wanted, bool clamp) {
    if (clamp && (wanted < 0 || wanted >= count())) wanted = count() < 1 ? -1 : std::min(std::max(wanted, 0), count() - 1);
    const int32_t before = top;
    top = count() < wanted + visible ? std::max(count() - visible, 0) : wanted;
    return top != before;
}

namespace {

bool stops(const ListCell& cell) { return cell.clip == uint8_t(Clip::None) || cell.clip == uint8_t(Clip::Wrap); }

// One line of cells, 0xC94570 and 0xC94BB0: each string is laid out in what its column leaves, and a wide one pushes
// the next. `size` gives the width of the column, before its string.
template <class Size, class Format>
void lay_out(const ListLayout& list, size_t count, const ListBox& box, float bottom, float right, float around,
             const Size& size, const Format& format) {
    float x = box.x;
    for (size_t i = 0; i < count; ++i) {
        const float width = size(int32_t(i), right - x);
        ListBox inner{x, box.y, std::min(width, right - x), bottom};
        auto next = x + width;
        ListCell* cell = format(int32_t(i), nullptr);
        if (right - x < std::floor(width) && stops(*cell)) break;
        const float down = around * 0.5f + cell->padding[1];
        inner.x = list.padding * 0.5f + cell->padding[0] + inner.x;
        inner.y = down + inner.y;
        inner.w = inner.w - (cell->padding[0] + list.padding);
        inner.h = inner.h - down;
        format(int32_t(i), &inner);
        const float wide = cell->padding[0] * 2.f + cell->size[0] + list.padding;
        if (width < wide) next = (wide - width) + next;
        x = next;
        if (x == right || right < std::floor(x)) break;
    }
}

}  // namespace

void ListLayout::place_columns(ListBox& box) {
    const float right = box.x + box.w, bottom = box.y + box.h;
    const float tall = row(-1, true);
    lay_out(
        *this, columns.size(), box, std::min(tall, bottom - box.y) + box.y, right, header_padding,
        [&](int32_t i, float left) {
            if (i != int32_t(columns.size()) - 1) return column(i);
            columns[size_t(i)].size = left;
            if (resized) resized(i, left);
            return left;
        },
        [&](int32_t i, const ListBox* inner) {
            auto& cell = columns[size_t(i)].header;
            if (inner) format(-1, i, *inner, cell);
            return &cell;
        });
    float x = box.x;
    for (size_t i = 0; i < columns.size(); ++i) {
        columns[i].place = x;
        x = column(int32_t(i)) + x;
    }
}

void ListLayout::count_visible(float limit) {
    if (count() < 1 || top == -1) {
        visible = 0;
        return;
    }
    int32_t i = top;
    float used = 0.f;
    for (; i < count(); ++i) {
        const double sum = double(row(i, true)) + double(used);
        used = float(sum);
        if (double(limit) <= sum) break;
        if (i < count() - 1) used = used + spacing;
    }
    if (i == count() && used < limit && top > 0) {
        int32_t first = top, before;
        double sum;
        do {
            before = first--;
            if (first < 0) break;
            sum = double(row(first, true)) + double(used) + double(spacing);
            used = float(sum);
        } while (sum < double(limit));
        set_top(before, true);
    }
    visible = std::min(i - top, count());
}

void ListLayout::format_rows(const ListBox& all) {
    ListBox box = all;
    for (int32_t i = top; i < top + visible && i >= 0 && i < count(); ++i) {
        box.h = row(i, true);
        auto& cells = rows[size_t(i)].cells;
        lay_out(
            *this, cells.size(), box, box.y + box.h, box.x + box.w, padding, [&](int32_t c, float) { return column(c); },
            [&](int32_t c, const ListBox* inner) {
                if (inner) format(i, c, *inner, cells[size_t(c)]);
                return &cells[size_t(c)];
            });
        box.y = float(double(spacing) + double(box.y) + double(box.h));
    }
}

int32_t ListLayout::navigate(bool forward, bool page, bool across, bool* taken) const {
    const int32_t line = across ? int32_t(columns.size()) : visible, sign = forward ? 1 : -1;
    int32_t step = page ? visible * sign : sign;
    *taken = false;
    if (line <= 0 || step == 0 || count() < 2) return -1;
    if (across) {
        *taken = true;
        return -1;
    }
    const int32_t end = forward ? count() - 1 : 0;
    // Without a choice and with every element refused the program turns here for ever; ours gives up.
    for (int32_t at = index, tries = 2 * count() + 2; tries; --tries) {
        const bool over = at == end;
        at = std::min(std::max(at + step, 0), count() - 1);
        if (over) {
            if (wrap == ListWrap::None) return -1;
            at = ((forward ? -1 : count()) + step) % count();
        }
        if (at == index || at < 0 || at >= count()) return -1;
        if (can(at)) {
            *taken = true;
            return at;
        }
        step = sign;
    }
    return -1;
}

bool ListLayout::chosen(int32_t source) const { return std::find(selected.begin(), selected.end(), source) != selected.end(); }

int32_t ListLayout::find(int32_t source) const {
    for (int32_t i = 0; i < count(); ++i)
        if (rows[size_t(i)].source == source) return i;
    return -1;
}

void ListLayout::select(int32_t i, bool on) {
    if (i < 0 || i >= count()) return;
    on = on && can(i);
    auto& row = rows[size_t(i)];
    row.state = on ? CellState::Selected : index == i ? CellState::Active : CellState::Normal;
    if (on) selected.push_back(row.source);
    else selected.erase(std::remove(selected.begin(), selected.end(), row.source), selected.end());
}

bool ListLayout::set_index(int32_t wanted, bool clamp) {
    if (clamp) wanted = count() < 1 ? -1 : std::min(std::max(wanted, 0), count() - 1);
    else if (wanted < 0 || wanted >= count()) wanted = -1;
    if (wanted != -1 && !can(wanted)) return false;
    if (allowed && !allowed()) return false;
    const int32_t before = index;
    index = wanted;
    if (index < 0 || visible < 1) set_top(-1, true);
    else if (index < top) set_top(index, clamp);
    else if (top + visible <= index) set_top(index - visible + 1, clamp);
    else if (top > 0 && count() < top + visible) set_top(count() - visible - 1, clamp);
    else if (top == -1) set_top(0, clamp);
    if (index == before) {
        if (index >= 0 && !chosen(current())) select(index, true);
        return false;
    }
    select(before, false);
    select(index, true);
    return true;
}

void ListLayout::sorted(int32_t source, bool shown) {
    selected.erase(std::remove_if(selected.begin(), selected.end(), [&](int32_t one) { return find(one) < 0; }), selected.end());
    const int32_t now = find(source);
    if (shown ? now == -1 || set_index(now, true) : now == index) return;
    select(now, false);
    select(index, true);
}

void list_boxes(const ListLayout& list, const float* edges, bool every_other,
                const std::function<void(int32_t, const ListBox&)>& overlay,
                const std::function<void(int32_t, int32_t, const ListBox&)>& cell) {
    const float right = edges[2] - list.bar, x0 = edges[0];
    float y = edges[1];
    for (int32_t n = list.top; n < list.top + list.visible; ++n) {
        const int32_t i = list.wrap == ListWrap::Smooth && list.count() ? n % list.count() : n;
        if (i < 0 || i >= list.count()) break;
        const auto& row = list.rows[size_t(i)];
        const float tall = list.row(i, false);
        if (!row.cells.empty() && (!every_other || row.state == CellState::Selected || (i + 1) % 2 == 0))
            overlay(i, {x0, y, right - x0, tall});
        float x = x0;
        for (int32_t c = 0; c < int32_t(row.cells.size()); ++c) {
            float width = list.column(c);
            if (x == right || right < std::floor(x)) break;
            const float left = right - x;
            const auto& text = row.cells[size_t(c)];
            const float next = x + width;
            if (left < std::floor(width)) {
                width = left;
                if (stops(text)) break;
            }
            const float half = list.padding * 0.5f;
            cell(i, c, {half + x + text.padding[0], half + y + text.padding[1], width - (text.padding[0] + list.padding),
                        tall - (half + text.padding[1])});
            x = next;
        }
        y = float(double(list.spacing) + double(y) + double(tall));
    }
}

ListOrder::Kind list_kind(const std::u16string& value) {
    std::string plain;
    for (const char16_t c : value)
        if (c != u'/') plain.push_back(c < 0x80 ? char(c) : 'x');
    if (plain.empty()) return ListOrder::Text;
    size_t i = plain[0] == '-' ? 1 : 0;
    bool point = false;
    for (; i < plain.size(); ++i)
        if (plain[i] == '.') {
            if (point) return ListOrder::Text;
            point = true;
        } else if (plain[i] < '0' || plain[i] > '9') {
            return ListOrder::Text;
        }
    return point ? ListOrder::Real : ListOrder::Whole;
}

int list_compare(const ListOrder& order, const std::u16string (&a)[2], const std::u16string (&b)[2]) {
    const auto plain = [](const std::u16string& text) {
        std::string out;
        for (const char16_t c : text) out.push_back(c < 0x80 ? char(c) : '?');
        return out;
    };
    const auto lower = [](char16_t c) { return c >= u'A' && c <= u'Z' ? char16_t(c + 32) : c; };
    int result = 0;
    for (int i = 0; i < 2 && !result; ++i) {
        if (i && order.secondary == -1) break;
        if (order.kind[i] == ListOrder::Whole) {
            result = std::atoi(plain(b[i]).c_str()) - std::atoi(plain(a[i]).c_str());
        } else if (order.kind[i] == ListOrder::Real) {
            result = int(float(double(float(std::atof(plain(b[i]).c_str()))) - std::atof(plain(a[i]).c_str())));
        } else {
            for (size_t k = 0; !result && (k < a[i].size() || k < b[i].size()); ++k) {
                char16_t x = k < a[i].size() ? a[i][k] : 0, y = k < b[i].size() ? b[i][k] : 0;
                if (!order.exact) x = lower(x), y = lower(y);
                result = int(x) - int(y);
            }
        }
        if (order.reverse[i]) result = -result;
    }
    return result;
}

int stretch_compare(const std::u16string& flag_a, int32_t a, const std::u16string& flag_b, int32_t b) {
    const bool last_a = flag_a == u"B" || flag_a == u"b", last_b = flag_b == u"B" || flag_b == u"b";
    return last_a == last_b ? a - b : int(last_a) - int(last_b);
}

void list_sort(int32_t count, const std::function<int(int32_t, int32_t)>& compare,
               const std::function<void(int32_t, int32_t)>& swap) {
    if (count < 2) return;
    std::vector<std::pair<int32_t, int32_t>> parts{{0, count - 1}};
    while (!parts.empty()) {
        auto [low, high] = parts.back();
        parts.pop_back();
        while (high - low + 1 > 8) {
            swap(low + (high - low + 1) / 2, low);
            int32_t up = low, down = high + 1;
            for (;;) {
                do ++up;
                while (up <= high && compare(up, low) <= 0);
                do --down;
                while (down > low && compare(down, low) >= 0);
                if (up > down) break;
                swap(up, down);
            }
            swap(low, down);
            if (down - 1 - low >= high - up) {
                if (low + 1 < down) parts.emplace_back(low, down - 1);
                low = up;
            } else {
                if (up < high) parts.emplace_back(up, high);
                high = down - 1;
            }
        }
        for (; low < high; --high) {
            int32_t most = low;
            for (int32_t i = low + 1; i <= high; ++i)
                if (compare(i, most) > 0) most = i;
            swap(most, high);
        }
    }
}

float marker_length(float start, float end, float part, float minimum) {
    const float zone = std::max(end - start, 0.f);
    return std::max(part * zone, minimum);
}
float marker_place(float start, float end, float length, float part, float bar) {
    const float zone = std::max(end - start, 0.f);
    const float place = float(double(std::min(start, end)) + double(part) * double(std::max(zone - length, 0.f)));
    return place - bar;
}
float marker_nudge(float start, float end, float part) { return part * std::max(end - start, 0.f); }
bool scroll_part(float& now, float wanted) {
    wanted = wanted < 0.f ? 0.f : wanted > 1.f ? 1.f : wanted;
    if (!(std::fabs(now - wanted) > float(1e-4))) return false;
    now = wanted;
    return true;
}

}  // namespace amr::ui
