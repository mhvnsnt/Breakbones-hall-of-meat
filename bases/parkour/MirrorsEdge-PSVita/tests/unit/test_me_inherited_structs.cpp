// A struct that a package saves in part keeps the other members of its class: UStructProperty::SerializeItem of the PC
// (0x01154cb0) reads over the inherited value. The values below are those of the player's own packages, resolved that way
// by a second reader (inherit.py), not by our loader.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"
#include "core/particle_source.h"
#include "core/test_switch.h"
#include "vita/me_sp01_vita.h"
#include "test.h"

using namespace amr;

namespace {

double number(apt::Value v) {
    if (!v.property) return NAN;
    if (v.property->pk == PropKind::Byte) return v.as<uint8_t>(PropKind::Byte);
    if (v.property->pk == PropKind::Bool) return v.flag(false);
    return v.as<float>(PropKind::Float, NAN);
}

struct Expected { const char *object, *structure, *member; double value; };

// The value of a member as text; the members of a struct are compared one by one.
std::string text(apt::Value v) {
    std::ostringstream out;
    switch (v.property->pk) {
    case PropKind::Int: out << v.as<int32_t>(PropKind::Int); break;
    case PropKind::Byte: case PropKind::Bool: case PropKind::Float: out << number(v); break;
    case PropKind::Name: { Name n{}; std::memcpy(&n, v.data, sizeof n); out << names().str(n); break; }
    case PropKind::Str: out << '"' << str_get(*reinterpret_cast<const ScriptArray*>(v.data)) << '"'; break;
    case PropKind::Object: case PropKind::Class: case PropKind::Component:
        { const Object* o = nullptr; std::memcpy(&o, v.data, sizeof o); out << (o ? o->path() : "None"); break; }
    case PropKind::Array: {
        const auto& a = *reinterpret_cast<const ScriptArray*>(v.data);
        out << a.num << '[';
        const Property* inner = prop_inner(v.property);
        for (int32_t i = 0; inner && inner->pk != PropKind::Struct && i < a.num; ++i)
            out << (i ? "," : "") << text({inner, static_cast<const uint8_t*>(a.data) + size_t(i) * size_t(prop_element_stride(inner))});
        out << ']';
        break;
    }
    default: out << '?';
    }
    return out.str();
}

struct Change { size_t objects = 0; std::string example, before, after; };
using Changes = std::map<std::string, Change>;

void compare(const std::string& key, const std::string& where, const Property* p, const uint8_t* was, const uint8_t* is, Changes& out);

void compare_members(const std::string& key, const std::string& where, const Struct* s, const uint8_t* was, const uint8_t* is, Changes& out) {
    for (const Property* p : s->all_props)
        if (p) compare(key + "." + names().str(p->name), where, p, was + p->offset, is + p->offset, out);
}

void compare(const std::string& key, const std::string& where, const Property* p, const uint8_t* was, const uint8_t* is, Changes& out) {
    const size_t stride = size_t(prop_element_stride(p));
    for (int32_t i = 0; i < std::max(1, int(p->array_dim)); ++i, was += stride, is += stride) {
        if (p->pk == PropKind::Struct) {
            if (const Struct* s = prop_struct_type(p)) compare_members(key, where, s, was, is, out);
            continue;
        }
        if (const auto a = text({p, was}), b = text({p, is}); a != b) {
            auto& c = out[key + "\t" + a.substr(0, 60) + "\t" + b.substr(0, 60)];
            if (!c.objects++) c.example = where;
        }
        const Property* inner = p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!inner || inner->pk != PropKind::Struct) continue;
        const auto &a = *reinterpret_cast<const ScriptArray*>(was), &b = *reinterpret_cast<const ScriptArray*>(is);
        const size_t step = size_t(prop_element_stride(inner));
        for (int32_t k = 0; k < std::min(a.num, b.num); ++k)
            compare(key + "[]", where, inner, static_cast<const uint8_t*>(a.data) + size_t(k) * step,
                    static_cast<const uint8_t*>(b.data) + size_t(k) * step, out);
    }
}

}  // namespace

