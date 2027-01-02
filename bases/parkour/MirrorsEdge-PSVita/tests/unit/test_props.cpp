// Tests for props.h (value storage) and instance.h (tagged property parsing,
// instantiation, CDO inheritance). Every package here is synthetic.
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

int32_t read_int(const uint8_t* p) {
    int32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
float read_float(const uint8_t* p) {
    float v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
void write_int(uint8_t* p, int32_t v) { std::memcpy(p, &v, 4); }
void write_float(uint8_t* p, float v) { std::memcpy(p, &v, 4); }

Property make_prop(const char* name, PropKind kind, int32_t elem, int32_t offset,
                   uint32_t mask = 0) {
    Property p;
    p.kind = ObjKind::Property;
    p.name = names().make(name);
    p.pk = kind;
    p.elem_size = elem;
    p.array_dim = 1;
    p.offset = offset;
    p.bool_mask = mask;
    return p;
}

}  // namespace

// ---------------------------------------------------------------------------
// Value storage.
// ---------------------------------------------------------------------------
TEST(names_from_two_sources_compare_without_capitals) {
    CHECK(same_name("Root", "root"));
    CHECK(same_name("", ""));
    CHECK(same_name("Bone_01", "bone_01"));
    CHECK(!same_name("root", "roots"));
    CHECK(!same_name("root", "room"));
    CHECK(!same_name("a[", "a{"));  // 0x20 apart, but no letters
    CHECK(!same_name("@", "`"));
}

TEST(props_string_set_get_copy) {
    ScriptArray a{};
    str_set(a, "hello");
    CHECK_EQ(a.num, 6);  // the terminator counts
    CHECK(a.data != nullptr);
    CHECK(str_get(a) == "hello");
    CHECK(static_cast<char*>(a.data)[5] == '\0');
    // Replacing with a longer and then a shorter value keeps the value right.
    str_set(a, std::string(200, 'x'));
    CHECK_EQ(a.num, 201);
    CHECK_EQ(str_get(a).size(), size_t(200));
    str_set(a, "hi");
    CHECK_EQ(a.num, 3);
    CHECK(str_get(a) == "hi");
    str_set(a, "");
    CHECK_EQ(a.num, 0);
    CHECK(a.data == nullptr);
    array_free(a);
}

TEST(props_string_copy_and_self_assignment) {
    const int32_t es = int32_t(sizeof(ScriptArray));
    Property p = make_prop("S", PropKind::Str, es, 0);
    alignas(ScriptArray) uint8_t src[sizeof(ScriptArray)] = {};
    alignas(ScriptArray) uint8_t dst[sizeof(ScriptArray)] = {};
    str_set(*reinterpret_cast<ScriptArray*>(src), "alpha");
    str_set(*reinterpret_cast<ScriptArray*>(dst), "a much longer value already here");
    prop_copy(&p, dst, src);
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(dst)) == "alpha");
    CHECK(reinterpret_cast<ScriptArray*>(dst)->data !=
          reinterpret_cast<ScriptArray*>(src)->data);  // deep copy
    // Self-assignment must not free the value it is about to copy.
    prop_copy(&p, dst, dst);
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(dst)) == "alpha");
    prop_copy_elem(&p, dst, dst);
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(dst)) == "alpha");
    // Assigning an empty string clears the destination.
    str_set(*reinterpret_cast<ScriptArray*>(src), "");
    prop_copy(&p, dst, src);
    CHECK(reinterpret_cast<ScriptArray*>(dst)->num == 0);
    prop_destroy(&p, src);
    prop_destroy(&p, dst);
}

TEST(props_destroy_clears_the_whole_descriptor_and_only_its_slot) {
    constexpr int32_t stride = sizeof(ScriptArray);
    Property text = make_prop("Text", PropKind::Str, stride, 0);
    Property array = make_prop("Strings", PropKind::Array, stride, 0);
    array.ref = &text;
    ScriptArray slots[3]{};
    auto* bytes = reinterpret_cast<uint8_t*>(&slots[1]);
    slots[0].max = 77;
    slots[2].num = 88;
    for (auto* field : {&text, &array}) {
        // An opaque array can have counts without storage.
        slots[1] = {nullptr, 3, 5};
        prop_destroy(field, bytes);
        CHECK(!slots[1].data && !slots[1].num && !slots[1].max);
        CHECK_EQ(slots[0].max, 77);
        CHECK_EQ(slots[2].num, 88);
    }
    slots[2] = {};
    array_resize(slots[1], 2, stride);
    auto* strings = static_cast<ScriptArray*>(slots[1].data);
    str_set(strings[0], "first");
    str_set(strings[1], "second");
    prop_destroy(&array, bytes);
    CHECK(!slots[1].data && !slots[1].num && !slots[1].max);
    array.array_dim = 2;
    array_resize(slots[2], 1, stride);
    prop_destroy(&array, bytes);
    CHECK(!slots[2].data && !slots[2].num && !slots[2].max);
    CHECK_EQ(slots[0].max, 77);
}

#ifdef AMR_TEST_SWITCHES
TEST(props_destroy_frees_each_owned_buffer_once) {
    Property text = make_prop("Text", PropKind::Str, sizeof(ScriptArray), 0);
    Property array = make_prop("Strings", PropKind::Array, sizeof(ScriptArray), 0);
    array.ref = &text;
    ScriptArray slots[2]{};
    auto* bytes = reinterpret_cast<uint8_t*>(slots);
    static thread_local unsigned frees;
    struct Restore {
        decltype(script_array_free) original = script_array_free;
        ~Restore() { script_array_free = original; }
    } restore;
    script_array_free = [](void* data) { ++frees; std::free(data); };

    str_set(slots[0], "single");
    frees = 0;
    prop_destroy(&text, bytes);
    CHECK_EQ(frees, 1u);
    for (int dim : {1, 2}) {
        array.array_dim = dim;
        for (int i = 0; i < dim; ++i) {
            array_resize(slots[i], 2, sizeof(ScriptArray));
            auto* items = static_cast<ScriptArray*>(slots[i].data);
            str_set(items[0], "left");
            str_set(items[1], "right");
        }
        frees = 0;
        prop_destroy(&array, bytes);
        CHECK_EQ(frees, 3u * dim);
        prop_destroy(&array, bytes);
        CHECK_EQ(frees, 3u * dim);
    }
}
#endif

