using System.Runtime;
using Arena.Format;
using Arena.Texture;

namespace Arena.Build;

//
// Releases retained static and registry memory after a full tile build / DIST pack so the WinForms
// process does not keep gigabytes of LOH arrays and allocator tables alive until exit.
//
public static class BuildMemory
{
    //
    // Frees per-build caches (deduped texture bytes, ID allocator, write locks) without running a
    // blocking full-heap compact. Safe to call immediately as the last step of
    // TileBuildPipeline.Build so the app can log "Done" and proceed to
    // DistPackRunner without a multi-minute stop-the-world GC.
    //
    public static void ReleaseBuildWorkingSet(TextureDeduplicationRegistry? textureDeduper)
    {
        textureDeduper?.ReleaseExportedPayloadBytes();
        ArenaUniqueIdAllocator.Reset();
        GlbTextureAutoBuilder.ClearOutputWriteLocksCache();
    }

    //
    // Same as ReleaseBuildWorkingSet plus TryCompactManagedHeap.
    // Prefer calling ReleaseBuildWorkingSet after the PSG build and
    // TryCompactManagedHeap once at the end of a session (e.g. after pack) to avoid
    // blocking the UI thread for minutes between "build finished" and DIST packing.
    //
    public static void ReleaseAfterBuildPhase(TextureDeduplicationRegistry? textureDeduper)
    {
        ReleaseBuildWorkingSet(textureDeduper);
        TryCompactManagedHeap();
    }

    //
    // Encourages the runtime to return large-object heap segments to the OS after heavy mesh/nav work.
    //
    public static void TryCompactManagedHeap()
    {
        GCSettings.LargeObjectHeapCompactionMode = GCLargeObjectHeapCompactionMode.CompactOnce;
        try
        {
            GC.Collect(GC.MaxGeneration, GCCollectionMode.Aggressive, blocking: true, compacting: true);
            GC.WaitForPendingFinalizers();
            GC.Collect(GC.MaxGeneration, GCCollectionMode.Aggressive, blocking: true, compacting: true);
        }
        finally
        {
            GCSettings.LargeObjectHeapCompactionMode = GCLargeObjectHeapCompactionMode.Default;
        }
    }
}
