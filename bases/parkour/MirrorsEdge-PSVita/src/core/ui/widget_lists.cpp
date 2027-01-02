// The lists of the menus: UIList with its presenter (UIComp_ListPresenter) and its sorter (UIComp_ListElementSorter).
// Which row stands where, which one is chosen and in what order they are is in widget_list; this file gives those rules
// the objects of the scripts, the data store and the texts.
#include <algorithm>
#include <utility>

#include "core/ui/data.h"
#include "core/ui/widget_list.h"
#include "core/ui/widget_objects.h"
#include "core/ui/widget_values.h"

namespace amr::ui {

struct ListState {
    ListLayout list;
    std::vector<std::vector<StringState>> cells;  // beside the rows of the layout
    std::vector<StringState> headers;
    bool reapply = true;  // bReapplyFormatting
};
struct Lists {
    std::unordered_map<const Object*, ListState> open;
};

namespace {

Runtime* running = nullptr;

template <class F>
F above(Runtime& r, F WidgetOps::*step) {
    const auto& tables = r.impl().widget_tables;
    for (const char* path : {"Engine.UIObject", "Engine.UIScreenObject"})
        if (const auto it = tables.find(path); it != tables.end() && it->second.*step) return it->second.*step;
    return nullptr;
}
int32_t number(const Object* o, const char* name) { return apt::property(o, name).as<int32_t>(PropKind::Int); }
Name cue(const Object* o, const char* name) { return apt::property(o, name).as<Name>(PropKind::Name); }
template <class T>
void put(const apt::Value& to, const T& value) {
    if (to.data) std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
}
std::string text_at(const apt::Value& value) {
    return value.data ? str_get(*reinterpret_cast<const ScriptArray*>(value.data)) : std::string();
}
Object* bar_of(Runtime& r, Object* o) { return r.world.get_object(o, "VerticalScrollbar"); }
Object* presenter_of(Runtime& r, Object* o) { return r.world.get_object(o, "CellDataComponent"); }
apt::Value schema(Runtime& r, Object* o) {
    auto* presenter = presenter_of(r, o);
    return presenter ? apt::property(presenter, "ElementSchema").field("Cells") : apt::Value{};
}

struct Source {
    Object* store = nullptr;
    std::string field;
};
Source source_of(Runtime& r, Object* o) {
    Source s;
    s.store = r.store(text_at(apt::property(o, "DataSource").field("MarkupString")), scene_of(r, o), &s.field);
    return s;
}

ListState& state_of(Runtime& r, Object* o) {
    auto& all = r.impl().lists;
    if (!all) all = std::make_shared<Lists>();
    return all->open[o];
}
// The layout with the numbers that the scripts may have changed.
ListLayout& pull(Runtime& r, Object* o, ListState& state) {
    auto& list = state.list;
    list.index = number(o, "Index");
    list.top = number(o, "TopIndex");
    list.visible = number(o, "MaxVisibleItems");
    list.wrap = ListWrap(r.world.get_byte(o, "WrapType"));
    list.any = r.world.get_bool(o, "bAllowDisabledItemSelection");
    if (!list.allowed) {
        list.allowed = [&r, o] {
            bool on = true;
            return !event_call(r, o, "IsSetIndexEnabled", {}, &on) || on;
        };
        list.enabled = [&r, o, &list](int32_t i) {  // 0x00c87d60
            const auto s = source_of(r, o);
            if (!s.store || i < 0 || i >= list.count()) return true;
            const auto& ops = r.store_ops(s.store);
            return !ops.enabled || ops.enabled(r, s.store, s.field, list.rows[size_t(i)].source);
        };
    }
    return list;
}
void put_numbers(Object* o, const char* name, const std::vector<int32_t>& values) {
    const auto to = apt::property(o, name);
    if (!to.data) return;
    auto& array = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(to.data));
    array_resize(array, int32_t(values.size()), sizeof(int32_t));
    if (!values.empty()) std::memcpy(array.data, values.data(), values.size() * sizeof(int32_t));
}
void push(Object* o, const ListLayout& list) {
    set_number(o, "Index", list.index);
    set_number(o, "TopIndex", list.top);
    set_number(o, "MaxVisibleItems", list.visible);
    std::vector<int32_t> sources;
    for (const auto& row : list.rows) sources.push_back(row.source);
    put_numbers(o, "Items", sources);
    put_numbers(o, "SelectedItems", list.selected);
}

void again(Runtime& r, Object* o) {
    state_of(r, o).reapply = true;
    r.request(o, Runtime::Positions);
}
// 0x00c90680: a row that gets another state has another style. The layout is asked again only then.
std::vector<CellState> states_of(const ListLayout& list) {
    std::vector<CellState> out;
    for (const auto& row : list.rows) out.push_back(row.state);
    return out;
}
// 0x00c869f0
void formatting(Runtime& r, Object* o) {
    r.world.set_bool(o, "bInitializeScrollbars", true);
    again(r, o);
}
// the end of 0x00c89750
void top_moved(Runtime& r, Object* o, const ListLayout& list) {
    formatting(r, o);
    if (auto* bar = bar_of(r, o)) scrollbar_marker(r, bar, list.count(), list.visible, list.top);
}

// 0x00c89b80
void changed(Runtime& r, Object* o, int32_t before) {
    const int32_t player = best_player(r, o);
    if (const auto* type = r.vm.linker().find_class("Engine.UIEvent_ListIndexChanged"))
        for (auto* event : events_of(r, o, type)) {
            set_number(event, "PreviousIndex", before);
            set_number(event, "CurrentIndex", number(o, "Index"));
        }
    if (const auto& ops = r.ops(o); ops.value_changed) ops.value_changed(r, o, player, 0);
    r.fire(o, "Engine.UIEvent_ListIndexChanged", player, o);
}
// 0x00c8b620
bool set_index(Runtime& r, Object* o, int32_t wanted, bool clamp, bool quiet) {
    auto& state = state_of(r, o);
    auto& list = pull(r, o, state);
    const int32_t top = list.top, before = list.index;
    const auto states = states_of(list);
    const bool moved = list.set_index(wanted, clamp);
    push(o, list);
    if (list.top != top) top_moved(r, o, list);
    else if (states_of(list) != states) again(r, o);
    bool tell = true;
    if (moved && !quiet && (!event_call(r, o, "IsValueChangeNotificationEnabled", {}, &tell) || tell)) changed(r, o, before);
    return moved;
}
void select(Runtime& r, Object* o, int32_t i, bool on) {
    auto& state = state_of(r, o);
    auto& list = pull(r, o, state);
    const auto states = states_of(list);
    list.select(i, on);
    push(o, list);
    if (states_of(list) != states) again(r, o);
}

// ---- the texts ----
// The style of a cell comes from the state of its element; an element that the store refuses has the disabled one.
// 0x00c87cc0, 0x00c90240: a refused row looks as the list does when it is disabled, if the list has that state.
const Object* look_of(Runtime& r, Object* o, const ListLayout& list, int32_t i) {
    if (!list.enabled(i)) {
        const auto states = apt::property(o, "InactiveStates");
        for (int32_t k = 0; k < states.array().num; ++k)
            if (const auto* state = states.element(k).object(); state && state->is_a(r.impl().types.disabled)) return state;
    }
    return current_state(o);
}
void prepare(Runtime& r, Object* o, ListState& state, int32_t i) {
    auto& list = state.list;
    const auto normal = apt::property(o, "GlobalCellStyle");
    if (!normal.data || i < 0 || i >= list.count()) return;
    auto& row = list.rows[size_t(i)];
    const auto* reference = normal.data + size_t(row.state) * size_t(normal.property->elem_size);
    const Object* look = look_of(r, o, list, i);
    StyleValue style;
    if (!style_in_state(r, reference, look, style)) return;
    for (size_t c = 0; c < row.cells.size(); ++c) {
        auto& text = state.cells[size_t(i)][c];
        read_free_text(r, o, reference, style, text.pictures.empty() ? nullptr : text.pictures[0], text);
        auto& cell = row.cells[c];
        std::copy_n(style.text_padding, 2, cell.padding);
        cell.clip = style.clip;
        cell.auto_scale = style.auto_scale;
        cell.scale = style.text_scale[1];
        cell.line = line_of(r, text, list.height);
    }
}
void prepare_headers(Runtime& r, Object* o, ListState& state) {
    const auto reference = apt::property(o, "ColumnHeaderStyle");
    StyleValue style;
    if (!reference.data || !style_in_state(r, reference.data, current_state(o), style)) return;
    for (size_t c = 0; c < state.headers.size(); ++c) {
        auto& text = state.headers[c];
        read_free_text(r, o, reference.data, style, nullptr, text);
        auto& cell = state.list.columns[c].header;
        std::copy_n(style.text_padding, 2, cell.padding);
        cell.clip = style.clip;
        cell.auto_scale = style.auto_scale;
        cell.scale = style.text_scale[1];
        cell.line = line_of(r, text, state.list.height);
    }
}

// ---- the layout ----
void measure(Runtime& r, Object* o, ListState& state) {
    auto& list = pull(r, o, state);
    const auto extent = [&](const char* name) { return extent_pixels(r, o, apt::property(o, name)); };
    list.row_height = extent("RowHeight");
    list.column_width = extent("ColumnWidth");
    list.minimum_column = extent("MinColumnSize");
    list.spacing = extent("CellSpacing");
    list.padding = extent("CellPadding");
    list.header_padding = extent("HeaderCellPadding");
    list.columns_mode = CellSize(r.world.get_byte(o, "ColumnAutoSizeMode"));
    list.rows_mode = CellSize(r.world.get_byte(o, "RowAutoSizeMode"));
    const float* edges = bounds_of(r, o);
    list.size[0] = edges[Right] - edges[Left];
    list.size[1] = edges[Bottom] - edges[Top];
    float viewport[2];
    viewport_size(r, o, viewport);
    list.height = text_height(viewport[0]);
    auto* bar = bar_of(r, o);
    list.bar = scrollbar_shown(r, bar) ? scrollbar_width(r, bar) : 0.f;
    const auto cells = schema(r, o);
    const size_t columns = size_t(cells.array().num);
    list.columns.resize(columns);
    state.headers.resize(columns);
    for (size_t c = 0; c < columns; ++c) {
        const auto cell = cells.element(int32_t(c));
        list.columns[c].size = extent_pixels(r, o, cell.field("CellSize"));
        const auto title = text_at(cell.field("ColumnHeaderText"));
        if (!state.headers[c].parsed) set_free_text(state.headers[c], title);
    }
    list.resized = [&r, o](int32_t c, float size) {  // back in the unit that the scene gave
        const auto extent = schema(r, o).element(c).field("CellSize");
        put(extent.field("Value"), 1.f);
        const float unit = extent_pixels(r, o, extent);
        put(extent.field("Value"), unit != 0.f ? size / unit : size);
    };
    list.format = [&r, o, &state](int32_t row, int32_t c, const ListBox& box, ListCell& cell) {
        auto& text = row < 0 ? state.headers[size_t(c)] : state.cells[size_t(row)][size_t(c)];
        TextBox place;
        place.x = box.x, place.y = box.y, place.w = box.w, place.h = box.h;
        lay_out_free_text(r, o, place, text);
        cell.size[0] = text.extent.w, cell.size[1] = text.extent.h;
    };
    prepare_headers(r, o, state);
    for (int32_t i = 0; i < list.count(); ++i) prepare(r, o, state, i);
}
// 0x00c98530
void lay_out(Runtime& r, Object* o) {
    auto& state = state_of(r, o);
    state.reapply = false;
    measure(r, o, state);
    auto& list = state.list;
    const float* edges = bounds_of(r, o);
    ListBox box{edges[Left], edges[Top], list.size[0] - list.bar, list.size[1]};
    list.place_columns(box);
    const int32_t top = list.top;
    list.count_visible(box.h);
    push(o, list);
    if (list.top != top) top_moved(r, o, list);
    auto* bar = bar_of(r, o);
    if (bar && r.world.get_bool(o, "bInitializeScrollbars")) {
        const bool before = scrollbar_shown(r, bar);
        scrollbar_fit(r, bar, o, r.world.get_bool(o, "bEnableVerticalScrollbar"), list.count(), list.visible, list.top);
        r.world.set_bool(o, "bInitializeScrollbars", false);
        if (const bool now = scrollbar_shown(r, bar); now != before) {
            const float wide = scrollbar_width(r, bar);
            list.bar = now ? wide : 0.f;
            box.x = edges[Left], box.y = edges[Top];
            box.w += now ? -wide : wide;
            list.place_columns(box);
        }
    }
    list.format_rows(box);
    const auto cells = schema(r, o);
    for (size_t c = 0; c < list.columns.size(); ++c) put(cells.element(int32_t(c)).field("CellPosition"), list.columns[c].place);
}
// 0x00c86800, 0x00c906d0
void resolve(Runtime& r, Object* o, Face face) {
    if (const auto up = above(r, &WidgetOps::resolve_face)) up(r, o, face);
    const auto* resolved = dock_of(r, o).resolved;
    if (resolved[Left] && resolved[Top] && resolved[Right] && resolved[Bottom] && state_of(r, o).reapply) lay_out(r, o);
}
void moved(Runtime& r, Object* o) {
    if (const auto up = above(r, &WidgetOps::position_changed)) up(r, o);
    formatting(r, o);
}
// 0x00c8a350
void styled(Runtime& r, Object* o, Object* style, bool other) {
    if (const auto up = above(r, &WidgetOps::style_resolved)) up(r, o, style, other);
    again(r, o);
}

// 0x00c86830, 0x00c98790
void render(Runtime& r, Object* o, DrawList& out) {
    auto& state = state_of(r, o);
    auto* presenter = presenter_of(r, o);
    const auto overlay = apt::property(o, "ItemOverlayStyle");
    if (!presenter || !overlay.data) return;
    const auto& list = state.list;
    const bool whole = !r.world.get_bool(presenter, "bDisablePixelAligning");
    list_boxes(
        list, bounds_of(r, o), r.world.get_bool(presenter, "bOnlyDrawEveryOtherElementOverlay"),
        [&](int32_t i, const ListBox& at) {
            const auto* reference = overlay.data + size_t(list.rows[size_t(i)].state) * size_t(overlay.property->elem_size);
            StyleValue style;
            if (!style_in_state(r, reference, current_state(o), style) || !style.image) return;
            ImageBox box;
            box.x = at.x, box.y = at.y, box.w = at.w, box.h = at.h;
            draw_picture(r, style.image, false, style, box, out.alpha, out);
        },
        [&](int32_t i, int32_t c, const ListBox& at) {
            TextBox place;
            place.x = at.x, place.y = at.y, place.w = at.w, place.h = at.h;
            draw_free_text(r, o, state.cells[size_t(i)][size_t(c)], place, whole, out.alpha, out);
        });
}

// ---- the elements ----
// 0x00c943a0
bool add_row(Runtime& r, Object* o, ListState& state, const Source& from, int32_t source) {
    const auto& ops = r.store_ops(from.store);
    if (!ops.cell) return false;
    const auto cells = schema(r, o);
    ListRow row;
    row.source = source;
    std::vector<StringState> texts(size_t(cells.array().num));
    row.cells.resize(texts.size());
    for (size_t c = 0; c < texts.size(); ++c) {
        FieldValue value;
        const Name tag = cells.element(int32_t(c)).field("CellDataField").as<Name>(PropKind::Name);
        if (!ops.cell(r, from.store, from.field, source, tag, value)) continue;
        set_free_text(texts[c], value.text);
        if (value.image) texts[c].pictures = {value.image};
    }
    state.list.rows.push_back(std::move(row));
    state.cells.push_back(std::move(texts));
    return true;
}
std::string cell_text(Runtime& r, Object* o, ListState& state, int32_t i, int32_t c) {
    if (i < 0 || i >= state.list.count() || c < 0 || size_t(c) >= state.cells[size_t(i)].size()) return {};
    if (!state.cells[size_t(i)][size_t(c)].parsed) prepare(r, o, state, i);
    if (auto& text = state.cells[size_t(i)][size_t(c)]; !text.parsed)  // no style yet, and still a text
        read_free_text(r, o, nullptr, StyleValue{}, text.pictures.empty() ? nullptr : text.pictures[0], text);
    return free_text(state.cells[size_t(i)][size_t(c)]);
}
std::u16string wide_text(Runtime& r, Object* o, ListState& state, int32_t i, int32_t c) {
    cell_text(r, o, state, i, c);  // reads the markup
    std::u16string out;
    for (const auto& node : state.cells[size_t(i)][size_t(c)].source) out += node.text;
    return out;
}
bool scene_shown(Runtime& r, Object* o) {
    auto* scene = scene_of(r, o);
    return scene && scene_flag(scene, r.impl().fields.pre_rendered);
}
// ResortItems 0x00c9d7c0
void sort_rows(Runtime& r, Object* o, ListState& state, const Source& from) {
    auto* sorter = r.world.get_object(o, "SortComponent");
    auto& list = pull(r, o, state);
    if (!sorter || list.rows.empty()) return;
    const int32_t columns = schema(r, o).array().num;
    ListOrder order;
    order.primary = number(sorter, "PrimarySortColumn");
    order.secondary = number(sorter, "SecondarySortColumn");
    if (order.primary < 0 || order.primary >= columns) return;
    if (order.secondary >= columns) order.secondary = -1;
    order.reverse[0] = r.world.get_bool(sorter, "bReversePrimarySorting");
    order.reverse[1] = r.world.get_bool(sorter, "bReverseSecondarySorting");
    // The texts as they show, with what their markup stands for.
    std::vector<std::vector<std::u16string>> texts(list.rows.size());
    for (int32_t i = 0; i < list.count(); ++i)
        for (int32_t c = 0; c < columns; ++c) texts[size_t(i)].push_back(wide_text(r, o, state, i, c));
    const auto text = [&](int32_t i, int32_t c) {
        return c < 0 ? std::u16string() : texts[size_t(i)][size_t(c)];
    };
    const int32_t column[] = {order.primary, order.secondary};
    for (int i = 0; i < 2; ++i) order.kind[i] = list_kind(text(0, column[i]));
    const auto& ops = r.store_ops(from.store);
    const bool own = columns > 1 && ops.sorts && ops.sorts(r, from.store, from.field);
    const auto compare = [&](int32_t a, int32_t b) {
        if (own) return stretch_compare(text(a, 1), list.rows[size_t(a)].source, text(b, 1), list.rows[size_t(b)].source);
        return list_compare(order, {text(a, column[0]), text(a, column[1])}, {text(b, column[0]), text(b, column[1])});
    };
    const int32_t chosen = list.current();
    list_sort(list.count(), compare, [&](int32_t a, int32_t b) {
        std::swap(list.rows[size_t(a)], list.rows[size_t(b)]);
        std::swap(state.cells[size_t(a)], state.cells[size_t(b)]);
        std::swap(texts[size_t(a)], texts[size_t(b)]);
    });
    const int32_t top = list.top;
    list.sorted(chosen, scene_shown(r, o));
    push(o, list);
    if (list.top != top) top_moved(r, o, list);
    formatting(r, o);
    delegate_call(r, o, "OnListElementsSorted", {o});
}
// The program asks for the index again after each element, while no script lets it change: here once, at the end.
// 0x00c8b590, 0x00c89530
void clear_rows(Runtime& r, Object* o) {
    auto& state = state_of(r, o);
    auto& list = pull(r, o, state);
    if (list.rows.empty()) return;
    event_call(r, o, "DisableSetIndex", {});
    auto& kept = list.selected;
    kept.erase(std::remove_if(kept.begin(), kept.end(), [&](int32_t one) { return list.find(one) >= 0; }), kept.end());
    list.rows.clear();
    state.cells.clear();
    push(o, list);
    formatting(r, o);
    event_call(r, o, "EnableSetIndex", {});
    set_index(r, o, number(o, "Index"), true, false);
}
// 0x00c87a50
void add_rows(Runtime& r, Object* o, const Source& from, const std::vector<int32_t>& rows) {
    auto& state = state_of(r, o);
    event_call(r, o, "DisableSetIndex", {});
    bool any = false;
    for (const int32_t row : rows) any |= add_row(r, o, state, from, row);
    push(o, state.list);
    event_call(r, o, "EnableSetIndex", {});
    if (!any) return;
    formatting(r, o);
    set_index(r, o, number(o, "Index"), true, false);
    sort_rows(r, o, state, from);
}
// 0x00c87e00, 0x00c8a040
bool populate(Runtime& r, Object* o) {
    r.bind(o, "DataSource");
    clear_rows(r, o);
    const auto from = source_of(r, o);
    if (!from.store) return false;
    std::vector<int32_t> rows;
    if (const auto& ops = r.store_ops(from.store); ops.rows) ops.rows(r, from.store, from.field, rows);
    add_rows(r, o, from, rows);
    return true;
}
// The elements that the store holds as chosen.
std::vector<int32_t> stored(Runtime& r, Object* o) {
    FieldValue value;
    const auto markup = text_at(apt::property(o, "DataSource").field("MarkupString"));
    return r.read(markup, scene_of(r, o), value) ? value.rows : std::vector<int32_t>();
}
// 0x00c8bf40
bool refresh(Runtime& r, Object* o, int32_t binding) {
    bool handled = false;
    if (delegate_call(r, o, "OnRefreshSubscriberValue", {o, binding}, &handled) && handled) return true;
    if (binding > 99) return false;
    const bool had = apt::property(o, "DataSource").field("ResolvedDataStore").object() || state_of(r, o).list.count() > 0;
    event_call(r, o, "IncrementAllMutexes", {});
    const bool found = populate(r, o);
    const auto chosen = found ? stored(r, o) : std::vector<int32_t>();
    event_call(r, o, "DecrementAllMutexes", {!found && had});
    if (!found) return false;
    if (chosen.empty()) {
        set_index(r, o, number(o, "Index"), true, false);
        return false;  // as the program says
    }
    set_index(r, o, state_of(r, o).list.find(chosen[0]), true, false);
    for (int32_t i = 0; i < state_of(r, o).list.count(); ++i) {
        const int32_t source = state_of(r, o).list.rows[size_t(i)].source;
        select(r, o, i, std::find(chosen.begin(), chosen.end(), source) != chosen.end());
    }
    return true;
}
// 0x00c8b9d0
bool save(Runtime& r, Object* o, int32_t) {
    FieldValue value;
    value.type = FieldType::Collection;
    value.rows = state_of(r, o).list.selected;
    value.set = true;
    return r.write(text_at(apt::property(o, "DataSource").field("MarkupString")), scene_of(r, o), value);
}
// 0x00c8ccd0
void clear(Runtime& r, Object* o) {
    r.unbind(o, "DataSource");
    if (r.impl().lists) r.impl().lists->open.erase(o);
}
// 0x00c8c190. Without `whole` the elements that are new join the others.
void told(Runtime& r, Object* o, Object* store, bool whole, Name field) {
    const auto source = apt::property(o, "DataSource");
    if (source.field("ResolvedDataStore").object() != store ||
        (!field.none() && source.field("DataStoreField").as<Name>(PropKind::Name) != field)) return;
    if (whole) {
        if (const auto& ops = r.ops(o); ops.refresh_value)
            ops.refresh_value(r, o, source.field("BindingIndex").as<int32_t>(PropKind::Int));
        return;
    }
    const auto from = source_of(r, o);
    if (!from.store) return;
    event_call(r, o, "DisableSetIndex", {});
    auto& state = state_of(r, o);
    auto& list = pull(r, o, state);
    std::vector<int32_t> rows;
    if (const auto& ops = r.store_ops(from.store); ops.rows && ops.rows(r, from.store, from.field, rows)) {
        if (rows.empty()) clear_rows(r, o);
        const size_t before = list.rows.size();
        bool last = false;
        for (size_t i = before; i < rows.size(); ++i) last = add_row(r, o, state, from, rows[i]);
        push(o, list);
        if (list.rows.size() != before) formatting(r, o);
        if (last) sort_rows(r, o, state, from);  // 0x00c893d0
    }
    event_call(r, o, "EnableSetIndex", {});
    if (list.rows.empty() && list.index != -1) {
        set_index(r, o, -1, false, false);
    } else if (!list.rows.empty() && list.index == -1) {
        const auto chosen = stored(r, o);
        const int32_t first = chosen.empty() ? 0 : chosen[0];
        if (!set_index(r, o, first, true, false)) select(r, o, first, true);
    }
}

// ---- the keys ----
// 0x00c89ca0
void submit(Runtime& r, Object* o, int32_t player) {
    auto& list = pull(r, o, state_of(r, o));
    if (list.visible < 1 || list.index < 0 || list.index >= list.count()) return;
    delegate_call(r, o, "OnSubmitSelection", {o, player});
    if (!list.enabled(list.index)) {
        r.sound(cue(o, "SubmitDataFailedCue"), player);
        return;
    }
    r.sound(cue(o, "SubmitDataSuccessCue"), player);
    const auto* type = r.vm.linker().find_class("Engine.UIEvent_SubmitListData");
    if (type)
        for (auto* event : events_of(r, o, type)) set_number(event, "SelectedItem", list.current());
    r.fire(o, "Engine.UIEvent_SubmitListData", player, o);
}
// 0x00c89800. True: another element is the current one.
bool step(Runtime& r, Object* o, bool forward, bool page, bool across) {
    auto& list = pull(r, o, state_of(r, o));
    const int32_t before = list.index;
    bool taken = false;
    const int32_t to = list.navigate(forward, page, across, &taken);
    if (to >= 0) set_index(r, o, to, true, false);
    return number(o, "Index") != before;
}
const char* const kNames[] = {"Clicked", "SubmitListSelection", "MoveSelectionUp", "MoveSelectionDown", "MoveSelectionLeft",
                              "MoveSelectionRight", "SelectFirstElement", "SelectLastElement", "SelectAllItems", "PageUp",
                              "PageDown", "ResizeColumn"};
enum Key { Clicked, Submit, Up, Down, ToLeft, ToRight, First, Last, All, PageUp, PageDown, Other };

// 0x00c8a590
void action_names(Runtime&, Object*, std::vector<Name>& out) {
    for (const char* name : kNames) out.push_back(names().make(name));
}
// 0x00c8a8c0
bool input(Runtime& r, Object* o, const InputEvent& in) {
    int key = 0;
    while (key < Other && names().make(kNames[key]) != in.alias) ++key;
    const auto up = above(r, &WidgetOps::input_key);
    const auto others = [&] { return up && up(r, o, in); };
    const auto say = [&](const char* name) { r.sound(cue(o, name), in.player); };
    if (key == Other || key == Clicked) return others();  // the mouse clicks: there is none
    if (key == Submit) {
        if (in.event == KeyEvent::Released) submit(r, o, in.player);
        return true;
    }
    if (in.event != KeyEvent::Pressed && in.event != KeyEvent::Repeat) return true;
    const auto& list = pull(r, o, state_of(r, o));
    switch (key) {
    case Up:
        if (step(r, o, false, false, false)) return say("DecrementIndexCue"), true;
        navigate(r, o, nullptr, Top, in.player);
        say("NavigateUpCue");
        break;
    case Down:
        if (step(r, o, true, false, false)) say("IncrementIndexCue");
        break;
    case ToLeft:
        if (step(r, o, false, false, true)) say("DecrementIndexCue");
        return others();
    case ToRight:
        if (step(r, o, true, false, true)) return say("IncrementIndexCue"), others();
        navigate(r, o, nullptr, Right, in.player);
        say("NavigateRightCue");
        return others();
    case PageUp:
        if (step(r, o, false, true, false)) return say("DecrementIndexCue"), true;
        navigate(r, o, nullptr, Bottom, in.player);
        say("NavigateDownCue");
        break;
    case PageDown:
        if (step(r, o, true, true, false)) say("IncrementIndexCue");
        break;
    case First:
        if (list.count() < 2 || list.index < 1) break;
        set_index(r, o, 0, true, false);
        say("DecrementIndexCue");
        break;
    case Last:
        if (list.count() < 2 || list.count() - 1 <= list.index) break;
        set_index(r, o, list.count() - 1, true, false);
        say("IncrementIndexCue");
        break;
    case All:
        if (r.world.get_bool(o, "bEnableMultiSelect"))
            for (int32_t i = 0; i < list.count(); ++i) select(r, o, i, true);
        break;
    }
    return true;
}

// ---- the life of the list ----
// 0x00c88070
void initialize(Runtime& r, Object* o, Object* scene, Object* owner) {
    if (const auto up = above(r, &WidgetOps::initialize)) up(r, o, scene, owner);
    auto* sorter = r.world.get_object(o, "SortComponent");
    if (!sorter) return;
    const int32_t columns = schema(r, o).array().num, first = number(sorter, "InitialSortColumn");
    const int32_t second = number(sorter, "InitialSecondarySortColumn");
    const auto good = [&](int32_t column) { return column >= 0 && column < columns ? column : -1; };
    for (const char* name : {"InitialSortColumn", "PrimarySortColumn"}) set_number(sorter, name, good(first));
    for (const char* name : {"InitialSecondarySortColumn", "SecondarySortColumn"}) set_number(sorter, name, good(second));
    r.world.set_bool(sorter, "bReversePrimarySorting", false);
    r.world.set_bool(sorter, "bReverseSecondarySorting", false);
}
// 0x00c8a780
bool deactivate(Runtime& r, Object* o, Object* state, int32_t player) {
    const auto up = above(r, &WidgetOps::deactivate_state);
    const bool done = up && up(r, o, state, player);
    if (!done || !state || !state->is_a(r.impl().types.active)) return done;
    auto& list = pull(r, o, state_of(r, o));
    const auto states = states_of(list);
    for (int32_t i = std::max(list.top, 0); i < std::min(list.top + list.visible, list.count()); ++i) {
        auto& row = list.rows[size_t(i)];
        row.state = list.chosen(row.source) ? CellState::Selected : CellState::Normal;
    }
    if (states_of(list) != states) again(r, o);
    return done;
}

// ---- the functions of the scripts ----
// 0x00c86330
void GetItemCount(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, state_of(*running, self).list.count());
}
// 0x00c87a30
void GetCurrentItem(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, pull(*running, self, state_of(*running, self)).current());
}
// 0x00c89300
void GetElementValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t i = vm.get_int(f);
    int32_t c = vm.get_int(f);
    if (!vm.last_parm_given()) c = -1;
    vm.finish(f);
    if (out) put_str(out, cell_text(*running, self, state_of(*running, self), i, std::max(c, 0)));
}
// 0x00ae4710
void SetIndex(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t wanted = vm.get_int(f);
    bool clamp = vm.get_bool(f);
    if (!vm.last_parm_given()) clamp = true;
    bool quiet = vm.get_bool(f);
    if (!vm.last_parm_given()) quiet = false;
    vm.finish(f);
    const bool done = set_index(*running, self, wanted, clamp, quiet);
    if (out) put_bool(out, done);
}
// 0x00ae4800
void SetTopIndex(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const int32_t wanted = vm.get_int(f);
    bool clamp = vm.get_bool(f);
    if (!vm.last_parm_given()) clamp = true;
    vm.finish(f);
    auto& list = pull(*running, self, state_of(*running, self));
    const bool done = list.set_top(wanted, clamp);
    push(self, list);
    if (done) top_moved(*running, self, list);
    if (out) put_bool(out, done);
}
void NotifyDataStoreValueUpdated(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto* store = vm.get_object(f);
    const bool whole = vm.get_bool(f);
    const Name field = vm.get_name(f);
    vm.get_object(f);
    vm.get_int(f);
    vm.finish(f);
    told(*running, self, store, whole, field);
}
// 0x00c90140
void ShouldRenderColumnHeaders(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    vm.finish(f);
    if (out) put_bool(out, running->world.get_bool(self, "bDisplayColumnHeaders"));
}
// 0x00c8e130
void EnableColumnHeaderRendering(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool on = vm.get_bool(f);
    if (!vm.last_parm_given()) on = true;
    vm.finish(f);
    running->world.set_bool(self, "bDisplayColumnHeaders", on);
}

