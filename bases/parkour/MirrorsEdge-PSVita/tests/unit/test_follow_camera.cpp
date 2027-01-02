#include "test.h"
#include "vita/follow_camera.h"

using namespace amr;
using namespace amr::vita;

TEST(follow_camera_keeps_the_authored_open_view_with_one_ray) {
    const Vec3 origin{10, 20, 30};
    int calls = 0;
    auto view = follow_view(origin, 0, 0, 160, 48, 16, [&](Vec3, Vec3) {
        ++calls;
        return 1.f;
    });
    CHECK_EQ(calls, 1);
    CHECK_NEAR(view.position.x, -150.f, .001f);
    CHECK_NEAR(view.position.y, 68.f, .001f);
    CHECK_NEAR(view.position.z, 46.f, .001f);
    CHECK(!view.hide_player);
}

TEST(follow_camera_uses_a_clear_shoulder_when_the_boom_is_blocked) {
    auto view = follow_view({}, 0, 0, 160, 48, 16, [](Vec3, Vec3 to) {
        return to.y < 0.f ? 1.f : .1f;
    });
    CHECK_NEAR(view.position.y, -48.f, .001f);
    CHECK_NEAR(view.position.x, -160.f, .001f);
    CHECK(!view.hide_player);
}

TEST(follow_camera_does_not_push_through_a_wall) {
    int calls = 0;
    auto view = follow_view({}, 0, 0, 160, 48, 16, [&](Vec3, Vec3) {
        ++calls;
        return .1f;
    });
    CHECK_EQ(calls, 4);
    CHECK(view.hide_player);
    CHECK_NEAR(view.position.x, -11.2f, .001f);
    view = follow_view({}, 0, 0, 160, 48, 16, [](Vec3, Vec3 target) {
        return target.z > 80.f ? .85f : 0.f;
    });
    CHECK(!view.hide_player);
    CHECK(view.pitch < 0.f);
    CHECK(view.position.z > 70.f);
}
