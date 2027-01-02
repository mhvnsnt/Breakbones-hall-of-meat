using System.Numerics;
using Arena.Pegasus.Collision;

namespace Arena.Physics;

// Port of Skate 2's actual rigid-body simulation  -  RenderWare Physics 5.05.00 (rwphysics_base), decompiled
// from the Skate 2 debug binary (na_zd, base 0x82000000). Skate 3 uses the same RW4-gen engine, so this is
// the physics that consumes the DMO rx2 AssemblyDefinition/Inertia values we build.
//
// Ground truth (na_zd addresses):
// RigidBody::DynamicUpdate  @0x82fb5a10    -  the per-body integrator (gravity/drag/clamp/freeze).
// Simulation::BatchIntegrator@0x82fb6260   -  drives DynamicUpdate over active bodies once per frame.
// Simulation::Initialize     @0x82fb70bc    -  gravity vector stored at Simulation+0x90 = (0,-600,0).
// Inertia::Validate          @0x82fb1880    -  Inertia field layout.
// Key facts: semi-implicit Euler, fixed step; gravity is a per-frame FORCE reseed = (0,-600,0) (game units,
// NOT -9.81); world inverse inertia = R·diag(mInvTens)·Rᵀ rebuilt every step; drag is multiplicative
// v*=(1-drag); hard sphere clamp to mMaxVelocity/mMaxOmega; freeze when KE = mSpherical·invMass·|ω|²+|v|²
// stays below Simulation.m_MinEnergy (1.0) for m_CoolDown (30) frames.

// The rw::physics::Inertia block + material, built from the DMO's DmoPhysics.
public sealed class RwInertia
{
    public Vector3 InvTens;      // body-space inverse inertia diagonal (Inertia+0x00)
    public float InvMass;        // Inertia+0x10 (0 => infinite mass / static)
    public float MaxVelocity;    // Inertia+0x18
    public float MaxOmega;       // Inertia+0x1C
    public float LinearDrag;     // Inertia+0x20
    public float AngularDrag;    // Inertia+0x24
    public bool Static;

    // Material (rw::physics Material  -  μs, μd, restitution).
    public float StaticFriction;
    public float DynamicFriction;
    public float Restitution;

    // mSpherical (Inertia+0x14) = max component of InvTens (asserted invariant in Inertia::Validate).
    public float Spherical => MathF.Max(InvTens.X, MathF.Max(InvTens.Y, InvTens.Z));

    public static RwInertia From(DmoPhysics p, Vector3 halfExtents)
    {
        if (p.Static)
        {
            return new RwInertia
            {
                Static = true,
                InvMass = 0f,
                InvTens = Vector3.Zero,
                MaxVelocity = 0f,
                MaxOmega = 0f,
                LinearDrag = 0f,
                AngularDrag = 0f,
                StaticFriction = p.StaticFriction,
                DynamicFriction = p.DynamicFriction,
                Restitution = p.Restitution,
            };
        }
        float mass = p.Mass <= 0f ? 10f : p.Mass;
        return new RwInertia
        {
            Static = false,
            InvMass = 1f / mass,
            InvTens = BoxInverseInertia(mass, halfExtents),
            // Stock rwphysics leaves linear uncapped + no linear drag; angular is the tunable part.
            MaxVelocity = float.MaxValue,
            MaxOmega = p.MaxOmega <= 0f ? float.MaxValue : p.MaxOmega,
            LinearDrag = 0f,
            AngularDrag = p.AngularDrag,
            StaticFriction = p.StaticFriction,
            DynamicFriction = p.DynamicFriction,
            Restitution = p.Restitution,
        };
    }

    // Inverse principal inertia of a solid box (same shape math as AssemblyDefinitionBuilder.BoxInverseInertia):
    // I_axis = (1/3)·m·(a²+b²) over the two OTHER half-extents; invTens = 1/I.
    public static Vector3 BoxInverseInertia(float mass, Vector3 h)
    {
        float ix = mass * (h.Y * h.Y + h.Z * h.Z) / 3f;
        float iy = mass * (h.X * h.X + h.Z * h.Z) / 3f;
        float iz = mass * (h.X * h.X + h.Y * h.Y) / 3f;
        return new Vector3(ix > 0 ? 1f / ix : 0f, iy > 0 ? 1f / iy : 0f, iz > 0 ? 1f / iz : 0f);
    }
}