TEST(props_array_copy) {
    Property inner = make_prop("N", PropKind::Int, 4, 0);
    Property arr = make_prop("A", PropKind::Array, int32_t(sizeof(ScriptArray)), 0);
    arr.ref = &inner;
    alignas(ScriptArray) uint8_t src[sizeof(ScriptArray)] = {};
    alignas(ScriptArray) uint8_t dst[sizeof(ScriptArray)] = {};
    ScriptArray& s = *reinterpret_cast<ScriptArray*>(src);
    ScriptArray& d = *reinterpret_cast<ScriptArray*>(dst);
    array_resize(s, 3, 4);
    for (int32_t i = 0; i < 3; ++i) write_int(static_cast<uint8_t*>(s.data) + i * 4, i * 10);
    array_resize(d, 2, 4);
    write_int(static_cast<uint8_t*>(d.data), 99);
    prop_copy(&arr, dst, src);
    CHECK_EQ(d.num, 3);
    CHECK_EQ(read_int(static_cast<uint8_t*>(d.data) + 0), 0);
    CHECK_EQ(read_int(static_cast<uint8_t*>(d.data) + 4), 10);
    CHECK_EQ(read_int(static_cast<uint8_t*>(d.data) + 8), 20);
    // Copying again replaces the contents and frees the old storage of the
    // destination (no growth, the value shrinks).
    array_resize(s, 1, 4);
    prop_copy(&arr, dst, src);
    CHECK_EQ(d.num, 1);
    CHECK_EQ(read_int(static_cast<uint8_t*>(d.data)), 0);
    // Self-assignment keeps the elements.
    prop_copy(&arr, dst, dst);
    CHECK_EQ(d.num, 1);
    prop_destroy(&arr, src);
    prop_destroy(&arr, dst);
    CHECK_EQ(s.num, 0);
    CHECK_EQ(d.num, 0);
}

TEST(props_struct_copy) {
    struct Pair {
        float f;
        ScriptArray a;
    };
    // A plain Struct is smaller than ScriptStruct: struct_copy/struct_destroy
    // read trivial_copy/trivial_destroy, so the object must really be one.
    ScriptStruct s;
    s.kind = ObjKind::ScriptStruct;
    s.name = names().make("Pair");
    Property f = make_prop("f", PropKind::Float, 4, int32_t(offsetof(Pair, f)));
    Property a = make_prop("a", PropKind::Str, int32_t(sizeof(ScriptArray)),
                           int32_t(offsetof(Pair, a)));
    s.all_props = {&f, &a};
    s.props_size = int32_t(sizeof(Pair));

    alignas(16) uint8_t src[sizeof(Pair)] = {};
    alignas(16) uint8_t dst[sizeof(Pair)] = {};
    write_float(src + offsetof(Pair, f), 1.5f);
    str_set(*reinterpret_cast<ScriptArray*>(src + offsetof(Pair, a)), "struct text");
    str_set(*reinterpret_cast<ScriptArray*>(dst + offsetof(Pair, a)), "old");
    struct_copy(&s, dst, src);
    CHECK_NEAR(read_float(dst + offsetof(Pair, f)), 1.5, 1e-6);
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(dst + offsetof(Pair, a))) == "struct text");
    CHECK(struct_identical(&s, dst, src));
    // Self-assignment and destruction.
    struct_copy(&s, dst, dst);
    CHECK(struct_identical(&s, dst, src));
    struct_destroy(&s, dst);
    CHECK(reinterpret_cast<ScriptArray*>(dst + offsetof(Pair, a))->num == 0);
    struct_destroy(&s, src);
}

// The plan of a struct must write the bytes that the copy of each property
// writes: nested structs, packed bools, static arrays and arrays of structs,
// and nothing between them.
TEST(props_copy_plan_matches_each_property) {
    const int32_t ptr = int32_t(sizeof(ScriptArray));
    ScriptStruct bone;  // Byte, hole, Float, two bools of one word, hole, Str
    bone.kind = ObjKind::ScriptStruct;
    Property tag = make_prop("Tag", PropKind::Byte, 1, 0), scale = make_prop("Scale", PropKind::Float, 4, 4);
    Property on = make_prop("On", PropKind::Bool, 4, 8, 1u), up = make_prop("Up", PropKind::Bool, 4, 8, 2u);
    Property text = make_prop("Text", PropKind::Str, ptr, 16);
    bone.all_props = {&tag, &scale, &on, &up, &text};
    bone.props_size = 16 + ptr + 8;  // a tail that belongs to nobody

    ScriptStruct pose;  // one run, so an array of it is one block
    pose.kind = ObjKind::ScriptStruct;
    Property x = make_prop("X", PropKind::Float, 4, 0), n = make_prop("N", PropKind::Name, 8, 4);
    pose.all_props = {&x, &n};
    pose.props_size = 12;

    ScriptStruct whole;
    whole.kind = ObjKind::ScriptStruct;
    whole.name = names().make("Whole");
    Property pair = make_prop("Pair", PropKind::Struct, bone.props_size, 0);
    pair.ref = &bone;
    pair.array_dim = 2;
    const int32_t bones_at = 2 * bone.props_size, poses_at = bones_at + ptr, bytes_at = poses_at + ptr;
    Property bones = make_prop("Bones", PropKind::Array, ptr, bones_at), poses = make_prop("Poses", PropKind::Array, ptr, poses_at);
    Property bone_item = make_prop("Bones", PropKind::Struct, bone.props_size, 0), pose_item = make_prop("Poses", PropKind::Struct, 12, 0);
    bone_item.ref = &bone;
    pose_item.ref = &pose;
    bones.ref = &bone_item;
    poses.ref = &pose_item;
    Property raw = make_prop("Raw", PropKind::Byte, 1, bytes_at + 1);
    raw.array_dim = 5;
    whole.all_props = {&pair, &bones, &poses, &raw};
    whole.props_size = bytes_at + 8;

    const size_t size = size_t(whole.props_size);
    auto text_of = [&](uint8_t* b) -> ScriptArray& { return *reinterpret_cast<ScriptArray*>(b + 16); };
    auto fill_bone = [&](uint8_t* b, int seed) {
        b[0] = uint8_t(seed);
        write_float(b + 4, float(seed) * .5f);
        write_int(b + 8, seed & 3);
        str_set(text_of(b), "bone " + std::to_string(seed));
    };
    alignas(16) uint8_t src[256] = {}, planned[256] = {}, each[256] = {};
    CHECK(size <= sizeof src);
    fill_bone(src, 5);
    fill_bone(src + bone.props_size, 6);
    auto& list = *reinterpret_cast<ScriptArray*>(src + bones_at);
    array_resize(list, 3, bone.props_size);
    for (int i = 0; i < 3; ++i) fill_bone(static_cast<uint8_t*>(list.data) + i * bone.props_size, 10 + i);
    auto& row = *reinterpret_cast<ScriptArray*>(src + poses_at);
    array_resize(row, 4, 12);
    for (int i = 0; i < 12; ++i) write_int(static_cast<uint8_t*>(row.data) + i * 4, 100 + i);
    for (int i = 0; i < 5; ++i) src[bytes_at + 1 + i] = uint8_t(40 + i);

    const bool slow = copy_slow;
    auto run = [&](uint8_t* dst, bool by_property) {
        // Marks in the holes, a longer old text and a longer old list.
        dst[1] = 0xa1;
        dst[16 + ptr] = 0xa2;
        dst[bytes_at] = 0xa3;
        dst[bytes_at + 7] = 0xa4;
        str_set(text_of(dst), "a text that was there before");
        auto& old = *reinterpret_cast<ScriptArray*>(dst + bones_at);
        array_resize(old, 5, bone.props_size);
        for (int i = 0; i < 5; ++i) fill_bone(static_cast<uint8_t*>(old.data) + i * bone.props_size, 70 + i);
        copy_slow = by_property;
        struct_copy(&whole, dst, src);
        struct_copy(&whole, dst, src);  // and into what the first copy made
    };
    run(each, true);
    run(planned, false);
    copy_slow = slow;
    CHECK(struct_identical(&whole, each, src) && struct_identical(&whole, planned, src));
    CHECK(planned[1] == 0xa1 && planned[16 + ptr] == 0xa2 && planned[bytes_at] == 0xa3 && planned[bytes_at + 7] == 0xa4);
    const auto& made = *reinterpret_cast<ScriptArray*>(planned + bones_at);
    CHECK(made.num == 3 && made.data != list.data);
    CHECK(str_get(text_of(static_cast<uint8_t*>(made.data) + 2 * bone.props_size)) == "bone 12");
    CHECK(text_of(static_cast<uint8_t*>(made.data)).data != text_of(static_cast<uint8_t*>(list.data)).data);
    // Equal bytes outside the strings and lists, whose addresses differ.
    for (size_t i = 0; i < size; ++i) {
        const size_t in_bone = i < size_t(bones_at) ? i % size_t(bone.props_size) : 0;
        if ((in_bone >= 16 && in_bone < size_t(16 + ptr)) || (i >= size_t(bones_at) && i < size_t(bytes_at))) continue;
        CHECK_EQ(int(planned[i]), int(each[i]));
    }
    // A fixture that gains a property gets a new plan.
    whole.all_props.pop_back();
    copy_slow = false;
    struct_copy(&whole, planned, src);
    whole.all_props.push_back(&raw);
    planned[bytes_at + 1] = 0;
    struct_copy(&whole, planned, src);
    copy_slow = slow;
    CHECK_EQ(int(planned[bytes_at + 1]), 40);
    for (auto* b : {src, planned, each}) struct_destroy(&whole, b);
}