#ifdef AMR_TEST_SWITCHES
// Writes every value that the loader changed, class by class: ME_STRUCT_DUMP names the file, ME_STRUCT_LEVELS the
// beginnings of the names of the levels to load ("tutorial edge_ escape").
TEST(me_inherited_structs_dump) {
    const char *plain = std::getenv("ME_PLAZA_PLAIN"), *to = std::getenv("ME_STRUCT_DUMP"), *levels = std::getenv("ME_STRUCT_LEVELS");
    if (!plain || !to) return amrtest::skip("set ME_PLAZA_PLAIN and ME_STRUCT_DUMP");
    std::vector<std::string> packages{"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent", "TdSpContent"};
    std::istringstream starts(levels ? levels : "");
    for (std::string start; starts >> start;)
        for (const auto& f : std::filesystem::directory_iterator(plain))
            if (NameTable::lower(f.path().filename().string()).rfind(start, 0) == 0) packages.push_back(f.path().stem().string());
    std::sort(packages.begin() + 8, packages.end());
    Linker sides[2];
    for (int i = 0; i < 2; ++i) {
        for (const auto& name : packages) {
            auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", nullptr);
            CHECK(pkg);
            if (pkg) sides[i].add_package(std::move(pkg));
        }
        CHECK(sides[i].link());
        test_switch::structs_lose_inherited = i == 0;
        CHECK(instantiate_all(sides[i], nullptr));
        test_switch::structs_lose_inherited = false;
    }
    const auto &was = sides[0].objects(), &is = sides[1].objects();
    CHECK_EQ(was.size(), is.size());
    Changes out;
    size_t objects = 0;
    for (size_t i = 0; i < std::min(was.size(), is.size()); ++i) {
        const Object *a = was[i], *b = is[i];
        if (!a || !b || !a->props || !b->props || !a->cls || !b->cls) continue;
        CHECK(a->name == b->name);
        ++objects;
        compare_members(names().str(b->cls->name), b->path(), b->cls, a->props, b->props, out);
    }
    // A lookup table whose operation is 0 was never baked. The readers of tables must not count on it.
    size_t tables = 0, without_operation = 0;
    for (const Object* o : is)
        for (const Property* p : o && o->props && o->cls ? o->cls->all_props : std::vector<Property*>{}) {
            const apt::Value v{p, o->props + p->offset};
            const auto table = p->pk == PropKind::Struct ? v.field("LookupTable") : apt::Value{};
            if (!table.property || table.array().num < 3) continue;
            ++tables;
            if (v.field("Op").as<uint8_t>(PropKind::Byte)) continue;
            if (++without_operation <= 20) std::printf("    no operation: %s.%s\n", o->path().c_str(), names().str(p->name).c_str());
        }
    std::printf("    %zu lookup tables, %zu without an operation\n", tables, without_operation);
    std::ofstream file(to);
    for (const auto& [key, c] : out) file << key << '\t' << c.objects << '\t' << c.example << '\n';
    std::printf("    %zu packages, %zu objects, %zu changed values\n", packages.size(), objects, out.size());
}
#endif

