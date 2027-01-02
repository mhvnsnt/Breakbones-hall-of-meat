// Our side of list.py: one case a line on the input, one answer a line on the output. Floats are their bits.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

#include "core/ui/widget_list.h"

using namespace amr::ui;

namespace {
float number() {
    std::string word;
    std::cin >> word;
    const uint32_t bits = uint32_t(std::stoul(word, nullptr, 16));
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}
int whole() {
    int v = 0;
    std::cin >> v;
    return v;
}
std::u16string text() {
    std::string word;
    std::cin >> word;
    std::u16string out;
    for (size_t i = 1; i + 4 <= word.size(); i += 4) out.push_back(char16_t(std::stoul(word.substr(i, 4), nullptr, 16)));
    return out;
}
void put(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    std::printf("%08x ", bits);
}
void put(const ListBox& b) { put(b.x), put(b.y), put(b.w), put(b.h); }

ListCell cell() {
    ListCell c;
    for (float* v : {&c.size[0], &c.size[1], &c.padding[0], &c.padding[1], &c.scale, &c.line}) *v = number();
    c.clip = uint8_t(whole());
    c.auto_scale = uint8_t(whole());
    return c;
}

void list_case() {
    ListLayout list;
    float edges[4];
    for (float& v : edges) v = number();
    for (float* v : {&list.row_height, &list.column_width, &list.minimum_column, &list.spacing, &list.padding, &list.header_padding, &list.bar, &list.height})
        *v = number();
    list.size[0] = edges[2] - edges[0];
    list.size[1] = edges[3] - edges[1];
    list.columns_mode = CellSize(whole());
    list.rows_mode = CellSize(whole());
    list.wrap = ListWrap(whole());
    list.index = whole();
    list.top = whole();
    list.any = whole() != 0;
    const bool every_other = whole() != 0;
    const int columns = whole(), rows = whole();
    list.columns.resize(size_t(columns));
    for (auto& c : list.columns) c.size = number(), c.header = cell();
    list.rows.resize(size_t(rows));
    std::vector<bool> enabled;
    for (int i = 0; i < rows; ++i) {
        list.rows[size_t(i)].source = 100 + i;
        enabled.push_back(whole() != 0);
        for (int c = 0; c < columns; ++c) list.rows[size_t(i)].cells.push_back(cell());
    }
    list.enabled = [&](int32_t i) { return bool(enabled[size_t(i)]); };
    // The size of a text in a box: as list.py answers for the PC.
    list.format = [&](int32_t, int32_t, const ListBox& box, ListCell& c) {
        put(box);
        c.size[0] = c.clip ? std::min(c.size[0], box.w) : c.size[0];
        c.size[1] = c.line * 1.25f;
    };
    ListBox box{edges[0], edges[1], edges[2] - edges[0] - list.bar, edges[3] - edges[1]};
    list.place_columns(box);
    list.count_visible(box.h);
    list.format_rows(box);
    for (const auto& c : list.columns) put(c.size), put(c.place);
    std::printf("%d %d %d | ", list.index, list.top, list.visible);
    for (int n = whole(); n > 0; --n) {
        const int what = whole(), a = whole(), b = whole(), c = whole();
        bool done = false;
        int to = -1;
        if (what == 0) done = list.set_index(a, b);
        if (what == 1) done = list.set_top(a, b);
        if (what == 2) to = list.navigate(a, b, c, &done);
        if (to >= 0) list.set_index(to, true);
        std::printf("%d %d %d ", done, list.index, list.top);
        for (const auto& row : list.rows) std::printf("%d", int(row.state));
        for (const int one : list.selected) std::printf(",%d", one);
        std::printf(" | ");
    }
    list_boxes(
        list, edges, every_other, [](int32_t i, const ListBox& b) { std::printf("o%d ", i), put(b); },
        [](int32_t, int32_t, const ListBox& b) { put(b); });
}

void sort_case() {
    ListOrder order;
    order.primary = whole();
    order.secondary = whole();
    order.reverse[0] = whole() != 0;
    order.reverse[1] = whole() != 0;
    order.exact = whole() != 0;
    struct Row {
        std::u16string text[2];
        int source;
    };
    std::vector<Row> rows;
    rows.resize(size_t(whole()));
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i].source = int(i);
        for (auto& t : rows[i].text) t = text();
    }
    for (int i = 0; i < 2; ++i)
        if (const int column = i ? order.secondary : order.primary; column >= 0) order.kind[i] = list_kind(rows[0].text[column]);
    const auto pair = [&](int32_t i, std::u16string (&out)[2]) {
        out[0] = rows[size_t(i)].text[order.primary];
        if (order.secondary >= 0) out[1] = rows[size_t(i)].text[order.secondary];
    };
    list_sort(
        int32_t(rows.size()),
        [&](int32_t a, int32_t b) {
            std::u16string x[2], y[2];
            pair(a, x), pair(b, y);
            return list_compare(order, x, y);
        },
        [&](int32_t a, int32_t b) { std::swap(rows[size_t(a)], rows[size_t(b)]); });
    for (const auto& row : rows) std::printf("%d ", row.source);
}

void stretch_case() {
    struct Row {
        std::u16string name, flag;
        int source;
    };
    std::vector<Row> rows;
    rows.resize(size_t(whole()));
    for (size_t i = 0; i < rows.size(); ++i) rows[i].name = text(), rows[i].flag = text(), rows[i].source = int(i);
    list_sort(
        int32_t(rows.size()),
        [&](int32_t a, int32_t b) {
            const auto &x = rows[size_t(a)], &y = rows[size_t(b)];
            return stretch_compare(x.flag, x.source, y.flag, y.source);
        },
        [&](int32_t a, int32_t b) { std::swap(rows[size_t(a)], rows[size_t(b)]); });
    for (const auto& row : rows) std::printf("%d ", row.source);
}

void sorted_case() {
    ListLayout list;
    const bool shown = whole() != 0;
    list.any = whole() != 0;
    list.index = whole(), list.top = whole(), list.visible = whole();
    list.rows.resize(size_t(whole()));
    std::vector<int> enabled;
    for (size_t i = 0; i < list.rows.size(); ++i) enabled.push_back(whole());
    list.enabled = [&](int32_t i) { return enabled[size_t(i)] != 0; };
    for (auto& row : list.rows) row.source = 100 + whole();
    for (int n = whole(); n > 0; --n) list.selected.push_back(whole());
    for (auto& row : list.rows) row.state = list.chosen(row.source) ? CellState::Selected : CellState::Normal;
    list.sorted(list.index >= 0 ? 100 + list.index : -1, shown);
    std::printf("%d %d ", list.index, list.top);
    for (const auto& row : list.rows) std::printf("%d", int(row.state));
    for (const int one : list.selected) std::printf(",%d", one);
    for (const auto& row : list.rows) std::printf(" %d", row.source);
}

void bar_case() {
    float v[6];
    for (float& one : v) one = number();  // the start, the end, the part, the least, the place, the bar
    const float length = marker_length(v[0], v[1], v[2], v[3]);
    put(length), put(marker_place(v[0], v[1], length, v[4], v[5])), put(marker_nudge(v[0], v[1], v[2]));
    float now = v[2];
    const bool moved = scroll_part(now, v[4]);
    std::printf("%d ", moved), put(now);
}
}  // namespace

int main() {
    std::string kind;
    while (std::cin >> kind) {
        if (kind == "L") list_case();
        if (kind == "S") sort_case();
        if (kind == "T") stretch_case();
        if (kind == "R") sorted_case();
        if (kind == "B") bar_case();
        std::printf("\n");
    }
}
