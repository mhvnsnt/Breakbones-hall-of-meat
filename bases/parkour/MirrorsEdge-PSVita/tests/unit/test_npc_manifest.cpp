// The NPC manifest reader (`amr_npc --convert` output, docs/NPC.md).
#include "test.h"

#include "vita/npc_file.h"

using namespace amr;
using namespace amr::vita;

namespace {

const char* kGood =
    "# amr npc manifest 1\n"
    "# npc|vsk|van|phase|rate|scale|x|y|z|yaw|actor|mesh\n"
    "npc|SK_Orphan_BoyA.vsk|SK_Orphan_BoyA_Kids_LSP_Idle_a.van|0.42|1|1.25|33826|2640|116704|"
    "-29696|Chapter1_L1_LSP_DocUp.TheWorld.PersistentLevel.SkeletalMeshActorMAT_0|"
    "CH_Kids.CH_Orpha.SK_Orphan_BoyA\n"
    "npc|SK_Orphan_GirlB.vsk|-|0.16|1.5|1.25|34434.5|1320.25|116704|-45056|"
    "Chapter1_L1_LSP_DocUp.TheWorld.PersistentLevel.SkeletalMeshActorMAT_7|"
    "CH_Kids.CH_Orpha.SK_Orphan_GirlB\n";

}  // namespace

TEST(npc_manifest_reads_rows) {
    std::vector<NpcEntry> rows;
    std::string err;
    int skipped = -1;
    CHECK(parse_npc_manifest(kGood, &rows, &err, &skipped));
    CHECK_EQ(rows.size(), size_t(2));
    CHECK_EQ(skipped, 0);
    CHECK(rows[0].mesh_file == "SK_Orphan_BoyA.vsk");
    CHECK(rows[0].anim_file == "SK_Orphan_BoyA_Kids_LSP_Idle_a.van");
    CHECK_NEAR(rows[0].phase, 0.42, 1e-6);
    CHECK_NEAR(rows[0].rate, 1.0, 1e-6);
    CHECK_NEAR(rows[0].scale, 1.25, 1e-6);
    CHECK_NEAR(rows[0].location.x, 33826.0, 1e-3);
    CHECK_NEAR(rows[0].location.y, 2640.0, 1e-3);
    CHECK_NEAR(rows[0].location.z, 116704.0, 1e-3);
    CHECK_EQ(rows[0].yaw, -29696);
    CHECK(npc_level_of(rows[0].actor_path) == "Chapter1_L1_LSP_DocUp");
    CHECK(npc_object_name(rows[0].mesh_path) == "SK_Orphan_BoyA");
    // "-" means no clip: the runtime draws the bind pose.
    CHECK(rows[1].anim_file.empty());
    CHECK_NEAR(rows[1].rate, 1.5, 1e-6);
    CHECK_NEAR(rows[1].location.x, 34434.5, 1e-3);
}

TEST(npc_manifest_rejects_bad_rows) {
    std::vector<NpcEntry> rows;
    std::string err;
    int skipped = -1;
    const std::string text =
        "# amr npc manifest 1\n"
        "npc|missing|fields\n"
        "npc|A.vsk|-|0.1|1|1|1|2|3|4|Level.TheWorld.Actor|Pkg.Mesh\n"
        "npc|A.vsk|-|2.5|1|1|1|2|3|4|Level.TheWorld.Actor|Pkg.Mesh\n"   // phase >= 1
        "npc|A.vsk|-|0.1|0|1|1|2|3|4|Level.TheWorld.Actor|Pkg.Mesh\n"    // rate == 0
        "npc|A.vsk|-|0.1|1|1|x|2|3|4|Level.TheWorld.Actor|Pkg.Mesh\n";   // bad float
    CHECK(parse_npc_manifest(text, &rows, &err, &skipped));
    CHECK_EQ(rows.size(), size_t(1));
    CHECK_EQ(skipped, 4);
}

TEST(npc_manifest_requires_header_and_rows) {
    std::vector<NpcEntry> rows;
    std::string err;
    CHECK(!parse_npc_manifest(
        "npc|A.vsk|-|0.1|1|1|1|2|3|4|Level.TheWorld.Actor|Pkg.Mesh\n", &rows, &err));
    CHECK(err.find("header") != std::string::npos);
    err.clear();
    CHECK(!parse_npc_manifest("# amr npc manifest 1\n", &rows, &err));
    CHECK(err.find("no npc rows") != std::string::npos);
}

TEST(npc_manifest_missing_file_is_an_error) {
    std::vector<NpcEntry> rows;
    std::string err;
    CHECK(!read_npc_manifest("/nonexistent/amr/npc.manifest", &rows, &err));
    CHECK(!err.empty());
}

TEST(npc_manifest_mixes_placed_and_combat_templates) {
    std::vector<NpcEntry> rows;
    int bad = 0;
    const std::string text = std::string(kGood) +
        "mesh|grunt.vsk|Grunt.Group.Body|0|-16384|0\r\n"
        "weapon|knife.vsk|Weapons.Knife\n"
        "mesh||Grunt.Group.Body\n"
        "weapon|knife.vsk|Weapons.Knife|0|not-a-rotator|0\n";
    CHECK(parse_npc_manifest(text, &rows, nullptr, &bad));
    CHECK_EQ(rows.size(), size_t(4));
    CHECK_EQ(bad, 2);
    CHECK(rows[0].kind == NpcEntry::Kind::Placed && !rows[0].actor_path.empty());
    CHECK(rows[2].kind == NpcEntry::Kind::Mesh && rows[2].actor_path.empty());
    CHECK_EQ(rows[2].rot_origin.yaw, -16384);
    CHECK(rows[3].kind == NpcEntry::Kind::Weapon && rows[3].mesh_path == "Weapons.Knife");
}