// rw::physics::RigidBody  -  position/orientation/velocity + the per-step integrator.
public sealed class RwRigidBody
{
    public Vector3 Com;          // RB+0x10 center-of-mass world position
    public Quaternion Quat = Quaternion.Identity; // RB+0x00 orientation
    public Vector3 Vel;          // RB+0x20 linear velocity (world)
    public Vector3 Omega;        // RB+0x30 angular velocity (world)
    public bool Frozen;

    private int _cool;
    private float _lastKe;
    public readonly RwInertia Inertia;

    public RwRigidBody(RwInertia inertia) => Inertia = inertia;

    // Orientation basis R (columns = mRi/mUp/mAt @ RB+0x40/0x50/0x60), rebuilt from Quat each step.
    public Matrix4x4 Basis => Matrix4x4.CreateFromQuaternion(Quat);

    // World inverse-inertia tensor = R·diag(InvTens)·Rᵀ (na_zd rebuilds this at RB+0x70 every step).
    public Matrix4x4 WorldInvInertia()
    {
        Matrix4x4 r = Basis;
        var d = Inertia.InvTens;
        // Columns of R scaled by the diagonal, times Rᵀ.
        Vector3 c0 = new(r.M11, r.M21, r.M31);
        Vector3 c1 = new(r.M12, r.M22, r.M32);
        Vector3 c2 = new(r.M13, r.M23, r.M33);
        // M = Σ d_i · (c_i ⊗ c_i)
        return Outer(c0, c0 * d.X) + Outer(c1, c1 * d.Y) + Outer(c2, c2 * d.Z);
    }

    private static Matrix4x4 Outer(Vector3 a, Vector3 b) => new(
        a.X * b.X, a.X * b.Y, a.X * b.Z, 0,
        a.Y * b.X, a.Y * b.Y, a.Y * b.Z, 0,
        a.Z * b.X, a.Z * b.Y, a.Z * b.Z, 0,
        0, 0, 0, 1);

    public static Vector3 Mul(Matrix4x4 m, Vector3 v) => new(
        m.M11 * v.X + m.M12 * v.Y + m.M13 * v.Z,
        m.M21 * v.X + m.M22 * v.Y + m.M23 * v.Z,
        m.M31 * v.X + m.M32 * v.Y + m.M33 * v.Z);

    // One fixed-step integration = RigidBody::DynamicUpdate. gravity is the per-frame force reseed (accel).
    public void Integrate(float dt, Vector3 gravity)
    {
        if (Inertia.Static || Frozen) return;

        // 1) Semi-implicit Euler: velocity from the reseeded force (gravity accel). External contact impulses
        // are applied separately by the solver as direct velocity deltas (the RB+0x1C block in na_zd).
        Vel += gravity * dt;

        // 2) Integrate position, then orientation from ω (q += 0.5·ω·q·dt, renormalized  -  na_zd rebuilds the
        // quaternion + basis each step).
        Com += Vel * dt;
        var wq = new Quaternion(Omega.X, Omega.Y, Omega.Z, 0f);
        Quat += Multiply(wq, Quat) * (0.5f * dt);
        Quat = Quaternion.Normalize(Quat);

        // 3) Drag (multiplicative, guarded ≥0): v *= (1 - drag), ω *= (1 - angDrag).
        Vel *= MathF.Max(0f, 1f - Inertia.LinearDrag);
        Omega *= MathF.Max(0f, 1f - Inertia.AngularDrag);

        // 4) Hard sphere clamp to mMaxVelocity / mMaxOmega.
        Clamp(ref Vel, Inertia.MaxVelocity);
        Clamp(ref Omega, Inertia.MaxOmega);
    }

    // Freeze bookkeeping (na_zd DynamicUpdate step 6): KE = mSpherical·invMass·|ω|² + |v|². Measured AFTER
    // the contact solver has cancelled gravity for a resting body, else KE always sees the per-frame gravity
    // kick and never sleeps. Sleeps after CoolDown non-increasing frames below MinEnergy.
    public void UpdateFreeze()
    {
        if (Inertia.Static || Frozen) return;
        float ke = Inertia.Spherical * Inertia.InvMass * Omega.LengthSquared() + Vel.LengthSquared();
        if (ke >= RwSimulation.MinEnergy) _cool = 0;
        else if (ke <= _lastKe + 1e-3f && ++_cool > RwSimulation.CoolDown) Frozen = true;
        _lastKe = ke;
    }

