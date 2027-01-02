// Decoded skeletal mesh (one level of a USkeletalMesh) for the host tools and the Vita
// converter. The serialised layout below is the one the Xbox 360 cook of Alice:
// Madness Returns (package 690, engine 6759) uses; it matches UE Viewer's
// FStaticLODModel3 reader (MIT, Unreal/UnrealMesh/UnMesh3.cpp) with the
// version-690 branches, plus the cooked native tail after the tagged property
// list.
//
// Skeletal mesh native tail (after the property list):
//   FBoxSphereBounds                     7 floats (origin, radius, extent)
//   Materials                            int32 count, int32 object refs
//   MeshOrigin, RotOrigin                3 floats, 3 int32 rotator units
//   RefSkeleton                          int32 count, count x 52-byte FMeshBone
//   SkeletalDepth                        int32
//   LOD count                            int32 (1)
//   LOD0
//     Sections                           int32 count, count x 11-byte FSkelMeshSection
//     IndexBuffer                        [element size 2][count][uint16 indices]
//     UsedBones                          int32 count, count x int16
//     Chunks                             int32 count, FSkelMeshChunk:
//       FirstVertex, RigidVerts[], SoftVerts[], Bones[], NumRigid, NumSoft, MaxInf
//     f80, NumVertices                   int32, int32
//     f24                                int32 count, count bytes
//     BulkData                           16-byte FWordBulkData header, then data
//     GPUSkin                            bUseFullPrecisionUVs, bUsePackedPosition,
//                                        MeshExtension[3], MeshOrigin[3],
//                                        [element size][count][vertices]
//     ExtraVertexInfluences              int32 count (0 in Alice)
//
// FMeshBone is FName, Flags, FQuat, FVector, NumChildren, ParentIndex, unk.
// FSkelMeshSection is MaterialIndex (int16), ChunkIndex (int16), FirstIndex
// (int32), NumTriangles (uint16), unk byte.
// A GPU vertex is normal[0], normal[2], BoneIndex[4], BoneWeight[4], position
// (FVector, or FVectorIntervalFixed32GPU when packed), then one UV pair per UV
// set (half floats). The packed position is signed 11/11/10-bit fields over
// MeshOrigin/MeshExtension.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "objects.h"
#include "package.h"
#include "ue_math.h"
#include "vm.h"  // Vec3

