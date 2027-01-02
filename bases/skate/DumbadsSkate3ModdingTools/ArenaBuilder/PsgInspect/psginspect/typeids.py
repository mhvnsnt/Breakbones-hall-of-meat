"""RW / Pegasus type-id -> human name table.

Mirrors ArenaBuilder.Core/Platforms/Common/RwTypeIds.cs. This is the lookup used
everywhere to label objects, dictionary entries and the type registry.
"""

# typeId -> canonical name
TYPE_NAMES = {
    # Arena / Core (0x0001xxxx)
    0x00000000: "Null",
    0x00010000: "Na",
    0x00010001: "Arena",
    0x00010002: "Raw",
    0x00010003: "Subreference",
    0x00010004: "SectionManifest",
    0x00010005: "SectionTypes",
    0x00010006: "SectionExternalArenas",
    0x00010007: "SectionSubreferences",
    0x00010008: "SectionAtoms",
    0x00010009: "DefArenaImports",
    0x0001000A: "DefArenaExports",
    0x0001000B: "DefArenaTypes",
    0x0001000C: "DefArenaDefinedArenaId",
    0x0001000D: "AttributePacket",
    0x0001000E: "AttributePacketDelegate",
    0x0001000F: "BitTable",
    0x00010010: "ArenaLocalAtomTable",
    0x00010030: "BaseResource",
    0x00010031: "BaseResource(X360)",
    0x00010032: "BaseResource",
    0x00010033: "BaseResource",
    0x00010034: "BaseResource(PS3)",
    # Graphics (0x0002xxxx)
    0x00020081: "MeshHelper",
    0x000200E8: "Texture",
    0x000200E9: "VertexDescriptor",
    0x000200EA: "VertexBuffer",
    0x000200EB: "IndexBuffer",
    # Collision (0x0008xxxx)
    0x00080001: "Volume",
    0x00080002: "SimpleMappedArray",
    0x00080003: "TriangleKdTreeProcedural",
    0x00080004: "KdTreeMappedArray",
    0x00080005: "BBox",
    0x00080006: "ClusteredMesh",
    0x00080008: "Octree",
    # Physics (0x0004xxxx)
    0x00040006: "Assembly",
    0x00040007: "AssemblyDefinition",
    # Pegasus data (0x00EB00xx)
    0x00EB0000: "RenderMeshData",
    0x00EB0001: "RenderModelData",
    0x00EB0003: "SimpleTriMeshData",
    0x00EB0004: "SplineData",
    0x00EB0005: "RenderMaterialData",
    0x00EB0006: "CollisionMaterialData",
    0x00EB0007: "RollerDescData",
    0x00EB0008: "VersionData",
    0x00EB0009: "LocationDescData",
    0x00EB000A: "CollisionModelData",
    0x00EB000B: "TableOfContents",
    0x00EB000C: "CollisionBezierData",
    0x00EB000D: "InstanceData",
    0x00EB000E: "RenderBlendShapeData",
    0x00EB000F: "WorldPainterLayerData",
    0x00EB0010: "WorldPainterQuadTreeData",
    0x00EB0011: "WorldPainterDictionaryData",
    0x00EB0012: "NavMeshData",
    0x00EB0013: "RainData",
    0x00EB0014: "AiPathData",
    0x00EB0015: "StatsData",
    0x00EB0016: "MassiveData",
    0x00EB0017: "DepthMapData",
    0x00EB0018: "LionData",
    0x00EB0019: "TriggerInstanceData",
    0x00EB001A: "WaypointData",
    0x00EB001B: "EmbeddedData",
    0x00EB001C: "EmitterWaypointData",
    0x00EB001D: "DmoData",
    0x00EB001E: "HotPointData",
    0x00EB001F: "GrabData",
    0x00EB0020: "SpatialMap",
    0x00EB0021: "VisualIndicatorData",
    0x00EB0022: "NavMesh2Data",
    0x00EB0023: "RenderOptiMeshData",
    0x00EB0024: "IrradianceData",
    0x00EB0025: "AntifrustumData",
    0x00EB0026: "BlobData",
    0x00EB0027: "NavPowerData",
    0x00EB0028: "TeamBrandData",
    0x00EB0029: "WorldScriptInstanceData",
    # Pegasus subrefs (0x00EB006x)
    0x00EB0064: "SplineSubRef",
    0x00EB0065: "RollerDescSubRef",
    0x00EB0066: "RenderMaterialSubRef",
    0x00EB0067: "CollisionMaterialSubRef",
    0x00EB0068: "LocationDescSubRef",
    0x00EB0069: "InstanceSubRef",
    0x00EB006A: "WaypointSubRef",
    0x00EB006B: "TriggerInstanceSubRef",
    0x00EB006C: "EmitterWaypointSubRef",
    0x00EB006D: "DmoSubRef",
    0x00EB006E: "HotPointSubRef",
    0x00EB006F: "GrabSubRef",
    0x00EB0070: "VisualIndicatorSubRef",
    # Arena dictionary
    0x00EC0010: "ArenaDictionary",
}

# Named constants used by the reader / struct maps.
RW_CORE_SECTIONTYPES = 0x00010005
TEXTURE = 0x000200E8
VERTEX_DESCRIPTOR = 0x000200E9
VERTEX_BUFFER = 0x000200EA
INDEX_BUFFER = 0x000200EB
MESH_HELPER = 0x00020081
RENDER_MATERIAL_DATA = 0x00EB0005
RENDER_MODEL_DATA = 0x00EB0001
RENDER_OPTIMESH_DATA = 0x00EB0023
TABLE_OF_CONTENTS = 0x00EB000B
COLLISION_MODEL_DATA = 0x00EB000A
DMO_DATA = 0x00EB001D
EMBEDDED_DATA = 0x00EB001B
HOTPOINT_DATA = 0x00EB001E
GRAB_DATA = 0x00EB001F
SPLINE_DATA = 0x00EB0004
INSTANCE_DATA = 0x00EB000D
VOLUME = 0x00080001
TRIGGER_INSTANCE_DATA = 0x00EB0019
SIMPLE_MAPPED_ARRAY = 0x00080002
CLUSTERED_MESH = 0x00080006
BIT_TABLE = 0x0001000F
ASSEMBLY = 0x00040006
ASSEMBLY_DEFINITION = 0x00040007
VERSION_DATA = 0x00EB0008
WORLDPAINTER_LAYER = 0x00EB000F
WORLDPAINTER_QUADTREE = 0x00EB0010
WORLDPAINTER_DICTIONARY = 0x00EB0011
AIPATH_DATA = 0x00EB0014
IRRADIANCE_DATA = 0x00EB0024


def type_name(type_id):
    """Return a human name for a type id, falling back to hex for unknowns."""
    name = TYPE_NAMES.get(type_id)
    if name:
        return name
    return f"0x{type_id:08X}"


def is_base_resource(type_id):
    return 0x00010030 <= type_id <= 0x0001003F


# Category buckets used for node coloring in the visual view.
def category(type_id):
    if type_id in (RW_CORE_SECTIONTYPES,) or 0x00010000 <= type_id <= 0x00010010:
        return "core"
    if is_base_resource(type_id):
        return "baseresource"
    if 0x00020000 <= type_id <= 0x000200FF:
        return "graphics"
    if 0x00080000 <= type_id <= 0x000800FF:
        return "collision"
    if 0x00040000 <= type_id <= 0x000400FF:
        return "physics"
    if 0x00EB0060 <= type_id <= 0x00EB0070:
        return "subref"
    if 0x00EB0000 <= type_id <= 0x00EB00FF:
        return "pegasus"
    return "other"
