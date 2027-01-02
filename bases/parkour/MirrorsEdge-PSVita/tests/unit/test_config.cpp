// Tests for config.h: the coalesced ini container, UE3 text import and the
// config inheritance rule. Every byte here is synthetic; the real container is
// only inspected by the amr_config host tool.
#include <filesystem>
#include <fstream>
#include <cstdio>
#include "temp_dir.h"
#include <cstring>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

// ---------------------------------------------------------------------------
// A coalesced container writer with the byte order the game's files use:
// big-endian int32 counts, FString lengths, and little-endian UTF-16 code units.
// ---------------------------------------------------------------------------
class IniBlob {
public:
    void i32(int32_t v) {
        b_.push_back(uint8_t(uint32_t(v) >> 24));
        b_.push_back(uint8_t(uint32_t(v) >> 16));
        b_.push_back(uint8_t(uint32_t(v) >> 8));
        b_.push_back(uint8_t(v));
    }
    // UTF-16LE string with a negative (UTF-16) length.
    void text(const std::string& s) {
        text(std::u16string(s.begin(), s.end()));
    }
    void text(const std::u16string& s) {
        i32(-int32_t(s.size() + 1));
        for (char16_t c : s) {
            b_.push_back(uint8_t(c));
            b_.push_back(uint8_t(c >> 8));
        }
        b_.push_back(0);
        b_.push_back(0);
    }
    // ANSI string with a positive length (the reader accepts both).
    void ansi(const std::string& s) {
        i32(int32_t(s.size() + 1));
        for (char c : s) b_.push_back(uint8_t(c));
        b_.push_back(0);
    }
    void file(const std::string& path, int sections) {
        text(path);
        i32(sections);
    }
    void section(const std::string& name, int keys) {
        text(name);
        i32(keys);
    }
    void key(const std::string& k, const std::string& v) {
        text(k);
        text(v);
    }
    std::vector<uint8_t>& bytes() { return b_; }

private:
    std::vector<uint8_t> b_;
};

// ---------------------------------------------------------------------------
// Synthetic package: Test.Thing with one config property of every kind, a
// localized string, and three subclasses that exercise the inheritance rule.
// ---------------------------------------------------------------------------
class Fixture {
public:
    PkgBuilder b;
    int32_t core, class_cls, struct_cls, enum_cls;
    int32_t intp, floatp, boolp, namep, strp, bytep, objp, structp, arrp;

    int32_t mode_enum = 0;
    int32_t pair_struct = 0, pair_amount = 0, pair_label = 0;

    int32_t thing = 0, cdo = 0, child = 0, child_cdo = 0, child2 = 0, child2_cdo = 0,
            child3 = 0, child3_cdo = 0;
    int32_t num = 0, rate = 0, flag = 0, title = 0, mode = 0, target = 0, pair = 0, pair2 = 0,
            nums = 0, nums_inner = 0, slots = 0, items = 0, items_inner = 0;
    int32_t ids = 0, ids_inner = 0, flags_arr = 0, flags_inner = 0, pairlist = 0,
            pairlist_inner = 0;
    int32_t motd = 0;

    Fixture() {
        core = b.import("Core", "Package", 0, "Core");
        class_cls = b.import("Core", "Class", core, "Class");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        enum_cls = b.import("Core", "Class", core, "Enum");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
        bytep = b.import("Core", "Class", core, "ByteProperty");
        objp = b.import("Core", "Class", core, "ObjectProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
    }

    static void patch(Bytes& c, size_t at, int32_t v) {
        c.b[at] = uint8_t(v >> 24);
        c.b[at + 1] = uint8_t(v >> 16);
        c.b[at + 2] = uint8_t(v >> 8);
        c.b[at + 3] = uint8_t(v);
    }

    void field_head(Bytes& c) {
        c.i32(0);
        b.put_name(c, "None");
    }

    // Property field body. `ref` is the single reference Byte/Object/Struct/
    // Array properties carry; `refs` overrides how many are written (an object
    // property with no class still has one zero reference).
    void prop_field(int32_t p, int32_t next, uint64_t flags, int32_t ref = 0, int32_t dim = 1,
                    int refs = -1) {
        Bytes& c = b.body(p);
        field_head(c);
        c.i32(0).i32(next).i32(dim).u64(flags);
        const int n = refs >= 0 ? refs : (ref ? 1 : 0);
        for (int i = 0; i < n; ++i) c.i32(ref);
    }

    void class_body(int32_t cls, int32_t super, int32_t children, int32_t cdo_index,
                    const char* config_name = "Test") {
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(children).i32(0).i32(0);  // NetIndex .. script sizes
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);               // probe, ignore, label, flags, funcs
        c.u32(0).i32(0);                                         // ClassFlags, Within
        b.put_name(c, config_name);
        c.i32(0).i32(0);                                         // components, interfaces
        b.put_name(c, "None");                                   // DLLBindName
        c.i32(cdo_index);
    }

