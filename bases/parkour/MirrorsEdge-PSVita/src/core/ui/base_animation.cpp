// The animations of the widgets. The game has four of them, and they change opacities and colours only: the other
// kinds of tracks of the engine are named when they are met, not run.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/ui/base.h"
#include "core/ui/widget_objects.h"
#include "core/ui/widget_style.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

enum Track : uint8_t { Color = 5, Opacity = 6 };

float number(const apt::Value& value, const char* name) { return value.field(name).as<float>(PropKind::Float); }

template <class T>
void store(const apt::Value& to, const T& value) {
    if (to.data) std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
}

// UIObject 23C: 0x00c566b0 does nothing, UIImage 0x00c56980 and UILabel 0x00c568f0 give it to what they draw.
void set_color(Runtime& r, Object* o, const float (&color)[4]) {
    const bool image = apt::is_a(o, "UIImage");
    if (!image && !apt::is_a(o, "UILabel")) return;
    auto* component = r.world.get_object(o, image ? "ImageComponent" : "StringRenderComponent");
    if (!component) return;
    const auto custom = apt::property(component, image ? "StyleCustomization" : "TextStyleCustomization");
    auto* own = reinterpret_cast<StyleOverride*>(const_cast<uint8_t*>(custom.data));
    if (!own || ((own->flags & 1) && std::equal(color, color + 4, own->color))) return;  // 0x00c42b10
    std::copy(color, color + 4, own->color);
    own->flags |= 1;
    if (!image) restyle_text(r, component);
}

// 0x00fcab60
void apply(Runtime& r, Object* o, const apt::Value& track, float part, int32_t from, int32_t to) {
    const auto keys = track.field("KeyFrames");
    const auto a = keys.element(from).field("Data"), b = keys.element(to).field("Data");
    switch (track.field("TrackType").as<uint8_t>(PropKind::Byte)) {
    case Opacity: {  // UIObject 234, 0x00c56650
        const float first = number(a, "DestAsFloat");
        r.world.set_float(o, "Opacity", (number(b, "DestAsFloat") - first) * part + first);
        break;
    }
    case Color: {
        const char* const names[] = {"R", "G", "B", "A"};
        float color[4];
        for (int i = 0; i < 4; ++i) {
            const float first = number(a.field("DestAsColor"), names[i]);
            color[i] = (number(b.field("DestAsColor"), names[i]) - first) * part + first;
        }
        set_color(r, o, color);
        break;
    }
    default: r.impl().unwritten.insert("UIAnimationSeq track");
    }
}

// UIObject 294, 0x00c5b090. True when the animation is over.
bool advance(Runtime& r, Object* o, const apt::Value& entry, float dt) {
    auto* sequence = entry.field("SeqRef").object();
    if (!entry.field("bIsPlaying").flag() || !sequence) return true;
    const bool loops = entry.field("bIsLooping").flag();
    const float length = r.world.get_float(sequence, "SeqDuration");
    const float time = number(entry, "PlaybackRate") * dt + number(entry, "AnimTime");
    const float at = time / length;
    bool over = false;
    const auto tracks = apt::property(sequence, "Tracks");
    for (int32_t i = 0; i < tracks.array().num; ++i) {
        const auto track = tracks.element(i);
        const auto keys = track.field("KeyFrames");
        const int32_t count = keys.array().num;
        const auto mark = [&](int32_t key) { return number(keys.element(key), "TimeMark"); };
        auto* target = track.field("TargetWidget").object();
        if (!target) target = o;
        int32_t from = 0;
        for (int32_t key = 0; key < count && at >= mark(key); ++key) from = key;
        const int32_t to = from + 1 < count ? from + 1 : 0;
        if (at >= 1.f) {
            const bool last = !loops || count == 1;
            if (last) {
                const int32_t end = mark(count - 1) < 1.f ? 0 : count - 1;
                apply(r, target, track, 1.f, end, end);
                over = true;
            }
            if (loops) {
                const auto loop = entry.field("LoopCount");
                store(loop, loop.as<int32_t>(PropKind::Int) + 1);
            }
            if (last) continue;
        }
        const float span = to < from ? 1.f - mark(from) : mark(to) - mark(from);
        apply(r, target, track, span == 0.f ? 0.f : (at - mark(from)) / span, from, to);
    }
    store(entry.field("AnimTime"), std::fmod(time, length));
    return over;
}

// 0x00c5afe0
void TickAnim(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const float dt = vm.get_float(f);
    vm.finish(f);
    tick_animation(*running, self, dt);
}

}  // namespace

// UIObject 230, 0x00c5afe0
void tick_animation(Runtime& r, Object* o, float dt) {
    const auto stack = [&] { return apt::property(o, "AnimStack"); };
    bool playing = false;
    for (int32_t i = 0; i < stack().array().num; ++i) playing |= stack().element(i).field("bIsPlaying").flag();
    for (int32_t i = 0; playing && i < stack().array().num; ++i)
        if (stack().element(i).field("bIsPlaying").flag() && advance(r, o, stack().element(i), dt))
            event_call(r, o, "UIAnimEnd", {i});
}

// GameUISceneClient tick 0x00c2e000, after the scenes. A script may leave the list while it is read.
void tick_animations(Runtime& r, float dt) {
    for (int32_t i = 0;; ++i) {
        const auto list = apt::property(r.client, "AnimSubscribers").array();
        if (i >= list.num) return;
        if (auto* o = static_cast<Object**>(list.data)[i]) tick_animation(r, o, dt);
    }
}

void add_animation(Runtime& r) {
    running = &r;
    r.vm.register_native("Engine.UIObject.TickAnim", TickAnim);
}

}  // namespace amr::ui
