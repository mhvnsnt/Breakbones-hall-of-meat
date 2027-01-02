using System.Buffers.Binary;

namespace Arena.Pegasus.Collision;

//
// Assembly, OBJECTTYPE_ASSEMBLY (0x00040006). The rw::physics runtime rigid-body prototype that pairs
// with an AssemblyDefinition (a single-box DMO ships both). 144 B for a single part.
//
// Header (rw::physics::Assembly): m_cullingTable @0x00 (dict index of the BitTable), m_definition @0x04
// (dict index of the AssemblyDefinition), m_partList @0x08 (rel 0x30), m_jointList @0x0C, m_driveList
// @0x10, m_worldIndex @0x14 (0xFFFF = unset), m_groupID @0x18, m_numParts @0x1C, m_numJoints @0x20,
// m_numDrives @0x24, m_userData @0x28, m_flags/m_userFlags @0x2C.
// @0x30 the runtime Part: a Matrix44Affine + inertia scalar, then subref-encoded references
// (0x00800000 | idx) into the box Volume / part data. Those subrefs are arena-layout dependent and are
// patched by the composer; this builder only patches the two header dictionary indices.
//
// Byte-exact single-box template from dmo_barriers; composer supplies the real AssemblyDefinition /
// BitTable dictionary indices.
//
public static class AssemblyBuilder
{
    // Byte-exact single-box Assembly from dmo_barriers/0x2c701707000f00df (144 B).
    private static readonly byte[] StockTemplate =
    {
        0x00,0x00,0x00,0x16, 0x00,0x00,0x00,0x15, 0x00,0x00,0x00,0x30, 0x00,0x00,0x00,0x90,
        0x00,0x00,0x00,0x90, 0x00,0x00,0xff,0xff, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x01,
        0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x3f,0x80,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00, 0x3f,0x80,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x3f,0x80,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x00, 0x3e,0x69,0xbf,0xce, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
        0x00,0x00,0x00,0x11, 0x00,0x80,0x00,0x0f, 0x00,0x80,0x00,0x10, 0x00,0x40,0x00,0x00,
        0x00,0x80,0x00,0x11, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00,
    };

    //
    // Build the single-part Assembly prototype. definitionDictIndex / cullingTableDictIndex are the arena
    // dictionary indices of the paired AssemblyDefinition and BitTable (composer-assigned).
    // physicsSubrefBase is the subref-table index of the first of the 3 physics subrefs
    // (LTM/inertia/material), from DmoSubrefLayout.PhysicsBase.
    //
    public static byte[] Build(uint definitionDictIndex, uint cullingTableDictIndex, int physicsSubrefBase, uint groupId = 0)
    {
        var b = (byte[])StockTemplate.Clone();
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x00, 4), cullingTableDictIndex); // m_cullingTable
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x04, 4), definitionDictIndex);   // m_definition
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x18, 4), groupId);               // m_groupID
        // Part physics subref refs (LTM @0x74, inertia @0x78, material @0x80). Arena-layout dependent:
        // the 3 physics subrefs sit right after the H hotpoint + S spline + G grab subrefs, so their
        // base = 1(material)+2(island)+H+S+G. Stock template hardcodes 0x0080000F/10/11 (barrier had 24
        // subrefs, physics at 15/16/17); a DMO with fewer hotpoints/splines/grabs has them lower, and the
        // hardcoded literals then point out of range: runtime resolves a non-existent subref to a bad
        // pointer and crashes during dropper model instantiation. Patch to the actual layout indices.
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x74, 4), 0x00800000u | (uint)physicsSubrefBase);
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x78, 4), 0x00800000u | (uint)(physicsSubrefBase + 1));
        BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(0x80, 4), 0x00800000u | (uint)(physicsSubrefBase + 2));
        return b;
    }
}