    void struct_body(int32_t s, int32_t children, uint32_t flags, const Bytes* defaults = nullptr) {
        Bytes& c = b.body(s);
        field_head(c);
        c.i32(0).i32(0).i32(children).i32(0).i32(0);
        c.u32(flags);
        if (defaults) c.raw(*defaults);
    }

    void enum_body(int32_t e, const std::vector<std::string>& values) {
        Bytes& c = b.body(e);
        field_head(c);
        c.i32(0).i32(0).i32(int32_t(values.size()));
        for (const auto& v : values) b.put_name(c, v);
    }

    void tag_head(Bytes& c, const std::string& name, const std::string& type, int32_t size) {
        b.put_name(c, name);
        b.put_name(c, type);
        c.i32(size).i32(0);
    }
    template <class Fill>
    void tag(Bytes& c, const std::string& name, const std::string& type, Fill fill) {
        tag_head(c, name, type, 0);
        const size_t at = c.size() - 8;
        const size_t start = c.size();
        fill();
        patch(c, at, int32_t(c.size() - start));
    }
    void object_body(int32_t e, const Bytes& tags) {
        Bytes& c = b.body(e);
        c.i32(0);
        c.raw(tags);
        b.put_name(c, "None");
    }

    // Declares the class graph and every property; call build() afterwards.
    void declare() {
        mode_enum = b.add_export(enum_cls, 0, 0, "EMode");
        enum_body(mode_enum, {"Off", "On", "Extra"});

        pair_struct = b.add_export(struct_cls, 0, 0, "Pair");
        pair_amount = b.add_export(intp, 0, pair_struct, "Amount");
        pair_label = b.add_export(strp, 0, pair_struct, "Label");
        {
            Bytes& a = b.body(pair_amount);
            field_head(a);
            a.i32(0).i32(pair_label).i32(1).u64(0x1);
            Bytes& l = b.body(pair_label);
            field_head(l);
            l.i32(0).i32(0).i32(1).u64(0x1);
            Bytes defaults;
            tag(defaults, "Amount", "IntProperty", [&] { defaults.i32(3); });
            struct_body(pair_struct, pair_amount, 0u, &defaults);
        }

        thing = b.add_export(0, 0, 0, "Thing");
        cdo = b.add_export(thing, 0, 0, "Default__Thing", 0x200ull);
        num = b.add_export(intp, 0, thing, "Num");
        rate = b.add_export(floatp, 0, thing, "Rate");
        flag = b.add_export(boolp, 0, thing, "bFlag");
        title = b.add_export(strp, 0, thing, "Title");
        mode = b.add_export(bytep, 0, thing, "Mode");
        target = b.add_export(objp, 0, thing, "Target");
        pair = b.add_export(structp, 0, thing, "Pair");
        pair2 = b.add_export(structp, 0, thing, "Pair2");
        nums = b.add_export(arrp, 0, thing, "Nums");
        nums_inner = b.add_export(intp, 0, nums, "Nums");
        slots = b.add_export(floatp, 0, thing, "Slots");
        items = b.add_export(arrp, 0, thing, "Items");
        items_inner = b.add_export(structp, 0, items, "Items");
        ids = b.add_export(arrp, 0, thing, "Ids");
        ids_inner = b.add_export(intp, 0, ids, "Ids");
        flags_arr = b.add_export(arrp, 0, thing, "Flags");
        flags_inner = b.add_export(intp, 0, flags_arr, "Flags");
        pairlist = b.add_export(arrp, 0, thing, "PairList");
        pairlist_inner = b.add_export(structp, 0, pairlist, "PairList");
        motd = b.add_export(strp, 0, thing, "Motd");

        const uint64_t cfg = CPF_Config;
        prop_field(num, rate, cfg);
        prop_field(rate, flag, cfg);
        prop_field(flag, title, cfg);
        prop_field(title, mode, cfg);
        prop_field(mode, target, cfg, mode_enum);
        prop_field(target, pair, cfg, 0, 1, 1);
        prop_field(pair, pair2, cfg, pair_struct);
        prop_field(pair2, nums, cfg, pair_struct);
        prop_field(nums, slots, cfg, nums_inner);
        prop_field(nums_inner, 0, 0);
        prop_field(slots, items, cfg, 0, 4);  // static array of four floats
        prop_field(items, ids, cfg, items_inner);
        prop_field(items_inner, 0, 0, pair_struct);
        prop_field(ids, flags_arr, cfg, ids_inner);
        prop_field(ids_inner, 0, 0);
        prop_field(flags_arr, pairlist, cfg, flags_inner);
        prop_field(flags_inner, 0, 0);
        prop_field(pairlist, motd, cfg, pairlist_inner);
        prop_field(pairlist_inner, 0, 0, pair_struct);
        prop_field(motd, 0, CPF_Localized);
        class_body(thing, 0, num, cdo);

        child = b.add_export(0, thing, 0, "Child");
        child_cdo = b.add_export(child, 0, 0, "Default__Child", 0x200ull);
        class_body(child, thing, 0, child_cdo);

        child2 = b.add_export(0, thing, 0, "Child2");
        child2_cdo = b.add_export(child2, 0, 0, "Default__Child2", 0x200ull);
        class_body(child2, thing, 0, child2_cdo);

        child3 = b.add_export(0, thing, 0, "Child3");
        child3_cdo = b.add_export(child3, 0, 0, "Default__Child3", 0x200ull);
        class_body(child3, thing, 0, child3_cdo);
    }

