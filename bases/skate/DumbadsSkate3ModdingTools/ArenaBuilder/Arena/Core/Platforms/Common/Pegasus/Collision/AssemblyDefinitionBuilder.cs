using System.Buffers.Binary;
using System.Numerics;

namespace Arena.Pegasus.Collision;

//
// AssemblyDefinition, OBJECTTYPE_ASSEMBLYDEFINITION (0x00040007). The rw::physics rigid-body
// definition a DMO's collision model points at. Dmo::SimManager::SpawnStatic reads its
// m_numParts (must be 1..26) and hands it to Dmo::Body to build the simulated body.
//
// On-disk form (Skate 2, verified vs dmo_barriers): 48 B header + one 160 B
// rw::physics::PartDefinition inline = 212 B, single-part, no joints/drives.
// Header (rw::physics::AssemblyDefinition): m_partDef @0x00 (rel 0x30), m_numParts @0x04,
// m_numJoints @0x08, joint ptrs @0x0C-0x14, m_numDrives @0x18, drive ptrs @0x1C-0x24,
// m_cullingTable @0x28 (dict index of the BitTable), m_hashedPartNames @0x2C.
// PartDefinition @0x30: m_volume @0x00 (dict index of the box Volume), m_inertia @0x10
// (rw::physics::Inertia: mInvTens vec3, mInvMass, mSpherical, mMaxVelocity, mMaxOmega, mLinearDrag,
// mAngularDrag), m_inverseBodyLTM @0x40 (Matrix44Affine), m_material @0x80 (mus, mud, res),
// m_hasInverseBodyLTM @0x8C, m_isStaticBody @0x90.
//
// Starts from a byte-exact stock single-box template and patches the self-contained physics fields.
// The two cross-object references (volumeDictIndex, cullingTableDictIndex) are arena dictionary
// indices the composer supplies; they depend on final object layout. Joint/drive scaffolding is fixed
// (single rigid part). Raw inertia tensor / inverse-mass are exposed for callers that compute them;
// defaults reproduce stock.
//
public static class AssemblyDefinitionBuilder
{
    // Byte-exact single-box AssemblyDefinition from dmo_barriers/0x2c701707000f00df (212 B).
    private static readonly byte[] StockTemplate =
    {
        0x00,0x00,0x00,0x30, 0x00,0x00,0x00,0x01, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0xd0,
        0x00,0x00,0x00,0xd0, 0x00,0x00,0x00,0xd0, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0xd0,
        0x00,0x00,0x00,0xd0, 0x00,0x00,0x00,0xd0, 0x00,0x00,0x00,0x16, 0x00,0x00,0x00,0xd0,
        0x00,0x00,0x00,0x11, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x41,0x6e,0x40,0x85, 0x3e,0xd9,0x3f,0x3d, 0x3e,0xdb,0xde,0x83, 0x00,0x00,0x00,0x00,
        0x3f,0x80,0x00,0x00, 0x40,0x16,0xd5,0x39, 0x7f,0x7f,0xff,0xff, 0x7f,0x7f,0xff,0xff,
        0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x3f,0x80,0x00,0x00, 0x80,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x80,0x00,0x00,0x00, 0x3f,0x80,0x00,0x00, 0x80,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00, 0x80,0x00,0x00,0x00, 0x3f,0x80,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x80,0x00,0x00,0x00, 0xbe,0x69,0xbf,0xce, 0x80,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x3e,0x4c,0xcc,0xcd, 0x3e,0x4c,0xcc,0xcd, 0x3d,0xcc,0xcc,0xcd, 0x00,0x00,0x00,0x01,
        0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00,
    };

    private const int PartDefOff = 0x30;
    private const int InertiaOff = PartDefOff + 0x10;   // 0x40
    private const int InvBodyLtmOff = PartDefOff + 0x40; // 0x70 m_inverseBodyLTM (Matrix44Affine: x/y/z/w rows)
    private const int MaterialOff = PartDefOff + 0x80;  // 0xB0
    private const int HasInvBodyLtmOff = PartDefOff + 0x8C; // 0xBC m_hasInverseBodyLTM

    // rw::physics::Inertia field offsets, relative to InertiaOff (verified vs Inertia::Validate,
    // na_zd 0x82fb1880): mInvTens vec3 @0x00, mInvMass @0x10, mSpherical @0x14, mMaxVelocity @0x18,
    // mMaxOmega @0x1C, mLinearDrag @0x20, mAngularDrag @0x24.
    private const int InvMassOff = 0x10;
    private const int MaxVelOff = 0x18;
    private const int MaxOmegaOff = 0x1C;
    private const int LinearDragOff = 0x20;
    private const int AngularDragOff = 0x24;

    // Physics material: static friction, dynamic friction, restitution.
    public readonly record struct Material(float StaticFriction, float DynamicFriction, float Restitution);