TEST(props_bool_packing) {
    Property a = make_prop("bA", PropKind::Bool, 4, 0, 0x1u);
    Property b = make_prop("bB", PropKind::Bool, 4, 0, 0x2u);
    alignas(4) uint8_t buf[4] = {};
    CHECK(!bool_get(&a, buf));
    bool_set(&a, buf, true);
    CHECK(bool_get(&a, buf));
    CHECK(!bool_get(&b, buf));
    bool_set(&b, buf, true);
    CHECK(bool_get(&a, buf));
    CHECK(bool_get(&b, buf));
    CHECK_EQ(read_int(buf), 3);
    bool_set(&a, buf, false);
    CHECK(!bool_get(&a, buf));
    CHECK(bool_get(&b, buf));
    CHECK_EQ(read_int(buf), 2);
    // Copies only touch their own bit.
    alignas(4) uint8_t src[4] = {};
    bool_set(&b, buf, false);
    bool_set(&a, buf, true);  // buf: a set, b clear
    CHECK_EQ(read_int(buf), 1);
    prop_copy(&b, buf, src);  // b stays clear, a must stay set
    CHECK(!bool_get(&b, buf));
    CHECK(bool_get(&a, buf));
    CHECK_EQ(read_int(buf), 1);
    bool_set(&b, src, true);  // src: b set, a clear
    prop_copy(&b, buf, src);
    CHECK(bool_get(&b, buf));
    CHECK(bool_get(&a, buf));
    CHECK_EQ(read_int(buf), 3);
}

// ---------------------------------------------------------------------------
// Tagged property parsing: synthetic package with one class and one instance.
// ---------------------------------------------------------------------------
namespace {

// Builds a package with class Thing (one property of every interesting kind),
// struct types BinStruct (Immutable) and TagStruct (tagged), and an instance.
class TaggedPackage {
public:
    PkgBuilder b;
    int32_t core, class_cls, struct_cls, enum_cls;
    int32_t intp, floatp, namep, strp, boolp, bytep, structp, arrp;

    TaggedPackage() {
        core = b.import("Core", "Package", 0, "Core");
        class_cls = b.import("Core", "Class", core, "Class");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        enum_cls = b.import("Core", "Class", core, "Enum");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        bytep = b.import("Core", "Class", core, "ByteProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
    }

    static void patch(Bytes& c, size_t at, int32_t v) {
        c.b[at] = uint8_t(v >> 24);
        c.b[at + 1] = uint8_t(v >> 16);
        c.b[at + 2] = uint8_t(v >> 8);
        c.b[at + 3] = uint8_t(v);
    }

    // A property field: NetIndex, empty property list, SuperField, Next,
    // ArrayDim, property flags, then its type reference.
    void prop_field(int32_t p, int32_t next, uint64_t flags, int32_t ref = 0) {
        Bytes& c = b.body(p);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(next).i32(1).u64(flags);
        if (ref) c.i32(ref);
    }

    void class_body(int32_t cls, int32_t super, int32_t children, int32_t cdo) {
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(children).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(cdo);
    }

    void struct_body(int32_t s, int32_t super, int32_t children, uint32_t flags,
                     const Bytes* defaults = nullptr) {
        Bytes& c = b.body(s);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(super).i32(0).i32(children);
        c.i32(0).i32(0);
        c.u32(flags);
        if (defaults) c.raw(*defaults);
    }

    void enum_body(int32_t e, const std::vector<std::string>& values) {
        Bytes& c = b.body(e);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0).i32(int32_t(values.size()));
        for (const auto& v : values) b.put_name(c, v);
    }

    // Tag header without a type-specific extra field.
    void tag_head(Bytes& c, const std::string& name, const std::string& type, int32_t size,
                  int32_t index = 0) {
        b.put_name(c, name);
        b.put_name(c, type);
        c.i32(size).i32(index);
    }

    void tag_bool(Bytes& c, const std::string& name, bool value) {
        tag_head(c, name, "BoolProperty", 0);
        c.u8(value ? 1u : 0u);
    }

    void tag_byte_enum(Bytes& c, const std::string& name, const std::string& enum_name,
                       const std::string& value) {
        tag_head(c, name, "ByteProperty", 8);
        b.put_name(c, enum_name);
        b.put_name(c, value);
    }

    // Tag whose value bytes are written by `fill`; Size is patched afterwards.
    template <class Fill>
    void tag_with(Bytes& c, const std::string& name, const std::string& type, int32_t index,
                  Fill fill) {
        tag_head(c, name, type, 0, index);
        const size_t at = c.size() - 8;
        const size_t start = c.size();
        fill();
        patch(c, at, int32_t(c.size() - start));
    }

    template <class Fill>
    void tag_struct_with(Bytes& c, const std::string& name, const std::string& struct_name,
                         Fill fill) {
        tag_head(c, name, "StructProperty", 0);
        const size_t at = c.size() - 8;
        b.put_name(c, struct_name);
        const size_t start = c.size();
        fill();
        patch(c, at, int32_t(c.size() - start));
    }

