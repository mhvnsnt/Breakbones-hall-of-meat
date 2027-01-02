#include "engine.h"

namespace oracle {
Reflection g_ref;

bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (uint32_t(p) < 0x10000 || !VirtualQuery(p, &m, sizeof m)) return false;
    return m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
           uint32_t(p) + n <= uint32_t(m.BaseAddress) + m.RegionSize;
}

std::string Reflection::text(Name n) const {
    const auto& names = *reinterpret_cast<TArrayRaw*>(kNames);
    if (n.index < 0 || n.index >= names.num || !names.data[n.index]) return "?";
    const auto* wide = reinterpret_cast<const wchar_t*>(names.data[n.index] + 0x10);
    std::string s;
    for (int i = 0; i < 128 && wide[i]; ++i) s += char(wide[i]);
    if (n.number) s += "_" + std::to_string(n.number - 1);
    return s;
}
Name Reflection::find_name(const char* want) const {
    for (int i = 0; i < reinterpret_cast<TArrayRaw*>(kNames)->num; ++i) if (text({i, 0}) == want) return {i, 0};
    return {-1, 0};
}
std::string Reflection::name_of(Obj* o) const { return o ? text(at<Name>(o, name)) : "None"; }
std::string Reflection::path_of(Obj* o) const {
    if (!o) return "None";
    std::string s = name_of(o);
    for (Obj* p = at<Obj*>(o, outer); p; p = at<Obj*>(p, outer)) s = name_of(p) + "." + s;
    return s;
}

static Obj* find(const Reflection& r, const char* name, const char* cls) {
    const auto& all = objects();
    for (int i = 0; i < all.num; ++i) {
        auto* o = reinterpret_cast<Obj*>(all.data[i]);
        if (o && r.name_of(o) == name && r.name_of(at<Obj*>(o, r.cls)) == cls) return o;
    }
    return nullptr;
}

bool Reflection::measure() {
    if (objects().num < 1000) return false;
    // Vector { float X, Y, Z } fixes Children, Next and Offset; the class
    // chain Pawn > Actor > Object fixes Super; Actor.bStatic and
    // bMovable fix the bit mask.
    Obj* vec = find(*this, "Vector", "ScriptStruct");
    Obj* pawn = find(*this, "Pawn", "Class");
    Obj* actor = find(*this, "Actor", "Class");
    if (!vec || !pawn || !actor) return logf("reflection roots missing %p %p %p", vec, pawn, actor), false;
    // UField data precedes UStruct data, so scan the low offsets only.
    auto named = [&](uint32_t p, const char* want) {
        return readable(reinterpret_cast<void*>(p), 0x40) && !(p & 3) &&
               at<Name>(reinterpret_cast<Obj*>(p), name).number == 0 && name_of(reinterpret_cast<Obj*>(p)) == want;
    };
    for (int s = 0x3c; s < 0x60 && !super; s += 4)
        if (at<Obj*>(pawn, s) == actor && named(at<uint32_t>(actor, s), "Object")) super = s;
    for (int c = 0x3c; c < 0x90 && !children; c += 4) {
        const uint32_t x = at<uint32_t>(vec, c);
        if (!named(x, "X")) continue;
        for (int n = 0x3c; n < 0x60; n += 4) {
            const uint32_t y = at<uint32_t>(reinterpret_cast<Obj*>(x), n);
            if (!named(y, "Y") || !named(at<uint32_t>(reinterpret_cast<Obj*>(y), n), "Z")) continue;
            auto *px = reinterpret_cast<Obj*>(x), *py = reinterpret_cast<Obj*>(y), *pz = reinterpret_cast<Obj*>(at<uint32_t>(py, n));
            for (int o = 0x40; o < 0x90; o += 4)
                if (at<int>(px, o) == 0 && at<int>(py, o) == 4 && at<int>(pz, o) == 8) { children = c; next = n; offset = o; break; }
        }
    }
    if (!super || !children) return logf("reflection layout not found super %x children %x", super, children), false;
    ready = true;
    auto prop_object = [&](const char* p) -> Obj* {
        for (Obj* f = at<Obj*>(actor, children); f; f = at<Obj*>(f, next)) if (name_of(f) == p) return f;
        return nullptr;
    };
    // FarMoveActor (0x00c1529a, 0x00c152a3) tests bStatic as bit 3 of +0x3c
    // and bMovable as bit 20 of +0x40.
    Obj *a = prop_object("bStatic"), *b = prop_object("bMovable");
    if (a && b && at<int>(a, offset) == 0x3c && at<int>(b, offset) == 0x40)
        for (int m = offset + 4; m < 0xa0 && !mask; m += 4)
            if (at<uint32_t>(a, m) == 8 && at<uint32_t>(b, m) == 0x100000) mask = m;
    logf("reflection next %x super %x children %x offset %x boolmask %x", next, super, children, offset, mask);
    // Only bool properties need the mask.
    return true;
}

