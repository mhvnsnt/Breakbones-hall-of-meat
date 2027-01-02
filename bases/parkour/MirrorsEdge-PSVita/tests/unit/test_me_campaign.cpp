#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include "core/anim.h"
#include "core/animtree.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/me_matinee.h"
#include "core/matinee.h"
#include "core/me_placement.h"
#include "core/me_sp01.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "core/step_watch.h"
#include "vita/me_chapter_table.h"
#include "core/activation_timing.h"
#include "synthetic_package.h"
#include "test.h"
#include "arrival_trace.h"

using namespace amr;
using namespace amr::campaign;

TEST(me_campaign_inherited_valve_clip_survives_startup) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("valve fixture requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    MeRuntime rt;
    sp01::boot(rt, data, plain, chapter_for_map("Escape_p")->zones.front(), "INT");
    auto& lk = rt.linker;
    auto* clip = lk.find("AS_Valve.AS_Valve.AnimSequence_1");
    CHECK(clip && clip->package);
    if (!clip || !clip->package) return;
    // No valve event in the opening level. Only the class default names the clip.
    sp01::retain_story_animations(lk, {});
    clip->package->release_bytes();
    CHECK(clip->package->released());
    std::string why;
    CHECK(animtree_cached_sequence(lk, clip, why) != nullptr);
    CHECK(take_native_export_errors().empty());
}

TEST(me_campaign_late_animation_survives_release_and_retry) {
    amrtest::Pkg engine, late;
    const auto object = engine.imp("Core", "Class", "Object");
    const auto refs = engine.add_prop(0, "Ref", engine.objp);
    const auto ints = engine.add_prop(0, "Offset", engine.intp);
    const auto base = engine.add_class("AnimSet", object, {{"Sequences", engine.arrp, 0, refs}}, {});
    engine.add_class("TdAnimSet", base, {}, {});
    engine.add_class("AnimSequence", object, {{"NumFrames", engine.intp},
                     {"CompressedTrackOffsets", engine.arrp, 0, ints}}, {});
    const auto set = late.new_export(late.imp("Engine", "Class", "TdAnimSet"), 0, "AS_AI_Arrival");
    const auto seq = late.new_export(late.imp("Engine", "Class", "AnimSequence"), set, "Clip");
    auto tag = [&](amrtest::Bytes& body, const char* name, const char* type, int size) {
        late.b.put_name(body, name);
        late.b.put_name(body, type);
        body.i32(size).i32(0);
    };
    auto& owner = late.b.body(set);
    tag(owner.i32(0), "Sequences", "ArrayProperty", 8);
    late.b.put_name(owner.i32(1).i32(seq), "None");
    auto& clip = late.b.body(seq);
    tag(clip.i32(0), "NumFrames", "IntProperty", 4);
    tag(clip.i32(1), "CompressedTrackOffsets", "ArrayProperty", 20);
    late.b.put_name(clip.i32(4).i32(0).i32(1).i32(12).i32(1), "None");
    clip.i32(0).i32(24).f32(7).f32(0).f32(0).f32(0).f32(0).f32(0);

    Linker lk;
    lk.add_package(Package::load("Engine", engine.b.build(), nullptr));
    lk.add_package(Package::load("Arrival", late.b.build(), nullptr));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    auto& pkg = *lk.packages().back();
    auto* anim = lk.resolve(&pkg, seq);
    sp01::retain_story_animations(lk, {"Engine"});
    CHECK_EQ(pkg.retained_native_export_bytes(seq - 1), 0u);
    sp01::retain_story_animations(lk, {"Arrival"});
    CHECK(pkg.retained_native_export_bytes(seq - 1) > 0);
    pkg.release_bytes();
    std::string why;
    const auto* first = animtree_cached_sequence(lk, anim, why);
    if (!first) throw std::runtime_error(why);
    CHECK_EQ(first->tracks.at(0).pos.at(0).x, 7.f);
    CHECK_EQ(pkg.retained_native_export_bytes(seq - 1), 0u);
    sp01::retain_story_animations(lk, {"Arrival"});
    CHECK(animtree_cached_sequence(lk, anim, why) == first);
    CHECK(take_native_export_errors().empty());
}

// A slice that goes over its time names the part that did it.
TEST(streaming_names_the_longest_stretch_between_two_looks_at_the_clock) {
    StepWatch watch;
    watch.begin();
    CHECK(std::string(watch.longest) == "-");
    watch.mark("short");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(watch.mark("long") <= activation_clock());
    watch.mark("after");
    CHECK(std::string(watch.longest) == "long" && watch.longest_us >= 19000);
    watch.begin();
    CHECK(watch.longest_us == 0);
}

TEST(me_campaign_aitemplate_cross_package_arrival_and_shadowing) {
    // Startup TdGame holds AITemplate CDOs pointing by string path at meshes
    // and non-AS_AI AnimSets that arrive later in streamed sublevels, including
    // overlapping sublevels carrying duplicate forced exports at the same path.
    amrtest::Pkg engine, tdgame, arr1, arr2, arr3;
    const auto object = engine.imp("Core", "Class", "Object");
    const auto refs = engine.add_prop(0, "Ref", engine.objp);
    const auto ints = engine.add_prop(0, "Offset", engine.intp);
    engine.add_class("AnimSet", object, {{"Sequences", engine.arrp, 0, refs}}, {});
    engine.add_class("AnimSequence", object, {{"NumFrames", engine.intp},
                     {"CompressedTrackOffsets", engine.arrp, 0, ints}}, {});
    engine.add_class("SkeletalMesh", object, {}, {});
    engine.add_class("InterpGroup", object, {{"GroupAnimSets", engine.arrp, 0, refs}}, {});

    const auto td_obj = tdgame.imp("Core", "Class", "Object");
    const auto str_elem = tdgame.add_prop(0, "StrElem", tdgame.strp);
    const auto ai_cls = tdgame.add_class("AITemplate", td_obj, {
        {"SkeletalMesh", tdgame.strp},
        {"AdditionalSkeletalMesh", tdgame.strp},
        {"AnimationSets", tdgame.arrp, 0, str_elem},
        {"ExtraFaithAnimationSet1p", tdgame.strp},
        {"ExtraFaithAnimationSet3p", tdgame.strp},
    }, {});
    tdgame.add_class("SeqAct_TdAIPlayAnimation", td_obj, {{"AnimationSets", tdgame.arrp, 0,
        tdgame.add_prop(0, "PlayRef", tdgame.objp)}}, {});
    const auto cdo = tdgame.new_export(ai_cls, 0, "Default__AITemplate_Test", amrtest::CDO_FLAG);
    auto put_str = [&](amrtest::Pkg& p, amrtest::Bytes& b, const std::string& s) {
        b.i32(int32_t(s.size() + 1));
        for (char c : s) b.u8(uint8_t(c));
        b.u8(0);
    };
    auto put_str_prop = [&](amrtest::Pkg& p, amrtest::Bytes& b, const char* name, const std::string& val) {
        p.b.put_name(b, name);
        p.b.put_name(b, "StrProperty");
        b.i32(int32_t(4 + val.size() + 1)).i32(0);
        put_str(p, b, val);
    };
    auto& cdo_body = tdgame.b.body(cdo);
    cdo_body.i32(0);
    put_str_prop(tdgame, cdo_body, "SkeletalMesh", "SharedCop.SK_Cop_Body");
    put_str_prop(tdgame, cdo_body, "AdditionalSkeletalMesh", "SharedCop.SK_Cop_Head2");
    {
        const std::string s = "SharedBoss.AS_BF_BossMain";
        tdgame.b.put_name(cdo_body, "AnimationSets");
        tdgame.b.put_name(cdo_body, "ArrayProperty");
        cdo_body.i32(int32_t(4 + 4 + s.size() + 1)).i32(0).i32(1);
        put_str(tdgame, cdo_body, s);
    }
    put_str_prop(tdgame, cdo_body, "ExtraFaithAnimationSet1p", "SharedBoss.AS_BF_Faith1p");
    put_str_prop(tdgame, cdo_body, "ExtraFaithAnimationSet3p", "SharedBoss.AS_BF_Faith3p");
    tdgame.b.put_name(cdo_body, "None");

    auto build_arrival = [](amrtest::Pkg& p, float x_val, bool include_extras,
                            int32_t& out_mesh, int32_t& out_head, int32_t& out_main_seq,
                            int32_t& out_f1_seq, int32_t& out_grp_seq, int32_t& out_play_seq) {
        auto tag = [&](amrtest::Bytes& body, const char* name, const char* type, int size) {
            p.b.put_name(body, name);
            p.b.put_name(body, type);
            body.i32(size).i32(0);
        };
        const auto pkg_cls = p.imp("Core", "Class", "Package");
        const auto sk_cls = p.imp("Engine", "Class", "SkeletalMesh");
        const auto set_cls = p.imp("Engine", "Class", "AnimSet");
        const auto seq_cls = p.imp("Engine", "Class", "AnimSequence");
        const auto cop_grp = p.new_export(pkg_cls, 0, "SharedCop");
        p.b.set_export_flags(cop_grp, 1u);  // EF_ForcedExport
        const auto boss_grp = p.new_export(pkg_cls, 0, "SharedBoss");
        p.b.set_export_flags(boss_grp, 1u);
        out_mesh = p.new_export(sk_cls, cop_grp, "SK_Cop_Body");
        p.b.body(out_mesh).i32(0);
        p.b.put_name(p.b.body(out_mesh), "None");
        p.b.body(out_mesh).i32(0x12345678);
        out_head = p.new_export(sk_cls, cop_grp, "SK_Cop_Head2");
        p.b.body(out_head).i32(0);
        p.b.put_name(p.b.body(out_head), "None");
        p.b.body(out_head).i32(0x23456789);
        auto make_set = [&](int32_t outer, const char* set_name, float vx) {
            const auto s = p.new_export(set_cls, outer, set_name);
            const auto q = p.new_export(seq_cls, s, "Clip");
            auto& sb = p.b.body(s);
            tag(sb.i32(0), "Sequences", "ArrayProperty", 8);
            p.b.put_name(sb.i32(1).i32(q), "None");
            auto& qb = p.b.body(q);
            tag(qb.i32(0), "NumFrames", "IntProperty", 4);
            tag(qb.i32(1), "CompressedTrackOffsets", "ArrayProperty", 20);
            p.b.put_name(qb.i32(4).i32(0).i32(1).i32(12).i32(1), "None");
            qb.i32(0).i32(24).f32(vx).f32(0).f32(0).f32(0).f32(0).f32(0);
            return std::pair<int32_t, int32_t>{s, q};
        };
        out_main_seq = make_set(boss_grp, "AS_BF_BossMain", x_val).second;
        out_f1_seq = make_set(boss_grp, "AS_BF_Faith1p", x_val + 1.f).second;
        out_grp_seq = out_play_seq = 0;
        if (include_extras) {
            const auto [gs, gq] = make_set(0, "GroupOnlySet", x_val + 2.f);
            out_grp_seq = gq;
            const auto grp = p.new_export(p.imp("Engine", "Class", "InterpGroup"), 0, "Grp_0");
            auto& gb = p.b.body(grp);
            tag(gb.i32(0), "GroupAnimSets", "ArrayProperty", 8);
            p.b.put_name(gb.i32(1).i32(gs), "None");

            const auto [ps, pq] = make_set(0, "PlayActionSet", x_val + 3.f);
            out_play_seq = pq;
            const auto act = p.new_export(p.imp("TdGame", "Class", "SeqAct_TdAIPlayAnimation"), 0, "Act_0");
            auto& ab = p.b.body(act);
            tag(ab.i32(0), "AnimationSets", "ArrayProperty", 8);
            p.b.put_name(ab.i32(1).i32(ps), "None");
        }
    };
    int32_t m1, h1, s1, f1, g1, p1;
    int32_t m2, h2, s2, f2, g2, p2;
    int32_t m3, h3, s3, f3, g3, p3;
    build_arrival(arr1, 11.f, true, m1, h1, s1, f1, g1, p1);
    build_arrival(arr2, 22.f, false, m2, h2, s2, f2, g2, p2);
    build_arrival(arr3, 33.f, true, m3, h3, s3, f3, g3, p3);

    Linker lk;
    lk.add_package(Package::load("Engine", engine.b.build(), nullptr));
    lk.add_package(Package::load("TdGame", tdgame.b.build(), nullptr));
    lk.add_package(Package::load("Arrival1", arr1.b.build(), nullptr));
    lk.add_package(Package::load("Arrival2", arr2.b.build(), nullptr));
    lk.add_package(Package::load("Arrival3", arr3.b.build(), nullptr));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    auto& pkg1 = *lk.packages()[2];
    auto& pkg2 = *lk.packages()[3];

    // Startup scan skips arriving packages; Arrival1 retains meshes, non-AS_AI
    // template sets, GroupAnimSets and SeqAct_TdAIPlayAnimation sets.
    sp01::StoryTemplates templates;
    sp01::retain_story_animations(lk, {"Engine", "TdGame"}, &templates);
    CHECK(!templates.paths.empty());
    CHECK(pkg1.stage_native_assets(4*1024*1024) > 0);
    CHECK_EQ(pkg2.stage_native_assets(32), 0u);
    CHECK_EQ(pkg1.retained_native_export_bytes(m1 - 1), 0u);
    CHECK_EQ(pkg1.retained_native_export_bytes(s1 - 1), 0u);
    AnimationRetentionTiming timed;
    {
        AnimationRetentionScope scope(timed);
        sp01::retain_story_animations(lk, {"Arrival1"}, &templates);
    }
    CHECK_EQ(timed.reads, 0u);
    CHECK_EQ(timed.compressions, 0u);
    pkg1.discard_staged_assets();
    CHECK(pkg1.retained_native_export_bytes(m1 - 1) > 0);
    CHECK(pkg1.retained_native_export_bytes(h1 - 1) > 0);
    CHECK(pkg1.retained_native_export_bytes(s1 - 1) > 0);
    CHECK(pkg1.retained_native_export_bytes(f1 - 1) > 0);
    CHECK(pkg1.retained_native_export_bytes(g1 - 1) > 0);
    CHECK(pkg1.retained_native_export_bytes(p1 - 1) > 0);
    // Arrival2's forced copies are shadowed by Arrival1 in lk.find(), yet must
    // still be retained when Arrival2 is scanned so detaching Arrival1 is safe.
    CHECK_EQ(pkg2.retained_native_export_bytes(m2 - 1), 0u);
    // Each step ends at the first look at the clock, and nothing is missing at the end.
    sp01::StoryRetention work;
    unsigned steps = 1;
    while (!sp01::retain_story_animations(lk, {"Arrival2"}, templates, work, [](const char*) { return true; })) ++steps;
    CHECK(steps >= 3);
    CHECK(pkg2.retained_native_export_bytes(m2 - 1) > 0);
    CHECK(pkg2.retained_native_export_bytes(h2 - 1) > 0);
    CHECK(pkg2.retained_native_export_bytes(s2 - 1) > 0);
    CHECK(pkg2.retained_native_export_bytes(f2 - 1) > 0);

    // An animation can be asked for before its turn: it is there at once.
    auto& pkg3 = *lk.packages()[4];
    const auto kept = [&](int32_t index) { return pkg3.retained_native_export_bytes(size_t(index - 1)) > 0; };
    std::string why;
    sp01::StoryRetention early;
    const auto step = [&] { return sp01::retain_story_animations(lk, {"Arrival3"}, templates, early, [](const char*) { return true; }); };
    CHECK(!step());
    CHECK(!kept(m3) && !kept(s3) && !kept(f3) && !kept(g3) && !kept(p3));
    const auto* asked = animtree_cached_sequence(lk, lk.resolve(&pkg3, p3), why);
    if (!asked) throw std::runtime_error(why);
    CHECK_EQ(asked->tracks.at(0).pos.at(0).x, 36.f);
    while (!step()) {}
    CHECK(kept(m3) && kept(h3) && kept(s3) && kept(f3) && kept(g3));
    pkg3.release_bytes();
    CHECK(animtree_cached_sequence(lk, lk.resolve(&pkg3, p3), why) == asked);
    CHECK(animtree_cached_sequence(lk, lk.resolve(&pkg3, f3), why));

    pkg1.release_bytes();
    pkg2.release_bytes();
    const auto* d1 = animtree_cached_sequence(lk, lk.resolve(&pkg1, s1), why);
    if (!d1) throw std::runtime_error(why);
    CHECK_EQ(d1->tracks.at(0).pos.at(0).x, 11.f);
    const auto* d2 = animtree_cached_sequence(lk, lk.resolve(&pkg2, s2), why);
    if (!d2) throw std::runtime_error(why);
    CHECK_EQ(d2->tracks.at(0).pos.at(0).x, 22.f);
    CHECK(animtree_cached_sequence(lk, lk.resolve(&pkg1, g1), why));
    CHECK(animtree_cached_sequence(lk, lk.resolve(&pkg1, p1), why));
    CHECK(take_native_export_errors().empty());
}