    // Default values straight from the package: Thing Num 1 / Rate 0.5,
    // Child3 keeps its own Num 99, everything else starts from Thing's.
    void default_values() {
        Bytes tags;
        tag(tags, "Num", "IntProperty", [&] { tags.i32(1); });
        tag(tags, "Rate", "FloatProperty", [&] { tags.f32(0.5f); });
        object_body(cdo, tags);
        object_body(child_cdo, Bytes{});
        object_body(child2_cdo, Bytes{});
        Bytes child3_tags;
        tag(child3_tags, "Num", "IntProperty", [&] { child3_tags.i32(99); });
        object_body(child3_cdo, child3_tags);
    }

    std::vector<uint8_t> package() {
        declare();
        default_values();
        return b.build();
    }
};

// The container that goes with the fixture: an Xbox-style file name
// ("Xe-Test.ini") so the config_name -> file mapping is exercised, plus the
// package's .int localization file.
std::vector<uint8_t> test_container() {
    IniBlob ini;
    ini.i32(2);
    ini.file("..\\..\\Test\\Config\\Xe-Test.ini", 3);
    ini.section("Test.Thing", 20);
    ini.key("Num", "42");
    ini.key("Rate", "+2.5");
    ini.key("bFlag", "TRUE");
    ini.key("Title", "\"hello, world (x)");  // the last quote is missing, as in the game's DefaultEngine.ini
    ini.key("Mode", "Extra");
    ini.key("Target", "Missing.Thing");
    ini.key("Pair", "(Amount=7,Label=\"x\")");
    ini.key("Pair2", "(Label=\"only\")");
    ini.key("Nums", "10");
    ini.key("Nums", "20");
    ini.key("Nums", "30");
    ini.key("Slots[2]", "4.5");
    ini.key("Items", "(Amount=1,Label=\"a\")");
    ini.key("Items", "(Amount=2,Label=\"b\")");
    ini.key("Ids[0]", "5");
    ini.key("Ids[2]", "7");
    ini.key("Flags", "(1,2,3)");
    ini.key("PairList", "((Amount=5,Label=\"p\"),(Amount=6,Label=\"q\"))");
    ini.key("NoSuchProp", "1");  // not a property: reported, not fatal
    ini.key(";Num", "99");  // comment line the cooker kept as data
    ini.section("Test.Child2", 1);
    ini.key("Num", "7");
    ini.section("IniVersion", 1);
    ini.key("Version", "1");

    ini.file("..\\..\\Test\\Localization\\INT\\Test.int", 1);
    ini.section("Thing", 1);
    ini.key("Motd", "localized text");
    return ini.bytes();
}

struct Loaded {
    std::vector<uint8_t> bytes;
    Linker lk;
    InstanceStats inst;
    ConfigDb db;
    ConfigStats st;   // filled by apply()
    bool linked = false;

    Loaded() = default;
    explicit Loaded(std::vector<uint8_t> ini) : bytes(std::move(ini)) {
        Fixture f;
        lk.add_package(Package::load("Test", f.package(), nullptr));
        lk.link();
        instantiate_all(lk, &inst);
        std::string err;
        if (!parse_coalesced(bytes.data(), bytes.size(), &db, &err))
            std::printf("    parse_coalesced: %s\n", err.c_str());
        st = apply_config(lk, db, db);
        linked = true;
    }
};