TEST(me_inherited_struct_members_of_the_game_packages) {
    const char* plain = std::getenv("ME_PLAZA_PLAIN");
    if (!plain) return amrtest::skip("set ME_PLAZA_PLAIN to the unpacked packages of the game");
    // With the old reset put back, every one of these values is lost.
    size_t values = 0, lost = 0;
    const auto compare_side = [&](bool faulty) {
        Linker lk;
        for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
            std::string why;
            auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", &why);
            CHECK(pkg);
            if (!pkg) return;
            lk.add_package(std::move(pkg));
        }
        CHECK(lk.link());
        CHECK(instantiate_all(lk, nullptr));
        const auto check = [&](const Expected& e) {
            const Object* object = lk.find(e.object);
            const double got = object ? number(apt::property(object, e.structure).field(e.member)) : NAN;
            const bool same = std::fabs(got - e.value) < 1e-5;
            if (faulty) { lost += object && !same; return; }
            ++values;
            if (!same) std::printf("    %s.%s.%s: %g, PC %g\n", e.object, e.structure, e.member, got, e.value);
            CHECK(same);
        };
        for (const char* who : {"Assault", "PatrolCop", "PatrolCop_Remington", "SupportCop"}) {
            const std::string move = std::string("TdGame.Default__TdMove_Melee_") + who;
            for (const auto& [member, value] : {std::pair{"HitAngle", 75.}, {"AttackSpeed", 1.}, {"RotationSpeed", 360.},
                                                {"RotationLimitAngle", 180.}, {"HitDetectionStartTime", -1.}, {"PredictionTime", -.1}})
                check({move.c_str(), "GenericAttackProperties", member, value});
        }
        for (const Expected& e : {
                 Expected{"TdGame.Default__TdMove_Melee_SupportCop", "GenericAttackProperties", "HitRange", 150},
                 {"TdGame.Default__AITemplate_Assault_Neostead", "HorizontalOffset_Max", "Far", 200},
                 {"TdGame.Default__AITemplate_Assault_Neostead", "OffsetThreshold", "Far", 130},
                 {"TdGame.Default__AITemplate_PatrolCop_Remington", "HorizontalOffset_Max", "Far", 200},
                 {"TdGame.Default__AITemplate_Support", "OffsetThreshold", "Near", 40},
                 {"TdGame.Default__AITemplate_Support", "OffsetThreshold", "Medium", 70},
                 {"TdGame.Default__TdMove_Jump", "AiAimPenalties", "Hard", 1},
                 {"TdGame.Default__TdHudEffect_FallDamage", "Blur", "FadeInDuration", .2},
                 {"TdGame.Default__TdHudEffect_FallDamage", "Blur", "FocusDistance", -500},
                 {"CH_Materials.M_Eyes", "SpecularPower", "Constant", 15},
                 {"CH_TKY_Crim_Fixer.unlitAlpha", "Opacity", "Constant", 1},
                 {"A_Bodyfalls.AI.Long_Med.SoundNodeAttenuation_0", "MinRadius", "Op", 2},
                 {"A_Bodyfalls.AI.Long_Med.SoundNodeAttenuation_0", "MinRadius", "LookupTableNumElements", 2},
                 {"A_Bodyfalls.AI.Long_Med.SoundNodeAttenuation_0", "MinRadius", "LookupTableChunkSize", 2},
                 {"TdGame.Default__TdBagKActor.StaticMeshComponent0", "RBCollideWithChannels", "GameplayPhysics", 1}})
            check(e);
    };
    compare_side(false);
#ifdef AMR_TEST_SWITCHES
    test_switch::structs_lose_inherited = true;
    compare_side(true);
    test_switch::structs_lose_inherited = false;
    CHECK_EQ(lost, values);
#endif
}

// The members read in the running PC game, class defaults and living objects: ME_STRUCT_LIVE names the table (object,
// class, struct, member, value). A living object is compared with our defaults of its class.
namespace {

struct Live { size_t rows = 0, absent = 0, different = 0; };

Live compare_live(Linker& lk, const char* table, bool show) {
    Live out;
    std::map<std::string, std::pair<size_t, std::string>> groups;
    std::ifstream file(table);
    std::string line;
    std::getline(file, line);
    while (std::getline(file, line)) {
        std::istringstream in(line);
        std::string object, cls, structure, member, value;
        std::getline(in, object, '\t'), std::getline(in, cls, '\t'), std::getline(in, structure, '\t');
        std::getline(in, member, '\t'), std::getline(in, value, '\t');
        const Object* o = nullptr;
        for (const char* package : {"TdGame", "TdSharedContent", "TdSpContent", "Engine"})
            if (!o) o = lk.find(std::string(package) + ".Default__" + cls);
        ++out.rows;
        const auto v = o ? apt::property(o, structure.c_str()).field(member.c_str()) : apt::Value{};
        if (!v.property) {
            ++out.absent;
            continue;
        }
        char* end = nullptr;
        const double pc = value == "True" ? 1. : value == "False" ? 0. : std::strtod(value.c_str(), &end);
        const bool words = end && *end;
        const double ours = v.property->pk == PropKind::Int ? double(v.as<int32_t>(PropKind::Int)) : number(v);
        if (words ? NameTable::lower(text(v)) == NameTable::lower(value) : std::fabs(ours - pc) <= 1e-4 * std::max(1., std::fabs(pc))) continue;
        ++out.different;
        auto& group = groups[cls + "." + structure];
        ++group.first;
        group.second += " " + member + "=" + text(v) + "/" + value;
    }
    for (const auto& [name, group] : groups)
        if (show) std::printf("    %s: %zu (ours/PC)%s\n", name.c_str(), group.first, group.second.substr(0, 160).c_str());
    std::printf("    %zu values, %zu differ, %zu absent\n", out.rows, out.different, out.absent);
    return out;
}

}  // namespace

