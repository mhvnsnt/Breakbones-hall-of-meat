#include "test.h"

#include <cmath>
#include <limits>
#include "vita/contact_shadow.h"

using namespace amr::vita;

TEST(contact_frame_keeps_player_separate_and_bounds_npc_work) {
    ContactFrame batch;
    batch.add({});
    CHECK(batch.count == 1);
    ContactShadow actor;
    for (int i = 1; i <= 16; ++i) {
        actor.opacity = .01f * i;
        batch.add(actor);
    }
    CHECK(batch.count == ContactFrame::capacity);
    for (int i = 0; i < batch.count; ++i)
        CHECK_NEAR(batch.slots[i].opacity, .01f * i, 1e-6f);
}

TEST(contact_shadow_is_centered_on_the_hit_plane) {
    const float hit[3] = {-149024.5f, -87920.f, -131109.f};
    const float normal[3] = {0.f, 0.6f, 0.8f};
    const auto contact = project_contact(hit, normal, hit[2], 34.f);
    CHECK(contact.opacity > 0.f && contact.opacity < 0.5f);
    for (const auto& p : contact.corners) {
        const float delta = (p[1]-hit[1])*normal[1] + (p[2]-hit[2]-1.5f)*normal[2];
        CHECK_NEAR(delta, 0.f, 0.02f);
    }
    for (int k = 0; k < 2; ++k)
        CHECK_NEAR((contact.corners[0][k]+contact.corners[2][k])*0.5f, hit[k], 0.02f);
}

TEST(contact_shadow_fades_and_skips_invalid_contacts) {
    const float hit[3] = {2,3,4};
    const float floor[3] = {0,0,1}, wall[3] = {1,0,0};
    const auto base = project_contact(hit, floor, 4.f, 34.f);
    const auto rising = project_contact(hit, floor, 54.f, 34.f);
    CHECK(rising.opacity > 0.f && rising.opacity < base.opacity);
    CHECK(project_contact(hit, floor, 4.f+kContactReach, 34.f).opacity == 0.f);
    CHECK(project_contact(hit, floor, -24.f, 34.f).opacity == 0.f);
    CHECK(project_contact(hit, wall, 4.f, 34.f).opacity == 0.f);
    CHECK(project_contact(hit, floor, 4.f, 0.f).opacity == 0.f);
    const float bad[3] = {std::numeric_limits<float>::quiet_NaN(),0,1};
    CHECK(project_contact(hit, bad, 4.f, 34.f).opacity == 0.f);
}

TEST(contact_shadow_texture_is_symmetric_and_fades_to_zero) {
    const int mid = kContactSize/2;
    CHECK(contact_alpha(mid,mid) > 250);
    for (int i=0; i<kContactSize; ++i) {
        CHECK(contact_alpha(0,i) == 0);
        CHECK(contact_alpha(i,kContactSize-1) == 0);
        if (i > mid) CHECK(contact_alpha(i,mid) <= contact_alpha(i-1,mid));
        for (int j=0; j<kContactSize; ++j)
            CHECK(contact_alpha(i,j) == contact_alpha(kContactSize-1-j,i));
    }
}