    public void Wake() { Frozen = false; _cool = 0; }

    private static void Clamp(ref Vector3 v, float max)
    {
        if (max <= 0f || float.IsInfinity(max)) return;
        float l2 = v.LengthSquared();
        if (l2 > max * max) v *= max / MathF.Sqrt(l2);
    }

    private static Quaternion Multiply(Quaternion a, Quaternion b) => a * b;
}

//
// Minimal rw::physics::Simulation for the tuning preview: one dynamic body + a static ground plane at y=0.
// Gravity + integration are byte-faithful to na_zd; ground contact is a sequential-impulse restitution+
// friction solver over the box corners (the TwoBodyContact form, with the static body having invMass=0).
//
public sealed class RwSimulation
{
    public const float MinEnergy = 1.0f;   // Simulation.m_MinEnergy (Simulation+0xAC), na_zd default.
    public const int CoolDown = 30;        // Simulation.m_CoolDown (Simulation+0xA8), na_zd default.

    // Gravity reseed vector = Simulation+0x90 in na_zd (game units, not -9.81).
    public Vector3 Gravity = new(0f, -600f, 0f);
    public float GroundY = 0f;
    public float TimeStep = 1f / 60f;      // fixed step S1 (Skate physics = 60 Hz).

    // The object lives inside a large BOX, not on a bare plane: contacts resolve against all 6 faces (floor +
    // 4 walls + ceiling), so it can be thrown/dragged into the walls and bounce around inside. The page sizes
    // this to the loaded object; the floor sits at BoxMin.Y (== GroundY).
    public Vector3 BoxMin = new(-8f, 0f, -8f);
    public Vector3 BoxMax = new(8f, 16f, 8f);

    public RwRigidBody Body { get; }
    public Vector3 HalfExtents { get; }

    // Contact points in body space (offsets from CoM). Default = the 8 box corners; a loaded mesh supplies
    // its (downsampled) vertices so any shape collides with the ground, not just a box.
    private readonly Vector3[] _contactPoints;
    private GContact[] _manifold = Array.Empty<GContact>();

    public RwSimulation(DmoPhysics physics, Vector3 halfExtents, Vector3[]? contactPointsLocal = null)
    {
        HalfExtents = halfExtents;
        Body = new RwRigidBody(RwInertia.From(physics, halfExtents));
        _contactPoints = contactPointsLocal ?? DefaultBoxCorners(halfExtents);
    }

    private static Vector3[] DefaultBoxCorners(Vector3 h)
    {
        var pts = new Vector3[8];
        for (int i = 0; i < 8; i++) pts[i] = Corners[i] * h;
        return pts;
    }

    // Grab (SetAsHandProp @0x8328b8d8): held = kinematic hand-follow, physics off, transform driven externally.
    // Throw (ReleaseHandPropToPhysics @0x8328b9e0): linear SetVelocity only (no spin), wake.
    public bool Held;
    public Vector3 HandTarget;
    // Upright (UpdateUprighting @0x8328e508): torque = gain·(1/I)·normalize(upxworldUp)·sin(tilt), gated by an
    // angle threshold (kDynamicObjectUprightAngle, a cVar). Gain = vault characteristic idx21.
    public bool UprightEnabled;
    public float UprightGain = 900f;
    public float UprightAngleThresholdDeg = 15f;

    public void Reset(Vector3 startPos, Vector3 startVel = default, Vector3 startOmega = default)
    {
        Body.Com = startPos;
        Body.Quat = Quaternion.Identity;
        Body.Vel = startVel;
        Body.Omega = startOmega;
        Held = false;
        Body.Wake();
    }

    // Body-local offset (from CoM) of the grabbed point  -  the pivot the hand holds.
    private Vector3 _grabLocal;

    // Grab at a WORLD point on the object. That point becomes a pivot: a spring pulls it toward the hand
    // target while the body swings/rotates around it under gravity + inertia. (na_zd's SetAsHandProp is a
    // rigid kinematic follow; this tuning preview instead uses a soft point-constraint so grabbing pivots
    // the mesh where you click and the body keeps real linear+angular momentum on release.)
    public void Grab(Vector3 worldGrabPoint)
    {
        Held = true;
        Matrix4x4 rt = Matrix4x4.Transpose(Body.Basis);                 // Rᵀ = R⁻¹ for a rotation
        _grabLocal = RwRigidBody.Mul(rt, worldGrabPoint - Body.Com);    // record the grabbed point in body space
        HandTarget = worldGrabPoint;
        Body.Wake();
    }

