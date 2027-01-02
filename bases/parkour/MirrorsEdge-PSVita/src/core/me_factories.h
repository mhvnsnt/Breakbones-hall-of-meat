#pragma once
// The actor factories of a level that make a thing, not a man.
namespace amr {
class Vm;
struct Object;
struct Rot3;
struct Vec3;
class World;

// Makes what `factory` describes at this place. False when the class of the factory is not one of these.
// `actor` is null when the factory names nothing to make.
bool me_factory_create(Vm& vm, Object* factory, const Vec3& at, const Rot3& rotation, Object*& actor);

// The level of the action when the factory puts its thing there (bSpawnInSameLevel), else none.
Object* me_factory_level(World& world, Object* factory);
}  // namespace amr
