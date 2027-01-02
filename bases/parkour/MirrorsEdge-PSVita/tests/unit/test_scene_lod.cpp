#include "temp_dir.h"
#include "test.h"
#include "vita/scene_lod.h"
using namespace amr::vita;
TEST(lod_options_are_strict_and_disabled_by_default){SceneLodOptions o;CHECK(!o.enabled);CHECK(o.set("lod","1"));CHECK(o.enabled);CHECK(!o.set("lod","2"));CHECK(!o.set("lod_bias","nan"));CHECK(!o.set("lod_bias","9"));CHECK(!o.set("lod_bias","1 junk"));CHECK(o.set("lod_bias","-2"));CHECK_EQ(o.bias,-2.f);}
TEST(lod_screen_error_has_hysteresis_and_protects_near_geometry){SceneLodCluster c;c.bounds={{100,-1,-1},{102,1,1}};c.error[1]=.2;c.error[2]=.4;Camera cam;cam.fov_y=camera_vertical_fov(90,960.f/544);CHECK_EQ(scene_lod_choice(c,cam,960,0,-1),1);c.error[1]=.19;CHECK_EQ(scene_lod_choice(c,cam,960,0,0),0);CHECK_EQ(scene_lod_choice(c,cam,960,0,1),1);cam.x=100;CHECK_EQ(scene_lod_choice(c,cam,960,8,2),0);}
TEST(lod_plan_culls_and_submits_one_level_then_caches_selection){SceneLods l;l.groups={0};SceneLodCluster c;c.bounds={{100,-1,-1},{102,1,1}};c.first[0]=0;c.first[1]=3;c.first[2]=6;c.count[0]=c.count[1]=c.count[2]=3;l.indices={0,1,2,0,1,2,0,1,2};l.clusters={c};std::vector<SceneDraw>source(1),draws;std::vector<uint32_t>indices;std::vector<float>centers;std::vector<int>selection;Camera cam;CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));CHECK_EQ(indices.size(),3u);CHECK_EQ(draws.size(),1u);CHECK(!scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));cam.yaw=3.14159265;CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));CHECK(indices.empty());}

TEST(lod_sidecar_binds_source_and_rejects_corruption){
    amrtest::TempDir dir("amr-lod-XXXXXX");const std::string vsc=dir.path+"/source",side=vsc+".vsl";{FILE*f=std::fopen(vsc.c_str(),"wb");CHECK(f);if(!f)return;std::fputs("source identity",f);std::fclose(f);}
    SceneData data;data.vertices.resize(3);data.vertices[0].x=100;data.vertices[1].x=101;data.vertices[2].x=102;
    data.indices={0,1,2};SceneDraw draw;draw.vertex_count=3;draw.index_count=3;data.draws={draw};
    SceneLods l;l.levels={"Level"};l.groups={0};l.indices={0,1,2,0,1,2,0,1,2};SceneLodCluster c;c.bounds={{100,0,0},{102,0,0}};for(int k=0;k<3;++k){c.first[k]=k*3;c.count[k]=3;}l.clusters={c};
    std::string error;SceneLods loaded;
    CHECK(write_scene_lods(side,vsc,l,&error));CHECK(load_scene_lods(side,vsc,data,&loaded,&error));CHECK_EQ(loaded.indices.size(),9u);
    l.clusters[0].bounds.hi[0]=101;CHECK(write_scene_lods(side,vsc,l,&error));CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    l.clusters[0]=c;l.indices[0]=1;CHECK(write_scene_lods(side,vsc,l,&error));CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    l.indices[0]=0;l.indices[3]=999;CHECK(write_scene_lods(side,vsc,l,&error));CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    l.indices[3]=0;CHECK(write_scene_lods(side,vsc,l,&error));{FILE*f=std::fopen(vsc.c_str(),"ab");CHECK(f);if(f){std::fputs("changed",f);std::fclose(f);}}CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    std::remove(vsc.c_str());std::remove(side.c_str());
}