    // Instance body: NetIndex, tagged list, terminating None.
    void object_body(int32_t e, const Bytes& tags) {
        Bytes& c = b.body(e);
        c.i32(0);
        c.raw(tags);
        b.put_name(c, "None");
    }
};

int32_t int_at(Object* o, const char* prop) {
    Property* p = o->cls->find_prop(names().make(prop));
    return p && o->props ? read_int(o->props + p->offset) : INT32_MIN;
}
float float_at(Object* o, const char* prop) {
    Property* p = o->cls->find_prop(names().make(prop));
    return p && o->props ? read_float(o->props + p->offset) : -1e30f;
}
ScriptArray* array_at(Object* o, const char* prop) {
    Property* p = o->cls->find_prop(names().make(prop));
    return p && o->props ? reinterpret_cast<ScriptArray*>(o->props + p->offset) : nullptr;
}

}  // namespace

TEST(instance_parses_tagged_block) {
    TaggedPackage t;
    PkgBuilder& b = t.b;
    const int32_t mode_enum = b.add_export(t.enum_cls, 0, 0, "EMode");
    t.enum_body(mode_enum, {"ModeA", "ModeB", "ModeC"});

    // BinStruct: Immutable, so its value is a flat binary run.
    const int32_t bin = b.add_export(t.struct_cls, 0, 0, "BinStruct");
    const int32_t bin_a = b.add_export(t.intp, 0, bin, "Amount");
    const int32_t bin_b = b.add_export(t.boolp, 0, bin, "bFlag");

    // TagStruct: a normal tagged struct with defaults Ratio = 0.5.
    const int32_t tag_struct = b.add_export(t.struct_cls, 0, 0, "TagStruct");
    const int32_t tag_ratio = b.add_export(t.floatp, 0, tag_struct, "Ratio");
    const int32_t tag_text = b.add_export(t.strp, 0, tag_struct, "Text");

    const int32_t thing = b.add_export(0, 0, 0, "Thing");
    const int32_t p_count = b.add_export(t.intp, 0, thing, "Count");
    const int32_t p_speed = b.add_export(t.floatp, 0, thing, "Speed");
    const int32_t p_label = b.add_export(t.namep, 0, thing, "Label");
    const int32_t p_title = b.add_export(t.strp, 0, thing, "Title");
    const int32_t p_ready = b.add_export(t.boolp, 0, thing, "bReady");
    const int32_t p_mode = b.add_export(t.bytep, 0, thing, "Mode");
    const int32_t p_nums = b.add_export(t.arrp, 0, thing, "Nums");
    const int32_t p_nums_inner = b.add_export(t.intp, 0, p_nums, "Nums");
    const int32_t p_bin = b.add_export(t.structp, 0, thing, "Bin");
    const int32_t p_tagged = b.add_export(t.structp, 0, thing, "Tagged");
    const int32_t inst = b.add_export(thing, 0, 0, "Thing0");

    // Fields of the two struct types (bodies need the outer only for naming).
    {
        Bytes& c = b.body(bin_a);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(bin_b).i32(1).u64(0x1);
        Bytes& d = b.body(bin_b);
        d.i32(0);
        b.put_name(d, "None");
        d.i32(0).i32(0).i32(1).u64(0x1);
        t.struct_body(bin, 0, bin_a, 0x20u);
    }
    {
        Bytes& c = b.body(tag_ratio);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(tag_text).i32(1).u64(0x1);
        Bytes& d = b.body(tag_text);
        d.i32(0);
        b.put_name(d, "None");
        d.i32(0).i32(0).i32(1).u64(0x1);
        Bytes defaults;
        t.tag_with(defaults, "Ratio", "FloatProperty", 0, [&] { defaults.f32(0.5f); });
        t.struct_body(tag_struct, 0, tag_ratio, 0u, &defaults);
    }
    // Class property chain.
    t.prop_field(p_count, p_speed, 0x1);
    t.prop_field(p_speed, p_label, 0x1);
    t.prop_field(p_label, p_title, 0x1);
    t.prop_field(p_title, p_ready, 0x1);
    t.prop_field(p_ready, p_mode, 0x1);
    t.prop_field(p_mode, p_nums, 0x1, mode_enum);
    t.prop_field(p_nums, p_bin, 0x1, p_nums_inner);
    t.prop_field(p_nums_inner, 0, 0x0);
    t.prop_field(p_bin, p_tagged, 0x1, bin);
    t.prop_field(p_tagged, 0, 0x1, tag_struct);
    t.class_body(thing, 0, p_count, 0);

    // The instance's tagged property list.
    Bytes tags;
    t.tag_with(tags, "Count", "IntProperty", 0, [&] { tags.i32(7); });
    t.tag_with(tags, "Speed", "FloatProperty", 0, [&] { tags.f32(2.5f); });
    t.tag_with(tags, "Label", "NameProperty", 0, [&] { b.put_name(tags, "Bravo"); });
    t.tag_with(tags, "Title", "StrProperty", 0, [&] { tags.str("hello"); });
    t.tag_bool(tags, "bReady", true);
    t.tag_byte_enum(tags, "Mode", "EMode", "ModeB");
    t.tag_with(tags, "Nums", "ArrayProperty", 0, [&] {
        tags.i32(3).i32(10).i32(20).i32(30);
    });
    t.tag_struct_with(tags, "Bin", "BinStruct", [&] {
        tags.i32(42).u8(1);  // Amount, bFlag (binary form)
    });
    t.tag_struct_with(tags, "Tagged", "TagStruct", [&] {
        t.tag_with(tags, "Ratio", "FloatProperty", 0, [&] { tags.f32(1.25f); });
        t.tag_with(tags, "Text", "StrProperty", 0, [&] { tags.str("ok"); });
        b.put_name(tags, "None");
    });
    t.object_body(inst, tags);

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    lk.link();
    for (const auto& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
    CHECK_EQ(lk.stats().fields_failed, 0);

    InstanceStats st;
    instantiate_all(lk, &st);
    Object* o = lk.find("T.Thing0");
    CHECK(o != nullptr);
    CHECK(o && o->props != nullptr);
    if (!o || !o->props) return;
    CHECK_EQ(st.objects, 1);
    CHECK_EQ(st.unknown_props, 0);
    CHECK_EQ(st.size_mismatch, 0);
    CHECK_EQ(st.tags_parsed, 12);  // 9 on the object, 2 in TagStruct, 1 struct default
    CHECK_EQ(int_at(o, "Count"), 7);
    CHECK_NEAR(float_at(o, "Speed"), 2.5, 1e-6);
    Property* label = o->cls->find_prop(names().make("Label"));
    Name label_value;
    std::memcpy(&label_value, o->props + label->offset, sizeof label_value);
    CHECK(names().str(label_value) == "Bravo");
    Property* title = o->cls->find_prop(names().make("Title"));
    CHECK(str_get(*reinterpret_cast<ScriptArray*>(o->props + title->offset)) == "hello");
    Property* ready = o->cls->find_prop(names().make("bReady"));
    CHECK(bool_get(ready, o->props + ready->offset));
    Property* mode = o->cls->find_prop(names().make("Mode"));
    CHECK_EQ(int(*(o->props + mode->offset)), 1);  // ModeB
    ScriptArray* nums = array_at(o, "Nums");
    CHECK(nums && nums->num == 3);
    if (nums && nums->data) {
        const uint8_t* d = static_cast<const uint8_t*>(nums->data);
        CHECK_EQ(read_int(d), 10);
        CHECK_EQ(read_int(d + 4), 20);
        CHECK_EQ(read_int(d + 8), 30);
    }
    // BinStruct: binary value.
    Property* binp = o->cls->find_prop(names().make("Bin"));
    Struct* bins = prop_struct_type(binp);
    CHECK(bins != nullptr);
    if (bins) {
        Property* amount = bins->find_prop(names().make("Amount"));
        Property* flag = bins->find_prop(names().make("bFlag"));
        CHECK_EQ(read_int(o->props + binp->offset + amount->offset), 42);
        CHECK(bool_get(flag, o->props + binp->offset + flag->offset));
    }
    // TagStruct: tagged value, with its own defaults for members it omits.
    Property* taggedp = o->cls->find_prop(names().make("Tagged"));
    Struct* tags_s = prop_struct_type(taggedp);
    CHECK(tags_s != nullptr);
    if (tags_s) {
        Property* ratio = tags_s->find_prop(names().make("Ratio"));
        Property* text = tags_s->find_prop(names().make("Text"));
        CHECK_NEAR(read_float(o->props + taggedp->offset + ratio->offset), 1.25, 1e-6);
        CHECK(str_get(*reinterpret_cast<ScriptArray*>(o->props + taggedp->offset + text->offset)) ==
              "ok");
    }
    struct_destroy(o->cls, o->props);
}

// An enum of n names ends with its _MAX value: the PC writes that one, and any above it, as NAME_None.
TEST(instance_reads_none_as_the_last_value_of_the_enum) {
    TaggedPackage t;
    PkgBuilder& b = t.b;
    const int32_t face = b.add_export(t.enum_cls, 0, 0, "EFace");
    t.enum_body(face, {"FaceLeft", "FaceTop", "EFace_MAX"});
    const int32_t thing = b.add_export(0, 0, 0, "Thing");
    const int32_t docked = b.add_export(t.bytep, 0, thing, "Docked"), free = b.add_export(t.bytep, 0, thing, "Free");
    const int32_t gone = b.add_export(t.bytep, 0, thing, "Gone"), absent = b.add_export(t.bytep, 0, thing, "Absent");
    const int32_t inst = b.add_export(thing, 0, 0, "Thing0");
    t.prop_field(docked, free, 0x1, face);
    t.prop_field(free, gone, 0x1, face);
    t.prop_field(gone, absent, 0x1, face);
    t.prop_field(absent, 0, 0x1, face);
    t.class_body(thing, 0, docked, 0);
    Bytes tags;
    t.tag_byte_enum(tags, "Docked", "EFace", "FaceTop");
    t.tag_byte_enum(tags, "Free", "EFace", "None");
    t.tag_byte_enum(tags, "Gone", "EFace", "FaceOfAnOlderBuild");
    t.object_body(inst, tags);
    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    lk.link();
    InstanceStats st;
    instantiate_all(lk, &st);
    Object* o = lk.find("T.Thing0");
    CHECK(o && o->props);
    if (!o || !o->props) return;
    const auto value = [&](const char* name) { return int(o->props[o->cls->find_prop(names().make(name))->offset]); };
    CHECK_EQ(value("Docked"), 1);
    CHECK_EQ(value("Free"), 2);
    CHECK_EQ(value("Gone"), 2);
    CHECK_EQ(value("Absent"), 0);
    CHECK_EQ(st.enum_value_missing, 1);  // only the name that is not None is reported
    struct_destroy(o->cls, o->props);
}

// Hulls are arrays of immutable structs of floats. They are read in one go,
// a struct with another member or a short array goes through the slow reader.
TEST(instance_reads_arrays_of_plain_numbers_like_single_values) {
    const bool chosen = parse_slow;
    for (const bool slow : {false, true}) for (const bool cut : {false, true}) {
        parse_slow = slow;
        TaggedPackage t;
        PkgBuilder& b = t.b;
        const int32_t point = b.add_export(t.struct_cls, 0, 0, "Point");
        const int32_t px = b.add_export(t.floatp, 0, point, "X"), pn = b.add_export(t.intp, 0, point, "N");
        const int32_t pair = b.add_export(t.struct_cls, 0, 0, "Pair");
        const int32_t pa = b.add_export(t.structp, 0, pair, "A"), pc = b.add_export(t.structp, 0, pair, "B");
        const int32_t mixed = b.add_export(t.struct_cls, 0, 0, "Mixed");
        const int32_t mb = b.add_export(t.bytep, 0, mixed, "Kind"), mi = b.add_export(t.intp, 0, mixed, "Value");
        const int32_t thing = b.add_export(0, 0, 0, "Thing");
        const int32_t pairs = b.add_export(t.arrp, 0, thing, "Pairs"), pairs_of = b.add_export(t.structp, 0, pairs, "Pairs");
        const int32_t mixes = b.add_export(t.arrp, 0, thing, "Mixes"), mixes_of = b.add_export(t.structp, 0, mixes, "Mixes");
        const int32_t last = b.add_export(t.intp, 0, thing, "Last");
        const int32_t inst = b.add_export(thing, 0, 0, "Thing0");
        t.prop_field(px, pn, 0x1);
        t.prop_field(pn, 0, 0x1);
        t.struct_body(point, 0, px, 0x20u);
        t.prop_field(pa, pc, 0x1, point);
        t.prop_field(pc, 0, 0x1, point);
        t.struct_body(pair, 0, pa, 0x20u);
        t.prop_field(mb, mi, 0x1);
        b.body(mb).i32(0);  // no enum
        t.prop_field(mi, 0, 0x1);
        t.struct_body(mixed, 0, mb, 0x20u);
        t.prop_field(pairs, mixes, 0x1, pairs_of);
        t.prop_field(pairs_of, 0, 0x0, pair);
        t.prop_field(mixes, last, 0x1, mixes_of);
        t.prop_field(mixes_of, 0, 0x0, mixed);
        t.prop_field(last, 0, 0x1);
        t.class_body(thing, 0, pairs, 0);
        Bytes tags;
        t.tag_with(tags, "Pairs", "ArrayProperty", 0, [&] {
            tags.i32(3);
            for (int i = 0; i < (cut ? 5 : 6); ++i) tags.f32(float(i) + .5f).i32(100 + i);
        });
        t.tag_with(tags, "Mixes", "ArrayProperty", 0, [&] { tags.i32(2).u8(7).i32(70).u8(8).i32(80); });
        t.tag_with(tags, "Last", "IntProperty", 0, [&] { tags.i32(9); });
        t.object_body(inst, tags);
        Linker lk;
        lk.add_package(Package::load("T", b.build(), nullptr));
        lk.link();
        CHECK_EQ(lk.stats().fields_failed, 0);
        InstanceStats st;
        instantiate_all(lk, &st);
        Object* o = lk.find("T.Thing0");
        CHECK(o && o->props);
        if (!o || !o->props) break;
        CHECK_EQ(st.size_mismatch, cut ? 1 : 0);
        CHECK_EQ(int_at(o, "Last"), 9);
        const auto* read = array_at(o, "Pairs");
        CHECK(read && read->num == 3);
        for (int i = 0; read && i < (cut ? 5 : 6); ++i) {
            const auto* at = static_cast<const uint8_t*>(read->data) + i * 8;
            CHECK_EQ(read_float(at), float(i) + .5f);
            CHECK_EQ(read_int(at + 4), 100 + i);
        }
        const auto* two = array_at(o, "Mixes");
        CHECK(two && two->num == 2);
        Struct* type = two ? prop_struct_type(prop_inner(o->cls->find_prop(names().make("Mixes")))) : nullptr;
        for (int i = 0; type && i < 2; ++i) {
            const auto* at = static_cast<const uint8_t*>(two->data) + i * type->props_size;
            CHECK_EQ(int(at[type->find_prop(names().make("Kind"))->offset]), 7 + i);
            CHECK_EQ(read_int(at + type->find_prop(names().make("Value"))->offset), 70 + 10 * i);
        }
        struct_destroy(o->cls, o->props);
    }
    parse_slow = chosen;
}

TEST(instance_archetype_cycle_keeps_distinct_objects_with_the_same_id) {
    TaggedPackage t;
    auto& b = t.b;
    const auto cls = b.add_export(0, 0, 0, "Thing");
    const auto count = b.add_export(t.intp, 0, cls, "Count");
    const auto first = b.add_export(cls, 0, 0, "First");
    const auto second = b.add_export(cls, 0, 0, "Second");
    t.prop_field(count, 0, 1);
    t.class_body(cls, 0, count, 0);
    t.object_body(first, Bytes{});
    Bytes values;
    t.tag_with(values, "Count", "IntProperty", 0, [&] { values.i32(17); });
    t.object_body(second, values);
    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    CHECK(lk.link());
    auto* a = lk.find("T.First");
    auto* other = lk.find("T.Second");
    CHECK(a && other);
    if (!a || !other) return;
    a->archetype = other;
    other->archetype = a;
    // Simulate an archetype with a private ordinal that names another live object.
    const auto saved = other->id;
    other->id = a->id;
    InstanceStats stats;
    CHECK(instantiate_all(lk, &stats));
    other->id = saved;
    CHECK_EQ(stats.objects, 2);
    CHECK_EQ(int_at(a, "Count"), 17);
    CHECK_EQ(int_at(other, "Count"), 17);
}

TEST(instance_skips_size_mismatch) {
    TaggedPackage t;
    PkgBuilder& b = t.b;
    const int32_t thing = b.add_export(0, 0, 0, "Thing");
    const int32_t p_count = b.add_export(t.intp, 0, thing, "Count");
    const int32_t p_more = b.add_export(t.intp, 0, thing, "More");
    const int32_t inst = b.add_export(thing, 0, 0, "Thing0");
    t.prop_field(p_count, p_more, 0x1);
    t.prop_field(p_more, 0, 0x1);
    t.class_body(thing, 0, p_count, 0);

    Bytes tags;
    // A Count tag that claims 8 bytes: the value is read, then skipped.
    t.tag_head(tags, "Count", "IntProperty", 8);
    tags.i32(5).i32(0);
    t.tag_with(tags, "More", "IntProperty", 0, [&] { tags.i32(9); });
    t.object_body(inst, tags);

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    lk.link();
    InstanceStats st;
    instantiate_all(lk, &st);
    Object* o = lk.find("T.Thing0");
    CHECK(o && o->props != nullptr);
    CHECK_EQ(st.size_mismatch, 1);
    CHECK_EQ(st.tags_failed, 1);
    CHECK_EQ(st.tags_parsed, 1);
    CHECK(st.mismatch.count("Thing.Count") == 1);
    if (o && o->props) {
        CHECK_EQ(int_at(o, "Count"), 5);
        CHECK_EQ(int_at(o, "More"), 9);  // the stream stayed aligned
        struct_destroy(o->cls, o->props);
    }
}

TEST(me_property_index_inherits_without_repeating_slots) {
    TaggedPackage t;
    auto& b = t.b;
    auto type = [&](const std::string& name, int32_t base, int fields) {
        const auto cls = b.add_export(0, base, 0, name);
        const auto cdo = b.add_export(cls, 0, 0, "Default__" + name, 0x200ull);
        int32_t first = 0;
        for (int i = fields; i-- > 0;) {
            const auto field = b.add_export(t.intp, 0, cls, "Item" + std::to_string(i));
            t.prop_field(field, first, 1);
            first = field;
        }
        t.class_body(cls, base, first, cdo);
        t.object_body(cdo, Bytes{});
        return cls;
    };
    const auto parent = type("Parent", 0, 17);
    const auto child = type("Child", parent, 0);
    const auto middle = type("Middle", child, 0);
    const auto derived = type("Derived", middle, 1);
    type("Leaf", derived, 0);

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    CHECK(lk.link());
    auto* parent_cls = lk.find_class("T.Parent");
    auto* child_cls = lk.find_class("T.Child");
    auto* middle_cls = lk.find_class("T.Middle");
    auto* derived_cls = lk.find_class("T.Derived");
    auto* leaf = lk.find_class("T.Leaf");
    CHECK(parent_cls && child_cls && middle_cls && derived_cls && leaf);
    if (!parent_cls || !child_cls || !middle_cls || !derived_cls || !leaf) return;
    CHECK(!parent_cls->prop_index.empty());
    CHECK_EQ(child_cls->prop_index.capacity(), size_t(0));
    CHECK_EQ(middle_cls->prop_index.capacity(), size_t(0));
    CHECK_EQ(leaf->prop_index.capacity(), size_t(0));
    const auto key = names().make("Item0");
    CHECK(parent_cls->find_prop(key) && middle_cls->find_prop(key) == parent_cls->find_prop(key));
    CHECK(derived_cls->find_prop(key) && derived_cls->find_prop(key)->outer == derived_cls);
    CHECK(leaf->find_prop(key) == derived_cls->find_prop(key));
    CHECK(leaf->find_prop(names().make("Item16")) == parent_cls->find_prop(names().make("Item16")));
    CHECK(!leaf->find_prop(Name{key.index, 1}));
}

TEST(instance_cdo_inherits_super_values) {
    TaggedPackage t;
    PkgBuilder& b = t.b;
    const int32_t parent = b.add_export(0, 0, 0, "Parent");
    const int32_t pp_a = b.add_export(t.intp, 0, parent, "A");
    const int32_t pp_b = b.add_export(t.intp, 0, parent, "B");
    const int32_t parent_cdo = b.add_export(parent, 0, 0, "Default__Parent", 0x200ull);
    const int32_t child = b.add_export(0, parent, 0, "Child");
    const int32_t cp_c = b.add_export(t.intp, 0, child, "C");
    const int32_t child_cdo = b.add_export(child, 0, 0, "Default__Child", 0x200ull);
    const int32_t inst = b.add_export(child, 0, 0, "Child0");

    t.prop_field(pp_a, pp_b, 0x1);
    t.prop_field(pp_b, 0, 0x1);
    t.class_body(parent, 0, pp_a, parent_cdo);
    t.prop_field(cp_c, 0, 0x1);
    t.class_body(child, parent, cp_c, child_cdo);

    Bytes parent_tags;
    t.tag_with(parent_tags, "A", "IntProperty", 0, [&] { parent_tags.i32(1); });
    t.tag_with(parent_tags, "B", "IntProperty", 0, [&] { parent_tags.i32(2); });
    t.object_body(parent_cdo, parent_tags);

    Bytes child_tags;
    t.tag_with(child_tags, "C", "IntProperty", 0, [&] { child_tags.i32(3); });
    t.object_body(child_cdo, child_tags);

    t.object_body(inst, Bytes{});  // nothing of its own

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    lk.link();
    InstanceStats st;
    instantiate_all(lk, &st);
    Object* cdo = lk.find("T.Default__Child");
    Object* o = lk.find("T.Child0");
    CHECK(cdo && cdo->props != nullptr);
    if (cdo && cdo->props) {
        CHECK_EQ(int_at(cdo, "A"), 1);  // kept from the parent CDO
        CHECK_EQ(int_at(cdo, "B"), 2);
        CHECK_EQ(int_at(cdo, "C"), 3);
    }
    CHECK(o && o->props != nullptr);
    if (o && o->props) {
        CHECK_EQ(int_at(o, "A"), 1);
        CHECK_EQ(int_at(o, "B"), 2);
        CHECK_EQ(int_at(o, "C"), 3);
        struct_destroy(o->cls, o->props);
    }
    CHECK_EQ(st.cdos, 2);
}

TEST(instance_fills_struct_defaults_without_archetype) {
    TaggedPackage t;
    PkgBuilder& b = t.b;
    // A struct with a defaulted float and a defaulted binary struct member.
    const int32_t s = b.add_export(t.struct_cls, 0, 0, "DefaultsStruct");
    const int32_t f = b.add_export(t.floatp, 0, s, "Ratio");
    const int32_t kind = b.add_export(0, 0, 0, "Kind");  // class without a CDO
    const int32_t sp = b.add_export(t.structp, 0, kind, "Inner");
    const int32_t inst = b.add_export(kind, 0, 0, "Kind0");

    Bytes& fc = b.body(f);
    fc.i32(0);
    b.put_name(fc, "None");
    fc.i32(0).i32(0).i32(1).u64(0x1);
    Bytes defaults;
    t.tag_with(defaults, "Ratio", "FloatProperty", 0, [&] { defaults.f32(0.25f); });
    t.struct_body(s, 0, f, 0u, &defaults);

    t.prop_field(sp, 0, 0x1, s);
    t.class_body(kind, 0, sp, 0);
    t.object_body(inst, Bytes{});

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    lk.link();
    InstanceStats st;
    instantiate_all(lk, &st);
    CHECK_EQ(st.struct_defaults, 1);
    Object* o = lk.find("T.Kind0");
    CHECK(o && o->props != nullptr);
    if (!o || !o->props) return;
    Property* p = o->cls->find_prop(names().make("Inner"));
    CHECK(p != nullptr);
    Struct* inner = p ? prop_struct_type(p) : nullptr;
    CHECK(inner != nullptr);
    if (inner) {
        Property* ratio = inner->find_prop(names().make("Ratio"));
        CHECK(ratio != nullptr);
        if (ratio) CHECK_NEAR(read_float(o->props + p->offset + ratio->offset), 0.25, 1e-6);
    }
    struct_destroy(o->cls, o->props);
}

TEST(instance_structs_keep_the_members_of_the_class) {
    for (const char* kind : {"LightingChannelContainer", "AttackProperties"}) {
        TaggedPackage t;
        PkgBuilder& b = t.b;
        const int32_t s = b.add_export(t.struct_cls, 0, 0, kind);
        const int32_t dynamic = b.add_export(t.intp, 0, s, "Dynamic");
        const int32_t composite = b.add_export(t.intp, 0, s, "CompositeDynamic");
        const int32_t light = b.add_export(0, 0, 0, "LightKind");
        const int32_t channels = b.add_export(t.structp, 0, light, "LightingChannels");
        const int32_t cdo = b.add_export(light, 0, 0, "Default__LightKind", 0x200ull);
        const int32_t inst = b.add_export(light, 0, 0, "Sky0");
        t.prop_field(dynamic, composite, 0x1);
        t.prop_field(composite, 0, 0x1);
        Bytes none;
        b.put_name(none, "None");
        t.struct_body(s, 0, dynamic, 0, &none);
        t.prop_field(channels, 0, 0x1, s);
        t.class_body(light, 0, channels, cdo);
        auto tags = [&](std::initializer_list<std::pair<const char*, int>> fields) {
            Bytes out;
            t.tag_struct_with(out, "LightingChannels", kind, [&] {
                for (const auto& f : fields) t.tag_with(out, f.first, "IntProperty", 0, [&] { out.i32(f.second); });
                b.put_name(out, "None");
            });
            return out;
        };
        t.object_body(cdo, tags({{"Dynamic", 1}, {"CompositeDynamic", 1}}));
        t.object_body(inst, tags({{"Dynamic", 0}}));

        Linker lk;
        lk.add_package(Package::load("T", b.build(), nullptr));
        lk.link();
        instantiate_all(lk, nullptr);
        Object* o = lk.find("T.Sky0");
        CHECK(o && o->props != nullptr);
        if (!o || !o->props) return;
        Property* p = o->cls->find_prop(names().make("LightingChannels"));
        const Struct* type = p ? prop_struct_type(p) : nullptr;
        CHECK(type != nullptr);
        if (type) {
            auto field = [&](const char* name) {
                int32_t v;
                std::memcpy(&v, o->props + p->offset + type->find_prop(names().make(name))->offset, 4);
                return v;
            };
            CHECK_EQ(field("Dynamic"), 0);
            CHECK_EQ(field("CompositeDynamic"), 1);
        }
        struct_destroy(o->cls, o->props);
    }
}

TEST(instance_inherited_struct_owns_its_default_string) {
    TaggedPackage t;
    auto& b = t.b;
    const int base = b.add_export(t.struct_cls, 0, 0, "BaseRecord");
    const int child = b.add_export(t.struct_cls, 0, 0, "ChildRecord");
    const int label = b.add_export(t.strp, 0, base, "Label");
    t.prop_field(label, 0, 0);
    Bytes value, none;
    t.tag_with(value, "Label", "StrProperty", 0, [&] { value.str("inherited"); });
    b.put_name(value, "None");
    b.put_name(none, "None");
    t.struct_body(base, 0, label, 0, &value);
    t.struct_body(child, base, 0, 0, &none);

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    CHECK(lk.link());
    for (int pass = 0; pass < 2; ++pass) {
        CHECK(instantiate_all(lk, nullptr));
        auto* p = static_cast<ScriptStruct*>(lk.find("T.BaseRecord"));
        auto* c = static_cast<ScriptStruct*>(lk.find("T.ChildRecord"));
        CHECK(p && c && !p->defaults.empty() && !c->defaults.empty());
        if (!p || !c || p->defaults.empty() || c->defaults.empty()) return;
        auto& parent = *reinterpret_cast<ScriptArray*>(p->defaults.data());
        auto& derived = *reinterpret_cast<ScriptArray*>(c->defaults.data());
        CHECK(str_get(parent) == "inherited");
        CHECK(str_get(derived) == "inherited");
        CHECK(parent.data != derived.data);
        str_set(derived, "child override");
        CHECK(str_get(parent) == "inherited");
    }
}

TEST(props_gc_reuses_field_lists_without_caching_values) {
    Object dead, live;
    struct Row { ScriptArray ints; Object* component; Object* cls; };
    int32_t numbers[] = {42, 0, 7};
    Row a{{numbers, 3, 3}, &dead, &live}, b{{numbers, 3, 3}, &live, &dead};
    Property item = make_prop("Number", PropKind::Int, sizeof(int32_t), 0);
    Property ints = make_prop("Numbers", PropKind::Array, sizeof(ScriptArray), offsetof(Row, ints));
    ints.ref = &item;
    Property component = make_prop("Comp", PropKind::Component, sizeof(Object*), offsetof(Row, component));
    Property cls = make_prop("Type", PropKind::Class, sizeof(Object*), offsetof(Row, cls));
    Class root;
    root.all_props = {&ints, &component, &cls};
    ReferenceCleaner cleaner;
    cleaner.clear(&root, reinterpret_cast<uint8_t*>(&a), {&dead});
    cleaner.clear(&root, reinterpret_cast<uint8_t*>(&b), {&dead});
    CHECK(!a.component && a.cls == &live);
    CHECK(b.component == &live && !b.cls);
    CHECK(a.ints.data == numbers && b.ints.num == 3);
    CHECK(numbers[0] == 42 && numbers[1] == 0 && numbers[2] == 7);
}

TEST(props_gc_walks_static_struct_arrays_and_recursive_dynamic_children) {
    Object actors[36];
    struct Node { int32_t label; Object* target; ScriptArray children; };
    struct Row { Object* marker; Node nodes[2]; };
    Node leaf{4, &actors[7], {}};
    Node branch[] = {{2, &actors[1], {&leaf, 1, 1}}, {3, &actors[34], {}}};
    Row row{&actors[2], {{0, &actors[35], {}}, {1, &actors[0], {branch, 2, 2}}}};

    ScriptStruct node;
    node.kind = ObjKind::ScriptStruct;
    node.props_size = sizeof(Node);
    auto target = make_prop("Target", PropKind::Component, sizeof(Object*), offsetof(Node, target));
    auto children = make_prop("Children", PropKind::Array, sizeof(ScriptArray), offsetof(Node, children));
    auto element = make_prop("Element", PropKind::Struct, sizeof(Node), 0);
    element.ref = &node;
    children.ref = &element;
    node.all_props = {&target, &children};
    auto nodes = make_prop("Nodes", PropKind::Struct, sizeof(Node), offsetof(Row, nodes));
    nodes.array_dim = 2;
    nodes.ref = &node;
    Class root;
    root.all_props = {&nodes};

    ObjectSet removed;
    for (int i = 0; i < 32; ++i) removed.insert(&actors[i]);
    ReferenceCleaner cleaner;
    auto referenced = [&] {
        std::unordered_set<Object*> found;
        cleaner.visit(&root, reinterpret_cast<const uint8_t*>(&row), [&](Object* o) { found.insert(o); });
        return found;
    };
    const std::unordered_set<Object*> before{&actors[35], &actors[0], &actors[1], &actors[34], &actors[7]};
    CHECK(referenced() == before);
    cleaner.clear(&root, reinterpret_cast<uint8_t*>(&row), removed);
    CHECK(row.marker == &actors[2]);
    CHECK(row.nodes[0].target == &actors[35] && !row.nodes[1].target);
    CHECK(!branch[0].target && branch[1].target == &actors[34] && !leaf.target);
    CHECK(leaf.label == 4 && branch[0].children.data == &leaf);
    // Only the layout may be reused. Both array data and membership can change.
    Node next{5, &actors[35], {}};
    row.nodes[0].children = {&next, 1, 1};
    row.nodes[1].target = &actors[1];
    cleaner.clear(&root, reinterpret_cast<uint8_t*>(&row), {&actors[35]});
    const std::unordered_set<Object*> after{&actors[1], &actors[34]};
    CHECK(referenced() == after);
    CHECK(!row.nodes[0].target && !next.target);
    CHECK(row.nodes[1].target == &actors[1] && branch[1].target == &actors[34]);
}

TEST(props_gc_clears_nested_arrays_delegates_interfaces_and_static_refs) {
    Object dead, live;
    struct Values { Object* refs[2]; ScriptDelegate delegate; ScriptInterface iface; };
    Values v{{&dead,&live},{&dead,names().make("Callback")},{&dead,&live}};
    Property refs=make_prop("Refs",PropKind::Object,sizeof(Object*),offsetof(Values,refs)); refs.array_dim=2;
    Property delegate=make_prop("Callback",PropKind::Delegate,sizeof(ScriptDelegate),offsetof(Values,delegate));
    Property iface=make_prop("Interface",PropKind::Interface,sizeof(ScriptInterface),offsetof(Values,iface));
    ScriptStruct inner; inner.kind=ObjKind::ScriptStruct; inner.props_size=sizeof(Values); inner.all_props={&refs,&delegate,&iface};
    Property record=make_prop("Record",PropKind::Struct,sizeof(Values),0); record.ref=&inner;
    Property arr=make_prop("Records",PropKind::Array,sizeof(ScriptArray),0); arr.ref=&record;
    ScriptStruct root; root.all_props={&arr}; ScriptArray a;
    array_resize(a,2,sizeof(Values)); std::memcpy(a.data,&v,sizeof v); std::memcpy(static_cast<uint8_t*>(a.data)+sizeof v,&v,sizeof v);
    struct_clear_references(&root,reinterpret_cast<uint8_t*>(&a),{&dead});
    for(int i=0;i<2;++i) {
        const auto& out=static_cast<Values*>(a.data)[i];
        CHECK(out.refs[0]==nullptr); CHECK(out.refs[1]==&live);
        CHECK(out.delegate.object==nullptr); CHECK(out.delegate.function.none());
        CHECK(out.iface.object==nullptr); CHECK(out.iface.iface==nullptr);
    }
    struct_destroy(&root,reinterpret_cast<uint8_t*>(&a));
}