Property* prop_of(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}
int32_t int_at(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    int32_t v = INT32_MIN;
    if (o && o->props && p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
float float_at(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    float v = -1e30f;
    if (o && o->props && p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
bool bool_at(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    return o && o->props && p && bool_get(p, o->props + p->offset);
}
std::string str_at(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    if (!o || !o->props || !p) return "<none>";
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}
ScriptArray* array_at(Object* o, const char* name) {
    Property* p = prop_of(o, name);
    if (!o || !o->props || !p) return nullptr;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset);
}
// Struct member value of a struct property, element 0.
int32_t struct_int(Object* o, const char* name, const char* member) {
    Property* p = prop_of(o, name);
    Struct* s = p ? prop_struct_type(p) : nullptr;
    Property* m = s ? s->find_prop(names().make(member)) : nullptr;
    int32_t v = INT32_MIN;
    if (o && o->props && m) std::memcpy(&v, o->props + p->offset + m->offset, 4);
    return v;
}
std::string struct_str(Object* o, const char* name, const char* member) {
    Property* p = prop_of(o, name);
    Struct* s = p ? prop_struct_type(p) : nullptr;
    Property* m = s ? s->find_prop(names().make(member)) : nullptr;
    if (!o || !o->props || !m) return "<none>";
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset + m->offset));
}

}  // namespace

// ---------------------------------------------------------------------------
// Container parsing.
// ---------------------------------------------------------------------------
TEST(config_parses_coalesced_container) {
    std::vector<uint8_t> bytes = test_container();
    ConfigDb db;
    std::string err;
    CHECK(parse_coalesced(bytes.data(), bytes.size(), &db, &err));
    if (!err.empty()) std::printf("    %s\n", err.c_str());
    CHECK_EQ(db.files.size(), size_t(2));
    if (db.files.size() != 2) return;
    CHECK(db.files[0].name == "Xe-Test.ini");
    CHECK(db.files[0].stem == "Xe-Test");
    CHECK(db.files[1].name == "Test.int");
    CHECK_EQ(db.sections, 4);
    CHECK_EQ(db.keys, 22);      // 19 + Child2 + Version + Motd; the comment is dropped
    CHECK_EQ(db.comments, 1);   // ";Num" was dropped
    CHECK_EQ(db.files[0].sections.size(), size_t(3));
    const ConfigSection* thing = db.files[0].section("Test.Thing");
    CHECK(thing != nullptr);
    if (thing) {
        CHECK_EQ(thing->keys.size(), size_t(19));
        CHECK(thing->find("Num") != nullptr);
        CHECK_EQ(thing->count("Nums"), 3);  // "10", "20", "30"
    }
    // The reader keeps key order and repeats: arrays are built from them.
    const ConfigSection* child2 = db.files[0].section("test.child2");
    CHECK(child2 != nullptr);
    if (child2) CHECK(child2->find("Num") && child2->find("Num")->value == "7");
    // Operators and comments.
    CHECK(db.files[0].section("Test.Thing")->keys.front().op == 0);
    CHECK_EQ(int(db.files[0].keys), 21);
}

TEST(config_pc_source_merges_arrays_and_overrides_base) {
    ConfigDb db;
    std::string err;
    const std::string base = "[Input]\r\nAxis=One\r\nAxis=Two\r\nScale=1.f\r\n+Old=gone\r\n";
    const std::string defaults =
        "# header\n[input]\n+Axis=Two\n-Axis=One\n.Axis=Two\n+Axis=Three\n"
        "!Old=ClearArray\nscale = 0.75f;\nLimit=30.0f # seconds\nMessage=\"a=b;#c\"\n";
    CHECK(merge_pc_config("BaseInput.ini", base, &db, &err));
    CHECK(merge_pc_config("DefaultInput.ini", defaults, &db, &err));
    const auto* input = db.section("Input.ini", "INPUT");
    CHECK(input != nullptr);
    if (!input) return;
    CHECK_EQ(input->count("Axis"), 3);
    CHECK_EQ(input->count("Old"), 0);
    CHECK_EQ(input->count("Scale"), 1);
    CHECK(input->find("Axis") && input->find("Axis")->value == "Two");
    CHECK(input->find("Message") && input->find("Message")->value == "\"a=b;#c\"");
    float scale = 0;
    CHECK(input->find("Scale") && input->find("Scale")->read_float(&scale));
    CHECK(scale == 0.75f);
    int32_t limit = 0;
    CHECK(input->find("Limit") && input->find("Limit")->read_int(&limit) && limit == 30);
}

TEST(config_pc_french_translation_preserves_int_fallback) {
    ConfigDb db;
    std::string err;
    CHECK(merge_pc_config("TdGame.int", "[UI]\nTitle=Start\nHint=Jump", &db, &err));
    const char16_t translated[] = u"\ufeff[ui]\r\ntitle=D\u00e9marrer";
    const std::string bytes(reinterpret_cast<const char*>(translated), sizeof translated - 2);
    CHECK(merge_pc_config("tdgame.fra", bytes, &db, &err));
    const auto* loc = db.localization_file("TdGame");
    const auto* ui = loc ? loc->section("UI") : nullptr;
    CHECK(ui && ui->find("Hint") && ui->find("Hint")->value == "Jump");
    CHECK(ui && ui->find("Title") && ui->find("Title")->value == "D\xc3\xa9marrer");
    CHECK(!merge_pc_config("tdgame.fra", bytes.substr(0, bytes.size() - 1), &db, &err));
}