TEST(lod_live_verifies_structure_without_source_io_or_triangle_proof) {
    amrtest::TempDir dir("amr-lod-XXXXXX");
    const std::string source = dir.path + "/source", path = source + ".vsl";
    FILE* f = std::fopen(source.c_str(), "wb");
    CHECK(f);
    if (!f) return;
    std::fputs("source", f);
    std::fclose(f);
    SceneData scene;
    scene.vertices.resize(4);
    scene.indices = {0, 1, 2};
    SceneDraw draw;
    draw.vertex_count = draw.index_count = 3;
    draw.binding_index = 0;
    scene.draws.push_back(draw);
    SceneLods data, live, full;
    data.levels = {"Level"};
    data.groups = {0};
    data.indices = {0, 1, 2};
    SceneLodCluster cluster;
    for (auto& n : cluster.count) n = 3;
    data.clusters.push_back(cluster);
    std::string error;
    CHECK(write_scene_lods(path, source, data, &error));
    CHECK(load_scene_lods(path, source, scene, &full, &error));
    CHECK(load_scene_lods(path, source + ".absent", scene, &live, &error, false));
    CHECK(live.exact_groups == full.exact_groups && live.exact_groups == std::vector<uint8_t>{1});
    CHECK(live.indices == full.indices && live.groups == full.groups && live.levels == full.levels);
    CHECK_EQ(live.file_bytes, full.file_bytes);
    auto reject = [&] {
        for (bool verify : {false, true})
            CHECK(!load_scene_lods(path, source, scene, &live, &error, verify));
        CHECK(live.indices == data.indices);
    };
    auto corrupt = [&](SceneLods bad) {
        CHECK(write_scene_lods(path, source, bad, &error));
        reject();
    };
    auto bad = data;
    bad.groups[0] = 1;
    corrupt(bad);
    bad = data;
    bad.clusters[0].draw = 1;
    corrupt(bad);
    bad.clusters[0] = cluster;
    bad.clusters[0].level = 1;
    corrupt(bad);
    bad.clusters[0] = cluster;
    bad.clusters[0].group = 1;
    corrupt(bad);
    bad.clusters[0] = cluster;
    bad.clusters[0].first[1] = UINT32_MAX;
    corrupt(bad);
    bad = data;
    bad.indices[1] = 4;
    corrupt(bad);
    bad.indices[1] = 3; // Inside the global buffer, outside this draw.
    corrupt(bad);
    for (long offset : {0L, 4L, 52L, long(full.file_bytes)}) {
        CHECK(write_scene_lods(path, source, data, &error));
        f = std::fopen(path.c_str(), "r+b");
        CHECK(f);
        if (!f) break;
        CHECK_EQ(std::fseek(f, offset, SEEK_SET), 0);
        std::fputc(0xff, f);
        std::fclose(f);
        reject();
    }
    bad.indices[1] = 0; // In-range triangle substitution is a qualification check.
    CHECK(write_scene_lods(path, source, bad, &error));
    CHECK(!load_scene_lods(path, source, scene, &full, &error));
    CHECK(load_scene_lods(path, source, scene, &live, &error, false));
    std::remove(source.c_str());
    std::remove(path.c_str());
}

TEST(lod_fast_frustum_matches_corner_oracle){
    SceneLods l;l.groups={0};std::vector<SceneDraw>source(1),draws;std::vector<uint32_t>indices;std::vector<float>centers;std::vector<int>selection;
    Camera cam;cam.x=-54030;cam.y=-134505;cam.z=-128152;cam.yaw=1.895807;cam.pitch=-.100803;
    for(int i=0;i<1000;++i){SceneLodCluster c;float x=cam.x+float((i*733)%40000-20000),y=cam.y+float((i*997)%40000-20000),z=cam.z+float((i*431)%10000-5000);c.bounds={{x,y,z},{x+500,y+300,z+200}};for(int k=0;k<3;++k){c.first[k]=0;c.count[k]=3;}l.clusters.push_back(c);}l.indices={0,1,2};
    const float yaw = cam.yaw;
    for (int turn : {0, 32768, 16384, -16384, 0}) {
        cam.yaw = yaw + ue_rotator_to_radians(turn);
        CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));
        float m[16];
        camera_view_projection(cam,960.f/544,m);
        for (size_t i = 0; i < l.clusters.size(); ++i)
            CHECK((selection[i] >= 0) == scene_bounds_visible(l.clusters[i].bounds,m));
    }
}

