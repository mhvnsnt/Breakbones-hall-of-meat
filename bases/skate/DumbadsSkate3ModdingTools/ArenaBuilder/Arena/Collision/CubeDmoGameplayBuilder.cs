using System.Linq;
using System.Numerics;
using Arena.Pegasus.Collision;
using Arena.Platforms.Xbox.Rx2;
using Arena.Format;

namespace Arena.Collision;

// Authored DMO gameplay (from a DMO_<name>.gameplay.json sidecar). Grind rails + grab edges
// are polylines in the DMO's local game frame, the same frame as its mesh/collision.
public sealed record DmoGameplayInput(
    IReadOnlyList<IReadOnlyList<Vector3>> Grinds,
    IReadOnlyList<IReadOnlyList<Vector3>> Grabs);

//
// Generates gameplay content for a cube DMO (grind splines, grab volumes, hotpoints) plus the EmbeddedData
// aggregate that ties them to the arena subref table. Cross-ref wiring (which subref each atom points at)
// comes from DmoWiringBuilder and is validated byte-exact; the grab/grind shapes here are the cube's edges
// (content, not structure).
//
// Default cube layout: the 4 top edges become both grind splines and grab volumes (grindable + grabbable
// along the top), no hotpoints. Counts: S = G = 4, H = 0.
//
public static class CubeDmoGameplayBuilder
{
    // tGrab.m_Flags value every stock grabbable/vaultable DMO ships (0x3E4 = 996, verified across
    // stock dmo_barriers). Flags=0 disables grab/vault: object is un-grabbable in-game.
    private const uint StockGrabFlags = 996;

    // The built gameplay objects + the EmbeddedData aggregate + the counts the wiring needs.
    public sealed record Result(
        byte[] HotPointData,
        byte[] SplineData,
        byte[] GrabData,
        byte[] EmbeddedData,
        int NumHotpoints,
        int NumSplines,
        int NumGrabs);

    //
    // Build the cube's gameplay objects + EmbeddedData, wiring the atoms to the subref indices in
    // layout (from DmoWiringBuilder.BuildSubrefs; must have matching H/S/G counts).
    //
    public static Result Build(Vector3 center, Vector3 halfExtents, DmoSubrefLayout layout,
        ulong arenaId, ulong grabAttribClassKey = 0, ulong grabAttribInstanceKey = 0)
    {
        // Top face corners (y = +halfExtents): cube vertex bit order x=1,y=2,z=4, indices 2,3,6,7.
        Vector3 C(int i) => center + new Vector3(
            (i & 1) == 0 ? -halfExtents.X : halfExtents.X,
            (i & 2) == 0 ? -halfExtents.Y : halfExtents.Y,
            (i & 4) == 0 ? -halfExtents.Z : halfExtents.Z);
        var topEdges = new (Vector3 A, Vector3 B)[]
        {
            (C(2), C(3)), (C(3), C(7)), (C(7), C(6)), (C(6), C(2)),
        };

        // Grind splines: one 2-point spline per top edge.
        var splines = new List<IReadOnlyList<Vector3>>(topEdges.Length);
        foreach (var e in topEdges) splines.Add(new[] { e.A, e.B });
        byte[] splineData = SplineDataBuilder.Build(splines, out int numSplines, arenaId);

        // Grab volumes: one grab per top edge, bbox around the edge, spline = the edge.
        // Each grab must carry exactly one approach vector: stock invariant is
        // m_uiNumApproachVectors == m_uiNumGrabs (barriers 6/6, boxes 16/16) with a non-null m_pAVArray.
        // An empty AV array (numAV=0, m_pAVArray=NULL) is what crashed the RB-grab interactable-object query:
        // the physics grab query reads a per-grab approach vector and, with the array absent, dereferenced
        // garbage. The approach vector is the horizontal outward unit direction the skater approaches from
        // (Y=0); stock barriers ship pure-horizontal AVs like (0,0,1)/(1,0,0), not tilted.
        var grabs = new List<GrabDataBuilder.Grab>(topEdges.Length);
        foreach (var e in topEdges)
        {
            Vector3 mn = Vector3.Min(e.A, e.B) - new Vector3(0.05f);
            Vector3 mx = Vector3.Max(e.A, e.B) + new Vector3(0.05f);
            var sp = new[] { new Vector4(e.A, 0f), new Vector4(e.B, 0f) };

            Vector3 mid = (e.A + e.B) * 0.5f;
            Vector3 outH = new Vector3(mid.X - center.X, 0f, mid.Z - center.Z);
            outH = outH.LengthSquared() > 1e-6f ? Vector3.Normalize(outH) : new Vector3(0f, 0f, 1f);
            Vector3 avDir = outH; // approach vector is the horizontal outward direction (stock is Y=0, e.g. (0,0,1))
            var av = new[] { new Vector4(avDir, 0f) };

            grabs.Add(new GrabDataBuilder.Grab(
                mn, mx, grabAttribClassKey, grabAttribInstanceKey,
                SplinePoints: sp, ApproachPoints: Array.Empty<Vector4>(), ApproachVectors: av,
                Flags: StockGrabFlags, Type: 0));
        }
        byte[] grabData = GrabDataBuilder.Build(grabs);

        // No hotpoints for the cube.
        byte[] hotPointData = HotPointDataBuilder.BuildEmpty();

        int h = 0, s = numSplines, g = grabs.Count;

        // EmbeddedData atoms point at the subref indices the layout assigned for each element.
        var hotSub = Range(layout.HotpointBase, h);
        var splSub = Range(layout.SplineBase, s);
        var grbSub = Range(layout.GrabBase, g);
        byte[] embedded = EmbeddedDataBuilder.Build(hotSub, splSub, grbSub);

        return new Result(hotPointData, splineData, grabData, embedded, h, s, g);
    }

