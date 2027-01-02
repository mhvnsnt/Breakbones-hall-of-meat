#include "core/clock_bomb.h"
#include "core/npc_projectile.h"
#include "core/weapon_contact.h"

#include <cmath>
#include <iostream>
#include <string>

using namespace amr;
int main() {
    std::string group, id;
    while (std::cin >> group >> id) {
        bool pass = false;
        if (group == "angle") {
            Rot3 delta{};
            float squared;
            bool expected;
            std::cin >> delta.yaw >> delta.pitch >> squared >> expected;
            pass = vorpal_front_angles(delta, {}, {}, 90, 90, squared) == expected;
        } else if (group == "lane") {
            unsigned shield;
            bool body, eligible, alive;
            std::string expected;
            std::cin >> shield >> body >> eligible >> alive >> expected;
            using Lane = ProjectileShieldLane;
            const auto actual = npc_projectile_shield_lane(uint8_t(shield), body, eligible, alive);
            const auto label = [](Lane lane) {
                switch (lane) {
                case Lane::None: return "no_shield_contact";
                case Lane::Body: return "body_lane";
                case Lane::Shield: return "ordinary_shield";
                case Lane::Return: return "return";
                case Lane::AbandonReturn: return "abandon_selected_return";
                }
                return "";
            };
            pass = label(actual) == expected;
        } else if (group == "rebound") {
            Vec3 location, target, destination, velocity, acceleration;
            float speed, range, flight, span;
            bool max;
            const auto read = [&](Vec3& v) { std::cin >> v.x >> v.y >> v.z; };
            read(location); read(target);
            std::cin >> speed >> range >> max;
            read(destination); read(velocity); read(acceleration);
            std::cin >> flight >> span;
            const auto actual = npc_projectile_rebound(location, target, speed, range, max);
            const auto equal = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
            pass = equal(actual.destination, destination) && equal(actual.velocity, velocity) &&
                   equal(actual.acceleration, acceleration) && actual.flight_time == flight && actual.life_span == span;
        } else if (group == "admit") {
            bool hit_npc, npc, original, shared, expected;
            std::cin >> hit_npc >> npc >> original >> shared >> expected;
            pass = npc_rebound_target_admitted(hit_npc, npc, original, shared) == expected;
        } else if (group == "fuse") {
            ClockBombFuse initial{}, expected{};
            unsigned state, end;
            float delta;
            bool paused;
            std::cin >> state >> initial.countdown >> initial.critical >> delta >> paused >>
                end >> expected.countdown >> expected.critical >> expected.detonate;
            initial.state = uint8_t(state);
            const auto actual = advance_clock_bomb_fuse(initial, delta, paused);
            pass = actual.state == end && actual.countdown == expected.countdown &&
                   actual.critical == expected.critical && actual.detonate == expected.detonate;
        } else if (group == "damage") {
            bool alice, allow;
            float base, fraction;
            int expected;
            std::cin >> alice >> allow >> base >> fraction >> expected;
            pass = clone_radius_damage(base, fraction, alice, allow) == expected;
        } else if (group == "blast") {
            bool npc, clone, allow_clone, shared, body, shield, expected;
            std::cin >> npc >> clone >> allow_clone >> shared >> body >> shield >> expected;
            pass = clone_radius_body_admitted(npc, clone, allow_clone, shared, body, shield) == expected;
        }
        if (!std::cin || !pass) {
            std::cerr << "TV-0057 " << id << " FAIL\n";
            return 1;
        }
        std::cout << "TV-0057 " << id << " PASS\n";
    }
    return 0;
}