TEST(lod_grouping_options_validate_without_mutation){
    SceneLodOptions o;CHECK(o.merge);CHECK(!o.index16);CHECK_EQ(o.merge_extent,0.f);
    CHECK(o.set("lod_merge","0"));CHECK(o.set("lod_index16","1"));CHECK(o.set("lod_merge_extent","2048"));
    CHECK(!o.index_cdram);
    CHECK(o.set("lod_index_cdram","1")); CHECK(o.index_cdram);
    CHECK(!o.set("lod_index_cdram","auto")); CHECK(o.index_cdram);
    CHECK(o.set("lod_index_cdram","0")); CHECK(!o.index_cdram);
    CHECK(!o.set("lod_merge","true"));CHECK(!o.set("lod_index16","2"));CHECK(!o.set("lod_merge_extent","nan"));CHECK(!o.set("lod_merge_extent","-1"));
    CHECK(!o.merge);CHECK(o.index16);CHECK_EQ(o.merge_extent,2048.f);
}
TEST(lod_grouping_preserves_triangles_and_splits_u16_ranges){
    SceneLods l;l.groups={0};l.indices={0,1,2,70000,70001,70002};
    for(int i=0;i<2;++i){SceneLodCluster c;c.bounds={{100+float(i)*100,-1,-1},{102+float(i)*100,1,1}};for(int k=0;k<3;++k){c.first[k]=i*3;c.count[k]=3;}l.clusters.push_back(c);}
    std::vector<SceneDraw> source(1),draws;std::vector<uint32_t> indices;std::vector<float> centers;std::vector<int> selection;Camera cam;SceneLodOptions o;
    auto run=[&](){CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers,nullptr,true,&o));
        SceneArray<uint32_t> exact;for(const auto&d:draws)for(uint32_t j=0;j<d.index_count;++j){auto v=indices[d.first_index+j];if(o.index16)CHECK(v<=65535);exact.push_back(d.first_vertex+v);}CHECK(exact==l.indices);for(float v:centers)CHECK(std::isfinite(v));};
    run();CHECK_EQ(draws.size(),1u);o.merge=false;run();CHECK_EQ(draws.size(),2u);
    o.merge=true;o.index16=true;run();CHECK_EQ(draws.size(),2u);CHECK_EQ(draws[1].first_vertex,70000u);
    o.index16=false;o.merge_extent=50;run();CHECK_EQ(draws.size(),2u);
}
TEST(lod_u16_windows_reunite_alternating_spatial_clusters){
    SceneLods l;l.groups={0};l.exact_groups={0};
    // A long interval must not prevent a later small interval sharing window0.
    l.indices={0,1,2,65000,65001,70000,10,11,12,70001,70002,70003};
    for(unsigned i=0;i<4;++i){SceneLodCluster c;c.bounds={{100,-1,-1},{102,1,1}};for(int k=0;k<3;++k){c.first[k]=i*3;c.count[k]=3;}l.clusters.push_back(c);}
    std::vector<SceneDraw> source(1),draws;std::vector<uint32_t> indices;std::vector<float> centers;std::vector<int> selection;Camera cam;SceneLodOptions o;o.index16=true;
    CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers,nullptr,true,&o));
    CHECK_EQ(draws.size(),2u);CHECK_EQ(draws[0].index_count,6u);
    std::vector<std::array<uint32_t,3>> actual,expected;
    for(const auto& d:draws)for(uint32_t j=0;j<d.index_count;j+=3){std::array<uint32_t,3> t;for(int k=0;k<3;++k){auto v=indices[d.first_index+j+k];CHECK(v<=65535);t[k]=d.first_vertex+v;}actual.push_back(t);}
    for(unsigned j=0;j<l.indices.size();j+=3)expected.push_back({l.indices[j],l.indices[j+1],l.indices[j+2]});
    std::sort(actual.begin(),actual.end());std::sort(expected.begin(),expected.end());CHECK(actual==expected);
    l.exact_groups={1};selection.clear();CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers,nullptr,true,&o));
    CHECK_EQ(draws.size(),4u); // Exact/blended groups preserve original traversal.
}

TEST(lod_relative_ranges_keep_draw_bases_and_reject_bad_words) {
    amrtest::TempDir dir("amr-lod-XXXXXX");
    const std::string source = dir.path + "/source", path = source + ".vsl";
    FILE* f = std::fopen(source.c_str(), "wb");
    CHECK(f);
    if (!f) return;
    std::fclose(f);
    SceneData scene;
    SceneLods data, live, full;
    data.levels = {"Level"};
    scene.vertices.resize(131072);
    for (unsigned i = 0; i < 2; ++i) {
        SceneDraw draw;
        draw.vertex_count = 65536;
        draw.first_vertex = 65536*i;
        draw.first_index = 3*i;
        draw.index_count = 3;
        scene.draws.push_back(draw);
        scene.indices.insert(scene.indices.end(), {0, 1, 65535});
        SceneLodCluster cluster;
        cluster.draw = cluster.group = i;
        data.groups.push_back(i);
        for (unsigned k = 0; k < 3; ++k) {
            cluster.first[k] = uint32_t(data.indices.size());
            cluster.count[k] = 3;
            data.indices.insert(data.indices.end(), {draw.first_vertex,
                draw.first_vertex + (k == 2 ? 65535u : 1u), draw.first_vertex + (k == 2 ? 1u : 65535u)});
        }
        data.clusters.push_back(cluster);
    }
    std::string why;
    CHECK(write_scene_lods(path, source, data, &why, &scene.draws));
    CHECK(load_scene_lods(path, source, scene, &full, &why));
    CHECK(full.indices == data.indices);
    CHECK(load_scene_lods(path, source, scene, &live, &why, false));
    CHECK(live.indices.empty());
    CHECK_EQ(live.relative.size(), 6u);
    CHECK_EQ(live.clusters.at(0).first[1], live.clusters.at(1).first[0]);
    CHECK(live.clusters.at(0).first[2] != live.clusters.at(1).first[0]);
    data.indices[3] = 65536;
    CHECK(!write_scene_lods(path, source, data, &why, &scene.draws));
    scene.draws[1].vertex_count = 65535;
    CHECK(!load_scene_lods(path, source, scene, &live, &why, false));
    CHECK(!load_scene_lods(path, source, scene, &full, &why));
}
