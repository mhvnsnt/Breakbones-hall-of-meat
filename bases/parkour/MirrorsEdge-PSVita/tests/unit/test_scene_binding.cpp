#include "core/scene_binding.h"
#include "core/vm.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/streaming.h"
#include "core/world.h"
#include "vita/scene_file.h"
#include "test.h"
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <unistd.h>
using namespace amr;
namespace {
void identity(float m[16]) { std::memset(m,0,64); for(int i=0;i<4;++i)m[5*i]=1; }
void put(std::vector<uint8_t>& d, size_t at, uint32_t v) {
    for(int k=0;k<4;++k)d[at+k]=uint8_t(v>>(8*k));
}
bool decode(const std::vector<uint8_t>& d, vita::SceneData* scene, bool explicit_empty = false) {
    char path[]="/tmp/amr-scene-test-XXXXXX";
    int fd=mkstemp(path); CHECK(fd>=0); if(fd<0)return false;
    FILE* f=fdopen(fd,"wb"); fwrite(d.data(),1,d.size(),f); fclose(f);
    std::string err;
    CHECK_EQ(vita::scene_declares_no_bindings(path, &err), explicit_empty);
    bool ok=vita::load_scene_file(path,scene,&err); unlink(path); return ok;
}
}
TEST(scene_binding_delta_rotation_scale_origin) {
    float b[16],l[16],d[16]; identity(b); identity(l);
    b[0]=2; b[5]=3; b[10]=4; b[12]=100; b[13]=200; b[14]=300;
    // Live yaw quarter turn, non-uniform actor scale and moved pivot.
    l[0]=0; l[1]=4; l[4]=-6; l[5]=0; l[10]=8; l[12]=110; l[13]=220; l[14]=330;
    CHECK(scene_binding_delta(b,l,d));
    const float baked_point[3]={102,206,312}; // actor local (1,2,3)
    float out[3]; for(int r=0;r<3;++r) out[r]=d[r]*baked_point[0]+d[4+r]*baked_point[1]+d[8+r]*baked_point[2]+d[12+r];
    CHECK_NEAR(out[0],98,.001); CHECK_NEAR(out[1],224,.001); CHECK_NEAR(out[2],354,.001);
    CHECK(scene_binding_delta(b,b,d)); for(int i=0;i<16;++i) CHECK_NEAR(d[i],i%5==0?1:0,.001);
    b[0]=0; CHECK(!scene_binding_delta(b,l,d));
}
TEST(scene_binding_old_new_decode_and_reject) {
    vita::SceneData scene;
    std::vector<uint8_t> d(96,0); std::memcpy(d.data(),"VSC1",4); d[6]=96; put(d,8,7);
    for (int v : {1,2}) { d[4]=uint8_t(v); CHECK(decode(d,&scene)); CHECK(scene.bindings.empty()); }
    d[4]=4; CHECK(!decode(d,&scene));
    d[4]=3; put(d,92,96); CHECK(!decode(d,&scene));
    d.resize(100); CHECK(decode(d,&scene,true));
    put(d,92,0); CHECK(!decode(d,&scene)); put(d,92,96);
    put(d,96,2); CHECK(!decode(d,&scene));
    put(d,96,1); CHECK(!decode(d,&scene));
    d.resize(179,0); put(d,76,176); put(d,80,3); d[176]='a'; d[177]=0;
    for(int i=0;i<3;++i)put(d,100+4*i,0);
    float m[16]; identity(m); std::memcpy(d.data()+112,m,64);
    CHECK(decode(d,&scene)); CHECK_EQ(scene.bindings.size(),1u);
    put(d,100,1000); CHECK(!decode(d,&scene));
}
TEST(scene_binding_cooked_door_live_world_and_missing) {
    const char* env=std::getenv("AMR_PACKAGE_DIR");
    const std::string dir=env?env:"../amr-data/packages";
    Linker lk; std::string err;
    for(const char* name : {"Core","Engine","GameFramework","IpDrv","GFxUI","Kynapse","AliceGame","Chapter1_L1_P","Chapter1_L1_Doctor_Ins"}) {
        auto p=Package::load_file(dir+"/"+name+".upk",&err);
        CHECK(p!=nullptr); if(!p) { std::printf("required scene fixture: %s\n",err.c_str()); return; }
        lk.add_package(std::move(p));
    }
    lk.link(); InstanceStats stats; instantiate_all(lk,&stats);
    Vm vm(lk); vm.register_core_natives(); World w(lk,vm); w.register_natives(); register_engine_actor_natives(vm,w);
    CHECK(w.adopt_levels({"Chapter1_L1_P","Chapter1_L1_Doctor_Ins"},&err));
    Object* actor=lk.find(scene_door_path()); CHECK(actor); if(!actor)return;
    Object* comp=lk.find(std::string(scene_door_path())+".StaticMeshComponent_1"); CHECK(comp); if(!comp)return;
    SceneBinding b; CHECK(capture_scene_binding(comp,&b));
    std::printf("    cooked door %s component %s level %s initial (%.2f %.2f %.2f), hidden %d\n",
        b.actor.c_str(),b.component.c_str(),b.level.c_str(),b.baked_actor[12],b.baked_actor[13],b.baked_actor[14],int(w.get_bool(actor,"bHidden")));
    CHECK_NEAR(b.baked_actor[12],36224,.01); CHECK_NEAR(b.baked_actor[13],1664,.01); CHECK_NEAR(b.baked_actor[14],116704,.01);
    CHECK(w.get_bool(actor,"bHidden"));
    const Vec3 ct=w.get_vec(comp,"Translation"); const Rot3 cr=w.get_rot(comp,"Rotation");
    const Vec3 cs=w.get_vec(comp,"Scale3D"); const Vec3 pivot=w.get_vec(actor,"PrePivot");
    std::printf("    component translation %.2f %.2f %.2f rotation %d %d %d scale %.2f %.2f %.2f scalar %.2f pivot %.2f %.2f %.2f\n",
        ct.x,ct.y,ct.z,cr.pitch,cr.yaw,cr.roll,cs.x,cs.y,cs.z,w.get_float(comp,"Scale"),pivot.x,pivot.y,pivot.z);
    CHECK_NEAR(ct.x,0,.001); CHECK_NEAR(ct.y,0,.001); CHECK_NEAR(ct.z,0,.001);
    CHECK(cr.pitch==0 && cr.yaw==0 && cr.roll==0);
    CHECK_NEAR(pivot.x,0,.001); CHECK_NEAR(pivot.y,0,.001); CHECK_NEAR(pivot.z,0,.001);
    // Target has no Matinee; drive the real native path that Matinee/world writes share.
    auto call_native = [&](const char* path, const std::vector<uint8_t>& code) {
        Object* o=lk.find(path); CHECK(o && o->kind==ObjKind::Function); if(!o)return;
        auto* fn=static_cast<Function*>(o); NativeFn native=vm.native_of(fn); CHECK(bool(native)); if(!native)return;
        Frame f; f.node=fn; f.object=actor; f.code=code.data(); f.code_size=int32_t(code.size());
        uint8_t result[16]={}; native(vm,f,actor,result);
    };
    call_native("Engine.Actor.SetHidden",{EX_False,EX_EndFunctionParms});
    StreamingState levels; levels.add_level("Chapter1_L1_Doctor_Ins","Chapter1_L1_Doctor_Ins",true);
    auto states=sync_scene_bindings({b},w,&levels); CHECK(states[0].resolved); CHECK(states[0].visible);
    for(int i=0;i<16;++i)CHECK_NEAR(states[0].delta[i],i%5==0?1:0,.02);
    std::vector<uint8_t> code(14); code[0]=EX_VectorConst;
    const Vec3 new_loc{36324,1684,116714}; std::memcpy(code.data()+1,&new_loc,12);
    code[13]=EX_EndFunctionParms; call_native("Engine.Actor.SetLocation",code);
    states=sync_scene_bindings({b},w,&levels);
    CHECK_NEAR(states[0].delta[12],100,.02); CHECK_NEAR(states[0].delta[13],20,.02); CHECK_NEAR(states[0].delta[14],10,.02);
    // No tick advanced; a second render synchronization must see fresh state.
    w.set_vec(actor,"Location",Vec3{36424,1664,116704});
    states=sync_scene_bindings({b},w,&levels); CHECK_NEAR(states[0].delta[12],200,.02);
    const auto start=std::chrono::steady_clock::now();
    for(int i=0;i<10000;++i) states=sync_scene_bindings({b},w,&levels);
    std::printf("    sync 10000 frames: %.3f ms (host, %zu actors)\n",
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),w.actors().size());
    StreamingState hidden_level;
    const auto level_index=hidden_level.add_level("Chapter1_L1_Doctor_Ins","Chapter1_L1_Doctor_Ins");
    hidden_level.loaded(level_index);
    CHECK(!sync_scene_bindings({b},w,&hidden_level)[0].visible);
    hidden_level.request("Chapter1_L1_Doctor_Ins",true); hidden_level.update();
    CHECK(sync_scene_bindings({b},w,&hidden_level)[0].visible);
    StreamingState absent; states=sync_scene_bindings({b},w,&absent); CHECK(!states[0].visible);
    w.set_bool(actor,"bHidden",true); states=sync_scene_bindings({b},w,&levels); CHECK(!states[0].visible);
    w.set_bool(actor,"bHidden",false); w.set_bool(comp,"HiddenGame",true);
    states=sync_scene_bindings({b},w,&levels); CHECK(!states[0].visible);
    auto wrong=b; wrong.actor="Chapter1_L1_P.TheWorld.PersistentLevel.InterpActor_0";
    CHECK(!sync_scene_bindings({wrong},w,&levels)[0].resolved);
    wrong=b; wrong.component+="_wrong"; CHECK(!sync_scene_bindings({wrong},w,&levels)[0].resolved);
    wrong=b; wrong.level="Chapter1_L1_P.TheWorld.PersistentLevel"; CHECK(!sync_scene_bindings({wrong},w,&levels)[0].resolved);
    w.set_vec(comp,"Translation",Vec3{1,0,0});
    CHECK(!sync_scene_bindings({b},w,&levels)[0].resolved);
    w.set_vec(comp,"Translation",Vec3{0,0,0});
    const char* scene_path=std::getenv("AMR_BOUND_SCENE");
    CHECK(scene_path); if(!scene_path)return;
    vita::SceneData converted; CHECK(vita::load_scene_file(scene_path,&converted,&err));
    CHECK_EQ(converted.bindings.size(),1u); if(converted.bindings.empty())return;
    CHECK(converted.bindings[0].component==b.component);
    const char* old_path=std::getenv("AMR_OLD_SCENE"); CHECK(old_path);
    if(old_path) {
        vita::SceneData old; CHECK(vita::load_scene_file(old_path,&old,&err)); CHECK(old.bindings.empty());
        CHECK_EQ(old.vertices.size(),converted.vertices.size()); CHECK_EQ(old.indices.size(),converted.indices.size());
        CHECK_EQ(old.triangle_count(),converted.triangle_count());
        CHECK_EQ(old.lightmaps.size(),converted.lightmaps.size());
    }
    size_t draws=0,vertices=0;
    for(const auto& draw:converted.draws) if(draw.binding_index==0) { ++draws; vertices+=draw.vertex_count; }
    CHECK(draws>0); CHECK(vertices>0);
    float delta[16]; CHECK(scene_binding_delta(converted.bindings[0].baked_actor,b.baked_actor,delta));
    for(const auto& draw:converted.draws) if(draw.binding_index==0) {
        const auto& v=converted.vertices[draw.first_vertex];
        CHECK_NEAR(delta[0]*v.x+delta[4]*v.y+delta[8]*v.z+delta[12],v.x,.02);
        CHECK_NEAR(delta[1]*v.x+delta[5]*v.y+delta[9]*v.z+delta[13],v.y,.02);
        CHECK_NEAR(delta[2]*v.x+delta[6]*v.y+delta[10]*v.z+delta[14],v.z,.02);
        CHECK_NEAR(states[0].delta[0]*v.x+states[0].delta[4]*v.y+states[0].delta[8]*v.z+states[0].delta[12],v.x+200,.02);
    }
    std::printf("    converted door: %zu draws, %zu vertices, scene %zu bytes\n",draws,vertices,converted.file_bytes);
}
// A backdrop that arrives after its zone is drawn: one binding for the whole level, without an actor.
TEST(scene_binding_late_level_shows_while_it_is_loaded) {
    Linker lk;
    Vm vm(lk);
    World world(lk, vm);
    SceneBinding late, mover;
    late.actor = SceneBinding::whole_level;
    late.component = late.level = "Far_City";
    mover.actor = "Far_City.TheWorld.PersistentLevel.InterpActor_1";
    mover.component = mover.actor + ".StaticMeshComponent_1";
    mover.level = "Far_City.TheWorld.PersistentLevel";
    for (int k = 0; k < 4; ++k) late.baked_actor[5 * k] = mover.baked_actor[5 * k] = 1.f;
    StreamingState stream;
    const auto far = stream.add_level("Far_City", "");
    SceneBindingPlan plan({late, mover});
    const auto shows = [&](bool wanted) {
        const auto slow = sync_scene_bindings({late, mover}, world, &stream);
        const auto& fast = plan.sync(world, &stream);
        CHECK(fast.at(0).visible == wanted && slow.at(0).visible == wanted);
        CHECK(fast.at(0).resolved && !fast.at(0).count && !fast.at(1).visible);
        for (int k = 0; k < 16; ++k) CHECK(fast.at(0).delta[k] == (k % 5 ? 0.f : 1.f));
    };
    shows(false);
    // Its movers wait for it, although no checkpoint of the zone names the level. Without its binding they are an error.
    CHECK_EQ(plan.absent(world, stream, {"Near"}), size_t(1));
    SceneBindingPlan alone({mover});
    alone.sync(world, &stream);
    CHECK_EQ(alone.absent(world, stream, {"Near"}), size_t(0));
    CHECK_EQ(plan.placed_actors(), size_t(1));
    stream.loaded(far, true);
    shows(true);
    CHECK_EQ(plan.absent(world, stream, {"Near"}), size_t(0));
    stream.loaded(far, false);  // in memory, not shown
    shows(false);
    stream.loaded(far, true);
    shows(true);
    stream.unloaded(far);
    shows(false);
    CHECK(plan.sync(world, nullptr).at(0).visible);  // a tool without streaming has all levels
}
