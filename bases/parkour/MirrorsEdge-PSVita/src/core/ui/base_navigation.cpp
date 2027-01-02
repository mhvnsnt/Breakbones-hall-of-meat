// Which widget comes next: the order of the tab indices, and the nearest neighbour of each face.
#include "core/ui/base.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace amr::ui {
namespace {

struct Targets {  // UIScreenObject.UIFocusPropagationData
    Object* first;
    Object* last;
    Object* next;
    Object* previous;
    uint32_t pending;
};
struct Navigation {  // UINavigationData
    Object* target[FaceCount];
    Object* forced[FaceCount];
};
struct Box {
    Object* widget;
    float edge[FaceCount];
    float depth;
};

Targets* targets(Object* o, int32_t player) {
    const auto list = apt::property(o, "FocusPropagation").array();
    return player < list.num ? static_cast<Targets*>(list.data) + player : nullptr;
}
int32_t tab_index(Object* o) { return apt::property(o, "TabIndex").as<int32_t>(PropKind::Int); }

// 0x00c5a220: a child without a number gets one after the highest.
void number_children(Runtime& r, Object* o) {
    int32_t next = 0;
    const int32_t players = apt::property(o, "FocusPropagation").array().num;
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i)) next = std::max(next, tab_index(child) + 1);
    for (int32_t i = 0; i < children_of(r, o).num; ++i) {
        auto* child = child_of(r, o, i);
        if (!child || tab_index(child) != -1) continue;
        for (int32_t player = 0; player < players; ++player)
            if (r.ops(child).can_accept_focus(r, child, player)) {
                set_number(child, "TabIndex", next++);
                break;
            }
    }
}

// 0x00c63b30: a chain of the children that take the focus.
void chain_children(Runtime& r, Object* o) {
    const int32_t players = apt::property(o, "FocusPropagation").array().num;
    for (int32_t player = 0; player < players; ++player) {
        targets(o, player)->first = targets(o, player)->last = nullptr;
        std::vector<Object*> chain;
        for (int32_t i = 0; i < children_of(r, o).num; ++i) {
            auto* child = child_of(r, o, i);
            if (!child) continue;
            if (!targets(child, player)) track_players(r, child);
            if (auto* own = targets(child, player)) own->next = own->previous = nullptr;
            if (r.ops(child).can_accept_focus(r, child, player)) chain.push_back(child);
        }
        std::stable_sort(chain.begin(), chain.end(), [](Object* a, Object* b) { return tab_index(a) < tab_index(b); });
        if (chain.empty()) continue;
        targets(o, player)->first = chain.front();
        targets(o, player)->last = chain.back();
        for (size_t i = 0; i < chain.size(); ++i)
            if (auto* own = targets(chain[i], player)) {
                own->previous = i ? chain[i - 1] : nullptr;
                own->next = i + 1 < chain.size() ? chain[i + 1] : nullptr;
            }
    }
}

// 0x00c78480
Box box_of(Runtime& r, Object* o) {
    Box box{o, {}, r.world.get_float(o, "ZDepth")};
    for (int face = 0; face < FaceCount; ++face) box.edge[face] = get_position(r, o, Face(face), Scale::PixelViewport);
    return box;
}

// The gap between two parallel edges, one of each box: beside each other it counts along them too.
float distance(const Box& a, Face mine, const Box& b, Face its) {
    const bool flat = mine == Top || mine == Bottom;
    const Face from = flat ? Left : Top, to = flat ? Right : Bottom;
    const float across = a.edge[mine] - b.edge[its];
    const float along = std::max({0.f, b.edge[from] - a.edge[to], a.edge[from] - b.edge[to]});
    const float depth = a.depth - b.depth;
    return std::sqrt(across * across + along * along + depth * depth);
}

// 0x00c78520: the widgets on the far side of each face, the nearest wins.
void find_neighbours(Runtime& r, Object* o) {
    auto* parent = parent_of(r, o);
    if (!parent || !r.ops(o).can_accept_focus(r, o, 0)) return;
    const auto data = apt::property(o, "NavigationTargets");
    if (!data.data) return;
    auto& links = *reinterpret_cast<Navigation*>(const_cast<uint8_t*>(data.data));
    if (std::none_of(links.forced, links.forced + FaceCount, [](Object* forced) { return !forced; })) return;
    const Box mine = box_of(r, o);
    std::vector<Box> others;
    for (int32_t i = 0; i < children_of(r, parent).num; ++i)
        if (auto* other = child_of(r, parent, i); other && other != o && r.ops(other).can_accept_focus(r, other, 0))
            others.push_back(box_of(r, other));
    for (int f = 0; f < FaceCount; ++f) {
        const Face face = Face(f), far = opposite(face);
        Object* nearest = nullptr;
        float best = FLT_MAX;
        for (const auto& other : others) {
            const bool beyond = face == Left || face == Top ? mine.edge[face] >= other.edge[far]
                                                            : other.edge[far] >= mine.edge[face];
            if (!beyond) continue;
            const float gap = distance(mine, face, other, far);
            if (gap < best) best = gap, nearest = other.widget;
        }
        links.target[face] = nearest;
    }
}

}  // namespace