    //
    // Build a single-part box AssemblyDefinition. volumeDictIndex / cullingTableDictIndex are the arena
    // dictionary indices of the box Volume and the culling BitTable (composer-assigned). Physics knobs
    // default to the stock bench values.
    //
    // mass: Rigid-body mass (kg). 0 or negative = static (mInvMass = 0).
    // isStatic: If true, m_isStaticBody = 1 and mInvMass = 0.
    // material: Friction/restitution (default mus=mud=0.2, res=0.1 like stock).
    // invInertiaTensor: Optional inverse inertia diagonal override; null keeps stock.
    // comOffset: Body-local centre of mass. Rigid body integrates rotation about this point
    // (na_zd Part::Initialize 0x82fbad50 reads m_inverseBodyLTM when m_hasInverseBodyLTM). Stock template
    // carries the tiny barrier COM offset (0,0.228,0); leaving it on a large/lopsided object pins the COM
    // near the floor while the body extends upward, a bottom-heavy weeble that self-uprights. Pass the
    // object's real centroid so it tips naturally. null keeps the stock template value.
    public static byte[] Build(
        uint volumeDictIndex,
        uint cullingTableDictIndex,
        float mass = 1.0f,
        bool isStatic = false,
        Material? material = null,
        Vector3? invInertiaTensor = null,
        float? maxOmega = null,
        float? angularDrag = null,
        float? linearDrag = null,
        float? maxVelocity = null,
        Vector3? comOffset = null)
    {
        var b = (byte[])StockTemplate.Clone();

        // Cross-object dictionary indices (composer-supplied).
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x28, 4), cullingTableDictIndex); // m_cullingTable
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(PartDefOff, 4), volumeDictIndex); // PartDefinition.m_volume

        // COM: m_inverseBodyLTM = inverse(translate(COM)) = identity rotation + translation -COM
        // (rigid body integrates about COM). Overrides the stock barrier's baked (0,0.228,0).
        if (comOffset is Vector3 com)
        {
            WriteAffineRow(b, InvBodyLtmOff + 0x00, 1f, 0f, 0f);
            WriteAffineRow(b, InvBodyLtmOff + 0x10, 0f, 1f, 0f);
            WriteAffineRow(b, InvBodyLtmOff + 0x20, 0f, 0f, 1f);
            WriteAffineRow(b, InvBodyLtmOff + 0x30, -com.X, -com.Y, -com.Z);
            BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(HasInvBodyLtmOff, 4), 1u);
        }

        // Inertia: mInvMass = 1/mass (0 = infinite). m_isStaticBody is the actual static gate
        // (na_zd Part::AddToSimulation 0x82fac294); mInvMass=0 alone does NOT make a body static, it
        // makes a dynamic body that can't translate but still spins freely (the self-reorient bug).
        float invMass = (isStatic || mass <= 0f) ? 0f : 1f / mass;
        BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + InvMassOff, 4), invMass);
        if (invInertiaTensor is Vector3 it)   // inverse principal inertia diagonal (1/I per axis)
        {
            BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + 0, 4), it.X);
            BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + 4, 4), it.Y);
            BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + 8, 4), it.Z);
        }
        // Speed clamps / damping. Stock template leaves mMaxVelocity/mMaxOmega = FLT_MAX (uncapped)
        // and drags = 0: fine for a static barrier, but a dynamic prop with those spins/wobbles forever.
        if (maxVelocity is float mv) BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + MaxVelOff, 4), mv);
        if (maxOmega is float mo) BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + MaxOmegaOff, 4), mo);
        if (linearDrag is float ld) BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + LinearDragOff, 4), ld);
        if (angularDrag is float ad) BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(InertiaOff + AngularDragOff, 4), ad);

        // Material.
        if (material is Material m)
        {
            BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(MaterialOff + 0, 4), m.StaticFriction);
            BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(MaterialOff + 4, 4), m.DynamicFriction);
            BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(MaterialOff + 8, 4), m.Restitution);
        }

        // Static flag (PartDefinition.m_isStaticBody @0x90): the real immovable gate.
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(PartDefOff + 0x90, 4), isStatic ? 1u : 0u);

        return b;
    }

    // Write a Matrix44Affine row (xyz + trailing 0 slot) big-endian at off.
    private static void WriteAffineRow(byte[] b, int off, float x, float y, float z)
    {
        BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(off + 0, 4), x);
        BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(off + 4, 4), y);
        BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(off + 8, 4), z);
        BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(off + 12, 4), 0f);
    }

    // Solid-box inverse inertia diagonal for a uniform box: I = m/3*(b^2+c^2, a^2+c^2, a^2+b^2)
    // with half-extents (a,b,c); returns 1/I per axis (0 if degenerate). For callers that want computed
    // inertia instead of the stock template values.
    public static Vector3 BoxInverseInertia(float mass, Vector3 halfExtents)
    {
        if (mass <= 0f) return Vector3.Zero;
        float a = halfExtents.X, b = halfExtents.Y, c = halfExtents.Z;
        float ix = mass / 3f * (b * b + c * c);
        float iy = mass / 3f * (a * a + c * c);
        float iz = mass / 3f * (a * a + b * b);
        return new Vector3(ix > 0 ? 1f / ix : 0f, iy > 0 ? 1f / iy : 0f, iz > 0 ? 1f / iz : 0f);
    }
}