TEST(me_campaign_story_chain_and_explicit_start) {
    auto* edge = chapter_for_id("sp01a");
    CHECK(edge && edge == chapter_for_map("Edge_p"));
    CHECK(edge->title == "The Edge" && edge->default_checkpoint == "Edge_Start");
    auto* flight = chapter_for_map(edge->completion.map);
    CHECK(flight && flight == chapter_for_id("SP01b") && flight->title == "Flight");
    CHECK(flight->default_checkpoint == "Start" && edge->completion.checkpoint == "Start");
    CHECK(flight->checkpoint("START")->zone == 0 && flight->checkpoint("ChaseFlyby")->zone == 1);
    CHECK(flight->checkpoint("ofFICE")->zone == 2 && !flight->checkpoint("Edge_Start"));
    CHECK(flight->assets == Levels{"FX_TextureGeneric"});
    auto* jack = chapter_for_map(flight->completion.map);
    CHECK(jack && jack == chapter_for_id("SP02") && jack == chapter_for_map("stormdrain_P"));
    CHECK(jack->title == "Jacknife" && jack->checkpoint("cAnAlS")->zone == 0);
    CHECK(jack->default_checkpoint == "Canals" && flight->completion.checkpoint == "Canals");
    CHECK(jack->assets == Levels({"FX_TextureGeneric", "A_VO_SP_Static"}));
    CHECK(jack->completion.map == "Cranes_p" && jack->completion.checkpoint == "SP03_Start");
    CHECK(!chapter_for_map("Cranes_p") && !chapter_for_id("SP03"));
}

// Every chapter names the next one and a checkpoint that it has. The actions write mall_p for Mall_p.
TEST(me_campaign_every_chapter_leads_to_the_next) {
    const char* table = std::getenv("ME_STORY_TABLE");
    if (!table) {
        amrtest::skip("needs ME_STORY_TABLE, the table of all the chapters");
        return;
    }
    std::ifstream rows(table);
    add_chapters(rows);
    const auto* chapter = chapter_for_map("Edge_p");
    int count = 0;
    for (; chapter && count < 10; ++count) {
        const auto& end = chapter->completion;
        const auto* next = chapter_for_map(end.map);
        if (count == 9) {
            CHECK(chapter->persistent == "Scraper_p" && end.map == "tdmainmenu" && !next);
            continue;
        }
        if (!next || !next->checkpoint(end.checkpoint)) std::printf("    %s: %s %s\n", chapter->persistent.c_str(), end.map.c_str(), end.checkpoint.c_str());
        CHECK(next && next->checkpoint(end.checkpoint));
        chapter = next;
    }
    CHECK_EQ(count, 10);
}

TEST(me_campaign_table_adds_chapters) {
    auto add = [](const std::string& text) {
        std::istringstream table(text);
        try { add_chapters(table); } catch (const std::runtime_error&) { return false; }
        return true;
    };
    const std::string head = "chapter\tSP77\tTest\tLoft_p\t2\nlevel\tLoft_A\t0\nlevel\tLoft_B\t0\t1\n";
    const std::string rest = "checkpoint\tRoof Top\t1\t10\ndefault\tRoof Top\n";
    CHECK(!add(head));                                     // no default checkpoint
    CHECK(!add(head + "default\tMissing\n"));
    CHECK(!add(head + "level\tloft_a\t1\n" + rest));       // same file twice
    CHECK(!add(head + "level\tLoft_C\t2\n" + rest));       // no such zone
    CHECK(!add(head + "unload\tLoft_C\n" + rest));
    CHECK(!add(head + rest + "live\t1\tLoft_A\n"));
    CHECK(!add(head + rest + "live\t0\tLoft_C\n"));
    CHECK(!add(head + rest + "load\t1\tLoft_A\tLoft_A\n"));
    CHECK(!chapter_for_id("SP77"));                        // a bad table adds nothing
    CHECK(add("# comment\r\n" + head + "level\tLoft_C\n" + rest +
              "completion\tNext_p\tStart\nunload\tLoft_A\nasset\tFX\nvolumes\tLoft_B\n"
              "load\t5\tLoft_C\nvolume\t9\tLoft_A\tLoft_C\nlive\t0\tLoft_A\tLoft_C\n"));
    const auto* spec = chapter_for_map("loft_P");
    CHECK(spec && spec == chapter_for_id("sp77"));
    if (!spec) return;
    CHECK_EQ(spec->provider_count(), 3u);
    CHECK(spec->provider_dir(2) == "L0");
    CHECK(spec->providers(2) == Levels({"Loft_p", "Loft_A", "Loft_C"}));
    CHECK_EQ(spec->loads.at(0).export_number, 5u);
    CHECK_EQ(spec->streaming_volumes.at(0).export_number, 9u);
    CHECK(chapter_packages(spec->providers(2)).back() == "Loft_C");
    bool rejected_live = false;
    try { chapter_levels(spec->providers(2)); } catch (const std::runtime_error&) { rejected_live = true; }
    CHECK(rejected_live);
    CHECK(spec->zones == std::vector<Levels>({{"Loft_p", "Loft_A", "Loft_B"}, {"Loft_p", "Loft_B"}}));
    CHECK(spec->checkpoint("roof top")->zone == 1 && spec->default_checkpoint == "Roof Top");
    CHECK(spec->completion.map == "Next_p" && spec->unload_groups == std::vector<Levels>{{"Loft_A"}});
    CHECK(add("chapter\tSP78\tEnd\tEnd_p\t1\ncheckpoint\tA\t0\t0\ndefault\tA\ncompletion\ttdmainmenu\t\n"));
    CHECK(chapter_for_map("End_p")->completion.map == "tdmainmenu" && chapter_for_map("End_p")->completion.checkpoint.empty());
    CHECK(spec->assets == Levels{"FX"} && spec->volume_levels == Levels{"Loft_B"});
    // A written chapter keeps its description, and older pointers stay valid.
    CHECK(add("chapter\tSP02\tOther\tOther_p\t1\ncheckpoint\tA\t0\t0\ndefault\tA\n"));
    CHECK(chapter_for_id("SP02")->title == "Jacknife" && !chapter_for_map("Other_p"));
    // The caller hears of it. The same levels again are no quarrel, one letter is.
    std::string known = "chapter\tSP02\tOther\t" + chapter_for_id("SP02")->persistent + "\t1\n";
    for (const auto& level : chapter_for_id("SP02")->sublevels) known += "level\t" + level + "\n";
    std::istringstream same(known + "checkpoint\tA\t0\t0\ndefault\tA\n"), other(known + "level\tExtra\ncheckpoint\tA\t0\t0\ndefault\tA\n");
    CHECK(add_chapters(same).empty());
    CHECK(add_chapters(other) == Levels{"SP02"});
    CHECK(spec == chapter_for_id("SP77"));
}

// The console reads <chapter>/chapter.tsv beside the levels of the chapter.
TEST(me_campaign_table_on_the_card) {
    const auto dir = std::filesystem::temp_directory_path() / "me_chapter_table_on_the_card";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = (dir / "chapter.tsv").string();
    const auto text = [](const std::string& id, const std::string& name) {
        return "chapter\t" + id + "\tTest\t" + name + "_p\t1\nlevel\t" + name + "_A\t0\nlevel\t" + name + "_B\nlevel\t" + name +
               "_C\ncheckpoint\tStart\t0\t0\ndefault\tStart\n";
    };
    const auto describe = [&](const std::string& id, const std::string& name) {
        std::istringstream table(text(id, name));
        add_chapters(table);
    };
    const auto write = [&](const std::string& all) { std::ofstream(path, std::ios::binary) << all; };
    const auto refusal = [&](const std::string& id) -> std::string {
        try { read_chapter_table(path, id); } catch (const std::runtime_error& e) { return e.what(); }
        return {};
    };
    describe("SP81", "Dock");
    describe("SP82", "Mall");
    const auto* first = chapter_for_id("SP81");
    const auto* second = chapter_for_id("SP82");
    CHECK(first && second);
    if (!first || !second) return;

    // No file: nothing changes.
    CHECK(!read_chapter_table(path, "SP81"));
    CHECK_EQ(first->provider_count(), 1u);

    // Broken files say why, and change nothing: cut in a row, no text at all, empty, levels of another version, no sets.
    const std::string sets = "load\t5\tDock_B\nvolume\t9\tDock_C\nlive\t0\tDock_A\tDock_B\nlive\t1\tDock_A\tDock_C\n";
    write((text("SP81", "Dock") + sets).substr(0, text("SP81", "Dock").size() + 10));
    CHECK(refusal("SP81") == "chapter table line 7: unknown, unordered or duplicate member Doc");
    write(std::string(5000, '\0'));
    CHECK(refusal("SP81").rfind("chapter table line 1: ", 0) == 0);
    write("");
    CHECK(!refusal("SP81").empty());
    write("chapter\tSP81\tTest\tDock_p\t1\nlevel\tDock_A\t0\nlevel\tDock_B\ncheckpoint\tStart\t0\t0\ndefault\tStart\n"
          "live\t0\tDock_B\n");
    CHECK(!refusal("SP81").empty());
    write(text("SP81", "Dock"));
    CHECK(!refusal("SP81").empty());
    // A name or a number without end is refused like any other unknown one.
    write(text("SP81", "Dock") + "live\t0\tDock_B" + std::string(100000, 'x') + "\n");
    CHECK(refusal("SP81").rfind("chapter table line 7: unknown", 0) == 0);
    write(text("SP81", "Dock") + "load\t" + std::string(100000, '7') + "\tDock_B\n");
    CHECK(refusal("SP81").rfind("chapter table line 7: expected a number", 0) == 0);
    CHECK_EQ(first->provider_count(), 1u);
    CHECK(first->loads.empty() && first->streaming_volumes.empty());

    write(text("SP81", "Dock") + sets);
    CHECK(read_chapter_table(path, "SP81"));
    CHECK(first == chapter_for_id("SP81"));  // the places that hold the chapter see its sets
    CHECK_EQ(first->provider_count(), 3u);
    CHECK(first->providers(2) == Levels({"Dock_p", "Dock_A", "Dock_C"}) && first->provider_dir(2) == "L1");
    CHECK(first->loads.at(0).levels == Levels{"Dock_B"} && first->streaming_volumes.at(0).levels == Levels{"Dock_C"});

    // The next chapter has its own sets and none of the first, also when its folder holds the file of the first.
    CHECK(!refusal("SP82").empty());
    CHECK_EQ(second->provider_count(), 1u);
    write(text("SP82", "Mall") + "live\t0\tMall_B\n");
    CHECK(read_chapter_table(path, "SP82"));
    CHECK_EQ(second->provider_count(), 2u);
    CHECK(second->providers(1) == Levels({"Mall_p", "Mall_B"}) && second->loads.empty() && second->streaming_volumes.empty());
    CHECK_EQ(first->provider_count(), 3u);

    // A long name that the chapter has stays whole.
    const std::string name(300, 'n');
    describe("SP83", name);
    write(text("SP83", name) + "live\t0\t" + name + "_B\n");
    CHECK(read_chapter_table(path, "SP83"));
    CHECK(chapter_for_id("SP83")->providers(1) == Levels({name + "_p", name + "_B"}));
    std::filesystem::remove_all(dir);
}

// The program describes the first chapters only. The folder of a later one is found by its own table, as the Vita does at its start.
TEST(me_campaign_a_later_chapter_on_the_card_is_found) {
    const auto card = std::filesystem::temp_directory_path() / "me_later_chapters_on_the_card";
    std::filesystem::remove_all(card);
    const auto root = card.string();
    const auto write = [&](const std::string& path, const std::string& all) {
        std::filesystem::create_directories((card / path).parent_path());
        std::ofstream(card / path, std::ios::binary) << all;
    };
    const auto found = [&] {
        std::string ids;
        for (const auto chapter : chapters_on_card(root)) ids += std::string(me_chapter_id(chapter)) + " ";
        return ids;
    };
    const auto refusal = [&](const std::string& id, const std::string& folder) -> std::string {
        bool table = false;
        try { describe_chapter((card / folder).string(), id, table); } catch (const std::runtime_error& e) { return e.what(); }
        return {};
    };
    CHECK(found() == std::string());
    write("sp01_z0/scene/Edge_p.vsc", "scene");
    write("sp01b/E0/scene/Escape_p.vsc", "scene");
    write("sp02/E0/scene/Stormdrain_p.vsc", "scene");
    CHECK(found() == std::string("SP01a SP01b SP02 "));

    // Chapter 9 alone after them: nothing in the program names it.
    CHECK(!chapter_for_id("SP09"));
    write("sp09/E0/scene/Scraper_p.vsc", "scene");
    CHECK(found() == std::string("SP01a SP01b SP02 "));  // without a table nobody can play it
    CHECK(refusal("SP09", "sp09") == std::string("no chapter.tsv describes SP09"));
    write("sp09/chapter.tsv", "chapter\tSP09\tScraper\tScraper_p\t1\nlevel\tScraper_A\t0\nlevel\tScraper_B\n"
                              "checkpoint\tScraper_Start\t0\t0\ndefault\tScraper_Start\ncompletion\ttdmainmenu\nlive\t0\tScraper_B\n");
    CHECK(found() == std::string("SP01a SP01b SP02 SP09 "));
    bool table = false;
    const auto& last = describe_chapter((card / "sp09").string(), "SP09", table);
    CHECK(table && &last == chapter_for_id("SP09") && last.persistent == "Scraper_p");
    CHECK_EQ(last.provider_count(), 2u);
    CHECK(found() == std::string("SP01a SP01b SP02 SP09 "));

    // A pack counts, and the switch for loose files hides it. Its table is read once the pack is mounted.
    write("sp07.mepak", "pack");
    CHECK(found() == std::string("SP01a SP01b SP02 SP07 SP09 "));
    write("loose_files.flag", "");
    CHECK(found() == std::string("SP01a SP01b SP02 SP09 "));
    // A folder with the table of another chapter is refused with a reason.
    write("sp07/chapter.tsv", "chapter\tSP87\tTest\tPort_p\t1\nlevel\tPort_A\t0\ncheckpoint\tStart\t0\t0\ndefault\tStart\nlive\t0\tPort_A\n");
    CHECK(refusal("SP07", "sp07") == std::string("no level set for the levels of SP07"));
    std::filesystem::remove_all(card);
}