    // World position of the currently grabbed body point.
    public Vector3 GrabPointWorld => Body.Com + RwRigidBody.Mul(Body.Basis, _grabLocal);

    // Release, keeping the body's current linear + angular momentum (a flick throws it with spin).
    public void Release()
    {
        Held = false;
        Body.Wake();
    }

    // Release with an explicit linear velocity override (Throw button).
    public void Release(Vector3 throwVelocity)
    {
        Held = false;
        Body.Vel = throwVelocity;
        Body.Wake();
    }

    // Grab stiffness (acceleration per metre of hand->grab error) and its critically-damped damping.
    public float GrabStiffness = 300f;

    public void Step() => Step(TimeStep);

    public void Step(float dt)
    {
        if (Held)
        {
            GrabHold(dt);
            return;
        }

        if (UprightEnabled) ApplyUpright(dt);
        Body.Integrate(dt, Gravity);
        ResolveContainer(dt);
        Body.UpdateFreeze();   // KE measured post-contact so a resting body actually sleeps.
    }

    // Soft point-constraint: a critically-damped spring drives the grabbed body point to the hand target.
    // The spring force is applied AT the offset grab point, so it produces both translation and torque  - 
    // the mesh pivots/rotates around wherever you grabbed. Gravity still acts (it dangles), ground contact
    // still stops it sinking, and the Vel/Omega it builds up ARE the momentum kept on Release().
    private void GrabHold(float dt)
    {
        float invM = Body.Inertia.InvMass;
        if (invM <= 0f) invM = 1f / 10f;        // grabbable even if authored static (preview only)
        float mass = 1f / invM;

        Body.Vel += Gravity * dt;               // gravity so it hangs below the hand

        Vector3 r = RwRigidBody.Mul(Body.Basis, _grabLocal);   // world offset CoM → grab point
        Vector3 gp = Body.Com + r;
        Vector3 gpVel = Body.Vel + Vector3.Cross(Body.Omega, r);

        float ks = GrabStiffness;
        float kd = 2f * MathF.Sqrt(MathF.Max(ks, 0f));         // critical damping
        Vector3 force = (ks * (HandTarget - gp) - kd * gpVel) * mass;

        Body.Vel += force * invM * dt;                                                     // linear
        Body.Omega += RwRigidBody.Mul(Body.WorldInvInertia(), Vector3.Cross(r, force)) * dt; // pivot torque
        Body.Omega *= MathF.Max(0f, 1f - Body.Inertia.AngularDrag);                        // gentle settle
        Clamp(ref Body.Omega, Body.Inertia.MaxOmega);

        Body.Com += Body.Vel * dt;
        var wq = new Quaternion(Body.Omega.X, Body.Omega.Y, Body.Omega.Z, 0f);
        Body.Quat = Quaternion.Normalize(Body.Quat + (wq * Body.Quat) * (0.5f * dt));

        ResolveContainer(dt);   // can't be dragged through the floor
    }

    private static void Clamp(ref Vector3 v, float max)
    {
        if (max <= 0f || float.IsInfinity(max)) return;
        float l2 = v.LengthSquared();
        if (l2 > max * max) v *= max / MathF.Sqrt(l2);
    }

    // Player-triggered righting torque (na_zd UpdateUprighting): only while tilted past the threshold.
    private void ApplyUpright(float dt)
    {
        if (Body.Inertia.Static) return;
        Vector3 up = RwRigidBody.Mul(Body.Basis, new Vector3(0, 1, 0)); // object up in world
        var worldUp = new Vector3(0, 1, 0);
        float cos = Math.Clamp(Vector3.Dot(up, worldUp), -1f, 1f);
        float angleDeg = MathF.Acos(cos) * (180f / MathF.PI);
        if (angleDeg < UprightAngleThresholdDeg) return; // upright enough
        Vector3 cross = Vector3.Cross(up, worldUp);
        float sin = cross.Length();
        if (sin < 1e-4f) return;
        Vector3 axis = cross / sin;
        Vector3 torque = axis * (UprightGain * sin);
        Body.Wake();
        Body.Omega += RwRigidBody.Mul(Body.WorldInvInertia(), torque) * dt; // Δω = Iinv·τ·dt
    }