    // One grab volume: the straight EDGE it covers + its outward-horizontal approach vector.
    public readonly record struct GrabEdge(IReadOnlyList<Vector3> Spline, Vector3 ApproachVector);

    //
    // Turn authored grind/grab loops into per-edge grab volumes. na_zd CanGrabSplineAtPoint @0x833ebeb8
    // projects the skater onto the nearest single segment of a grab spline and gates on
    // angle((grabPoint - skater), -approachVector) < grabAngleLimit with one approach vector per grab. so a
    // rectangular loop must be authored as one grab per straight edge, each with that edge's outward-facing
    // horizontal normal (pointing back toward the side the skater rides in from), not a single loop grab.
    // Every grind loop is grabbable (its edges become grabs) plus any grab-only loops.
    //
    public static List<GrabEdge> BuildGrabEdges(DmoGameplayInput input, Vector3 center)
    {
        var edges = new List<GrabEdge>();
        foreach (var loop in input.Grinds) AddLoopEdges(loop, edges, center);
        foreach (var loop in input.Grabs) AddLoopEdges(loop, edges, center);
        return edges;
    }

    private static void AddLoopEdges(IReadOnlyList<Vector3> loop, List<GrabEdge> outEdges, Vector3 meshCenter)
    {
        if (loop.Count < 2) return;
        // Loop centroid: horizontal "outward" reference so each edge's AV points away from the shape.
        Vector3 c = Vector3.Zero;
        foreach (var p in loop) c += p;
        c /= loop.Count;

        foreach (var edge in SplitEdges(loop))
        {
            if (edge.Count < 2) continue;
            Vector3 a = edge[0], b = edge[^1];
            Vector3 d = new Vector3(b.X - a.X, 0f, b.Z - a.Z);      // horizontal edge direction
            if (d.LengthSquared() < 1e-8f) continue;
            d = Vector3.Normalize(d);
            Vector3 n = new Vector3(d.Z, 0f, -d.X);                  // horizontal normal perpendicular to edge
            Vector3 mid = (a + b) * 0.5f;
            Vector3 outward = new Vector3(mid.X - c.X, 0f, mid.Z - c.Z);
            if (Vector3.Dot(n, outward) < 0f) n = -n;                // face away from the loop centroid
            n = n.LengthSquared() > 1e-8f ? Vector3.Normalize(n) : new Vector3(0f, 0f, 1f);

            // Grab 1: horizontal outward (parallel to the ground when the object is upright).
            outEdges.Add(new GrabEdge(edge, n));

            // Grab 2: a second grab on the same edge with an approach vector perpendicular to grab 1, pointing
            // away from the mesh: straight up for an edge above the mesh centre, straight down for one below
            // (never into the body). The engine only reads AV[0] per grab, so this must be a separate grab.
            // Both AVs rotate with the object: when it's knocked on its side this vertical one becomes the
            // horizontal approach, so the edge stays grabbable in any orientation.
            float vy = mid.Y - meshCenter.Y;
            Vector3 vAway = new Vector3(0f, MathF.Abs(vy) < 1e-4f ? 1f : MathF.Sign(vy), 0f);
            outEdges.Add(new GrabEdge(edge, vAway));
        }
    }

    // Split a (possibly closed, dense, curved) polyline into runs, breaking when the rail bends more
    // than ~MaxRunTurnCos from the current run's start direction. Handles both straight edges (a run spans a
    // whole side, splitting only at corners, 4 for a rectangle) and curves (a run spans a short arc, so a
    // bowl lip / circle becomes many short arcs). Each run gets its own local outward approach vector, needed
    // because the engine uses one approach vector per grab. A closed loop's collinear first/last runs are
    // merged so the start point can sit mid-edge.
    private const float MaxRunTurnCos = 0.906f;   // cos(25°): a run may bend up to ~25° from its start dir

