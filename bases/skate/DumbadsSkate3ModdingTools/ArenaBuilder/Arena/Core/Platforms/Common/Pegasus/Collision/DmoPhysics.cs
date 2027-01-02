using System.Numerics;

namespace Arena.Pegasus.Collision;

//
// Physical behavior of a dropper DMO. AssemblyDefinitionBuilder consumes this to fill the
// rw::physics PartDefinition/Inertia. Every field the engine reads is derived here so a custom
// object doesn't inherit the stock barrier's wrong values.
//
// Engine consumption (na_zd, Skate 2 debug):
// Static = m_isStaticBody (PartDef+0x90). ONLY thing that makes a body immovable
// (Part::AddToSimulation 0x82fac294). A dynamic body with mInvMass=0 is NOT static: it can't
// translate but still spins freely, reads as the object re-orienting/tipping itself.
// mInvMass = 1/Mass (linear). mInvTens = 1/inertia per axis (angular). Stock barriers are
// anisotropic (14.9, 0.42, 0.42) so a copied prop spins ~35x easier about one axis; we compute
// a box inertia instead. mMaxOmega/AngularDrag cap+damp spin (stock leaves mMaxOmega=FLT_MAX,
// drag=0 so a dynamic prop wobbles forever).
//
public readonly record struct DmoPhysics
{
    // Immovable solid obstacle: m_isStaticBody=1, mInvMass=0. Grab makes it a kinematic hand-prop
    // still; it just won't be shoved by contacts. Ramps/rails/most placed objects are this.
    public bool Static { get; init; }

    // Mass in kg (Movable only; ignored when Static). Heavier = harder to throw / more stable.
    public float Mass { get; init; }

    public float StaticFriction { get; init; }
    public float DynamicFriction { get; init; }
    public float Restitution { get; init; }

    // Angular speed cap (rad/s). FLT_MAX (uncapped) makes a grabbed prop spin wildly.
    public float MaxOmega { get; init; }
    // Angular damping so a released prop settles instead of spinning forever.
    public float AngularDrag { get; init; }

    // Immovable solid obstacle (default). Won't self-reorient  -  it isn't simulated.
    public static DmoPhysics StaticObstacle() => new()
    {
        Static = true, Mass = 0f,
        StaticFriction = 0.5f, DynamicFriction = 0.4f, Restitution = 0.1f,
        MaxOmega = 0f, AngularDrag = 0f,
    };

    // Movable/throwable prop that rests naturally (grab, carry, throw). Isotropic box inertia,
    // finite spin cap, drag, so it doesn't self-upright/wobble the way the raw barrier values do.
    public static DmoPhysics MovableProp(float mass = 10f) => new()
    {
        Static = false, Mass = mass <= 0f ? 10f : mass,
        StaticFriction = 0.6f, DynamicFriction = 0.5f, Restitution = 0.1f,
        MaxOmega = 12f, AngularDrag = 0.6f,
    };

    // Default for placed dropper objects: a static obstacle.
    public static DmoPhysics Default => StaticObstacle();

    // Build the AssemblyDefinition for this behavior over a box of the given half-extents.
    // halfExtents sizes the computed inertia (Movable only). comOffset is the object's body-local
    // centre of mass (its real mesh centroid): required so a dynamic prop integrates rotation about
    // its true centre instead of the stock barrier's near-floor COM (which makes a tall object a
    // bottom-heavy weeble that self-uprights).
    public byte[] BuildAssemblyDefinition(uint volumeDictIndex, uint cullingTableDictIndex, Vector3 halfExtents,
        Vector3 comOffset)
    {
        var mat = new AssemblyDefinitionBuilder.Material(StaticFriction, DynamicFriction, Restitution);
        if (Static)
            return AssemblyDefinitionBuilder.Build(volumeDictIndex, cullingTableDictIndex,
                mass: 0f, isStatic: true, material: mat, comOffset: comOffset);

        return AssemblyDefinitionBuilder.Build(volumeDictIndex, cullingTableDictIndex,
            mass: Mass, isStatic: false, material: mat,
            invInertiaTensor: AssemblyDefinitionBuilder.BoxInverseInertia(Mass, halfExtents),
            maxOmega: MaxOmega, angularDrag: AngularDrag, comOffset: comOffset);
    }
}