TEST(config_parses_ansi_strings_and_operators) {
    IniBlob ini;
    ini.i32(1);
    ini.file("A.ini", 1);
    ini.section("S", 2);
    ini.ansi("Plain");
    ini.ansi("value");
    ini.key("+Appended", "3");
    ConfigDb db;
    std::string err;
    CHECK(parse_coalesced(ini.bytes().data(), ini.bytes().size(), &db, &err));
    CHECK(db.files.size() == 1 && db.files[0].sections.size() == 1);
    if (db.files.size() == 1 && !db.files[0].sections.empty()) {
        const ConfigSection& s = db.files[0].sections[0];
        CHECK_EQ(s.keys.size(), size_t(2));
        CHECK(s.keys[0].key == "Plain" && s.keys[0].value == "value");
        CHECK(s.keys[1].op == '+');
        CHECK(s.keys[1].key == "Appended");
    }
}

TEST(config_decodes_localization_as_utf8) {
    IniBlob ini;
    ini.i32(1);
    ini.file("AliceGame.FRA", 1);
    ini.section("FlashUI_HUD", 2);
    ini.text("Title");
    ini.text(u"L’épée vorpale — déjà équipée");
    ini.text("Supplementary");
    ini.text(std::u16string{0xd83d, 0xde00, 0xd800, u'!', 0xdc00});
    ConfigDb db;
    std::string error;
    CHECK(parse_coalesced(ini.bytes().data(), ini.bytes().size(), &db, &error));
    const ConfigSection* section = db.section("AliceGame.FRA", "FlashUI_HUD");
    CHECK(section != nullptr);
    if (!section) return;
    CHECK(section->find("Title") && section->find("Title")->value == u8"L’épée vorpale — déjà équipée");
    CHECK(section->find("Supplementary") &&
          section->find("Supplementary")->value == u8"😀�!�");
}

TEST(config_rejects_malformed_containers) {
    ConfigDb db;
    std::string err;
    std::vector<uint8_t> empty;
    CHECK(!parse_coalesced(empty.data(), empty.size(), &db, &err));
    CHECK(!err.empty());

    std::vector<uint8_t> bytes = test_container();
    bytes.resize(bytes.size() - 1);  // cut the last value short
    err.clear();
    CHECK(!parse_coalesced(bytes.data(), bytes.size(), &db, &err));
    CHECK(err.find("offset") != std::string::npos);

    bytes = test_container();
    bytes.push_back(0);  // trailing byte after the last value
    err.clear();
    CHECK(!parse_coalesced(bytes.data(), bytes.size(), &db, &err));
    CHECK(err.find("trailing") != std::string::npos);

    uint8_t bad[4] = {0x7f, 0xff, 0xff, 0xff};  // implausible file count
    err.clear();
    CHECK(!parse_coalesced(bad, sizeof bad, &db, &err));
    CHECK(err.find("file count") != std::string::npos);
}

TEST(config_maps_config_names_to_files) {
    IniBlob ini;
    ini.i32(3);
    ini.file("..\\..\\AliceGame\\Config\\Xe-AliceGame.ini", 0);
    ini.file("..\\..\\AliceGame\\Config\\Xe-AliceEngine.ini", 0);
    ini.file("..\\..\\AliceGame\\Config\\AliceWeapon.ini", 0);
    ConfigDb db;
    CHECK(parse_coalesced(ini.bytes().data(), ini.bytes().size(), &db, nullptr));
    CHECK(db.file_for_config("Game") != nullptr);
    CHECK(db.file_for_config("Game")->name == "Xe-AliceGame.ini");
    CHECK(db.file_for_config("Engine")->name == "Xe-AliceEngine.ini");
    CHECK(db.file_for_config("Weapon")->name == "AliceWeapon.ini");
    CHECK(db.file_for_config("Input") == nullptr);
    CHECK(db.file_for_config("None") == nullptr);
    CHECK(db.file_for_config("") == nullptr);
    CHECK(db.file("AliceWeapon") != nullptr);       // stem lookup
    CHECK(db.file("AliceWeapon.ini") != nullptr);   // basename lookup
    CHECK(db.file("Nope.ini") == nullptr);
}