    // 8 box corners in body space.
    private static readonly Vector3[] Corners =
    {
        new(-1,-1,-1), new(1,-1,-1), new(1,1,-1), new(-1,1,-1),
        new(-1,-1, 1), new(1,-1, 1), new(1,1, 1), new(-1,1, 1),
    };

    // One contact constraint (a body point vs the ground plane), matching EA's TwoBodyContact against a
    // static partner (invMassB=0): frozen manifold + accumulated, clamped impulses.
    private struct GContact
    {
        public int LocalIdx;     // index into _contactPoints (for the position pass)
        public Vector3 Rel;      // contact offset from CoM (world), frozen for the frame
        public Vector3 N, T1, T2; // this contact's face normal + tangent basis (a box face)
        public float Pen;        // penetration depth at build
        public float Kn, Kt1, Kt2;
        public float RestBias;   // restitution target normal velocity
        public float Ln, Lt1, Lt2, Lp; // accumulated normal / friction (t1,t2) / positional impulses
    }

    // EA TwoBodyContact-faithful ground solver: build a contact manifold, then accumulated sequential-impulse
    // PGS  -  the ACCUMULATED normal impulse clamped ≥0 and the ACCUMULATED 2-axis friction clamped inside the
    // Coulomb cone |λt| ≤ μ·λn (that accumulation is what makes an off-centre landing topple onto a face and
    // a stack settle, instead of the per-corner heuristic balancing). A split-impulse position pass resolves
    // penetration without adding energy. Static ground = the invMassB=0 partner, so K uses body A only.
    private void ResolveContainer(float dt)
    {
        if (Body.Inertia.Static) return;
        float invM = Body.Inertia.InvMass;
        float restThresh = 1.5f * MathF.Abs(Gravity.Y) * dt; // ignore the per-frame gravity kick

        Matrix4x4 r = Body.Basis;
        Matrix4x4 iinv = Body.WorldInvInertia();

        //  Build manifold (frozen for the frame): each corner vs each container face it's outside of. 
        int maxContacts = _contactPoints.Length * 3;   // a corner can bottom out in a 3-face box corner
        if (_manifold.Length < maxContacts) _manifold = new GContact[maxContacts];
        Span<GContact> contacts = _manifold;
        int count = 0;
        for (int c = 0; c < _contactPoints.Length && count < maxContacts; c++)
        {
            Vector3 rel = RwRigidBody.Mul(r, _contactPoints[c]);
            Vector3 p = Body.Com + rel;
            for (int face = 0; face < 6 && count < maxContacts; face++)
            {
                Vector3 n = FaceNormal(face);
                float pen = FacePen(face, p);
                if (pen < -0.02f) continue;   // clearly inside (off this wall)
                var (t1, t2) = Tangents(n);
                float vn = Vector3.Dot(Body.Vel + Vector3.Cross(Body.Omega, rel), n);
                contacts[count++] = new GContact
                {
                    LocalIdx = c, Rel = rel, N = n, T1 = t1, T2 = t2, Pen = pen,
                    Kn = EffMass(rel, n, invM, iinv),
                    Kt1 = EffMass(rel, t1, invM, iinv),
                    Kt2 = EffMass(rel, t2, invM, iinv),
                    RestBias = (-vn > restThresh) ? Body.Inertia.Restitution * (-vn) : 0f,
                };
            }
        }
        if (count == 0) return;
        Body.Wake();

        //  Velocity solve (accumulated PGS) 
        for (int iter = 0; iter < 12; iter++)
        {
            for (int i = 0; i < count; i++)
            {
                ref GContact ct = ref contacts[i];
                // Normal: drive relative normal velocity to the restitution target; accumulated λn ≥ 0.
                float vn = Vector3.Dot(Body.Vel + Vector3.Cross(Body.Omega, ct.Rel), ct.N);
                float dLn = ct.Kn > 0f ? -(vn - ct.RestBias) / ct.Kn : 0f;
                float newLn = MathF.Max(0f, ct.Ln + dLn);
                dLn = newLn - ct.Ln; ct.Ln = newLn;
                ApplyImpulse(ct.N * dLn, ct.Rel, invM, iinv);

                // Friction: 2-axis, accumulated, clamped inside the Coulomb cone √(λt1²+λt2²) ≤ μ·λn.
                float mu = Body.Inertia.DynamicFriction;
                Vector3 vpf = Body.Vel + Vector3.Cross(Body.Omega, ct.Rel);
                float dLt1 = ct.Kt1 > 0f ? -Vector3.Dot(vpf, ct.T1) / ct.Kt1 : 0f;
                float dLt2 = ct.Kt2 > 0f ? -Vector3.Dot(vpf, ct.T2) / ct.Kt2 : 0f;
                float nLt1 = ct.Lt1 + dLt1, nLt2 = ct.Lt2 + dLt2;
                float maxF = mu * ct.Ln;
                float mag = MathF.Sqrt(nLt1 * nLt1 + nLt2 * nLt2);
                if (mag > maxF && mag > 0f) { float s = maxF / mag; nLt1 *= s; nLt2 *= s; }
                ApplyImpulse(ct.T1 * (nLt1 - ct.Lt1) + ct.T2 * (nLt2 - ct.Lt2), ct.Rel, invM, iinv);
                ct.Lt1 = nLt1; ct.Lt2 = nLt2;
            }
        }

        //  Position solve (split impulse, accumulated)  -  push out of each face along its normal. 
        const float beta = 0.4f, slop = 0.004f;
        for (int iter = 0; iter < 8; iter++)
        {
            Matrix4x4 rp = Body.Basis;               // recompute so toppling shows between iterations
            Matrix4x4 iinvp = Body.WorldInvInertia();
            for (int i = 0; i < count; i++)
            {
                ref GContact ct = ref contacts[i];
                Vector3 rel = RwRigidBody.Mul(rp, _contactPoints[ct.LocalIdx]);
                float pen = FacePen(ct.N, Body.Com + rel);
                float kn = EffMass(rel, ct.N, invM, iinvp);
                float dLp = kn > 0f ? beta * (pen - slop) / kn : 0f;
                float newLp = MathF.Max(0f, ct.Lp + dLp);
                dLp = newLp - ct.Lp; ct.Lp = newLp;
                if (dLp == 0f) continue;
                Body.Com += ct.N * (dLp * invM);
            }
        }
    }