// 0x00c1fa10: the neighbour that the scene gives, else the nearest one.
Object* neighbour(Object* widget, Face face) {
    const auto data = apt::property(widget, "NavigationTargets");
    const auto* links = reinterpret_cast<const Navigation*>(data.data);
    if (links->forced[face]) return links->forced[face];
    if (data.field("bNullOverride").data[face]) return nullptr;
    return links->target[face];
}

// UIScreenObject.ContainsChild 0x00c59300, with all below
bool holds(Runtime& r, Object* o, const Object* child) {
    for (int32_t i = 0; child && i < children_of(r, o).num; ++i)
        if (auto* one = child_of(r, o, i); one && (one == child || holds(r, one, child))) return true;
    return false;
}

bool focus_first(Runtime& r, Object* o, Object* sender, int32_t player, bool first) {
    return r.ops(o).focus_first(r, o, sender, player, first);
}
bool navigate(Runtime& r, Object* o, Object* sender, Face face, int32_t player) {
    return r.ops(o).navigate(r, o, sender, face, player);
}
bool next_control(Runtime& r, Object* o, Object* sender, int32_t player, bool forward) {
    return r.ops(o).next_control(r, o, sender, player, forward);
}

namespace {

// 148, 0x00c5a4a0 and 14C, 0x00c5a510
bool screen_focus_first(Runtime& r, Object* o, Object*, int32_t player, bool first) {
    const auto* links = targets(o, player);
    auto* child = links ? first ? links->first : links->last : nullptr;
    return child && (focus_first(r, child, nullptr, player, first) || r.ops(o).set_focus_to_child(r, o, child, player));
}

// UIScreenObject 158, 0x00c744c0
bool screen_navigate(Runtime& r, Object* o, Object* sender, Face face, int32_t player) {
    if (sender && is_widget(r, sender) && holds(r, o, sender)) {
        auto* next = neighbour(sender, face);
        auto* ahead = next;
        while (next && !r.ops(next).can_accept_focus(r, next, player)) {
            for (int step = 0; ahead && step < 2; ++step)
                if ((ahead = neighbour(ahead, face)) == next) next = nullptr;  // they turn in a circle
            if (next) next = neighbour(next, face);
        }
        if (next && r.ops(next).set_focus(r, next, nullptr, player)) return true;
    }
    auto* parent = parent_of(r, o);
    return parent && navigate(r, parent, o, face, player);
}

// UIScreenObject 150, 0x00c74360 and 154, 0x00c74410
bool screen_next_control(Runtime& r, Object* o, Object* sender, int32_t player, bool forward) {
    if (is_widget(r, sender) && holds(r, o, sender)) {
        const auto* links = targets(sender, player);
        auto* next = links ? forward ? links->next : links->previous : nullptr;
        if (next && (focus_first(r, next, nullptr, player, forward) || r.ops(o).set_focus_to_child(r, o, next, player))) return true;
    }
    auto* parent = parent_of(r, o);
    if (parent && sender != parent && next_control(r, parent, o, player, forward)) return true;
    return focus_first(r, o, nullptr, player, forward);
}

}  // namespace

// 128, 0x00c5a1d0
void rebuild_navigation(Runtime& r, Object* o) {
    number_children(r, o);
    chain_children(r, o);
    if (const auto& ops = r.ops(o); ops.auto_navigation) ops.auto_navigation(r, o);
    for (int32_t i = 0; i < children_of(r, o).num; ++i)
        if (auto* child = child_of(r, o, i)) rebuild_navigation(r, child);
}

void add_navigation(Runtime& r) {
    WidgetOps widget;
    widget.auto_navigation = find_neighbours;
    widget_class(r, "Engine.UIObject", widget);
    WidgetOps screen;
    screen.focus_first = screen_focus_first;
    screen.navigate = screen_navigate;
    screen.next_control = screen_next_control;
    widget_class(r, "Engine.UIScreenObject", screen);
}

}  // namespace amr::ui
