#include "test.h"
#include "vita/scene_qualification.h"
#include <cmath>
using namespace amr::vita;
TEST(scene_pose_rejects_malformed_and_nonfinite) {
    ScenePose p;
    CHECK(parse_scene_pose("1 2 3 -180 0 90",p));
    CHECK(!parse_scene_pose("1 2 3 4 5",p));
    CHECK(!parse_scene_pose("1 2 3 4 5 90 extra",p));
    CHECK(!parse_scene_pose("1 2 3 4 90 90",p));
    CHECK(!parse_scene_pose("nan 2 3 4 0 90",p));
    CHECK(!parse_scene_pose("1 2 3 4 0 0",p));
}
TEST(scene_frustum_checks_all_six_planes_conservatively) {
    float m[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    SceneBounds b{{-.5f,-.5f,-.5f},{.5f,.5f,.5f}};
    CHECK(scene_bounds_visible(b,m));
    for(int k=0;k<3;++k)for(int sign:{-1,1}) {
        auto a=b;a.lo[k]=sign>0?2.f:-3.f;a.hi[k]=sign>0?3.f:-2.f;
        CHECK(!scene_bounds_visible(a,m));
    }
    b.lo[0]=-.5;b.hi[0]=2;CHECK(scene_bounds_visible(b,m));
}
