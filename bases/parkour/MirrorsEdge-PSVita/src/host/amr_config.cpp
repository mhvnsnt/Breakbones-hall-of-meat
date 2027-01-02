// Host report tool: loads the game's packages, reads a coalesced ini container
// and applies its config / localized values to the class default objects.
//
//   amr_config <packages dir> <coalesced file> [--dump Section]
//
// The container holds both the ini files ("Xe-AliceGame.ini" ...) and the
// localization files ("Engine.int" ...), so one file feeds both passes. Every
// value printed as "before -> after" was read from the CDO before apply_config
// ran, so a change proves the config data reached the object.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/props.h"

using namespace amr;

namespace {

const char* kPackages[] = {"Core",   "Engine", "GameFramework", "IpDrv", "GFxUI",
                           "Kynapse", "AliceGame", "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};

std::string fmt(const char* f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

Property* prop_of(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

const uint8_t* elem_at(Object* o, const Property* p, int index) {
    if (!o || !o->props || !p) return nullptr;
    const int32_t es = prop_element_stride(p);
    if (es <= 0 || index < 0 || index >= std::max(p->array_dim, 1)) return nullptr;
    return o->props + p->offset + size_t(index) * size_t(es);
}

// One value of one property kind, as text.
std::string value_of_kind(const Property* p, const uint8_t* v, int depth = 0) {
    if (!v) return "(no value)";
    switch (p->pk) {
    case PropKind::Byte: return std::to_string(int(*v));
    case PropKind::Int: {
        int32_t i = 0;
        std::memcpy(&i, v, 4);
        return std::to_string(i);
    }
    case PropKind::Float: {
        float f = 0;
        std::memcpy(&f, v, 4);
        return fmt("%.6g", double(f));
    }
    case PropKind::Bool: return bool_get(p, v) ? "true" : "false";
    case PropKind::Name: {
        Name n;
        std::memcpy(&n, v, sizeof n);
        return names().str(n);
    }
    case PropKind::Object:
    case PropKind::Class:
    case PropKind::Component: {
        Object* x = nullptr;
        std::memcpy(&x, v, sizeof x);
        return x ? x->path() : "None";
    }
    case PropKind::Interface: {
        auto* si = reinterpret_cast<const ScriptInterface*>(v);
        return si->object ? si->object->path() : "None";
    }
    case PropKind::Str: return str_get(*reinterpret_cast<const ScriptArray*>(v));
    case PropKind::Array: {
        const auto* a = reinterpret_cast<const ScriptArray*>(v);
        return fmt("[%d]", a->num);
    }
    case PropKind::Struct: {
        Struct* s = prop_struct_type(p);
        if (!s || depth > 2) return "{...}";
        std::string out = "{";
        bool first = true;
        for (Property* m : s->all_props) {
            if (!first) out += ", ";
            first = false;
            out += names().str(m->name) + "=" + value_of_kind(m, v + m->offset, depth + 1);
        }
        return out + "}";
    }
    default: return "?";
    }
}

// Deep text of a value: arrays list their elements, structs recurse, so a diff
// notice real content changes and not just a count.
std::string deep_text(const Property* p, const uint8_t* v, int depth = 0) {
    if (!p || !v) return "(no value)";
    if (depth > 4) return "...";
    if (p->pk == PropKind::Array) {
        const auto* a = reinterpret_cast<const ScriptArray*>(v);
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        std::string out = fmt("[%d:", a->num);
        for (int32_t i = 0; inner && es > 0 && i < a->num && i < 8; ++i) {
            if (i) out += ",";
            out += deep_text(inner, static_cast<const uint8_t*>(a->data) + size_t(i) * size_t(es),
                             depth + 1);
        }
        if (a->num > 8) out += ",...";
        return out + "]";
    }
    return value_of_kind(p, v, depth);
}

// Whole property (index < 0) or one element of a dynamic/static array.
std::string value_text(Object* o, const char* name, int index = -1) {
    Property* p = prop_of(o, name);
    if (!p) return "(no such property)";
    if (index < 0) return value_of_kind(p, elem_at(o, p, 0));
    if (p->pk == PropKind::Array) {
        const uint8_t* v = elem_at(o, p, 0);
        Property* inner = prop_inner(p);
        const auto* a = v ? reinterpret_cast<const ScriptArray*>(v) : nullptr;
        if (!inner || !a || index >= a->num) return "(out of range)";
        const int32_t es = prop_element_stride(inner);
        if (es <= 0) return "(bad element)";
        return value_of_kind(inner, static_cast<const uint8_t*>(a->data) + size_t(index) * size_t(es));
    }
    return value_of_kind(p, elem_at(o, p, index));
}

// One printed row: a property (or array element) of one CDO, with the values
// read before and after apply_config and the raw ini text when there is one.
struct Spot {
    Object* object = nullptr;
    std::string label;
    std::string prop;
    int index = -1;
    std::string file;     // ini file and section to quote (may be empty)
    std::string section;
    std::string before;
    std::string after;
};

void add_spot(std::vector<Spot>* spots, Object* o, const char* label, const char* prop,
              int index = -1, const char* file = nullptr, const char* section = nullptr) {
    Spot s;
    s.object = o;
    s.label = label;
    s.prop = prop;
    s.index = index;
    if (file) s.file = file;
    if (section) s.section = section;
    spots->push_back(s);
}

void print_spots(const std::vector<Spot>& spots, const ConfigDb& db) {
    for (const Spot& s : spots) {
        if (!s.object) {
            std::printf("  %-34s (object not loaded)\n", s.label.c_str());
            continue;
        }
        if (!prop_of(s.object, s.prop.c_str())) {
            std::printf("  %-34s (no such property; ini key ignored)\n", s.label.c_str());
            continue;
        }
        std::string raw;
        if (!s.file.empty()) {
            const ConfigSection* sec = db.section(s.file, s.section);
            const ConfigKey* kv = sec ? sec->find(s.prop) : nullptr;
            if (kv) raw = kv->value;
            if (!kv && s.index >= 0 && sec)
                if (const ConfigKey* k2 = sec->find(fmt("%s[%d]", s.prop.c_str(), s.index)))
                    raw = k2->value;
        }
        std::string note;
        if (!s.before.empty() && s.before != s.after) note = "   [changed]";
        if (raw.empty())
            std::printf("  %-34s %-22s -> %-22s%s\n", s.label.c_str(), s.before.c_str(),
                        s.after.c_str(), note.c_str());
        else
            std::printf("  %-34s %-22s -> %-22s  ini \"%s\"%s\n", s.label.c_str(),
                        s.before.c_str(), s.after.c_str(), raw.c_str(), note.c_str());
    }
}

// Every config/localized property of every class default object, captured as
// deep text before and after the pass.
struct Diff {
    std::string owner;
    std::string prop;
    const Property* prop_ptr = nullptr;
    Object* cdo = nullptr;
    std::string before;
    std::string after;
};

std::vector<Diff> capture_config_values(Linker& lk) {
    std::vector<Diff> out;
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Class) continue;
        auto* c = static_cast<Class*>(o);
        if (!c->cdo || !c->cdo->props) continue;
        for (Property* p : c->all_props) {
            if (!p || !(p->prop_flags & (CPF_Config | CPF_Localized))) continue;
            Diff d;
            d.owner = names().str(c->name);
            d.prop = names().str(p->name);
            d.prop_ptr = p;
            d.cdo = c->cdo;
            d.before = deep_text(p, c->cdo->props + p->offset);
            out.push_back(std::move(d));
        }
    }
    return out;
}

void capture_config_values_after(const std::vector<Diff>& diff, std::vector<Diff>* out) {
    for (size_t i = 0; i < diff.size() && i < out->size(); ++i)
        (*out)[i].after = deep_text((*out)[i].prop_ptr, (*out)[i].cdo->props + (*out)[i].prop_ptr->offset);
}

void print_grouped(const std::map<std::string, int>& m, const std::map<std::string, std::string>& ex,
                   const char* title, size_t max) {
    if (m.empty()) return;
    std::printf("\n%s (%zu):\n", title, m.size());
    size_t n = 0;
    for (const auto& kv : m) {
        if (n++ >= max) {
            std::printf("  ... %zu more\n", m.size() - max);
            break;
        }
        auto it = ex.find(kv.first);
        if (it != ex.end())
            std::printf("  %6d  %s\n         e.g. %s\n", kv.second, kv.first.c_str(),
                        it->second.c_str());
        else
            std::printf("  %6d  %s\n", kv.second, kv.first.c_str());
    }
}

// Loads every package the report uses and links them.
std::unique_ptr<Linker> load_packages(const std::string& dir, std::string* err) {
    auto lk = std::make_unique<Linker>();
    for (const char* name : kPackages) {
        auto p = Package::load_file(dir + "/" + name + ".upk", err);
        if (!p) return nullptr;
        lk->add_package(std::move(p));
    }
    lk->link();
    return lk;
}

// Per-object property values of the level actors, as text. Used to count what
// changes when the config is applied before the level objects are built.
using LevelSnapshot = std::map<std::string, std::map<std::string, std::string>>;

bool is_level_package(const std::string& name) {
    return name == "Chapter1_L1_P" || name == "Chapter1_L1_Doctor_Ins";
}

LevelSnapshot snapshot_levels(Linker& lk) {
    LevelSnapshot snap;
    Class* actor_class = lk.find_class("Engine.Actor");
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Object || !o->props || !o->cls || !o->package) continue;
        if (!is_level_package(o->package->name())) continue;
        if (o->flags & (0x0000000000000200ull | 0x0000000000000400ull)) continue;  // CDO, archetype
        if (!actor_class || !o->is_a(actor_class)) continue;
        std::map<std::string, std::string>& values = snap[o->path()];
        for (Property* p : o->cls->all_props) {
            if (!p || p->offset < 0) continue;
            const int32_t es = prop_element_stride(p);
            if (es <= 0) continue;
            for (int32_t i = 0; i < std::max(p->array_dim, 1); ++i) {
                const std::string key = names().str(p->name) + (p->array_dim > 1
                                                                     ? "[" + std::to_string(i) + "]"
                                                                     : "");
                values[key] = deep_text(p, o->props + p->offset + size_t(i) * size_t(es));
            }
        }
    }
    return snap;
}