    // Container face 0..5 = floor / ceiling / −X / +X / −Z / +Z. Normal points INTO the box.
    private static Vector3 FaceNormal(int face) => face switch
    {
        0 => new(0, 1, 0), 1 => new(0, -1, 0),
        2 => new(1, 0, 0), 3 => new(-1, 0, 0),
        4 => new(0, 0, 1), _ => new(0, 0, -1),
    };

    // Penetration of world point p past a face (>0 = outside that wall).
    private float FacePen(int face, Vector3 p) => face switch
    {
        0 => BoxMin.Y - p.Y, 1 => p.Y - BoxMax.Y,
        2 => BoxMin.X - p.X, 3 => p.X - BoxMax.X,
        4 => BoxMin.Z - p.Z, _ => p.Z - BoxMax.Z,
    };

    // Same, identifying the face from its (axis-aligned) normal  -  used in the position pass.
    private float FacePen(Vector3 n, Vector3 p) =>
        n.Y > 0.5f ? BoxMin.Y - p.Y : n.Y < -0.5f ? p.Y - BoxMax.Y :
        n.X > 0.5f ? BoxMin.X - p.X : n.X < -0.5f ? p.X - BoxMax.X :
        n.Z > 0.5f ? BoxMin.Z - p.Z : p.Z - BoxMax.Z;

    private static (Vector3 t1, Vector3 t2) Tangents(Vector3 n)
    {
        Vector3 a = MathF.Abs(n.Y) < 0.99f ? new Vector3(0, 1, 0) : new Vector3(1, 0, 0);
        Vector3 t1 = Vector3.Normalize(Vector3.Cross(a, n));
        return (t1, Vector3.Cross(n, t1));
    }

    // Effective mass along a unit direction d at contact point rel: k = invM + d·((Iinv·(relxd))xrel).
    private static float EffMass(Vector3 rel, Vector3 d, float invM, Matrix4x4 iinv)
    {
        Vector3 rd = Vector3.Cross(rel, d);
        return invM + Vector3.Dot(d, Vector3.Cross(RwRigidBody.Mul(iinv, rd), rel));
    }

    private void ApplyImpulse(Vector3 j, Vector3 rel, float invM, Matrix4x4 iinv)
    {
        Body.Vel += j * invM;
        Body.Omega += RwRigidBody.Mul(iinv, Vector3.Cross(rel, j));
    }
}
