namespace Arena.Pegasus.WorldPainter;

//
// Validates quad data before writing a PSG. The engine's DoQuadTreeLookup always starts at <b>node index 0</b>
// (8238F988): a leaf is detected when (unsigned __int16)m_Children[0] == 0xFFFF (same bits as -1).
// GetAttribData stores the returned slot index in __int16 and uses 8 * index before matching TOC
// (82387890)  -  see MaxDictionarySlotCount. Child indices in m_Children[] are also int16
// (8238F988); the node array must not exceed MaxQuadNodeCount or the engine indexes past the allocation and crashes.
//
public static class WorldPainterQuadTreeValidator
{
    //
    // WorldPainter::LayerMan::GetAttribData assigns DoQuadTreeLookup's return value to an __int16
    // then uses 8 * v11 as a byte offset into streamed dictionary data (82387890). Slot indices
    // >= 32768 truncate to negative int16 values and corrupt that pointer math (access violations with
    // non-canonical addresses). The on-disk field is unsigned __int16, so the builder must not emit more than
    // MaxDictionarySlotCount slots (valid leaf indices 0 .. MaxDictionarySlotCount - 1).
    //
    public const int MaxDictionarySlotCount = 32768;

    //
    // DoQuadTreeLookup uses signed __int16 child indices into m_pRootNode (8238F988).
    // Valid non-leaf children must be in 0 .. MaxQuadNodeCount - 1; larger indices wrap negative and crash.
    //
    public const int MaxQuadNodeCount = 32768;

    //
    // Throws InvalidOperationException if the tree cannot be safely consumed by Skate's traversal.
    //
    // nodes: WPQUAD node array in arena order (root must be index 0).
    // slotCount: WPDICT slot count for this layer.
    // layerGuidHex: Optional prefix for error messages.
    public static void ValidateOrThrow(
        IReadOnlyList<WorldPainterQuadTreeDataBuilder.WorldPainterQuadNode> nodes,
        int slotCount,
        string? layerGuidHex = null)
    {
        ArgumentNullException.ThrowIfNull(nodes);
        string prefix = string.IsNullOrEmpty(layerGuidHex) ? "WorldPainter WPQUAD" : $"Layer {layerGuidHex}";

        if (nodes.Count == 0)
            throw new InvalidOperationException($"{prefix}: quad tree has zero nodes (engine requires at least one).");

        if (nodes.Count > MaxQuadNodeCount)
            throw new InvalidOperationException(
                $"{prefix}: {nodes.Count} quad nodes exceed engine limit {MaxQuadNodeCount}. " +
                "DoQuadTreeLookup indexes the node array with signed int16; more nodes corrupt indices and crash.");

        if (slotCount > MaxDictionarySlotCount)
            throw new InvalidOperationException(
                $"{prefix}: WPDICT has {slotCount} slots; Skate stores the quadtree dictionary index in int16 after lookup " +
                $"(max safe slot count {MaxDictionarySlotCount}). Fewer unique (Lo,Hi) pairs per tile are required.");

        int n = nodes.Count;

        for (int i = 0; i < n; i++)
        {
            var node = nodes[i];
            bool leaf = node.Child0 == -1;

            if (leaf)
            {
                if (node.Child1 != -1 || node.Child2 != -1 || node.Child3 != -1)
                    throw new InvalidOperationException(
                        $"{prefix}: node[{i}] is a partial leaf (child0=-1 but other children are not -1).");

                // Retail tiles (e.g. DIST_University) use 0xFFFF on leaves for "void": DoQuadTreeLookup returns 65535, then
                // GetAttribData stores the result in __int16 -> -1 and returns 0 without indexing WPDICT.
                if (node.DictionaryLookup == WorldPainterQuadTreeDataBuilder.InternalNodeDictionaryLookup)
                    continue;

                if (node.DictionaryLookup >= slotCount)
                    throw new InvalidOperationException(
                        $"{prefix}: leaf node[{i}] dictionary index {node.DictionaryLookup} is >= WPDICT slot count {slotCount} (GetAttribData OOB deref).");
            }
            else
            {
                if (node.DictionaryLookup != WorldPainterQuadTreeDataBuilder.InternalNodeDictionaryLookup)
                    throw new InvalidOperationException(
                        $"{prefix}: internal node[{i}] must use dictionary 0xFFFF (internal); got {node.DictionaryLookup}.");

                foreach (var (ch, idx) in new[] { (node.Child0, 0), (node.Child1, 1), (node.Child2, 2), (node.Child3, 3) })
                {
                    if (ch < 0 || ch >= n)
                        throw new InvalidOperationException(
                            $"{prefix}: internal node[{i}] child{idx}={ch} is out of range [0,{n}) (DoQuadTreeLookup OOB on m_pRootNode[child]).");
                    if (ch == i)
                        throw new InvalidOperationException(
                            $"{prefix}: internal node[{i}] child{idx} references itself — DoQuadTreeLookup would loop forever or crash.");
                }
            }
        }

        // Engine always begins traversal at node 0 (see 8238F988: v7 = 0).
        var seen = new bool[n];
        var q = new Queue<int>();
        q.Enqueue(0);
        seen[0] = true;
        while (q.Count > 0)
        {
            int i = q.Dequeue();
            var node = nodes[i];
            if (node.Child0 == -1)
                continue;
            foreach (short ch in new[] { node.Child0, node.Child1, node.Child2, node.Child3 })
            {
                if (!seen[ch])
                {
                    seen[ch] = true;
                    q.Enqueue(ch);
                }
            }
        }

        for (int i = 0; i < n; i++)
        {
            if (!seen[i])
                throw new InvalidOperationException(
                    $"{prefix}: node[{i}] is not reachable from root index 0; engine only walks from node 0, so this is a logic bug.");
        }
    }
}