// ---------------------------------------------------------------------------
// Importing values.
// ---------------------------------------------------------------------------
TEST(config_applies_every_property_kind) {
    Loaded L(test_container());
    CHECK_EQ(L.lk.stats().fields_failed, 0);
    Object* cdo = L.lk.find("Test.Default__Thing");
    CHECK(cdo && cdo->props != nullptr);
    if (!cdo || !cdo->props) return;

    CHECK_EQ(int_at(cdo, "Num"), 42);
    CHECK_NEAR(float_at(cdo, "Rate"), 2.5, 1e-6);
    CHECK(bool_at(cdo, "bFlag"));
    CHECK(str_at(cdo, "Title") == "hello, world (x)");
    // Byte from an enum value name: EMode "Extra" is index 2.
    Property* mode = prop_of(cdo, "Mode");
    CHECK(mode && *(cdo->props + mode->offset) == 2);
    // Object path that does not resolve becomes None and is reported.
    Property* target = prop_of(cdo, "Target");
    Object* target_value = nullptr;
    if (target) std::memcpy(&target_value, cdo->props + target->offset, sizeof target_value);
    CHECK(target_value == nullptr);
    CHECK_EQ(L.st.objects_missing, 1);
    CHECK(L.st.missing_objects.count("Missing.Thing") == 1);
    // Struct: named members override, the rest keeps the struct's default.
    CHECK_EQ(struct_int(cdo, "Pair", "Amount"), 7);
    CHECK(struct_str(cdo, "Pair", "Label") == "x");
    CHECK_EQ(struct_int(cdo, "Pair2", "Amount"), 3);  // default kept
    CHECK(struct_str(cdo, "Pair2", "Label") == "only");
    // Dynamic array built from repeated keys, in order.
    ScriptArray* nums = array_at(cdo, "Nums");
    CHECK(nums && nums->num == 3);
    if (nums && nums->data) {
        int32_t v[3] = {0, 0, 0};
        std::memcpy(v, nums->data, sizeof v);
        CHECK_EQ(v[0], 10);
        CHECK_EQ(v[1], 20);
        CHECK_EQ(v[2], 30);
    }
    // Static array: only the named index changes.
    Property* slots = prop_of(cdo, "Slots");
    CHECK(slots && slots->array_dim == 4);
    if (slots) {
        float v[4] = {0, 0, 0, 0};
        std::memcpy(v, cdo->props + slots->offset, sizeof v);
        CHECK_NEAR(v[0], 0.0, 1e-6);
        CHECK_NEAR(v[2], 4.5, 1e-6);
        CHECK_NEAR(v[3], 0.0, 1e-6);
    }
    // Array of structs: two elements.
    ScriptArray* items = array_at(cdo, "Items");
    CHECK(items && items->num == 2);
    if (items && items->num == 2 && items->data) {
        Property* inner = prop_inner(prop_of(cdo, "Items"));
        Struct* s = prop_struct_type(inner);
        Property* amount = s ? s->find_prop(names().make("Amount")) : nullptr;
        Property* label = s ? s->find_prop(names().make("Label")) : nullptr;
        const int32_t es = prop_element_stride(inner);
        CHECK(amount && label);
        if (amount && label) {
            const uint8_t* e0 = static_cast<const uint8_t*>(items->data);
            const uint8_t* e1 = e0 + es;
            int32_t a0 = 0, a1 = 0;
            std::memcpy(&a0, e0 + amount->offset, 4);
            std::memcpy(&a1, e1 + amount->offset, 4);
            CHECK_EQ(a0, 1);
            CHECK_EQ(a1, 2);
            CHECK(str_get(*reinterpret_cast<const ScriptArray*>(e0 + label->offset)) == "a");
            CHECK(str_get(*reinterpret_cast<const ScriptArray*>(e1 + label->offset)) == "b");
        }
    }
    // A dynamic array written with indexed keys: gaps keep the CDO value and
    // the array grows to the highest index.
    ScriptArray* ids = array_at(cdo, "Ids");
    CHECK(ids && ids->num == 3);
    if (ids && ids->data && ids->num == 3) {
        int32_t v[3] = {0, 0, 0};
        std::memcpy(v, ids->data, sizeof v);
        CHECK_EQ(v[0], 5);
        CHECK_EQ(v[1], 0);
        CHECK_EQ(v[2], 7);
    }
    // A whole array as one parenthesised list.
    ScriptArray* flags = array_at(cdo, "Flags");
    CHECK(flags && flags->num == 3);
    if (flags && flags->data && flags->num == 3) {
        int32_t v[3] = {0, 0, 0};
        std::memcpy(v, flags->data, sizeof v);
        CHECK_EQ(v[0], 1);
        CHECK_EQ(v[1], 2);
        CHECK_EQ(v[2], 3);
    }
    // A list of struct literals inside one value.
    ScriptArray* pairs = array_at(cdo, "PairList");
    CHECK(pairs && pairs->num == 2);
    if (pairs && pairs->num == 2 && pairs->data) {
        Property* inner = prop_inner(prop_of(cdo, "PairList"));
        Struct* ps = prop_struct_type(inner);
        Property* amount = ps ? ps->find_prop(names().make("Amount")) : nullptr;
        Property* label = ps ? ps->find_prop(names().make("Label")) : nullptr;
        const int32_t es = prop_element_stride(inner);
        CHECK(amount && label);
        if (amount && label) {
            const uint8_t* e0 = static_cast<const uint8_t*>(pairs->data);
            const uint8_t* e1 = e0 + es;
            int32_t a0 = 0, a1 = 0;
            std::memcpy(&a0, e0 + amount->offset, 4);
            std::memcpy(&a1, e1 + amount->offset, 4);
            CHECK_EQ(a0, 5);
            CHECK_EQ(a1, 6);
            CHECK(str_get(*reinterpret_cast<const ScriptArray*>(e1 + label->offset)) == "q");
        }
    }
    // Unknown ini keys are reported, not fatal.
    CHECK(L.st.import_failed == 0);
    CHECK(!L.st.unknown_keys.empty());
    CHECK(L.st.unknown_keys.count("Test.Thing NoSuchProp") == 1);
    CHECK_EQ(L.st.props_applied, 15);
}