    private static List<List<Vector3>> SplitEdges(IReadOnlyList<Vector3> pts)
    {
        var edges = new List<List<Vector3>>();
        if (pts.Count < 2) return edges;
        static Vector3 H(Vector3 v) => new Vector3(v.X, 0f, v.Z);

        var cur = new List<Vector3> { pts[0] };
        Vector3 runDir = Vector3.Zero;
        bool haveDir = false;
        for (int i = 1; i < pts.Count; i++)
        {
            Vector3 seg = H(pts[i] - pts[i - 1]);
            if (seg.LengthSquared() < 1e-8f) { cur.Add(pts[i]); continue; }   // skip degenerate segment
            seg = Vector3.Normalize(seg);
            if (haveDir && Vector3.Dot(runDir, seg) < MaxRunTurnCos)
            {
                // segment bends past tolerance from the run's start: close the run at pts[i-1] and begin a
                // new run from the shared point (the corner / arc break).
                edges.Add(cur);
                cur = new List<Vector3> { pts[i - 1], pts[i] };
                runDir = seg;
            }
            else
            {
                cur.Add(pts[i]);
                if (!haveDir) { runDir = seg; haveDir = true; }
            }
        }
        edges.Add(cur);

        // Closed loop (endpoints coincide): first and last runs are two halves of the same side/arc. merge
        // them (when collinear) so a rectangle yields 4 edges regardless of where the curve starts.
        bool closed = Vector3.DistanceSquared(pts[0], pts[^1]) < 1e-6f;
        if (closed && edges.Count > 2)
        {
            var first = edges[0]; var last = edges[^1];
            Vector3 df = H(first[^1] - first[0]);
            Vector3 dl = H(last[^1] - last[0]);
            if (df.LengthSquared() > 1e-8f && dl.LengthSquared() > 1e-8f &&
                Vector3.Dot(Vector3.Normalize(df), Vector3.Normalize(dl)) > MaxRunTurnCos)
            {
                var merged = new List<Vector3>(last);
                merged.AddRange(first.Skip(1));   // last...first (shared closing point)
                edges[0] = merged;
                edges.RemoveAt(edges.Count - 1);
            }
        }
        return edges;
    }

    //
    // Build gameplay from authored grind loops + per-edge grab volumes (from BuildGrabEdges). Grind loops
    // are the spline curves verbatim (S = grind loops); grabs are one-per-edge (G = edges), each carrying
    // that edge's outward horizontal approach vector. Wiring/counts must match the caller's
    // (S = input.Grinds.Count, G = grabEdges.Count).
    //
    public static Result BuildAuthored(DmoGameplayInput input, IReadOnlyList<GrabEdge> grabEdges,
        Vector3 center, DmoSubrefLayout layout, ulong arenaId,
        ulong grabAttribClassKey = 0, ulong grabAttribInstanceKey = 0)
    {
        // Grind splines: authored loops verbatim (>= 2 points).
        var splines = new List<IReadOnlyList<Vector3>>();
        foreach (var grind in input.Grinds) if (grind.Count >= 2) splines.Add(grind);
        byte[] splineData = SplineDataBuilder.Build(splines, out int numSplines, arenaId);

        // Grab volumes: one per straight edge; AABB around the edge (+margin), spline = the edge points,
        // exactly one approach vector = the edge's outward horizontal normal (stock is Y=0).
        var grabs = new List<GrabDataBuilder.Grab>(grabEdges.Count);
        foreach (var ge in grabEdges)
        {
            var line = ge.Spline;
            if (line.Count < 2) continue;
            Vector3 mn = line[0], mx = line[0];
            foreach (var p in line) { mn = Vector3.Min(mn, p); mx = Vector3.Max(mx, p); }
            mn -= new Vector3(0.05f); mx += new Vector3(0.05f);
            var sp = line.Select(p => new Vector4(p, 0f)).ToArray();

            grabs.Add(new GrabDataBuilder.Grab(
                mn, mx, grabAttribClassKey, grabAttribInstanceKey,
                SplinePoints: sp, ApproachPoints: Array.Empty<Vector4>(),
                ApproachVectors: new[] { new Vector4(ge.ApproachVector, 0f) },
                Flags: StockGrabFlags, Type: 0));
        }
        byte[] grabData = GrabDataBuilder.Build(grabs);

        byte[] hotPointData = HotPointDataBuilder.BuildEmpty();
        int h = 0, s = numSplines, g = grabs.Count;
        var hotSub = Range(layout.HotpointBase, h);
        var splSub = Range(layout.SplineBase, s);
        var grbSub = Range(layout.GrabBase, g);
        byte[] embedded = EmbeddedDataBuilder.Build(hotSub, splSub, grbSub);
        return new Result(hotPointData, splineData, grabData, embedded, h, s, g);
    }

    // Bare gameplay: no hotpoints/grinds/grabs, empty EmbeddedData aggregate. For a DMO that's just
    // mesh + collision + physics (bisection control / non-grindable object).
    public static Result BuildBare()
    {
        byte[] spl = SplineDataBuilder.Build(new List<IReadOnlyList<Vector3>>(), out int ns, 0);
        byte[] grb = GrabDataBuilder.Build(new List<GrabDataBuilder.Grab>());
        byte[] emb = EmbeddedDataBuilder.Build();               // all-zero 36 B aggregate
        return new Result(HotPointDataBuilder.BuildEmpty(), spl, grb, emb, 0, ns, 0);
    }

    private static int[] Range(int start, int count)
    {
        var a = new int[count];
        for (int i = 0; i < count; i++) a[i] = start + i;
        return a;
    }
}