// 0x00adfd10. The element under the mouse: there is none.
void SetActiveCursorUpdate(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_bool(f);
    vm.finish(f);
}

}  // namespace

bool list_asks_layout(Runtime& r, Object* o) { return std::exchange(state_of(r, o).reapply, false); }
std::string list_looks(Runtime& r, Object* o) {
    std::string out;
    auto& state = state_of(r, o);
    for (int32_t i = 0; i < state.list.count(); ++i) {
        out += char('0' + int(state.list.rows[size_t(i)].state));
        out += look_of(r, o, state.list, i) == current_state(o) ? '+' : '-';
        for (int32_t c = 0; c < int32_t(state.cells[size_t(i)].size()); ++c) out += "'" + cell_text(r, o, state, i, c);
    }
    return out;
}

void add_lists(Runtime& r) {
    running = &r;
    WidgetOps list;
    list.initialize = initialize;
    list.deactivate_state = deactivate;
    list.position_changed = moved;
    list.refresh_formatting = formatting;
    list.style_resolved = styled;
    list.resolve_face = resolve;
    list.render = render;
    list.action_names = action_names;
    list.input_key = input;
    list.refresh_value = refresh;
    list.save_value = save;
    list.clear_stores = clear;
    widget_class(r, "Engine.UIList", list);
    const struct { const char* path; void (*run)(Vm&, Frame&, Object*, uint8_t*); } natives[] = {
        {"Engine.UIObject.SetActiveCursorUpdate", SetActiveCursorUpdate},
        {"Engine.UIList.GetItemCount", GetItemCount},
        {"Engine.UIList.GetCurrentItem", GetCurrentItem},
        {"Engine.UIList.GetElementValue", GetElementValue},
        {"Engine.UIList.SetIndex", SetIndex},
        {"Engine.UIList.SetTopIndex", SetTopIndex},
        {"Engine.UIList.NotifyDataStoreValueUpdated", NotifyDataStoreValueUpdated},
        {"Engine.UIComp_ListPresenter.ShouldRenderColumnHeaders", ShouldRenderColumnHeaders},
        {"Engine.UIComp_ListPresenter.EnableColumnHeaderRendering", EnableColumnHeaderRendering}};
    for (const auto& native : natives) r.vm.register_native(native.path, native.run);
}

}  // namespace amr::ui
