using System.Linq;
using System.Numerics;
using Arena.Collision;
using Arena.Collision.ClusteredMesh;
using Arena.Collision.Serialization;
using Arena.Platforms.Common;
using Arena.Pegasus.Collision;
using Arena.Pegasus.Mesh;
using Arena.Format;
using Arena.Platforms.Xbox.Pegasus.Mesh;
using Arena.Platforms.Xbox.Rx2;
using Arena.Mesh;

namespace Arena.Build;

//
// The one new thing: a GLB -> single merged DMO model .rx2 builder. Wires the existing mesh graphics
// builders and the collision pipeline into ONE arena (the 25-object stock DMO layout) alongside the
// gameplay (grinds/grabs), physics (Assembly) and self-descriptor (DMOData) objects, using the
// deterministic DmoWiringBuilder for subrefs/TOC and DmoRX2Composer +
// GeneralArenaBuilder to emit  -  the same writer every other arena goes through.
//
// Returns the arena spec + the model's asset GUID (its m_uiGuidInstance), which the world
// sim census then references to place the object.
//
public static class DmoModelBuilder
{
    // Compact DMO vertex stride (matches VertexDescriptorBuilder.BuildDmoLayout):
    // FLOAT16_4 position(8) + FLOAT16_2 uv(4) + DEC3N_V binormal(4) + DEC3N_V tangent(4) = 20.
    private const int DmoVertexStride = 20;

    // DMO dict indices (fixed stock order  -  see DmoRX2Composer.StockObjectOrder).
    private const uint DVersion = 0, DMat = 1, DDmoData = 2, DInstance = 3,
        DVbBase = 4, DVb = 5, DIbBase = 6, DIb = 7, DOpti = 8, DVDesc = 9, DMeshHelper = 10,
        DRModel = 11, DEmbedded = 12, DHotPoint = 13, DSpline = 14, DGrab = 15,
        DCollModel = 16, DVolume = 17, DMappedA = 18, DClustered = 19, DMappedB = 20,
        DAssemblyDef = 21, DBitTable = 22, DAssembly = 23, DToc = 24;

    // PlacementOffset is the authored world-space center that was removed to
    // make the model local/origin-centered; the world sim census must translate by it to place the model
    // back where it was authored (physics + visual + collision + grab all stay aligned).
    public sealed record Result(ArenaSpec Spec, ulong AssetGuid, Vector3 BBoxMin, Vector3 BBoxMax,
        Vector3 PlacementOffset, ulong ModelGuid);

    // The DMO material class (Attributor material path). Stock object-dropper DMOs ship
    // dynamicobject.default (a dynamic rigid-body object); static world geometry uses
    // environment.default. A DMO MUST be dynamicobject or the engine treats it as static
    // terrain and never registers it as a droppable model.
    private const string DmoMaterialPath = "dynamicobject.default";

    // The two fixed identity constants shared by every stock DMO name chain
    // (…_0x2c70102000010000:0x2c70178e000300XX:0x<T03>:0x<T07>::0x<T07>). A is constant across all 104
    // stock DMOs; B's low byte (XX) is a CATEGORY INDEX the engine uses to index a bounded array
    // (recomp sub_82BF4498: key = array[index]). A placeholder like 0xff is OUT OF RANGE -> the lookup
    // returns garbage -> the DMO-id-collection vector runs to 16,777,216 and OOM-crashes on dropper load
    // (CRASH A: sub_82C76BA8). It MUST be a valid in-range category (stock box = 0x24). NOT arbitrary.
    private const ulong DmoIdentityConstA = 0x2c70102000010000UL;
    private const ulong DmoIdentityConstB = 0x2c70178e00030024UL;