void dump_section(const ConfigDb& db, const std::string& name) {
    bool any = false;
    for (const ConfigFile& f : db.files) {
        const ConfigSection* s = f.section(name);
        if (!s) continue;
        any = true;
        std::printf("\n[%s] in %s (%zu keys)\n", s->name.c_str(), f.name.c_str(), s->keys.size());
        for (const ConfigKey& kv : s->keys)
            std::printf("  %c%-38s = %s\n", kv.op ? kv.op : ' ', kv.key.c_str(),
                        kv.value.c_str());
    }
    if (!any) std::printf("\nno section named %s\n", name.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <packages dir> <coalesced file> [--dump Section]\n",
                     argv[0]);
        return 2;
    }
    const std::string dir = argv[1];
    const std::string coalesced = argv[2];
    std::vector<std::string> dumps;
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) dumps.push_back(argv[++i]);
        else {
            std::fprintf(stderr, "unknown argument %s\n", argv[i]);
            return 2;
        }
    }

    ConfigDb db;
    std::string err;
    if (!load_coalesced(coalesced, &db, &err)) {
        std::fprintf(stderr, "%s: %s\n", coalesced.c_str(), err.c_str());
        return 1;
    }
    std::printf("container %s\n", coalesced.c_str());
    std::printf("  files %zu, sections %d, keys %d, ';' comment lines dropped %d\n",
                db.files.size(), db.sections, db.keys, db.comments);
    int ini_files = 0, loc_files = 0;
    std::string loc_ext;
    for (const ConfigFile& f : db.files) {
        const std::string n = NameTable::lower(f.name);
        if (n.size() >= 4 && n.compare(n.size() - 4, 4, ".ini") == 0) {
            ++ini_files;
        } else {
            ++loc_files;
            const size_t dot = n.find_last_of('.');
            if (loc_ext.empty() && dot != std::string::npos) loc_ext = n.substr(dot);
        }
    }
    std::printf("  %d .ini files, %d localization files (extension %s)\n", ini_files, loc_files,
                loc_ext.empty() ? "-" : loc_ext.c_str());

    // Pass 1: the old order (level objects before config), kept only to measure
    // how many level-object values the config order changes.
    std::unique_ptr<Linker> baseline = load_packages(dir, &err);
    if (!baseline) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    InstanceStats baseline_inst;
    instantiate_all(*baseline, &baseline_inst);
    const LevelSnapshot level_before = snapshot_levels(*baseline);
    baseline.reset();

    // Pass 2: the engine order used by amr_world: class defaults, then config,
    // then the level objects.
    std::unique_ptr<Linker> lkb = load_packages(dir, &err);
    if (!lkb) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    Linker& lk = *lkb;
    InstanceStats inst;

    Object* game_info = lk.find("Engine.Default__GameInfo");
    Object* alice_info = lk.find("AliceGame.Default__AliceGameInfo");
    Object* world_info = lk.find("Engine.Default__WorldInfo");
    Object* player_input = lk.find("Engine.Default__PlayerInput");
    Object* player_controller = lk.find("AliceGame.Default__AlicePlayerController");
    Object* failed_connect = lk.find("Engine.Default__FailedConnect");
    Object* viewport = lk.find("Engine.Default__GameViewportClient");

    // Values to read before the config pass, so the report can show changes.
    std::vector<Spot> spots;
    add_spot(&spots, game_info, "GameInfo.MaxPlayers", "MaxPlayers", -1, "Xe-AliceGame.ini",
             "Engine.GameInfo");
    add_spot(&spots, game_info, "GameInfo.MaxSpectators", "MaxSpectators", -1, "Xe-AliceGame.ini",
             "Engine.GameInfo");
    add_spot(&spots, game_info, "GameInfo.GameDifficulty", "GameDifficulty", -1, "Xe-AliceGame.ini",
             "Engine.GameInfo");
    add_spot(&spots, game_info, "GameInfo.TotalNetBandwidth", "TotalNetBandwidth", -1,
             "Xe-AliceGame.ini", "Engine.GameInfo");
    add_spot(&spots, game_info, "GameInfo.DefaultGameType", "DefaultGameType", -1,
             "Xe-AliceGame.ini", "Engine.GameInfo");
    add_spot(&spots, game_info, "GameInfo.DefaultPlayerName (loc)", "DefaultPlayerName", -1,
             "Engine.int", "GameInfo");
    add_spot(&spots, game_info, "GameInfo.DefaultGame (ini only)", "DefaultGame");
    add_spot(&spots, game_info, "GameInfo.DefaultServerGame (ini only)", "DefaultServerGame");
    add_spot(&spots, game_info, "GameInfo.PlayerControllerClassName", "PlayerControllerClassName");

    add_spot(&spots, alice_info, "AliceGameInfo.DefaultGameType", "DefaultGameType", -1,
             "Xe-AliceGame.ini", "AliceGame.AliceGameInfo");
    add_spot(&spots, alice_info, "AliceGameInfo.MaxMemoriesNum", "MaxMemoriesNum", -1,
             "Xe-AliceGame.ini", "AliceGame.AliceGameInfo");
    add_spot(&spots, alice_info, "AliceGameInfo.DLCContent[0]", "DLCContent", 0,
             "Xe-AliceGame.ini", "AliceGame.AliceGameInfo");
    add_spot(&spots, alice_info, "AliceGameInfo.ChapterSnoutNum[0]", "ChapterSnoutNum", 0,
             "Xe-AliceGame.ini", "AliceGame.AliceGameInfo");
    add_spot(&spots, alice_info, "AliceGameInfo.ChapterSnoutNum[5]", "ChapterSnoutNum", 5,
             "Xe-AliceGame.ini", "AliceGame.AliceGameInfo");
    add_spot(&spots, alice_info, "AliceGameInfo.DamageMultiplierArray[3]", "DamageMultiplierArray",
             3, "Xe-AliceGame.ini", "AliceGame.AliceGameInfo");

    add_spot(&spots, world_info, "WorldInfo.DefaultGravityZ", "DefaultGravityZ", -1,
             "Xe-AliceGame.ini", "Engine.WorldInfo");
    add_spot(&spots, world_info, "WorldInfo.MaxPhysicsSubsteps", "MaxPhysicsSubsteps", -1,
             "Xe-AliceGame.ini", "Engine.WorldInfo");
    add_spot(&spots, world_info, "WorldInfo.SquintModeKernelSize", "SquintModeKernelSize", -1,
             "Xe-AliceGame.ini", "Engine.WorldInfo");
    add_spot(&spots, world_info, "WorldInfo.bPersistPostProcessToNextLevel",
             "bPersistPostProcessToNextLevel", -1, "Xe-AliceGame.ini", "Engine.WorldInfo");
    add_spot(&spots, world_info, "WorldInfo.Game (runtime, not config)", "Game");
    add_spot(&spots, world_info, "WorldInfo.GameTypesSupportedOnThisMap",
             "GameTypesSupportedOnThisMap");
    add_spot(&spots, world_info, "WorldInfo.DefaultGameType", "DefaultGameType");

    add_spot(&spots, player_controller, "AlicePlayerController.WeaponUpgradeToLevel2XPCost[0]",
             "WeaponUpgradeToLevel2XPCost", 0, "Xe-AliceGame.ini", "AliceGame.AlicePlayerController");

    add_spot(&spots, player_input, "PlayerInput.Bindings (count)", "Bindings", -1,
             "Xe-AliceInput.ini", "Engine.PlayerInput");
    add_spot(&spots, player_input, "PlayerInput.Bindings[0]", "Bindings", 0, "Xe-AliceInput.ini",
             "Engine.PlayerInput");
    add_spot(&spots, player_input, "PlayerInput.MouseSensitivity", "MouseSensitivity", -1,
             "Xe-AliceInput.ini", "Engine.PlayerInput");

    add_spot(&spots, failed_connect, "FailedConnect.FailMessage[0] (loc)", "FailMessage", 0,
             "Engine.int", "FailedConnect");
    add_spot(&spots, viewport, "GameViewportClient.PausedMessage (loc)", "PausedMessage", -1,
             "Engine.int", "GameViewportClient");

    std::vector<Diff> config_diff;
    ConfigStats st;

    // One container holds both kinds of file, so pass it for both passes.
    // apply_config runs in the instantiation's defaults-only window, exactly
    // where the engine loads config: before any level object exists.
    instantiate_all(lk, &inst, [&] {
        for (Spot& s : spots)
            s.before = s.object ? value_text(s.object, s.prop.c_str(), s.index) : std::string();
        config_diff = capture_config_values(lk);
        st = apply_config(lk, db, db);
    });
    capture_config_values_after(config_diff, &config_diff);
    std::printf("linked %zu packages, %zu objects, %d class default objects\n",
                lk.packages().size(), lk.objects().size(), inst.cdos);

    for (Spot& s : spots) s.after = s.object ? value_text(s.object, s.prop.c_str(), s.index)
                                             : std::string();

    std::printf(
        "\nconfig pass: %d classes, %d with config properties, %d with a section, "
        "%d without a file\n",
        st.classes, st.classes_with_config, st.classes_with_section, st.classes_without_file);
    std::printf("  properties applied %d, inherited from a superclass %d, no value %d\n",
                st.props_applied, st.props_inherited, st.props_no_value);
    std::printf("localized pass: %d classes, applied %d, inherited %d, no value %d\n",
                st.classes_with_localized, st.localized_applied, st.localized_inherited,
                st.localized_no_value);
    std::printf("  import failures %d, object paths not found %d, unknown keys %zu\n",
                st.import_failed, st.objects_missing, st.unknown_keys.size());
    std::printf("  ini sections: %d name a loaded class, %d do not\n", st.sections_matched,
                st.sections_unmatched);
    std::printf("  config values by property kind:");
    for (const auto& kv : st.applied_by_kind) std::printf(" %s %d", kv.first.c_str(), kv.second);
    std::printf("\n");

    print_grouped(st.failed, st.failed_example, "import failures (grouped by reason)", 20);
    print_grouped(st.missing_objects, {}, "object/class paths that did not resolve (top 10)", 10);
    print_grouped(st.unknown_keys, {}, "ini keys that are not config properties (top 15)", 15);

    if (!st.unmatched_sections.empty()) {
        std::printf("\nini sections that match no loaded class (first %zu of %d):\n",
                    st.unmatched_sections.size(), st.sections_unmatched);
        for (size_t i = 0; i < st.unmatched_sections.size() && i < 20; ++i)
            std::printf("  %s\n", st.unmatched_sections[i].c_str());
        if (st.unmatched_sections.size() > 20) std::printf("  ...\n");
    }

    std::printf("\nvalues before -> after apply_config:\n");
    print_spots(spots, db);

    // Every config/localized property of every CDO, diffed before/after.
    int changed = 0;
    std::vector<std::string> diffs;
    for (const Diff& d : config_diff) {
        if (d.before == d.after) continue;
        ++changed;
        if (diffs.size() < 25)
            diffs.push_back(fmt("%s.%s: \"%s\" -> \"%s\"", d.owner.c_str(), d.prop.c_str(),
                                d.before.c_str(), d.after.c_str()));
    }
    std::printf("\nproperties whose value the config pass changed: %d of %zu checked\n", changed,
                config_diff.size());
    for (const std::string& d : diffs) std::printf("  %s\n", d.c_str());
    if (changed > int(diffs.size())) std::printf("  ... %d more\n", changed - int(diffs.size()));

    // Level objects built after the config pass versus the same objects built
    // before it from the cooked CDOs.
    const LevelSnapshot level_after = snapshot_levels(lk);
    int values_checked = 0, values_changed = 0, objects_changed = 0;
    std::vector<std::string> level_diffs;
    for (const auto& obj : level_before) {
        auto after_obj = level_after.find(obj.first);
        if (after_obj == level_after.end()) continue;
        bool object_changed = false;
        for (const auto& val : obj.second) {
            auto after_val = after_obj->second.find(val.first);
            if (after_val == after_obj->second.end()) continue;
            ++values_checked;
            if (after_val->second == val.second) continue;
            ++values_changed;
            object_changed = true;
            if (level_diffs.size() < 12)
                level_diffs.push_back(fmt("%s.%s: %s -> %s", obj.first.c_str(), val.first.c_str(),
                                          val.second.c_str(), after_val->second.c_str()));
        }
        if (object_changed) ++objects_changed;
    }
    std::printf("level objects built after the config pass: %zu; property values checked %d, "
                "changed %d in %d objects\n",
                level_before.size(), values_checked, values_changed, objects_changed);
    for (const std::string& d : level_diffs) std::printf("  %s\n", d.c_str());
    if (values_changed > int(level_diffs.size()))
        std::printf("  ... %d more\n", values_changed - int(level_diffs.size()));

    for (const std::string& s : dumps) dump_section(db, s);
    return st.import_failed ? 3 : 0;
}