namespace amr {

class Linker;

// --- quaternion and transform math (unit tested) ---------------------------
struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

struct BoneXform {
    Quat rot;
    Vec3 pos{0, 0, 0};
};

// 4x4 column-major matrix, laid out like the instance matrices in the level
// cook: m[0..2] is the transformed X axis, m[12..14] the translation.
struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

Quat quat_normalize(const Quat& q);
// Hamilton product: the result applies b first, then a (a * b).
Quat quat_mul(const Quat& a, const Quat& b);
// The same product with the sums of the PC, 0x00481e10. `a` is the object of the call.
Quat pc_multiply(Quat a, Quat b);
// Shortest-arc spherical interpolation, clamped at t in [0, 1].
Quat quat_slerp(const Quat& a, const Quat& b, float t);
// The rotation whose X axis is `x` and whose Y axis is `y`, as far as it is square to `x`.
Quat quat_from_axes(Vec3 x, Vec3 y);
Vec3 quat_rotate(const Quat& q, const Vec3& v);

// Parent-to-world composition: parent * child, both local transforms.
BoneXform xform_mul(const BoneXform& parent, const BoneXform& child);
Vec3 xform_point(const BoneXform& x, const Vec3& p);
Vec3 xform_dir(const BoneXform& x, const Vec3& d);

Mat4 mat4_from_xform(const BoneXform& x);
Mat4 mat4_mul(const Mat4& a, const Mat4& b);
Vec3 mat4_point(const Mat4& m, const Vec3& p);
Vec3 mat4_dir(const Mat4& m, const Vec3& d);  // rotation only, normalised
Mat4 mat4_rigid_inverse(const Mat4& m);

// --- decoded mesh -----------------------------------------------------------
struct SkelBone {
    std::string name;
    int32_t parent = -1;
    BoneXform ref;  // local reference (bind) transform
};

struct SkelVertex {
    Vec3 pos{0, 0, 0};
    Vec3 normal{0, 0, 1};
    Vec3 tangent{1, 0, 0};
    float u = 0.0f, v = 0.0f;
    uint8_t bone[4] = {0, 0, 0, 0};    // skeleton indices
    uint8_t weight[4] = {0, 0, 0, 0};  // 0..255; zero means unused
    uint8_t tangent_sign = 255;  // packed TangentZ.W, sign of cross(N,T)
};

struct SkelSection {
    Object* material = nullptr;
    int32_t material_index = -1;
    uint32_t first_index = 0;
    uint32_t index_count = 0;
};

// The triangles of one bone, in the space of the bone, with the tree that the PC cooked over them
// (UE3's FPerPolyBoneCollisionData). A shot tests them for the bones that PerPolyCollisionBones names.
struct BoneTriangles {
    struct Node {
        Vec3 low, high;
        uint32_t leaf;
        uint16_t first, second;  // the two nodes below, or in a leaf: how many triangles, and the first of them
    };
    struct Triangle { uint16_t v[3], material; };
    std::vector<Node> nodes;
    std::vector<Triangle> triangles;
    std::vector<Vec3> points;
    // PC 0x00d51540, 0x00d528d0 and 0x00d50c70: the earliest triangle from `start` to `end`, from either side.
    // `normal` points away from the side that its order of corners gives.
    bool line_check(Vec3 start, Vec3 end, float* time, Vec3* normal, int* material) const;
};

struct SkelMesh {
    std::string name;
    std::vector<SkelBone> bones;
    std::vector<SkelVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<SkelSection> sections;
    std::vector<Object*> materials;
    std::vector<BoneTriangles> bone_triangles;  // one for each of PerPolyCollisionBones, on the PC
    Vec3 bounds_origin{0, 0, 0};
    Vec3 mesh_origin{0, 0, 0};  // PC component-space offset, before RotOrigin
    int32_t rot_origin[3]{};  // RotOrigin (pitch, yaw, roll), the mesh-to-component rotation
    int32_t root_motion_bone = 0;  // RefBox when the mesh sets bUseRefBoxBone, else bone 0
    Vec3 bounds_extent{0, 0, 0};
    float bounds_radius = 0.0f;
    int32_t skeletal_depth = 0;
    uint32_t levels = 1;  // in the package; the geometry above is one of them
    uint32_t num_uv_sets = 1;
    // PC meshes have up to two further half-precision pairs after UV0.
    // Keep them out of SkelVertex and the runtime skinning stride.
    std::vector<std::array<float, 2>> extra_uvs;  // vertex-major, UV1 then UV2
    bool packed_positions = false;
    bool full_precision_uvs = false;
    // Byte counts of the streams the decoder kept, for the inventory.
    size_t bytes_positions = 0;
    size_t bytes_indices = 0;
    size_t bytes_uvs = 0;
    size_t bytes_influences = 0;
    size_t bytes_bones = 0;
    bool ok = false;
    std::string error;
};

// GOG v536/43 has a distinct LOD layout. Package-backed calls select it
// automatically; the explicit value also allows testing a native tail alone.
enum class SkelPlatform { Xenon, PS3, GogPC };

// Parses one level, 0 the most detailed. Only PC meshes ship more than one; every
// level shares the skeleton. `pos` points at the native tail (a word before bounds on PC).
// `pkg`/`lk` resolve the material refs; pass null for synthetic tests.
bool read_skeletal_mesh(const uint8_t* data, size_t size, size_t pos, Package* pkg, Linker* lk,
                        SkelMesh* out, std::string* error, SkelPlatform platform = SkelPlatform::Xenon,
                        uint32_t level = 0);
bool load_skeletal_mesh(Linker& lk, Object* mesh, SkelMesh* out, std::string* error,
                        SkelPlatform platform = SkelPlatform::Xenon, uint32_t level = 0);
// Gives a mesh that was read without its package what only the package knows: its name, those of the bones and
// the materials. The export must still be readable. Then `mesh` is what load_skeletal_mesh gives.
bool name_skeletal_mesh(Linker& lk, Object* object, SkelMesh* mesh);
// Decode the native skeleton prefix without allocating render geometry.
bool load_skeletal_bind_pose(Linker& lk, Object* mesh, SkelMesh* out, std::string* error);

// The triangles that a PC mesh keeps after its last level. `pos` as above.
bool read_bone_triangles(const uint8_t* data, size_t size, size_t pos, std::vector<BoneTriangles>* out,
                         std::string* error);

// Bind-pose world transform of every bone, in skeleton order.
void skel_bind_world(const SkelMesh& mesh, std::vector<BoneXform>* out);

// Adds the weighted skin-matrix positions of one vertex. `skin` holds
// animated_world * inverse(bind_world) per bone. Weights are normalised by
// their sum when it is not 255.
// Render-only query: identical position arithmetic, without discarded normals.
Vec3 skin_vertex_position(const SkelVertex& vertex, const std::vector<Mat4>& skin);

void skin_vertex(const SkelVertex& vertex, const std::vector<Mat4>& skin, Vec3* out_pos,
                 Vec3* out_normal);

}  // namespace amr