    // Build the DMO model arena from one GLB's mesh (mesh) + collision
    // (collision) inputs. Gameplay defaults to grinds+grabs on the object's top
    // edges (cube-style); physics is a single-box rigid body.
    public static Result Build(IMeshPsgInput mesh, ICollisionInput collision, string name,
        float granularity = 0f, bool bare = false, DmoPhysics? physics = null, int colliderResolution = 0,
        Arena.Collision.DmoGameplayInput? gameplayInput = null)
    {
        var phys = physics ?? DmoPhysics.Default;
        var part = mesh.Parts[0];
        int numIndices = part.IndexData.Length / 2;
        int vertexCount = part.VertexData.Length / MeshVertexPacker.Stride;
        var (wmin, wmax) = (mesh.BoundsMin, mesh.BoundsMax);
        Vector3 worldMin = new(wmin.X, wmin.Y, wmin.Z), worldMax = new(wmax.X, wmax.Y, wmax.Z);

        // Do NOT recenter to origin. Stock dropper DMOs keep their AUTHORED frame  -  X/Z centered, base near
        // y=0, mesh extends UP (e.g. newspaperbin bbox y −0.01..1.302). The dropper places the model's origin
        // at the cursor, so a base-at-origin frame sits the object ON the ground; recentering to the bbox
        // CENTER put the cube's middle at the cursor (half-buried) and, more importantly, diverged from every
        // stock DMO's authoring. The recenter previously existed so a world-census placement could re-apply
        // the offset  -  but that census is disabled for dropper objects (dropper-only), so recentering is both
        // pointless and non-stock. Keep the mesh + collision in the GLB-authored frame (offset = 0). The GLB
        // cube is already X/Z centered with its base at y=0.
        Vector3 offset = Vector3.Zero;
        Vector3 vmin = worldMin, vmax = worldMax;
        var bmin = (vmin.X, vmin.Y, vmin.Z); var bmax = (vmax.X, vmax.Y, vmax.Z);
        byte[] vtx = PackDmoVertices(RecenterPositions(part.VertexData, offset));
        byte[] idx = part.IndexData;
        collision = RecenterCollision(collision, offset);

        //  Self-contained parkasset DMO id namespace (PROVEN from stock DMO_Boxes recipe, 2026-08-12) 
        // Every stock self-registering droppable (79 of them in stock _000, e.g. newspaperbin2) mints its
        // id pair as:
        // arenaId (T07) = 0x2C701707_00XXXXXX      (filename = 0x<arenaId>.rx2; InstanceData m_uiGuidLocal)
        // modId   (T03) = arenaId ^ 0x0000000400000000   (identical EXCEPT the type nibble: 07 -> 03)
        // i.e. modId and arenaId differ by exactly ONE nibble. Verified across ALL 6 stock 2c7017 DMO_Boxes
        // (and all 79 stock 2c701707 arenas): xor(mod,arena) == 0x0000000400000000 for every single one.
        // The park editor + object-dropper DERIVE the modId from the arenaId by that nibble swap  -  they do
        // NOT table-look-it-up. If the two are unrelated hashes (the cube's old bug: arena=5b892e…,
        // mod=f14989…, xor=random), the derive yields a modId that names no loaded arena, so the arenaId's
        // Sk8::Dmo::SimManager census entry is never backed by a live cAsset -> dangling pointer ->
        // RegArena AV on park load (the ~100h crash). So the pair MUST be minted in this namespace, in
        // lockstep  -  never as two independent hashes. Consequence: the object is fully self-contained and
        // needs NO dmo_models / fe_park_demo_models vault row (stock 2c7017 droppables ship none), because
        // the id mapping is derivable rather than table-driven.
        //
        // byte4 (bits 24-31) stays 0x00 (matches every stock 2c701707 arena); byte5 (bits 16-23) is forced
        // >= 0x80 so our custom low range is disjoint from all stock arenas (stock byte5 ∈ {03,05,06,0f,11,2f}).
        uint dmoLow = 0x00800000u | (uint)(Arena.Lookup8Hash.HashString("dmo_id_" + name) & 0x007FFFFF);
        ulong assetGuid = ArenaUniqueIdAllocator.AcquireGuid64(0x2C70170700000000UL | dmoLow);
        // T03 = the dropper model id, derived from the FINAL arenaId (post-allocator) so the pair stays in
        // lockstep even in the (collision) case where the allocator probed a different value.
        ulong modelGuid = assetGuid ^ 0x0000000400000000UL;
        string identityName = BuildDmoIdentityName(name, modelGuid, assetGuid);
        ulong matNameGuid = RenderMaterialDataBuilder.ComputeNameChannelGuid(mesh.MaterialName);

        //  object-set + dict-index layout 
        // BARE (default): match the stock "cardboard box" cube DMO byte-for-byte  -  21 objects, NO
        // gameplay (EmbeddedData/HotPoint/Spline/Grab). A bare droppable cube is exactly what stock
        // ships; adding the 4 gameplay objects + their subref wiring is what deserializes with a bad
        // buffer pointer (guest 0x1FFF8) and crashes the DMO model build during dropper instantiation.
        // FULL: the 25-object layout with grinds/grabs (kept for later, once bare loads clean).
        // Authored gameplay (from a DMO_<name>.gameplay.json sidecar) overrides the default bbox-edge
        // grinds/grabs. Empty authored set (marked DMO but no rails drawn) => bare (not grindable);
        // no sidecar (gameplayInput == null) => default bbox gameplay (unchanged).
        bool hasAuthored = gameplayInput != null && (gameplayInput.Grinds.Count + gameplayInput.Grabs.Count) > 0;
        bool gp = !bare && (gameplayInput == null || hasAuthored);
        uint dEmbedded = 0;  // InstanceData m_pEmbedded (dict 12 full, 0/NULL bare)
        uint dCollModel, dVolume, dMappedA, dClustered, dMappedB, dAssemblyDef, dBitTable, dAssembly, dToc;
        if (gp)
        {
            dEmbedded = 12;
            dCollModel = 16; dVolume = 17; dMappedA = 18; dClustered = 19; dMappedB = 20;
            dAssemblyDef = 21; dBitTable = 22; dAssembly = 23; dToc = 24;
        }
        else
        {
            // 21-object cardboard layout: everything after RenderModelData(11) shifts down by 4.
            dCollModel = 12; dVolume = 13; dMappedA = 14; dClustered = 15; dMappedB = 16;
            dAssemblyDef = 17; dBitTable = 18; dAssembly = 19; dToc = 20;
        }

        //  gameplay (grinds/grabs)  -  counts drive the wiring 
        // Authored grabs = one per straight EDGE of each grind/grab loop (a rectangle loop => 4 grabs), with
        // per-edge outward approach vectors. Computed ONCE here so the wiring counts match the built grabs.
        var grabEdges = hasAuthored
            ? CubeDmoGameplayBuilder.BuildGrabEdges(gameplayInput!, (vmin + vmax) * 0.5f)
            : null;
        var counts = gp
            ? (hasAuthored
                ? (H: 0, S: gameplayInput!.Grinds.Count, G: grabEdges!.Count)
                : ProbeGameplayCounts(collision, vmin, vmax))
            : (H: 0, S: 0, G: 0);
        var layout = DmoWiringBuilder.BuildSubrefs(counts.H, counts.S, counts.G,
            assemblyDefinitionDictIndex: dAssemblyDef);
        var gameplay = gp
            ? (hasAuthored
                ? CubeDmoGameplayBuilder.BuildAuthored(gameplayInput!, grabEdges!, (vmin + vmax) * 0.5f, layout, assetGuid)
                : CubeDmoGameplayBuilder.Build((vmin + vmax) * 0.5f, (vmax - vmin) * 0.5f, layout, assetGuid))
            : CubeDmoGameplayBuilder.BuildBare();

        //  collision hierarchy: Volume->MappedArrayA->[ClusteredMesh, MappedArrayB(boxes)] 
        var pipeline = ClusteredMeshPipeline.BuildComplete(collision.Vertices, collision.Faces, true);
        // granularity==0 (the Build default) makes the cluster quantizer compute (int)(v/0f) = int.MinValue
        // for every non-zero coord  -  the 16-bit path overflows/throws and ClusterBinarySerializer falls back
        // to 32-bit, writing 0x80000000 for every collision vertex. At runtime dequant (int*granularity=NaN/0)
        // collapses all collision triangles to a point -> no working triangle collision. Stock DMO clusterParams
        // granularity = 0x3A83126F = 0.001f. Mirror the CollisionPsgComposer guard (which the direct DMO
        // serialize call bypasses): pick the optimal granularity when none was supplied. PROVEN vs stock bytes.
        float cmeshGranularity = granularity > 0f
            ? granularity
            : Arena.Collision.Compression.DetermineOptimalGranularity.Execute(collision.Vertices);
        byte[] cmesh = ClusteredMeshBinarySerializer.Serialize(pipeline, cmeshGranularity, false, null);
        // MappedArray-B collision: one AABB box (default, byte-faithful) or a voxel decomposition into
        // multiple boxes that hug the mesh (colliderResolution > 0). This is what a dynamic DMO actually
        // collides as (verified vs na_zd: no dynamic mesh-mesh; the box primitives collide).
        SimpleMappedArrayBuilder.Box[] colliderBoxes;
        if (colliderResolution > 0)
            colliderBoxes = Arena.Collision.BoxDecomposer.Decompose(collision.Vertices, collision.Faces, colliderResolution)
                .Select(b => SimpleMappedArrayBuilder.Box.AxisAligned(b.Center, b.Half)).ToArray();
        else
            colliderBoxes = new[] { SimpleMappedArrayBuilder.Box.AxisAligned((vmin + vmax) * 0.5f, (vmax - vmin) * 0.5f) };
        byte[] boxArray = SimpleMappedArrayBuilder.Build(colliderBoxes, vmin, vmax);
        byte[] aggArray = BuildAggregateMappedArray(new[] { dClustered, dMappedB }, Vector3.Zero, Vector3.Zero);
        byte[] volume = BuildAggregateVolume(dMappedA);

        //  physics 
        // COM = the object's REAL centroid (computed from the collision mesh at build time), NOT the AABB
        // centre and NOT the stock barrier template's baked (0,0.228,0). A lopsided/tall object whose COM is
        // left near the floor behaves as a bottom-heavy weeble and self-uprights; the true centroid lets it
        // tip and stay down. In the same authored frame as the collision/boxes (offset = 0).
        Vector3 com = MeshCentroid(collision.Vertices, collision.Faces, vmin, vmax);
        byte[] assemblyDef = phys.BuildAssemblyDefinition(
            volumeDictIndex: dVolume, cullingTableDictIndex: dBitTable,
            halfExtents: (vmax - vmin) * 0.5f, comOffset: com);
        byte[] bitTable = BitTableBuilder.Build(1);
        byte[] assembly = AssemblyBuilder.Build(definitionDictIndex: dAssemblyDef, cullingTableDictIndex: dBitTable,
            physicsSubrefBase: layout.PhysicsBase);

        //  DMOData self-descriptor (1 tDMO: identity transform, this model's GUIDs) 
        var dmoSelf = new[]
        {
            // DmoData self-entry GUIDs (verified byte-for-byte vs stock dmo_boxes rx2, 2026-08-11):
            // m_uiGuid         = model's own global id  -  a per-object DISTINCT deterministic hash (OK).
            // m_uiGuidLocal    = the SIM-MODEL / CATEGORY id. NOT per-object  -  ALL stock boxes share
            // 0x2c70178e00030024 (== DmoIdentityConstB == the ComponentName chain
            // B-element). It is read at obj+104 by GetSimModelIDFromInstanceID to bind
            // the placed DMO to its sim-model. A per-object hash here resolves to no
            // registered sim-model -> the model never binds (CRASH-A / silent skip).
            // MUST equal the chain B-element (DmoIdentityConstB).
            // m_uiGuidInstance = assetGuid (= filename / arenaId, the registration key).
            new DataModelObjectBuilder.DmoModelEntry(
                Matrix4x4.Identity, vmin, vmax,
                Guid: Arena.Lookup8Hash.HashString("dmo_model_guid_" + name),
                GuidLocal: DmoIdentityConstB,
                GuidInstance: assetGuid, Name: identityName),
        };

        //  graphics (mesh builders at DMO dict indices) 
        // Force the DMO material class (dynamicobject.default) regardless of the GLB's authored material
        // path (flat-world cubes come in as environment.default = static terrain, which never registers
        // as a droppable DMO).
        byte[] material = RenderMaterialDataBuilder.BuildGameCompatible(
            mesh.MaterialName, mesh.TextureChannelOverrides, matNameGuid, DmoMaterialPath,
            mesh.ChannelConfig, ArenaPlatform.Xbox360);
        // InstanceData m_uiGuid = the DMO-registry key (RegDmoModel sub_82586C68 keys the map by model+104 =
        // this value). PROVEN (2nd deep workflow, adversarially verified vs stock rx2 bytes): stock droppers set
        // this to a DISTINCT per-instance hash  -  NOT the modId(T03) and NOT the arenaId(T07). E.g. stock
        // newspaperbin2 m_uiGuid = 0xBB4F7AC26161D942, while its T03 = 2c701703000503d8 and T07 = 2c701707000503d8.
        // It is self-coherent: the loaded rx2 registers under this hash and place-time SpawnStatic (instance+112)
        // resolves the same loaded model, so the exact value only needs to be unique+deterministic. A prior edit
        // set this = modelGuid(T03) based on a "registration key mismatch" theory that the 2nd workflow REFUTED  - 
        // the real dropper root was the missing/USMailBox-clone recipe (flatcubeworld big shipped 0 recipes), not
        // this guid. Restore a distinct bounds-hash to match stock exactly.
        ulong instanceGuid = ArenaUniqueIdAllocator.AcquireGuid64(
            InstanceDataBuilder.ComputeInstanceGuid(bmin, bmax, vertexCount, "dmoinst_" + name));
        // tInstance objId links (verified vs stock DMO barriers): +0xA0 m_pRModel=DRModel,
        // +0xA4 m_pCModel=DCollModel, +0xA8 m_pEmbedded=DEmbedded. Leaving CModel/Embedded NULL (the old
        // bug) left the instance's collision + gameplay unlinked and corrupted arena registration.
        // Bare cube: m_pCModel=12, m_pEmbedded=0 (NULL)  -  byte-matches cardboard's InstanceData links.
        byte[] instance = InstanceDataBuilder.Build(bmin, bmax, vertexCount,
            encodedPtrAt0x80: DRModel, encodedPtrAt0x84: dCollModel, encodedPtrAt0x88: dEmbedded,
            nameSuffix: "_DMO_" + name, instanceGuidOverride: instanceGuid,
            // tInstance.m_uiGuidLocal = the DMO AssetID: this is the link the DMO lookup uses to bind
            // the placed instance to this mesh (stock: tInstance.Local == DMOData.Inst == filename GUID).
            guidLocal: assetGuid,
            // The full stock identity chain  -  the string the engine parses to register this model for
            // the object dropper (carries T03 + T07).
            explicitComponentName: identityName,
            // m_TypeID = kAssetType_Instance_LivingWorld. PROVEN: all stock droppable DMOs (7 categories) use
            // 0x06D051D1; the default 0xACB31C9A (Environment) made ProcessInstanceList treat the cube as static
            // terrain -> never AddPresRegistryAsset'd -> empty render + dropper back-out hang. THE root cause.
            instanceTypeId: 0x06D051D1U,
            // Stock DMO InstanceData ships numStrings=3 with a distinct empty-string + "undefined" table;
            // our 2/all-"undefined" under-declared it and corrupted the LivingWorld registration walk.
            dmoStringTable: true);
        byte[] opti = RenderOptiMeshDataBuilder.Build(bmin, bmax, 0,
            RenderOptiMeshDataBuilder.EncodeMaterialSubref(0),
            DVDesc, DMeshHelper, DIb, DVb, (uint)numIndices,
            (uint)layout.IslandAreaIndex, (uint)layout.IslandAabbIndex);
        // CRITICAL: the mesh-table dict index MUST be DOpti(8) for the DMO layout, NOT the static-mesh
        // default of 7. DmoData at dict slot 2 shifts every render object down by one vs a static mesh,
        // so RenderOptiMeshData lands at 8. The shared RenderModelDataBuilder hardcodes 7 (correct for
        // static PSGs); passing 7 here makes RenderModelData.meshTable[0] point at IndexBuffer(#7) instead
        // of RenderOptiMeshData(#8) -> the renderer walks the mesh table, finds an IndexBuffer, draws
        // nothing (invisible mesh) and later deref's it as a mesh (heap corruption on reload). Stock
        // cardboard writes 8. Verified via PsgInspect: cardboard meshTable[0]=#8, our cube was =#7.
        byte[] rmodel = RenderModelDataBuilder.Build(bmin, bmax, 1, new[] { (int)DOpti }, 1,
            new[] { (bmin, bmax) },
            new[] { ProjectedAreas(vmin, vmax) });

        //  TOC + subrefs 
        // The 5 TOC entries export objects into a guid-keyed GLOBAL registry on arena load. That registry
        // REJECTS DUPLICATE guids (recomp sub_8286B7C0: on guid match it returns the existing entry and does
        // NOT insert). So each TOC entry MUST have a UNIQUE m_uiGuid  -  otherwise the second object of a
        // colliding pair never registers and the model is never enumerated as a droppable DMO (ty==11).
        // The *Subref guids are load-bearing links (materialSubref == material Name-channel guid;
        // instanceSubref == tInstance.m_uiGuid), but the paired *Data guids are registry-key-only (stock uses
        // a DISTINCT value referenced nowhere else). Reusing the subref guid for the Data entry (the old bug)
        // collided TOC[0]==TOC[1] and TOC[2]==TOC[3], so RenderMaterialData + InstanceData never registered.
        ulong materialDataGuid = ArenaUniqueIdAllocator.AcquireGuid64(
            Arena.Lookup8Hash.HashString("dmo_matdata_" + name));
        ulong instanceDataGuid = ArenaUniqueIdAllocator.AcquireGuid64(
            Arena.Lookup8Hash.HashString("dmo_instdata_" + name));
        // TOC[4] DmoData guid: PROVEN vs stock (2026-08-11)  -  every stock box's TOC[4].DmoData guid is a DISTINCT
        // hash, NEVER the arenaId. cProcessArenaAsset::ProcessDMOData (Skate2 @0x832c9f30) registers the DMOData
        // into the SimAssetRegistry keyed by THIS guid (AddSimRegistryAsset(key, kAssetType_DMOData=0x1F)). Passing
        // assetGuid (=arenaId) here keyed the DMOData under the arena's own id -> sim-registry collision. Must be distinct.
        ulong dmoDataGuid = ArenaUniqueIdAllocator.AcquireGuid64(
            Arena.Lookup8Hash.HashString("dmo_dmodata_" + name));
        var tocSpec = DmoWiringBuilder.BuildToc(
            matNameGuid, materialDataGuid, instanceGuid, instanceDataGuid, dmoDataGuid, layout.InstanceIndex);
        byte[] tocBytes = DynamicTocBuilder.Build(tocSpec);

        //  assemble objects in stock order (21 bare / 25 full) 
        var objs = new List<ArenaObjectSpec>(25)
        {
            O(VersionDataBuilder.Build(), RwTypeIds.VersionData),
            O(material, RwTypeIds.RenderMaterialData),
            O(DataModelObjectBuilder.Build(dmoSelf), RwTypeIds.DmoData),
            O(instance, RwTypeIds.InstanceData),
            O(PadTo16(vtx), 0x00010031u),
            // DMOs require FIXED GPU fetch constants (VB=0x13, IB=0x06) at +0x18  -  the engine reads
            // these from disk for dropper DMOs. The static-mesh formula (0x0F/0x05) rendered the cube
            // as a stretched strip; the fixed DMO values fix it (verified across 12 stock DMO rx2 + in-game).
            O(VertexBufferBuilder.Build((uint)PadTo16(vtx).Length, fetchConstant0: 0x13u), RwTypeIds.VertexBuffer),
            O(PadTo16(idx), 0x00010031u),
            O(IndexBufferBuilder.Build((uint)numIndices, fetchConstant0: 0x06u), RwTypeIds.IndexBuffer),
            O(opti, RwTypeIds.RenderOptiMeshData),
            O(VertexDescriptorBuilder.BuildDmoLayout(), RwTypeIds.VertexDescriptor),
            O(MeshHelperBuilder.Build(DIb, DVb), RwTypeIds.MeshHelper),
            O(rmodel, RwTypeIds.RenderModelData),
        };
        // Gameplay objects (EmbeddedData/HotPoint/Spline/Grab) exist ONLY in the full layout. The stock
        // cardboard cube (bare) omits all four  -  RenderModelData is followed directly by CollisionModelData.
        if (gp)
        {
            objs.Add(O(gameplay.EmbeddedData, RwTypeIds.EmbeddedData));
            objs.Add(O(gameplay.HotPointData, RwTypeIds.HotPointData));
            objs.Add(O(gameplay.SplineData, RwTypeIds.SplineData));
            objs.Add(O(gameplay.GrabData, RwTypeIds.GrabData));
        }
        // DMO CollisionModelData: m_iNumMeshes=-1 sentinel + m_pMeshTable=Assembly dict index.
        // SpawnStatic ONLY spawns a DMO whose CModel has this; the 20-byte trigger variant is skipped.
        objs.Add(O(CollisionModelDataBuilder.BuildDmo(dAssembly), RwTypeIds.CollisionModelData));
        objs.Add(O(volume, RwTypeIds.Volume));
        objs.Add(O(aggArray, RwTypeIds.SimpleMappedArray));
        objs.Add(O(cmesh, RwTypeIds.ClusteredMesh));
        objs.Add(O(boxArray, RwTypeIds.SimpleMappedArray));
        objs.Add(O(assemblyDef, 0x00040007));
        objs.Add(O(bitTable, RwTypeIds.BitTable));
        objs.Add(O(assembly, 0x00040006));
        objs.Add(O(tocBytes, RwTypeIds.TableOfContents));
        _ = dToc;

        var spec = DmoRX2Composer.Compose((uint)(assetGuid & 0xFFFFFFFF), objs,
            CollisionPsgTypeRegistryX360(), tocSpec, new ArenaSubrefSpec(layout.Records));
        return new Result(spec, assetGuid, vmin, vmax, offset, modelGuid);
    }