TEST(config_localized_values_come_from_the_package_int_file) {
    Loaded L(test_container());
    Object* cdo = L.lk.find("Test.Default__Thing");
    CHECK(cdo && cdo->props != nullptr);
    if (cdo) CHECK(str_at(cdo, "Motd") == "localized text");
    CHECK_EQ(L.st.localized_applied, 1);
    // The localized string is not a config property, so the ini pass skipped it.
    CHECK_EQ(L.st.classes_with_localized, 4);  // the property is inherited
}

// ---------------------------------------------------------------------------
// Inheritance.
// ---------------------------------------------------------------------------
TEST(config_inheritance_follows_super_first_order) {
    Loaded L(test_container());
    Object* thing = L.lk.find("Test.Default__Thing");
    Object* child = L.lk.find("Test.Default__Child");
    Object* child2 = L.lk.find("Test.Default__Child2");
    Object* child3 = L.lk.find("Test.Default__Child3");
    CHECK(thing && child && child2 && child3);
    if (!thing || !child || !child2 || !child3) return;
    // The superclass reads its own section.
    CHECK_EQ(int_at(thing, "Num"), 42);
    // A subclass without a section keeps the config-applied values.
    CHECK_EQ(int_at(child, "Num"), 42);
    CHECK_NEAR(float_at(child, "Rate"), 2.5, 1e-6);
    CHECK(str_at(child, "Title") == "hello, world (x)");
    // A subclass with its own key overrides only that key.
    CHECK_EQ(int_at(child2, "Num"), 7);
    CHECK_NEAR(float_at(child2, "Rate"), 2.5, 1e-6);
    CHECK(bool_at(child2, "bFlag"));
    // A subclass whose package default differs keeps its own value.
    CHECK_EQ(int_at(child3, "Num"), 99);
    CHECK_NEAR(float_at(child3, "Rate"), 2.5, 1e-6);
    // Counted per property.
    CHECK(L.st.props_inherited > 0);
    CHECK_EQ(L.st.classes_with_config, 4);
    CHECK_EQ(L.st.classes_with_section, 2);  // Thing and Child2
}

// Config is applied after the class defaults exist and before any level
// object is built: the order the engine uses.
TEST(config_applies_before_level_objects) {
    // A class with a default object and one instance that does not save Count.
    amrtest::PkgBuilder b;
    const int32_t core = b.import("Core", "Package", 0, "Core");
    const int32_t class_cls = b.import("Core", "Class", core, "Class");
    const int32_t intp = b.import("Core", "Class", core, "IntProperty");
    const int32_t thing = b.add_export(class_cls, 0, 0, "Thing");
    const int32_t count = b.add_export(intp, 0, thing, "Count");
    const int32_t cdo = b.add_export(thing, 0, 0, "Default__Thing");
    const int32_t inst = b.add_export(thing, 0, 0, "Thing0");
    // Thing class: children Count, no super.
    {
        Bytes& c = b.body(thing);
        c.i32(0);
        c.i32(0).i32(0).i32(count).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(cdo);
    }
    {
        Bytes& c = b.body(count);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0).i32(1).u64(0);
    }
    {
        Bytes& c = b.body(cdo);  // Count = 1
        c.i32(0);
        b.put_name(c, "Count");
        b.put_name(c, "IntProperty");
        c.i32(4).i32(0).i32(1);
        b.put_name(c, "None");
    }
    {
        Bytes& c = b.body(inst);  // no Count tag: inherits the CDO
        c.i32(0);
        b.put_name(c, "None");
    }

    Linker lk;
    lk.add_package(Package::load("T", b.build(), nullptr));
    lk.link();
    CHECK_EQ(lk.stats().fields_failed, 0);
    auto count_of = [](Object* o) {
        Property* p = o && o->props && o->cls ? o->cls->find_prop(names().make("Count")) : nullptr;
        int32_t v = -999;
        if (p) std::memcpy(&v, o->props + p->offset, 4);
        return v;
    };
    InstanceStats st;
    bool callback_ran = false;
    instantiate_all(lk, &st, [&] {
        callback_ran = true;
        Object* defaults = lk.find("T.Default__Thing");
        CHECK(defaults != nullptr && defaults->props != nullptr);
        if (defaults) {
            Property* p = defaults->cls->find_prop(names().make("Count"));
            int32_t v = 42;
            if (p) std::memcpy(defaults->props + p->offset, &v, 4);
        }
    });
    CHECK(callback_ran);
    Object* level_object = lk.find("T.Thing0");
    CHECK(level_object != nullptr && level_object->props != nullptr);
    if (level_object) CHECK_EQ(count_of(level_object), 42);
}

