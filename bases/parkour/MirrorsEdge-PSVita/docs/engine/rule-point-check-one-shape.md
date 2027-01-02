---
title: A point check tests one shape of a static mesh
kind: rule
scope: engine
status: host-proven
commits: [921aaf65]
files: [src/core/collision.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
In the canals of Jacknife the player grabbed a ledge and hung 90 units too low. She then stuck in the pull-up.

## Cause
A static mesh has triangles and simple shapes. Our `point_check` tested both. The triangles of a big mesh filled the
place of the grab, its simple hull did not. `SetLocation` found the place taken and `FindSpot` moved her down by half
her height.

On the PC `UStaticMeshComponent::PointCheck` (0x00dbb710) tests one shape. Flag 0x20000 selects the triangles
(0x00dbb775). Otherwise `UseSimpleBoxCollision` or `UseSimpleLineCollision` selects `BodySetup`, and a mesh without one
is never hit (up to 0x00dbb7a8).

## Change
- `CollisionGeometry::point_check` asks for simple shapes, for every query that is not complex.
- `point_node`, the path without cooked instances, skips the triangles of Mirror's Edge meshes in the same case.

## Why it is safe
A mesh that turns the simple checks off carries `MeshPolicy` and still answers with its triangles. Traces have followed
the same rule since [static meshes use their simple collision](rule-static-mesh-simple-collision.md).

## Proof
`me_campaign_point_check_uses_one_shape` asks for the body of the player at the place of this grab, in the real level.
The simple check must be free and the complex one blocked by a static mesh. It fails without the change.

Full suite: only the six cases that failed before still fail. The 159 cold starts of chapters 2 to 9 play as before.
Flight Start to Plaza passes on seeds 1 to 5 without a death.

## Limits and reuse
Every placement that goes through `FindSpot` is concerned: grabs, spawn points, teleports.