// Kismet loads some levels together with those of a zone that no checkpoint names: the city behind a roof, an arena.
TEST(me_campaign_late_levels_follow_the_load_that_brings_a_zone) {
    std::istringstream table(
        "chapter\tSP79\tTest\tQuay_p\t3\nlevel\tQuay_Start\t0\nlevel\tQuay_Hall\t1\nlevel\tQuay_Hall_Art\t1\t2\n"
        "level\tQuay_Far\t2\nlevel\tQuay_City\nlevel\tQuay_Song\nlevel\tQuay_Other\n"
        "checkpoint\tStart\t0\t0\ncheckpoint\tHall\t1\t10\ncheckpoint\tFar\t2\t20\ndefault\tStart\n"
        "load\t7\tQuay_Hall\tQuay_Hall_Art\tQuay_City\nload\t8\tQuay_Song\nload\t9\tQuay_Far\tQuay_City\tQuay_Other\n"
        "volume\t3\tQuay_Hall\tQuay_Other\n");
    add_chapters(table);
    const auto* spec = chapter_for_id("SP79");
    CHECK(spec != nullptr);
    if (!spec) return;
    CHECK(late_levels(*spec, spec->zones.at(0)).empty());
    // Two of the three levels of the first load. Not the load of one level, not the volume, and in WorldInfo order.
    CHECK(late_levels(*spec, spec->zones.at(1)) == Levels{"Quay_City"});
    CHECK(scene_levels(*spec, spec->zones.at(1)) == Levels({"Quay_p", "Quay_Hall", "Quay_Hall_Art", "Quay_City"}));
    CHECK(late_levels(*spec, spec->zones.at(2)).empty());  // one of three is another room's load
    // The cook of the picture may open that set. It is no place to start from.
    CHECK(chapter_packages(scene_levels(*spec, spec->zones.at(1))).back() == "Quay_City");
    bool rejected = false;
    try { chapter_levels(scene_levels(*spec, spec->zones.at(1))); } catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
}

TEST(me_campaign_authored_sets_and_unloads) {
    auto verify = [](const char* id, size_t count, size_t groups, const std::vector<size_t>& sizes) {
        const auto& spec = *chapter_for_id(id);
        CHECK_EQ(spec.sublevels.size(), count);
        CHECK_EQ(spec.unload_groups.size(), groups);
        CHECK_EQ(spec.zones.size(), sizes.size());
        CHECK_EQ(std::set<std::string>(spec.sublevels.begin(), spec.sublevels.end()).size(), count);
        for (const auto& group : spec.unload_groups) {
            CHECK_EQ(std::set<std::string>(group.begin(), group.end()).size(), group.size());
            for (const auto& name : group) CHECK(spec.sublevel(name));
        }
        for (size_t i = 0; i < sizes.size(); ++i) {
            const auto& zone = spec.zones.at(i);
            CHECK_EQ(zone.size(), sizes[i]);
            CHECK_EQ(std::set<std::string>(zone.begin(), zone.end()).size(), zone.size());
            CHECK(zone.front() == spec.persistent);
            const auto packages = chapter_packages(zone);
            CHECK_EQ(packages.size(), 8 + spec.assets.size() + zone.size());
            CHECK(std::equal(spec.assets.begin(), spec.assets.end(), packages.begin() + 8));
            CHECK(std::equal(zone.rbegin(), zone.rend(), packages.rbegin()));
        }
    };
    verify("SP01a", 23, 2, {19, 17, 15});
    verify("SP01b", 57, 7, {15, 21, 18, 17, 18, 17, 18, 18, 16});
    verify("SP02", 68, 10, {16, 21, 17, 16, 13, 20, 21, 18, 23, 17, 16});
}

TEST(me_campaign_manifest_rejects_non_authored_sets) {
    std::istringstream wrong_case("Edge_p Edge_bac");
    bool rejected = false;
    try { sp01::parse_levels(wrong_case); } catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
    const auto& zone = chapter_for_map("Escape_p")->zones[0];
    auto read = [](const Levels& levels) {
        std::stringstream input;
        for (const auto& level : levels) input << level << "\r\n";
        return read_chapter_levels(input);
    };
    Levels reversed = zone;
    std::reverse(reversed.begin() + 1, reversed.end());
    CHECK(read(reversed) == zone);
    auto reject = [&](const Levels& levels) {
        bool rejected = false;
        try { read(levels); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    };
    reject({});
    reject({"Escape_p"});
    reject({"Cranes_p", "Cranes_bac"});
    std::swap(reversed.front(), reversed.back());
    reject(reversed);
    for (const char* bad : {"Escape_Unknown", "../Escape_Intro", "Escape_Intro\\file", "Escape_Intro.upk",
                            "Stormdrain_bac", "Escape_Off", "Escape_p", "escape_p", "FX_TextureGeneric",
                            "Escape_Intro", "eScApE_InTrO"}) {
        auto levels = zone;
        levels[1] = bad;
        reject(levels);
    }
}

TEST(me_campaign_retail_checkpoint_weights) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* edge = std::getenv("ME_SP01_STAGE");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !edge || !plain) {
        amrtest::skip("retail weights require ME_SP01_DATA, ME_SP01_STAGE and ME_CAMPAIGN_PLAIN");
        return;
    }
    for (auto id : {"SP01a", "SP01b", "SP02"}) {
        const auto& spec = *chapter_for_id(id);
        const auto& levels = spec.zones.front();
        MeRuntime rt;
        sp01::boot(rt, data, spec.id == "SP01a" ? std::string(edge) + "/plain" : plain, levels, "INT");
        World world(rt.linker, *rt.vm);
        std::string why;
        if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
        for (const auto& cp : spec.checkpoints) {
            auto* start = sp01::checkpoint(world, cp.name);
            CHECK(start && start->package == world.world_info()->package);
            const auto weight = apt::property(start, "CheckpointWeight").as<int32_t>(PropKind::Int, -1);
            CHECK_EQ(cp.order, weight);
        }
    }
}

TEST(me_campaign_checkpoint_progression_uses_retail_weights) {
    const auto& jack = *chapter_for_id("SP02");
    CHECK(jack.checkpoint("Gate_8")->can_follow(jack.checkpoint("Gate_7")));
    CHECK(jack.checkpoint("Gate1_cp5")->can_follow(jack.checkpoint("Gate1_cp4")));
    CHECK(jack.checkpoint("Gate_4")->can_follow(jack.checkpoint("Gate_6")));
    CHECK(!jack.checkpoint("Gate_6")->can_follow(jack.checkpoint("Gate_7")));
    const auto& edge = *chapter_for_id("SP01a");
    const auto* first = edge.checkpoint("SWAT_Response");
    const auto* second = edge.checkpoint("SWAT_Response2");
    CHECK(second->can_follow(first) && first->can_follow(second));
    const auto& flight = *chapter_for_id("SP01b");
    const auto* flyby = flight.checkpoint("ChaseFlyby");
    CHECK_EQ(flyby->order, 0);
    CHECK(!flyby->can_follow(flight.checkpoint("RPA_Lower")));
    CHECK(!flyby->can_follow(flight.checkpoint("Office")));
    CHECK(flight.checkpoint("RPA_Lower")->can_follow(flyby));
}