TEST(me_inherited_structs_equal_the_running_pc_game) {
    const char *plain = std::getenv("ME_PLAZA_PLAIN"), *live = std::getenv("ME_STRUCT_LIVE");
    if (!plain || !live) return amrtest::skip("set ME_PLAZA_PLAIN and ME_STRUCT_LIVE");
    Linker lk;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame", "TdSharedContent", "TdSpContent"}) {
        auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", nullptr);
        CHECK(pkg);
        if (!pkg) return;
        lk.add_package(std::move(pkg));
    }
    CHECK(lk.link());
    CHECK(instantiate_all(lk, nullptr));
    const auto now = compare_live(lk, live, true);
    CHECK(now.rows > 0);
    CHECK_EQ(now.different, 0u);
    CHECK_EQ(now.absent, 0u);
#ifdef AMR_TEST_SWITCHES
    test_switch::structs_lose_inherited = true;
    CHECK(instantiate_all(lk, nullptr));
    test_switch::structs_lose_inherited = false;
    std::printf("    old reset:\n");
    CHECK(compare_live(lk, live, false).different > 0);
#endif
}

// The same in a session of the game, after its settings files have written over the class defaults. ME_TEST_SWITCH puts
// the old reset back for the whole process.
TEST(me_inherited_structs_of_a_session_equal_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_SP01_STAGE"), *live = std::getenv("ME_STRUCT_LIVE");
    if (!data || !stage || !live) return amrtest::skip("set ME_SP01_DATA, ME_SP01_STAGE and ME_STRUCT_LIVE");
#ifdef AMR_TEST_SWITCHES
    if (const char* fault = std::getenv("ME_TEST_SWITCH")) CHECK(test_switch::set(fault));
#endif
    vita::Sp01VitaSession session;
    vita::Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why)) throw std::runtime_error(why);
    if (const char* to = std::getenv("ME_STRUCT_DUMP")) {
        // Every member of every struct, to compare two processes: with the fault and without.
        std::ofstream out(to);
        const auto write = [&](auto&& self, const std::string& key, const Struct* s, const uint8_t* at) -> void {
            for (const Property* p : s->all_props) {
                if (!p) continue;
                const auto name = key + "." + names().str(p->name);
                if (p->pk != PropKind::Struct) out << name << '\t' << text({p, at + p->offset}) << '\n';
                else if (const Struct* inner = prop_struct_type(p)) self(self, name, inner, at + p->offset);
            }
        };
        for (const Object* o : session.story().scene.world.linker().objects())
            for (const Property* p : o && o->props && o->cls ? o->cls->all_props : std::vector<Property*>{})
                if (p && p->pk == PropKind::Struct && prop_struct_type(p))
                    write(write, names().str(o->cls->name) + "\t" + o->path() + "\t" + names().str(p->name), prop_struct_type(p), o->props + p->offset);
    }
    const auto now = compare_live(session.story().scene.world.linker(), live, true);
    CHECK(now.rows > now.absent);
    CHECK_EQ(now.different, 0u);
}
