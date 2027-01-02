// The body of a person in Mirror's Edge: the rules of the animation nodes and
// skeleton controls that Faith and the policemen add to the engine's. animtree.cpp
// holds the tree and asks here for what a node decides.
#pragma once

namespace amr::body {

// UAnimNodeBlendBySpeed::TickAnim (PC 0x00ceea50): the child for a speed. `limits` holds
// `count` ascending speeds, one per child; a child keeps the first `down` share of the band above its own.
int speed_child(float speed, const float* limits, int count, int children, float down);

}  // namespace amr::body