bool Reflection::is_a(Obj* o, const char* want) const {
    for (Obj* c = o ? at<Obj*>(o, cls) : nullptr; c; c = at<Obj*>(c, super)) if (name_of(c) == want) return true;
    return false;
}
int Reflection::prop(Obj* o, const char* want, uint32_t* bit) const {
    for (Obj* c = o ? at<Obj*>(o, cls) : nullptr; c; c = at<Obj*>(c, super))
        for (Obj* f = at<Obj*>(c, children); f; f = at<Obj*>(f, next))
            if (name_of(f) == want) {
                const std::string kind = name_of(at<Obj*>(f, cls));
                if (kind.size() < 8 || kind.substr(kind.size() - 8) != "Property") continue;
                if (bit) *bit = kind == "BoolProperty" ? at<uint32_t>(f, mask) : 0;
                return at<int>(f, offset);
            }
    return -1;
}
Obj* Reflection::function(Obj* o, const char* want) const {
    for (Obj* c = o ? at<Obj*>(o, cls) : nullptr; c; c = at<Obj*>(c, super))
        for (Obj* f = at<Obj*>(c, children); f; f = at<Obj*>(f, next))
            if (name_of(f) == want && name_of(at<Obj*>(f, cls)) == "Function") return f;
    return nullptr;
}
Obj* Reflection::actor(const std::string& want) const {
    const auto& all = objects();
    for (int i = 0; i < all.num; ++i) {
        auto* o = reinterpret_cast<Obj*>(all.data[i]);
        if (!o || name_of(o) != want) continue;
        const std::string path = path_of(o);  // persistent maps are named <map>_p
        const size_t dot = path.find('.');
        if (dot > 2 && dot != path.npos && !path.compare(dot - 2, 2, "_p") &&
            path.substr(dot) == ".TheWorld.PersistentLevel." + want) return o;
    }
    return nullptr;
}
bool call_native(Obj* self, const char* name, Args args) {
    static int entry;  // UFunction's native pointer, found on a known function
    if (!entry) {
        Obj* known = g_ref.actor("TdPlayerPawn_0");
        known = known ? g_ref.function(known, "SetLocation") : nullptr;
        for (int i = 0x40; known && i < 0xc0 && !entry; i += 4) if (at<uint32_t>(known, i) == kExecSetLocation) entry = i;
        logf("UFunction native pointer at +%x", entry);
    }
    Obj* f = entry ? g_ref.function(self, name) : nullptr;
    const uint32_t native = f ? at<uint32_t>(f, entry) : 0;
    if (native < 0x401000 || native >= 0x01a8b000) return logf("no native %s", name), false;
    args.code[args.n++] = 0x16;  // EX_EndFunctionParms
    struct Frame { void* vtable; Obj* node; Obj* object; uint8_t* code; uint8_t* locals; uint32_t rest[12]; } frame{};
    frame.node = f; frame.object = self; frame.code = args.code;
    uint32_t result[4]{};
    reinterpret_cast<void(__thiscall*)(Obj*, Frame*, void*)>(native)(self, &frame, result);
    const bool all_read = frame.code == args.code + args.n;
    logf("native %s at %08x on %s, arguments read %d, result %u", name, native, g_ref.path_of(self).c_str(), all_read, result[0]);
    return all_read;
}
}  // namespace oracle