namespace {
std::string config_bytes(const ConfigDb& db) {
    std::string out;
    auto add = [&](const std::string& s) { out += s; out += '\0'; };
    add(db.language);
    for (auto v : {db.sections, db.keys, db.comments, db.sources}) add(std::to_string(v));
    for (const auto& f : db.files) {
        add(f.path); add(f.name); add(f.stem); add(std::to_string(f.keys));
        for (const auto& s : f.sections) {
            add(s.name);
            for (const auto& k : s.keys) { add(k.key); add(k.value); out += k.op; }
        }
    }
    return out;
}

struct PcConfigFiles {
    TempDir root{"config-snapshot-XXXXXX"};

    void write(const std::string& name, const std::string& text) const {
        const auto path = std::filesystem::path(root.path) / name;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path) << text;
    }
    PcConfigFiles() {
        write("Engine/Config/BaseTest.ini", "[A]\nX=1\nX=2\n[B]\nX=other\n[a]\nY=3\n");
        write("TdGame/Config/DefaultTest.ini", "[a]\n-x=1\n+X=2\n.y=4\n[B]\n!X=\n");
        write("Engine/Localization/INT/E.int", "[words]\nhello=Hello\n");
        write("TdGame/Localization/INT/T.int", "[words]\nworld=World\n");
        write("TdGame/Localization/FRA/T.fra", "[words]\nworld=Monde\n");
    }
};
}  // namespace

TEST(config_pc_snapshot_preserves_source_order_and_caller_isolation) {
    PcConfigFiles files;
    std::string error;
    ConfigDb a, b;
    invalidate_pc_config();
    CHECK(load_pc_config(files.root.path, "INT", &a, &error, true));
    const auto original = config_bytes(a);
    a.files.clear();
    files.write("TdGame/Localization/INT/T.int", "[words]\nworld=New\n");
    CHECK(load_pc_config(files.root.path, "INT", &b, &error, true));
    CHECK(config_bytes(b) == original);
    invalidate_pc_config();
    CHECK(load_pc_config(files.root.path, "INT", &b, &error, true));
    CHECK(config_bytes(b) != original);
    CHECK(load_pc_config(files.root.path, "FRA", &a, &error, true));
    CHECK(a.sources == 5 && config_bytes(a).find("Monde") != std::string::npos);
    CHECK(!load_pc_config(files.root.path + "/elsewhere", "FRA", &a, &error));
    invalidate_pc_config();
}

TEST(config_pc_chapter_consumes_the_title_snapshot_once) {
    PcConfigFiles files;
    const std::string source = "TdGame/Localization/INT/T.int";
    ConfigDb title, chapter;
    std::string error;
    invalidate_pc_config();
    CHECK(load_pc_config(files.root.path, "INT", &title, &error, true));
    const auto original = config_bytes(title);

    // A changed file distinguishes a hit from a second disk read.
    files.write(source, "[words]\nworld=Changed\n");
    CHECK(load_pc_config(files.root.path, "INT", &chapter, &error));
    CHECK(config_bytes(chapter) == original);
    CHECK(load_pc_config(files.root.path, "INT", &chapter, &error));
    CHECK(localize(chapter, "words", "world", "T") == "Changed");

    // A chapter miss must not prime another snapshot either.
    files.write(source, "[words]\nworld=Latest\n");
    CHECK(load_pc_config(files.root.path, "INT", &chapter, &error));
    CHECK(localize(chapter, "words", "world", "T") == "Latest");
    CHECK(config_bytes(title) == original);
    invalidate_pc_config();
}