    // Build the stock DMO identity chain string:
    // <xx>_DMO_GLBL_<CamelName>_0x<A>:0x<B>:0x<T03>:0x<T07>::0x<T07>.
    // modelGuid = T03 (the dropper model id = fe_park_demo_models.modelID);
    // assetGuid = T07 (filename/AssetID). xx is a deterministic 2-letter tag
    // (stock varies it per object; not semantically resolved). GRP=GLBL (a global/always-available
    // dropper object). Arena.Dlc.Core parses T03 back out of this exact format  -  keep it in sync.
    public static string BuildDmoIdentityName(string name, ulong modelGuid, ulong assetGuid)
    {
        ulong tag = Arena.Lookup8Hash.HashString("dmo_tag_" + name);
        char a = (char)('a' + (int)(tag % 26));
        char b = (char)('a' + (int)((tag / 26) % 26));
        string camel = char.ToUpperInvariant(name[0]) + (name.Length > 1 ? name.Substring(1) : "");
        return $"{a}{b}_DMO_GLBL_{camel}_0x{DmoIdentityConstA:x16}:0x{DmoIdentityConstB:x16}:" +
               $"0x{modelGuid:x16}:0x{assetGuid:x16}::0x{assetGuid:x16}";
    }

    private static byte[] RecenterPositions(byte[] stride32, Vector3 offset)
    {
        var b = (byte[])stride32.Clone();
        int n = b.Length / MeshVertexPacker.Stride;
        for (int i = 0; i < n; i++)
        {
            int o = i * MeshVertexPacker.Stride;
            float x = System.Buffers.Binary.BinaryPrimitives.ReadSingleBigEndian(b.AsSpan(o + 0, 4)) - offset.X;
            float y = System.Buffers.Binary.BinaryPrimitives.ReadSingleBigEndian(b.AsSpan(o + 4, 4)) - offset.Y;
            float z = System.Buffers.Binary.BinaryPrimitives.ReadSingleBigEndian(b.AsSpan(o + 8, 4)) - offset.Z;
            System.Buffers.Binary.BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(o + 0, 4), x);
            System.Buffers.Binary.BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(o + 4, 4), y);
            System.Buffers.Binary.BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(o + 8, 4), z);
        }
        return b;
    }

    private static ICollisionInput RecenterCollision(ICollisionInput c, Vector3 offset)
    {
        var verts = new Vector3[c.Vertices.Count];
        for (int i = 0; i < verts.Length; i++) verts[i] = c.Vertices[i] - offset;
        return new Glb.CollisionInputFromGlb(verts, c.Faces.ToArray(), null, surfaceId: 290);
    }

    //  helpers 

    // The object's centre of mass in the collision's authored frame, computed at build time.
    // Uses the signed-tetrahedron VOLUME centroid (exact for a watertight solid); if the mesh isn't closed
    // (|signed volume| ≈ 0  -  e.g. an open frame like a catapult) it falls back to the triangle-AREA-weighted
    // centroid, and finally to the AABB centre. This is the point the rigid body integrates rotation about
    // (AssemblyDefinitionBuilder m_inverseBodyLTM)  -  a real centroid stops a tall/lopsided
    // prop from behaving as a bottom-heavy weeble that self-uprights.
    private static Vector3 MeshCentroid(IReadOnlyList<Vector3> verts, IReadOnlyList<(int A, int B, int C)> faces,
        Vector3 vmin, Vector3 vmax)
    {
        Vector3 aabbCenter = (vmin + vmax) * 0.5f;
        if (verts.Count == 0 || faces.Count == 0) return aabbCenter;

        double vol = 0, vx = 0, vy = 0, vz = 0;   // signed-tetrahedron volume centroid (origin-referenced)
        double area = 0, ax = 0, ay = 0, az = 0;  // area-weighted centroid (open-mesh fallback), same pass
        foreach (var (i0, i1, i2) in faces)
        {
            if ((uint)i0 >= (uint)verts.Count || (uint)i1 >= (uint)verts.Count || (uint)i2 >= (uint)verts.Count) continue;
            Vector3 a = verts[i0], b = verts[i1], c = verts[i2];
            double tv = Vector3.Dot(a, Vector3.Cross(b, c)) / 6.0;   // signed volume of tet (a,b,c,origin)
            vol += tv;
            vx += tv * (a.X + b.X + c.X) * 0.25; vy += tv * (a.Y + b.Y + c.Y) * 0.25; vz += tv * (a.Z + b.Z + c.Z) * 0.25;
            double tri = 0.5 * Vector3.Cross(b - a, c - a).Length();
            area += tri;
            ax += tri * (a.X + b.X + c.X) / 3.0; ay += tri * (a.Y + b.Y + c.Y) / 3.0; az += tri * (a.Z + b.Z + c.Z) / 3.0;
        }

        Vector3 ext = vmax - vmin;
        double bboxVol = System.Math.Max((double)ext.X * ext.Y * ext.Z, 1e-9);
        if (System.Math.Abs(vol) > 1e-3 * bboxVol)   // closed solid → true volume centroid
            return new Vector3((float)(vx / vol), (float)(vy / vol), (float)(vz / vol));
        if (area > 1e-9)                              // open shell/frame → area-weighted centroid
            return new Vector3((float)(ax / area), (float)(ay / area), (float)(az / area));
        return aabbCenter;
    }

    private static ArenaObjectSpec O(byte[] data, uint typeId)
    {
        bool align4 = (typeId >= 0x00020000 && typeId <= 0x0002FFFF) || typeId == 0x0001000F
            || (typeId >= 0x00010030 && typeId <= 0x0001003F);
        return new ArenaObjectSpec(data, typeId) { Alignment = align4 ? 4u : 0x10u };
    }

    //
    // Repack the shared stride-32 mesh data (pos float3 @0, TEX0 float2 @12, lm_norm i16x4 @20,
    // tangent dec3n @28) into the compact stride-20 DMO layout that
    // VertexDescriptorBuilder.BuildDmoLayout describes:
    // position FLOAT16_4 @0 (w=1), TEX0 FLOAT16_2 @8, binormal DEC3N_V @12, tangent DEC3N_V @16.
    // The DMO VD has no NORMAL element  -  the shader rebuilds the normal from cross(tangent, binormal),
    // so we decode the source normal (from lm_norm) + tangent (dec3n), emit binormal = cross(N,T), and
    // copy the tangent dec3n verbatim.
    //
    private static byte[] PackDmoVertices(byte[] src)
    {
        int count = src.Length / MeshVertexPacker.Stride;
        var dst = new byte[count * DmoVertexStride];
        for (int i = 0; i < count; i++)
        {
            int s = i * MeshVertexPacker.Stride, d = i * DmoVertexStride;

            // position float3 @0 -> FLOAT16_4 @0. The 4th half (w) MUST be 0.0, not 1.0: every stock DMO
            // (cardboard box etc.) ships position.w = 0 (verified via PsgInspect vs dmo_boxes stock). The
            // X360 dynamicobject vertex shader treats the FLOAT16_4 position's w as a homogeneous term it
            // reconstructs itself; feeding w=1 double-applies it and stretches the model into a giant
            // vertical spike (the "strip" bug). Match stock exactly: w = 0.
            float px = ReadSingleBE(src, s + 0), py = ReadSingleBE(src, s + 4), pz = ReadSingleBE(src, s + 8);
            WriteHalfBE(dst, d + 0, px); WriteHalfBE(dst, d + 2, py);
            WriteHalfBE(dst, d + 4, pz); WriteHalfBE(dst, d + 6, 0f);

            // TEX0 float2 @12 -> FLOAT16_2 @8.
            float u = ReadSingleBE(src, s + 12), v = ReadSingleBE(src, s + 16);
            WriteHalfBE(dst, d + 8, u); WriteHalfBE(dst, d + 10, v);

            // Decode source normal (lm_norm i16x4 @20) + tangent (dec3n @28), build binormal = N x T.
            Vector3 n = DecodeLmNormNormal(src, s + 20);
            uint tanBits = System.Buffers.Binary.BinaryPrimitives.ReadUInt32BigEndian(src.AsSpan(s + 28, 4));
            Vector3 t = DecodeDec3n(tanBits);
            // X360 binormal handedness = cross(TANGENT, normal); PS3 uses cross(normal, tangent). The DMO
            // vertex descriptor ships NO NORMAL element  -  the dynamicobject shader reconstructs the normal
            // from tangent+binormal, so the wrong cross order flips the reconstructed normal (inside-out /
            // wrong lighting, degenerate TBN). Per docs/X360_Port_Deltas.md §5.3 + GLBtoDynamicDMO
            // (line 219), X360 = cross(tangent, normal).
            Vector3 bn = Vector3.Cross(t, n);
            bn = bn.LengthSquared() > 1e-12f ? Vector3.Normalize(bn) : Vector3.UnitZ;

            // binormal DEC3N_V @12, tangent DEC3N_V @16 (copy source bits verbatim for exactness).
            System.Buffers.Binary.BinaryPrimitives.WriteUInt32BigEndian(dst.AsSpan(d + 12, 4), PackDec3n(bn));
            src.AsSpan(s + 28, 4).CopyTo(dst.AsSpan(d + 16, 4));
        }
        return dst;
    }

    private static float ReadSingleBE(byte[] b, int o) =>
        System.Buffers.Binary.BinaryPrimitives.ReadSingleBigEndian(b.AsSpan(o, 4));

    private static void WriteHalfBE(byte[] b, int o, float v) =>
        System.Buffers.Binary.BinaryPrimitives.WriteHalfBigEndian(b.AsSpan(o, 2), (Half)v);

    // Inverse of MeshVertexPacker.PackLmNorm: decode the vertex normal from the
    // int16x4 lm_norm slot. Components [2],[3] = Nx,Ny; sign of [1] carries sign(Nz); Nz is
    // reconstructed off the unit sphere.
    private static Vector3 DecodeLmNormNormal(byte[] b, int o)
    {
        short i1 = System.Buffers.Binary.BinaryPrimitives.ReadInt16BigEndian(b.AsSpan(o + 2, 2));
        short i2 = System.Buffers.Binary.BinaryPrimitives.ReadInt16BigEndian(b.AsSpan(o + 4, 2));
        short i3 = System.Buffers.Binary.BinaryPrimitives.ReadInt16BigEndian(b.AsSpan(o + 6, 2));
        float nx = i2 / 32767f, ny = i3 / 32767f;
        float nz = MathF.Sqrt(MathF.Max(0f, 1f - nx * nx - ny * ny));
        if (i1 < 0) nz = -nz;
        var n = new Vector3(nx, ny, nz);
        return n.LengthSquared() > 1e-12f ? Vector3.Normalize(n) : Vector3.UnitY;
    }

    // Inverse of MeshVertexPacker.PackDec3n (11+11+10 signed, x low -> z high).
    private static Vector3 DecodeDec3n(uint bits)
    {
        int ix = (int)(bits & 0x7FF), iy = (int)((bits >> 11) & 0x7FF), iz = (int)((bits >> 22) & 0x3FF);
        if (ix >= 0x400) ix -= 0x800;   // sign-extend 11-bit
        if (iy >= 0x400) iy -= 0x800;
        if (iz >= 0x200) iz -= 0x400;   // sign-extend 10-bit
        return new Vector3(ix / 1023f, iy / 1023f, iz / 511f);
    }

    // Packs a normal/tangent/binormal as dec3n (11+11+10 bits)  -  same encoding as
    // MeshVertexPacker.PackDec3n (private there, duplicated here for the DMO binormal).
    private static uint PackDec3n(Vector3 n)
    {
        float nx = Math.Clamp(n.X, -1f, 1f), ny = Math.Clamp(n.Y, -1f, 1f), nz = Math.Clamp(n.Z, -1f, 1f);
        int ix = (int)MathF.Round(nx * 1023f) & 0x7FF;
        int iy = (int)MathF.Round(ny * 1023f) & 0x7FF;
        int iz = (int)MathF.Round(nz * 511f) & 0x3FF;
        return (uint)((iz << 22) | (iy << 11) | ix);
    }

    private static byte[] PadTo16(byte[] b)
    {
        int p = (b.Length + 15) & ~15;
        if (p == b.Length) return b;
        var o = new byte[p]; b.CopyTo(o, 0); return o;
    }

    // A 96-byte aggregate Volume (type 6) referencing a child object by dict index (stock
    // Volume(17): identity transform, type=6, childDictIndex, flags=1).
    public static byte[] BuildAggregateVolume(uint childDictIndex, uint surfaceId = 0)
    {
        var b = new byte[96];
        WriteF(b, 0x00, 1); WriteF(b, 0x14, 1); WriteF(b, 0x28, 1); // identity diagonal
        WriteU(b, 0x40, 6);                 // VOLUME_TYPE_AGGREGATE
        WriteU(b, 0x44, childDictIndex);    // child (dict index)
        WriteU(b, 0x58, surfaceId);         // surfaceID (0xC0 on aggregate-array children, 0 on root)
        WriteU(b, 0x5C, 1);                 // m_flags
        return b;
    }

    // A SimpleMappedArray holding N aggregate-Volume children (each references a child object
    // by dict index)  -  the DMO's MappedArray-A that groups ClusteredMesh + the box MappedArray-B.
    public static byte[] BuildAggregateMappedArray(uint[] childDictIndices, Vector3 bmin, Vector3 bmax)
    {
        int n = childDictIndices.Length;
        var header = new byte[0x40];
        WriteF(header, 0x00, bmin.X); WriteF(header, 0x04, bmin.Y); WriteF(header, 0x08, bmin.Z);
        WriteF(header, 0x10, bmax.X); WriteF(header, 0x14, bmax.Y); WriteF(header, 0x18, bmax.Z);
        WriteU(header, 0x24, NumTagBits(n));                          // m_numTagBits
        WriteU(header, 0x28, (uint)n);                                // m_numVolumes
        WriteU(header, 0x30, 0x40);                                   // m_volumes offset
        var blob = new List<byte>(header);
        foreach (uint c in childDictIndices) blob.AddRange(BuildAggregateVolume(c, surfaceId: 0xC0));
        return blob.ToArray();
    }

    private static (float X, float Y, float Z) ProjectedAreas(Vector3 mn, Vector3 mx)
    {
        Vector3 e = mx - mn;
        return (e.Y * e.Z, e.X * e.Z, e.X * e.Y);
    }

    private static (int H, int S, int G) ProbeGameplayCounts(ICollisionInput c, Vector3 mn, Vector3 mx)
        => (0, 4, 4); // cube-style: 4 top-edge grinds + 4 top-edge grabs, no hotpoints

    private static uint NumTagBits(int numVolumes)
    {
        uint v = (uint)(numVolumes + 1), bits = 0;
        while (v > 0) { bits++; v >>= 1; }
        return bits;
    }

    private static void WriteU(byte[] b, int o, uint v) =>
        System.Buffers.Binary.BinaryPrimitives.WriteUInt32BigEndian(b.AsSpan(o, 4), v);
    private static void WriteF(byte[] b, int o, float v) =>
        System.Buffers.Binary.BinaryPrimitives.WriteSingleBigEndian(b.AsSpan(o, 4), v);

    // The 63-entry X360 DMO type registry (stock order; 0x00010034 dropped by the writer).
    private static uint[] CollisionPsgTypeRegistryX360() => new uint[]
    {
        0x00000000,0x00010030,0x00010031,0x00010032,0x00010033,0x00010034,0x00010010,0x00EB0000,
        0x00EB0001,0x00EB0003,0x00EB0004,0x00EB0005,0x00EB0006,0x00EB000A,0x00EB000D,0x00EB0019,
        0x00EB0007,0x00EB0008,0x00EB000C,0x00EB0009,0x00EB000B,0x00EB000E,0x00EB0011,0x00EB000F,
        0x00EB0010,0x00EB0012,0x00EB0022,0x00EB0013,0x00EB0014,0x00EB0015,0x00EB0016,0x00EB001A,
        0x00EB001C,0x00EB001D,0x00EB001B,0x00EB001E,0x00EB001F,0x00EB0021,0x00EB0017,0x00EB0020,
        0x00EB0024,0x00EB0023,0x00EB0025,0x00EB0026,0x00EB0027,0x00EB0028,0x00EB0029,0x00EB0018,
        0x00EC0010,0x00010000,0x00010002,0x000200EB,0x000200EA,0x000200E9,0x00020081,0x000200E8,
        0x00080002,0x00080001,0x00080006,0x00080003,0x00080004,0x00040006,0x00040007,0x0001000F,
    };
}