namespace {
namespace fs = std::filesystem;

// Cook against this exact core revision in a private scratch directory.
// The expanded PC package stage is read-only.
struct Scratch {
    fs::path root = fs::temp_directory_path() /
        ("me-campaign-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() {
        if (!fs::create_directory(root)) throw std::runtime_error("campaign scratch directory exists");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

using Receipts = std::map<std::string, LevelCollisionIdentity>;
void cook(Linker& lk, const Levels& levels, const fs::path& dir, Receipts* receipts = nullptr) {
    fs::create_directories(dir);
    LevelCollisionSourceHashes hashes;
    for (const auto& level : levels) {
        LevelCollisionIdentity id;
        std::string why;
        CollisionGeometry mesh, brushes;
        if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3) ||
            !mesh.cook_level_instanced((dir / (level + ".alc")).string(), lk, level, id.key, id.sources, &why) ||
            mesh.stats().bad_exports || mesh.stats().missing_meshes || !brushes.build_me_volumes(lk, level, &why))
            throw std::runtime_error(level + ": " + why);
        if (receipts) receipts->emplace(level, id);
        if (!brushes.triangle_count()) continue;
        me_volume_key(id.key);
        if (!brushes.save_level_instanced((dir / (level + ".volumes.alc")).string(), lk, id.key, id.sources, &why))
            throw std::runtime_error(level + ": " + why);
    }
}

Object* map_export(World& world, int id) {
    return world.linker().resolve(world.world_info()->package, id);
}

// Use the retail directory and real package linker, with injectable phase
// callbacks and no gameplay. The full Session exchange is exercised below.
enum class BatchCase { Slice, Room, Visit, Reads, Share, Wait, Resume, Reader, ReaderLate, ReaderAtOnce, Ahead, Code, CodeCold, Held, HeldCold, Stress, ReadFailure, Close, Flush, Mixed, MixedThrow, FinishThrow, ObserverThrow, Flags, Duplicate };

void batch_case(BatchCase mode, int binding_steps = 0) try {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("batch fixture requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    const bool duplicate = mode == BatchCase::Duplicate;
    const auto& levels = duplicate ? chapter_for_map("Stormdrain_p")->zones.at(3)
                                   : chapter_for_map("Escape_p")->zones.front();
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    World world(rt.linker, *rt.vm);
    std::string why;
    if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
    LevelStreamGate gate;
    struct CheckTeardown {
        LevelStreamGate& gate;
        ~CheckTeardown() { CHECK(gate.entries().empty()); }
    } teardown{gate};
    Streaming stream(rt.linker, *rt.vm, world);
    if (!stream.initialize(levels, &why)) throw std::runtime_error(why);
    stream.set_loader([&](const std::string& name, std::string* error) {
        return Package::load_file((fs::path(plain) / (name + ".upk")).string(), Package::Mode::kStream, error);
    });
    auto ignore = [](const Levels&) {};
    stream.set_arrival_hooks({ignore, ignore, ignore});
    if (duplicate) {
        auto rows = apt::property(map_export(world, 1136), "Levels");
        const auto requests = stream.stats().requests;
        const auto loads = stream.stats().loaded;
        Levels records;
        for (int i = 0; i < rows.array().num; ++i) {
            auto* descriptor = rows.element(i).field("Level").object();
            if (descriptor != map_export(world, 741)) continue;
            const auto* row = stream.descriptor_level(descriptor);
            CHECK(row && !row->loaded && row->name == "Stormdrain_bac");
            records.push_back(row->name);
            CHECK(stream.request(row->name, true));
        }
        CHECK_EQ(records.size(), 2);
        CHECK_EQ(stream.stats().requests, requests + 1);
        stream.flush_checkpoint();
        CHECK_EQ(stream.stats().loaded, loads + 1);
        CHECK(stream.all_visible(records));
        return;
    }

    const std::string first = "Escape_Off_Art", resident = "Escape_Off_Bac", last = "Escape_Off_LW";
    auto* descriptor = map_export(world, 1091);
    CHECK(stream.descriptor_level(descriptor) == stream.state().find(resident));
    CHECK(stream.level_visible(resident));
    if (binding_steps) {
        const bool late = binding_steps > 11;
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_slice_time(100000);
        const auto actors = world.actors();
        int frame = 0, first_bind = 0, steps = 0, finishes = 0;
        stream.set_arrival_hooks({
            [&](const Levels&) { CHECK(false); },
            [&](const Levels&) {
                CHECK_EQ(frame, first_bind + (late ? binding_steps : 11));
                ++finishes;
            },
            ignore,
            [&](const Levels&, uint64_t deadline) {
                if (!steps) first_bind = frame;
                CHECK(deadline != 0);
                CHECK_EQ(frame, first_bind + steps);
                CHECK(!stream.level_loaded(first) && !stream.level_visible(first));
                CHECK(world.actors() == actors && !finishes);
                ++steps;
                // Exhaust the last batch exactly when startup becomes eligible.
                if (late && steps == binding_steps - 1) stream.set_slice_units(1);
                if (late && steps == binding_steps) stream.set_slice_units(8192);
                return steps == binding_steps;
            }
        });
        CHECK(stream.request(first, true));
        while (!stream.level_visible(first) && frame < 200) stream.tick(++frame);
        CHECK(stream.level_visible(first) && stream.level_loaded(first));
        CHECK_EQ(steps, binding_steps);
        CHECK_EQ(finishes, 1);
        return;
    }
    if (mode == BatchCase::Room) {
        // Time in the model moves with the work alone, so its clock says what a tick did.
        auto model = std::make_shared<StreamModel>();
        for (const char* step : {"read_names", "shells", "outers", "paths", "imports", "classes", "fields",
                                 "layout", "gather"}) model->record_us[step] = 2;
        model->record_us["instantiate"] = 57;
        model->reader[first] = {};
        stream.simulate(model);
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_display_gate(gate);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        CHECK(stream.prepare_after(resident, first));
        int frame = 0;
        // The rule before this one gave 1 ms to a tick that had none.
        const bool fixed = std::getenv("ME_STREAM_FIXED") != nullptr;
        auto tick = [&](unsigned room, bool held = false, unsigned wanted = 0) {
            const auto before = model->now_us;
            if (fixed) stream.set_slice_time(std::max(room, 1000u));
            else stream.set_tick_end(uint64_t(before) + room, wanted);
            stream.tick(held ? frame : ++frame);
            return model->now_us - before;
        };
        double spent = 0;
        for (int i = 0; i < 200; ++i) spent += tick(0, false, 4000);  // nobody asked: no share
        CHECK(stream.preparing());
        CHECK_EQ(spent, 0.);
        CHECK_EQ(tick(900), 0.);
        const auto roomy = tick(3000);
        CHECK(roomy > 2900 && roomy < 3100);
        while (frame <= 1200) CHECK_EQ(tick(0), 0.);
        const auto late = tick(0);
        CHECK(late > 900 && late < 1100);
        // A level that the game asked for goes on in every tick. A world that waits gives all it has.
        CHECK(stream.request(first, true));
        const auto asked = tick(0);
        CHECK(asked > 900 && asked < 1100);
        const auto share = tick(0, false, 4000);
        CHECK(share > 3900 && share < 4100);
        const auto held = tick(0, true);
        CHECK(held > 10000 && held < 18200);
        CHECK(stream.release_request(first));
        tick(0);
        return;
    }
    if (mode == BatchCase::Visit) {
        // The transfer alone takes longer than the frame has. Three ticks of bind follow, one after the other.
        auto model = std::make_shared<StreamModel>();
        model->record_us["ready"] = 9;
        model->reader[first] = {};
        stream.simulate(model);
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_display_gate(gate);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        int frame = 0, transferred = 0, steps = 0, first_bind = 0, finished = 0;
        stream.set_arrival_hooks({ignore, [&](const Levels&) { finished = frame; }, ignore, [&](const Levels&, uint64_t) {
            if (!steps) first_bind = frame;
            CHECK_EQ(frame, first_bind + steps);
            CHECK(!stream.level_loaded(first) && !stream.level_visible(first));
            return ++steps == 3;
        }});
        CHECK(stream.request(first, true));
        while (!stream.level_visible(first) && frame < 400) {
            const auto objects = rt.linker.objects().size();
            stream.set_tick_end(uint64_t(model->now_us) + 1000, 1000);
            stream.tick(++frame);
            for (const auto& pair : gate.entries()) gate.display_ready(pair.first);
            if (!transferred && rt.linker.objects().size() > objects) transferred = frame;
        }
        std::printf("    transfer %d, bind %d in %d ticks, startup %d\n", transferred, first_bind, steps, finished);
        CHECK(stream.level_visible(first) && transferred);
        CHECK(first_bind <= transferred + 1);
        CHECK_EQ(steps, 3);
        CHECK_EQ(finished, transferred + 11);  // the next visit, as when the bind begins in the tick of the transfer
        return;
    }
    if (mode == BatchCase::Reads) {
        // The display reads during the first binding_steps ticks. A read of the game does a quarter of its work in each.
        auto model = std::make_shared<StreamModel>();
        for (const char* step : {"read_names", "shells", "outers", "paths", "imports"}) model->record_us[step] = 9;
        model->reader[first] = {20, 0, .25};
        stream.simulate(model);
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_display_gate(gate);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        CHECK(stream.request(first, true));
        const auto before = model->now_us;
        int frame = 0;
        while (model->now_us == before && frame < 100) {
            model->display_reads = frame < binding_steps;
            stream.set_slice_time(1000);
            stream.tick(++frame);
        }
        static int alone = 0;
        std::printf("    display reads for %d ticks: first record in tick %d\n", binding_steps, frame);
        if (!binding_steps) alone = frame;
        CHECK(alone > 20 && alone < 25);
        CHECK_EQ(frame, alone + binding_steps * 3 / 4);
        return;
    }
    if (mode == BatchCase::Share) {
        auto model = std::make_shared<StreamModel>();
        model->reader[first] = {};
        stream.simulate(model);
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_display_gate(gate);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        const auto time = [&](int frame, unsigned room) {
            stream.set_tick_end(uint64_t(model->now_us) + room, 10000);
            stream.tick(frame);
            return stream.slice_time();
        };
        CHECK_EQ(time(1, 8000), 8000u);  // nothing is asked for
        CHECK(stream.request(first, true));
        CHECK_EQ(time(2, 8000), 10000u);
        CHECK_EQ(time(3, 9500), 9500u);
        CHECK_EQ(time(4, 12000), 12000u);
        return;
    }
    if (mode == BatchCase::Reader || mode == BatchCase::ReaderLate || mode == BatchCase::ReaderAtOnce) {
        // Another thread has work between the bind of a level and its start.
        const bool at_once = mode == BatchCase::ReaderAtOnce, never = mode == BatchCase::ReaderLate;
        constexpr int visit = 11;
        constexpr unsigned kVisitUs = 200000;
        // The bind takes the whole time of its visit, or leaves some for the start.
        constexpr int kSteps = 3;  // the time of a tick ends the questions twice
        struct Arrival { std::string name; int needs; bool room; };
        for (const auto& [name, needs, room] : std::vector<Arrival>{{first, 3, false}, {last, visit, false},
                 {"Escape_Off_Aud", visit + 1, false}, {"Escape_Off_Lgts", visit + 7, false}, {"Escape_Off-R1_Aud", kSteps + 1, true}}) {
            if (never && name != first) break;
            stream.set_stock_kismet_actions(true);
            // No level is cut by its size, but for one that has no time limit: its bind ends a visit.
            const bool cut = at_once && name == last;
            stream.set_slice_units(cut ? 16 : 1u << 20);
            stream.set_slice_time(at_once ? 0 : room ? 60 * kVisitUs : kVisitUs);
            int frame = int(stream.stats().loaded) * 1000 + 1, bound = 0, started = 0, asks = 0;
            const auto wall = std::chrono::steady_clock::now();
            stream.set_arrival_hooks({
                [&](const Levels&) { bound = frame; },
                [&](const Levels&) { started = frame; },
                ignore,
                [&, room = room](const Levels&, uint64_t) {
                    bound = frame;
                    if (!room) std::this_thread::sleep_for(std::chrono::microseconds(kVisitUs));
                    return true;
                },
                [&, name = name](const Levels& batch, uint64_t deadline) {
                    CHECK(batch == Levels{name} && !started);
                    CHECK_EQ(deadline == 0, at_once);
                    ++asks;
                    CHECK_EQ(frame, at_once ? bound : bound + asks);  // the bind has used the time of its tick
                    return at_once || asks == kSteps;
                },
                [&, needs = needs](bool wait) {
                    CHECK(!started);
                    CHECK_EQ(asks, at_once ? 1 : kSteps);
                    CHECK_EQ(wait, at_once);
                    return !never && !at_once && frame >= bound + needs;
                }
            });
            CHECK(stream.request(name, true));
            while (!stream.level_visible(name) && std::chrono::steady_clock::now() - wall < std::chrono::seconds(6)) {
                stream.tick(++frame);
                if (never) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(stream.level_visible(name));
            const auto waited = std::chrono::steady_clock::now() - wall;
            // The visit that would have started it waits, and the next ticks go on with it.
            if (at_once) CHECK_EQ(started, bound + (cut ? visit : 0));
            else if (never) CHECK(waited > std::chrono::seconds(2) && waited < std::chrono::seconds(4));
            else CHECK_EQ(started, bound + (room ? needs : std::max(needs, visit)));
            CHECK(stream.release_request(name));
            for (int i = 0; i < 60 && stream.level_loaded(name); ++i) stream.tick(++frame);
        }
        return;
    }
    if (mode == BatchCase::Resume) {
        auto model = std::make_shared<StreamModel>();
        model->record_us["collision"] = 20000;  // no room left for startup in this visit
        stream.simulate(model);
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        CHECK(stream.prepare_after(resident, first, true, Streaming::Ahead::Resume));
        int frame = 0, bound = 0, starts = 0;
        stream.set_arrival_hooks({[&](const Levels&) { bound = frame; },
                                  [&](const Levels&) { ++starts; }, ignore});
        auto step = [&] {
            stream.set_tick_end(uint64_t(model->now_us) + 11069);
            stream.tick(++frame);
        };
        while (!stream.prepared() && frame < 500) step();
        CHECK(stream.prepared());
        CHECK(stream.request(first, true));
        while (!bound && frame < 600) step();
        CHECK(bound && !starts && !stream.level_visible(first));
        while (!stream.level_visible(first) && frame < 700) step();
        CHECK_EQ(starts, 1);
        CHECK_EQ(frame, bound + 1);
        return;
    }
    if (mode == BatchCase::Wait) {
        auto model = std::make_shared<StreamModel>();
        for (const char* step : {"read_names", "shells", "outers", "paths", "imports", "classes", "fields",
                                 "layout", "instantiate", "gather"}) model->record_us[step] = 9000;
        model->reader[first] = {};
        stream.simulate(model);
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_display_gate(gate);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        int frame = 0;
        auto tick = [&](unsigned budget) {
            stream.set_slice_time(budget);
            stream.tick(++frame);
            return stream.slice_time();
        };
        stream.set_wait_rise(Streaming::kWaitMostUs);
        CHECK(stream.prepare_after(resident, first));
        for (int i = 0; i < 100; ++i) CHECK_EQ(tick(1000), 1000u);  // nobody waits
        CHECK(stream.preparing());
        CHECK(stream.request(first, true));
        for (int waited = 1; waited <= 600; ++waited) CHECK_EQ(tick(1000), std::min(8000u, 1000u * (1 + waited / 60)));
        CHECK_EQ(tick(12000), 12000u);  // the frame has more
        stream.set_wait_rise(0);
        CHECK_EQ(tick(1000), 1000u);
        CHECK(stream.release_request(first));
        tick(1000);
        return;
    }
    if (mode == BatchCase::Ahead || mode == BatchCase::Held || mode == BatchCase::HeldCold) {
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(512);
        stream.set_display_gate(gate);
        stream.set_package_files({{first, (fs::path(plain) / (first + ".upk")).string()}});
        const auto initial_slots = rt.linker.objects();
        const auto initial_actors = world.actors();
        const auto requests = stream.stats().requests;
        const auto revision = rt.linker.binding_revision();
        auto isolated = [&] {
            CHECK(stream.arrivals_idle() && gate.entries().empty());
            CHECK(stream.stats().requests == requests);
            CHECK(!stream.state().find(first)->pending);
            CHECK(!stream.level_loaded(first) && !stream.level_visible(first));
            CHECK(rt.linker.binding_revision() == revision);
            CHECK(rt.linker.objects() == initial_slots);
            CHECK(world.actors() == initial_actors);
        };
        CHECK(!stream.prepare_after("missing", first));
        if (mode == BatchCase::HeldCold) {
            CHECK(stream.request(first, true));
            stream.tick(1);
            stream.tick(1);
            CHECK(!gate.entries().empty() && !gate.entries().begin()->second.game_ready);
            return;
        }
        CHECK(stream.prepare_after(resident, first, mode == BatchCase::Held));
        CHECK(!stream.prepare_after(resident, first));
        stream.tick(2);
        CHECK(stream.preparing());
        isolated();
        stream.settle_for_restore();
        CHECK(!stream.preparing());
        isolated();
        int frame = 2;
        auto wait_ready = [&] {
            for (int i = 0; i < 2500 && !stream.prepared(); ++i) {
                stream.tick(++frame);
                if (i % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        };
        wait_ready();
        CHECK(stream.prepared());
        isolated();
        stream.settle_for_restore();
        CHECK(!stream.preparing());
        isolated();
        wait_ready();
        CHECK(stream.prepared());
        isolated();
        CHECK(stream.request(first, true));
        stream.tick(++frame);
        CHECK(!stream.preparing() && !gate.entries().empty());
        if (mode == BatchCase::Held && !gate.entries().empty()) {
            // The first normal tick accounted for the request. Repeating
            // this world frame means a flush. No record debt may remain.
            CHECK(!gate.entries().begin()->second.game_ready);
            stream.tick(frame);
            CHECK(gate.entries().begin()->second.game_ready);
        }
        CHECK(!stream.level_visible(first) && !stream.level_loaded(first));
        CHECK(rt.linker.objects() == initial_slots);
        for (const auto& pair : gate.entries()) gate.display_ready(pair.first);
        for (int i = 0; i < 500 && !stream.level_visible(first); ++i) stream.tick(++frame);
        CHECK(stream.level_visible(first));
        CHECK(stream.stats().requests == requests + 1);
        CHECK(rt.linker.objects().size() > initial_slots.size());
        return;
    }
    if (mode == BatchCase::Code || mode == BatchCase::CodeCold) {
        // Scripts name objects by slot. A departure between the preparation
        // and the demand changes the slots that the level gets.
        const std::string code = "Escape_Plaza_Spt";
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(8192);
        stream.set_display_gate(gate);
        std::map<std::string, std::string> files;
        for (const auto& name : {code, first}) files[name] = (fs::path(plain) / (name + ".upk")).string();
        stream.set_package_files(files);
        int frame = 0;
        const auto until = [&](auto done) {
            for (int i = 0; i < 4000 && !done(); ++i) {
                stream.tick(++frame);
                for (const auto& pair : gate.entries()) gate.display_ready(pair.first);
                if (i % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            CHECK(done());
        };
        const auto show = [&](const std::string& name) {
            CHECK(stream.request(name, true));
            until([&] { return stream.level_visible(name); });
        };
        static std::vector<std::string> cold;
        uint32_t slot = 0;
        const auto operands = [&] {
            std::vector<std::string> rows;
            for (Object* o : rt.linker.objects()) {
                if (!o || !o->package || o->package->name() != code) continue;
                if (o->kind != ObjKind::Class && o->kind != ObjKind::State && o->kind != ObjKind::Function &&
                    o->kind != ObjKind::ScriptStruct) continue;
                slot = o->id;
                ScriptVisitor visitor;
                visitor.on_object_ref = [&](int32_t at, uint32_t id) {
                    const auto* target = rt.linker.object(id);
                    rows.push_back(o->path() + " " + std::to_string(at) + " " + (target ? target->path() : "none"));
                };
                CHECK(walk_script(*static_cast<Struct*>(o), visitor, &why));
            }
            std::sort(rows.begin(), rows.end());
            return rows;
        };
        if (mode == BatchCase::CodeCold) {
            show(code);
            cold = operands();
            CHECK(!cold.empty());
            return;
        }
        show(first);
        CHECK(stream.prepare_after(resident, code));
        until([&] { return stream.prepared(); });
        const auto planned = rt.linker.objects().size();
        CHECK(stream.release_request(first));
        until([&] { return !stream.level_loaded(first); });
        CHECK(stream.prepared());
        show(code);
        const auto rows = operands();
        CHECK(rows == cold);
        CHECK(slot && slot < planned);  // in the slots of the level that left
        CHECK(stream.stats().failed == 0);
        for (const auto& line : stream.activation_report()) CHECK(line.find(" discard=") == std::string::npos);
        std::printf("    %zu operands\n", rows.size());
        return;
    }
    if (mode == BatchCase::Stress) {
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(4096);
        stream.set_display_gate(gate);
        Levels names{first, "Escape_Off_Aud", "Escape_Off_Lgts"};
        std::map<std::string, std::string> files;
        for (const auto& name : names)
            files[name] = (fs::path(plain) / (name + ".upk")).string();
        stream.set_package_files(files);
        unsigned seed = 0xb716ad;
        auto next = [&] { return seed = seed * 1664525u + 1013904223u; };
        auto shuffle = [&] {
            for (size_t i = names.size(); i > 1; --i) std::swap(names[i - 1], names[next() % i]);
        };
        int frame = 0;
        auto step = [&] {
            stream.tick(++frame);
            for (const auto& pair : gate.entries())
                if (next() % 3) gate.display_ready(pair.first);
        };
        const auto initial = rt.linker.packages().size();
        const auto actors = world.actors().size();
        MemoryReport previous;
        for (int pass = 0; pass < 3; ++pass) {
            shuffle();
            for (const auto& name : names) {
                CHECK(stream.request(name, true));
                for (int i = 0; i < 500 && !stream.level_visible(name); ++i) step();
                CHECK(stream.level_visible(name));
            }
            shuffle();
            for (const auto& name : names) {
                CHECK(stream.release_request(name));
                for (int i = 0; i < 20 && stream.level_loaded(name); ++i) step();
                CHECK(!stream.level_loaded(name));
            }
            CHECK_EQ(rt.linker.packages().size(), initial);
            CHECK_EQ(world.actors().size(), actors);
            CHECK(stream.arrivals_idle() && gate.entries().empty() && !stream.stats().failed);
            const auto report = rt.linker.memory_report();
            std::printf("    pass %d linker=%llu objects=%zu paths=%zu names=%zu\n", pass + 1,
                        (unsigned long long)report.accounted(), report.object_count, report.path_entries, report.names);
            if (pass) {
                CHECK_EQ(report.object_count, previous.object_count);
                CHECK_EQ(report.path_entries, previous.path_entries);
                CHECK_EQ(report.property_values, previous.property_values);
                CHECK_EQ(report.value_storage, previous.value_storage);
            }
            previous = report;
        }
        return;
    }
    if (mode == BatchCase::ReadFailure || mode == BatchCase::Close) {
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(32);
        stream.set_display_gate(gate);
        const auto disk = fs::path(plain) / (first + ".upk");
        stream.set_package_files({{first, mode == BatchCase::Close ? disk.string() : disk.string() + ".missing"}});
        CHECK(stream.request(first, true));
        stream.tick(1);
        CHECK(!gate.entries().empty() && !stream.arrivals_idle());
        if (mode == BatchCase::Close) return; // destroy with worker outstanding
        bool rejected = false;
        try { stream.tick(2); }
        catch (const std::runtime_error& e) { rejected = std::string(e.what()).find(first) != std::string::npos; }
        CHECK(rejected && stream.aborted() && stream.stats().failed == 1);
        CHECK(!stream.level_loaded(first) && !stream.state().find(first)->pending);
        CHECK(gate.entries().empty());
        return;
    }
    if (mode == BatchCase::Slice) {
        stream.set_stock_kismet_actions(true);
        stream.set_slice_units(211);
        stream.set_display_gate(gate);
        const auto initial_slots = rt.linker.objects();
        const auto initial_packages = rt.linker.packages().size();
        const auto initial_actors = world.actors();
        const auto revision = rt.linker.binding_revision();
        const auto path = first + ".TheWorld.PersistentLevel";
        const auto* original = rt.linker.find(path);
        int frame = 0, prepares = 0, finishes = 0;
        stream.set_arrival_hooks({
            [&](const Levels&) { ++prepares; },
            [&](const Levels&) { ++finishes; },
            ignore
        });
        auto private_state = [&] {
            CHECK_EQ(rt.linker.packages().size(), initial_packages);
            CHECK_EQ(rt.linker.binding_revision(), revision);
            CHECK(rt.linker.find(path) == original);
            CHECK(rt.linker.objects() == initial_slots);
            CHECK(world.actors() == initial_actors);
            CHECK(!stream.level_loaded(first) && !stream.level_visible(first));
            CHECK(stream.navigation(first).expired());
            CHECK(!prepares && !finishes);
        };
        // A cap larger than the entire package cannot override a short deadline.
        stream.set_slice_units(1u << 20);
        stream.set_slice_time(1);
        CHECK(stream.request(first, true));
        stream.tick(++frame);
        private_state();
        CHECK(!gate.entries().empty() && !gate.entries().begin()->second.game_ready);
        CHECK_EQ(stream.slice_units(), 1u << 20);
        CHECK(stream.release_request(first));
        stream.tick(++frame);
        CHECK(gate.entries().empty());
        // A new visit can finish a phase even when the last record used
        // all its time. Drain the private passes without opening the gate.
        CHECK(stream.request(first, true));
        bool ready = false;
        for (int attempt = 0; attempt < 32768 && !ready; ++attempt) {
            stream.tick(++frame);
            if (gate.entries().empty()) throw std::runtime_error("missing level ticket");
            ready = gate.entries().begin()->second.game_ready;
        }
        CHECK(ready);
        private_state();
        CHECK(stream.release_request(first));
        stream.tick(++frame);
        CHECK(gate.entries().empty());
        stream.set_slice_units(211);
        stream.set_slice_time(0);
        // Restart independently at every private pass, including the wait
        // after game readiness. No worker timing is required in this fixture.
        for (const char* phase : {"read_names", "shells", "outers", "paths", "imports", "classes",
                                  "fields", "layout", "instantiate", "gather", "ready", "publish"}) {
            CHECK(stream.request(first, true));
            const bool publish = std::string(phase) == "publish";
            bool seen = false;
            for (int attempt = 0; attempt < 400; ++attempt) {
                stream.tick(++frame);
                if (gate.entries().empty()) throw std::runtime_error("missing level ticket");
                const auto& entry = gate.entries().begin()->second;
                if (entry.game_ready) {
                    seen = publish || std::string(phase) == "ready";
                    break;
                }
                const auto lines = stream.activation_report();
                if (std::any_of(lines.rbegin(), lines.rend(), [&](const auto& line) {
                        return line.find("stream slice f" + std::to_string(frame) + " " + first + " " +
                                         phase + " ") == 0;
                    })) { seen = true; break; }
            }
            if (!seen) throw std::runtime_error(std::string("missing step ") + phase);
            private_state();
            const auto ticket = gate.entries().begin()->first;
            CHECK(stream.owns_display_ticket(ticket));
            const auto ahead = gate.request(last);
            CHECK(!stream.owns_display_ticket(ahead));
            CHECK(gate.cancel(ahead));
            if (publish) {
                CHECK(gate.display_ready(ticket));
                for (int i = 0; i < 400 && !stream.level_visible(first); ++i) stream.tick(++frame);
                CHECK(stream.level_visible(first) && gate.entries().at(ticket).published);
                CHECK(stream.owns_display_ticket(ticket));
                CHECK_EQ(prepares, 1);
                CHECK_EQ(finishes, 1);
                CHECK(rt.linker.find(path) != original);
                CHECK(stream.release_request(first));
                CHECK(stream.request(first, false));
                for (int i = 0; i < 15 && stream.level_visible(first); ++i) stream.tick(++frame);
                CHECK(!stream.level_visible(first) && stream.level_loaded(first));
                CHECK(stream.owns_display_ticket(ticket) && gate.entries().at(ticket).published);
                CHECK(stream.release_request(first));
                for (int i = 0; i < 15 && stream.level_loaded(first); ++i) stream.tick(++frame);
                CHECK(!stream.level_loaded(first));
                CHECK(gate.entries().empty());
            } else {
                CHECK(stream.release_request(first));
                stream.tick(++frame);
                CHECK(gate.entries().empty());
                CHECK(!gate.display_ready(ticket));
                private_state();
            }
            CHECK(!stream.owns_display_ticket(ticket));
        }
        CHECK(stream.arrivals_idle());
        // A release can also arrive after the gate admitted the graph. The
        // old display ticket must not briefly become visible on that path.
        bool flashed = false;
        stream.set_event_sink([&](const StreamingEvent& e) { flashed |= e.package == first && e.visible; });
        CHECK(stream.request(first, true));
        stream.tick(++frame);
        const auto next = gate.entries().begin()->first;
        CHECK(gate.display_ready(next));
        for (int i = 0; i < 400 && !gate.entries().at(next).published; ++i) stream.tick(++frame);
        CHECK(gate.entries().at(next).published && !stream.level_visible(first));
        CHECK(stream.release_request(first));
        for (int i = 0; i < 500 && !gate.entries().empty(); ++i) stream.tick(++frame);
        CHECK(!flashed && !stream.level_loaded(first) && gate.entries().empty());
        CHECK(stream.arrivals_idle());
        return;
    }
    if (mode == BatchCase::Flags) {
        stream.enable_package_worker(plain, "");
        stream.set_deferred(true);
        CHECK(stream.request(first, true));
        const int frames = stream_load_frames(fs::file_size(fs::path(plain) / (first + ".upk")));
        CHECK(frames > 2);
        stream.tick(1);
        CHECK(stream.state().find(first)->pending);
        CHECK(stream.release_request(resident));
        for (int i = 2; i <= frames; ++i) {
            if (i == frames) CHECK(stream.request(resident, true));
            stream.tick(i);
            CHECK(world.get_bool(descriptor, "bShouldBeLoaded") == (i == frames));
            CHECK(world.get_bool(descriptor, "bShouldBeVisible") == (i == frames));
            CHECK(stream.level_visible(resident));
            CHECK(stream.level_loaded(first) == (i == frames));
        }
        int samples = 0;
        for (const auto& line : stream.activation_report()) {
            if (line.find("async activation sample frame ") != 0) continue;
            ++samples;
            if (samples == frames) CHECK(line.find("work 1") != std::string::npos);
        }
        CHECK_EQ(samples, frames);
        CHECK(stream.arrivals_idle());
        return;
    }

    const bool mixed = mode == BatchCase::Mixed || mode == BatchCase::MixedThrow;
    const bool reject_finish = mode == BatchCase::FinishThrow || mode == BatchCase::MixedThrow;
    if (mixed) {
        CHECK(stream.release_request(resident));
        CHECK(stream.request(resident, false));
        stream.tick(0); // hidden but resident, later show between load segments
        CHECK(!stream.level_visible(resident) && stream.level_loaded(resident));
    }
    const auto actors = world.actors().size();
    Levels events;
    bool discarded = false;
    auto check_future = [&] {
        CHECK(stream.level_visible(resident) == !mixed);
        CHECK(!stream.state().find(last)->pending);
        CHECK(!stream.level_loaded(last));
    };
    stream.set_arrival_hooks({
        [&](const Levels& batch) {
            CHECK_EQ(batch.size(), 1);
            if (batch.front() == first) {
                check_future();
                // This row is outside the current ticket set. Its release
                // must never invalidate the first segment.
                CHECK(stream.release_request(last));
            }
        },
        [&](const Levels& batch) {
            if (batch.front() != first) return;
            check_future();
            if (reject_finish) throw std::runtime_error("finish rejected");
        },
        [&](const Levels&) { discarded = true; }
    });
    stream.set_event_sink([&](const StreamingEvent& e) {
        events.push_back(e.package + (e.loaded ? (e.visible ? "+" : "-") : "x"));
        if (e.package != first) return;
        check_future();
        stream.flush_checkpoint();
        CHECK(stream.request(last, true));
        CHECK(stream.release_request(last));
        if (mode == BatchCase::ObserverThrow) throw std::runtime_error("observer rejected");
    });
    stream.set_deferred(!mixed);
    CHECK(stream.request(first, true));
    if (!mixed) {
        stream.tick(1);
        CHECK(stream.state().find(first)->pending);
        CHECK(stream.release_request(resident));
    } else CHECK(stream.request(resident, true));
    CHECK(stream.request(last, true));
    bool rejected = false;
    try {
        if (mixed) stream.tick(2);
        else stream.flush_checkpoint();
    } catch (const std::runtime_error& e) {
        rejected = true;
        CHECK(std::string(e.what()) == (reject_finish ? "finish rejected" : "observer rejected"));
    }
    CHECK(stream.arrivals_idle());
    for (const auto& row : stream.state().levels()) CHECK(!row.pending);
    const auto* level = rt.linker.find(first + ".TheWorld.PersistentLevel");
    CHECK(level && level->package);
    if (level && level->package) {
        const auto memory = level->package->memory();
        // release_bytes keeps capacity for the empty block pointer vector.
        // Check actual payload storage and the backing file independently.
        CHECK_EQ(memory.bodies + memory.image + memory.blob + memory.scratch, 0);
        uint8_t byte = 0;
        CHECK(!level->package->read_range(0, &byte, 1));
    }
    if (reject_finish || mode == BatchCase::ObserverThrow) {
        CHECK(rejected && stream.aborted());
        check_future();
        CHECK(discarded == reject_finish);
        CHECK(stream.level_loaded(first) == !discarded);
        CHECK_EQ(events.size(), discarded ? 0 : 1);
        if (discarded) CHECK_EQ(world.actors().size(), actors);
        try { stream.flush_checkpoint(); CHECK(false); } catch (const std::runtime_error&) {}
        CHECK(stream.arrivals_idle());
        return;
    }
    CHECK(!rejected && !discarded);
    const Levels expected = mixed ? Levels{first + "+", resident + "+", last + "+"}
                                  : Levels{first + "+", resident + "-", resident + "x", last + "+"};
    CHECK(events == expected);
    CHECK(stream.level_visible(last) && !stream.state().wants_loaded(last));
    stream.tick(3);
    CHECK(!stream.level_loaded(last));
} catch (const std::exception& e) {
    std::printf("    batch fixture failed: %s\n", e.what());
    CHECK(false);
}

enum class Exchange { Fast, Deferred, Flush, Cancel, CancelLinked, BadImage, ExistingCollision };

void exchange(Exchange mode, int hz) try {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("live Flight requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    const auto& chapter = *chapter_for_map("Escape_p");
    const auto& start = chapter.zones.front();
    const auto& office = chapter.zones.at(2);
    const auto& departing = chapter.unload_groups.at(2);
    Scratch scratch;
    fs::create_directory(scratch.root / "plain");
    Levels arriving;
    for (const auto& name : office) {
        if (std::find(start.begin(), start.end(), name) != start.end()) continue;
        arriving.push_back(name);
        const auto file = name + ".upk";
        fs::copy_file(fs::path(plain) / file, scratch.root / "plain" / file);
    }
    CHECK_EQ(arriving.size(), 11);
    CHECK_EQ(departing.size(), 7);
    Receipts cold;
    for (const auto* zone : {&start, &office}) {
        MeRuntime cooker;
        sp01::boot(cooker, data, plain, *zone, "INT");
        World world(cooker.linker, *cooker.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(*zone, &why)) throw std::runtime_error(why);
        prepare_collision_cook(world);
        if (zone == &start) cook(cooker.linker, start, scratch.root / "zone0");
        else cook(cooker.linker, arriving, scratch.root / "zone2", &cold);
    }
    if (mode == Exchange::BadImage)
        fs::copy_file(scratch.root / "zone2/Escape_Off.alc", scratch.root / "zone2/Escape_Off_Spt.alc",
                      fs::copy_options::overwrite_existing);

    MeRuntime rt;
    sp01::boot(rt, data, plain, start, "INT");
    sp01::Session session(rt);
    session.prepare(start, scratch.root.string());
    auto& w = session.scene.world;
    auto& stream = *session.streaming;
    auto* alias = map_export(w, 1132);
    auto* canonical = map_export(w, 1133);
    CHECK(alias && canonical && alias != canonical);
    CHECK(apt::property(map_export(w, 1446), "Levels").element(8).field("Level").object() == alias);
    CHECK(stream.descriptor_level(alias) == stream.state().find("Escape_R1_LW"));
    CHECK(stream.descriptor_level(alias) == stream.descriptor_level(canonical));
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    CHECK(session.active_checkpoint() == "Start");
    PadSample pad;
    pad.dt = 1.f / hz;
    CHECK(session.tick(pad));
    int loads = 0, finished = 0;
    session.set_action_observer([&](Object* op, int pin) {
        if (op == map_export(w, 1443) && pin == 0) ++loads;
        if (op == map_export(w, 1424)) ++finished;
    });
    const auto requests = stream.stats().requests;
    CHECK(w.kismet()->activate_input(map_export(w, 1442), 1));
    for (int i = 0; i < 16 && !loads; ++i) CHECK(session.tick(pad));
    CHECK_EQ(loads, 1);
    CHECK_EQ(stream.stats().requests, requests + 11); // twelve pins, one resident
    for (const auto& name : departing) {
        CHECK(!stream.level_loaded(name));
        CHECK(!session.scene.collision.level(name));
        CHECK(!session.scene.volumes.level(name));
    }
    CHECK_EQ(session.scene.collision.size(), 8);
    CHECK(stream.level_loaded("Escape_Intro-Off_Aud") && stream.level_loaded("Escape_Off_Bac"));
    const auto events = session.changes.size();
    const auto actors = w.actors().size();
    const auto loaded = stream.stats().loaded;
    if (mode == Exchange::ExistingCollision) {
        const auto& name = arriving.at(2);
        auto image = std::make_unique<CollisionGeometry>();
        auto* existing = image.get();
        CHECK(session.scene.collision.adopt(name, std::move(image)));
        try {
            stream.flush_checkpoint();
            CHECK(false);
        } catch (const std::runtime_error& e) {
            CHECK(std::string(e.what()) == "unexpected story arrival " + name);
        }
        CHECK(stream.aborted() && stream.arrivals_idle());
        CHECK(session.scene.collision.level(name) == existing);
        CHECK_EQ(session.changes.size(), events);
        CHECK_EQ(w.actors().size(), actors);
        return;
    }
    stream.set_deferred(mode != Exchange::Fast);
    auto unpublished = [&] {
        CHECK_EQ(session.changes.size(), events);
        CHECK_EQ(stream.stats().loaded, loaded);
        CHECK_EQ(session.scene.collision.size(), 8);
        CHECK_EQ(stream.loaded_levels().size(), 8);
        CHECK_EQ(w.actors().size(), actors);
        CHECK(!finished);
        for (const auto& name : arriving)
            CHECK(!stream.level_loaded(name) && !session.scene.collision.level(name));
    };
    bool linked = false, discarded = false;
    if (mode == Exchange::CancelLinked) {
        stream.set_arrival_hooks({
            [&](const Levels& batch) {
                CHECK(batch == arriving);
                CHECK(rt.linker.find("Escape_Off_CS.TheWorld.PersistentLevel"));
                CHECK(rt.linker.find("Escape_Off_Spt.TheWorld.PersistentLevel"));
                linked = true;
                stream.flush_checkpoint(); // nested controller flush cannot commit us
                unpublished();
                CHECK(stream.release_request("Escape_Off_CS"));
                CHECK(stream.request("Escape_Off_CS", true));
            },
            [](const Levels&) { CHECK(false); },
            [&](const Levels&) { discarded = true; }
        });
    }
    bool rejected = false;
    try {
        if (mode == Exchange::Flush) stream.flush_checkpoint(); // no preceding tick
        else stream.tick(w.frame());
        if (stream.deferred() && mode != Exchange::Flush) {
            unpublished();
            if (mode == Exchange::Cancel) {
                CHECK(stream.release_request("Escape_Off_Spt"));
                CHECK(stream.request("Escape_Off_Spt", true)); // stale even after re-request
            }
            if (mode == Exchange::Deferred) {
                for (int i = 0; i < 250 && !stream.level_loaded("Escape_Off"); ++i) {
                    unpublished();
                    stream.tick(w.frame() + i + 1);
                }
            } else stream.flush_checkpoint();
        }
    } catch (const std::runtime_error& e) {
        std::printf("    exchange rejected: %s\n", e.what());
        rejected = true;
        if (mode == Exchange::BadImage) CHECK(std::string(e.what()).find("Escape_Off_Spt.alc") != std::string::npos);
        else if (mode == Exchange::Cancel || mode == Exchange::CancelLinked)
            CHECK(std::string(e.what()).find("stale") != std::string::npos);
        else throw;
    }
    if (mode == Exchange::Cancel || mode == Exchange::CancelLinked || mode == Exchange::BadImage) {
        if (mode == Exchange::CancelLinked) CHECK(linked && discarded);
        CHECK(rejected && stream.aborted() && !session.tick(pad));
        unpublished();
        return;
    }
    CHECK_EQ(session.changes.size(), events + arriving.size());
    CHECK_EQ(stream.stats().loaded, loaded + 11);
    CHECK_EQ(session.scene.collision.size(), 19);
    CHECK_EQ(stream.loaded_levels().size(), 19);
    CHECK_EQ(session.scene.volumes.size(), 0);
    CHECK(stream.level_visible("Escape_Intro-Off_Aud"));
    for (const auto& name : office) {
        CHECK(session.scene.collision.level(name));
        if (name != chapter.persistent) CHECK(stream.level_visible(name));
    }
    for (size_t i = 0; i < arriving.size(); ++i) {
        const auto& event = session.changes.at(events + i);
        CHECK(event.package == arriving[i] && event.loaded && event.visible);
        CHECK_EQ(event.frame, session.changes.at(events).frame);
        CHECK_EQ(event.actors, w.actors().size());
    }
    LevelCollisionSourceHashes hashes;
    for (auto name : {"Escape_Off_CS", "Escape_Off"}) {
        LevelCollisionIdentity live;
        std::string why;
        CHECK(level_collision_identity(rt.linker, name, "", &live, &why, &hashes, 3));
        CHECK(live.key == cold.at(name).key && live.sources == cold.at(name).sources);
        CHECK(std::count(live.sources.begin(), live.sources.end(), "Escape_Off_Spt") == 0);
    }
    int rigs = 0;
    auto* skeletal = rt.linker.find_class("Engine.SkeletalMeshActorMAT");
    for (auto* actor : w.actors()) {
        if (!actor || !actor->package || actor->package->name() != "Escape_Off_CS" ||
            !actor->is_a(skeletal) || w.kismet()->matinee()->bind_anim_controls(actor).empty()) continue;
        auto* mesh = w.get_object(actor, "SkeletalMeshComponent");
        CHECK(rt.vm->me_state->matinee_cast->find(mesh));
        ++rigs;
    }
    CHECK(rigs > 0);
    CHECK_EQ(std::set<Object*>(w.actors().begin(), w.actors().end()).size(), w.actors().size());
    const auto before_ticks = w.local_player()->ticks();
    for (int i = 0; i < 60; ++i) CHECK(session.tick(pad));
    CHECK_EQ(w.local_player()->ticks(), before_ticks + 60);
    CHECK_EQ(finished, 1);
    CHECK(w.event_errors().empty() && rt.vm->missing_natives().empty());
    CHECK(!stream.stats().failed && !stream.stats().tags_failed);
    std::printf("    live Office %d Hz ticks=60 maps=%zu rigs=%d errors=%zu missing=%zu\n",
                hz, session.scene.collision.size(), rigs, w.event_errors().size(), rt.vm->missing_natives().size());
} catch (const std::exception& e) {
    std::printf("    live exchange failed: %s\n", e.what());
    CHECK(false);
}

Object* flight_export(Linker& lk, const std::string& name, int id) {
    for (const auto& pkg : lk.packages())
        if (pkg->name() == name) return lk.resolve(pkg.get(), id);
    throw std::runtime_error("missing package " + name);
}

void ride(sp01::Session& session, const GameStartup& game, PadSample pad, int hz) {
    auto& w = session.scene.world;
    auto& stream = *session.streaming;
    auto* pawn = game.pawn;
    auto bridge = [&](int id) { return flight_export(w.linker(), "Escape_Intro-Off_Spt", id); };
    auto* lift = bridge(1094);
    auto* button = bridge(2922);
    auto* join = bridge(2715);
    auto* play = bridge(2703);
    auto* open = bridge(2693);
    auto* enter = bridge(2718);
    CHECK(session.active_checkpoint() == "Start");
    for (int i = 0; i < 40 * hz && session.active_checkpoint() == "Start"; ++i)
        CHECK(session.tick(pad));
    CHECK(session.active_checkpoint() == "after_intro_flight");
    // Position at the interior button. UseRelease drives the retail move
    // and both branches of the elevator graph from here.
    auto loc = w.get_vec(button, "Location");
    const auto floor = w.get_vec(lift, "Location");
    loc.y += 50;
    loc.z = floor.z + 93.2f;
    w.set_vec(pawn, "Location", loc);
    w.set_rot(pawn, "Rotation", {0, -16384, 0});
    w.set_rot(game.player_controller, "Rotation", w.get_rot(pawn, "Rotation"));
    const auto requests = stream.stats().requests;
    const auto loaded = stream.stats().loaded;
    const auto events = session.changes.size();
    int drops = 0, loads = 0, joins = 0, opens = 0, exits = 0, started = -1, joined = -1;
    session.set_action_observer([&](Object* node, int pin) {
        amrtest::trace_action(w, node, pin);
        if (node == map_export(w, 1442) && pin == 1) ++drops;
        if (node == map_export(w, 1443) && pin == 0) ++loads;
        if (node == join && ++joins == 2) joined = w.frame();
        if (node == open) { CHECK_EQ(joins, 2); ++opens; }
        if (node == enter && pin == 1) ++exits;
    });
    if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("button f%d\n", w.frame());
    pad.buttons = MeCross;
    CHECK(session.tick(pad));
    pad.buttons = 0;
    CHECK(session.tick(pad));
    CHECK_EQ(w.get_byte(pawn, "MovementState"), 39);
    auto* move = apt::property(pawn, "Moves").element(39).object();
    CHECK(w.get_object(move, "CurrentTrigger") == button && w.get_object(move, "CurrentEvent") == bridge(2730));
    for (int i = 0; i < 12 * hz && !exits; ++i) {
        CHECK(session.tick(pad));
        if (!w.get_bool(play, "bIsPlaying")) continue;
        if (started < 0) started = w.frame();
        CHECK(w.get_object(pawn, "Base") == lift && w.get_bool(pawn, "bLockBase"));
        CHECK_NEAR(w.get_vec(pawn, "Location").z - w.get_vec(lift, "Location").z, 93.2f, .05f);
    }
    CHECK_EQ(drops, 1);
    CHECK_EQ(loads, 1);
    CHECK_EQ(joins, 2);
    CHECK_EQ(opens, 1);
    CHECK_EQ(exits, 1);
    std::printf("    lift hz=%d started=%d joined=%d maps=%zu\n", hz, started, joined, stream.loaded_levels().size());
    // The second input waits for both the five-second ride and streaming.
    // The serial descriptor visits alone can exceed the ride at 30 Hz.
    if (stream.sliced()) {
        CHECK(started >= 0 && float(joined - started) / hz >= 4.8f);
    } else {
        CHECK(started >= 0 && std::abs(float(joined - started) / hz - 5.f) < .2f);
    }
    CHECK_NEAR(w.get_vec(lift, "Location").z - floor.z, 1680.f, .02f);
    CHECK(!w.get_bool(pawn, "bLockBase") && w.get_bool(pawn, "bAllowMoveChange"));
    CHECK(session.active_checkpoint() == "Office");
    CHECK_EQ(stream.stats().requests, requests + 11);
    CHECK_EQ(stream.stats().loaded, loaded + 11);
    CHECK_EQ(stream.loaded_levels().size(), 19);
    CHECK_EQ(session.scene.collision.size(), 19);
    CHECK(stream.level_visible("Escape_Intro-Off_Aud"));
    CHECK_EQ(std::count_if(session.changes.begin() + events, session.changes.end(),
                           [](const auto& e) { return !e.loaded; }), 7);
    const auto ticks = w.local_player()->ticks();
    for (int i = 0; i < 60; ++i) {
        CHECK(session.tick(pad));
        const auto pos = w.get_vec(pawn, "Location");
        const auto hit = session.scene.collision.trace(pos, {pos.x, pos.y, pos.z - 140}, {30, 30, 0});
        CHECK(hit.actor == lift && hit.normal.z > .99f && w.get_byte(pawn, "Physics") == PHYS_Walking);
    }
    CHECK_EQ(w.local_player()->ticks(), ticks + 60);
    CHECK_EQ(joins, 2);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    session.set_action_observer({});
}

// Cold cooks provide the expected source sets for each live arrival,
// including the original Office images reused on reverse Continue.
void traverse(int hz, bool cold) try {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("Flight traversal requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    const auto& chapter = *chapter_for_map("Escape_p");
    const auto& initial = chapter.zones.at(cold ? 3 : 0);
    const auto& office = chapter.zones.at(2);
    const auto& after = chapter.zones.at(4);
    Scratch scratch;
    fs::create_directory(scratch.root / "plain");
    Receipts receipts;
    auto stage = [&](const Levels& zone, const Levels& rows, bool boot = false) {
        MeRuntime cooker;
        sp01::boot(cooker, data, plain, zone, "INT");
        World world(cooker.linker, *cooker.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(zone, &why)) throw std::runtime_error(why);
        prepare_collision_cook(world);
        if (boot) return cook(cooker.linker, rows, scratch.root / "zone0");
        cook(cooker.linker, rows, scratch.root / "zone2", &receipts);
        for (const auto& name : rows) {
            const auto file = name + ".upk";
            fs::copy_file(fs::path(plain) / file, scratch.root / "plain" / file);
        }
    };
    stage(initial, initial, true);
    auto delta = [](const Levels& to, const Levels& from) {
        Levels rows;
        for (const auto& name : to)
            if (std::find(from.begin(), from.end(), name) == from.end()) rows.push_back(name);
        return rows;
    };
    auto returning = delta(office, after);
    if (!cold)
        for (const auto& name : delta(office, initial))
            if (std::find(returning.begin(), returning.end(), name) == returning.end()) returning.push_back(name);
    stage(office, returning);
    if (!cold) stage(chapter.zones.at(3), {"Escape_Off-R1_Spt"});
    stage(after, delta(after, chapter.zones.at(3)));
    MeRuntime rt;
    sp01::boot(rt, data, plain, initial, "INT");
    sp01::Session session(rt);
    session.prepare(initial, scratch.root.string());
    auto& w = session.scene.world;
    auto& stream = *session.streaming;
    auto& lk = rt.linker;
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    PadSample pad;
    pad.dt = 1.f / hz;
    auto verify = [&](const std::string& name) {
        LevelCollisionProviders providers;
        for (size_t i = 0; i < lk.packages().size(); ++i)
            if (lk.package_has_fields(i) && !lk.package_detached(lk.packages()[i]->name()))
                providers.push_back(lk.packages()[i]->name());
        LevelCollisionIdentity live;
        std::string why;
        if (!level_collision_identity(lk, name, "", &live, &why, nullptr, 3, false, &providers))
            throw std::runtime_error(why);
        CHECK(live.key == receipts.at(name).key && live.sources == receipts.at(name).sources);
    };
    if (!cold) {
        ride(session, game, pad, hz);
        verify("Escape_Off_Spt");
        // Exercise the post-film exchange without requiring Office combat.
        CHECK(w.kismet()->send_remote(names().make("Office_Checkpoint_Event"), game.pawn));
        for (int i = 0; i < (stream.sliced() ? 200 : 30) && !stream.level_visible("Escape_Off-R1_Spt"); ++i) CHECK(session.tick(pad));
    } else CHECK(session.tick(pad));
    CHECK(session.active_checkpoint() == "Office_AfterCS");
    CHECK(stream.level_visible("Escape_Off-R1_Spt"));
    CHECK_EQ(stream.loaded_levels().size(), cold ? 17 : 19);
    const std::string name = "Escape_Off_Spt";
    auto* field = flight_export(lk, name, 1);
    CHECK(field && field->is_field());
    int unloads = 0, loads = 0, finished = 0;
    session.set_action_observer([&](Object* op, int pin) {
        if (op == map_export(w, 1440) && pin == 1) ++unloads;
        if (op == map_export(w, 1441) && pin == 0) ++loads;
        if (op == map_export(w, 1429)) ++finished;
    });
    const auto events = session.changes.size();
    // Place Faith at the next checkpoint and dispatch the #2210 touch.
    // Both the checkpoint and #1440 must come from the persistent graph.
    w.set_vec(game.pawn, "Location", w.get_vec(map_export(w, 2068), "Location"));
    w.kismet()->notify_touch(map_export(w, 2210), game.pawn, true);
    for (int i = 0; i < (stream.sliced() ? 900 : 30) && !finished; ++i) CHECK(session.tick(pad));
    session.set_action_observer({});
    CHECK_EQ(unloads, 1);
    CHECK_EQ(loads, 1);
    CHECK_EQ(finished, 1);
    CHECK(session.active_checkpoint() == "After_Office");
    CHECK(lk.package_detached(name) && !stream.level_loaded(name));
    CHECK(!session.scene.collision.level(name) && !session.scene.volumes.level(name));
    CHECK(flight_export(lk, name, 1) == field && !flight_export(lk, name, 11083));
    Levels drops;
    for (size_t i = events; i < session.changes.size(); ++i)
        if (!session.changes[i].loaded) drops.push_back(session.changes[i].package);
    CHECK_EQ(drops.size(), cold ? 6 : 8);
    Levels ordered;
    const auto& group = chapter.unload_groups.at(1);
    for (const auto& level : chapter.sublevels)
        if (std::find(group.begin(), group.end(), level) != group.end() &&
            (!cold || std::find(initial.begin(), initial.end(), level) != initial.end()))
            ordered.push_back(level);
    CHECK(drops == ordered);
    CHECK_EQ(stream.loaded_levels().size(), 18);
    CHECK_EQ(session.scene.collision.size(), after.size());
    for (const auto& level : after) CHECK(session.scene.collision.level(level));
    verify("Escape_R1_Spt");
    amrtest::trace_arrivals(session);
    std::string why;
    if (!session.resume_checkpoint("Office", why)) throw std::runtime_error(why);
    CHECK(session.active_checkpoint() == "Office");
    CHECK(!lk.package_detached(name) && lk.package_detached("Escape_R1_Spt"));
    CHECK(flight_export(lk, name, 1) == field && flight_export(lk, name, 11083));
    CHECK_EQ(stream.loaded_levels().size(), office.size());
    for (const auto& level : office) CHECK(session.scene.collision.level(level));
    verify(name);
    auto* listener = flight_export(lk, name, 11083);
    const auto& events_after = w.kismet()->events();
    CHECK_EQ(std::count(events_after.begin(), events_after.end(), listener), 1);
    for (int i = 0; i < 60; ++i) CHECK(session.tick(pad));
    CHECK_EQ(std::set<Object*>(w.actors().begin(), w.actors().end()).size(), w.actors().size());
    CHECK(w.event_errors().empty() && rt.vm->missing_natives().empty());
    CHECK(!stream.stats().failed && !stream.stats().tags_failed);
    std::printf("    Flight %d Hz cold=%d departures=%zu reverse=%zu errors=%zu missing=%zu\n",
                hz, int(cold), drops.size(), stream.loaded_levels().size(), w.event_errors().size(),
                rt.vm->missing_natives().size());
} catch (const std::exception& e) {
    std::printf("    Flight traversal failed: %s\n", e.what());
    CHECK(false);
}

enum class Restore { Cold, Resume, Hidden, Blocked };

void live(const char* map, const char* point, int hz, int ticks, Restore mode = Restore::Cold) try {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("%s/%s requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN", map, point);
        return;
    }
    const auto& chapter = *chapter_for_map(map);
    const bool resume = mode != Restore::Cold;
    const auto& target = chapter.zones.at(chapter.checkpoint(point)->zone);
    const auto& levels = resume ? chapter.zones.front() : target;
    Scratch scratch;
    auto prepare = [&](const Levels& zone, const Levels& arriving, const char* directory) {
        MeRuntime cooker;
        sp01::boot(cooker, data, plain, zone, "INT");
        World world(cooker.linker, *cooker.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(zone, &why)) throw std::runtime_error(why);
        prepare_collision_cook(world);
        cook(cooker.linker, arriving, scratch.root / directory);
    };
    prepare(levels, levels, "zone0");
    if (resume && levels != target && mode != Restore::Blocked) {
        Levels arriving;
        fs::create_directory(scratch.root / "plain");
        for (const auto& name : target) {
            if (std::find(levels.begin(), levels.end(), name) != levels.end()) continue;
            arriving.push_back(name);
            const auto file = name + ".upk";
            fs::copy_file(fs::path(plain) / file, scratch.root / "plain" / file);
        }
        prepare(target, arriving, "zone2");
    }
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    sp01::Session session(rt);
    session.prepare(levels, scratch.root.string());
    auto& w = session.scene.world;
    const auto boot_actors = w.actors().size();
    for (const auto& cp : chapter.checkpoints) {
        auto* start = sp01::checkpoint(w, cp.name);
        CHECK(start && sp01::restore_levels(w, start) == chapter.zones[cp.zone]);
    }
    CHECK_EQ(session.scene.collision.size(), levels.size());
    CHECK(collision_world() == &session.scene.collision);
    for (const auto& level : levels)
        CHECK(bool(session.scene.volumes.level(level)) ==
              (std::find(chapter.volume_levels.begin(), chapter.volume_levels.end(), level) != chapter.volume_levels.end()));
    int tick = 0;
    bool leaked_start = false;
    bool office_1404 = false, office_1384 = false;
    const bool trace = std::getenv("ME_CAMPAIGN_TRACE") != nullptr;
    w.kismet()->set_trace(trace);
    session.set_action_observer([&](Object* op, int pin) {
        if (!op || !op->package || !op->cls) return;
        if (resume && chapter.id == "SP01b") {
            const auto& package = op->package->name();
            const int id = op->export_index + 1;
            // Start activates #137 on input 0. A touch at RPA_Lower
            // legitimately fires input 1 on tick 2.
            if ((package == "Escape_p" && (id == 1394 || id == 1475 || id == 1389)) ||
                (package == "Escape_LookAt" && id == 137 && (tick == 1 || pin == 0)) ||
                (package == "Escape_Intro_Spt" && (id == 1979 || id == 1981))) leaked_start = true;
            if (tick == 1 && package == "Escape_p") {
                office_1404 |= id == 1404;
                office_1384 |= id == 1384;
            }
        }
        if (trace || op->cls->name == names().make("SeqAct_TdCrowdSpawner") ||
            op->cls->name == names().make("SeqAct_ChangeCollision"))
            std::printf("campaign tick=%d %s#%d %s pin=%d\n", tick, op->package->name().c_str(),
                        op->export_index + 1, op->cls->path().c_str(), pin);
    });
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    CHECK(game.pawn && game.player_start == sp01::checkpoint(w, resume ? chapter.default_checkpoint : point));
    std::string error;
    CHECK(session.advance_to_playable_start(error));
    if (mode == Restore::Hidden) {
        auto& stream = *session.streaming;
        auto rows = apt::property(map_export(w, 1136), "Levels");
        int duplicates = 0;
        const auto requests = stream.stats().requests;
        Levels records;
        for (int i = 0; i < rows.array().num; ++i) {
            auto* descriptor = rows.element(i).field("Level").object();
            if (descriptor != map_export(w, 741)) continue;
            ++duplicates;
            auto* row = stream.descriptor_level(descriptor);
            CHECK(row && row->name == "Stormdrain_bac");
            records.push_back(row->name);
            CHECK(stream.request(row->name, true));
        }
        CHECK_EQ(duplicates, 2);
        CHECK_EQ(stream.stats().requests, requests); // already resident
        CHECK(stream.all_visible(records));
    }
    CHECK(!session.resume_checkpoint("not_a_checkpoint", error));
    if (mode == Restore::Blocked) {
        auto& stream = *session.streaming;
        auto& lk = rt.linker;
        const std::string name = "Stormdrain_All_SPT";
        auto* defaults = lk.find_class("Engine.Pawn")->cdo;
        Object* pinned = nullptr;
        for (auto* actor : w.actors())
            if (actor && actor->package && actor->package->name() == name) { pinned = actor; break; }
        if (!pinned) throw std::runtime_error("missing Canals actor");
        CHECK(stream.preflight_unload(name, error));
        auto* owner = w.get_object(defaults, "Owner");
        w.set_object(defaults, "Owner", pinned);
        const auto revision = lk.binding_revision();
        const auto actors = w.actors();
        const auto changes = session.changes.size();
        const auto loaded = stream.loaded_levels();
        CHECK(!session.resume_checkpoint(point, error));
        CHECK(error.find("unsafe metadata reference") != std::string::npos);
        CHECK(error.find(pinned->path()) != std::string::npos);
        CHECK_EQ(lk.binding_revision(), revision);
        CHECK(w.actors() == actors && !lk.package_detached(name));
        CHECK_EQ(session.changes.size(), changes);
        CHECK(stream.loaded_levels() == loaded && !stream.aborted());
        CHECK(stream.state().plan().empty());
        for (const auto& level : loaded) {
            CHECK(session.scene.collision.level(level));
            if (level != chapter.persistent) CHECK(stream.level_visible(level));
        }
        // The live planner must also reject the entire plan, including
        // earlier ordinary siblings, before any hide/drop is published.
        for (const auto& level : levels)
            if (std::find(target.begin(), target.end(), level) == target.end())
                CHECK(stream.release_request(level));
        CHECK(!stream.state().plan().empty());
        stream.tick(w.frame());
        CHECK_EQ(lk.binding_revision(), revision);
        CHECK(w.actors() == actors && !lk.package_detached(name));
        CHECK_EQ(session.changes.size(), changes);
        CHECK(stream.loaded_levels() == loaded && !stream.aborted());
        for (const auto& level : loaded)
            if (level != chapter.persistent) CHECK(stream.level_visible(level));
        w.set_object(defaults, "Owner", owner);
        std::printf("    refused restore: %s\n", error.c_str());
        CHECK(error.find("unload") != std::string::npos && error.find("Stormdrain_All_SPT") != std::string::npos);
        CHECK(session.active_checkpoint() == "Canals");
        CHECK(!session.streaming->level_loaded("Stormdrain_Std"));
        return;
    }
    if (mode == Restore::Hidden) {
        const std::vector<CheckpointLevelState> rows{{"Stormdrain_bac", true, false}};
        session.streaming->begin_checkpoint_restore(rows, {}, levels);
        session.streaming->tick(0);
        session.streaming->end_checkpoint_restore(rows);
        CHECK(session.streaming->level_loaded("Stormdrain_bac"));
        CHECK(!session.streaming->level_visible("Stormdrain_bac"));
    }
    if (resume) {
        std::string why;
        if (!session.resume_checkpoint(NameTable::lower(point), why)) throw std::runtime_error(why);
        if (levels != target) CHECK(!session.changes.empty());
        if (chapter.id == "SP02" && target != levels) {
            CHECK(rt.linker.package_detached("Stormdrain_All_SPT"));
            CHECK(!session.streaming->level_loaded("Stormdrain_All_SPT"));
            CHECK(!session.scene.collision.level("Stormdrain_All_SPT"));
            CHECK(!session.scene.volumes.level("Stormdrain_All_SPT"));
            for (const auto& level : target)
                if (level != chapter.persistent) CHECK(session.streaming->level_visible(level));
        }
        if (mode == Restore::Hidden) CHECK(session.streaming->level_visible("Stormdrain_bac"));
        if (chapter.id == "SP01b" && target != levels) CHECK_EQ(session.scene.volumes.size(), 0);
        CHECK_EQ(session.scene.collision.size(), target.size());
        for (const auto& level : target) CHECK(session.scene.collision.level(level));
    }
    CHECK(session.active_checkpoint() == point);
    PadSample pad;
    pad.dt = 1.f / hz;
    PlayerCameraPOV view;
    auto* cls = rt.linker.find_class("TdGame.TdPlayerPawn");
    const auto spawn = w.get_vec(sp01::checkpoint(w, point), "Location");
    bool locked = false;
    float max_distance = 0.f;
    while (tick < ticks) {
        ++tick;
        std::string why;
        const bool ok = session.tick(pad);
        if (!session.player_view(view, why) || !ok) {
            for (const auto& e : w.event_errors()) std::printf("event %s\n", e.first.c_str());
            for (const auto& n : rt.vm->missing_natives()) std::printf("missing %s\n", n.c_str());
            throw std::runtime_error(std::string(point) + " tick " + std::to_string(tick) + ": " + why);
        }
        auto* pawn = w.get_object(game.player_controller, "Pawn");
        CHECK(w.is_live(pawn) && pawn->is_a(cls));
        if (resume && chapter.id == "SP01b" && target == levels) {
            locked |= w.get_byte(game.player_controller, "bIgnoreMoveInput") != 0 ||
                      w.get_byte(game.player_controller, "bIgnoreLookInput") != 0 ||
                      w.get_bool(game.player_controller, "bCinematicMode") || w.get_object(pawn, "BaseSkelComponent");
            auto pos = w.get_vec(pawn, "Location");
            max_distance = std::max(max_distance, std::hypot(pos.x - spawn.x, pos.y - spawn.y, pos.z - spawn.z));
        }
        CHECK(std::isfinite(view.fov) && view.fov > 0 && std::isfinite(view.location.x) &&
              std::isfinite(view.location.y) && std::isfinite(view.location.z));
    }
    CHECK_EQ(w.local_player()->ticks(), ticks);
    if (resume) {
        CHECK(!leaked_start);
        if (chapter.id == "SP01b" && target != levels) CHECK(office_1404 && office_1384);
        if (chapter.id == "SP01b" && target == levels) CHECK(!locked && max_distance < 100.f);
        CHECK(session.active_checkpoint() == point);
        for (const auto& line : w.kismet()->log()) CHECK(line.find("IntroCS") == std::string::npos);
    }
    CHECK(w.event_errors().empty() && rt.vm->missing_natives().empty());
    CHECK(!session.streaming->stats().failed && !session.streaming->stats().tags_failed);
    std::printf("%s/%s resume=%d hz=%d ticks=%d boot_actors=%zu collision=%zu fov=%.2f "
                "activations=%d errors=%zu missing=%zu\n",
                map, point, int(resume), hz, ticks, boot_actors, session.scene.collision.size(), view.fov,
                int(w.kismet()->activations()), w.event_errors().size(), rt.vm->missing_natives().size());
    // Kismet can stop an action without raising a VM error. Report those
    // separately, before injecting the completion action.
    if (trace) {
        w.kismet()->print_summary();
        for (const auto& line : w.kismet()->trace_lines())
            std::printf("frame=%d %s\n", line.first, line.second.c_str());
    } else {
        for (const auto& line : w.kismet()->log())
            if (line.find("Kismet ") == 0 || line.find("Matinee: ") == 0) std::printf("%s\n", line.c_str());
    }
    CHECK(!session.level_completed());
    for (auto* op : rt.linker.objects()) {
        if (!op || op->package != w.world_info()->package || !op->cls ||
            op->cls->name != names().make("SeqAct_TdLevelCompleted")) continue;
        // Subway, Factory and Scraper hold it in a sublevel. At 30 Hz this one passes for the action of a sublevel.
        auto* const home = op->package;
        if (hz == 30)
            for (auto* other : rt.linker.objects())
                if (other && other->package && other->package != home && other->package->name() == levels.back()) op->package = other->package;
        CHECK((op->package == home) == (hz != 30));
        CHECK(w.kismet()->activate_input(op, 0));
        op->package = home;
        break;
    }
    CHECK(session.level_completed() == &chapter.completion);
    CHECK(w.event_errors().empty() && rt.vm->missing_natives().empty());
} catch (const std::exception& e) {
    std::printf("    %s/%s at %d Hz failed: %s\n", map, point, hz, e.what());
    CHECK(false);
}
}  // namespace

TEST(me_campaign_traverse_30) { traverse(30, false); }
TEST(me_campaign_traverse_60) { traverse(60, false); }
TEST(me_campaign_traverse_cold_e3) { traverse(60, true); }
TEST(me_campaign_flight_start_30) { live("Escape_p", "Start", 30, 120); }
TEST(me_campaign_exchange_fast_30) { exchange(Exchange::Fast, 30); }
TEST(me_campaign_exchange_deferred_60) { exchange(Exchange::Deferred, 60); }
TEST(me_campaign_exchange_flush) { exchange(Exchange::Flush, 30); }
TEST(me_campaign_exchange_cancel) { exchange(Exchange::Cancel, 30); }
TEST(me_campaign_exchange_cancel_linked) { exchange(Exchange::CancelLinked, 60); }
TEST(me_campaign_exchange_bad_image) { exchange(Exchange::BadImage, 60); }
TEST(me_campaign_exchange_existing_collision) { exchange(Exchange::ExistingCollision, 30); }
TEST(me_campaign_slice_keeps_binding_private) { batch_case(BatchCase::Slice, 4); }
TEST(me_campaign_slice_keeps_startup_eligible_after_long_bind) { batch_case(BatchCase::Slice, 12); }
TEST(me_campaign_preparation_waits_for_a_tick_with_room) { batch_case(BatchCase::Room); }
TEST(me_campaign_bind_begins_in_the_visit_of_the_transfer) { batch_case(BatchCase::Visit); }
TEST(me_campaign_model_read_waits_for_the_display_reader) {
    batch_case(BatchCase::Reads);
    batch_case(BatchCase::Reads, 8);
}
TEST(me_campaign_requested_level_stays_in_a_room_that_nearly_holds_its_time) { batch_case(BatchCase::Share); }
TEST(me_campaign_prepared_visit_resumes_after_collision) { batch_case(BatchCase::Resume); }
TEST(me_campaign_budget_rises_while_the_game_waits) { batch_case(BatchCase::Wait); }
TEST(me_campaign_start_waits_for_the_reader_between_visits) { batch_case(BatchCase::Reader); }
TEST(me_campaign_start_goes_on_without_a_late_reader) { batch_case(BatchCase::ReaderLate); }
TEST(me_campaign_start_in_one_step_waits_in_the_tick) { batch_case(BatchCase::ReaderAtOnce); }
TEST(me_campaign_arena_refreshes_the_prepared_script_before_its_turn) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !plain || !table || !fs::exists(fs::path(plain) / "Factory_Arena_Spt.upk")) {
        amrtest::skip("requires ME_STORY_TABLE, ME_SP01_DATA and ME_CAMPAIGN_PLAIN with Factory");
        return;
    }
    std::ifstream rows(table);
    add_chapters(rows);
    const auto* chapter = chapter_for_map("Factory_p");
    CHECK(chapter != nullptr);
    if (!chapter) return;
    const auto& levels = chapter->zones.at(4);
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    World world(rt.linker, *rt.vm);
    std::string why;
    if (!world.adopt_levels(levels, &why)) throw std::runtime_error(why);
    Streaming stream(rt.linker, *rt.vm, world);
    if (!stream.initialize(levels, &why)) throw std::runtime_error(why);
    stream.set_stock_kismet_actions(true);
    stream.set_slice_units(8192);
    auto ignore = [](const Levels&) {};
    stream.set_arrival_hooks({ignore, ignore, ignore});
    auto model = std::make_shared<StreamModel>();
    model->record_us["paths"] = 8.21;
    stream.simulate(model);
    const std::string arena = "Factory_Arena", script = "Factory_Arena_Spt";
    stream.set_package_files({{arena, (fs::path(plain) / (arena + ".upk")).string()},
                              {script, (fs::path(plain) / (script + ".upk")).string()}});
    CHECK(stream.prepare_after("Factory_Arena_Slc", arena, true));
    CHECK(stream.prepare_after("Factory_Arena_Slc", script, true, Streaming::Ahead::Refresh));
    int frame = 0;
    auto step = [&] {
        stream.set_tick_end(uint64_t(model->now_us) + 11069);
        stream.tick(++frame);
    };
    while (!stream.prepared() && frame < 500) step();
    CHECK(stream.prepared());
    CHECK(stream.request(arena, true));
    CHECK(stream.request(script, true));
    // The arena supplies A_VO_SP06_2. Start rebinding the script while the arena is
    // still starting, without making the script visible or reading its package again.
    bool refreshed = false;
    while (!stream.level_visible(script) && frame < 1000) {
        step();
        if (!stream.level_visible(arena) && stream.preparing() && !stream.prepared()) refreshed = true;
        if (!stream.level_visible(arena)) CHECK(!stream.level_visible(script));
    }
    CHECK(stream.level_visible(script));
    CHECK(refreshed);
    const auto report = stream.activation_report();
    CHECK(std::any_of(report.begin(), report.end(), [&](const std::string& line) {
        return line.find(" " + script + " admitted") != std::string::npos;
    }));
}

TEST(me_campaign_private_preparation) { batch_case(BatchCase::Ahead); }
TEST(me_campaign_prepared_code_gets_its_final_slots) {
    batch_case(BatchCase::CodeCold);
    batch_case(BatchCase::Code);
}
TEST(me_campaign_held_flush_uses_prepared_level_immediately) {
    batch_case(BatchCase::HeldCold);
    batch_case(BatchCase::Held);
}
TEST(me_campaign_slice_random_order) { batch_case(BatchCase::Stress); }
TEST(me_campaign_slice_failed_read) { batch_case(BatchCase::ReadFailure); }
TEST(me_campaign_slice_close_while_reading) { batch_case(BatchCase::Close); }
TEST(me_campaign_slice_private_until_display) { batch_case(BatchCase::Slice); }
TEST(me_campaign_batch_flush_queued) { batch_case(BatchCase::Flush); }
TEST(me_campaign_batch_mixed_callbacks) { batch_case(BatchCase::Mixed); }
TEST(me_campaign_batch_mixed_throw) { batch_case(BatchCase::MixedThrow); }
TEST(me_campaign_batch_finish_throw) { batch_case(BatchCase::FinishThrow); }
TEST(me_campaign_batch_observer_throw) { batch_case(BatchCase::ObserverThrow); }
TEST(me_campaign_batch_deferred_flags) { batch_case(BatchCase::Flags); }
TEST(me_campaign_batch_unloaded_duplicate) { batch_case(BatchCase::Duplicate); }
TEST(me_campaign_flight_start_60) { live("Escape_p", "Start", 60, 120); }
TEST(me_campaign_flight_office) { live("Escape_p", "Office", 60, 60); }
TEST(me_campaign_resume_office) { live("Escape_p", "Office", 60, 60, Restore::Resume); }
TEST(me_campaign_resume_rpa_lower) { live("Escape_p", "RPA_Lower", 60, 60, Restore::Resume); }
TEST(me_campaign_resume_hidden_level) { live("Stormdrain_p", "Canals_checkpoint_1", 60, 60, Restore::Hidden); }
// The same level, asked for in play as she walks on from the container hall. The request of the map (#1126) also names
// Stormdrain_StdP_Bac, which stands in no zone and has no walls in this harness.
TEST(me_campaign_walk_to_gate) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain || !fs::exists(fs::path(plain) / "Stormdrain_StdP_Spt.upk")) {
        amrtest::skip("needs ME_SP01_DATA and ME_CAMPAIGN_PLAIN with Stormdrain");
        return;
    }
    const auto& chapter = *chapter_for_map("Stormdrain_p");
    const auto &from = chapter.zones.at(2), &to = chapter.zones.at(3);
    Scratch scratch;
    fs::create_directory(scratch.root / "plain");
    Levels arriving;
    for (const auto& name : to) {
        if (std::find(from.begin(), from.end(), name) != from.end()) continue;
        arriving.push_back(name);
        const auto file = name + ".upk";
        fs::copy_file(fs::path(plain) / file, scratch.root / "plain" / file);
    }
    for (const auto* zone : {&from, &to}) {
        MeRuntime cooker;
        sp01::boot(cooker, data, plain, *zone, "INT");
        World world(cooker.linker, *cooker.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(*zone, &why)) throw std::runtime_error(why);
        prepare_collision_cook(world);
        cook(cooker.linker, zone == &from ? from : arriving, scratch.root / (zone == &from ? "zone0" : "zone2"));
    }
    MeRuntime rt;
    sp01::boot(rt, data, plain, from, "INT");
    sp01::Session session(rt);
    session.prepare(from, scratch.root.string());
    auto& w = session.scene.world;
    auto& stream = *session.streaming;
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    PadSample pad;
    pad.dt = 1.f / 30;
    for (int i = 0; i < 10; ++i) CHECK(session.tick(pad));
    for (const auto& name : arriving) CHECK(stream.request(name, true));
    auto there = [&] {
        return std::all_of(arriving.begin(), arriving.end(), [&](const std::string& name) { return stream.level_visible(name); });
    };
    int waited = 0;
    for (; waited < 900 && !there(); ++waited) CHECK(session.tick(pad));
    CHECK(there());
    int rigs = 0;
    const auto* cast = rt.vm->me_state->matinee_cast;
    for (const auto& target : w.kismet()->matinee()->skeletal_targets("Stormdrain_StdP_Spt")) {
        auto* component = apt::property(target.actor, "SkeletalMeshComponent").object();
        auto* mesh = me_cast_mesh(component);
        if (!mesh || !mesh->package || mesh->package->name() == "Stormdrain_StdP_Spt") continue;
        CHECK(cast->find(component) && !cast->find(component)->local_pose().empty());
        ++rigs;
    }
    CHECK(rigs > 1);
    for (int i = 0; i < 60; ++i) CHECK(session.tick(pad));
    std::printf("    %zu levels came after %d ticks, %d rigs on a shared mesh\n", arriving.size(), waited, rigs);
}

// Two Matinee rigs of this level share a mesh of a startup package. Once that package is closed, the answer must not
// depend on who asked before: another rig, or an animation tree that has decoded the mesh.
TEST(me_matinee_shares_a_mesh_of_a_closed_package) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Stormdrain_StdP_Spt";
    if (!data || !plain || !fs::exists(fs::path(plain) / (name + ".upk"))) {
        amrtest::skip("needs ME_SP01_DATA and ME_CAMPAIGN_PLAIN with Stormdrain");
        return;
    }
    const auto& levels = chapter_for_map("Stormdrain_p")->zones.at(3);
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    World w(rt.linker, *rt.vm);
    instance_me_meshes(w);
    register_kismet_natives(*rt.vm, w);
    std::string why;
    CHECK(w.adopt_levels(levels, &why));
    struct Rig { Object *component, *mesh; std::vector<BoneXform> pose; };
    std::vector<Rig> rigs;
    auto ask = [&](const char* when, bool first) {
        MeMatineeCast cast;
        std::string error;
        const bool ready = cast.prepare_level(w, name, error);
        if (!ready) std::printf("    %s: %s\n", when, error.c_str());
        CHECK(ready);
        if (first)
            for (const auto& target : w.kismet()->matinee()->skeletal_targets(name)) {
                auto* component = apt::property(target.actor, "SkeletalMeshComponent").object();
                auto* mesh = me_cast_mesh(component);
                const auto* rig = cast.find(component);
                if (rig && mesh->package->name() != name) rigs.push_back({component, mesh, rig->local_pose()});
            }
        else for (const auto& known : rigs) {
            const auto* rig = cast.find(known.component);
            CHECK(rig && rig->local_pose().size() == known.pose.size() &&
                  !std::memcmp(rig->local_pose().data(), known.pose.data(), known.pose.size() * sizeof(BoneXform)));
        }
    };
    ask("open", true);
    CHECK(rigs.size() > 1);
    std::vector<Object*> meshes;
    for (const auto& rig : rigs) {
        CHECK(!rig.pose.empty());
        if (std::find(meshes.begin(), meshes.end(), rig.mesh) == meshes.end()) meshes.push_back(rig.mesh);
    }
    CHECK(meshes.size() < rigs.size());
    animtree_retain_native_assets(rt.linker, meshes, "test", true);
    for (auto* mesh : meshes) const_cast<Package*>(mesh->package)->release_bytes();
    ask("closed", false);
    ask("closed, a second time", false);
    for (auto* mesh : meshes) CHECK(animtree_cached_mesh(rt.linker, mesh) != nullptr);
    ask("after a tree", false);
    std::printf("    %zu rigs on %zu shared meshes\n", rigs.size(), meshes.size());
}
// The two scenes of this level hang her on their stand-in at once, while the weight of its clip still grows.
TEST(me_stand_in_takes_the_weight_of_its_track) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const char* table = std::getenv("ME_STORY_TABLE");
    const std::string name = "Factory_Roof-Lbay_Spt";
    if (!data || !plain || !table || !fs::exists(fs::path(plain) / (name + ".upk"))) {
        amrtest::skip("needs ME_SP01_DATA, ME_STORY_TABLE and ME_CAMPAIGN_PLAIN with Factory");
        return;
    }
    std::ifstream rows(table);
    add_chapters(rows);
    const auto* chapter = chapter_for_map("Factory_p");
    CHECK(chapter != nullptr);
    if (!chapter) return;
    const auto zone = std::find_if(chapter->zones.begin(), chapter->zones.end(), [&](const Levels& z) { return std::find(z.begin(), z.end(), name) != z.end(); });
    CHECK(zone != chapter->zones.end());
    if (zone == chapter->zones.end()) return;
    const auto& levels = *zone;
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    World w(rt.linker, *rt.vm);
    instance_me_meshes(w);
    register_kismet_natives(*rt.vm, w);
    std::string why;
    CHECK(w.adopt_levels(levels, &why));
    auto& matinee = *w.kismet()->matinee();
    MeMatineeCast cast;
    CHECK(cast.prepare_level(w, name, why));
    int scenes = 0, grown = 0;
    float most = 0;
    for (const auto& target : matinee.skeletal_targets(name)) {
        if (target.movement || !target.actor || !target.track || !apt::is_a(target.actor, "SkeletalMeshActorMAT")) continue;
        const auto* rig = cast.find(apt::property(target.actor, "SkeletalMeshComponent").object());
        CHECK(rig != nullptr);
        if (!rig) continue;
        CHECK(w.kismet()->activate_input(target.op, 0));
        ++scenes;
        const auto points = apt::property(target.track, "FloatTrack").field("Points");
        for (int tick = 0; tick < 15; ++tick) {
            matinee.update(target.op, 1.f / 30);
            float position = 0;
            if (matinee.anim_control(target.actor, position) != target.track) continue;
            const float weight = matinee.eval_float_curve(target.track, "FloatTrack", position);
            cast.update(w);
            const auto shown = rig->local_pose();
            std::vector<float> kept;
            for (int i = 0; i < points.array().num; ++i) {
                auto& value = *reinterpret_cast<float*>(const_cast<uint8_t*>(static_cast<const uint8_t*>(points.element(i).field("OutVal").data)));
                kept.push_back(std::exchange(value, 1.f));
            }
            cast.update(w);
            const auto whole = rig->local_pose();
            for (int i = 0; i < points.array().num; ++i)
                std::memcpy(const_cast<uint8_t*>(static_cast<const uint8_t*>(points.element(i).field("OutVal").data)), &kept[size_t(i)], 4);
            grown += weight > .01f && weight < .99f;
            float off = 0;
            for (size_t i = 0; i < shown.size(); ++i) {
                const Vec3 a = rig->mesh().bones[i].ref.pos, b = whole[i].pos, p = shown[i].pos;
                off = std::max({off, std::abs(p.x - (a.x + (b.x - a.x) * weight)), std::abs(p.y - (a.y + (b.y - a.y) * weight)),
                                std::abs(p.z - (a.z + (b.z - a.z) * weight))});
                most = std::max(most, std::hypot(p.x - b.x, p.y - b.y, p.z - b.z));
            }
            CHECK(off < .01f);
        }
    }
    CHECK_EQ(scenes, 2);
    CHECK(grown >= 8);
    std::printf("    %d scenes, %d ticks with a growing weight, up to %.1f units from the whole clip\n", scenes, grown, double(most));
}

// The Matinee of an arriving level moves policemen whose mesh stands in a startup package, closed since the start.
// Two ticks: on the next a volume asks for Stormdrain_StdP_Bac, and this harness cooks the walls of the zones only.
TEST(me_campaign_resume_gate) { live("Stormdrain_p", "Gate1", 60, 2, Restore::Resume); }
TEST(me_campaign_resume_container) { live("Stormdrain_p", "Container", 60, 60, Restore::Resume); }
TEST(me_campaign_resume_blocked_unload) { live("Stormdrain_p", "Container", 60, 0, Restore::Blocked); }
TEST(me_campaign_jacknife_canals_30) { live("Stormdrain_p", "Canals", 30, 120); }
TEST(me_campaign_jacknife_canals_60) { live("Stormdrain_p", "Canals", 60, 120); }

TEST(me_campaign_level_asset_cursor_keeps_one_clip_per_deadline) {
    amrtest::Pkg engine, late;
    const auto object = engine.imp("Core", "Class", "Object");
    engine.add_class("AnimSequence", object, {}, {});
    engine.add_class("ActorFactory", object, {{"First", engine.objp}, {"Second", engine.objp}}, {});
    const auto factory = late.new_export(late.imp("Engine", "Class", "ActorFactory"), 0, "Factory");
    const auto cls = late.imp("Engine", "Class", "AnimSequence");
    const auto a = late.new_export(cls, 0, "A"), b = late.new_export(cls, 0, "B");
    auto& owner = late.b.body(factory);
    owner.i32(0);
    for (auto i : {a, b}) {
        late.b.put_name(owner, i == a ? "First" : "Second");
        late.b.put_name(owner, "ObjectProperty");
        owner.i32(4).i32(0).i32(i);
        auto& body = late.b.body(i);
        late.b.put_name(body.i32(0), "None");
        body.i32(1234);
    }
    late.b.put_name(owner, "None");
    Linker lk;
    lk.add_package(Package::load("Engine", engine.b.build(), nullptr));
    lk.add_package(Package::load("Arrival", late.b.build(), nullptr));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    auto& pkg = *lk.packages().back();
    sp01::StoryTemplates templates;
    sp01::StoryRetention work;
    unsigned previous = 0, slices = 0;
    for (;;) {
        const bool done = sp01::retain_story_animations(lk, {"Arrival"}, templates, work, [](const char*) { return true; });
        const unsigned kept = int(pkg.retained_native_export_bytes(a - 1) != 0) +
                              int(pkg.retained_native_export_bytes(b - 1) != 0);
        CHECK(kept >= previous && kept <= previous + 1);
        previous = kept;
        if (done || ++slices > 12) break;
    }
    CHECK(slices <= 12);
    CHECK_EQ(previous, 2u);
    CHECK_EQ(work.roots.size(), 1u);
    CHECK(!work.roots.empty() && work.roots.front() == lk.resolve(&pkg, factory));
}

TEST(me_campaign_faces_stop_between_exports) {
    amrtest::Pkg engine, late;
    const auto object = engine.imp("Core", "Class", "Object");
    for (auto type : {"FaceFXAsset", "FaceFXAnimSet"}) {
        engine.add_class(type, object, {{"Dummy", engine.intp}}, {});
        auto& body = late.b.body(late.new_export(late.imp("Engine", "Class", type), 0, type));
        // Empty archives still cost a read. Even a failed read advances the cursor.
        late.b.put_name(body.i32(0), "None");
        body.i32(0);
    }
    Linker lk;
    lk.add_package(Package::load("Engine", engine.b.build(), nullptr));
    lk.add_package(Package::load("Arrival", late.b.build(), nullptr));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    sp01::StoryTemplates templates;
    sp01::StoryRetention work;
    unsigned stops = 0;
    while (!sp01::retain_story_animations(lk, {"Arrival"}, templates, work,
           [](const char* part) { return !std::strcmp(part, "faces"); }))
        if (++stops > 2) break;
    CHECK_EQ(stops, 2u);
}
